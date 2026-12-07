"""Spot pool level check (docs/audio/AMBIENCE.md, Level matching): RMS of every take in each levels.py pool; prints takes more than 9 dB from their pool median. Run from the repo root: python -I tools/audio/ambience/pool_levels.py"""
import sys, subprocess, re, statistics, json, pathlib
sys.path.insert(0, 'tools/audio/ambience'); import levels as L
cache = pathlib.Path('build/ambience_pool_rms.json'); c = json.loads(cache.read_text()) if cache.exists() else {}
def rms(f):
    if f not in c:
        r = subprocess.run(['ffmpeg', '-nostats', '-v', 'info', '-t', '12', '-i', str(L.LIB / f), '-af', 'astats=measure_overall=RMS_level:measure_perchannel=none', '-f', 'null', '-'], capture_output=True, text=True, encoding='utf-8', errors='replace').stderr
        m = re.findall(r'RMS level dB: (-?[\d.]+)', r); c[f] = float(m[-1]) if m else None
    return c[f]
pools = [n for n in dir(L) if n.isupper() and isinstance(getattr(L, n), list) and getattr(L, n) and isinstance(getattr(L, n)[0], str) and n not in ('WEATHER_THUNDER',)]
for n in pools:
    v = {f: rms(f) for f in getattr(L, n)}; ok = [x for x in v.values() if x is not None]
    if len(ok) < 3: continue
    med = statistics.median(ok)
    for f, x in v.items():
        if x is not None and abs(x - med) > 9: print(f"{n:12} med {med:6.1f} {x - med:+6.1f} {f[-70:]}")
cache.write_text(json.dumps(c))
