"""Per-second peak/RMS of a GDLPCM1 file. Usage: pcm_levels.py FILE"""
import struct, sys, math
d = open(sys.argv[1], 'rb').read()
assert d[:8] == b'GDLPCM1\0', d[:8]
pos = 24
rates = set()
sec = {}
t = 0.0
total = 0
nonzero = 0
while pos < len(d):
    num, den, n = struct.unpack_from('<III', d, pos); pos += 12
    rate = num / den; rates.add(round(rate, 3))
    s = struct.unpack_from('<%dh' % (2 * n), d, pos); pos += 4 * n
    for i in range(n):
        a, b = s[2 * i], s[2 * i + 1]
        k = int(t)
        e = sec.setdefault(k, [0, 0.0, 0])
        m = max(abs(a), abs(b)); e[0] = max(e[0], m); e[1] += a * a + b * b; e[2] += 1
        if a or b: nonzero += 1
        t += 1.0 / rate
    total += n
print('rates', rates, 'frames', total, 'seconds %.1f' % t, 'nonzero frames', nonzero)
for k in sorted(sec):
    p, ss, c = sec[k]
    print('%4d s  peak %6d  rms %8.1f' % (k, p, math.sqrt(ss / (2 * c))))
