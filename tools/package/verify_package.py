#!/usr/bin/env python3
"""Verify a release folder without trusting its manifest."""
import argparse, hashlib, json, os, pathlib, re, subprocess, sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "materials"))
import pack_check

FORBIDDEN_NAMES = {"gauntdl.img", "gauntdl.chd", "gauntdl.zip", "vmunix.elf", "eos.ini"}
FORBIDDEN_SUFFIXES = {".img", ".zip", ".chd", ".elf", ".bin", ".pdb", ".lib", ".exp", ".cmd", ".bat", ".vbs"}
KNOWN_GAME_DATA_SHA256 = {"e53b56e40f6e0dcbd710a9b1cd0a576a1c293b28f9b7076e6504f0c52bbe4b49"}
VENDOR_LICENCES = {
    "sl.interposer.dll": "streamline.license.txt", "sl.common.dll": "streamline.license.txt",
    "sl.dlss.dll": "streamline.license.txt", "sl.dlss_g.dll": "streamline.license.txt",
    "sl.reflex.dll": "reflex.license.txt", "sl.pcl.dll": "streamline.license.txt",
    "nvngx_dlss.dll": "nvngx_dlss.license.txt", "nvngx_dlssg.dll": "nvngx_dlss.license.txt",
    "amd_fidelityfx_dx12.dll": "fidelityfx.license.txt", "libxess.dll": "xess.license.txt",
}
NOTICE_MARKERS = {
    "EOSSDK-Win64-Shipping.dll": "Epic Online Services",
    "librashader.dll": "librashader",
    "dxcompiler.dll": "DirectX Shader Compiler",
    "XAudio2_9Redist.dll": "XAudio2",
}


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def absolute_path(value):
    return isinstance(value, str) and bool(re.match(r"^[A-Za-z]:[\\/]", value))


def parse_source_commit(path):
    values = {}
    if not path.is_file():
        return values
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    for line in lines:
        if "=" in line:
            key, value = line.split("=", 1)
            values[key.strip()] = value.strip()
    if "source_commit" not in values and lines and len(lines[0]) == 40:
        values["source_commit"] = lines[0]
        values["working_tree"] = "dirty" if any("had uncommitted changes" in line for line in lines) else "clean"
    return values


def verify(package, expect_commit=None, runtime=False, local_settings=False, legacy_without_materials=False):
    """legacy_without_materials: accept a package built before the material pack existed (its manifest has no
    "materials" key). Only update_ready.py --check uses it, so an old READY is still checkable until it is refreshed."""
    package = pathlib.Path(package).resolve()
    problems = []
    manifest_path = package / "package_manifest.json"
    if not manifest_path.is_file():
        return [f"missing {manifest_path}"]
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        return [f"cannot read package manifest: {error}"]
    if manifest.get("schema") != "GDL_PACKAGE_V2":
        problems.append(f"release schema is {manifest.get('schema')!r}, expected GDL_PACKAGE_V2")
    source = manifest.get("source")
    if not isinstance(source, dict):
        problems.append("manifest has no structured source provenance")
        source = {}
    if len(source.get("source_commit", "")) != 40:
        problems.append("manifest source_commit is not a full Git revision")
    if source.get("working_tree") != "clean":
        problems.append(f"manifest working_tree is {source.get('working_tree')!r}, not clean")
    if expect_commit and source.get("source_commit") != expect_commit:
        problems.append(f"manifest commit {source.get('source_commit', '<missing>')} does not match {expect_commit}")
    if absolute_path(manifest.get("build")) or absolute_path(manifest.get("toolchain")):
        problems.append("manifest contains a machine-absolute build or toolchain path")
    if any(absolute_path(value) for value in source.values()):
        problems.append("manifest source provenance contains a machine-absolute path")
    file_rows = manifest.get("files")
    if not isinstance(file_rows, list):
        return problems + ["manifest files is not a list"]
    expected = {}
    for row in file_rows:
        if not isinstance(row, dict) or not isinstance(row.get("name"), str):
            problems.append("manifest contains an invalid file row")
            continue
        name = row["name"]
        if name in expected:
            problems.append(f"manifest lists {name} more than once")
        expected[name] = row
    actual_files = {p.relative_to(package).as_posix(): p for p in package.rglob("*")
                    if p.is_file() and p.name != "package_manifest.json"}
    # Local testing may retain the player's mutable preferences; release checks stay strict.
    if local_settings and "gdl_settings.ini" not in expected:
        actual_files.pop("gdl_settings.ini", None)
    for name in sorted(expected.keys() - actual_files.keys()):
        problems.append(f"manifest file is missing: {name}")
    for name in sorted(actual_files.keys() - expected.keys()):
        problems.append(f"unmanifested package file: {name}")
    for name in sorted(expected.keys() & actual_files.keys()):
        path = actual_files[name]
        row = expected[name]
        digest = sha256(path)
        if path.stat().st_size != row.get("bytes"):
            problems.append(f"byte count mismatch: {name}")
        if digest != row.get("sha256"):
            problems.append(f"SHA-256 mismatch: {name}")
        if digest in KNOWN_GAME_DATA_SHA256:
            problems.append(f"known game data is in the package: {name}")
    for name in actual_files:
        path = pathlib.PurePosixPath(name)
        if path.parts[0] == "texture_tools" or path.suffix.lower() == ".gdlsr":
            problems.append(f"retired asset enhancement component: {name}")
        if path.name.lower() in FORBIDDEN_NAMES or (path.suffix.lower() in FORBIDDEN_SUFFIXES):
            problems.append(f"forbidden package input or build artifact: {name}")
        if path.parts and path.parts[0] == "runtime_dlls":
            if path.suffix.lower() in {".pdb", ".lib", ".exp"} or "development" in (part.lower() for part in path.parts):
                problems.append(f"forbidden vendor development file: {name}")
    executables = [name for name in actual_files if pathlib.PurePosixPath(name).suffix.lower() == ".exe"]
    if executables != ["GauntletDL.exe"]:
        problems.append(f"expected only GauntletDL.exe, found {executables}")
    includes_docs = manifest.get("documentation", True) is not False
    required = ["THIRD_PARTY_NOTICES.md", "LICENSE.N64Recomp", "SOURCE_COMMIT",
                "recomplauncher.json"]
    if includes_docs:
        required.append("README.txt")
    else:
        for name in ("README.txt", "runtime_dlls/README.txt"):
            if name in actual_files:
                problems.append(f"documentation-free package contains {name}")
    for name in required:
        if name not in actual_files:
            problems.append(f"required release file is missing: {name}")
    if "recomplauncher.json" in actual_files:
        try:
            profile = json.loads((package / "recomplauncher.json").read_text(encoding="utf-8"))
            if profile.get("format") != 1:
                problems.append("recomplauncher.json format is not 1")
            if profile.get("repo") != "meathax/gauntletdarkleg":
                problems.append("recomplauncher.json names the wrong repository")
            if "GauntletDL.exe" not in (profile.get("start", {}).get("program") or []):
                problems.append("recomplauncher.json has no start program for Windows")
            if "GauntletDL.exe" not in (profile.get("prepare", {}).get("program") or []):
                problems.append("recomplauncher.json has no prepare program for Windows")
        except (OSError, UnicodeError, json.JSONDecodeError) as error:
            problems.append(f"cannot read recomplauncher.json: {error}")
    source_file = parse_source_commit(package / "SOURCE_COMMIT")
    if source_file.get("source_commit") != source.get("source_commit"):
        problems.append("SOURCE_COMMIT and manifest disagree about the source revision")
    if source_file.get("working_tree") != "clean":
        problems.append(f"SOURCE_COMMIT working tree is {source_file.get('working_tree')!r}, not clean")
    notices = (package / "THIRD_PARTY_NOTICES.md")
    notice_text = notices.read_text(encoding="utf-8", errors="replace").lower() if notices.is_file() else ""
    for name, marker in NOTICE_MARKERS.items():
        if name in actual_files and marker.lower() not in notice_text:
            problems.append(f"{name} has no package third-party notice for {marker}")
    pins = json.loads((pathlib.Path(__file__).resolve().parents[2] / "third_party/upscale_runtime.json").read_text())["files"]
    for name, digest in pins.items():
        path = package / "runtime_dlls" / name
        if not path.is_file() or sha256(path) != digest:
            problems.append(f"missing or changed pinned runtime: {name}")
    for dll, licence in VENDOR_LICENCES.items():
        if any(pathlib.PurePosixPath(name).name.lower() == dll for name in actual_files):
            expected_license = f"runtime_dlls/licenses/{licence}"
            if expected_license not in actual_files:
                problems.append(f"{dll} is missing {expected_license}")
    # The authored material pack ships as materials/ beside the executable (the renderer looks for
    # <exe folder>/materials/materials.gdlmat). It is untracked, so its identity is the recorded hash file.
    if "materials" not in manifest and legacy_without_materials:
        pass
    else:
        if not isinstance(manifest.get("materials"), dict):
            problems.append("manifest has no materials entry (the material pack is a required package part)")
        extra = sorted(n for n in actual_files if n.startswith("materials/") and n.split("/", 1)[1] not in pack_check.FILES)
        for name in extra:
            problems.append(f"unexpected file in the material pack folder: {name}")
        pack_dir = package / "materials"
        if not all((pack_dir / n).is_file() for n in pack_check.FILES):
            problems.append("materials/materials.gdlmat and materials/materials.json are required in the package")
        else:
            for problem in pack_check.check_pack(pack_dir):
                problems.append("material pack: " + problem)
            for name in pack_check.FILES:
                if expected.get("materials/" + name, {}).get("kind") != "material_pack":
                    problems.append(f"materials/{name} is not listed as kind material_pack in the manifest")
    # Optional HD world-texture pack: when present it must be exactly what index.txt lists, as kind hd_texture_pack.
    hd_names = sorted(n for n in actual_files if n.startswith("hd_textures/"))
    if hd_names:
        hd_dir = package / "hd_textures"
        if not (hd_dir / "index.txt").is_file():
            problems.append("hd_textures/index.txt is required when the HD texture pack is present")
        else:
            listed = set()
            for line in (hd_dir / "index.txt").read_text(encoding="ascii").splitlines():
                key, _, ext = line.partition(" ")
                ext, _, alias = ext.partition("@")      # "KEY EXT@OTHER": KEY uses OTHER's identical image file
                if len(key) != 16 or ext not in ("jpg", "png", "webp") or (alias and len(alias) != 16):
                    problems.append(f"hd_textures/index.txt has a bad line: {line!r}"); continue
                listed.add(f"{alias or key}.{ext}")
            images = {n.split("/", 1)[1] for n in hd_names if n.endswith((".jpg", ".png", ".webp"))}
            if images != listed:
                problems.append(f"hd_textures: index.txt and image files differ ({len(images ^ listed)} entries)")
        for name in hd_names:
            if expected.get(name, {}).get("kind") != "hd_texture_pack":
                problems.append(f"{name} is not listed as kind hd_texture_pack in the manifest")
    # Optional HD HUD pack: exactly what its index.txt lists (png, or webp for a size-reduced pack), as kind hd_hud_pack.
    hud_names = sorted(n for n in actual_files if n.startswith("hd_hud/"))
    if hud_names:
        index = package / "hd_hud" / "index.txt"
        if not index.is_file():
            problems.append("hd_hud/index.txt is required when the HD HUD pack is present")
        else:
            listed = set()
            for line in index.read_text(encoding="ascii").splitlines():
                if not line.strip():
                    continue
                key, _, ext = line.partition(" ")
                ext, _, alias = ext.partition("@")      # "KEY EXT@OTHER": KEY uses OTHER's identical image file
                if len(key) != 16 or ext not in ("png", "webp") or (alias and len(alias) != 16):
                    problems.append(f"hd_hud/index.txt has a bad line: {line!r}"); continue
                listed.add(f"{alias or key}.{ext}")
            images = {n.split("/", 1)[1] for n in hud_names if n.endswith((".png", ".webp"))}
            if images != listed:
                problems.append(f"hd_hud: index.txt and image files differ ({len(images ^ listed)} entries)")
        for name in hud_names:
            if expected.get(name, {}).get("kind") != "hd_hud_pack":
                problems.append(f"{name} is not listed as kind hd_hud_pack in the manifest")
    # Optional HD sound pack: the pack index.txt names, with its recorded size and SHA-256, as kind hd_sound_pack.
    sound_names = sorted(n for n in actual_files if n.startswith("hd_sound/"))
    if sound_names:
        index = package / "hd_sound" / "index.txt"
        if not index.is_file():
            problems.append("hd_sound/index.txt is required when the HD sound pack is present")
        else:
            for line in index.read_text(encoding="ascii").splitlines():
                name, size, digest = (line.split(" ") + ["", "", ""])[:3]
                pack = package / "hd_sound" / name
                if not pack.is_file():
                    problems.append(f"hd_sound/{name} listed in index.txt is missing"); continue
                if pack.stat().st_size != int(size or -1):
                    problems.append(f"hd_sound/{name}: size differs from index.txt")
                elif hashlib.sha256(pack.read_bytes()).hexdigest() != digest:
                    problems.append(f"hd_sound/{name}: SHA-256 differs from index.txt")
        for name in sound_names:
            if expected.get(name, {}).get("kind") != "hd_sound_pack":
                problems.append(f"{name} is not listed as kind hd_sound_pack in the manifest")
    # Optional HD movies pack: exactly the packs enhanced.ini lists, with their recorded sizes, as kind hd_movies_pack.
    movie_names = sorted(n for n in actual_files if n.startswith("hd_movies/"))
    if movie_names:
        ini = package / "hd_movies" / "enhanced.ini"
        if not ini.is_file():
            problems.append("hd_movies/enhanced.ini is required when the HD movies pack is present")
        else:
            listed = {}
            for line in ini.read_text(encoding="utf-8").splitlines():
                if line.startswith("movie."):
                    key, value = line.split("=", 1)
                    listed[key[6:] + ".gdlmv"] = int(value.split(",")[1])
            packs = {n.split("/", 1)[1] for n in movie_names if n.endswith(".gdlmv")}
            if packs != set(listed):
                problems.append(f"hd_movies: enhanced.ini and pack files differ ({len(packs ^ set(listed))} entries)")
            for pack in packs & set(listed):
                if (package / "hd_movies" / pack).stat().st_size != listed[pack]:
                    problems.append(f"hd_movies/{pack}: size differs from enhanced.ini")
        for name in movie_names:
            if expected.get(name, {}).get("kind") != "hd_movies_pack":
                problems.append(f"{name} is not listed as kind hd_movies_pack in the manifest")
    leftovers = [p.name for p in (package / "roms").iterdir()] if (package / "roms").is_dir() else []
    if leftovers:
        problems.append(f"roms folder is not empty of game data: {leftovers}")
    if runtime and "GauntletDL.exe" in actual_files and sys.platform == "win32":
        windows = pathlib.Path(os.environ.get("SystemRoot", "C:/Windows"))
        env = {key: value for key, value in os.environ.items() if key.upper() != "PATH"}
        env["PATH"] = f"{windows / 'System32'};{windows}"
        env["GDL_NO_MESSAGE_BOX"] = "1"
        env["GDL_SAVE_DIR"] = str(package.parent / "verify_saves")
        command = [str(package / "GauntletDL.exe")]
        result = subprocess.run(command + ["--help"], cwd=package, env=env, capture_output=True, text=True, errors="replace")
        if result.returncode != 0 or "--play" not in result.stdout:
            problems.append(f"packaged executable --help failed (exit {result.returncode})")
        result = subprocess.run(command + ["--disk", str(package / "roms" / "gauntdl.img"),
                                          "--rom-zip", str(package / "roms" / "gauntdl.zip")],
                                cwd=package, env=env, capture_output=True, text=True, errors="replace")
        if result.returncode != 1 or "gauntdl.img" not in result.stderr or "was not found" not in result.stderr:
            problems.append(f"packaged executable did not report the missing disk correctly (exit {result.returncode})")
    return problems


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--package", required=True)
    parser.add_argument("--expect-commit")
    parser.add_argument("--runtime", action="store_true", help="also run --help and the empty-roms failure path")
    args = parser.parse_args()
    problems = verify(args.package, args.expect_commit, args.runtime)
    package = pathlib.Path(args.package).resolve()
    manifest = package / "package_manifest.json"
    executable = package / "GauntletDL.exe"
    if manifest.is_file():
        print(f"EVIDENCE package_manifest_sha256={sha256(manifest)}")
    if executable.is_file():
        print(f"EVIDENCE gdl_port_sha256={sha256(executable)}")
    for problem in problems:
        print("FAIL " + problem)
    if problems:
        print(f"RESULT FAIL: {len(problems)} package acceptance problem(s)")
        return 1
    print("RESULT PASS: package files, provenance, licences, data exclusion and runtime startup")
    return 0


if __name__ == "__main__":
    sys.exit(main())
