"""lighting_mood = arcade must be byte-identical to the renderer without the option.

usage: check_identity.py WORKDIR --head HEAD_EXE --exe NEW_EXE [--slugs a,b,c] [--warm 8]

Renders each snapshot with the reference executable (twice: the second run shows whether the configuration is deterministic
at all) and with the new one, option unset, for: no ray tracing, ray-traced lighting High, RT High + RTGI High, path tracing
High. Compares the SHA-256 of the pictures. Exit 1 on a difference in a deterministic configuration.
"""
import argparse, hashlib, pathlib, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import render_moods as rm

CONFIGS = {"off": {}, "rt_high": {"GDL_SCENE_RT": "high"}, "rt_gi": {"GDL_SCENE_RT": "high", "GDL_SCENE_RT_GI": "high"},
           "pt_high": {"GDL_SCENE_RT": "high", "GDL_SCENE_PT": "high"}}


def sha(p):
    return hashlib.sha256(pathlib.Path(p).read_bytes()).hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work"); ap.add_argument("--head", required=True); ap.add_argument("--exe", required=True)
    ap.add_argument("--slugs", default="castle-a4,hell-f2,sky-k3,dream-j2"); ap.add_argument("--warm", type=int, default=8)
    a = ap.parse_args()
    slugs = a.slugs.split(",")
    work = pathlib.Path(a.work)
    bad = 0
    for name, env in CONFIGS.items():
        # first run of each executable warms its shader cache (the very first frame after a cold compile can differ)
        rm.run(work / "head", a.head, slugs[:1], tag="_warmup", env=env, warm=1, quiet=True)
        rm.run(work / "new", a.exe, slugs[:1], tag="_warmup", env=env, warm=1, quiet=True)
        # without ray tracing one frame is compared (effects with their own clock make warmed frames differ from run to run
        # in the reference itself); the ray-traced configurations need the warm frames for their temporal passes
        warm = 0 if name == "off" else a.warm
        rm.run(work / "head", a.head, slugs, tag=f"_{name}_a", env=env, warm=warm, quiet=True)
        rm.run(work / "head", a.head, slugs, tag=f"_{name}_b", env=env, warm=warm, quiet=True)
        rm.run(work / "new", a.exe, slugs, tag=f"_{name}", env=env, warm=warm, quiet=True)
        for s in slugs:
            h1, h2, n = sha(work / "head" / f"{s}_{name}_a.png"), sha(work / "head" / f"{s}_{name}_b.png"), sha(work / "new" / f"{s}_{name}.png")
            det = h1 == h2
            same = n == h1
            print(f"{name:8s} {s:10s} reference {h1[:16]} {'deterministic' if det else 'NOT deterministic'}; new {n[:16]} {'IDENTICAL' if same else 'DIFFERENT'}")
            if det and not same:
                bad += 1
    print("result:", "FAILED" if bad else "arcade is byte-identical in every deterministic configuration")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
