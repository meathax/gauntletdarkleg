"""Per-second levels and excerpts for GDL audio files (pure Python, no numpy).

Inputs (auto-detected):
  *.gdlpcm  GDLPCM1 device capture (int16, ch0=right ch1=left; see docs/audio_output.md)
  *.wav     16-bit PCM WAV (MAME -wavwrite)
  *.tap     GDL_HOST_AUDIO_TAP host-stream copy (float64 rate, uint32 frames, float32 L,R)

Usage:
  audio_levels.py levels FILE [--from S] [--to S]        per-second peak/RMS dBFS
  audio_levels.py excerpt FILE START SECONDS OUT.wav     16-bit stereo WAV excerpt (L,R)
  audio_levels.py summary FILE A-B [A-B ...]             peak/RMS dBFS of time windows
Times are seconds of audio from the start of the file.
"""
import array, math, struct, sys, wave


def load(path):
    """Return list of (rate, interleaved L,R floats in -1..1 as array('f'))."""
    blocks = []
    if path.endswith('.wav'):
        w = wave.open(path, 'rb')
        assert w.getsampwidth() == 2, 'need 16-bit WAV'
        ch, rate = w.getnchannels(), w.getframerate()
        a = array.array('h'); a.frombytes(w.readframes(w.getnframes()))
        if ch == 1:
            b = array.array('h', [0]) * (2 * len(a)); b[0::2] = a; b[1::2] = a; a = b
        blocks.append((float(rate), array.array('f', (x / 32768.0 for x in a))))
        return blocks
    d = open(path, 'rb').read()
    if d[:8] == b'GDLPCM1\0':
        pos = 24
        while pos < len(d):
            num, den, n = struct.unpack_from('<III', d, pos); pos += 12
            a = array.array('h'); a.frombytes(d[pos:pos + 4 * n]); pos += 4 * n
            f = array.array('f', bytes(8 * n))
            f[0::2] = array.array('f', (x / 32768.0 for x in a[1::2]))  # ch1 = left
            f[1::2] = array.array('f', (x / 32768.0 for x in a[0::2]))  # ch0 = right
            blocks.append((num / den, f))
        return blocks
    pos = 0  # host tap
    while pos + 12 <= len(d):
        rate, n = struct.unpack_from('<dI', d, pos); pos += 12
        f = array.array('f'); f.frombytes(d[pos:pos + 8 * n]); pos += 8 * n
        blocks.append((rate, f))
    return blocks


def frames(blocks):
    """Yield (time_seconds, rate, L, R)."""
    t = 0.0
    for rate, f in blocks:
        dt = 1.0 / rate
        for i in range(0, len(f), 2):
            yield t, rate, f[i], f[i + 1]
            t += dt


def db(x):
    return -math.inf if x <= 0 else 20 * math.log10(x)


def window_stats(blocks, a, b):
    peak, ss, n = 0.0, 0.0, 0
    for t, _, l, r in frames(blocks):
        if t < a: continue
        if t >= b: break
        peak = max(peak, abs(l), abs(r)); ss += l * l + r * r; n += 2
    return peak, (math.sqrt(ss / n) if n else 0.0), n // 2


def levels(blocks, start=0.0, stop=math.inf):
    sec = {}
    rates = set()
    for t, rate, l, r in frames(blocks):
        if t < start: continue
        if t >= stop: break
        rates.add(round(rate, 3))
        e = sec.setdefault(int(t), [0.0, 0.0, 0])
        e[0] = max(e[0], abs(l), abs(r)); e[1] += l * l + r * r; e[2] += 2
    print('rates', sorted(rates))
    for k in sorted(sec):
        p, ss, c = sec[k]
        print('%4d s  peak %7.1f dBFS  rms %7.1f dBFS' % (k, db(p), db(math.sqrt(ss / c))))


def excerpt(blocks, start, length, out):
    sel = [(t, rate, l, r) for t, rate, l, r in frames(blocks) if start <= t < start + length]
    if not sel: raise SystemExit('empty excerpt')
    rate = sel[0][1]
    outrate = int(round(rate))
    # Resample (linear) onto the first block's rate in case the source rate changes.
    ts = [x[0] for x in sel]
    res = array.array('h')
    j = 0
    n = int(length * outrate)
    for k in range(n):
        t = start + k / outrate
        while j + 1 < len(ts) and ts[j + 1] <= t: j += 1
        if j + 1 >= len(ts): break
        u = (t - ts[j]) / (ts[j + 1] - ts[j]) if ts[j + 1] > ts[j] else 0.0
        for c in (2, 3):
            v = sel[j][c] * (1 - u) + sel[j + 1][c] * u
            res.append(max(-32768, min(32767, int(round(v * 32767)))))
    w = wave.open(out, 'wb'); w.setnchannels(2); w.setsampwidth(2); w.setframerate(outrate)
    w.writeframes(res.tobytes()); w.close()
    print('wrote', out, 'rate', outrate, 'frames', len(res) // 2)


def main():
    cmd, path = sys.argv[1], sys.argv[2]
    blocks = load(path)
    if cmd == 'levels':
        a = float(sys.argv[sys.argv.index('--from') + 1]) if '--from' in sys.argv else 0.0
        b = float(sys.argv[sys.argv.index('--to') + 1]) if '--to' in sys.argv else math.inf
        levels(blocks, a, b)
    elif cmd == 'excerpt':
        excerpt(blocks, float(sys.argv[3]), float(sys.argv[4]), sys.argv[5])
    elif cmd == 'summary':
        for w in sys.argv[3:]:
            a, b = map(float, w.split('-'))
            p, r, n = window_stats(blocks, a, b)
            print('%s  frames %d  peak %.1f dBFS  rms %.1f dBFS' % (w, n, db(p), db(r)))
    else:
        raise SystemExit(__doc__)


if __name__ == '__main__':
    main()
