"""Bed crest check (docs/audio/AMBIENCE.md, Level matching): peak, RMS and crest of every loop window in the cuts manifests; prints windows with crest > 20 dB or RMS < -42 dB. Run from the repo root: python -I tools/audio/ambience/bed_crest.py"""
import json, glob, subprocess, re
LIB = 'third_party/audio_library/sfx/'
for m in glob.glob(LIB + '*/ambience_cuts/MANIFEST.json'):
    for e in json.load(open(m, encoding='utf-8')):
        if e.get('kind') != 'window': continue
        f = e['file']
        r = subprocess.run(['ffmpeg', '-nostats', '-i', f, '-af', 'astats=measure_overall=Peak_level+RMS_level:measure_perchannel=none', '-f', 'null', '-'], capture_output=True, text=True, errors='replace').stderr
        pk = re.findall(r'Peak level dB: (-?[\d.]+)', r); rm = re.findall(r'RMS level dB: (-?[\d.]+)', r)
        if not pk: print('ERR', f); continue
        p, q = float(pk[-1]), float(rm[-1])
        if p - q > 20 or q < -42: print(f"{f.rsplit('/',1)[1]:34} pk {p:6.1f} rms {q:6.1f} crest {p-q:5.1f}")
