"""Compare two audio files window by window after aligning them at given anchor times.
Usage: compare_aligned.py A ANCHOR_A B ANCHOR_B LENGTH [WINDOW]
Prints per-window peak/RMS dBFS of both and the RMS difference."""
import math, sys
sys.path.insert(0, __import__('os').path.dirname(__file__))
import audio_levels as A

def windows(path, anchor, length, win):
    out = {}
    for t, _, l, r in A.frames(A.load(path)):
        if t < anchor: continue
        if t >= anchor + length: break
        e = out.setdefault(int((t - anchor) / win), [0.0, 0.0, 0])
        e[0] = max(e[0], abs(l), abs(r)); e[1] += l * l + r * r; e[2] += 2
    return {k: (A.db(p), A.db(math.sqrt(s / c))) for k, (p, s, c) in out.items()}

a, ta, b, tb, length = sys.argv[1], float(sys.argv[2]), sys.argv[3], float(sys.argv[4]), float(sys.argv[5])
win = float(sys.argv[6]) if len(sys.argv) > 6 else 1.0
wa, wb = windows(a, ta, length, win), windows(b, tb, length, win)
diffs = []
print('window_s   A_peak  A_rms   B_peak  B_rms   rms_diff')
for k in sorted(set(wa) & set(wb)):
    (pa, ra), (pb, rb) = wa[k], wb[k]
    d = ra - rb if math.isfinite(ra) and math.isfinite(rb) else float('nan')
    if math.isfinite(d): diffs.append(abs(d))
    print('%7.1f  %7.1f %7.1f  %7.1f %7.1f  %6.1f' % (k * win, pa, ra, pb, rb, d))
diffs.sort()
if diffs: print('windows %d  median |rms diff| %.2f dB  90th %.2f dB  max %.2f dB' % (len(diffs), diffs[len(diffs)//2], diffs[int(len(diffs)*0.9)], diffs[-1]))
