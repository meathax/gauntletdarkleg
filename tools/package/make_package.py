r"""Assemble a self-contained game folder from a build directory.

    python -I tools/package/make_package.py --build build/native [--out build/package/GauntletDL]
                                            [--toolchain DIR] [--force]
                                            [--runtime-dlls DIR | --vendor-dlls]

The folder gets:
    GauntletDL.exe            from --build
    *.dll                   every non-Windows DLL the executable imports (found by reading the
                            PE import tables, recursively), copied from the toolchain's bin folder
    README.txt              where the two game files go, controls, where saves go
    recomplauncher.json     Easy Setup, settings and portable data profile
    THIRD_PARTY_NOTICES.md  plus the LLVM/MinGW runtime licences and LICENSE.N64Recomp
    roms\                   empty, with a note; NO game data is ever copied
    presets\ and shaders\   the staged CRT/post-processing package
    materials\              the authored material-map pack (materials.gdlmat + materials.json, 58 MB). It is
                            generated from the game's textures, not committed (.gitignore), and copied from
                            --materials (default <repo>/materials) only after tools/materials/pack_check.py proves
                            it byte-identical to tools/materials/expected_pack.json. A missing or different pack
                            stops the packaging. The game looks for materials\materials.gdlmat beside the exe.
    SOURCE_COMMIT           the clean source revision and build metadata
    runtime_dlls\           the optional upscaler vendor DLLs and their licences, copied
                            unmodified from --runtime-dlls or a build folder selected by
                            --vendor-dlls. The safe default ships none. Files that must not
                            be redistributed (docs/upscalers.md 14) stop the packaging; so does an
                            NVIDIA, AMD or Intel DLL without its licence file.
    package_manifest.json   deterministic source provenance and file list with SHA-256

It refuses to run if the output folder exists (use --force to replace a folder this tool made).
With --verify it then starts the packaged executable from the package folder with a PATH
that contains only Windows directories: --help, then a start with the empty roms folder
(expects the "was not found" message), and, if --roms DIR is given, a 20 s bounded run with
the two game files present in the package's own roms folder. For that run the files are
hard-linked into the folder (no 3 GB copy) and the links are removed again afterwards, so
the finished package holds no game data. --roms must be on the same drive as --out.
"""
import argparse, hashlib, json, os, pathlib, shutil, struct, subprocess, sys, zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
sys.path.insert(0, str(ROOT / "tools" / "materials"))
import pack_check

DEFAULT_TOOLCHAIN = pathlib.Path("C:/Users/meath/.local/share/retcomm/toolchains/cmake-clang-v1/latest/bin")

def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""): h.update(chunk)
    return h.hexdigest()

def pe_imports(path, include_regular=True, include_delay=True):
    """Names of the selected DLLs in the import and delay-import tables of a PE file."""
    data = pathlib.Path(path).read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0": raise ValueError(f"{path} is not a PE file")
    sections = struct.unpack_from("<H", data, pe + 6)[0]
    optional_size = struct.unpack_from("<H", data, pe + 20)[0]
    optional = pe + 24
    magic = struct.unpack_from("<H", data, optional)[0]
    directories = optional + (112 if magic == 0x20B else 96)
    table = optional + optional_size
    secs = [struct.unpack_from("<8sIIII", data, table + 40 * i) for i in range(sections)]
    def offset(rva):
        for _, vsize, vaddr, rsize, raw in secs:
            if vaddr <= rva < vaddr + max(vsize, rsize): return raw + rva - vaddr
        raise ValueError(f"RVA {rva:#x} outside sections in {path}")
    def cstring(rva):
        o = offset(rva); return data[o:data.index(b"\0", o)].decode("ascii")
    names = []
    import_rva = struct.unpack_from("<I", data, directories + 8 * 1)[0]
    if include_regular and import_rva:
        o = offset(import_rva)
        while True:
            name_rva = struct.unpack_from("<I", data, o + 12)[0]
            if not any(data[o:o + 20]): break
            names.append(cstring(name_rva)); o += 20
    delay_rva = struct.unpack_from("<I", data, directories + 8 * 13)[0]
    if include_delay and delay_rva:
        o = offset(delay_rva)
        while any(data[o:o + 32]):
            names.append(cstring(struct.unpack_from("<I", data, o + 4)[0])); o += 32
    return names

OPTIONAL_DELAY_IMPORTS = {"xaudio2_9redist.dll"}

def runtime_dlls(exe, toolchain, build):
    """(copied, system): toolchain DLLs to ship and the Windows DLLs relied on."""
    system_dir = pathlib.Path(os.environ.get("SystemRoot", "C:/Windows")) / "System32"
    pending = [(name, True) for name in pe_imports(exe, include_delay=False)]
    pending += [(name, False) for name in pe_imports(exe, include_regular=False)]
    seen_required, seen_optional, copied, system = set(), set(), [], []
    while pending:
        name, required = pending.pop(0); key = name.lower()
        if key in seen_required or (not required and key in seen_optional): continue
        if required: seen_required.add(key)
        else: seen_optional.add(key)
        if key.startswith(("api-ms-", "ext-ms-")): system.append(name); continue
        if not required and key in OPTIONAL_DELAY_IMPORTS:
            system.append(name); continue
        candidate = build / name
        if not candidate.is_file():
            candidate = toolchain / name
        if candidate.is_file():
            copied.append(candidate)
            seen_required.add(key)
            pending += [(item, True) for item in pe_imports(candidate, include_delay=False)]
            pending += [(item, False) for item in pe_imports(candidate, include_regular=False)]
        elif (system_dir / name).is_file(): system.append(name)
        else: raise SystemExit(f"runtime DLL {name} was found neither in {toolchain} nor in {system_dir}")
    return copied, sorted(system, key=str.lower)

README = '''Gauntlet Dark Legacy - native PC port
=====================================

This folder contains the program only. It contains no game data.

1. Game files you must provide
------------------------------
Double-click GauntletDL.exe and select these two files on the first-run screen:

  gauntdl.zip        The MAME ROM set "gauntdl".
  gauntdl.chd        The Gauntlet Dark Legacy version DL 2.52 MAME hard disk CHD.

The game verifies both files, builds the raw game-data store in your user profile, and
then starts. It never modifies the original files. A raw 3,228,696,576-byte disk image
is also accepted for advanced use. Files may be placed in the optional "roms" folder.

2. Start
--------
Double-click GauntletDL.exe. It opens without a command window. Choose your game files in the first-run setup and select Accept & install. Close the window to quit.

3. Controls
-----------
                 Keyboard player 1      Keyboard player 2      Controller
  Move           W S A D                arrow keys             d-pad or left stick
  Fight          J                      keypad 1               A (south button)
  Magic          K                      keypad 2               B (east button)
  Turbo          L                      keypad 3               X (west button)
  Start          Enter                  keypad Enter           Start
  Insert coin    5                      6                      Back / View

  The arcade default needs TWO coins for one credit: press coin twice, then Start.
  F1, Escape or the controller's Guide button opens the settings menu (video, sound,
  key and controller bindings). Up to four controllers are assigned to players 1-4
  in the order they are connected.
  HD sound (Settings > Audio > HD sound, on by default) plays the hd_sound pack: new
  impacts, creature voices, fire, stone and magic, and an ambience bed for every realm.
  Choose Original for the arcade sound and music only. Credits: hd_sound\\CREDITS.txt.
  Keyboard and controller input only reach the game while its window is the active
  window. If nothing responds, click the game window once.
  The cabinet's own switches: F2 held for a second opens the arcade operator menu
  (EXIT TO GAME there restarts the game), 9 adds a service credit, - and = are the
  cabinet volume buttons. They can be changed on the Controls page.

4. Multiplayer
--------------
  Choose Multiplayer from the main menu for LAN or Internet play. LAN needs no
  credentials. Internet play requires a user-supplied EOS Game Client config in
  %LOCALAPPDATA%\\GauntletDL\\eos.ini or named by GDL_EOS_CONFIG. Release packages
  never contain eos.ini or deployment credentials.

5. Settings, game data and saves
--------------------------------
  The "materials" folder holds the optional authored material maps (normal, roughness,
  metal, height and emissive maps) for the Surfaces options. It contains no game data and
  the game never writes to it; deleting it returns every texture to the derived look.

  RecompLauncher passes one data folder. The equivalent manual option is:

    GauntletDL.exe --data "C:\\Games\\GauntletDL-data"

  That folder contains gdl_settings.ini, imported game files, saves, shader caches
  and logs. Without --data, the game keeps its existing per-user defaults.

  Settings:  gdl_settings.ini beside the executable for ordinary manual launches.
  Saves:     %LOCALAPPDATA%\\GauntletDL\\saves
             timekeeper.bin   the arcade board's battery-backed memory
             pic_nvram.bin    the security chip's small memory
             disk.gdlovl      everything the game wrote to its hard disk
             They are loaded at start and written every 30 seconds and at exit.
             Your gauntdl.img is never modified. Delete the folder to start fresh.
             Saved characters (initials plus password) and high scores are in disk.gdlovl.
  Clock:     the game's clock is set from your PC's clock each time it starts.
  Other save folder: GauntletDL.exe --save-dir PATH     No saves: GauntletDL.exe --no-saves

6. Licences
-----------
See THIRD_PARTY_NOTICES.md and the LICENSE files in this folder.
If this folder has a runtime_dlls folder: it holds the optional upscaler components
(NVIDIA, AMD, Intel) under their own licences (runtime_dlls\\licenses). They are not
covered by the port's source licence. See runtime_dlls\\README.txt.
'''

# docs/upscalers.md section 14: not used, or not redistributable.
VENDOR_FORBIDDEN = {"sl.imgui.dll", "nvngx_dlssd.dll", "nvngx_deepdvc.dll", "sl.nis.dll", "sl.nvperf.dll", "sl.directsr.dll",
                    "nvlowlatencyvk.dll", "libxess_fg.dll", "libxell.dll", "libxess_dx11.dll", "amd_fidelityfx_vk.dll"}
# Each vendor DLL needs its licence file in runtime_dlls/licenses.
VENDOR_LICENCES = {
    "sl.interposer.dll": "streamline.license.txt", "sl.common.dll": "streamline.license.txt", "sl.dlss.dll": "streamline.license.txt",
    "sl.dlss_g.dll": "streamline.license.txt", "sl.reflex.dll": "reflex.license.txt", "sl.pcl.dll": "streamline.license.txt",
    "nvngx_dlss.dll": "nvngx_dlss.license.txt", "nvngx_dlssg.dll": "nvngx_dlss.license.txt",
    "amd_fidelityfx_dx12.dll": "fidelityfx.license.txt", "libxess.dll": "xess.license.txt",
}
VENDOR_EXTRA_LICENCES = {"licenses/xess.third-party-programs.txt"}

def vendor_files(folder):
    """(relative path, source) for every file to ship from a runtime_dlls folder, after the checks."""
    files = sorted(f for f in folder.rglob("*") if f.is_file())
    problems = []
    pins = json.loads((ROOT / "third_party/upscale_runtime.json").read_text())["files"]
    for name, digest in pins.items():
        path = folder / name
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            problems.append(f"{name}: missing or changed pinned runtime")
    for f in files:
        rel = f.relative_to(folder)
        low = f.name.lower()
        if low in VENDOR_FORBIDDEN or "development" in (part.lower() for part in rel.parts) or f.suffix.lower() in (".pdb", ".lib", ".exp"):
            problems.append(f"{rel}: must not be redistributed (docs/upscalers.md 14)")
        elif f.suffix.lower() == ".dll" and low not in VENDOR_LICENCES:
            problems.append(f"{rel}: not a known upscaler DLL")
        elif f.suffix.lower() == ".dll" and not (folder / "licenses" / VENDOR_LICENCES[low]).is_file():
            problems.append(f"{rel}: its licence file licenses/{VENDOR_LICENCES[low]} is missing")
        elif f.suffix.lower() != ".dll" and rel.as_posix() not in VENDOR_EXTRA_LICENCES | {
                "licenses/" + name for name in VENDOR_LICENCES.values()}:
            problems.append(f"{rel}: not an approved vendor licence file")
    if problems: raise SystemExit("runtime_dlls cannot be packaged:\n  " + "\n  ".join(problems))
    return [(f.relative_to(folder).as_posix(), f) for f in files]

def portable_path(path):
    """A release-manifest path independent of the machine's drive and checkout prefix."""
    path = pathlib.Path(path)
    try: return path.resolve().relative_to(ROOT.resolve()).as_posix()
    except ValueError: return "/".join(path.parts[-4:])

def source_provenance(build):
    path = build / "SOURCE_COMMIT"
    if not path.is_file():
        raise SystemExit(f"missing build provenance: {path}")
    lines = path.read_text(encoding="utf-8", errors="strict").splitlines()
    values = {}
    for line in lines:
        if "=" in line:
            key, value = line.split("=", 1)
            values[key.strip()] = value.strip()
    if "source_commit" not in values and lines and len(lines[0]) == 40:
        values["source_commit"] = lines[0]
        values["source_kind"] = next((line.removeprefix("built ").split(" from ")[-1] for line in lines if line.startswith("built ")), "")
        values["generated_tree"] = next((line.removeprefix("generated tree ") for line in lines if line.startswith("generated tree ")), "")
        values["working_tree"] = next(("dirty" if "had uncommitted changes" in line else "clean"
                                       for line in lines if line.startswith("working tree at build time:")), "")
        values["profile_guided"] = next((line.removeprefix("profile-guided: ") for line in lines if line.startswith("profile-guided:")), "")
    if len(values.get("source_commit", "")) != 40:
        raise SystemExit(f"invalid source commit in {path}")
    return values

def main():
    p = argparse.ArgumentParser()
    p.add_argument("--build", required=True, help="build directory containing gdl_port.exe")
    p.add_argument("--out", default=str(ROOT / "build/package/GauntletDL"))
    p.add_argument("--toolchain", default=str(DEFAULT_TOOLCHAIN))
    p.add_argument("--force", action="store_true")
    p.add_argument("--verify", action="store_true")
    p.add_argument("--no-webp", action="store_true", help="ship the HD texture/HUD packs as they are (PNG/JPG) instead of the WebP copies")
    p.add_argument("--zip", help="also create a release asset; name it VERSION-Windows-x64.zip")
    p.add_argument("--no-docs", action="store_true", help="omit user guides while keeping required licences and notices")
    p.add_argument("--roms", help="folder holding gauntdl.img and gauntdl.zip, for --verify")
    vendor_group = p.add_mutually_exclusive_group()
    vendor_group.add_argument("--runtime-dlls", help="reviewed runtime_dlls folder to ship")
    vendor_group.add_argument("--vendor-dlls", action="store_true",
                              help="ship the reviewed runtime_dlls folder staged beside the build")
    vendor_group.add_argument("--no-vendor-dlls", action="store_true",
                              help="retired option: releases require vendor DLLs")
    p.add_argument("--allow-dirty", action="store_true", help="diagnostic packages may use a build with tracked source omitted")
    p.add_argument("--materials", default=str(ROOT / "materials"),
                   help="folder holding materials.gdlmat + materials.json; must match tools/materials/expected_pack.json")
    a = p.parse_args()
    build = pathlib.Path(a.build); build = build if build.is_absolute() else ROOT / build
    out = pathlib.Path(a.out); out = out if out.is_absolute() else ROOT / out
    toolchain = pathlib.Path(a.toolchain)
    exe = build / "gdl_port.exe"
    if not exe.is_file(): raise SystemExit(f"no gdl_port.exe in {build}")
    if a.no_vendor_dlls:
        raise SystemExit("release packages require the pinned upscaler/frame-generation DLLs")
    vendor_dir = pathlib.Path(a.runtime_dlls) if a.runtime_dlls else ROOT / "third_party/upscale_runtime"
    vendor_dir = vendor_dir if vendor_dir.is_absolute() else ROOT / vendor_dir
    vendor = vendor_files(vendor_dir)
    materials_dir = pathlib.Path(a.materials); materials_dir = materials_dir if materials_dir.is_absolute() else ROOT / materials_dir
    problems = pack_check.check_pack(materials_dir)
    if problems: raise SystemExit("material pack cannot be packaged:\n  " + "\n  ".join(problems))
    copied, system = runtime_dlls(exe, toolchain, build)
    if any(dll.name.lower() == "eossdk-win64-shipping.dll" for dll in copied):
        pin = json.loads((ROOT / "third_party/eos_runtime.json").read_text(encoding="utf-8-sig"))
        eos = next(dll for dll in copied if dll.name.lower() == "eossdk-win64-shipping.dll")
        if sha256(eos) != pin["sha256"]:
            raise SystemExit("EOS runtime does not match the reviewed project shipping-runtime pin")
    provenance = source_provenance(build)
    if provenance.get("working_tree") != "clean" and not a.allow_dirty:
        raise SystemExit("refusing to package a build whose tracked source was not clean")
    if out.exists():
        if not a.force or not (out / "package_manifest.json").is_file():
            raise SystemExit(f"{out} exists (use --force to replace a folder made by this tool)")
        shutil.rmtree(out)
    (out / "roms").mkdir(parents=True)
    files = []
    def add(source, name, kind):
        target = out / name
        target.parent.mkdir(parents=True, exist_ok=True)
        if isinstance(source, str): target.write_bytes(source.replace("\n", "\r\n").encode("ascii"))
        else: shutil.copyfile(source, target)
        files.append({"name": name, "kind": kind, "bytes": target.stat().st_size, "sha256": sha256(target)})
    add(exe, "GauntletDL.exe", "executable")
    for dll in copied: add(dll, dll.name, "runtime_dll")
    for name in ("librashader.dll", "dxcompiler.dll",
                 "dxil.dll", "SOURCE_COMMIT"):
        if any(f["name"] == name for f in files):
            continue
        source = build / name
        if source.is_file():
            add(source, name, "metadata" if name == "SOURCE_COMMIT" else "runtime_asset")
    for directory in ("presets", "shaders"):
        source_dir = build / directory
        if source_dir.is_dir():
            for source in sorted(f for f in source_dir.rglob("*") if f.is_file()):
                add(source, (pathlib.Path(directory) / source.relative_to(source_dir)).as_posix(),
                    "shader_asset")
    for name in pack_check.FILES:
        add(materials_dir / name, "materials/" + name, "material_pack")
    # 3D pickup & world prop models (runtime/scene_render/scene_props.h): our own procedural art, tracked in assets/props3d
    for name in ("props3d.gdlprop", "props3d.gdlmat", "world_props.gdlprop", "world_props.gdlmat"):
        add(ROOT / "assets/props3d" / name, "props3d/" + name, "prop_pack")
    # Special-effects data (docs/EFFECTS_OVERHAUL_PLAN.md): our own effect map, per-category overlays and recipes, and
    # the procedural particle / decal atlases (tools/fx/make_atlases.py). The renderer reads them from <exe>/fx/.
    fx_dir = ROOT / "assets/fx"
    if (fx_dir / "effect_map.json").is_file():
        for source in sorted(f for f in fx_dir.rglob("*") if f.is_file() and f.suffix.lower() in (".json", ".png")):
            add(source, "fx/" + source.relative_to(fx_dir).as_posix(), "fx_pack")
    # Optional HD world-texture pack (docs/HD_WORLD_TEXTURES.md): derived art made by tools/textures;
    # untracked like materials/. Included only when <repo>/hd_textures/index.txt exists.
    def webp_copy(pack_dir, name):
        # Size-reduced copy for the package (tools/textures/webp_pack.py: lossy WebP where it keeps >= 40 dB, lossless
        # WebP otherwise; JPGs re-encoded only above 38 dB). The source pack is not changed; unchanged images come from
        # the cache, keyed by their bytes, so a changed image is always converted again.
        if a.no_webp or not (pack_dir / "index.txt").is_file():
            return pack_dir
        out_dir, cache = ROOT / "build/package_webp" / name, ROOT / "build/webp_cache" / name
        subprocess.run([sys.executable, "-I", str(ROOT / "tools/textures/webp_pack.py"), "--src", str(pack_dir), "--out", str(out_dir),
             "--cache", str(cache)], check=True, stdout=subprocess.DEVNULL)
        return out_dir
    # Keep the scoped lossless assets separate from optional world textures.
    character_root = ROOT / "assets/character_textures"
    character_packs = [(character_root / "yellow-sorceress", "yellow-sorceress")]
    player_classes = {
        "warrior": "war", "valkyrie": "val", "wizard": "wiz", "archer": "arc",
        "dwarf": "dwf", "knight": "kni", "sorceress": "sor", "jester": "jes",
        "minotaur": "min", "falconess": "fal", "jackal": "jac", "tigress": "tig",
        "ogre": "ogr", "unicorn": "uni", "medusa": "med", "hyena": "hye",
    }
    for family, model in player_classes.items():
        for index in sorted((character_root / family).glob("*/index.txt")):
            pack = index.parent
            character_packs.append((pack, f"players/{model}/{pack.name}"))
    # Boss and enemy packs: one folder per arcade model, merged by the runtime into a single monsters index
    # (runtime/import/texture_cache.h monster_index). 4x files only; masters-8x stays in the source tree.
    for index in sorted((character_root / "monsters").glob("*/index.txt")):
        character_packs.append((index.parent, f"monsters/{index.parent.name}"))
    for pack, destination in character_packs:
        index = pack / "index.txt"
        output = f"character_textures/{destination}"
        add(index, f"{output}/index.txt", "character_texture_pack")
        for line in index.read_text(encoding="ascii").splitlines():
            key, ext = line.split()
            name = f"{key}.{ext}"
            add(pack / name, f"{output}/{name}", "character_texture_pack")
    hd_dir = webp_copy(ROOT / "hd_textures", "hd_textures")
    if (hd_dir / "index.txt").is_file():
        for source in sorted(f for f in hd_dir.iterdir() if f.is_file() and f.name != "webp_report.json" and f.suffix.lower() in (".jpg", ".png", ".webp", ".txt", ".json", ".md")):
            add(source, "hd_textures/" + source.name, "hd_texture_pack")
    # Optional HD HUD pack (docs/HD_HUD_TEXTURES.md): our redrawn / derived HUD art, untracked like hd_textures/.
    # Either pack may be a size-reduced WebP copy (tools/textures/webp_pack.py): index.txt then names .webp images.
    hud_dir = webp_copy(ROOT / "hd_hud", "hd_hud")
    if (hud_dir / "index.txt").is_file():
        hud_art_root = ROOT / "assets/hud_custom"
        hud_art = {image.stem: image for folder in ("map_overrides", "tally_overrides", "nameplate_overrides",
                                                   "gameplay_type_overrides", "select_type_overrides",
                                                   "select_portrait_overrides")
                   for image in (hud_art_root / folder).glob("*.webp")}
        stage_messages = {image.stem: image for image in
                          (hud_art_root / "stage_messages").glob("*.webp")}
        hud_art.update(stage_messages)
        hud_index = hud_dir / "index.txt"
        replaced_images = set()
        referenced_images = set()
        if hud_art:
            art_names = {
                key: hashlib.sha256(f"hud-{image.parent.name.removesuffix('_overrides')}:{key}".encode("ascii")).hexdigest()[:16]
                for key, image in hud_art.items()
            }
            installed_art = set()
            rows = []
            for line in hud_index.read_text(encoding="ascii").splitlines():
                if not line.strip():
                    continue
                key, image_ref = line.split()
                extension, _, alias = image_ref.partition("@")
                filename = f"{alias or key}.{extension}"
                if key in hud_art:
                    replaced_images.add(filename)
                    image_ref = f"webp@{art_names[key]}"
                    installed_art.add(key)
                else:
                    referenced_images.add(filename)
                rows.append(f"{key} {image_ref}")
            for key in sorted(stage_messages.keys() - installed_art):
                rows.append(f"{key} webp@{art_names[key]}")
                installed_art.add(key)
            if installed_art != hud_art.keys():
                raise ValueError("HD HUD overrides missing from pack index: "
                                 + ", ".join(sorted(hud_art.keys() - installed_art)))
            hud_index = ROOT / "build/package_webp/hd_hud_map_index.txt"
            hud_index.parent.mkdir(parents=True, exist_ok=True)
            hud_index.write_text("\n".join(rows) + "\n", encoding="ascii")
            replaced_images -= referenced_images
        for source in sorted(f for f in hud_dir.iterdir() if f.is_file() and f.name != "webp_report.json" and f.suffix.lower() in (".png", ".webp", ".txt", ".json", ".md")):
            if hud_art and (source.name == "index.txt" or source.name in replaced_images):
                continue
            add(source, "hd_hud/" + source.name, "hd_hud_pack")
        if hud_art:
            add(hud_index, "hd_hud/index.txt", "hd_hud_pack")
            for key, image in sorted(hud_art.items()):
                add(image, f"hd_hud/{art_names[key]}.webp", "hd_hud_pack")
    # Optional HD sound pack (docs/audio/SOUND_ENGINE.md): the packed sound design built by
    # tools/audio/build_sound_pack.py; untracked like hd_hud/. Included only when <repo>/hd_sound/index.txt exists.
    sound_dir = ROOT / "hd_sound"
    # Size-reduced copy (tools/audio/compress_sound_pack.py: every clip Ogg Vorbis q6/q7, exact lengths; the game reads
    # version 1 and 2). A version 1 source (raw PCM, as tools/audio/build_sound_pack.py writes it) is converted here.
    if not a.no_webp and (sound_dir / "index.txt").is_file():
        packs = sorted(sound_dir.glob("*.gdlsnd"))
        if packs and struct.unpack_from("<I", packs[0].read_bytes()[:12], 8)[0] == 1:
            sound_out = ROOT / "build/package_sound/hd_sound"
            subprocess.run([sys.executable, "-I", str(ROOT / "tools/audio/compress_sound_pack.py"), "--src", str(sound_dir),
                            "--out", str(sound_out)], check=True, stdout=subprocess.DEVNULL)
            sound_dir = sound_out
    if (sound_dir / "index.txt").is_file():
        for source in sorted(f for f in sound_dir.iterdir() if f.is_file() and f.suffix.lower() in (".gdlsnd", ".txt")):
            add(source, "hd_sound/" + source.name, "hd_sound_pack")
    # Optional HD movies pack (docs/HD_MOVIES.md): SeedVR2-upscaled cinematic frames (derived art) made by
    # tools/hd_movies; untracked like hd_hud/. Included only when <repo>/hd_movies/enhanced.ini exists.
    movies_dir = ROOT / "hd_movies"
    if (movies_dir / "enhanced.ini").is_file():
        for source in sorted(f for f in movies_dir.iterdir() if f.is_file() and f.suffix.lower() in (".gdlmv", ".ini")):
            add(source, "hd_movies/" + source.name, "hd_movies_pack")
    # Attract demo runs (docs/pc_front_end.md): our own bot-recorded input timelines (no game data); the player's
    # copy of the game prepares their checkpoints on first start.
    demos_dir = ROOT / "attract_demos"
    if demos_dir.is_dir():
        for source in sorted(f for f in demos_dir.iterdir() if f.is_file() and f.suffix.lower() in (".inputs", ".demo")):
            add(source, "attract_demos/" + source.name, "attract_demo")
    if not a.no_docs:
        add(README, "README.txt", "readme")
    add(ROOT / "recomplauncher.json", "recomplauncher.json", "launcher_profile")
    add(ROOT / "THIRD_PARTY_NOTICES.md", "THIRD_PARTY_NOTICES.md", "licence")
    add(ROOT / "runtime/LICENSE.N64Recomp", "LICENSE.N64Recomp", "licence")
    if vendor:
        (out / "runtime_dlls" / "licenses").mkdir(parents=True, exist_ok=True)
        for rel, source in vendor:
            add(source, "runtime_dlls/" + rel, "vendor_dll" if source.suffix.lower() == ".dll" else "vendor_licence")
    if copied:
        for relative, name in (("LICENSE.TXT", "LLVM_Runtime_LICENSE.txt"),
                               ("x86_64-w64-mingw32/share/mingw32/COPYING.MinGW-w64-runtime.txt", "MinGW_Runtime_LICENSE.txt")):
            source = toolchain.parent / relative
            if not source.is_file(): raise SystemExit(f"runtime licence not found: {source}")
            add(source, name, "licence")
    manifest = {"schema": "GDL_PACKAGE_V2", "build": portable_path(build),
                "toolchain": portable_path(toolchain), "source": provenance,
                "runtime_dlls": bool(vendor), "materials": {"entries": pack_check.load_expected()["entries"]},
                "windows_dlls_relied_on": system, "files": files}
    if a.no_docs:
        manifest["documentation"] = False
    (out / "package_manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    forbidden = [f for f in out.rglob("*") if f.is_file() and f.suffix.lower() in (".img", ".zip", ".chd", ".elf", ".bin")]
    if forbidden: raise SystemExit(f"game data in the package: {forbidden}")
    executables = [f for f in out.rglob("*.exe")]
    if [f.name for f in executables] != ["GauntletDL.exe"]:
        raise SystemExit(f"package must contain exactly one application executable: {[str(f.relative_to(out)) for f in executables]}")
    total = sum(f["bytes"] for f in files)
    print(f"package: {out}  ({len(files)} files, {total/1e6:.1f} MB)")
    for f in files: print(f"  {f['kind']:12s} {f['bytes']:>10d}  {f['name']}")
    print("Windows DLLs relied on:", ", ".join(system))
    if a.zip:
        archive = pathlib.Path(a.zip)
        archive = archive if archive.is_absolute() else ROOT / archive
        name = archive.name.lower()
        if archive.suffix.lower() != ".zip" or "windows" not in name or "x64" not in name:
            raise SystemExit("--zip must end in Windows-x64.zip so RecompLauncher selects the build")
        if archive.resolve().is_relative_to(out.resolve()):
            raise SystemExit("--zip must be outside the package folder")
        if archive.exists() and not a.force:
            raise SystemExit(f"{archive} exists (use --force to replace it)")
        archive.parent.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(archive, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zipped:
            for source in sorted(f for f in out.rglob("*") if f.is_file()):
                zipped.write(source, source.relative_to(out).as_posix())
        print(f"release archive: {archive}  ({archive.stat().st_size/1e6:.1f} MB)")
    if not a.verify: return
    # A PATH with Windows only: nothing from the toolchain, MSYS or the project.
    windows = pathlib.Path(os.environ.get("SystemRoot", "C:/Windows"))
    env = {k: v for k, v in os.environ.items() if k.upper() not in ("PATH",)}
    env["PATH"] = f"{windows / 'System32'};{windows}"
    env["GDL_NO_MESSAGE_BOX"] = "1"
    env["GDL_SAVE_DIR"] = str(out.parent / "verify_saves")      # never the player's save folder
    packaged = str(out / "GauntletDL.exe")
    r = subprocess.run([packaged, "--help"], cwd=out, env=env, capture_output=True, text=True, errors="replace")
    ok_help = r.returncode == 0 and "--play" in r.stdout
    print(f"{'ok  ' if ok_help else 'FAIL'} packaged executable starts on a Windows-only PATH (--help, exit {r.returncode})")
    # The package lives inside the project tree here, and the program also looks for
    # "roms" in the folders above the executable, so the empty folder is named explicitly.
    r = subprocess.run([packaged, "--disk", str(out / "roms" / "gauntdl.img"), "--rom-zip", str(out / "roms" / "gauntdl.zip")],
                       cwd=out, env=env, capture_output=True, text=True, errors="replace")
    ok_missing = r.returncode == 1 and "gauntdl.img" in r.stderr and "was not found" in r.stderr
    print(f"{'ok  ' if ok_missing else 'FAIL'} with an empty roms folder it reports the missing disk image (exit {r.returncode})")
    ok_run = True
    if a.roms:
        roms = pathlib.Path(a.roms).resolve()
        links = []
        try:
            for name in ("gauntdl.img", "gauntdl.zip"):
                os.link(roms / name, out / "roms" / name); links.append(out / "roms" / name)
            settings = out.parent / "verify_settings.ini"
            # No --disk/--rom-zip: the program must find roms\ beside itself (the working folder).
            r = subprocess.run([packaged, "--play", "--no-saves", "--settings", str(settings), "--width", "800", "--height", "600",
                                "--volume", "0", "--cycle-budget", str(20 * 250_000_000),
                                "--frame-capture", str(out.parent / "verify_frame.ppm")],
                               cwd=out, env=env, capture_output=True, text=True, errors="replace")
        finally:
            for link in links: os.remove(link)
        (out.parent / "verify_stdout.log").write_text(r.stdout + r.stderr, encoding="utf-8")
        for name in ("gauntdl.img", "gauntdl.zip"):
            if not (roms / name).is_file(): raise SystemExit(f"original {name} is missing after verification")
        line = next((l for l in r.stdout.splitlines() if l.startswith("GPU actual")), "")
        norm = lambda text: text.lower().replace("\\", "/")
        used_package_roms = norm(str(out / "roms")) in norm(r.stdout)
        ok_run = "STOP cycle_slice" in r.stdout and "frames=" in line and "frames=0 " not in line and used_package_roms
        print(f"{'ok  ' if ok_run else 'FAIL'} 20 s of game time, files found in the package's roms folder={used_package_roms}: {line or r.stderr.strip()[-200:]}")
        leftovers = [f.name for f in (out / "roms").iterdir()]
        if leftovers: raise SystemExit(f"game files left in the package: {leftovers}")
    sys.exit(0 if ok_help and ok_missing and ok_run else 1)

if __name__ == "__main__":
    main()
