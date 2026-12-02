"""Render gameplay snapshots headless with a set of environment variables (lighting mood, ray tracing, ...).

usage: render_moods.py OUTDIR --exe EXE [--root MAIN_CHECKOUT] [--slugs a,b] [--size 800x450] [--tag _moody]
                       [--env GDL_SCENE_LIGHTING_MOOD=moody --env GDL_SCENE_RT=high ...] [--warm 24] [--msaa 4]
                       [--arg --no-gamma ...] [--bench N]

The snapshots are the 63 of build/cinematic-grade-tools/captures.jsonl in the main checkout (read only). --warm N renders N
frames first (GDL_SCENE_WARM), which the ray-traced tiers need to accumulate. The shader cache lives in OUTDIR/../shader_cache.
Importable: run(...) returns {slug: stdout}.
"""
import argparse, json, os, pathlib, subprocess, sys

MAIN = pathlib.Path(r"D:/Arcade/AI/aCORES/GDL DECOMP")
REALM_OF = {"test": 0, "castle": 1, "mount": 2, "desert": 3, "forest": 4, "temple": 5, "hell": 6, "town": 7, "battle": 8,
            "ice": 9, "dream": 10, "sky": 11, "secret": 12}
# one or two snapshots of every realm: the evidence set of the option
EVIDENCE = ["castle-a1", "castle-a4", "mount-b2", "desert-c1", "forest-d2", "temple-e1", "hell-f1", "town-g1", "battle-h2",
            "ice-i2", "dream-j2", "sky-k3", "secret-s2", "castle-a2", "hell-f2", "town-g4"]


def captures(root=MAIN):
    seen = {}
    for line in open(root / "build/cinematic-grade-tools/captures.jsonl"):
        c = json.loads(line)
        seen.setdefault(c["slug"], c)
    return seen


def run(out, exe, slugs=None, size="800x450", tag="", env=None, warm=0, msaa=4, args=(), root=MAIN, bench=0, quiet=False):
    out = pathlib.Path(out).resolve()
    exe = pathlib.Path(exe).resolve()
    out.mkdir(parents=True, exist_ok=True)
    cache = out.parent / "shader_cache"
    cache.mkdir(exist_ok=True)
    caps = captures(root)
    e = dict(os.environ)
    for k in [k for k in e if k.startswith("GDL_SCENE_")]:
        del e[k]
    e.update(env or {})
    if warm:
        e["GDL_SCENE_WARM"] = str(warm)
    res = {}
    for s in (slugs or list(caps)):
        snap = out / (s + ".snap")
        snap.write_bytes(bytes(824) + (root / caps[s]["file"].replace("\\", "/")).read_bytes())
        cmd = [str(exe), str(snap), "--disk", str(root / "roms/gauntdl.img"), "--out", str(out / (s + tag)), "--size", size,
               "--aspect", "16:9", "--msaa", str(msaa), "--aniso", "8", "--no-hud", "--draw-distance", "max",
               "--shader-cache", str(cache)] + list(args)
        if bench:
            cmd += ["--bench", str(bench)]
        r = subprocess.run(cmd, capture_output=True, text=True, env=e, cwd=str(root))
        snap.unlink()
        res[s] = r.stdout + r.stderr
        bad = [l for l in res[s].splitlines() if "error" in l.lower() or "not available" in l]
        if r.returncode or bad:
            print("FAILED" if r.returncode else "WARNING", s, r.returncode, bad[:3], file=sys.stderr)
        elif not quiet:
            print(s + tag, "ok")
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out"); ap.add_argument("--exe", required=True); ap.add_argument("--root", default=str(MAIN))
    ap.add_argument("--slugs", default=""); ap.add_argument("--size", default="800x450"); ap.add_argument("--tag", default="")
    ap.add_argument("--env", action="append", default=[]); ap.add_argument("--warm", type=int, default=0)
    ap.add_argument("--msaa", type=int, default=4); ap.add_argument("--arg", action="append", default=[])
    ap.add_argument("--bench", type=int, default=0)
    a = ap.parse_args()
    slugs = EVIDENCE if a.slugs == "evidence" else [s for s in a.slugs.split(",") if s]
    res = run(a.out, a.exe, slugs, a.size, a.tag, dict(x.split("=", 1) for x in a.env), a.warm, a.msaa, a.arg, pathlib.Path(a.root), a.bench)
    if a.bench:
        for s, t in res.items():
            print(s, [l for l in t.splitlines() if l.startswith("bench")])


if __name__ == "__main__":
    main()
