"""Measures candidate clips for the world emitters (docs/audio/WORLD_SOUNDS.md "Clips").

usage: python -I tools/audio/world/measure.py [--json OUT] FILE [FILE ...]   (paths relative to third_party/audio_library/sfx ok)

Per file (decoded by ffmpeg at 48 kHz stereo): duration, RMS and peak dBFS, crest factor, stationarity (spread of the
500 ms RMS in dB: low = an even loop), spectral centroid, the low (<200 Hz) and high (>4 kHz) energy shares, a speech
score (envelope modulation at 3-6 Hz in the 300-3400 Hz band relative to 0.5-20 Hz: voices and music score high) and
the loop seam (level step between the last and first 250 ms after the engine's 2 s crossfade, dB).
"""
import argparse, json, pathlib, subprocess, sys

import numpy as np
from scipy import signal

LIB = pathlib.Path(__file__).resolve().parents[3] / "third_party/audio_library/sfx"
RATE = 48000


def decode(path, seconds=60):
    p = pathlib.Path(path)
    if not p.exists():
        p = LIB / path
    raw = subprocess.run(["ffmpeg", "-v", "error", "-i", str(p), "-t", str(seconds), "-f", "f32le", "-ac", "2", "-ar", str(RATE), "-"],
                         capture_output=True).stdout
    return np.frombuffer(raw, dtype=np.float32).reshape(-1, 2)


def db(x):
    return 20 * np.log10(max(float(x), 1e-9))


def measure(path, seconds=60):
    x = decode(path, seconds)
    if len(x) < RATE // 2:
        return {"file": str(path), "error": "too short or undecodable"}
    m = x.mean(axis=1)
    rms = np.sqrt(np.mean(x ** 2))
    peak = np.abs(x).max()
    win = RATE // 2
    blocks = [np.sqrt(np.mean(m[i:i + win] ** 2)) for i in range(0, len(m) - win, win)]
    bdb = np.array([db(b) for b in blocks]) if blocks else np.array([db(rms)])
    f, pxx = signal.welch(m, RATE, nperseg=8192)
    tot = pxx.sum() + 1e-20
    centroid = float((f * pxx).sum() / tot)
    low = float(pxx[f < 200].sum() / tot)
    high = float(pxx[f > 4000].sum() / tot)
    # speech / music score: syllable-rate modulation of the speech band envelope
    b, a = signal.butter(4, [300 / (RATE / 2), 3400 / (RATE / 2)], "band")
    env = np.abs(signal.hilbert(signal.lfilter(b, a, m[: RATE * 30])))
    env = signal.resample_poly(env, 1, 480)  # 100 Hz
    env = env - env.mean()
    fe, pe = signal.welch(env, 100, nperseg=min(len(env), 512))
    sel = lambda lo, hi: pe[(fe >= lo) & (fe < hi)].sum()
    speech = float(sel(3, 6) / (sel(0.5, 20) + 1e-20))
    # loop seam after the engine's crossfade (make_bed: the last 2 s fade into the start)
    fade = min(2 * RATE, len(m) // 4)
    body = len(m) - fade
    t = np.arange(fade) / fade
    head = m[:fade] * np.sin(t * np.pi / 2) + m[body:body + fade] * np.cos(t * np.pi / 2)
    loop = np.concatenate([head, m[fade:body]])
    q = RATE // 4
    seam = abs(db(np.sqrt(np.mean(loop[-q:] ** 2))) - db(np.sqrt(np.mean(loop[:q] ** 2))))
    return {"file": str(path), "seconds": round(len(x) / RATE, 2), "rms_db": round(db(rms), 1), "peak_db": round(db(peak), 1),
            "crest_db": round(db(peak) - db(rms), 1), "stationarity_db": round(float(bdb.std()), 2), "centroid_hz": round(centroid),
            "low": round(low, 3), "high": round(high, 3), "speech": round(speech, 3), "seam_db": round(seam, 2)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("files", nargs="+")
    ap.add_argument("--json")
    ap.add_argument("--seconds", type=float, default=60)
    a = ap.parse_args()
    out = []
    for p in a.files:
        r = measure(p, a.seconds)
        out.append(r)
        print(json.dumps(r), flush=True)
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps(out, indent=1))


if __name__ == "__main__":
    sys.exit(main())
