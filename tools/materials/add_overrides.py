"""Adds reviewed per-texture profile overrides (hash prefix -> profile or "skip") to overrides.json.
usage: add_overrides.py TEXTURE_DIR profile=prefix,prefix,... [profile=...]   e.g.  add_overrides.py dump gold=4257d5 skip=8026a2,809d3f
The hash prefix is the first hex digits printed on the review sheets (6 are enough)."""
import json
import sys
from pathlib import Path

folder = Path(sys.argv[1])
path = Path(__file__).resolve().parent / "overrides.json"
ov = json.loads(path.read_text()) if path.exists() else {}
names = [f.stem for f in folder.glob("*.rgba")]
for spec in sys.argv[2:]:
    profile, prefixes = spec.split("=", 1)
    for p in prefixes.split(","):
        hits = [n for n in names if n.startswith(p)]
        if len(hits) != 1:
            print("prefix", p, "matches", len(hits), "textures; skipped")
            continue
        ov[hits[0]] = profile
path.write_text(json.dumps(ov, indent=1, sort_keys=True))
print(len(ov), "overrides")
