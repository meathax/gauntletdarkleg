#!/usr/bin/env python3
"""Build the hd_movies pack (docs/HD_MOVIES.md) from SeedVR2-upscaled frames.

Input: FRAMES/<NN>_<movie>/final/%05d.png (square, e.g. 1080x1080, the frames of
/movies/<movie>/textures.rom in order, as tools/hd_movies/batch_all.py writes them).
Output: OUT/<movie>.gdlmv (runtime/import/movie_pack.h) and OUT/enhanced.ini, written last.
Every movie must have exactly as many frames as the disk's textures.rom (checked with --disk).

Usage: python tools/hd_movies/make_movie_pack.py --frames DIR --out hd_movies [--disk roms/gauntdl.img] [--quality 85]
"""
import argparse, io, pathlib, re, struct, sys
from concurrent.futures import ThreadPoolExecutor
from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
FRAME_BYTES = 256 * 256 * 2


def encode(path, quality):
    buf = io.BytesIO()
    Image.open(path).convert("RGB").save(buf, "WEBP", quality=quality, method=6)
    return buf.getvalue()


def write_pack(dst, pngs, quality, size):
    with ThreadPoolExecutor() as ex:
        blobs = list(ex.map(lambda p: encode(p, quality), pngs))
    header = struct.pack("<8sIIIIIIIfI20s", b"GDLMOVP1", 1, len(blobs), size[0], size[1], 256, 256, quality, 0.0, 0, b"")
    assert len(header) == 64
    offsets, pos = [], 64 + 8 * (len(blobs) + 1)
    for b in blobs:
        offsets.append(pos); pos += len(b)
    offsets.append(pos)
    tmp = dst.with_suffix(".tmp")
    with open(tmp, "wb") as f:
        f.write(header); f.write(struct.pack(f"<{len(offsets)}Q", *offsets))
        for b in blobs:
            f.write(b)
    tmp.replace(dst)
    return pos


FFMPEG = r"D:/Arcade/AI/ffmpeg-8.1.2-full_build/bin/ffmpeg.exe"


def write_pack_av1(dst, final_dir, frames, size, crf, gop, fps):
    """GDLMOVP2 (runtime/import/movie_pack.h): one AV1 temporal unit per frame (SVT-AV1, 10-bit 4:2:0, full-range
    BT.709), a key frame every `gop` frames so playback can seek and loop. Table: (frames + 1) u64 offsets, then
    frames u32 flags (bit 0: key frame, decoding may start here)."""
    import subprocess, tempfile
    with tempfile.TemporaryDirectory() as tmp:
        ivf = pathlib.Path(tmp) / "m.ivf"
        subprocess.run([FFMPEG, "-v", "error", "-y", "-framerate", str(fps), "-i", str(final_dir / "%05d.png"),
                        "-vf", "scale=out_color_matrix=bt709:out_range=full,format=yuv420p10le",
                        "-color_range", "pc", "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709",
                        "-c:v", "libsvtav1", "-preset", "4", "-crf", str(crf), "-g", str(gop),
                        "-svtav1-params", "tune=0:keyint=%d:scd=0" % gop, str(ivf)], check=True)
        data = ivf.read_bytes()
    assert data[:4] == b"DKIF"
    pos, units = struct.unpack_from("<H", data, 6)[0], []
    while pos < len(data):
        n = struct.unpack_from("<I", data, pos)[0]
        units.append(data[pos + 12:pos + 12 + n]); pos += 12 + n
    if len(units) != frames:
        raise SystemExit(f"{dst.name}: {len(units)} AV1 frames, expected {frames}")
    flags = [1 if i % gop == 0 else 0 for i in range(frames)]
    for i in range(0, frames, gop):   # a key frame unit starts with a temporal delimiter then the sequence header
        if b"\x0a" not in units[i][:8]:
            raise SystemExit(f"{dst.name}: frame {i} is not a key frame")
    header = struct.pack("<8sIIIIIIIfI4sI12s", b"GDLMOVP2", 2, frames, size[0], size[1], 256, 256, crf, float(fps), gop,
                         b"AV01", 10, b"")
    assert len(header) == 64
    offsets, pos = [], 64 + 8 * (frames + 1) + 4 * frames
    for u in units:
        offsets.append(pos); pos += len(u)
    offsets.append(pos)
    tmp = dst.with_suffix(".tmp")
    with open(tmp, "wb") as f:
        f.write(header); f.write(struct.pack(f"<{len(offsets)}Q", *offsets)); f.write(struct.pack(f"<{frames}I", *flags))
        for u in units:
            f.write(u)
    tmp.replace(dst)
    return pos


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--frames", required=True)
    ap.add_argument("--out", default=str(ROOT / "hd_movies"))
    ap.add_argument("--disk", default=str(ROOT / "roms/gauntdl.img"))
    ap.add_argument("--codec", choices=("av1", "webp"), default="av1")
    ap.add_argument("--quality", type=int, default=85)   # webp: q85 m6 ~92 KiB/frame, SSIM 0.945 vs q92 147 KiB, 0.960; visually equal at 2x
    ap.add_argument("--crf", type=int, default=18)       # av1: movie3 crf18 26.4 MB, PSNR 36.3 dB vs webp q85 42.1 MB, 36.5 dB (crf16 30.3 MB 36.65; crf20 23.5 MB 35.9)
    ap.add_argument("--gop", type=int, default=30)
    a = ap.parse_args()
    fps_of = {}
    index = ROOT / "cinematics/index.json"
    if index.is_file():
        import json
        fps_of = {m["movie"]: m["fps"] for m in json.loads(index.read_text(encoding="utf-8"))}
    out = pathlib.Path(a.out); out.mkdir(parents=True, exist_ok=True)
    disk = None
    if pathlib.Path(a.disk).is_file():
        import gdl_disk
        disk = gdl_disk.FsysDisk(a.disk)
    manifest = (out / "enhanced.ini")
    if manifest.exists():
        manifest.unlink()   # written again last
    lines = ["format=1", "model=SeedVR2-7B sharp fp8 (ByteDance Seed, Apache-2.0), 1080p, lab colour correction",
             f"codec={a.codec}" + (f" crf={a.crf} gop={a.gop}" if a.codec == "av1" else f" quality={a.quality}")]
    for d in sorted(pathlib.Path(a.frames).iterdir()):
        final = d / "final"
        m = re.fullmatch(r"\d+_(.+)", d.name)
        if not m or not (d / "DONE").exists() or not final.is_dir():
            continue
        name = m.group(1)
        pngs = sorted(final.glob("*.png"))
        if disk is not None:
            expected = disk.find(f"/movies/{name}/textures.rom").size // FRAME_BYTES
            if len(pngs) != expected:
                raise SystemExit(f"{name}: {len(pngs)} frames, the disk has {expected}")
        size = Image.open(pngs[0]).size
        if a.codec == "av1":
            total = write_pack_av1(out / f"{name}.gdlmv", final, len(pngs), size, a.crf, a.gop, fps_of.get(name, 30))
        else:
            total = write_pack(out / f"{name}.gdlmv", pngs, a.quality, size)
        lines.append(f"movie.{name}={len(pngs)},{total}")
        print(f"{name}: {len(pngs)} frames {size[0]}x{size[1]}, {total / 2**20:.1f} MiB", flush=True)
    manifest.write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"{len(lines) - 3} movies -> {out}")


if __name__ == "__main__":
    main()
