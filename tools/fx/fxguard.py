"""Draw-presence guard (fxcore3): special_fx may only ADD to the arcade's own effect draws, never remove them.

  python -I guard.py EXE OUTDIR A.snap B.snap [A2 B2 ...]     (pairs of adjacent snapshots)

For each pair it renders t = 0.5 / 1.0 with special_fx off and with special_fx standard restricted to the layers that act
on the original draws themselves (L1 emissive lift, L2 lights: GDL_SPFX_LAYERS=0x3), and also high with the same mask.
Every original (non-virtual) effect draw in the spfx log is listed with its screen position and radius; it passes when
its disc keeps its pixels: no more than 1 % of the disc goes darker than off by more than 24 (luma), and the disc mean
does not fall. Full frames are also checked for any darker pixel cluster. Exit code 1 on any failure."""
import os
import re
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageChops, ImageStat

DISK = "D:/Arcade/AI/aCORES/GDL DECOMP/roms/gauntdl.img"
WT = "D:/Arcade/AI/aCORES/GDL-FX"
TS = ["0.5000", "1.0000"]
EM = re.compile(r"spfx:   scr (-?[\d.]+) (-?[\d.]+)\nspfx:   #\d+ (\S+) (\S+) .*?node ([0-9A-F]+) tex ([0-9A-F]+) src (\d) add (\d).*?\(([\d.]+) px\).*?(virtual)?\n")


def render(exe, out, level, a, b, layers=None, log=0):
    e = {k: v for k, v in os.environ.items() if not k.startswith("GDL_")}
    e.update(GDL_SCENE_SPECIAL_FX=str(level), GDL_SPFX_MAP=f"{WT}/assets/fx/effect_map.json", GDL_SPFX_TUNE=f"{WT}/assets/fx/tune",
             GDL_SCENE_PROPS="1", GDL_SPFX_LOG=str(log))
    if layers is not None:
        e["GDL_SPFX_LAYERS"] = layers
    r = subprocess.run([exe, str(a), str(b), "--disk", DISK, "--out", str(out), "--size", "1280x960", "--msaa", "4", "--mips", "--aniso", "8",
                        "--t", ",".join(TS)], env=e, capture_output=True, text=True)
    return r.stdout + r.stderr


def frames_of(log):
    """emitter lists per rendered frame (the core logs one 'spfx: frame' block per frame; the first is the warm-up of t=0.5)"""
    blocks = re.split(r"spfx: frame \d+ ", log)[1:]
    out = []
    for bl in blocks:
        em = []
        for m in EM.finditer(bl + "\n"):
            if m.group(10):
                continue
            em.append(dict(x=float(m.group(1)), y=float(m.group(2)), cat=m.group(3), el=m.group(4), node=m.group(5), tex=m.group(6),
                           src=int(m.group(7)), add=int(m.group(8)), rpx=float(m.group(9))))
        out.append(em)
    return out


def check(off_png, on_png, emitters):
    a = Image.open(off_png).convert("L"); b = Image.open(on_png).convert("L")
    W, H = a.size
    dark = ImageChops.subtract(a, b).point(lambda v: 255 if v > 24 else 0)
    fails, listed = [], 0
    for e in emitters:
        if e["x"] < 0 or e["y"] < 0 or e["x"] >= W or e["y"] >= H or e["rpx"] < 2:
            continue
        listed += 1
        r = max(4.0, min(e["rpx"], 300.0))
        box = (int(max(0, e["x"] - r)), int(max(0, e["y"] - r)), int(min(W, e["x"] + r)), int(min(H, e["y"] + r)))
        if box[2] <= box[0] or box[3] <= box[1]:
            continue
        n = (box[2] - box[0]) * (box[3] - box[1])
        lost = ImageStat.Stat(dark.crop(box)).sum[0] / 255.0
        mo, mn = ImageStat.Stat(a.crop(box)).mean[0], ImageStat.Stat(b.crop(box)).mean[0]
        if lost > 0.01 * n or mn < mo - 1.0:
            fails.append(f"{e['cat']}/{e['el']} node {e['node']} tex {e['tex']} add {e['add']} at {e['x']:.0f},{e['y']:.0f} r {r:.0f}: "
                         f"{lost:.0f}/{n} px darker, mean {mo:.1f} -> {mn:.1f}")
    total_dark = int(ImageStat.Stat(dark).sum[0] / 255.0)
    return listed, fails, total_dark


def main():
    exe, out = str(Path(sys.argv[1]).resolve()), Path(sys.argv[2])
    out.mkdir(parents=True, exist_ok=True)
    pairs = list(zip(sys.argv[3::2], sys.argv[4::2]))
    bad = 0
    for k, (a, b) in enumerate(pairs):
        tag = f"{Path(a).parent.name}_{Path(a).stem}"
        render(exe, out / f"{tag}_off", 0, a, b)
        for lv, name in ((1, "std"), (2, "high")):
            log = render(exe, out / f"{tag}_{name}", lv, a, b, layers="0x3", log=2)
            frames = frames_of(log)
            for i, t in enumerate(TS):
                em = frames[i] if i < len(frames) else []
                st = t.replace(".", "")[:4]
                listed, fails, total = check(out / f"{tag}_off_t{st}.png", out / f"{tag}_{name}_t{st}.png", em)
                status = "FAIL" if fails or total > 50 else "ok"
                bad += status == "FAIL"
                print(f"{status} {tag} {name} t={t}: {listed} original effect draws on screen, {len(fails)} lost, {total} px darker in the frame")
                for f in fails:
                    print("    ", f)
        for p in out.glob(f"{tag}_*.png"):
            p.unlink()
    print("GUARD", "FAILED" if bad else "PASSED", f"({bad} failing frames)")
    sys.exit(1 if bad else 0)


main()
