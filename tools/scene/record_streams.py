#!/usr/bin/env python3
"""Record the shared set of scene streams (.gdlscene) for motion tests of the renderer, headless.

  python -I tools/scene/record_streams.py --exe PATH/gdl_port.exe [--out build/agent_streams] [--only a,b] [--jobs 8]
         [--culled] [--reuse] [--play PATH/gdl_scene_play.exe]

A stream is refused by a gdl_scene_play built from sources whose capture structures differ (scene_stream.h), so the
set has to be recorded again after every such change: this script does all of it. Each scenario is a bot run from a
native boot (runtime/autoplay.cpp with the diagnostic assist: it writes guest RAM to pick the levels, so the runs are
not gameplay evidence) with GDL_SCENE_RECORD; the runs are deterministic (same bot log every time). The raw recording
of the whole run goes to OUT/raw[_culled]/NAME/game.gdlscene and is then cut (stream_tool.py trim) to the window of
the scenario, measured from a level start (game state 0x400B -> 0x400F) found in the stream itself, into
OUT/streams/NAME[_culled].gdlscene. --reuse cuts existing raw recordings again; --play also checks every cut stream
(statistics pass and a full 60 Hz render at 640x360 with a hash log in OUT/verify/). Delete OUT/raw* afterwards.

Run it from the main checkout (it reads roms/ and tests/replay/replay_settings.ini there).
"""
import argparse, concurrent.futures as cf, json, os, pathlib, re, subprocess, sys, time

ROOT = pathlib.Path(__file__).resolve().parents[2]
# roms/ and tests/ are not in git: a worktree run takes them from the current directory (the main checkout)
if not (ROOT / "roms/gauntdl.img").exists() and (pathlib.Path.cwd() / "roms/gauntdl.img").exists(): ROOT = pathlib.Path.cwd()
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import stream_tool  # noqa: E402

ASSIST = {"diagnostic_assist_writes_guest_ram": 1, "xp": 0}
# The assist replaces a level only on the map screen after a level: a non-first level as the FIRST entry loads the
# realm's first map under the other name (A5 / A2 showed A1's map) or stops (D3: jump to 0xb8000000). So every run
# enters a realm's first level (0xR00) first.
# name: (game seconds, bot script, (level start 1 or 2, seconds after it, duration))
SCENARIOS = {
    "castle_torch_4p": (110, dict(ASSIST, players=4, char_steps=0, levels="0x100,0x105", end="stay", play_seconds=3, tour_seconds=2,
                                  approach_boss=1, test_assist="potions=9,magic=240"), (2, -0.34, 36.0)),
    "castle_dungeon_2p": (110, dict(ASSIST, players=2, char_steps=7, levels="0x100,0x101", end="stay", play_seconds=3, tour_seconds=2,
                                    test_assist="potions=6,magic=300"), (2, -0.30, 36.0)),
    "castle_dark_4p": (110, dict(ASSIST, players=4, char_steps=2, levels="0x100,0x102", end="stay", play_seconds=6, tour_seconds=2,
                                 test_assist="potions=9,magic=200"), (1, 3.77, 40.0)),
    "desert_to_hell": (96, dict(ASSIST, players=2, char_steps=1, levels="0x300,0x600", end="stay", play_seconds=12, tour_seconds=3,
                                test_assist="potions=6,magic=300"), (1, 2.96, 40.0)),
    "forest_to_ice": (96, dict(ASSIST, players=2, char_steps=2, levels="0x400,0x900", end="stay", play_seconds=12, tour_seconds=3,
                               test_assist="potions=6,magic=300"), (1, 2.91, 40.0)),
    "mount_to_town": (96, dict(ASSIST, players=3, char_steps=3, levels="0x200,0x700", end="stay", play_seconds=12, tour_seconds=3,
                               test_assist="potions=6,magic=300"), (1, 2.40, 40.0)),
    "sky_to_dream": (96, dict(ASSIST, players=1, char_steps=4, levels="0xb00,0xa00", end="stay", play_seconds=12, tour_seconds=3,
                              test_assist="potions=6,magic=300"), (1, 2.35, 40.0)),
    "battle_to_temple": (96, dict(ASSIST, players=2, char_steps=5, levels="0x800,0x500", end="stay", play_seconds=12, tour_seconds=3,
                                  test_assist="potions=6,magic=300"), (1, 2.97, 40.0)),
}
CULLED = {"castle_torch_4p": (2, 5.16, 20.0)}   # GDL_SCENE_RECORD_CULLED=1 variants (about 12 MB per second)


def record(exe, name, raw, culled):
    seconds, bot, _ = SCENARIOS[name]
    d = raw / name
    d.mkdir(parents=True, exist_ok=True)
    (d / "bot.json").write_text(json.dumps(bot), encoding="utf-8")
    (d / "empty.inputs").write_text("GDL_INPUT_REPLAY_V1\n", encoding="ascii")
    cmd = [str(exe), "--mame-interpreter-costs", "--dispatch-exceptions", "--steps", str(2**64 - 1),
           "--cycle-budget", str(seconds * 250_000_000), "--disk", str(ROOT / "roms/gauntdl.img"),
           "--native-boot", "--elf-from-disk", "--rom-zip", str(ROOT / "roms/gauntdl.zip"),
           "--settings", str(ROOT / "tests/replay/replay_settings.ini"), "--input-replay", str(d / "empty.inputs"),
           "--audio-capture", str(d / "game.pcm"), "--audio-capture-frames", str(seconds * 50000)]
    env = dict(os.environ, GDL_AUTOPLAY=str(d / "bot.json"), GDL_AUTOPLAY_LOG=str(d / "bot.log"),
               GDL_SCENE_RECORD=str(d / "game.gdlscene"), GDL_SCENE_RECORD_RAM="periodic", GDL_SCENE_RECORD_RAM_EVERY="300")
    if culled: env["GDL_SCENE_RECORD_CULLED"] = "1"
    t = time.perf_counter()
    with (d / "run.log").open("w", encoding="utf-8") as f:
        ret = subprocess.run(cmd, cwd=d, env=env, stdout=f, stderr=subprocess.STDOUT).returncode
    (d / "game.pcm").unlink(missing_ok=True)
    return f"{name}: recorded, exit {ret} (2 = expected cycle stop) in {time.perf_counter() - t:.0f} s"


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--exe"); p.add_argument("--out", default=str(ROOT / "build/agent_streams"))
    p.add_argument("--only", default=""); p.add_argument("--jobs", type=int, default=8)
    p.add_argument("--culled", action="store_true"); p.add_argument("--reuse", action="store_true")
    p.add_argument("--play")
    a = p.parse_args()
    out = pathlib.Path(a.out).resolve()
    table = CULLED if a.culled else {n: s[2] for n, s in SCENARIOS.items()}
    names = [n for n in table if not a.only or n in a.only.split(",")]
    raw = out / ("raw_culled" if a.culled else "raw")
    suffix = "_culled" if a.culled else ""
    if not a.reuse:
        if not a.exe: raise SystemExit("--exe is needed to record")
        exe = pathlib.Path(a.exe).resolve()
        with cf.ThreadPoolExecutor(a.jobs) as pool:
            for line in pool.map(lambda n: record(exe, n, raw, a.culled), names): print(line, flush=True)
    (out / "streams").mkdir(parents=True, exist_ok=True)
    for name in names:
        which, offset, duration = table[name]
        src = raw / name / "game.gdlscene"
        entries = stream_tool.level_entries(src)
        if len(entries) < which: print(f"{name}: only {len(entries)} level starts in {src}"); continue
        start = entries[which - 1] + offset
        dst = out / "streams" / f"{name}{suffix}.gdlscene"
        stream_tool.trim(argparse.Namespace(stream=str(src), out=str(dst), start=start, end=start + duration))
        if a.play:
            (out / "verify").mkdir(exist_ok=True)
            r = subprocess.run([a.play, str(dst), "--rate", "60", "--render", f"0:{duration}", "--disk", str(ROOT / "roms/gauntdl.img"),
                                "--size", "640x360", "--hash-log", str(out / "verify" / f"{name}{suffix}.hash")],
                               capture_output=True, text=True, encoding="utf-8", errors="replace")
            text = r.stdout + r.stderr
            (out / "verify" / f"{name}{suffix}_render.txt").write_text(text, encoding="utf-8")
            line = re.search(r"^rendered window .*$", text, re.M)
            print(f"  exit {r.returncode}: {line.group(0) if line else 'NO RENDER'}", flush=True)


if __name__ == "__main__":
    main()
