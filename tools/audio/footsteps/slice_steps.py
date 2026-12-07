"""Footstep slicer: cuts walking sequences and one-shot files from the library into clean single-step one-shots.

For every source in SOURCES (sources.py): decode to 48 kHz mono, find the steps on a 5 ms energy envelope (peaks with
enough prominence and at least `gap` apart), cut each one from the quiet point before its heel to its natural decay
(or the next step), add a short pre-roll and a cosine fade, then reject slices that are clipped, noisy (low peak to
floor ratio), too quiet against the file's other steps, cut short by the next step, or that carry a second hit.
Survivors are measured (duration, peak, RMS, spectral centroid, low-band share, onset count on the written file),
outliers per class are dropped (robust z-score), and the best per source are written to
third_party/audio_library/sfx/curated_footsteps/<class>/<weight>/<name>.wav (48 kHz mono 16-bit) with
curated_footsteps/MANIFEST.json (source file, licence, attribution and measurements for every output).

Usage: python -I tools/audio/footsteps/slice_steps.py [--only CLASS ...] [--report build/agent_footsteps/report.json]
"""
import argparse
import json
import pathlib
import re
import shutil
import sys

import numpy as np
from scipy.signal import butter, find_peaks, resample_poly, sosfiltfilt

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from common import CURATED, RATE, ROOT, SFX, decode, licence_for, licence_table, rel, write_wav16  # noqa: E402
from sources import CLASSES, SOURCES  # noqa: E402

HOP = int(RATE * 0.005)        # 5 ms envelope hop
HP = butter(2, 35, "highpass", fs=RATE, output="sos")


def envelope_db(x):
    n = len(x) // HOP
    if n < 4:
        return np.full(max(n, 1), -120.0)
    fr = x[: n * HOP].reshape(n, HOP)
    rms = np.sqrt(np.mean(fr * fr, axis=1) + 1e-14)
    # 10 ms smoothing (two hops) keeps transients sharp but removes single-sample spikes
    rms = np.convolve(rms, [0.5, 0.5], mode="same")
    return 20 * np.log10(rms + 1e-12)


def clipped(raw, a, b):
    seg = np.abs(raw[a:b]) >= 0.995
    if not seg.any():
        return False
    # a run of 3+ consecutive samples at full scale
    run = np.convolve(seg.astype(np.int8), np.ones(3, np.int8), mode="valid")
    return bool((run >= 3).any())


def count_onsets(x, rel_db=10.0, sep=0.12):
    """Strong hits in a slice: envelope peaks within rel_db of the loudest, at least `sep` s apart."""
    env = envelope_db(x)
    if len(env) < 3:
        return 1
    top = env.max()
    pk, _ = find_peaks(env, height=top - rel_db, prominence=8.0, distance=max(1, int(sep / 0.005)))
    return max(1, len(pk))


def features(x, dbl=10.0):
    peak = float(np.max(np.abs(x)) + 1e-12)
    rms = float(np.sqrt(np.mean(x * x)) + 1e-12)
    head = x[: int(RATE * 0.15)]
    spec = np.abs(np.fft.rfft(head * np.hanning(len(head)), n=8192)) ** 2
    f = np.fft.rfftfreq(8192, 1 / RATE)
    tot = spec.sum() + 1e-18
    return {
        "dur": round(len(x) / RATE, 4),
        "peak_db": round(20 * np.log10(peak), 2),
        "rms_db": round(20 * np.log10(rms), 2),
        "centroid": round(float((spec * f).sum() / tot), 1),
        "low": round(float(spec[f < 300].sum() / tot), 4),
        "onsets": count_onsets(x, dbl),
    }


def condition(x):
    """Loudest 50 ms window to -20 dBFS RMS, sample peak at most -1 dBFS."""
    w = int(RATE * 0.05)
    if len(x) > w:
        c = np.cumsum(np.concatenate([[0.0], x * x]))
        loud = np.sqrt((c[w:] - c[:-w]).max() / w)
    else:
        loud = np.sqrt(np.mean(x * x))
    g = 10 ** (-20 / 20) / max(loud, 1e-9)
    g = min(g, 10 ** (-1 / 20) / max(np.max(np.abs(x)), 1e-9))
    return x * g


def fade(x, fin=0.003, fout=None):
    x = x.copy()
    a = max(1, int(RATE * fin))
    x[:a] *= 0.5 - 0.5 * np.cos(np.linspace(0, np.pi, a))
    b = int(RATE * (fout if fout else max(0.03, 0.25 * len(x) / RATE)))
    b = min(b, len(x) - a)
    if b > 1:
        x[-b:] *= 0.5 + 0.5 * np.cos(np.linspace(0, np.pi, b))
    return x


def cut_steps(path, spec, log):
    """Candidate one-shots of one source file: list of (audio, info)."""
    raw = decode(path)
    if raw.size < RATE * 0.05:
        return []
    # 50 ms of silence around the file: one-shots that start on their transient still show a peak (not an edge)
    pad = np.zeros(int(RATE * 0.05))
    raw = np.concatenate([pad, raw, pad])
    x = sosfiltfilt(HP, raw)
    env = envelope_db(x)
    pf = len(pad) // HOP
    floor = float(np.percentile(env[pf:-pf] if len(env) > 3 * pf else env, 5))
    env[:pf] = np.minimum(env[:pf], floor)
    env[-pf:] = np.minimum(env[-pf:], floor)
    top = float(env.max())
    gap = spec.get("gap", 0.22)
    pk, props = find_peaks(env, prominence=spec.get("prom", 10.0), distance=max(1, int(gap / 0.005)),
                           height=max(top - spec.get("range", 26.0), floor + 12.0))
    if not len(pk):
        return []
    heights = env[pk]
    ref = float(np.percentile(heights, 90))
    starts = []
    for p in pk:
        lo = max(0, p - int(0.25 / 0.005))
        local = float(env[lo:p + 1].min())
        thr = max(local + 6.0, env[p] - 30.0)
        s = p
        back = max(0, p - int(spec.get("attack", 0.15) / 0.005))
        while s > back and env[s - 1] > thr:
            s -= 1
        starts.append(s)
    out = []
    maxlen = spec.get("max", 0.55)
    for i, p in enumerate(pk):
        why = None
        s = starts[i]
        nxt = starts[i + 1] if i + 1 < len(pk) else len(env)
        # natural end: the envelope settles near the local floor or 42 dB under the peak for 20 ms
        stop_db = max(floor + 4.0, env[p] - spec.get("decay", 42.0))
        e = p
        limit = min(nxt - 1, p + int(maxlen / 0.005), len(env) - 1)
        while e < limit and not (env[e] <= stop_db and env[min(e + 4, len(env) - 1)] <= stop_db + 2):
            e += 1
        tail_rel = env[e] - env[p]
        if env[p] < ref - spec.get("quiet", 18.0):
            why = "quiet"
        elif env[p] - floor < spec.get("snr", 24.0):
            why = "noisy"
        elif e >= limit and tail_rel > -spec.get("tail", 22.0):
            why = "truncated"
        a = max(0, s * HOP - int(RATE * spec.get("pre", 0.006)))
        b = min(len(x), (e + 1) * HOP)
        if why is None and clipped(raw, a, b):
            why = "clipped"
        if why is None and (b - a) < RATE * spec.get("min", 0.07):
            why = "short"
        if why is None:
            seg = x[a:b]
            if count_onsets(seg, spec.get("dbl", 10.0)) > 1:
                why = "double"
        if why:
            log.append({"file": rel(path), "t": round(max(0.0, p * 0.005 - 0.05), 3), "reject": why})
            continue
        seg = fade(x[a:b], fin=spec.get("fin", 0.003))
        info = {"t": round(max(0.0, a / RATE - 0.05), 3), "snr": round(float(env[p] - floor), 1), "tail": round(float(tail_rel), 1),
                "level": round(float(env[p] - ref), 1)}
        out.append((seg, info))
    return out


def derive(seg, spec):
    """Optional processing for derived classes (giant: pitched down + own sub thump; skitter: pitched up)."""
    pitch = spec.get("pitch")
    if pitch:
        up, down = pitch
        seg = resample_poly(seg, down, up)  # play back at up/down speed: down>up lowers pitch
    if spec.get("thump"):
        n = int(RATE * 0.18)
        t = np.arange(n) / RATE
        f0 = 52.0
        th = np.sin(2 * np.pi * (f0 * t - 18.0 * t * t)) * np.exp(-t / 0.05) * (1 - np.exp(-t / 0.002))
        th *= 0.45 * np.max(np.abs(seg)) / max(np.max(np.abs(th)), 1e-9)
        if len(th) > len(seg):
            seg = np.concatenate([seg, np.zeros(len(th) - len(seg))])
        seg = seg.copy()
        seg[: len(th)] += th
    if spec.get("lowpass"):
        seg = sosfiltfilt(butter(2, spec["lowpass"], "lowpass", fs=RATE, output="sos"), seg)
    return fade(seg, fin=0.002, fout=max(0.03, 0.3 * len(seg) / RATE))


def robust_z(v):
    v = np.asarray(v, float)
    med = np.median(v)
    mad = np.median(np.abs(v - med)) * 1.4826 + 1e-9
    return (v - med) / mad


def slug(s):
    return re.sub(r"[^a-z0-9]+", "_", s.lower()).strip("_")[:40]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", nargs="*", help="classes to rebuild (default all)")
    ap.add_argument("--report", default=str(ROOT / "build/agent_footsteps/report.json"))
    ap.add_argument("--dry-run", action="store_true", help="measure and report, write nothing under curated_footsteps")
    args = ap.parse_args()
    table = licence_table()
    only = set(args.only or CLASSES)
    man_path = CURATED / "MANIFEST.json"
    old = json.loads(man_path.read_text(encoding="utf-8")) if man_path.exists() else {"files": []}
    keep = [e for e in old.get("files", []) if e["class"] not in only]
    rejects, cands = [], {}
    for spec in SOURCES:
        if spec["class"] not in only:
            continue
        files = sorted(set(SFX.glob(spec["glob"])))
        if not files:
            print("NO FILES:", spec["glob"])
        for f in files:
            if f.suffix.lower() not in (".wav", ".flac", ".ogg", ".mp3", ".aiff", ".aif"):
                continue
            lic = licence_for(f, table)
            if not lic or "soundjay" in rel(f) or "/mixkit/" in rel(f):
                print("NO LICENCE / EXCLUDED:", rel(f))
                continue
            got = cut_steps(f, spec, rejects)
            for seg, info in got:
                if spec.get("derive"):
                    seg = derive(seg, spec["derive"])
                seg = condition(seg)
                feat = features(seg, spec.get("dbl", 10.0))
                if feat["onsets"] != 1:
                    rejects.append({"file": rel(f), "t": info["t"], "reject": "double-final"})
                    continue
                cands.setdefault(spec["class"], []).append(
                    {"seg": seg, "spec": spec, "src": f, "lic": lic, **info, **feat})
    manifest = list(keep)
    report = {"rejects": rejects, "classes": {}}
    for cls in sorted(cands):
        c = cands[cls]
        # robust outlier rejection on spectral centroid (log), low-band share and duration within the class
        zc = robust_z(np.log([e["centroid"] for e in c]))
        zl = robust_z([e["low"] for e in c])
        zd = robust_z([e["dur"] for e in c])
        lim = CLASSES[cls].get("z", 3.0)
        ok = []
        for e, a, b, d in zip(c, zc, zl, zd):
            if max(abs(a), abs(b), abs(d)) > lim:
                rejects.append({"file": rel(e["src"]), "t": e["t"], "reject": f"outlier z={max(abs(a), abs(b), abs(d)):.1f}"})
            else:
                ok.append(e)
        # per source file keep the best (cleanest, then loudest-in-file) up to its cap
        by_src = {}
        for e in ok:
            by_src.setdefault((str(e["src"]), e["spec"]["glob"]), []).append(e)
        chosen = []
        for (_, _), lst in by_src.items():
            cap = lst[0]["spec"].get("take", 8)
            lst.sort(key=lambda e: (-(e["snr"] + 0.5 * min(0, -e["tail"] - 30) + 0.3 * e["level"])))
            # spread picks over the file rather than taking neighbours only
            lst = sorted(lst[: cap * 2], key=lambda e: e["t"])
            step = max(1, len(lst) // cap) if len(lst) > cap else 1
            chosen += lst[::step][:cap]
        # weight: from the source spec, or by low-band share tertile within the class for "auto"
        autos = [e for e in chosen if e["spec"].get("weight", "auto") == "auto"]
        if autos:
            q1, q2 = np.percentile([e["low"] for e in autos], [33.3, 66.7])
            for e in autos:
                e["weight"] = "heavy" if e["low"] >= q2 else ("soft" if e["low"] < q1 else "light")
        for e in chosen:
            e.setdefault("weight", e["spec"].get("weight", "light") if e["spec"].get("weight") != "auto" else "light")
        cap_total = CLASSES[cls].get("cap", 40)
        if len(chosen) > cap_total:  # keep the most typical of the class
            zc2 = robust_z(np.log([e["centroid"] for e in chosen]))
            order = np.argsort(np.abs(zc2))
            chosen = [chosen[i] for i in sorted(order[:cap_total])]
        cls_dir = CURATED / cls
        if not args.dry_run and cls_dir.exists():
            shutil.rmtree(cls_dir)
        counters = {}
        rows = []
        for e in chosen:
            srcname = slug(e["src"].stem)
            k = counters.get((e["weight"], srcname), 0) + 1
            counters[(e["weight"], srcname)] = k
            out = cls_dir / e["weight"] / f"{srcname}_{k:02d}.wav"
            if not args.dry_run:
                write_wav16(out, e["seg"])
            row = {"file": rel(out), "class": cls, "weight": e["weight"], "source_file": rel(e["src"]),
                   "source_time_s": e["t"], "processing": e["spec"].get("note", "sliced single step, 35 Hz high-pass, "
                   "3 ms fade-in, cosine fade-out, loudest 50 ms at -20 dBFS RMS, peak <= -1 dBFS"),
                   "licence": e["lic"]["licence"], "licence_url": e["lic"]["licence_url"],
                   "attribution_text": e["lic"]["attribution_text"], "source_url": e["lic"]["url"],
                   "source_title": e["lic"]["title"],
                   "measure": {k2: e[k2] for k2 in ("dur", "peak_db", "rms_db", "centroid", "low", "onsets", "snr", "tail")}}
            rows.append(row)
        manifest += rows
        ws = {}
        for r in rows:
            ws.setdefault(r["weight"], []).append(r)
        summ = {"count": len(rows), "by_weight": {w: len(v) for w, v in ws.items()},
                "sources": sorted({r["source_file"] for r in rows})}
        for key in ("dur", "centroid", "low", "rms_db"):
            v = np.array([r["measure"][key] for r in rows]) if rows else np.zeros(1)
            summ[key] = {"min": round(float(v.min()), 3), "median": round(float(np.median(v)), 3), "max": round(float(v.max()), 3)}
        report["classes"][cls] = summ
        print(f"{cls:13s} {len(rows):3d}  " + " ".join(f"{w}:{n}" for w, n in sorted(summ['by_weight'].items())) +
              f"  dur {summ['dur']['min']:.2f}-{summ['dur']['max']:.2f}  centroid {summ['centroid']['min']:.0f}-"
              f"{summ['centroid']['median']:.0f}-{summ['centroid']['max']:.0f} Hz  sources {len(summ['sources'])}")
    if not args.dry_run:
        man = {"about": "Curated single-step footstep and locomotion one-shots for the GDL PC port, cut by "
                        "tools/audio/footsteps/slice_steps.py from the sources listed per file (each keeps its source "
                        "licence; processed derivatives, shipped only packed inside game data).",
               "format": "WAV 48 kHz mono 16-bit", "files": sorted(manifest, key=lambda r: r["file"])}
        man_path.parent.mkdir(parents=True, exist_ok=True)
        man_path.write_text(json.dumps(man, indent=1, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
    import collections
    report["reject_counts"] = dict(collections.Counter(r["reject"].split(" ")[0] for r in rejects))
    pathlib.Path(args.report).parent.mkdir(parents=True, exist_ok=True)
    pathlib.Path(args.report).write_text(json.dumps(report, indent=1), encoding="utf-8")
    print("rejects:", report["reject_counts"])


if __name__ == "__main__":
    main()
