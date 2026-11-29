"""Keeps only the screenshots taken while the game is in one of the wanted states (bot.log 'game state A -> B'),
converts them to PNG and deletes the rest, so a long headless run with a host-seconds shot window stays small.
usage: shotkeeper.py RUN_DIR SHOT_DIR STATE[,STATE...]"""
import glob, os, re, sys, time
from PIL import Image

run, shots, want = sys.argv[1], sys.argv[2], set(sys.argv[3].split(','))
keep = os.path.join(shots, 'keep'); os.makedirs(keep, exist_ok=True)
state = None
while True:
    try:
        t = open(os.path.join(run, 'bot.log'), errors='replace').read()
        m = re.findall(r'game state \w+ -> (\w+)', t)
        if m: state = m[-1]
    except OSError:
        pass
    fs = sorted(glob.glob(os.path.join(shots, '*.ppm')))
    for f in fs[:-1]:                       # the newest may still be written
        try:
            if state in want:
                Image.open(f).save(os.path.join(keep, os.path.basename(f)[:-4] + f'_gs{state}.png'))
            os.remove(f)
        except OSError:
            pass
    if os.path.exists(os.path.join(run, 'summary.json')):
        break
    time.sleep(2)
