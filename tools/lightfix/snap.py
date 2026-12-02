"""Write the gameplay snapshot SLUG as a gdl_scene_render input (824-byte header + RAM). usage: snap.py SLUG OUT.snap"""
import json, pathlib, sys

MAIN = pathlib.Path(r"D:/Arcade/AI/aCORES/GDL DECOMP")
caps = {}
for line in open(MAIN / "build/cinematic-grade-tools/captures.jsonl"):
    c = json.loads(line)
    caps.setdefault(c["slug"], c)
pathlib.Path(sys.argv[2]).write_bytes(bytes(824) + (MAIN / caps[sys.argv[1]]["file"].replace("\\", "/")).read_bytes())
