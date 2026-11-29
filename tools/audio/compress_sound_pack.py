r"""Convert an HD sound pack (.gdlsnd) version 1 (raw 16-bit PCM) to version 2 (every clip Ogg Vorbis).

    python -I tools/audio/compress_sound_pack.py [--src hd_sound] [--out build/size_reduction/hd_sound]
                                                 [--ffmpeg PATH] [--quality 6] [--short-quality 7]

Format (runtime/sound_engine.cpp, "HD sound pack"): version 2 equals version 1 except that each
"u32 samples, i16 pcm[samples]" is "u32 samples, u32 bytes, u8 ogg[bytes]". Rules, gains and bed records are
copied byte for byte. Each clip is encoded with ffmpeg's libvorbis at --quality (q6); clips shorter than
--short-seconds (sharp transients, where pre-echo is most audible and the bytes are few) and clips whose q6
signal-to-noise ratio falls below --min-snr are encoded at --short-quality (q7). Every encoded clip is decoded
again and must give at least the original number of samples (the game keeps exactly that many); a 1024-frame
silent tail is encoded after each clip so decoders that trim the stream end still reach that length.
Writes OUT/sound_design.gdlsnd, OUT/index.txt (size and SHA-256), OUT/CREDITS.txt (copied) and
OUT/compress_report.json. The source pack is only read.
"""
import argparse, concurrent.futures, hashlib, json, math, os, pathlib, shutil, struct, subprocess, sys, time

import numpy as np

ROOT = pathlib.Path(__file__).resolve().parents[2]
FFMPEG = pathlib.Path("D:/Arcade/AI/ffmpeg-8.1.2-full_build/bin/ffmpeg.exe")
MAGIC = b"GDLSND1\0"
RATE = 48000
# Silence appended before encoding: ffmpeg's decoder drops the last 128 frames of a libvorbis stream, so every
# clip carries a short silent tail and the game keeps exactly the stored sample count (start alignment is exact).
PAD = 1024


class Pack:
    def __init__(self, data):
        self.d, self.p = data, 0

    def take(self, n):
        if self.p + n > len(self.d):
            raise ValueError("truncated pack")
        b = self.d[self.p:self.p + n]
        self.p += n
        return b

    def u32(self):
        return struct.unpack("<I", self.take(4))[0]


def parse_v1(data):
    """Returns (head bytes up to the clip count, clips [(channels, pcm bytes)], bed bytes, bed clips [pcm bytes])."""
    r = Pack(data)
    if r.take(8) != MAGIC:
        raise ValueError("not a sound pack")
    version, rate = r.u32(), r.u32()
    if version != 1 or rate != RATE:
        raise ValueError(f"expected version 1 at {RATE} Hz, got version {version} rate {rate}")
    r.take(4)  # master
    for _ in range(r.u32()):  # rules
        r.take(r.u32())  # key
        r.take(2 + 16)
        r.take(4 * r.u32())
    head_end = r.p
    clips = []
    for _ in range(r.u32()):
        ch, n = r.u32(), r.u32()
        clips.append((ch, r.take(2 * n)))
    bed_start = r.p
    for _ in range(r.u32()):
        r.take(8)
        r.take(4 * r.u32())
    beds = data[bed_start:r.p]
    bed_clips = [r.take(2 * r.u32()) for _ in range(r.u32())]
    if r.take(4) != b"END1" or r.p != len(data):
        raise ValueError("bad pack end")
    return data[:head_end], clips, beds, bed_clips


def run(ffmpeg, args, stdin):
    p = subprocess.run([str(ffmpeg), "-hide_banner", "-loglevel", "error", *args], input=stdin, capture_output=True)
    if p.returncode:
        raise RuntimeError(p.stderr.decode(errors="replace"))
    return p.stdout


def snr_db(ref, out):
    err = float(np.sum((ref - out) ** 2))
    sig = float(np.sum(ref ** 2))
    if err == 0:
        return 200.0
    return 10 * math.log10(max(sig, 1e-9) / err)


def encode(ffmpeg, channels, pcm, quality):
    raw = ["-f", "s16le", "-ar", str(RATE), "-ac", str(channels)]
    ogg = run(ffmpeg, [*raw, "-i", "pipe:0", "-map_metadata", "-1", "-fflags", "+bitexact", "-flags:a", "+bitexact",
                       "-c:a", "libvorbis", "-q:a", str(quality), "-f", "ogg", "pipe:1"], pcm + bytes(2 * PAD * channels))
    dec = run(ffmpeg, ["-i", "pipe:0", "-f", "s16le", "-ac", str(channels), "-ar", str(RATE), "pipe:1"], ogg)
    ref = np.frombuffer(pcm, "<i2").astype(np.float64)
    out = np.frombuffer(dec, "<i2").astype(np.float64)
    if out.size < ref.size:
        raise RuntimeError(f"decoded {out.size} of {ref.size} samples")
    return ogg, snr_db(ref, out[:ref.size]), int(out.size - ref.size)


def convert(job, ffmpeg, a):
    index, channels, pcm, bed = job
    seconds = len(pcm) / 2 / channels / RATE
    quality = a.short_quality if seconds < a.short_seconds else a.quality
    ogg, snr, extra = encode(ffmpeg, channels, pcm, quality)
    if snr < a.min_snr and quality < a.short_quality:
        quality = a.short_quality
        ogg, snr, extra = encode(ffmpeg, channels, pcm, quality)
    return {"index": index, "bed": bed, "channels": channels, "samples": len(pcm) // 2, "seconds": round(seconds, 4),
            "quality": quality, "pcm_bytes": len(pcm), "ogg_bytes": len(ogg), "ffmpeg_snr_db": round(snr, 2),
            "extra_decoded_samples": extra}, ogg


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--src", type=pathlib.Path, default=ROOT / "hd_sound")
    ap.add_argument("--out", type=pathlib.Path, default=ROOT / "build/size_reduction/hd_sound")
    ap.add_argument("--ffmpeg", type=pathlib.Path, default=FFMPEG)
    ap.add_argument("--quality", type=float, default=6)
    ap.add_argument("--short-quality", type=float, default=7)
    ap.add_argument("--short-seconds", type=float, default=0.5)
    ap.add_argument("--min-snr", type=float, default=15.0)
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    a = ap.parse_args()
    src = a.src / "sound_design.gdlsnd"
    if a.out.resolve() == a.src.resolve():
        sys.exit("--out must differ from --src (the source pack is never modified)")
    t0 = time.time()
    data = src.read_bytes()
    head, clips, beds, bed_clips = parse_v1(data)
    jobs = [(i, ch, pcm, False) for i, (ch, pcm) in enumerate(clips)] + \
           [(len(clips) + i, 2, pcm, True) for i, pcm in enumerate(bed_clips)]
    results = [None] * len(jobs)
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as ex:
        for rec, ogg in ex.map(lambda j: convert(j, a.ffmpeg, a), jobs):
            results[rec["index"]] = (rec, ogg)
    out = bytearray(head)
    out[8:12] = struct.pack("<I", 2)
    out += struct.pack("<I", len(clips))
    for (ch, pcm), (rec, ogg) in zip(clips, results[:len(clips)]):
        out += struct.pack("<III", ch, len(pcm) // 2, len(ogg)) + ogg
    out += beds + struct.pack("<I", len(bed_clips))
    for pcm, (rec, ogg) in zip(bed_clips, results[len(clips):]):
        out += struct.pack("<II", len(pcm) // 2, len(ogg)) + ogg
    out += b"END1"
    a.out.mkdir(parents=True, exist_ok=True)
    pack = a.out / "sound_design.gdlsnd"
    tmp = pack.with_suffix(".tmp")
    tmp.write_bytes(out)
    os.replace(tmp, pack)
    digest = hashlib.sha256(out).hexdigest()
    (a.out / "index.txt").write_bytes(f"sound_design.gdlsnd {len(out)} {digest}\n".encode("ascii"))
    shutil.copyfile(a.src / "CREDITS.txt", a.out / "CREDITS.txt")
    recs = [r for r, _ in results]
    worst = min(recs, key=lambda r: r["ffmpeg_snr_db"])
    report = {"source": str(src), "source_bytes": len(data), "source_sha256": hashlib.sha256(data).hexdigest(),
              "output_bytes": len(out), "output_sha256": digest, "ratio": round(len(out) / len(data), 4),
              "clips": len(clips), "bed_clips": len(bed_clips),
              "q_counts": {str(q): sum(r["quality"] == q for r in recs) for q in sorted({r["quality"] for r in recs})},
              "worst_ffmpeg_snr": worst, "seconds": round(time.time() - t0, 1), "settings": vars(a) | {
                  k: str(v) for k, v in vars(a).items() if isinstance(v, pathlib.Path)}, "clips_detail": recs}
    (a.out / "compress_report.json").write_text(json.dumps(report, indent=1), encoding="utf-8", newline="\n")
    print(f"{len(data)} -> {len(out)} bytes ({100 * len(out) / len(data):.1f}%), {len(clips)} clips + "
          f"{len(bed_clips)} bed clips, worst ffmpeg-decoded SNR {worst['ffmpeg_snr_db']} dB (clip {worst['index']}), "
          f"q counts {report['q_counts']}, {report['seconds']} s -> {pack}")


if __name__ == "__main__":
    main()
