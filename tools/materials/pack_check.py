#!/usr/bin/env python3
"""Check the (untracked, 58 MB) material pack against the recorded hashes in tools/materials/expected_pack.json.

  python -I tools/materials/pack_check.py [--pack materials]            check; exit 1 and say why if it differs
  python -I tools/materials/pack_check.py --record [--pack materials]   rewrite expected_pack.json from the pack

The pack is generated deterministically by tools/materials/build_materials.py from the game's own decoded textures, which
need the player's game data. It is therefore not committed (see .gitignore) and package builds cannot regenerate it
without those textures: make_package.py copies the existing pack after check_pack() proves it is byte-identical to the
recorded one. After a deliberate regeneration run --record and commit the new expected_pack.json.
"""
import argparse
import hashlib
import json
import pathlib
import struct
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
EXPECTED = HERE / "expected_pack.json"
FILES = ("materials.gdlmat", "materials.json")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 22), b""):
            h.update(block)
    return h.hexdigest()


def load_expected(path=EXPECTED):
    return json.loads(pathlib.Path(path).read_text(encoding="utf-8"))


def header_entries(pack):
    """Entry count in a GDLMAT01 header, or None when the file is not a pack."""
    with open(pack, "rb") as f:
        head = f.read(32)
    if len(head) < 32 or head[:8] != b"GDLMAT01":
        return None
    return struct.unpack_from("<I", head, 12)[0]


def check_pack(folder, expected_path=None):
    """Problems (empty list = the pack in folder is exactly the recorded one)."""
    folder = pathlib.Path(folder)
    expected_path = pathlib.Path(expected_path or EXPECTED)   # looked up at call time so tests can point it elsewhere
    problems = []
    try:
        expected = load_expected(expected_path)
    except (OSError, ValueError) as error:
        return [f"cannot read {expected_path}: {error}"]
    rows = expected.get("files", {})
    for name in FILES:
        if name not in rows:
            problems.append(f"{expected_path.name} has no entry for {name}")
    for name, row in rows.items():
        path = folder / name
        if not path.is_file():
            problems.append(f"material pack file is missing: {path} (generate it with tools/materials/build_materials.py "
                            "or restore it; package builds cannot regenerate it without the game's textures)")
            continue
        if path.stat().st_size != row["bytes"]:
            problems.append(f"{name}: {path.stat().st_size} bytes, recorded {row['bytes']}")
        elif sha256(path) != row["sha256"]:
            problems.append(f"{name}: SHA-256 differs from the recorded pack (after a deliberate regeneration run "
                            "tools/materials/pack_check.py --record and commit expected_pack.json)")
    pack = folder / "materials.gdlmat"
    if pack.is_file() and not problems:
        entries = header_entries(pack)
        if entries != expected.get("entries"):
            problems.append(f"materials.gdlmat holds {entries} entries, recorded {expected.get('entries')}")
    return problems


def record(folder, expected_path=EXPECTED):
    folder = pathlib.Path(folder)
    for name in FILES:
        if not (folder / name).is_file():
            raise SystemExit(f"{folder / name} is missing")
    entries = header_entries(folder / "materials.gdlmat")
    if entries is None:
        raise SystemExit("materials.gdlmat is not a GDLMAT01 pack")
    data = {"format": "GDLMAT01", "entries": entries,
            "files": {n: {"bytes": (folder / n).stat().st_size, "sha256": sha256(folder / n)} for n in FILES}}
    pathlib.Path(expected_path).write_bytes((json.dumps(data, indent=2) + "\n").encode("utf-8"))   # LF, byte exact
    return data


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--pack", default=str(ROOT / "materials"))
    ap.add_argument("--record", action="store_true", help="rewrite expected_pack.json from --pack")
    a = ap.parse_args()
    if a.record:
        print(json.dumps(record(a.pack), indent=2))
        return 0
    problems = check_pack(a.pack)
    for p in problems:
        print("FAIL " + p)
    print("RESULT " + ("FAIL" if problems else "PASS: material pack matches expected_pack.json"))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
