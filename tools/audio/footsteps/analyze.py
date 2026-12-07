"""Acoustic check of the curated footstep set (we cannot listen, so we measure).

Reads every WAV listed in curated_footsteps/MANIFEST.json and checks: 48 kHz mono 16-bit, one onset, sample peak at
most -1 dBFS, duration 0.06..1.0 s, clean ends (first and last 2 ms quiet against the peak), no DC, licence present.
Writes one CSV row per file (duration, peak, RMS, spectral centroid, low-band share, onset count) and prints the
spread per class and weight. Exit 1 when any file fails.
Usage: python -I tools/audio/footsteps/analyze.py [--csv build/agent_footsteps/analysis.csv]
"""
import argparse
import csv
import json
import pathlib
import sys
import wave

import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from common import CURATED, RATE, ROOT, read_wav16  # noqa: E402
from slice_steps import count_onsets, features  # noqa: E402

BANNED = ("soundjay", "/mixkit/", "pixabay", "freesound.org")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--csv", default=str(ROOT / "build/agent_footsteps/analysis.csv"))
    args = ap.parse_args()
    man = json.loads((CURATED / "MANIFEST.json").read_text(encoding="utf-8"))
    rows, fails = [], []
    for e in man["files"]:
        p = ROOT / e["file"]
        with wave.open(str(p), "rb") as w:
            fmt = (w.getframerate(), w.getnchannels(), w.getsampwidth())
        x, _ = read_wav16(p)
        f = features(x)
        f["onsets"] = count_onsets(x, 6.0 if e["class"] in ("water", "mud") else 10.0)
        peak = np.max(np.abs(x)) + 1e-12
        head = 20 * np.log10(np.sqrt(np.mean(x[: int(RATE * 0.002)] ** 2)) / peak + 1e-12)
        tail = 20 * np.log10(np.sqrt(np.mean(x[-int(RATE * 0.002):] ** 2)) / peak + 1e-12)
        dc = float(np.mean(x))
        why = []
        if fmt != (RATE, 1, 2): why.append(f"format {fmt}")
        if f["onsets"] != 1: why.append(f"onsets {f['onsets']}")
        if f["peak_db"] > -0.9: why.append(f"peak {f['peak_db']}")
        if not 0.06 <= f["dur"] <= 1.0: why.append(f"duration {f['dur']}")
        if tail > -30: why.append(f"tail {tail:.0f} dB")
        if head > -12: why.append(f"head {head:.0f} dB")
        if abs(dc) > 0.01: why.append(f"dc {dc:.3f}")
        if not e.get("licence") or any(b in e["source_file"] for b in BANNED): why.append("licence")
        if why:
            fails.append((e["file"], why))
        rows.append({"file": e["file"], "class": e["class"], "weight": e["weight"], **f, "head_db": round(head, 1),
                     "tail_db": round(tail, 1), "licence": e["licence"][:40], "source": e["source_file"]})
    pathlib.Path(args.csv).parent.mkdir(parents=True, exist_ok=True)
    with open(args.csv, "w", newline="", encoding="utf-8") as fh:
        w = csv.DictWriter(fh, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)
    groups = {}
    for r in rows:
        groups.setdefault((r["class"], r["weight"]), []).append(r)
    print(f"{'class/weight':22s} {'n':>3s} {'dur s (min/med/max)':>20s} {'centroid Hz (p10/med/p90)':>26s} {'low<300':>8s} {'rms dB':>7s}")
    for (c, wgt), lst in sorted(groups.items()):
        d = np.array([r["dur"] for r in lst]); ce = np.array([r["centroid"] for r in lst])
        lo = np.array([r["low"] for r in lst]); rm = np.array([r["rms_db"] for r in lst])
        print(f"{c + '/' + wgt:22s} {len(lst):3d} {d.min():6.2f}/{np.median(d):5.2f}/{d.max():5.2f} "
              f"{np.percentile(ce, 10):8.0f}/{np.median(ce):6.0f}/{np.percentile(ce, 90):6.0f} {np.median(lo):8.2f} {np.median(rm):7.1f}")
    print(f"{len(rows)} files, {len(fails)} failing")
    for f, why in fails:
        print("FAIL", f, "; ".join(why))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
