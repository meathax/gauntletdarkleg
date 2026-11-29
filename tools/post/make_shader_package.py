#!/usr/bin/env python3
"""Build the release layout of the shader data.

Copies exactly the files the shipped presets need out of
third_party/slang-shaders (129 MB) into a small folder:

  OUT/presets/*.slangp     the project presets, #reference paths rewritten
  OUT/shaders/...          the referenced stock presets, shader sources,
                           includes and textures, at their slang-shaders paths,
                           with the licence files that sit beside them
  OUT/shaders/SOURCES.md   upstream, commit, licences, file list with SHA-256

  python -I tools/post/make_shader_package.py --out build/agent_crt/package

The dependency walk is the same as the hot-reload walk in post_chain.cpp:
"#reference" lines, every preset value that names an existing file, and
"#include" lines in shader sources. Sony Megatron is refused (no licence
statement upstream); users who have the full collection can still load it.
"""
import argparse
import hashlib
import pathlib
import re
import shutil
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
SLANG = ROOT / "third_party" / "slang-shaders"

# Stock presets shipped beside the project presets (paths inside slang-shaders).
STOCK = [
    "crt/crt-guest-advanced.slangp",
    "crt/crt-guest-advanced-hd.slangp",
    "crt/crt-royale.slangp",
    "presets/crt-royale-kurozumi.slangp",
    "crt/crt-lottes.slangp",
    "crt/zfast-crt.slangp",
]
REFUSED = re.compile(r"megatron", re.I)   # not shipped until its licence is clear

# Licence of each shipped family, for SOURCES.md (from the notices in the files).
FAMILIES = [
    ("crt/shaders/guest/", "CRT-Guest-Advanced, guest(r) and Dr. Venom", "GPL-2.0-or-later (notice in each file)"),
    ("crt/shaders/crt-royale/", "CRT-Royale, TroggleMonkey", "GPL-2.0-or-later (LICENSE.TXT beside the files)"),
    ("misc/shaders/", "grade and helpers used by the Kurozumi tuning", "GPL-2.0-or-later (notice in each file)"),
    ("crt/shaders/zfast_crt/", "zfast-crt, Greg Hogan (SoltanGris42)", "GPL-2.0-or-later (notice in each file)"),
    ("crt/shaders/crt-lottes", "CRT-Lottes, Timothy Lottes", "public domain (notice in the file)"),
    ("bezel/Mega_Bezel/", "Mega Bezel, HyperspaceMadness and contributors", "GPL-3.0 (its README.md)"),
]

SOURCE_EXT = {".slang", ".inc", ".h", ".glsl"}
PRESET_EXT = {".slangp", ".params"}


def unquote(text):
    return text.strip().strip('"').strip()


def walk(path, seen, depth=0):
    """Collect `path` and everything it pulls in."""
    if "$" in str(path) and not path.is_file():
        # RetroArch wildcard ($CORE$, $VID-DRV$, ...): the file is chosen at load
        # time, so take every candidate in the first directory that has no wildcard.
        d = path.parent
        while "$" in d.name:
            d = d.parent
        if d.is_dir():
            for f in sorted(d.rglob("*")):
                if f.is_file():
                    walk(f, seen, depth + 1)
        return
    try:
        path = path.resolve(strict=True)
    except OSError:
        return
    if not path.is_file() or path in seen or depth > 24:
        return
    seen.add(path)
    ext = path.suffix.lower()
    if ext not in PRESET_EXT and ext not in SOURCE_EXT:
        return
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        t = line.strip()
        if t.startswith("#reference"):
            walk(path.parent / unquote(t[len("#reference"):]), seen, depth + 1)
        elif t.startswith("#include"):
            walk(path.parent / unquote(t[len("#include"):]), seen, depth + 1)
        elif t.startswith("#pragma include_optional"):
            walk(path.parent / unquote(t[len("#pragma include_optional"):]), seen, depth + 1)
        elif ext in PRESET_EXT and t and not t.startswith(("#", "//")) and "=" in t:
            value = unquote(t.split("=", 1)[1])
            if value and re.search(r"[./\\]", value):
                walk(path.parent / value, seen, depth + 1)


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--presets", default=str(ROOT / "presets"), help="folder of project presets")
    ap.add_argument("--slang", default=str(SLANG))
    ap.add_argument("--no-stock", action="store_true", help="ship only what the project presets reference")
    args = ap.parse_args()
    slang = pathlib.Path(args.slang).resolve()
    out = pathlib.Path(args.out).resolve()
    if out.exists() and any(out.iterdir()):
        sys.exit(f"{out} exists and is not empty")
    project = sorted(pathlib.Path(args.presets).resolve().glob("*.slangp"))
    if not project:
        sys.exit("no project presets found")

    seen = set()
    for p in project:
        walk(p, seen)
    if not args.no_stock:
        for rel in STOCK:
            if not (slang / rel).is_file():
                sys.exit(f"missing stock preset {rel}")
            walk(slang / rel, seen)

    files = sorted(f for f in seen if slang in f.parents)
    refused = [f for f in files if REFUSED.search(str(f.relative_to(slang)))]
    if refused:
        sys.exit("refusing to package (licence unclear): " + ", ".join(str(f.relative_to(slang)) for f in refused[:5]))
    outside = sorted(f for f in seen if slang not in f.parents and f not in project)
    if outside:
        sys.exit("presets reference files outside slang-shaders: " + ", ".join(map(str, outside[:5])))

    # Licence and readme files that sit in the directories we copy from, or above them.
    notices = set()
    for f in files:
        d = f.parent
        while d != slang.parent:
            for n in d.iterdir():
                if n.is_file() and re.match(r"(?i)(licen[cs]e|copying)(\.|$)", n.name) and n.suffix.lower() != ".zip":
                    notices.add(n)
            if d == slang:
                break
            d = d.parent
    mega = slang / "bezel" / "Mega_Bezel" / "README.md"
    if any((slang / "bezel" / "Mega_Bezel") in f.parents for f in files) and mega.is_file():
        notices.add(mega)

    shaders = out / "shaders"
    for f in sorted(set(files) | notices):
        dst = shaders / f.relative_to(slang)
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(f, dst)

    # Project presets: point their #reference lines at the packaged tree.
    (out / "presets").mkdir(parents=True, exist_ok=True)
    for p in project:
        text = p.read_text(encoding="utf-8")

        def fix(m):
            target = (p.parent / m.group(1)).resolve()
            if slang not in target.parents:
                sys.exit(f"{p.name}: #reference outside slang-shaders: {m.group(1)}")
            return '#reference "../shaders/' + target.relative_to(slang).as_posix() + '"'

        text = re.sub(r'#reference\s+"([^"]+)"', fix, text)
        (out / "presets" / p.name).write_text(text, encoding="utf-8", newline="\n")

    commit = "unknown"
    try:
        commit = subprocess.run(["git", "-C", str(slang), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip() or commit
    except OSError:
        pass
    copied = sorted(set(files) | notices)
    lines = ["# Shader data in this package", "",
             "Copied unmodified from https://github.com/libretro/slang-shaders, commit `" + commit + "`,",
             "by `tools/post/make_shader_package.py`. Only the files the shipped presets need.",
             "These are data files loaded at run time by librashader; replace or add to them freely.", "",
             "| Part | Author | Licence |", "|---|---|---|"]
    for prefix, who, lic in FAMILIES:
        if any(f.relative_to(slang).as_posix().startswith(prefix) for f in files):
            lines.append(f"| `{prefix}` | {who} | {lic} |")
    lines += ["| `../presets/*.slangp` | this project | parameter files that reference the shaders above |", "",
              "The GPL texts: `crt/shaders/crt-royale/LICENSE.TXT` (GPL-2.0) where CRT-Royale is included;",
              "GPL-3.0 ships with librashader as `LICENSE-GPL.md`.", "",
              f"## Files ({len(copied)}, {sum(f.stat().st_size for f in copied)} bytes)", "", "| File | SHA-256 |", "|---|---|"]
    for f in copied:
        lines.append(f"| `{f.relative_to(slang).as_posix()}` | `{sha256(f)}` |")
    (shaders / "SOURCES.md").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")

    total = sum(f.stat().st_size for f in out.rglob("*") if f.is_file())
    print(f"packaged {len(copied)} shader files + {len(project)} project presets into {out} ({total / 1e6:.1f} MB)")
    for p in project:
        print("  presets/" + p.name)
    if not args.no_stock:
        for rel in STOCK:
            print("  shaders/" + rel)
    return 0


if __name__ == "__main__":
    sys.exit(main())
