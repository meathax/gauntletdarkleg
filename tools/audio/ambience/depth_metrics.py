"""Depth metrics for ambience previews (docs/audio/AMBIENCE.md): how wide, how moving and how alive a soundscape is.

    python -I tools/audio/ambience/depth_metrics.py DIR_A [DIR_B]

For each level_XXX.wav (gdl_ambience_preview output; the first 3 s fade-in skipped):
  width   1 - L/R correlation of the side-heavy band (0 = mono, about 1 = fully decorrelated)
  pan     spread of the left-right balance over 250 ms windows (dB, std): sounds moving or placed around you
  motion  spread of the level over 500 ms windows (dB, std): swells, events and fly-bys instead of a flat wash
  events  250 ms windows more than 6 dB above the running median (distinct things happening), per minute
  low     share of energy below 120 Hz (dB re total): the weight of the undertone
With two folders, prints A, B and B - A per level.
"""
import pathlib
import sys
import wave

import numpy as np


def load(p):
    with wave.open(str(p), "rb") as w:
        x = np.frombuffer(w.readframes(w.getnframes()), dtype=np.int16).astype(np.float64) / 32768.0
        rate = w.getframerate()
    x = x.reshape(-1, 2)[int(3 * rate):]
    return x, rate


def metrics(p):
    x, rate = load(p)
    l, r = x[:, 0], x[:, 1]
    width = 1.0 - float(np.corrcoef(l, r)[0, 1])
    w = int(.25 * rate)
    n = len(l) // w
    el = np.array([np.mean(l[i * w:(i + 1) * w] ** 2) for i in range(n)]) + 1e-12
    er = np.array([np.mean(r[i * w:(i + 1) * w] ** 2) for i in range(n)]) + 1e-12
    pan = float(np.std(10 * np.log10(el / er)))
    lvl = 10 * np.log10((el + er) / 2)
    lvl2 = lvl[: n // 2 * 2].reshape(-1, 2).mean(axis=1)
    motion = float(np.std(lvl2))
    med = np.array([np.median(lvl[max(0, i - 40):i + 1]) for i in range(n)])
    events = float(np.sum(lvl > med + 6) / (n * .25 / 60))
    spec = np.abs(np.fft.rfft((l + r) / 2)) ** 2
    f = np.fft.rfftfreq(len(l), 1 / rate)
    low = float(10 * np.log10(spec[f < 120].sum() / spec.sum()))
    return dict(width=width, pan=pan, motion=motion, events=events, low=low)


def main():
    a = pathlib.Path(sys.argv[1])
    b = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else None
    keys = ["width", "pan", "motion", "events", "low"]
    print("level      " + "".join(f"{k:>22}" for k in keys))
    tot = {k: [] for k in keys}
    for p in sorted(a.glob("level_*.wav")):
        ma = metrics(p)
        if b and (b / p.name).exists():
            mb = metrics(b / p.name)
            print(f"{p.stem:<11}" + "".join(f"{ma[k]:7.2f} ->{mb[k]:6.2f} ({mb[k] - ma[k]:+5.2f})" for k in keys))
            for k in keys:
                tot[k].append(mb[k] - ma[k])
        else:
            print(f"{p.stem:<11}" + "".join(f"{ma[k]:22.2f}" for k in keys))
    if b:
        print("mean change" + "".join(f"{np.mean(tot[k]):+22.2f}" for k in keys))


if __name__ == "__main__":
    main()
