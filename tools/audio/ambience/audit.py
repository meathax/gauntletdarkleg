"""Audit of the per-level ambience design (docs/audio/AMBIENCE.md): what every level plays and whether it fits.

    python -I tools/audio/ambience/audit.py [OUT.md]      (default build/agent_ambience/audit.md)

Per level: beds (layers, files, the seconds each file really contributes, the loop cycle of each bed line = the sum of
its files' decoded lengths), spot families (pool names from levels.py), fly-bys and the room (ambverb). Per source file
(decoded through ffmpeg, only the part the engine decodes): K-less RMS, stereo width (1 - L/R correlation), spectral
centroid, low share (< 120 Hz), stationarity (std of 500 ms levels), events per minute (500 ms windows 6 dB over the
median), loop seam (level and spectral jump between the last and first 2 s, which the engine crossfades) and two
content flags: speech-like syllabic modulation (3-7 Hz in the 300-3400 Hz envelope) and bird-like narrow tonal peaks
in 2-8 kHz. Flags are hints for a closer look, not verdicts. File metrics are cached in build/agent_ambience/metrics.json.
"""
import json
import pathlib
import subprocess
import sys

import numpy as np

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE))
import levels as L  # noqa: E402
import emit as E    # noqa: E402

LIB = ROOT / "third_party/audio_library/sfx"
CACHE = ROOT / "build/agent_ambience/metrics.json"
SR = 24000


def decode(path, seconds):
    r = subprocess.run(["ffmpeg", "-v", "error", "-t", str(seconds), "-i", str(path), "-ac", "2", "-ar", str(SR),
                        "-f", "s16le", "-"], capture_output=True)
    x = np.frombuffer(r.stdout, dtype=np.int16).astype(np.float32) / 32768.0
    return x.reshape(-1, 2) if x.size >= 2 else np.zeros((1, 2), np.float32)


def full_seconds(path):
    r = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0", str(path)],
                       capture_output=True, text=True)
    try:
        return float(r.stdout.strip())
    except ValueError:
        return 0.0


def db(v):
    return 10 * np.log10(np.maximum(v, 1e-12))


def band_env(m, lo, hi, hop):
    """Band energy per hop-sized frame via FFT frames of 2*hop."""
    n = 2 * hop
    frames = (len(m) - n) // hop
    if frames < 4:
        return np.zeros(1)
    idx = np.arange(n)[None, :] + hop * np.arange(frames)[:, None]
    spec = np.abs(np.fft.rfft(m[idx] * np.hanning(n), axis=1)) ** 2
    f = np.fft.rfftfreq(n, 1 / SR)
    return spec[:, (f >= lo) & (f < hi)].sum(axis=1)


def metrics(path, seconds):
    x = decode(path, seconds)
    m = x.mean(axis=1)
    dur = len(m) / SR
    out = {"used": round(dur, 1), "full": round(full_seconds(path), 1)}
    if dur < .2:
        return out
    l, r = x[:, 0], x[:, 1]
    out["rms"] = round(float(db((m ** 2).mean())), 1)
    c = np.corrcoef(l, r)[0, 1] if l.std() > 1e-6 and r.std() > 1e-6 else 1.0
    out["width"] = round(float(1 - c), 2)
    spec = np.abs(np.fft.rfft(m[: SR * min(int(dur), 30)] if dur > 1 else m)) ** 2
    f = np.fft.rfftfreq(len(m[: SR * min(int(dur), 30)] if dur > 1 else m), 1 / SR)
    out["centroid"] = int((spec * f).sum() / max(spec.sum(), 1e-12))
    out["low"] = round(float(db(spec[f < 120].sum() / max(spec.sum(), 1e-12))), 1)
    w = SR // 2
    if dur >= 4:
        lv = db(np.array([(m[i:i + w] ** 2).mean() for i in range(0, len(m) - w, w)]))
        out["stat"] = round(float(lv.std()), 1)
        out["events_min"] = round(float((lv > np.median(lv) + 6).sum() / (dur / 60)), 1)
        # seam: the engine crossfades the last 2 s into the start
        a, b = m[: 2 * SR], m[-2 * SR:]
        sa, sb = np.abs(np.fft.rfft(a)) ** 2, np.abs(np.fft.rfft(b)) ** 2
        fb = np.fft.rfftfreq(len(a), 1 / SR)
        edges = [20, 150, 400, 1000, 2500, 6000, 12000]
        ba = np.array([sa[(fb >= edges[i]) & (fb < edges[i + 1])].sum() for i in range(6)])
        bb = np.array([sb[(fb >= edges[i]) & (fb < edges[i + 1])].sum() for i in range(6)])
        out["seam_db"] = round(float(abs(db((a ** 2).mean()) - db((b ** 2).mean()))), 1)
        out["seam_spec"] = round(float(np.abs(db(ba / ba.sum()) - db(bb / bb.sum())).mean()), 1)
        # speech-like: syllabic modulation of the voice band envelope
        env = band_env(m, 300, 3400, SR // 100)
        if len(env) > 200:
            e = np.log(env + 1e-9)
            e = e - e.mean()
            ms = np.abs(np.fft.rfft(e * np.hanning(len(e)))) ** 2
            mf = np.fft.rfftfreq(len(e), 1 / 100)
            out["speech"] = round(float(ms[(mf >= 3) & (mf < 7)].sum() / max(ms[(mf >= .5) & (mf < 20)].sum(), 1e-12)), 2)
        # bird-like: narrow tonal peaks in 2-8 kHz (250 ms frames)
        n = SR // 4
        cnt = tot = 0
        for i in range(0, len(m) - n, n):
            s = np.abs(np.fft.rfft(m[i:i + n] * np.hanning(n)))
            fs = np.fft.rfftfreq(n, 1 / SR)
            band = s[(fs >= 2000) & (fs < 8000)]
            tot += 1
            if band.size and band.max() > 12 * np.median(band) and band.max() ** 2 > 1e-4 * (s ** 2).sum() / 50:
                cnt += 1
        out["birdish"] = round(cnt / max(tot, 1), 2)
    return out


def pool_names():
    pools = {}
    for k, v in vars(L).items():
        if k.isupper() and isinstance(v, list) and v and all(isinstance(s, str) for s in v):
            pools[k] = set(v)
    return pools


def family(files, pools):
    fs = set(files)
    names = [k for k, v in pools.items() if v and v <= fs]
    # keep the largest pools that explain the files (drop pools contained in a chosen bigger one)
    names.sort(key=lambda k: -len(pools[k]))
    chosen, covered = [], set()
    for k in names:
        if not pools[k] <= covered:
            chosen.append(k)
            covered |= pools[k]
    rest = fs - covered
    return "+".join(chosen) + (f"+{len(rest)} own" if rest else "") if chosen else f"{len(fs)} own"


def main():
    out = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build/agent_ambience/audit.md"
    CACHE.parent.mkdir(parents=True, exist_ok=True)
    cache = json.loads(CACHE.read_text(encoding="utf-8")) if CACHE.exists() else {}
    pools = pool_names()
    rows, file_use = [], {}
    for lid in sorted(L.LEVELS):
        name, target, items = E.entries(lid)
        beds, spots, verb, first = [], [], None, True
        for e in items:
            if e[0] == "bed":
                cap = e[2] or (E.MAIN_MAX if first else E.LAYER_MAX)  # same lengths as emit.lines_for
                first = False
                beds.append((e[1], cap, e[3]))
                for f in e[3]:
                    m = E.CUTS.get(f, cap)
                    file_use.setdefault(f, [m, set()])
                    file_use[f][0] = max(file_use[f][0], m)
                    file_use[f][1].add(lid)
            elif e[0] == "verb":
                verb = e[1:]
            else:
                spots.append(e)
                for f in e[8]:
                    file_use.setdefault(f, [10, set()])[1].add(lid)
                    file_use[f][0] = max(file_use[f][0], e[7])
        rows.append((lid, name, target, beds, spots, verb))
    for f, (secs, _) in sorted(file_use.items()):
        key = f"{f}|{secs}"
        p = LIB / f
        if key not in cache and p.exists():
            cache[key] = metrics(p, secs)
            print("measured", f, cache[key], flush=True)
    CACHE.write_text(json.dumps(cache, indent=0), encoding="utf-8")

    def fm(f):
        return cache.get(f"{f}|{file_use[f][0]}", {})

    md = ["# Ambience audit", "", "Generated by `tools/audio/ambience/audit.py`. Beds: gain: loop seconds (the engine "
          "picks one file of a line on level entry and loops it alone; the loop is its decoded length less the 2 s "
          "crossfade; min-max over the line's files) / files. Flags: SPEECH = syllabic modulation > 0.45, BIRD = tonal "
          "2-8 kHz peaks in > 25 % of frames, SEAM = loop seam jump > 3 dB or spectral > 3 dB, SHORT = cycle < 40 s, "
          "MISSING = file not in the library.", "",
          "| id | level | beds (gain: cycle s) | spot families (n files) | fly-bys | room rt60/damp/wet | families | flags |",
          "| --- | --- | --- | --- | --- | --- | ---: | --- |"]
    flagged = {}
    for lid, name, target, beds, spots, verb in rows:
        bd, flags = [], []
        for k, (g, m, files) in enumerate(beds):
            # the engine picks one file of the line on level entry and loops it alone: the loop is that file's length
            ls = [fm(f).get("used", 0) - 2 for f in files if (LIB / f).exists()] or [0]
            bd.append(f"{g:+g}:{min(ls):.0f}-{max(ls):.0f}s/{len(files)}f")
            if min(ls) < (40 if k == 0 else 28):
                flags.append(f"SHORT bed {g:+g} ({min(ls):.0f}s loop)")
        fams = {}
        flies = []
        for s in spots:
            fam = family(s[8], pools)
            (flies if s[9] else fams.setdefault(fam, [])).append(len(s[8]))
            if s[9]:
                flies[-1] = f"{fam}({len(s[8])})"
        for f in [f for g, m, fl in beds for f in fl] + [f for s in spots for f in s[8]]:
            mt = fm(f)
            if not (LIB / f).exists():
                flags.append("MISSING " + f.rsplit("/", 1)[-1])
                continue
            tag = []
            if mt.get("speech", 0) > .45:
                tag.append("SPEECH")
            if mt.get("birdish", 0) > .25:
                tag.append("BIRD")
            if f in [x for g, m, fl in beds for x in fl] and (mt.get("seam_db", 0) > 3 or mt.get("seam_spec", 0) > 3):
                tag.append("SEAM")
            if tag:
                flagged.setdefault(f, set()).update(tag)
        famtxt = ", ".join(f"{k}({sum(v)})" for k, v in fams.items())
        vt = "/".join(str(v) for v in verb) if verb else "-"
        md.append(f"| 0x{lid:X} | {name} | {' '.join(bd)} | {famtxt} | {', '.join(flies) or '-'} | {vt} | "
                  f"{len(fams) + len(flies)} | {'; '.join(flags)} |")
    md += ["", "## Source files", "", "| file | used/full s | rms | width | centroid Hz | low dB | stat dB | ev/min | "
           "seam dB/spec | speech | birdish | levels | flags |", "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- | ---: | ---: | --- | --- |"]
    for f, (secs, lids) in sorted(file_use.items()):
        mt = fm(f)
        lv = ",".join(f"{i:X}" for i in sorted(lids)) if len(lids) < 8 else f"{len(lids)} levels"
        md.append(f"| {f[-90:]} | {mt.get('used', '-')}/{mt.get('full', '-')} | {mt.get('rms', '-')} | {mt.get('width', '-')} | "
                  f"{mt.get('centroid', '-')} | {mt.get('low', '-')} | {mt.get('stat', '-')} | {mt.get('events_min', '-')} | "
                  f"{mt.get('seam_db', '-')}/{mt.get('seam_spec', '-')} | {mt.get('speech', '-')} | {mt.get('birdish', '-')} | {lv} | "
                  f"{' '.join(sorted(flagged.get(f, [])))} |")
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(md) + "\n", encoding="utf-8")
    print("wrote", out)


if __name__ == "__main__":
    main()
