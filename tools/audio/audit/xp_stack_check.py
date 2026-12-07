r"""Peak / loudness check of layered rules (explosion stacks): mixes random picks the way the engine conditions clips
(onset trim, loudest 50 ms at -18 dBFS RMS, peak <= -1 dBFS, rule gain, master -3 dB, +-1 dB jitter, delay=, chance=, max=).

    python -I tools/audio/audit/xp_stack_check.py tools/audio/maps/sound_design.map KEY [KEY ...]
"""
import sys, re, random, subprocess, numpy as np
sys.stdout.reconfigure(encoding='utf-8')
R = 48000
lines = [l for l in open(sys.argv[1], encoding='utf-8') if l.strip() and not l.startswith('#')]
def rules(key):
    out = []
    for l in lines:
        if l.split(' ', 1)[0] == key:
            parts = l.split('"')
            head = parts[0].split()
            files = [parts[i] for i in range(1, len(parts), 2)]
            opts = dict(o.split('=') for o in head[4:] if '=' in o)
            out.append((float(head[2]), float(opts.get('max', 3)), float(opts.get('delay', 0)), float(opts.get('chance', 1)), files))
    return out
cache = {}
def clip(f, cap):
    k = (f, cap)
    if k in cache: return cache[k]
    p = str(__import__('pathlib').Path(sys.argv[1]).parent / f)
    r = subprocess.run(['ffmpeg', '-v', 'error', '-i', p, '-t', str(cap), '-ac', '1', '-ar', str(R), '-f', 'f32le', '-'], capture_output=True)
    x = np.frombuffer(r.stdout, '<f4').astype(np.float64)
    pk = np.abs(x).max() + 1e-12
    on = np.argmax(np.abs(x) > pk * 10 ** (-54 / 20)); x = x[max(0, on - 240):]
    w = 2400; e = np.convolve(x * x, np.ones(w) / w, 'valid'); g = 10 ** (-18 / 20) / np.sqrt(e.max() + 1e-20)
    g = min(g, 10 ** (-1 / 20) / pk); y = x * g
    n = len(y); fade = int(.125 * R)
    if n >= int(cap * R) - 10: y[-fade:] *= np.linspace(1, 0, fade)
    cache[k] = y; return y
random.seed(1)
for key in sys.argv[2:]:
    rs = rules(key); pk = []; rm = []
    for t in range(60):
        mix = np.zeros(int(5 * R))
        for gain, cap, delay, ch, files in rs:
            if random.random() > ch: continue
            y = clip(random.choice(files), cap) * 10 ** ((gain - 3 + random.uniform(-1, 1)) / 20)
            d = int(delay * R); mix[d:d + len(y)] += y[: len(mix) - d]
        pk.append(20 * np.log10(np.abs(mix).max() + 1e-12))
        e = np.convolve(mix * mix, np.ones(2400) / 2400, 'valid'); rm.append(10 * np.log10(e.max() + 1e-20))
    print(f"{key:28s} layers {len(rs)}  peak median {np.median(pk):+5.1f} max {max(pk):+5.1f} dBFS  loudest-50ms RMS median {np.median(rm):5.1f} dBFS  limiter GR max {max(0, max(pk) + 1):4.1f} dB")
