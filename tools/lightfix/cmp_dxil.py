"""Compare the embedded DXIL arrays of the RT headers with git HEAD (or REV): every array of the default (non-Rl) entries must be
bit for bit unchanged. usage (from the worktree root): python -I tools/lightfix/cmp_dxil.py [REV]"""
import re, subprocess, sys

rev = sys.argv[1] if len(sys.argv) > 1 else "HEAD"
bad = 0
for h in ["runtime/gpu/rt/rt_shaders_dxil.h", "runtime/gpu/rt/rt_restir_dxil.h", "runtime/gpu/rt/rt_volume_dxil.h"]:
    old = subprocess.run(["git", "show", f"{rev}:{h}"], capture_output=True, text=True).stdout
    new = open(h).read()
    arr = lambda t: dict(re.findall(r"(k\w+)\[\d*\]\s*=\s*\{(.*?)\};", t, re.S))
    a, b = arr(old), arr(new)
    for k in sorted(set(a) | set(b)):
        state = "same" if a.get(k) == b.get(k) else ("new" if k not in a else "DIFFERENT")
        if state == "DIFFERENT" and not k.endswith("Rl"):
            bad += 1
        print(f"{h.split('/')[-1]:22s} {k:24s} {state}")
print("default arrays unchanged" if not bad else f"{bad} DEFAULT ARRAYS CHANGED")
