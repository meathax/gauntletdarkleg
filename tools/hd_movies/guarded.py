"""Run the SeedVR2 CLI without letting it freeze the PC.

Child: caps this process's CUDA allocations (allocator raises OOM instead of spilling
into shared system memory) and runs at below-normal priority.
Parent: watchdog; kills the child tree if free system RAM or free VRAM drops too low.
Usage: python gdl/guarded.py <inference_cli args...>
"""
import os, subprocess, sys, time, runpy
import psutil

CAP = 0.78            # fraction of total VRAM this process may allocate
MIN_FREE_RAM_GB = 6.0
MIN_FREE_VRAM_MB = 700

if os.environ.get("GUARDED_CHILD") == "1":
    import torch
    torch.cuda.set_per_process_memory_fraction(CAP, 0)
    psutil.Process().nice(psutil.BELOW_NORMAL_PRIORITY_CLASS)
    sys.argv = ["inference_cli.py", *sys.argv[1:]]
    runpy.run_path("inference_cli.py", run_name="__main__")
    sys.exit(0)


def vram_free_mb():
    out = subprocess.run(["nvidia-smi", "--query-gpu=memory.free", "--format=csv,noheader,nounits"],
                         capture_output=True, text=True).stdout.strip().splitlines()
    return int(out[0]) if out else 99999


env = dict(os.environ, GUARDED_CHILD="1")
child = subprocess.Popen([sys.executable, __file__, *sys.argv[1:]], env=env)
bad = 0
while child.poll() is None:
    ram = psutil.virtual_memory().available / 2**30
    vram = vram_free_mb()
    bad = bad + 1 if (ram < MIN_FREE_RAM_GB or vram < MIN_FREE_VRAM_MB) else 0
    if bad >= 3:
        print(f"WATCHDOG: free RAM {ram:.1f} GB, free VRAM {vram} MB -> killing job", flush=True)
        for p in psutil.Process(child.pid).children(recursive=True):
            p.kill()
        child.kill()
        sys.exit(3)
    time.sleep(2)
sys.exit(child.returncode)
