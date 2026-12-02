"""What a light option added: OUT = clamp((B - A) * GAIN) per channel (darker pixels stay black), plus the mean and the
share of changed pixels. usage: diff_gain.py A.png B.png OUT.jpg [GAIN=4]"""
import sys
from PIL import Image, ImageChops, ImageStat

a = Image.open(sys.argv[1]).convert('RGB')
b = Image.open(sys.argv[2]).convert('RGB')
gain = float(sys.argv[4]) if len(sys.argv) > 4 else 4.0
plus = ImageChops.subtract(b, a)
minus = ImageChops.subtract(a, b)
plus.point(lambda v: min(255, int(v * gain))).save(sys.argv[3], quality=88)
changed = ImageChops.add(plus, minus).convert('L').point(lambda v: 255 if v > 2 else 0)
print('%s: brighter mean %.2f, darker mean %.2f (levels of 255), changed %.1f %% of the pixels' %
      (sys.argv[3], sum(ImageStat.Stat(plus).mean) / 3, sum(ImageStat.Stat(minus).mean) / 3, ImageStat.Stat(changed).mean[0] / 2.55))
