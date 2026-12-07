"""World sound survey: renders every gameplay snapshot headless with the offline renderer and collects what the renderer's
world-sound scan (runtime/scene_render/scene_world_sound.inl) publishes, plus every texture name it classified.

usage: python -I tools/audio/world/survey.py OUTDIR [--slugs a,b] [--exe build/agent_world/scene/gdl_scene_render.exe]

Writes OUTDIR/<slug>.<cam>.dump (level kind id flags lo.xyz hi.xyz speed), OUTDIR/names.txt (level model index mesh_type
kind name) and OUTDIR/survey.json (per level: sources by kind). The snapshot camera and a pulled-back one are rendered
(draw distance max) so the scan sees most of the level around the snapshot. Read by emitters.py dry-run.
"""
import argparse, json, os, pathlib, subprocess, sys

R = pathlib.Path(__file__).resolve().parents[3]
CAMS = {"near": None, "far": "0,-150,-250,0,-18", "left": "0,-60,-80,90,-20", "right": "0,-60,-80,270,-20", "back": "0,-60,-80,180,-20"}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--slugs", default="")
    ap.add_argument("--exe", default=str(R / "build/agent_world/scene/gdl_scene_render.exe"))
    a = ap.parse_args()
    out = pathlib.Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    seen = {}
    for line in open(R / "build/cinematic-grade-tools/captures.jsonl"):
        c = json.loads(line)
        seen.setdefault(c["slug"], (c["file"], c["id"]))
    want = [s for s in a.slugs.split(",") if s] or list(seen)
    names = out / "names.txt"
    survey = {}
    for s in want:
        f, lid = seen[s]
        snap = out / (s + ".snap")
        snap.write_bytes(bytes(824) + (R / f.replace("\\", "/")).read_bytes())
        kinds = {}
        for cam, pose in CAMS.items():
            dump = out / f"{s}.{cam}.dump"
            env = dict(os.environ, GDL_WORLD_SOUND_DUMP=str(dump), GDL_WORLD_SOUND_NAMES=str(names), GDL_SCENE_SKY="0")
            cmd = [a.exe, str(snap), "--disk", str(R / "roms/gauntdl.img"), "--out", str(out / f"{s}.{cam}"), "--size", "320x180",
                   "--no-hud", "--draw-distance", "max", "--shader-cache", str(R / "build/agent_world/shc")]
            if pose:
                cmd += ["--cam", pose]
            subprocess.run(cmd, capture_output=True, text=True, env=env)
            png = out / f"{s}.{cam}.png"
            if cam != "far" and png.exists():
                png.unlink()
            if dump.exists():
                for ln in dump.read_text().splitlines():
                    p = ln.split()
                    if len(p) == 11:
                        kinds.setdefault(p[1], set()).add(tuple(round(float(x)) for x in p[4:10]))
        snap.unlink()
        survey[s] = {"id": lid, "kinds": {k: sorted(v) for k, v in sorted(kinds.items())}}
        print(s, hex(lid), {k: len(v) for k, v in sorted(kinds.items())}, flush=True)
    (out / "survey.json").write_text(json.dumps(survey, indent=1))


if __name__ == "__main__":
    sys.exit(main())
