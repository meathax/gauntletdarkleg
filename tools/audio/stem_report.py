"""Measurements for the music / voice stems (docs/audio/STEMS.md). Needs numpy, scipy and PIL.

  stem_report.py compare MIX.gdlpcm A.gdlpcm [B.gdlpcm ...]   exact comparison of captures (identity / sum tests)
  stem_report.py levels FILE.gdlpcm [--window 1.0]            per-window peak / RMS dBFS of a capture
  stem_report.py lufs FILE.wav                                BS.1770-4 integrated loudness, LRA, sample peak of a WAV
  stem_report.py spec FILE.(wav|gdlpcm) OUT.png [--start S] [--dur S] [--max-hz F]
  stem_report.py leak STEM.gdlpcm MIX.gdlpcm [--window 0.25]  stem energy relative to the mix per window
Captures are GDLPCM1 files (docs/audio_output.md): int16, DCS channel 0 = right, channel 1 = left.
"""
import argparse
import struct
import sys

import numpy as np


def read_gdlpcm(path):
    data = open(path, 'rb').read()
    if data[:8] != b'GDLPCM1\0':
        raise SystemExit('not a GDLPCM1 capture: ' + path)
    pos, blocks, rates = 24, [], []
    while pos + 12 <= len(data):
        num, den, frames = struct.unpack_from('<III', data, pos)
        pos += 12
        blocks.append(np.frombuffer(data, dtype='<i2', count=frames * 2, offset=pos).reshape(frames, 2))
        rates.append(num / den)
        pos += frames * 4
    pcm = np.concatenate(blocks) if blocks else np.zeros((0, 2), np.int16)
    return pcm, (rates[0] if rates else 31250.0), [len(b) for b in blocks]


def read_wav(path):
    from scipy.io import wavfile
    rate, x = wavfile.read(path)
    if x.dtype == np.int16:
        x = x.astype(np.float32) / 32768
    return rate, x.astype(np.float64).reshape(len(x), -1)


def db(x):
    return 20 * np.log10(np.maximum(x, 1e-12))


def cmd_compare(a):
    mix, _, mixblocks = read_gdlpcm(a.mix)
    parts = [read_gdlpcm(p)[0] for p in a.parts]
    n = min(len(mix), *[len(p) for p in parts])
    print('frames: mix %d, parts %s' % (len(mix), [len(p) for p in parts]))
    total = sum(p[:n].astype(np.int64) for p in parts)
    diff = total - mix[:n].astype(np.int64)
    nz = np.nonzero(np.any(diff != 0, axis=1))[0]
    print('sum of parts vs mix over %d frames: %d differing frames, max abs diff %d LSB' % (n, len(nz), int(np.abs(diff).max()) if n else 0))
    if len(nz):
        print('first difference at frame %d (%.3f s)' % (nz[0], nz[0] / 31250.0))
    for p, path in zip(parts, a.parts):
        print('  %s: peak %d, rms %.1f LSB' % (path, int(np.abs(p).max()), float(np.sqrt(np.mean(p.astype(np.float64) ** 2)))))


def windows(pcm, rate, w):
    n = int(rate * w)
    for i in range(0, len(pcm) - n + 1, n):
        yield i / rate, pcm[i:i + n].astype(np.float64) / 32768


def cmd_levels(a):
    pcm, rate, _ = read_gdlpcm(a.file)
    for t, x in windows(pcm, rate, a.window):
        print('%7.2f s  peak %7.1f dBFS  rms %7.1f dBFS' % (t, db(np.abs(x).max()), db(np.sqrt(np.mean(x ** 2)))))


def kweight(x, fs):
    from scipy.signal import bilinear, lfilter
    # BS.1770-4 stage 1 (high shelf) and stage 2 (RLB high-pass) designed for any rate from the analog prototypes.
    f0, G, Q = 1681.974450955533, 3.999843853973347, 0.7071752369554196
    K = np.tan(np.pi * f0 / fs)
    Vh = 10 ** (G / 20)
    Vb = Vh ** 0.4996667741545416
    a0 = 1 + K / Q + K * K
    b = [(Vh + Vb * K / Q + K * K) / a0, 2 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0]
    a = [1, 2 * (K * K - 1) / a0, (1 - K / Q + K * K) / a0]
    y = lfilter(b, a, x, axis=0)
    f0, Q = 38.13547087602444, 0.5003270373238773
    K = np.tan(np.pi * f0 / fs)
    a = [1, 2 * (K * K - 1) / (1 + K / Q + K * K), (1 - K / Q + K * K) / (1 + K / Q + K * K)]
    return lfilter([1, -2, 1], a, y, axis=0)


def lufs(x, fs):
    """Integrated loudness (gated, -70 LUFS absolute and -10 LU relative) and LRA from 3 s windows (short-term)."""
    y = kweight(x, fs)
    n400, hop = int(0.4 * fs), int(0.1 * fs)
    ms = [np.sum(np.mean(y[i:i + n400] ** 2, axis=0)) for i in range(0, len(y) - n400 + 1, hop)]
    ms = np.array(ms)
    ml = -0.691 + 10 * np.log10(np.maximum(ms, 1e-12))
    keep = ml > -70
    if not keep.any():
        return -70.0, 0.0
    rel = -0.691 + 10 * np.log10(np.mean(ms[keep])) - 10
    gated = ms[ml > max(-70, rel)]
    integrated = -0.691 + 10 * np.log10(np.mean(gated)) if len(gated) else -70.0
    n3 = int(3 * fs)
    st = np.array([-0.691 + 10 * np.log10(max(np.sum(np.mean(y[i:i + n3] ** 2, axis=0)), 1e-12)) for i in range(0, len(y) - n3 + 1, hop * 5)])
    st = st[st > -70]
    if len(st):
        st_rel = -0.691 + 10 * np.log10(np.mean(10 ** ((st + 0.691) / 10))) - 20
        st = st[st > st_rel]
    lra = float(np.percentile(st, 95) - np.percentile(st, 10)) if len(st) > 3 else 0.0
    return float(integrated), lra


def cmd_lufs(a):
    rate, x = read_wav(a.file)
    i, lra = lufs(x[:, :2], rate)
    print('%s: integrated %.1f LUFS, LRA %.1f LU, sample peak %.1f dBFS, %.1f s at %d Hz' %
          (a.file, i, lra, db(np.abs(x).max()), len(x) / rate, rate))


def colour(v):
    # perceptual-ish ramp black -> purple -> orange -> pale yellow
    stops = np.array([[0, 0, 4], [40, 11, 84], [101, 21, 110], [159, 42, 99], [212, 72, 66], [245, 125, 21], [250, 193, 39], [252, 255, 164]], float)
    p = np.clip(v, 0, 1) * (len(stops) - 1)
    i = np.minimum(p.astype(int), len(stops) - 2)
    f = (p - i)[..., None]
    return (stops[i] * (1 - f) + stops[i + 1] * f).astype(np.uint8)


def cmd_spec(a):
    from PIL import Image
    from scipy.signal import stft
    if a.file.endswith('.wav'):
        rate, x = read_wav(a.file)
        mono = x.mean(axis=1)
    else:
        pcm, rate, _ = read_gdlpcm(a.file)
        mono = pcm.astype(np.float64).mean(axis=1) / 32768
    s0 = int(a.start * rate)
    mono = mono[s0:s0 + int(a.dur * rate)] if a.dur else mono[s0:]
    nper = 2048 if rate > 40000 else 1536
    f, t, z = stft(mono, rate, window='hann', nperseg=nper, noverlap=nper * 3 // 4)
    mag = db(np.abs(z) / (nper / 4))
    keep = f <= a.max_hz
    mag = mag[keep]
    img = colour((mag + 125) / 85)[::-1]
    h, w = img.shape[:2]
    im = Image.fromarray(img)
    im = im.resize((min(1400, max(w, 700)), 520), Image.BILINEAR)
    im.save(a.out, optimize=True)
    print('wrote %s (%dx%d), %.1f s, 0-%d Hz' % (a.out, im.width, im.height, len(mono) / rate, int(f[keep][-1])))


def cmd_leak(a):
    stem, rate, _ = read_gdlpcm(a.stem)
    mix, _, _ = read_gdlpcm(a.mix)
    n = min(len(stem), len(mix))
    ws = int(rate * a.window)
    rows = []
    for i in range(0, n - ws + 1, ws):
        s = np.sqrt(np.mean((stem[i:i + ws].astype(np.float64) / 32768) ** 2))
        m = np.sqrt(np.mean((mix[i:i + ws].astype(np.float64) / 32768) ** 2))
        rows.append((i / rate, db(s), db(m)))
    active = [r for r in rows if r[1] > -70]
    print('%d windows of %.2f s; stem active (> -70 dBFS RMS) in %d (%.1f%%)' % (len(rows), a.window, len(active), 100.0 * len(active) / max(1, len(rows))))
    if active:
        ratio = np.array([r[1] - r[2] for r in active])
        print('stem RMS relative to mix when active: median %.1f dB, max %.1f dB' % (np.median(ratio), ratio.max()))
    for r in rows[:int(a.show)]:
        print('  %7.2f s  stem %7.1f  mix %7.1f' % r)


def main():
    p = argparse.ArgumentParser()
    sub = p.add_subparsers(dest='cmd', required=True)
    c = sub.add_parser('compare'); c.add_argument('mix'); c.add_argument('parts', nargs='+'); c.set_defaults(fn=cmd_compare)
    c = sub.add_parser('levels'); c.add_argument('file'); c.add_argument('--window', type=float, default=1.0); c.set_defaults(fn=cmd_levels)
    c = sub.add_parser('lufs'); c.add_argument('file'); c.set_defaults(fn=cmd_lufs)
    c = sub.add_parser('spec'); c.add_argument('file'); c.add_argument('out'); c.add_argument('--start', type=float, default=0)
    c.add_argument('--dur', type=float, default=0); c.add_argument('--max-hz', type=float, default=24000); c.set_defaults(fn=cmd_spec)
    c = sub.add_parser('leak'); c.add_argument('stem'); c.add_argument('mix'); c.add_argument('--window', type=float, default=0.25)
    c.add_argument('--show', type=int, default=0); c.set_defaults(fn=cmd_leak)
    a = p.parse_args()
    a.fn(a)


if __name__ == '__main__':
    main()
