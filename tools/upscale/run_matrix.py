#!/usr/bin/env python3
"""Run gdl_upscale_test over a list of configurations and collect timings.

usage: python -I tools/upscale/run_matrix.py --exe EXE --scene scene.bin --out DIR
           [--set basic|settings] [--only name,name] [--frames 120]

Each run dumps two full frames (60 and 119) and a 1280x720 crop of frames
90..119 (temporal metrics). Finished configurations are skipped unless --force. Timings are
appended to DIR/stats.jsonl. Analyse with tools/upscale/analyse.py.
"""
import argparse, json, os, subprocess

CROP = "1300,100,1280,720"
BASIC = [
    ("ref", "--mode ref"),
    ("class", "--mode none --view class"),
    ("depth", "--mode none --view depth"),
    ("none", "--mode none"),
    ("msaa4", "--mode msaa4"),
    ("msaa8", "--mode msaa8"),
    ("ssaa4", "--mode ssaa4"),
    ("dlss-aa", "--mode dlss-aa"), ("dlss-q", "--mode dlss-q"), ("dlss-b", "--mode dlss-b"),
    ("dlss-p", "--mode dlss-p"), ("dlss-up", "--mode dlss-up"),
    ("fsr-aa", "--mode fsr-aa"), ("fsr-q", "--mode fsr-q"), ("fsr-b", "--mode fsr-b"),
    ("fsr-p", "--mode fsr-p"), ("fsr-up", "--mode fsr-up"),
    ("xess-aa", "--mode xess-aa"), ("xess-uq", "--mode xess-uq"), ("xess-q", "--mode xess-q"),
    ("xess-b", "--mode xess-b"), ("xess-p", "--mode xess-p"), ("xess-up", "--mode xess-up"),
]
SETTINGS = [("ref", "--mode ref"), ("class", "--mode none --view class"), ("depth", "--mode none --view depth")]
for base in ("dlss-aa", "dlss-q", "fsr-aa", "fsr-q", "xess-aa", "xess-q"):
    for bm in (0, 1, 2, 3):
        for mask in (0, 1):
            SETTINGS.append(("%s_bm%d_mask%d" % (base, bm, mask), "--mode %s --blend-mv %d --mask %d" % (base, bm, mask)))
for base, auto in (("dlss-q", -0.585), ("fsr-q", -0.585), ("xess-q", -0.765), ("dlss-p", -1.0)):
    for extra in (0.5, 0.0, -0.5, -1.0):
        SETTINGS.append(("%s_mip%+.1f" % (base, extra), "--mode %s --mipbias %.3f" % (base, auto + extra)))
for base in ("dlss-aa", "fsr-aa", "xess-aa"):
    for extra in (0.0, -0.5, -1.0):
        SETTINGS.append(("%s_mip%+.1f" % (base, extra), "--mode %s --mipbias %.3f" % (base, extra)))
for base in ("dlss-aa", "dlss-q", "fsr-q", "xess-q", "msaa4"):
    for sh in (0.3, 0.6):
        SETTINGS.append(("%s_sharp%.1f" % (base, sh), "--mode %s --sharpen %.1f" % (base, sh)))
for base in ("dlss-aa", "dlss-q", "dlss-p", "dlss-up"):
    for preset, letter in ((10, "J"), (11, "K"), (12, "L"), (13, "M")):
        SETTINGS.append(("%s_preset%s" % (base, letter), "--mode %s --preset %d" % (base, preset)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--scene", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--set", default="basic")
    ap.add_argument("--only", default="")
    ap.add_argument("--extra", default="")
    ap.add_argument("--frames", type=int, default=120)
    ap.add_argument("--force", action="store_true")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    configs = BASIC if a.set == "basic" else SETTINGS
    only = [x for x in a.only.split(",") if x]
    stats = os.path.join(a.out, "stats.jsonl")
    for name, args in configs:
        if only and not any(name == o or (o.endswith("*") and name.startswith(o[:-1])) for o in only):
            continue
        if os.path.exists(os.path.join(a.out, "%s_crop_0119.png" % name)) and not a.force:
            continue
        cmd = [a.exe, "--scene", a.scene, "--out", a.out, "--frames", str(a.frames)] + args.split() + a.extra.split()
        cmd += ["--prefix", name, "--dump", "60,119", "--crop", CROP, "--crop-range", "90", "119", "--stats", stats]
        r = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
        tail = [l for l in r.stdout.splitlines() if l.startswith(("mode ", "GPU ms per frame (median", "FATAL"))]
        print(name, "rc=%d" % r.returncode, " | ".join(tail[-2:]), flush=True)
        # the stats line does not carry the configuration name: add it
        if os.path.exists(stats):
            lines = open(stats).read().splitlines()
            if lines and "config" not in json.loads(lines[-1]):
                d = json.loads(lines[-1])
                d["config"] = name
                lines[-1] = json.dumps(d)
                open(stats, "w").write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
