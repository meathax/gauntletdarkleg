"""Headless effect-trace harness (docs/effect_trace.md, tools/fx/README.md).

  record   play with the auto-player (buttons only, no RAM-writing assists), save its pad changes as a plain
           input replay and a probe timeline (players' class, rage, potions, power-ups, positions, camera yaw)
  perform  materialise a move plan (recorded prefix + scripted moves) into one deterministic input replay, run
           it headless, dump guest RAM every frame inside the plan's windows and trace what is drawn
  capture  run a plan's replay to given board seconds and save the genuine arcade scanout there as PNG
  summary  per-move report (moves.json) from a trace

Every run is a headless diagnostic run (no window, no audio device): native boot from the player's disk and
ROM archive, MAME interpreter instruction costs, the auto-player module only as a RAM reader (players 0).
No run writes guest RAM. All times are board seconds (CPU cycles / 250e6) from the start of the run.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
WT = HERE.parents[1]
sys.path.insert(0, str(HERE))
import fxdisk  # noqa: E402
import fxtrace  # noqa: E402

MAIN = fxdisk.MAIN
HZ = 250_000_000
BUTTONS = {"up": 1, "down": 2, "left": 4, "right": 8, "fight": 16, "magic": 32, "turbo": 64, "start": 128, "coin": 256}
DIRS8 = ["up", "up+right", "right", "down+right", "down", "down+left", "left", "up+left"]
DEFAULT_EXE = WT / "ready" / "GauntletDL.exe"
SETTINGS = WT / "tests" / "fx_replays" / "fx_settings.ini"
REPLAYS = WT / "tests" / "fx_replays"
G_CUR_CAMERA, G_CAMERAS = 0x8021CF04, 0x8022C290


def mask(spec) -> int:
    if isinstance(spec, int):
        return spec
    m = 0
    for part in str(spec).replace(" ", "").split("+"):
        if part and part != "none":
            m |= BUTTONS[part]
    return m


def launch(exe: Path, out: Path, replay: Path, seconds: float, env_extra: dict, frame_capture: Path | None = None):
    """One headless diagnostic run. Returns (returncode, host seconds)."""
    cmd = [str(exe), "--mame-interpreter-costs", "--dispatch-exceptions", "--steps", "18446744073709551615",
           "--cycle-budget", str(int(seconds * HZ)), "--disk", str(MAIN / "roms/gauntdl.img"),
           "--native-boot", "--elf-from-disk", "--rom-zip", str(MAIN / "roms/gauntdl.zip"),
           "--settings", str(SETTINGS), "--input-replay", str(replay), "--input-replay-audit", str(out / "input_audit.json"),
           "--audio-capture", str(out / "audio.gdlpcm"), "--audio-capture-frames", str(int(seconds * 50000) + 50000)]
    if frame_capture:
        cmd += ["--frame-capture", str(frame_capture)]
    env = {k: v for k, v in os.environ.items() if not k.startswith("GDL_")}
    env.update(GDL_NO_MESSAGE_BOX="1")
    env.update(env_extra)
    (out / "command.json").write_text(json.dumps({"cmd": cmd, "env": {k: v for k, v in env.items() if k.startswith("GDL_")}}, indent=1), encoding="utf-8")
    t = time.perf_counter()
    with open(out / "stdout.log", "w", encoding="utf-8") as so, open(out / "stderr.log", "w", encoding="utf-8") as se:
        rc = subprocess.run(cmd, cwd=str(out), stdout=so, stderr=se, env=env).returncode
    try:
        (out / "audio.gdlpcm").unlink()
    except FileNotFoundError:
        pass
    stop = [l for l in (out / "stdout.log").read_text(encoding="utf-8", errors="replace").splitlines() if l.startswith("STOP")]
    if rc != 2 or not stop or "cycle_slice" not in stop[0]:
        print(f"warning: run in {out} ended with exit {rc}: {stop[:1]}", file=sys.stderr)
    return rc, time.perf_counter() - t


def times_csv(windows, step):
    ts = []
    for a, b in windows:
        t = a
        while t <= b + 1e-9:
            ts.append(round(t, 4))
            t += step
    return ",".join(f"{t:g}" for t in sorted(set(ts)))


def camera_yaw(s):
    return s.f32(G_CAMERAS + 0x140 * (s.u32(G_CUR_CAMERA) % 6) + 0x80)


def probe_summary(dump_dir: Path, out: Path):
    rows = []
    for p in sorted(dump_dir.glob("t_*.bin"), key=fxtrace.image_time):
        data = p.read_bytes()
        s = fxtrace.Ram(data)
        heroes = [fxtrace.hero(s, i) for i in range(4)]
        rows.append({"t": fxtrace.image_time(p), "frame": s.u32(fxtrace.G_FRAME), "state": s.u32(fxtrace.G_STATE),
                     "level": s.u32(fxtrace.G_LEVEL), "yaw": round(camera_yaw(s), 4),
                     "sha1": hashlib.sha1(data).hexdigest(),
                     "heroes": [{k: h[k] for k in ("p", "class", "state", "action", "rage", "health", "potions", "potion_kinds",
                                                     "power_flags", "flags_f8", "weapon", "powers", "pos")} for h in heroes if h["state"] > 0]})
        p.unlink()
    for p in dump_dir.glob("state_*.bin"):
        p.unlink()
    with out.open("w", encoding="utf-8") as f:
        for r in rows:
            f.write(json.dumps(r, separators=(",", ":")) + "\n")
    return rows


# ---------------------------------------------------------------- record
def cmd_record(a):
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=False)
    bot = {"players": a.players, "char_steps": (a.cls - 6) % 8, "realm": a.realm, "goal": a.goal}
    bot.update(json.loads(a.bot_extra or "{}"))
    (out / "bot.json").write_text(json.dumps(bot), encoding="utf-8")
    empty = out / "empty.inputs"
    empty.write_text("GDL_INPUT_REPLAY_V1\n", encoding="utf-8")
    probes = [(a.probe_from, a.seconds - 0.5)]
    env = {"GDL_AUTOPLAY": str(out / "bot.json"), "GDL_AUTOPLAY_LOG": str(out / "bot.log"),
           "GDL_AUTOPLAY_RECORD": str(out / "record.inputs"), "GDL_AUTOPLAY_DUMP": str(out / "dumps"),
           "GDL_AUTOPLAY_DUMP_AT": times_csv(probes, a.probe_step)}
    rc, dt = launch(Path(a.exe), out, empty, a.seconds, env)
    rows = probe_summary(out / "dumps", out / "probe.jsonl")
    shutil.rmtree(out / "dumps", ignore_errors=True)
    if a.save:
        REPLAYS.mkdir(parents=True, exist_ok=True)
        shutil.copy2(out / "record.inputs", REPLAYS / f"{a.save}.inputs")
        shutil.copy2(out / "probe.jsonl", REPLAYS / f"{a.save}.probe.jsonl")
    playing = [r for r in rows if r["state"] == 0x400F]
    print(f"record: exit {rc}, {dt:.0f} s host, {len(rows)} probes, {len(playing)} in play; classes "
          f"{sorted({h['class'] for r in playing for h in r['heroes']})}")


# ---------------------------------------------------------------- plans
def load_probe(plan):
    path = REPLAYS / f"{plan['record']}.probe.jsonl"
    return [json.loads(l) for l in path.read_text(encoding="utf-8").splitlines() if l.strip()]


def probe_at(rows, t):
    best = min(rows, key=lambda r: abs(r["t"] - t))
    if abs(best["t"] - t) > 0.26:
        raise SystemExit(f"no probe within 0.25 s of {t} (nearest {best['t']})")
    return best


def facing_dir(probe, p, q):
    """8-way stick sector that walks player p toward player q (runtime/autoplay.cpp stick_for)."""
    hp = next(h for h in probe["heroes"] if h["p"] == p)
    hq = next(h for h in probe["heroes"] if h["p"] == q)
    dx, dz = hq["pos"][0] - hp["pos"][0], hq["pos"][2] - hp["pos"][2]
    yaw = probe["yaw"]
    fx, fz = -math.sin(yaw), -math.cos(yaw)
    rx, rz = fz, -fx
    ang = math.atan2(dx * rx + dz * rz, dx * fx + dz * fz)
    return DIRS8[round(ang / (math.pi / 4)) % 8], math.hypot(dx, dz)


def materialise(plan) -> tuple[str, list]:
    """Recorded rows before the cut, a release of every player at the cut, then the plan's steps."""
    cut = int(plan["cut"] * HZ)
    lines = (REPLAYS / f"{plan['record']}.inputs").read_text(encoding="utf-8").splitlines()
    rows, notes = [], []
    for l in lines[1:]:
        if not l.strip() or l.startswith("#"):
            continue
        c, pl, b, x, y = l.split()
        if int(c) < cut:
            rows.append((int(c), int(pl), int(b)))
    probes = load_probe(plan) if any("toward" in s or "away" in s for s in plan["steps"]) else None
    ev = {}
    for p in range(1, 5):
        ev[(cut, p)] = 0
    steps = []
    for st in plan["steps"]:   # "repeat": N, "every": S expands into N presses S seconds apart
        for k in range(int(st.get("repeat", 1))):
            steps.append(dict(st, at=st["at"] + k * float(st.get("every", 0))))
    for st in steps:
        t0 = int(st["at"] * HZ)
        b = mask(st.get("buttons", 0))
        if "toward" in st:
            d, dist = facing_dir(probe_at(probes, st.get("probe", plan["cut"])), st["player"] - 1, st["toward"] - 1)
            b |= mask(d)
            notes.append(f"P{st['player']} faces P{st['toward']} ({d}, {dist:.1f} units)")
        if "away" in st:   # turn the back to that player: no partner ahead, so Fight+Turbo is a turbo, not a team combo
            d, dist = facing_dir(probe_at(probes, st.get("probe", plan["cut"])), st["player"] - 1, st["away"] - 1)
            d = DIRS8[(DIRS8.index(d) + 4) % 8]
            b |= mask(d)
            notes.append(f"P{st['player']} turns away from P{st['away']} ({d}, {dist:.1f} units)")
        ev[(t0, st["player"])] = b
        if "hold" in st:
            t1 = int((st["at"] + st["hold"]) * HZ)
            ev.setdefault((t1, st["player"]), 0)
    text = ["GDL_INPUT_REPLAY_V1",
            f"# tools/fx plan {plan['name']}: auto-player record {plan['record']} up to {plan['cut']} s, then scripted steps.",
            "# cycle player buttons x y"]
    for c, pl, b in rows:
        text.append(f"{c} {pl} {b} 0 0")
    for (c, pl), b in sorted(ev.items()):
        text.append(f"{c} {pl} {b} 0 0")
    return "\n".join(text) + "\n", notes


def plan_replay(plan_path: Path):
    plan = json.loads(plan_path.read_text(encoding="utf-8"))
    plan.setdefault("name", plan_path.stem)
    text, notes = materialise(plan)
    rp = REPLAYS / f"{plan['name']}.inputs"
    rp.write_text(text, encoding="utf-8")
    return plan, rp, notes


def cmd_perform(a):
    plan, rp, notes = plan_replay(Path(a.plan))
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=False)
    for n in notes:
        print(n)
    windows = [tuple(w) for w in plan["windows"]]
    check = plan["cut"] - 1.0   # a probe time of the record: proves the replay reproduced the bot's run
    env = {"GDL_AUTOPLAY": str(HERE / "observe.json"), "GDL_AUTOPLAY_DUMP": str(out / "dumps"),
           # the auto-player walks this list in order: it must be sorted
           "GDL_AUTOPLAY_DUMP_AT": times_csv(windows + [(check, check)], 1 / 60)}
    env.update(plan.get("env", {}))   # devmenu.py fixtures: GDL_DEV_BOARD / GDL_SOAK_SYSTEM (test only)
    budget = max(b for _, b in windows) + 0.2
    rc, dt = launch(Path(a.exe), out, rp, budget, env)
    ref = probe_at(load_probe(plan), check)
    img = out / "dumps" / f"t_{check:g}.bin"
    # a dev-board fixture differs from the production record by the hook word at physical 0x10: not comparable
    same = None if plan.get("dev_board") else img.exists() and hashlib.sha1(img.read_bytes()).hexdigest() == ref["sha1"]
    if img.exists():
        img.unlink()
    n = fxtrace.trace_dir(out / "dumps", out / "trace.jsonl", skip_time=None if any(a <= check <= b for a, b in windows) else check)
    shutil.rmtree(out / "dumps", ignore_errors=True)
    rep = summarise(out / "trace.jsonl", out / "moves.json")
    print(f"perform {plan['name']}: exit {rc}, {dt:.0f} s host, {n} frames traced, replay reproduces record at "
          f"{check:g} s: {'n/a (DEVBOARD fixture)' if same is None else 'yes' if same else 'NO'}; {len(rep['moves'])} moves")
    (out / "result.json").write_text(json.dumps({"plan": plan, "replay": str(rp), "identity_check": same, "frames": n}, indent=1), encoding="utf-8")


def cmd_capture(a):
    plan, rp, _ = plan_replay(Path(a.plan))
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    from PIL import Image
    for t in a.at:
        d = out / f"run_{t:g}"
        d.mkdir(exist_ok=False)
        ppm = d / "frame.ppm"
        launch(Path(a.exe), d, rp, t, dict(plan.get("env", {})), ppm)
        png = out / f"{a.label or plan['name']}_{t:g}s.png"
        Image.open(ppm).convert("RGB").save(png, optimize=True)
        shutil.rmtree(d)
        print(png)


# ---------------------------------------------------------------- summary
def scenery(draw, heroes):
    d = draw.get("dir", "")
    if fxtrace.SCENERY.match(d):
        return True
    parts = d.strip("/").split("/")
    # the player body models (players/<cls>/<colour>[NN]) and the shadow are not effects
    if draw.get("obj", "").startswith("AAANULLOBJ"):
        return True
    return len(parts) == 3 and parts[0] == "players" and not parts[2].startswith("sfx") and draw.get("obj", "") != "WEAP_HOLD"


def draw_key(draw):
    """One entry per drawn object (flip-book frames of it are collected in its texture list)."""
    if draw["k"] == "obj":
        return f"{draw['dir']}|{draw['obj']}"
    return f"{draw['k']}|{','.join(draw['tex'])}"


def summarise(trace: Path, out: Path, tail=45):
    frames = [json.loads(l) for l in trace.read_text(encoding="utf-8").splitlines() if l.strip()]
    # windows of a plan are separate blocks: a move and its tail never run across a gap in the dumps
    block, b = [], 0
    for i, f in enumerate(frames):
        if i and f["board_seconds"] - frames[i - 1]["board_seconds"] > 0.2:
            b += 1
        block.append(b)
    moves = []
    for p in range(4):
        seg = None
        for i, f in enumerate(frames):
            h = next((x for x in f["heroes"] if x["p"] == p), None)
            act = h["action"] if h else -1
            if seg and (act not in fxtrace.SPECIAL or block[i] != block[seg["start"]]):
                seg["end"] = i - 1
                moves.append(seg)
                seg = None
            elif seg and act != seg["phases"][-1][0]:
                seg["phases"].append([act, fxtrace.ACTION_NAMES[act], i - seg["start"]])
            if not seg and act in fxtrace.SPECIAL:
                seg = {"player": p, "action": act, "start": i, "class": h["class"], "rage": h["rage"],
                       "phases": [[act, fxtrace.ACTION_NAMES[act], 0]],
                       "magic_flags": h["magic_flags"], "power_flags": h["power_flags"], "weapon": h["weapon"],
                       "potions": h["potions"], "potion_kinds": h["potion_kinds"]}
        if seg:
            seg["end"] = len(frames) - 1
            moves.append(seg)
    for m in moves:
        i0, i1 = m["start"], min(len(frames) - 1, m["end"] + tail)
        while block[i1] != block[i0]:
            i1 -= 1
        before = set()
        for f in [frames[j] for j in range(max(0, i0 - 8), i0) if block[j] == block[i0]]:
            before |= {draw_key(d) for d in f["draws"]}
        seen = {}
        for i in range(i0, i1 + 1):
            f = frames[i]
            for d in f["draws"]:
                if scenery(d, f["heroes"]):
                    continue
                k = draw_key(d)
                own = d.get("owner", -1) == m["player"]
                near = d.get("dist", {}).get(str(m["player"]), 99) <= 12
                colour_set = d.get("dir", "").startswith(f"/players/") and "/sfx" in d.get("dir", "")
                if k in before and not own:
                    continue
                if d.get("obj") == "WEAP_HOLD" and not own:
                    continue
                if not (own or near or (colour_set and d["dir"].endswith(SLOT_COLOURS[m["player"]]))):
                    continue
                dd = d.get("dist", {})
                nearest = bool(dd) and min(dd, key=dd.get) == str(m["player"])
                e = seen.setdefault(k, {"draw": {x: d[x] for x in ("k", "dir", "obj") if x in d}, "tex": [], "first": i - i0,
                                        "last": i - i0, "frames": 0, "owned": own, "new": k not in before,
                                        "nearest": nearest, "slot_set": d.get("dir", "").endswith(SLOT_COLOURS[m["player"]]), "key": k})
                e["last"] = i - i0
                e["frames"] += 1
                e["owned"] = e["owned"] or own
                for t in d["tex"]:
                    if t not in e["tex"]:
                        e["tex"].append(t)
        # magic flags are cleared when the cast fires: keep what they were while the request was pending
        mf = 0
        for j in range(max(0, i0 - 10), i0 + 1):
            h = next((x for x in frames[j]["heroes"] if x["p"] == m["player"]), None)
            if h and block[j] == block[i0]:
                mf |= h["magic_flags"]
        m["magic_flags_pending"] = mf
        m["name"] = fxtrace.ACTION_NAMES[m["action"]]
        m["frames"] = m["end"] - m["start"] + 1
        m["t0"] = frames[i0]["board_seconds"]
        m["draws"] = sorted(seen.values(), key=lambda e: (e["first"], e["key"]))
    rep = {"trace": str(trace), "frames": len(frames), "moves": moves}
    out.write_text(json.dumps(rep, indent=1), encoding="utf-8")
    return rep


SLOT_COLOURS = ["sfxyel", "sfxblu", "sfxred", "sfxgre"]   # G_COLOUR_NAMES 0x80152DEC, indexed by player slot


def cmd_summary(a):
    rep = summarise(Path(a.trace), Path(a.out))
    for m in rep["moves"]:
        names = [f"{e['draw'].get('dir', '').replace('/players/', '').replace('/weapons', 'W')}:{e['draw'].get('obj') or e['draw']['k']}[{e['first']}-{e['last']}{'*' if e['owned'] else ''}]:{'/'.join(e['tex'][:2])}{'..%d' % len(e['tex']) if len(e['tex']) > 2 else ''}"
                 for e in m["draws"] if e["new"]]
        print(f"P{m['player'] + 1} {fxtrace.CLASSES[m['class']]} {'>'.join(x[1] for x in m['phases'])} t={m['t0']} {m['frames']}f: {', '.join(names)[:a.width]}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--exe", default=str(DEFAULT_EXE))
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("record")
    r.add_argument("--out", required=True)
    r.add_argument("--cls", type=int, required=True, help="class 0..7 for every player (the select cursor rule)")
    r.add_argument("--players", type=int, default=4)
    r.add_argument("--realm", type=int, default=9)
    r.add_argument("--goal", default="explore")
    r.add_argument("--seconds", type=float, default=240)
    r.add_argument("--probe-from", type=float, default=40)
    r.add_argument("--probe-step", type=float, default=0.5)
    r.add_argument("--bot-extra", default="", help="extra auto-player script keys as JSON")
    r.add_argument("--save", help="name under tests/fx_replays/ for the record and its probe timeline")
    p = sub.add_parser("perform")
    p.add_argument("plan")
    p.add_argument("--out", required=True)
    c = sub.add_parser("capture")
    c.add_argument("plan")
    c.add_argument("--out", required=True)
    c.add_argument("--at", type=float, nargs="+", required=True)
    c.add_argument("--label")
    s = sub.add_parser("summary")
    s.add_argument("trace")
    s.add_argument("--out", required=True)
    s.add_argument("--width", type=int, default=600)
    a = ap.parse_args()
    {"record": cmd_record, "perform": cmd_perform, "capture": cmd_capture, "summary": cmd_summary}[a.cmd](a)


if __name__ == "__main__":
    main()
