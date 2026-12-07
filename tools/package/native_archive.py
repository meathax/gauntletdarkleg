"""Stage and smoke-test launcher packages for the native Linux or macOS player."""
import argparse
import json
import os
from pathlib import Path
import platform
import plistlib
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile


ROOT = Path(__file__).resolve().parents[2]


def stage_appdir(stage):
    # Use the same icon as the Windows player. The largest ICO entry is a PNG.
    ico = (ROOT / "runtime/game_icon.ico").read_bytes()
    count = int.from_bytes(ico[4:6], "little")
    entries = struct.iter_unpack("<BBBBHHII", ico[6:6 + count * 16])
    *_, size, offset = max(entries, key=lambda entry: entry[0] or 256)
    png = ico[offset:offset + size]
    if not png.startswith(b"\x89PNG\r\n\x1a\n"):
        raise ValueError("The game icon must include a PNG")
    (stage / "GauntletDL.png").write_bytes(png)
    (stage / "GauntletDL.desktop").write_text(
        "[Desktop Entry]\nType=Application\nName=Gauntlet Dark Legacy\n"
        "Exec=GauntletDL\nIcon=GauntletDL\nCategories=Game;\n")
    runner = stage / "AppRun"
    runner.write_text('#!/bin/sh\nexec "$(dirname "$0")/GauntletDL" "$@"\n')
    runner.chmod(0o755)


def archive(player, destination):
    mac = sys.platform == "darwin"
    if not mac and not sys.platform.startswith("linux"):
        raise SystemExit("Run on the Linux or macOS build host.")
    arch = {"x86_64": "x64", "arm64": "arm64", "aarch64": "arm64"}[platform.machine()]
    if mac:
        slices = subprocess.check_output(["lipo", "-archs", player], text=True).split()
        arch = {frozenset({"arm64", "x86_64"}): "universal",
                frozenset({"arm64"}): "arm64",
                frozenset({"x86_64"}): "x64"}[frozenset(slices)]
        for cpu in slices:
            listing = subprocess.check_output(["otool", "-arch", cpu, "-L", player], text=True)
            for line in listing.splitlines()[1:]:
                library = line.strip().split(" (compatibility version")[0]
                if not library.startswith(("/usr/lib/", "/System/Library/")):
                    raise SystemExit(f"Unbundled macOS dependency for {cpu}: {library}")
    else:
        with player.open("rb") as exe:
            header = exe.read(20)
        machine = int.from_bytes(header[18:20], "little")
        if header[:6] != b"\x7fELF\x02\x01" or machine != {"x64": 62, "arm64": 183}[arch]:
            raise SystemExit("Player must be a native 64-bit Linux executable.")
    destination.mkdir(parents=True, exist_ok=True)
    label = "macOS" if mac else "Linux"
    base = f"GauntletDL-{label}-{arch}"
    with tempfile.TemporaryDirectory(dir=destination) as tmp:
        work = Path(tmp)
        stage = work / "package"
        program = "GauntletDL.app/Contents/MacOS/GauntletDL" if mac else "GauntletDL"
        binary = stage / program
        binary.parent.mkdir(parents=True)
        shutil.copy2(player, binary)
        if mac:
            contents = binary.parent.parent
            (contents / "Info.plist").write_bytes(plistlib.dumps({
                "CFBundleExecutable": "GauntletDL", "CFBundleName": "Gauntlet Dark Legacy",
                "CFBundleIdentifier": "org.gauntletdarkleg.player", "CFBundlePackageType": "APPL",
            }))
            subprocess.run(["codesign", "--force", "--sign", "-", contents.parent], check=True)
            subprocess.run(["codesign", "--verify", "--strict", contents.parent], check=True)
        def write_manifest(programs):
            manifest = json.loads((ROOT / "recomplauncher.json").read_text(encoding="utf-8"))
            for action in ("start", "prepare"):
                manifest[action]["program"] = list(programs)
            hidden = {"aspect", "renderer", "upscaling", "frame-generation", "crt-preset", "vrr", "hd-sound"}
            manifest["settings"] = [s for s in manifest["settings"] if s["id"] not in hidden]
            manifest["groups"] = [g for g in manifest["groups"] if g["id"] != "Graphics"]
            manifest["config"][0]["new"]["renderer"] = "software"
            manifest["config"][0]["new"]["widescreen"] = "0"
            manifest["config"][0]["new"]["aspect_ratio"] = "4:3"
            manifest["config"][0]["new"]["internal_scale"] = "1"
            manifest["config"][0]["new"]["vrr"] = "0"
            manifest["config"][0]["new"]["audio_sound_design"] = "original"
            manifest.pop("looks", None)
            manifest.pop("system", None)
            (stage / "recomplauncher.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

        # macOS: name the .app bundle so both RecompLauncher and Quiver Launcher resolve Info.plist / Contents/MacOS.
        write_manifest(["GauntletDL.app"] if mac else ["GauntletDL"])
        for source in (ROOT / "THIRD_PARTY_NOTICES.md", ROOT / "runtime/LICENSE.N64Recomp"):
            shutil.copy2(source, stage)
        if not mac:
            stage_appdir(stage)
        subprocess.run([binary, "--data", work / "test data", "--settings-menu",
                        "--menu-render-test", "2"], cwd=work, check=True, timeout=90)
        if mac:
            artifact = work / (base + ".zip")
            with zipfile.ZipFile(artifact, "w", zipfile.ZIP_DEFLATED) as package:
                for path in sorted(stage.rglob("*")):
                    if path.is_file():
                        package.write(path, path.relative_to(stage))
            artifacts = [artifact]
        else:
            tarball = work / (base + ".tar.gz")
            with tarfile.open(tarball, "w:gz") as package:
                for path in sorted(stage.iterdir()):
                    package.add(path, arcname=path.name)
            # AppImage: name the .AppImage so RecompLauncher runs AppRun (no warning) and Quiver rebinds any renamed AppImage.
            write_manifest([base + ".AppImage", "GauntletDL"])
            image = work / (base + ".AppImage")
            cmd = [os.getenv("APPIMAGETOOL", "appimagetool")]
            if runtime := os.getenv("APPIMAGE_RUNTIME_FILE"):
                cmd += ["--runtime-file", runtime]
            env = dict(os.environ, ARCH=platform.machine(), APPIMAGE_EXTRACT_AND_RUN="1")
            subprocess.run([*cmd, stage, image], env=env, check=True)
            subprocess.run([image, "--appimage-extract"], cwd=work, check=True)
            subprocess.run([work / "squashfs-root/AppRun", "--help"], cwd=work, check=True)
            artifacts = [tarball, image]
        for artifact in artifacts:
            os.replace(artifact, destination / artifact.name)
            print(destination / artifact.name)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("player", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    archive(args.player.resolve(), args.destination.resolve())
