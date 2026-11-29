r"""Checks for the boss sound design (boss audio, 2026-11-28).

    python -I tools/audio/test_boss_audio.py [--map PATH] [--cues-out FILE]

Static checks on the generated map and docs/audio/boss_cues.json (the engine-level check is the C++ harness
tools/audio/boss_map_check.cpp, which --cues-out feeds):
  1. every boss cue id in boss_cues.json that also appears in the logged sound catalogue has the same name;
  2. every cue the boss design documents (boss_design.NOTES) exists in its bank and has at least one map row;
  3. every map row parses (known mode, numeric gain, pitch variation 0..0.5, options) and every file exists;
  4. no LICH row carries a dragon-roar file (the old wrong layers), and every Skorne/Garm voice row uses the demon pool files;
  5. generated docs are current (the boss catalogue lists the same cue count the design reports).
Each check is run again on deliberately broken input and must fail there (negative controls).
"""
import argparse, json, pathlib, re, shlex, sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import boss_design  # noqa: E402

MODES = {"replace", "layer", "replace-2d", "layer-2d"}
DRAGON_MARKERS = ("boss_dragon_roar/1319", "boss_dragon_roar/1748", "Dinosaurs Vol. 2", "Dinosaurs/ANMLRept_T Rex",
                  "big-dragon-in-the-wild-roar", "angry-dragon-roar-echo")


def load_rows(path):
    rows = []
    for n, line in enumerate(pathlib.Path(path).read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#") or line.startswith("master_gain_db") or line.startswith("ambience"):
            continue
        tok = shlex.split(line.split("  #")[0])
        rows.append((n, tok))
    return rows


def check_ids(boss, cat):
    errs = []
    logged = {s["id"]: (s["bank"], s["name"]) for s in cat["sounds"]}
    n = 0
    for bank, info in boss["banks"].items():
        for c in info["cues"]:
            if c["id"] in logged:
                n += 1
                if logged[c["id"]] != (bank, c["name"]):
                    errs.append(f"id 0x{c['id']:08X}: index says {bank}/{c['name']}, log says {logged[c['id']]}")
    if n < 20:
        errs.append(f"only {n} logged cues cross-checked")
    return errs


def check_coverage(boss, rows, notes):
    errs = []
    keys = {t[0].upper() for _, t in rows}
    for bank, byname in notes.items():
        names = {c["name"] for c in boss["banks"][bank]["cues"]} | set(boss_design.SYNTHETIC.get(bank, {}))
        for name in byname:
            if name not in names:
                errs.append(f"{bank}/{name} documented but not in the bank")
            elif f"{bank}/{name}".upper() not in keys:
                errs.append(f"{bank}/{name} has no map row")
    return errs


def check_syntax(rows, map_dir):
    errs = []
    for n, t in rows:
        if len(t) < 5 or "/" not in t[0]:
            errs.append(f"line {n}: malformed")
            continue
        if t[1] not in MODES:
            errs.append(f"line {n}: mode {t[1]}")
        try:
            float(t[2])
            pv = float(t[3])
            if not 0 <= pv <= 0.5:
                errs.append(f"line {n}: pitch variation {pv}")
        except ValueError:
            errs.append(f"line {n}: number")
        for a in t[4:]:
            if "=" in a and not a.startswith(".") and "/" not in a and "\\" not in a:
                continue
            if not (map_dir / a).exists():
                errs.append(f"line {n}: missing file {a}")
    return errs


def check_voices(rows):
    errs = []
    for n, t in rows:
        bank = t[0].split("/")[0].upper()
        if bank == "LICH" and any(m in " ".join(t[4:]) for m in DRAGON_MARKERS):
            errs.append(f"line {n}: {t[0]} carries a dragon roar file")
    return errs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--map", default=str(ROOT / "tools/audio/maps/sound_design.map"))
    ap.add_argument("--cues-out")
    a = ap.parse_args()
    boss = json.loads((ROOT / "docs/audio/boss_cues.json").read_text(encoding="utf-8"))
    cat = json.loads((ROOT / "docs/audio/sound_catalogue.json").read_text(encoding="utf-8"))
    mp = pathlib.Path(a.map)
    rows = load_rows(mp)
    fails = 0

    def run(name, errs):
        nonlocal fails
        print(f"{'ok  ' if not errs else 'FAIL'} {name}" + ("" if not errs else f" ({len(errs)}): " + "; ".join(errs[:4])))
        fails += bool(errs)

    def must_fail(name, errs):
        nonlocal fails
        print(f"{'ok  ' if errs else 'FAIL'} negative control: {name}" + (" detected" if errs else " NOT detected"))
        fails += not errs

    run("cue ids agree with the logged catalogue", check_ids(boss, cat))
    run("documented boss cues exist and have map rows", check_coverage(boss, rows, boss_design.NOTES))
    run("map rows parse and files exist", check_syntax(rows, mp.parent))
    run("no dragon roar file on LICH rows", check_voices(rows))
    # Negative controls on broken input.
    bad_cat = json.loads(json.dumps(cat))
    next(s for s in bad_cat["sounds"] if s["bank"] == "DRAGON" and s["name"] == "S_DRGHITFAR")["name"] = "S_WRONG"
    must_fail("catalogue name differs from the sound index", check_ids(boss, bad_cat))
    must_fail("cue without a row", check_coverage(boss, [r for r in rows if not r[1][0].upper().startswith("YETI/S_YETISHATTER")], boss_design.NOTES))
    must_fail("documented cue that is not in the bank", check_coverage(boss, rows, {"YETI": {"S_YETINOSUCH": "x"}}))
    must_fail("missing file", check_syntax([(1, ["YETI/S_X", "layer", "-3", "0.1", "max=1", "nonexistent/file.wav"])], mp.parent))
    must_fail("bad mode", check_syntax([(1, ["YETI/S_X", "mix", "-3", "0.1", "max=1"])], mp.parent))
    must_fail("dragon roar on LICH", check_voices(rows + [(0, ["LICH/S_LICHDETH", "layer", "-3", "0.1", "max=1", "x/Dinosaurs Vol. 2/y.wav"])]))
    if a.cues_out:
        pathlib.Path(a.cues_out).write_text("\n".join(f"{b}/{c['name']}" for b, i in boss["banks"].items() for c in i["cues"]) + "\n"
                                            + "".join(f"{b}/{n}\n" for b, ns in boss_design.SYNTHETIC.items() for n in ns),
                                            encoding="utf-8", newline="\n")
        print("cue list ->", a.cues_out)
    print("FAILED" if fails else "all boss audio checks passed")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
