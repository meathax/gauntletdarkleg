#!/usr/bin/env python3
"""Run every candidate CRT preset through gdl_post_test at 4K and tabulate
whether it loads, how long it takes to build, and the GPU time per frame.

  python -I tools/post/run_survey.py --exe build/agent_crt/post/gdl_post_test.exe \
      --frames-dir build/agent_crt/r1/gallery --out build/agent_crt/survey

Writes OUT/survey.json and OUT/survey.md. Nothing is read back, so the wall-clock
column is GPU-bound throughput and the median is from GPU timestamp queries.
"""
import argparse
import json
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
SLANG = ROOT / "third_party" / "slang-shaders"

# name, preset path (relative to slang-shaders unless absolute), extra tool arguments
CANDIDATES = [
    ("passthrough", None, []),
    ("arcade_medium_res", str(ROOT / "presets/arcade_medium_res.slangp"), []),
    ("arcade_medium_res_hdr (HDR10 encode by the module)", str(ROOT / "presets/arcade_medium_res_hdr.slangp"),
     ["--hdr", "hdr10", "--paper-white", "570", "--peak", "1000"]),
    ("guest-advanced", "crt/crt-guest-advanced.slangp", []),
    ("guest-advanced-hd", "crt/crt-guest-advanced-hd.slangp", []),
    ("guest-advanced-ntsc", "crt/crt-guest-advanced-ntsc.slangp", []),
    ("guest-advanced-fast", "crt/crt-guest-advanced-fast.slangp", []),
    ("royale", "crt/crt-royale.slangp", []),
    ("royale-kurozumi", "presets/crt-royale-kurozumi.slangp", []),
    ("royale-fast", "crt/crt-royale-fast.slangp", []),
    ("megatron-v2-default (SDR)", "hdr/crt-sony-megatron-v2-default.slangp", []),
    ("megatron-v2-default (HDR10)", "hdr/crt-sony-megatron-v2-default.slangp",
     ["--hdr", "hdr10", "--paper-white", "600", "--peak", "1000"]),
    ("megatron-v2-default (scRGB)", "hdr/crt-sony-megatron-v2-default.slangp",
     ["--hdr", "scrgb", "--paper-white", "600", "--peak", "1000"]),
    ("megatron-v2-atomiswave (HDR10)", "hdr/sony_megatron_v2_presets/crt-sony-megatron-v2-sammy-atomiswave.slangp",
     ["--hdr", "hdr10", "--paper-white", "600", "--peak", "1000"]),
    ("megatron-v1-atomiswave (HDR10)", "hdr/sony_megatron_v1_presets/crt-sony-megatron-sammy-atomiswave-hdr.slangp",
     ["--hdr", "hdr10", "--paper-white", "600", "--peak", "1000"]),
    ("lottes", "crt/crt-lottes.slangp", []),
    ("lottes-multipass", "crt/crt-lottes-multipass.slangp", []),
    ("zfast", "crt/zfast-crt.slangp", []),
    ("zfast-hdmask", "crt/zfast-crt-hdmask.slangp", []),
    ("megabezel-std (reflections)", "bezel/Mega_Bezel/Presets/MBZ__3__STD.slangp",
     ["--full-viewport"]),
    ("megabezel-adv (reflections)", "bezel/Mega_Bezel/Presets/MBZ__1__ADV.slangp",
     ["--full-viewport"]),
    ("megabezel-potato (no reflections)", "bezel/Mega_Bezel/Presets/MBZ__5__POTATO.slangp", ["--full-viewport"]),
    ("arcade_medium_res + native beam simulator, 120 Hz", str(ROOT / "presets/arcade_medium_res.slangp"),
     ["--beam", "--display-hz", "120"]),
    ("arcade_medium_res + native beam simulator, 180 Hz", str(ROOT / "presets/arcade_medium_res.slangp"),
     ["--beam", "--display-hz", "180"]),
    ("arcade_medium_res + native beam simulator, 240 Hz", str(ROOT / "presets/arcade_medium_res.slangp"),
     ["--beam", "--display-hz", "240"]),
    ("zfast + native beam simulator, 240 Hz", "crt/zfast-crt.slangp", ["--beam", "--display-hz", "240"]),
    ("pass-through + native beam simulator, 240 Hz", None, ["--beam", "--display-hz", "240"]),
    ("pass-through + curvature, bezel, sharpening", None, ["--curvature", "0.3", "--corner", "0.03", "--bezel", "--sharpen", "0.5"]),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--frames-dir", required=True, help="folder of 511x384 PPM/PNG frames (a sequence)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--size", default="3840x2160")
    ap.add_argument("--frames", type=int, default=1200)
    ap.add_argument("--only", default="")
    ap.add_argument("--extra", action="append", default=[], help="NAME=PATH additional preset")
    args = ap.parse_args()
    out = pathlib.Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    cands = list(CANDIDATES)
    for e in args.extra:
        name, path = e.split("=", 1)
        cands.append((name, path, []))
    rows = []
    for name, preset, extra in cands:
        if args.only and name not in args.only.split(","):
            continue
        path = "none" if preset is None else str(pathlib.Path(preset) if pathlib.Path(preset).is_absolute() else SLANG / preset)
        cmd = [str(pathlib.Path(args.exe).resolve()), "--in-dir", args.frames_dir, "--preset", path, "--out-size", args.size,
               "--frames", str(args.frames), "--hold", "12", "--write", "none"] + extra
        try:
            p = subprocess.run(cmd, capture_output=True, text=True, timeout=900)
            text = p.stdout + p.stderr
            code = p.returncode
        except subprocess.TimeoutExpired:
            text, code = "timeout", -1
        row = {"name": name, "preset": preset or "(none)", "args": extra, "exit": code}
        m = re.search(r"RESULT .*", text)
        if m:
            for k, v in re.findall(r"(\w+)=(\S+)", m.group(0)):
                row[k] = v
            if "error=" in m.group(0):
                row["error"] = m.group(0).split("error=", 1)[1][:400]
        else:
            row["error"] = text.strip()[-400:]
        hdr = re.findall(r"max=([\d.]+) nits mean=([\d.]+) nits", text)
        if hdr:
            row["max_nits"], row["mean_nits"] = hdr[-1]
        rows.append(row)
        print(json.dumps(row), flush=True)
    (out / "survey.json").write_text(json.dumps(rows, indent=1), encoding="utf-8")
    lines = ["| Preset | Loads and runs | Build time (ms) | GPU ms/frame median | p95 | wall ms/frame | Arguments |", "|---|---|---|---|---|---|---|"]
    for r in rows:
        ok = r.get("load") == "OK" and r["exit"] == 0
        note = r.get("error", "")
        if "max_nits" in r:
            note = f"max {r['max_nits']} nits, mean {r['mean_nits']} nits"
        lines.append(f"| {r['name']} | {'yes' if ok else 'NO'} | {r.get('load_ms', '')} | "
                     f"{r.get('gpu_ms_median', '')} | {r.get('gpu_ms_p95', '')} | {r.get('wall_ms_per_frame', '')} | {' '.join(r['args'])} {note} |")
    (out / "survey.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
