"""Upscale every GDL cinematic with SeedVR2-7B (guarded), resumable.

Each movie is cut into segments of SEG frames stepping by STEP (OVL frames shared with the
previous segment, crossfaded), each segment run in its own guarded process so memory is fully
released. Final frames: work/<movie>/final/%05d.png (1080x1080, same count as the source).
"""
import json, pathlib, shutil, subprocess, sys
import numpy as np
from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parent
TOOL = ROOT.parent
SRC = pathlib.Path(r"D:/Arcade/AI/aCORES/GDL DECOMP/cinematics")
FF = r"D:/Arcade/AI/ffmpeg-8.1.2-full_build/bin/ffmpeg.exe"
WORK = ROOT / "work"
SEG, STEP, PRE = 82, 78, 4
OVL = SEG - STEP
ARGS = ["--dit_model", "seedvr2_ema_7b_sharp_fp8_e4m3fn_mixed_block35_fp16.safetensors", "--resolution", "1080",
        "--temporal_overlap", "3", "--dit_offload_device", "cpu", "--blocks_to_swap", "18", "--vae_offload_device", "cpu",
        "--vae_encode_tiled", "--vae_encode_tile_size", "512", "--vae_encode_tile_overlap", "64",
        "--vae_decode_tiled", "--vae_decode_tile_size", "512", "--vae_decode_tile_overlap", "64",
        "--color_correction", "lab", "--output_format", "png"]


def log(msg):
    print(msg, flush=True)
    with open(WORK / "batch.log", "a", encoding="utf-8") as f:
        f.write(msg + "\n")


def free_vram_mb():
    r = subprocess.run(["nvidia-smi", "--query-gpu=memory.free", "--format=csv,noheader,nounits"],
                       capture_output=True, text=True).stdout.split()
    return int(r[0]) if r else 0


def wait_for_gpu(need_mb=12000):
    import time
    waited = 0
    while free_vram_mb() < need_mb:
        if waited % 300 == 0:
            log(f"  waiting for {need_mb} MB free VRAM (now {free_vram_mb()} MB; other programs are using the GPU)")
        time.sleep(15); waited += 15


def run_segment(inp, out, start, count):
    batch = 41 if count > 41 else max(1, ((count - 1) // 4) * 4 + 1 if count > 1 else 1)
    pre = PRE if count > 1 else 0
    cmd = [str(TOOL / ".venv/Scripts/python.exe"), str(ROOT / "guarded.py"), str(inp), "--output", str(out),
           "--skip_first_frames", str(start), "--load_cap", str(count), "--batch_size", str(batch),
           "--prepend_frames", str(pre), *ARGS]
    if count > 41:
        cmd.append("--uniform_batch_size")
    for attempt in range(10):
        wait_for_gpu()
        with open(str(out) + ".log", "w", encoding="utf-8") as lf:
            rc = subprocess.run(cmd, cwd=TOOL, stdout=lf, stderr=subprocess.STDOUT,
                                env={**__import__("os").environ, "PYTHONIOENCODING": "utf-8"}).returncode
        pngs = sorted(out.rglob("*.png"))
        if rc == 0 and len(pngs) == count + pre:
            return pngs[pre:]
        log(f"  segment {out.name} attempt {attempt + 1} failed rc={rc} pngs={len(pngs)}")
        shutil.rmtree(out, ignore_errors=True)
    raise RuntimeError(f"segment {out} failed")


def main():
    WORK.mkdir(exist_ok=True)
    index = json.loads((SRC / "index.json").read_text(encoding="utf-8"))
    only = set(sys.argv[1:])
    for m in index:
        name, n = m["file"][:-4], m["frames"]
        if only and name not in only:
            continue
        mw = WORK / name
        final = mw / "final"
        if (mw / "DONE").exists():
            continue
        mw.mkdir(exist_ok=True)
        inp = mw / "in.mp4"
        if not inp.exists():
            subprocess.run([FF, "-v", "error", "-y", "-i", str(SRC / "lossless" / m["file"]), "-vf", "setsar=1",
                            "-c:v", "libx264", "-crf", "0", "-pix_fmt", "yuv444p", str(inp)], check=True)
        starts = [0] if n <= SEG else list(range(0, n - OVL, STEP))
        log(f"{name}: {n} frames, {len(starts)} segment(s)")
        final.mkdir(exist_ok=True)
        prev_tail = None
        for s in starts:
            cnt = min(SEG, n - s)
            seg = mw / f"seg_{s:05d}"
            done = seg / "frames.json"
            if done.exists():
                pngs = [pathlib.Path(p) for p in json.loads(done.read_text())]
            else:
                shutil.rmtree(seg, ignore_errors=True)
                pngs = run_segment(inp, seg, s, cnt)
                done.write_text(json.dumps([str(p) for p in pngs]))
            for i, p in enumerate(pngs):
                k = s + i
                dst = final / f"{k:05d}.png"
                if s > 0 and i < OVL and prev_tail is not None:
                    a = np.asarray(Image.open(prev_tail[i]).convert("RGB"), np.float32)
                    b = np.asarray(Image.open(p).convert("RGB"), np.float32)
                    w = (i + 1) / (OVL + 1)
                    Image.fromarray(np.clip(a * (1 - w) + b * w + 0.5, 0, 255).astype(np.uint8)).save(dst)
                else:
                    shutil.copyfile(p, dst)
            prev_tail = pngs[-OVL:] if len(pngs) >= OVL else None
            log(f"  {name} frames {s}..{s + cnt - 1} ok")
        got = len(list(final.glob("*.png")))
        if got != n:
            raise RuntimeError(f"{name}: {got} final frames, expected {n}")
        for seg in mw.glob("seg_*"):
            shutil.rmtree(seg, ignore_errors=True)
        (mw / "DONE").write_text(str(n))
        log(f"{name}: DONE")
    log("ALL DONE")


if __name__ == "__main__":
    main()
