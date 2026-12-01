r"""Build the HD sound pack (docs/audio/SOUND_ENGINE.md) into <repo>/hd_sound/.

    python -I tools/audio/library_index.py
    python -I tools/audio/build_sound_pack.py [--packer build/play-current/gdl_sound_pack.exe]

Regenerates tools/audio/maps/sound_design.map, packs it with gdl_sound_pack (every clip decoded, conditioned and
stored as 16-bit PCM, so library files are never shipped loose), compresses that to version 3 (every clip Opus,
tools/audio/compress_sound_pack.py; --raw keeps version 1) and writes:
  hd_sound/sound_design.gdlsnd   the pack the player loads when Settings > Audio > HD sound is Enhanced
  hd_sound/index.txt             pack size and SHA-256 (tools/package/verify_package.py checks it)
  hd_sound/CREDITS.txt           attribution for every Creative Commons source the pack uses
hd_sound/ is untracked, like hd_textures/; tools/package/make_package.py ships it when index.txt exists.
"""
import argparse, hashlib, json, pathlib, re, shutil, subprocess, sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
LIB = ROOT / "third_party/audio_library/sfx"
OUT = ROOT / "hd_sound"
MAP = ROOT / "tools/audio/maps/sound_design.map"
STAGE = ROOT / "build/hd_sound_raw"  # version 1 pack before compression (removed afterwards)


def manifest_entries():
    """Repo-relative file path -> manifest record, for every source that lists files."""
    by_file = {}
    for man in LIB.glob("*/MANIFEST*.json"):
        data = json.loads(man.read_text(encoding="utf-8"))
        records = data if isinstance(data, list) else data.get("files", data.get("items", []))
        for rec in records:
            if not isinstance(rec, dict):
                continue
            for key in ("file", "dir"):
                if rec.get(key):
                    by_file[pathlib.PurePosixPath(rec[key]).as_posix()] = rec
            for f in rec.get("files", []) if isinstance(rec.get("files"), list) else []:
                if isinstance(f, dict) and f.get("file"):
                    by_file[pathlib.PurePosixPath(f["file"]).as_posix()] = {**rec, **f}
    return by_file


def credit_for(path, by_file):
    rel = path.relative_to(ROOT).as_posix()
    if rel in by_file:
        return by_file[rel]
    for parent in pathlib.PurePosixPath(rel).parents:  # pack-level records list their directory
        if parent.as_posix() in by_file:
            return by_file[parent.as_posix()]
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--packer", default=str(ROOT / "build/play-current/gdl_sound_pack.exe"))
    ap.add_argument("--raw", action="store_true", help="ship the version 1 (raw PCM) pack instead of compressing it")
    a = ap.parse_args()
    a.packer = str(pathlib.Path(a.packer).resolve())
    subprocess.run([sys.executable, "-I", str(ROOT / "tools/audio/build_sound_map.py")], check=True)
    # The packer writes version 1 (raw PCM) into a staging folder; compress_sound_pack.py turns it into version 3
    # (every clip Opus, docs/audio/SOUND_ENGINE.md) in hd_sound/. The player decodes effect clips at load and streams ambience beds from
    # the compressed data, so version 2 also keeps the beds out of memory (docs/audio/AMBIENCE.md).
    out = OUT if a.raw else STAGE
    out.mkdir(parents=True, exist_ok=True)
    pack = out / "sound_design.gdlsnd"
    subprocess.run([a.packer, str(MAP), str(pack)], check=True)
    digest = hashlib.sha256(pack.read_bytes()).hexdigest()
    (out / "index.txt").write_text(f"sound_design.gdlsnd {pack.stat().st_size} {digest}\n", encoding="ascii", newline="\n")
    # Credits: every file the map uses, grouped by licence; CC BY sources need their attribution.
    files = sorted({(MAP.parent / f).resolve() for f in re.findall(r'"([^"]+)"', MAP.read_text(encoding="utf-8"))})
    by_file = manifest_entries()
    groups, unknown = {}, []
    for f in files:
        rel = f.relative_to(ROOT).as_posix()
        source = rel.split("/sfx/", 1)[1].split("/", 1)[0]
        rec = credit_for(f, by_file)
        lic = (rec or {}).get("licence") or (rec or {}).get("license") or ""
        if source == "sonniss":
            lic = "Sonniss #GameAudioGDC Bundle licence (royalty-free, no attribution required)"
        elif source == "kenney":
            lic = "CC0 (Kenney)"
        elif source == "archive_org" and not lic:
            lic = "Public Domain Mark (archive.org item metadata)"
        elif source == "99sounds" and not lic:
            lic = "99Sounds licence (royalty-free, no attribution required)"
        text = (rec or {}).get("attribution_text") or ""
        if not lic:
            unknown.append(rel)
        groups.setdefault(lic or "UNKNOWN", []).append((f.name, text))
    lines = ["Gauntlet Dark Legacy PC port - HD sound credits", "",
             "The HD sound design uses these recordings, edited (trimmed, level-matched, resampled) and packed into",
             "sound_design.gdlsnd. Thank you to every recordist and sound designer below.", ""]
    for lic in sorted(groups):
        lines += [f"== {lic} ({len(groups[lic])} files)", ""]
        for name, text in sorted(groups[lic]):
            lines.append(f"  {name}" + (f"\n      {text}" if text else ""))
        lines.append("")
    (out / "CREDITS.txt").write_text("\n".join(lines), encoding="utf-8", newline="\n")
    print(f"raw pack: {pack.stat().st_size / 1048576:.0f} MB, {len(files)} source files, credits for {len(groups)} licences")
    if not a.raw:
        OUT.mkdir(exist_ok=True)
        subprocess.run([sys.executable, "-I", str(ROOT / "tools/audio/compress_sound_pack.py"), "--src", str(STAGE),
                        "--out", str(OUT)], check=True)
        shutil.rmtree(STAGE)
        report = OUT / "compress_report.json"  # per-clip quality report: evidence, not part of the pack
        if report.exists():
            (ROOT / "build").mkdir(exist_ok=True)
            shutil.move(str(report), str(ROOT / "build/hd_sound_compress_report.json"))
        print(f"hd_sound: {(OUT / 'sound_design.gdlsnd').stat().st_size / 1048576:.0f} MB pack (compressed)")
    if unknown:
        print(f"{len(unknown)} files without a manifest licence (listed under UNKNOWN in CREDITS.txt):", *unknown[:20], sep="\n  ")


if __name__ == "__main__":
    main()
