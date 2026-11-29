#!/usr/bin/env python3
"""Every presented frame of the front-end transitions, headless (no visible window).

Runs the real game like tools/boot/check_front_end.py (--play --title-screen, an in-process SDL virtual
gamepad, --input-without-focus, --headless: SDL offscreen video, the real D3D12 presenter drawing into an
offscreen target) with GDL_PRESENT_DUMP, which appends every presented back buffer (box-reduced) to one
file. The program's output lines are time-stamped on the same clock (time.perf_counter = the presenter's
steady clock), so frame_audit.py can name the transition each anomaly belongs to.

Flow (game milliseconds): launch -> title (castle attract) -> Start Game -> the game's start screens
(A every 3 s) -> play -> Start (pause menu) -> Resume -> Start -> Exit to Menu -> title -> attract.

Usage: python -I tools/transitions/capture_transitions.py --exe PATH --out NEW_FOLDER [--size 1280x720]
       [--scale 4] [--set key=value ...] [--seconds 120] [--script FILE]
"""
import argparse, os, pathlib, subprocess, sys, threading, time

ROOT = pathlib.Path(__file__).resolve().parents[2]
NO_REAL_PADS = {"SDL_XINPUT_ENABLED": "0", "SDL_JOYSTICK_XINPUT": "0", "SDL_JOYSTICK_RAWINPUT": "0", "SDL_JOYSTICK_HIDAPI": "0",
                "SDL_JOYSTICK_DIRECTINPUT": "0", "SDL_JOYSTICK_WGI": "0", "SDL_JOYSTICK_GAMEINPUT": "0"}


def press(when, button, hold="+350"):
    return [(when, f"button {button} 1"), (hold, f"button {button} 0")]


SCRIPT = (
    press(24000, "south")                                   # Start Game on the title
    + [x for start in range(30000, 60000, 3000) for x in press(start, "south")]   # start screens: initials No, hero, journey
    + press(78000, "start")                                 # pause menu
    + [("+1500", "button south 1"), ("+350", "button south 0")]   # Resume (first item)
    + press(84000, "start")                                 # pause menu again
    + [("+1200", "button dpad_down 1"), ("+350", "button dpad_down 0"), ("+300", "button dpad_down 1"), ("+350", "button dpad_down 0"),
       ("+300", "button dpad_down 1"), ("+350", "button dpad_down 0"), ("+300", "button dpad_down 1"), ("+350", "button dpad_down 0"),
       ("+400", "button south 1"), ("+350", "button south 0"),           # Exit to Menu (Resume, Add Health, Achievements, Options, Exit)
       ("+1500", "button dpad_left 1"), ("+350", "button dpad_left 0"),  # the question starts on Keep Playing
       ("+400", "button south 1"), ("+350", "button south 0")]
)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--size", default="1280x720")
    ap.add_argument("--scale", type=int, default=4)
    ap.add_argument("--seconds", type=int, default=120)
    ap.add_argument("--set", action="append", default=[])
    ap.add_argument("--script")
    ap.add_argument("--env", action="append", default=[])
    args = ap.parse_args()
    out = pathlib.Path(args.out)
    out.mkdir(parents=True)
    w, h = args.size.split("x")
    settings = out / "settings.ini"
    settings.write_text((ROOT / "tests/replay/replay_settings.ini").read_text(encoding="utf-8"), encoding="utf-8")
    script = out / "pad_script.txt"
    if args.script:
        script.write_text(pathlib.Path(args.script).read_text(encoding="ascii"), encoding="ascii")
    else:
        script.write_text("".join(f"{t} {line}\n" for t, line in SCRIPT), encoding="ascii")
    cmd = [str(pathlib.Path(args.exe).resolve()), "--play", "--no-saves", "--settings", str(settings), "--title-screen",
           "--width", w, "--height", h, "--mode", "windowed", "--volume", "0", "--set", "ui_scale=1",
           "--cycle-budget", str(args.seconds * 250_000_000), "--virtual-pad-script", str(script), "--input-without-focus", "--headless"]
    for s in args.set:
        cmd += ["--set", s]
    # GDL_SCENE_OFFSCREEN: the headless run's D3D12 presenter (offscreen textures) shows the game picture exactly as a
    # window's presenter would (scene source B / source A); the ImGui front end is drawn by the headless SDL path only.
    env = dict(os.environ, GDL_FRONT_END_IDLE="0", GDL_NO_MESSAGE_BOX="1", GDL_PRESENT_DUMP=str(out / "frames.bin"),
               GDL_SCENE_OFFSCREEN=args.size, GDL_SCENE_OFFSCREEN_HZ="60", GDL_RENDERER="gpu", GDL_SCENE_SOURCE="1", GDL_SCENE_ASPECT="window",
               GDL_PRESENT_DUMP_SCALE=str(args.scale), **NO_REAL_PADS)
    for e in args.env:
        k, v = e.split("=", 1)
        env[k] = v
    t0 = time.perf_counter()
    with open(out / "run.log", "w", encoding="utf-8") as log:
        log.write(f"#t0 {t0:.6f}\n")
        p = subprocess.Popen(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
        for raw in p.stdout:
            log.write(f"{time.perf_counter():.6f} {raw.decode('utf-8', 'replace').rstrip()}\n")
        code = p.wait()
    print(f"exit {code}; {out / 'frames.bin'} {(out / 'frames.bin').stat().st_size if (out / 'frames.bin').exists() else 0} bytes")
    return 0 if code in (0, 2) else 1


if __name__ == "__main__":
    sys.exit(main())
