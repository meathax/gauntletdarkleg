"""Per-second peak/RMS of a 16-bit stereo WAV. Usage: wav_levels.py FILE"""
import wave, struct, sys, math
w = wave.open(sys.argv[1], 'rb')
ch, sw, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
print('channels', ch, 'width', sw, 'rate', rate, 'seconds %.1f' % (n / rate))
for k in range(int(n // rate)):
    s = struct.unpack('<%dh' % (rate * ch), w.readframes(rate))
    p = max(abs(x) for x in s)
    r = math.sqrt(sum(x * x for x in s) / len(s))
    print('%4d s  peak %6d  rms %8.1f' % (k, p, r))
