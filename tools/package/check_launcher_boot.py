"""Verify a locally extracted launcher package using the player's own game files."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import time


def check_window_start(command, work, env, marker, label):
    log = work / (label + ".log")
    with log.open("wb") as output:
        game = subprocess.Popen(command, cwd=work, env=env, stdout=output, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 60
            while time.monotonic() < deadline and game.poll() is None:
                if marker in log.read_bytes():
                    print(label + " passed")
                    return
                time.sleep(0.25)
            raise RuntimeError(label + " failed:\n" + log.read_text(errors="replace")[-3000:])
        finally:
            if game.poll() is None:
                game.terminate()
                try:
                    game.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    game.kill()
                    game.wait()


def check_first_run(program, work):
    home = work / "fresh home"
    home.mkdir()
    env = dict(os.environ, HOME=str(home), XDG_DATA_HOME=str(home / "share"),
               LOCALAPPDATA=str(home / "Local"), GDL_NO_MESSAGE_BOX="1")
    for key in ("GDL_DATA_DIR", "GDL_DATA_ROOT", "RECOMPLAUNCHER_DATA", "RECOMPLAUNCHER"):
        env.pop(key, None)
    check_window_start([program], work, env, b"First-run import screen shown", "Standalone first run")


def check(install, disk, roms, window=False):
    manifest = json.loads((install / "recomplauncher.json").read_text(encoding="utf-8"))
    with tempfile.TemporaryDirectory(prefix="GDL launcher check ") as temp:
        work = Path(temp)
        data = work / "player data"
        tokens = {"{data}": str(data), "{input:disk}": str(disk), "{input:rom-set}": str(roms)}
        env = dict(os.environ, RECOMPLAUNCHER="1", RECOMPLAUNCHER_DATA=str(data),
                   GDL_FRONT_END_IDLE="0", GDL_NO_MESSAGE_BOX="1", GDL_NO_FAST_BOOT="1")

        def resolve_program(candidates):
            for rel in candidates:
                target = install / rel
                if target.is_file():
                    return target
                if rel.lower().endswith(".app") and target.is_dir():
                    macos_dir = target / "Contents" / "MacOS"
                    if macos_dir.is_dir():
                        bins = sorted(p for p in macos_dir.iterdir() if p.is_file())
                        if bins:
                            return bins[0]
            raise FileNotFoundError(f"No program from {candidates} found in {install}")

        def expand(arg):
            for key, val in tokens.items():
                arg = arg.replace(key, val)
            return arg

        def command(action):
            spec = manifest[action]
            program = resolve_program(spec["program"])
            return [str(program), *[expand(arg) for arg in spec["args"]]]

        if window:
            check_first_run(command("start")[0], work)
        subprocess.run(command("prepare"), cwd=work, env=env, check=True, timeout=3600)
        for entry in manifest["prepare"]["done"]:
            if not Path(entry.replace("{data}", str(data))).is_file():
                raise RuntimeError(f"Preparation did not produce {entry}")
        if window:
            check_window_start(command("start"), work, env,
                               os.fsencode("Saves are kept in " + str(data / "saves")),
                               "Launcher start with persistent saves")
        pad = work / "coin.pad"
        pad.write_text("20000 button back 1\n20350 button back 0\n", encoding="ascii")
        for session in (1, 2):
            frame = work / f"frame-{session}.ppm"
            audio = work / f"audio-{session}.pcm"
            cmd = command("start") + [
                "--play", "--input-without-focus", "--virtual-pad-script", str(pad),
                "--save-dir", str(data / "saves"),
                "--cycle-budget", str(32 * 250_000_000), "--width", "640", "--height", "480",
                "--frame-capture", str(frame), "--audio-capture", str(audio)]
            cmd.append("--window" if window and session == 2 else "--headless")
            run = subprocess.run(cmd, cwd=work, env=env, timeout=900, stdout=subprocess.PIPE,
                                 stderr=subprocess.STDOUT, text=True, errors="replace")
            video = re.search(r"GPU actual frames=(\d+) draws=(\d+) swaps=(\d+)", run.stdout)
            pcm = re.search(r"Captured ([1-9]\d*) real DCS frames", run.stdout)
            if (run.returncode != 2 or "STOP cycle_slice" not in run.stdout or
                    "Game files: imported " not in run.stdout or not pcm or
                    not video or min(map(int, video.groups())) == 0):
                raise RuntimeError("Packaged game failed bounded boot:\n" + run.stdout[-6000:])
            if not frame.is_file() or frame.stat().st_size < 1024 or not audio.is_file():
                raise RuntimeError("Missing captured arcade video or DCS audio")
            saved = (data / "saves/timekeeper.bin").read_bytes()
            if saved[0x8EA:0x8EE] != bytes([session]) * 4:
                raise RuntimeError(f"Saved coin counters after session {session}: {saved[0x8EA:0x8EE].hex()}")
            print(f"Session {session}: {video.group()}, {pcm.group()}, saved coins={session}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("install", "disk", "roms"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--window", action="store_true", help="run the second boot on the host window system")
    args = parser.parse_args()
    check(args.install.resolve(), args.disk.resolve(strict=True), args.roms.resolve(strict=True), args.window)
