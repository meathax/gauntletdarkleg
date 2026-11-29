"""Write move plans for tools/fx/fxrun.py perform from a record's probe timeline.

A plan cuts the auto-player record at a probe time where the game state allows the move (rage band, potions,
a partner in front, an active power-up) and scripts the move with ordinary button presses. Only buttons are
pressed; rage, potions and power-ups are what the record earned by real play.

  python -I tools/fx/fxplan.py rec_war_ice4p --kinds turboA,turboB,turboC,combo,magic
writes tests/fx_replays/<record>_<kind>.json for every kind the timeline can serve and prints what it chose.
"""
from __future__ import annotations

import argparse
import json
import math
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fxrun  # noqa: E402

BANDS = {"turboA": (30, 60), "turboB": (60, 100), "turboC": (100, 1000)}
GAP = 3.0          # seconds between two players' moves in one plan
TAIL = 3.0         # traced seconds after the last move


def playing(rows, after=50.0):
    return [r for r in rows if r["state"] == 0x400F and r["t"] >= after and len(r["heroes"]) >= 1
            and all(h["state"] == 1 for h in r["heroes"])]


def hero(r, p):
    return next((h for h in r["heroes"] if h["p"] == p), None)


def clear_dir(r, p):
    """8-way stick direction (camera-relative, autoplay stick_for convention) whose heading is farthest in angle
    from every other player within 8 units; None when nobody is near."""
    me = hero(r, p)
    near = [h for h in r["heroes"] if h["p"] != p and math.dist(h["pos"], me["pos"]) < 8]
    if not near:
        return None
    yaw = r["yaw"]
    fx, fz = -math.sin(yaw), -math.cos(yaw)
    rx, rz = fz, -fx
    angs = []
    for h in near:
        dx, dz = h["pos"][0] - me["pos"][0], h["pos"][2] - me["pos"][2]
        angs.append(math.atan2(dx * rx + dz * rz, dx * fx + dz * fz))
    def gap(k):
        a = k * math.pi / 4
        return min(abs((a - b + math.pi) % (2 * math.pi) - math.pi) for b in angs)
    return fxrun.DIRS8[max(range(8), key=gap)]


def turbo_plan(rows, kind):
    lo, hi = BANDS[kind]
    best = None
    for r in playing(rows):
        ps = [h["p"] for h in r["heroes"] if lo <= h["rage"] < hi and h["weapon"] & 0x400 == 0]
        if ps and (best is None or len(ps) > len(best[1])):
            best = (r, ps)
        if best and len(best[1]) == len(r["heroes"]):
            break
    if not best:
        return None
    r, ps = best
    cut = r["t"]
    steps = []
    for i, p in enumerate(ps):
        t = round(cut + 0.2 + GAP * i, 3)
        d = clear_dir(r, p)
        if d:      # face a direction with no player in front: a partner ahead turns Fight+Turbo into a team combo
            steps.append({"at": t, "player": p + 1, "buttons": d})
            steps.append({"at": round(t + 0.25, 3), "player": p + 1, "buttons": d + "+fight+turbo", "hold": 0.35})
        else:
            steps.append({"at": t, "player": p + 1, "buttons": "fight+turbo", "hold": 0.35})
    return cut, steps, f"players {[p + 1 for p in ps]} rage {[hero(r, p)['rage'] for p in ps]}"


def combo_plan(rows, initiator=None, min_rage=60.0, after=50.0):
    for r in playing(rows, after):
        hs = r["heroes"]
        pairs = []
        used = set()
        for a in hs:
            for b in hs:
                if a["p"] == b["p"] or a["p"] in used or b["p"] in used or a["rage"] < min_rage:
                    continue
                if initiator is not None and a["class"] % 8 != initiator:
                    continue
                d = math.dist((a["pos"][0], a["pos"][2]), (b["pos"][0], b["pos"][2]))
                if 1.0 < d < 4.0 and abs(a["pos"][1] - b["pos"][1]) < 1.5:
                    pairs.append((a["p"], b["p"], d))
                    used |= {a["p"], b["p"]}
        if pairs:
            cut, steps = r["t"], []
            for i, (a, b, d) in enumerate(pairs):
                t = cut + 0.2 + GAP * i
                steps.append({"at": round(t, 3), "player": a + 1, "toward": b + 1, "hold": 0.12, "probe": cut})
                steps.append({"at": round(t + 0.12, 3), "player": a + 1, "toward": b + 1, "buttons": "fight+turbo", "hold": 0.4, "probe": cut})
            return cut, steps, f"pairs {[(a + 1, b + 1, round(d, 1)) for a, b, d in pairs]}"
    return None


MAGIC_VARIANTS = ["magic", "turbo+magic", "fight+magic"]


def magic_plan(rows, only=None):
    best = None
    for r in playing(rows):
        ps = [h["p"] for h in r["heroes"] if h["potions"] > 0]
        if ps and (best is None or len(ps) > len(best[1])):
            best = (r, ps)
        if best and len(best[1]) >= 3:
            break
    if not best:
        return None
    r, ps = best
    cut, steps = r["t"], []
    for i, p in enumerate(ps):
        v = only or MAGIC_VARIANTS[i % 3]
        t = cut + 0.2 + GAP * i
        if v == "turbo+magic":   # Turbo held first, Magic pressed while it is held (magic flag 2)
            steps.append({"at": round(t, 3), "player": p + 1, "buttons": "turbo"})
            steps.append({"at": round(t + 0.1, 3), "player": p + 1, "buttons": "turbo+magic", "hold": 0.25})
        else:
            steps.append({"at": round(t, 3), "player": p + 1, "buttons": v, "hold": 0.25})
    return cut, steps, f"players {[p + 1 for p in ps]} potions {[hero(r, p)['potions'] for p in ps]} kinds {[hero(r, p)['potion_kinds'] for p in ps]}"


def grind_plans(rec, rows):
    """One player: turbo at the cut with the rage the record earned, then stand and fight (Fight taps every 0.4 s,
    the enemies come to the player) and press Fight+Turbo again after 50, 30 and 20 s of fighting, so the rage
    passes the B and C thresholds by real hits. Alone, Fight+Turbo is never a team combo."""
    last = playing(rows)[-1]
    cut = last["t"] - 0.5
    presses = [cut + 0.3, cut + 51.0, cut + 81.0, cut + 101.0]
    steps = [{"at": round(presses[0], 3), "player": 1, "buttons": "fight+turbo", "hold": 0.35}]
    for a, b in zip(presses[:-1], presses[1:]):
        n = int((b - a - 1.5) / 0.4)
        steps.append({"at": round(a + 1.0, 3), "player": 1, "buttons": "fight", "hold": 0.15, "repeat": n, "every": 0.4})
        steps.append({"at": round(b, 3), "player": 1, "buttons": "fight+turbo", "hold": 0.35})
    windows = [[round(t - 0.3, 3), round(t + 3.5, 3)] for t in presses]
    return {"name": f"{rec}_grind", "record": rec, "cut": cut, "steps": steps, "windows": windows,
            "why": f"rage {last['heroes'][0]['rage']} at {last['t']}"}


def melee_plan(rec, rows, seconds=30.0):
    """One player fights where it stands and presses Fight+Turbo every 3 s: whenever the rage is 30+ and an enemy
    is within reach+1 / reach+2 the game picks ATTPWRACLOSE / ATTPWRAMED (else the ranged variant)."""
    last = playing(rows)[-1]
    cut = last["t"] - 0.5
    steps = []
    t = cut + 0.3
    while t < cut + seconds:
        steps.append({"at": round(t, 3), "player": 1, "buttons": "fight", "hold": 0.15, "repeat": 6, "every": 0.4})
        steps.append({"at": round(t + 2.5, 3), "player": 1, "buttons": "fight+turbo", "hold": 0.35})
        t += 3.0
    return {"name": f"{rec}_melee", "record": rec, "cut": cut, "steps": steps,
            "windows": [[round(cut, 3), round(t + 2.0, 3)]], "why": f"rage {last['heroes'][0]['rage']} at {last['t']}"}


def watch_times(rec, times):
    """No scripted press: trace the record itself around moves the auto-player made (probe actions)."""
    ws = sorted((round(t - 1.5, 3), round(t + 3.0, 3)) for t in times)
    end = math.ceil(max(b for _, b in ws) * 2) / 2 + 1.0
    return {"name": f"{rec}_watch", "record": rec, "cut": end, "steps": [], "windows": [list(w) for w in ws],
            "why": f"auto-player moves at {times}"}


def watch_plan(rows, what):
    """No scripted press: trace a stretch of the record where a power-up is active (the bot keeps playing)."""
    for r in playing(rows):
        if any(h["powers"] or h["power_flags"] or h["weapon"] for h in r["heroes"]):
            return r["t"] + 6.0, [], f"power-ups at {r['t']}: {[(h['p'] + 1, h['powers'], hex(h['power_flags']), hex(h['weapon'])) for h in r['heroes']]}"
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("record")
    ap.add_argument("--kinds", default="turboA,turboB,turboC,combo,magic")
    a = ap.parse_args()
    rows = fxrun.load_probe({"record": a.record})
    for kind in a.kinds.split(","):
        if kind in ("grind", "melee") or kind.startswith("watch="):
            plan = grind_plans(a.record, rows) if kind == "grind" else melee_plan(a.record, rows) if kind == "melee" else                 watch_times(a.record, [float(x) for x in kind[6:].split(":")])
            (fxrun.REPLAYS / f"{plan['name']}.json").write_text(json.dumps(plan, indent=1), encoding="utf-8")
            print(f"{plan['name']}.json: cut {plan['cut']} {plan['why']}")
            continue
        if kind in BANDS:
            got = turbo_plan(rows, kind)
        elif kind == "combo":
            got = combo_plan(rows)
        elif kind.startswith("combo="):          # combo=CLASS: that class starts the team combo (any rage)
            got = combo_plan(rows, int(kind.split("=")[1]), 0.0, 60.0)
        elif kind == "magic":
            got = magic_plan(rows)
        elif kind.startswith("magic_"):
            got = magic_plan(rows, {"magic_blast": "magic", "magic_ring": "turbo+magic", "magic_beam": "fight+magic"}[kind])
        else:
            got = watch_plan(rows, kind)
        if not got:
            print(f"{a.record} {kind}: nothing in the timeline serves it")
            continue
        cut, steps, why = got
        last = max([s["at"] + s.get("hold", 0) for s in steps], default=cut)
        start = cut - 0.3 if steps else cut - 6.0
        plan = {"name": f"{a.record}_{kind.replace('=', '_')}", "record": a.record, "cut": cut if steps else 1e9,
                "steps": steps, "windows": [[round(start, 3), round(last + TAIL, 3)]], "why": why}
        if not steps:
            plan["cut"] = round(cut + 0.5, 3)   # keep the record playing through the window
            plan["windows"] = [[round(cut - 6.0, 3), round(cut, 3)]]
        path = fxrun.REPLAYS / f"{a.record}_{kind}.json"
        path.write_text(json.dumps(plan, indent=1), encoding="utf-8")
        print(f"{path.name}: cut {plan['cut']} {why}")


if __name__ == "__main__":
    main()
