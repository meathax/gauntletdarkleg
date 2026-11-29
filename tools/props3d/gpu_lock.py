"""Run a command while holding the machine-wide GPU-generation lock (one SDXL / TRELLIS / Blender-bake job at a time).

Several agents share one RTX 4090 and an 8 GB WSL VM; running two TRELLIS jobs (or a TRELLIS job beside a large SDXL
batch) at once can exhaust WSL memory and hang the VM. Wrap every GPU-heavy or WSL-heavy step:

  python -I tools/props3d/gpu_lock.py [--label NAME] -- <command> [args...]

e.g. python -I tools/props3d/gpu_lock.py --label tier1-generators -- wsl -d Ubuntu -- bash -lc "cd ~/gdl_trellis && ..."

The lock is an OS byte-range lock on build/gpu_generation.lock (released automatically if the holder dies). Waiting is
reported once; the holder's label is written to build/gpu_generation.owner. Exit status is the command's.
"""
import argparse, msvcrt, os, subprocess, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LOCK = ROOT / 'build' / 'gpu_generation.lock'
OWNER = ROOT / 'build' / 'gpu_generation.owner'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--label', default='unnamed')
    ap.add_argument('cmd', nargs=argparse.REMAINDER)
    a = ap.parse_args()
    cmd = a.cmd[1:] if a.cmd[:1] == ['--'] else a.cmd
    if not cmd:
        sys.exit('no command')
    LOCK.parent.mkdir(exist_ok=True)
    f = open(LOCK, 'a+b')
    waited = False
    while True:
        try:
            f.seek(0); msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
            break
        except OSError:
            if not waited:
                who = OWNER.read_text(encoding='utf-8', errors='replace') if OWNER.exists() else '?'
                print(f'gpu_lock: waiting for {who.strip()}', file=sys.stderr, flush=True)
                waited = True
            time.sleep(0.1)
    try:
        OWNER.write_text(f'{a.label} pid={os.getpid()} since={time.strftime("%H:%M:%S")}\n', encoding='utf-8')
        return subprocess.call(cmd)
    finally:
        try:
            OWNER.unlink()
        except OSError:
            pass
        f.seek(0); msvcrt.locking(f.fileno(), msvcrt.LK_UNLCK, 1); f.close()


if __name__ == '__main__':
    sys.exit(main())
