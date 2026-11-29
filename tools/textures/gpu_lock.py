"""Machine-wide GPU lock for the SDXL / upscaler texture tools (several agents share one RTX 4090).

  python -I tools/textures/gpu_lock.py -- python -I tools/textures/some_sdxl_tool.py ARGS   # wrap a command
  from gpu_lock import gpu_lock; with gpu_lock(): ...                                         # in a script

Blocks until the lock at build/hdgpu.lock is free (msvcrt byte lock; released when the process exits, even on a crash).
Hold it only for a batch of GPU work (load model -> generate -> free), not for CPU composition.
"""
import contextlib, msvcrt, subprocess, sys, time
from pathlib import Path

LOCK = Path(__file__).resolve().parents[2] / 'build' / 'hdgpu.lock'


@contextlib.contextmanager
def gpu_lock(poll=2.0):
    LOCK.parent.mkdir(parents=True, exist_ok=True)
    f = LOCK.open('a+b')
    waited = 0.0
    while True:
        try:
            f.seek(0); msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1); break
        except OSError:
            if waited == 0.0: print('gpu_lock: waiting for the GPU', file=sys.stderr, flush=True)
            time.sleep(poll); waited += poll
    try:
        yield
    finally:
        f.seek(0); msvcrt.locking(f.fileno(), msvcrt.LK_UNLCK, 1); f.close()


if __name__ == '__main__':
    cmd = sys.argv[1:]
    if cmd and cmd[0] == '--': cmd = cmd[1:]
    with gpu_lock():
        sys.exit(subprocess.call(cmd))
