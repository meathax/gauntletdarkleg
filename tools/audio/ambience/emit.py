"""Turns the per-level ambience design (levels.py) into sound map lines, and calibrates each level's loudness.

    python -I tools/audio/ambience/emit.py calibrate [--passes 3] [--seconds 40]
measures every level with build/amb_tests/gdl_ambience_preview.exe (the real engine, beds and spots only) on an
ambience-only map and writes calibration.json: the per-level trim that brings it to its target RMS.
build_sound_map.py calls ambience_lines() for the full map.
"""
import json
import math
import pathlib
import re
import statistics
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE))
import levels as L  # noqa: E402

LIB = ROOT / "third_party/audio_library/sfx"
CAL = HERE / "calibration.json"
MAIN_MAX, LAYER_MAX = 90, 60  # seconds decoded per uncut bed file: main layer, other layers (docs/audio/AMBIENCE.md)
PREVIEW_EXES = ("build/amb_tests/gdl_ambience_preview.exe", "build/play-current/gdl_ambience_preview.exe")


def _cut_seconds():
    """Loop windows cut by cuts.py are decoded whole: file (relative to LIB) -> its length in seconds."""
    out = {}
    for m in LIB.glob("*/ambience_cuts/MANIFEST.json"):
        for e in json.loads(m.read_text(encoding="utf-8")):
            if e.get("kind") == "window":
                out[e["file"].split("audio_library/sfx/", 1)[1]] = math.ceil(e["seconds"])
    return out


CUTS = _cut_seconds()
MASTER = "master_gain_db -3"  # as in the full map (build_sound_map.py): it scales the ambience too
KOFFSET = 2.1  # level targets are in RMS-like dBFS; loudness target = target + KOFFSET (same average level)
BASE = 20.0                   # beds are normalised to -20 dBFS RMS: a bed at gain g plays at about g - 20 dBFS


def q(path, prefix):
    return f'"{prefix}{path}"'


def entries(level_id):
    name, pal, target, extra = L.LEVELS[level_id]
    return name, target, L.P[pal] + extra


def lines_for(scope, items, trim, prefix, missing, lengths=None):
    out = []
    first_bed = True
    verbs = [e for e in items if e[0] == "verb"]
    items = [e for e in items if e[0] != "verb" or e is verbs[-1]]  # a level's own verb overrides its palette's
    for e in items:
        if e[0] == "bed":
            _, gain, max_s, files = e
            ok = [f for f in files if (LIB / f).exists()]
            missing.update(f for f in files if f not in ok)
            if not ok:
                continue
            cap = max_s or (MAIN_MAX if first_bed else LAYER_MAX)
            first_bed = False
            own = {f: CUTS.get(f, cap) for f in ok}  # a loop window plays whole; other recordings up to the cap
            if lengths is not None:
                for f in ok:
                    lengths[f] = max(lengths.get(f, 0), own[f])
                own = {f: lengths[f] for f in ok}  # one decoded length per file: shared clips decode once
            m = max(own.values())
            out.append(f"ambience {scope} {gain + trim:.1f} max={m} " + " ".join(q(f, prefix) for f in ok))
        elif e[0] == "verb":
            out.append(f"ambverb {scope} {e[1]} {e[2]} {e[3]}")
        else:
            _, gain, lo, hi, near, far, pitch, max_s, files, move = e
            ok = [f for f in files if (LIB / f).exists()]
            missing.update(f for f in files if f not in ok)
            if ok:
                mv = f" move={move}" if move else ""
                out.append(f"ambspot {scope} {gain + trim:.1f} {lo} {hi} {near} {far} pitch={pitch} max={max_s}{mv} "
                           + " ".join(q(f, prefix) for f in ok))
    return out


def load_cal():
    return json.loads(CAL.read_text(encoding="utf-8")) if CAL.exists() else {}


def ambience_lines(prefix="../../../third_party/audio_library/sfx/", cal=None):
    lengths = {}
    _ambience_lines(prefix, cal, lengths)          # pass 1: the longest length each file is used at
    return _ambience_lines(prefix, cal, lengths)   # pass 2: every use of a file asks for that length


def _ambience_lines(prefix, cal, lengths):
    cal = load_cal() if cal is None else cal
    missing = set()
    out = ["# Ambience per level (tools/audio/ambience/levels.py, calibrated by emit.py): beds crossfade in on level entry,",
           "# spots are one-shots placed around the listener. ambience SCOPE GAIN max=S FILE...; ambspot SCOPE GAIN MIN MAX NEAR FAR ..."]
    trims = {}
    for lid in sorted(L.LEVELS):
        name, target, items = entries(lid)
        trim = cal.get(f"0x{lid:X}", target + BASE - 3.0)
        trims[lid] = trim
        out.append(f"# 0x{lid:X} {name}")
        out += lines_for(f"L0x{lid:X}", items, trim, prefix, missing, lengths)
    for realm, pal in L.REALMS.items():  # fallbacks for level ids the table does not name
        ts = [t for lid, t in trims.items() if lid >> 8 == realm] or list(trims.values())
        out.append(f"# realm {realm} fallback")
        out += lines_for(str(realm), L.P[pal], statistics.median(ts), prefix, missing, lengths)
    out.append("# default")
    out += lines_for("default", L.P[L.DEFAULT], statistics.median(trims.values()), prefix, missing, lengths)
    out.append("# Dynamic realm weather layers (W1=rain, W2=blizzard, W3=embers, W4=sandstorm; outdoor only when active)")
    for wkind in sorted(L.WEATHER_BEDS):
        out += lines_for(f"W{wkind}", L.WEATHER_BEDS[wkind], 0.0, prefix, missing, lengths)
    th_gain, th_pitch, th_max, th_files = L.WEATHER_THUNDER
    th_ok = [f for f in th_files if (LIB / f).exists()]
    missing.update(f for f in th_files if f not in th_ok)
    if th_ok:
        out.append(f"WEATHER/THUNDER layer {th_gain:.1f} {th_pitch} max={th_max} " + " ".join(q(f, prefix) for f in th_ok))
    return out, sorted(missing)


def calibrate(passes, seconds):
    exe = next((ROOT / x for x in PREVIEW_EXES if (ROOT / x).exists()), ROOT / PREVIEW_EXES[0])
    tmp = ROOT / "build/amb_preview"
    tmp.mkdir(parents=True, exist_ok=True)
    cal = load_cal()
    ids = sorted(L.LEVELS)
    for p in range(passes):
        lines, missing = ambience_lines(prefix=str(LIB).replace("\\", "/") + "/", cal=cal)
        if missing:
            print("MISSING", *missing, sep="\n  ")
        mp = tmp / "ambience_only.map"
        mp.write_text(MASTER + "\n" + "\n".join(lines) + "\n", encoding="utf-8", newline="\n")
        r = subprocess.run([str(exe), str(mp), ",".join(f"0x{i:X}" for i in ids), str(seconds), ""],
                           capture_output=True, text=True, encoding="utf-8")
        if r.returncode:
            sys.exit(r.stderr)
        worst = 0.0
        for m in re.finditer(r"level 0x([0-9A-F]+) rms (-?[\d.]+) dBFS peak (-?[\d.]+) dBFS spots (\d+) lufs (-?[\d.]+)", r.stdout):
            lid, rms = int(m.group(1), 16), float(m.group(5)) - KOFFSET  # K-weighted loudness, on the target scale
            target = L.LEVELS[lid][2]
            cur = cal.get(f"0x{lid:X}", target + BASE - 3.0)
            cal[f"0x{lid:X}"] = round(cur + (target - rms) * .9, 1)
            worst = max(worst, abs(target - rms))
            if p == passes - 1:
                print(f"0x{lid:X} {L.LEVELS[lid][0]:<32} rms {rms:6.1f} target {target} peak {m.group(3)} spots {m.group(4)}")
        print(f"pass {p + 1}: worst error {worst:.1f} dB", flush=True)
        CAL.write_text(json.dumps(cal, indent=1, sort_keys=True) + "\n", encoding="utf-8", newline="\n")


if __name__ == "__main__":
    if len(sys.argv) > 2 and sys.argv[1] == "preview-map":  # ambience-only map with absolute paths, for the preview tool
        lines, missing = ambience_lines(prefix=str(LIB).replace("\\", "/") + "/")
        pathlib.Path(sys.argv[2]).write_text(MASTER + "\n" + "\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    elif len(sys.argv) > 1 and sys.argv[1] == "calibrate":
        a = sys.argv
        calibrate(int(a[a.index("--passes") + 1]) if "--passes" in a else 3, float(a[a.index("--seconds") + 1]) if "--seconds" in a else 40)
    else:
        lines, missing = ambience_lines()
        print("\n".join(lines))
        if missing:
            print("MISSING", *missing, sep="\n  ", file=sys.stderr)
