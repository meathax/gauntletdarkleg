"""Matched native gameplay renders, UI preservation and in-process texture switching."""
import argparse
import json
import os
from pathlib import Path
import subprocess

import numpy as np
from PIL import Image, ImageDraw

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--renderer', type=Path, required=True)
p.add_argument('--disk', type=Path, required=True)
p.add_argument('--cache', type=Path, required=True)
p.add_argument('--out', type=Path, required=True)
p.add_argument('snapshots', type=Path, nargs='+')
a = p.parse_args()
a.out.mkdir(parents=True, exist_ok=True)
results = []
for number, snapshot in enumerate(a.snapshots):
    for mode in ['original', 'enhanced']:
        prefix = a.out / f'{number}_{mode}'
        command = [str(a.renderer.resolve()), str(snapshot.resolve()), '--disk', str(a.disk.resolve()),
                   '--out', str(prefix.resolve()), '--size', '1280x960', '--aniso', '16', '--mips', '--split-2d']
        env = dict(os.environ, GDL_TEXTURE_MODE=mode, GDL_TEXTURE_DIR=str(a.cache.resolve()))
        with prefix.with_suffix('.log').open('w') as log:
            subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
    original = Image.open(a.out / f'{number}_original.png')
    enhanced = Image.open(a.out / f'{number}_enhanced.png')
    ui_original = np.array(Image.open(a.out / f'{number}_original_2d.png'))
    ui_enhanced = np.array(Image.open(a.out / f'{number}_enhanced_2d.png'))
    changed = int(np.any(np.array(original) != np.array(enhanced), axis=2).sum())
    same_ui = bool(np.array_equal(ui_original, ui_enhanced))
    results.append(dict(snapshot=str(snapshot), changed_pixels=changed, ui_identical=same_ui))
    sheet = Image.new('RGB', (2560, 1008), (20, 20, 24))
    sheet.paste(original, (0, 48)); sheet.paste(enhanced, (1280, 48))
    draw = ImageDraw.Draw(sheet)
    draw.text((20, 15), 'ORIGINAL - recorded gameplay', fill='white')
    draw.text((1300, 15), 'ENHANCED - identical frame and settings', fill='white')
    sheet.save(a.out / f'{number}_comparison.png')
    assert changed and same_ui, results[-1]
command = [str(a.renderer.resolve()), str(a.snapshots[-1].resolve()), '--disk', str(a.disk.resolve()),
           '--out', str((a.out / 'switch').resolve()), '--size', '1280x960', '--aniso', '16', '--mips',
           '--split-2d', '--texture-switch-test']
with (a.out / 'switch.log').open('w') as log:
    subprocess.run(command, env=dict(os.environ, GDL_TEXTURE_MODE='original', GDL_TEXTURE_DIR=str(a.cache.resolve())),
                   stdout=log, stderr=subprocess.STDOUT, check=True)
(a.out / 'checks.json').write_text(json.dumps(results, indent=2))
print(json.dumps(results, indent=2))
