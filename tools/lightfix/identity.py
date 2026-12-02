"""Byte identity of the arcade picture: the same snapshots rendered by a reference executable (main) and this branch's.

usage: identity.py WORK --ref REF_EXE --new NEW_EXE [--slugs a,b,c]
Configurations: every option off (no RT, RT High, PT High), and mood arcade with auto exposure, material model and the traced
highlights (RT High). Prints one line per picture with the SHA-256 verdict.
"""
import argparse, hashlib, pathlib, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "relight"))
import render_moods as rm

CONFIGS = {"off": ({}, 0), "rt_high": ({"GDL_SCENE_RT": "high"}, 8), "pt_high": ({"GDL_SCENE_RT": "high", "GDL_SCENE_PT": "high"}, 8),
           "rt_high_arcade_exposure_specular": ({"GDL_SCENE_RT": "high", "GDL_SCENE_AUTO_EXPOSURE": "1", "GDL_SCENE_MATERIALS": "1",
                                                 "GDL_SCENE_RT_SPECULAR": "1", "GDL_SCENE_LIGHTING_MOOD": "arcade"}, 8)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("work"); ap.add_argument("--ref", required=True); ap.add_argument("--new", required=True)
    ap.add_argument("--slugs", default="castle-a4,town-g5,sky-k3,dream-j2,temple-e1")
    a = ap.parse_args()
    work = pathlib.Path(a.work)
    slugs = a.slugs.split(",")
    same = total = 0
    for name, (env, warm) in CONFIGS.items():
        for tag, exe in (("ref", a.ref), ("new", a.new)):
            rm.run(work / name, exe, slugs, tag=f"_{tag}", env=env, warm=warm, quiet=True)
        for s in slugs:
            h = [hashlib.sha256((work / name / f"{s}_{t}.png").read_bytes()).hexdigest() for t in ("ref", "new")]
            total += 1; same += h[0] == h[1]
            print(f"{name:34s} {s:10s} {'identical' if h[0] == h[1] else 'DIFFERENT'} {h[0][:16]}")
    print(f"{same} of {total} identical")


if __name__ == "__main__":
    main()
