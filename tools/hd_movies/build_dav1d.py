#!/usr/bin/env python3
"""Build the pinned dav1d AV1 decoder (third_party/dav1d, PINS.md) as a static library for the HD movie packs.

Needs meson (pip install meson), ninja, nasm and the C compiler of the game build (clang). Downloads the release
tarball from VideoLAN, checks its SHA-256, builds with assembly, 8- and 16-bit depths, no tools/tests, and installs
headers to third_party/dav1d/include and the library to third_party/dav1d/lib/<platform>/libdav1d.a.

  python tools/hd_movies/build_dav1d.py --work DIR [--platform windows-x64|linux-x64|macos-universal]
"""
import argparse, hashlib, pathlib, platform, shutil, subprocess, tarfile, urllib.request

VERSION = "1.5.1"
URL = f"https://downloads.videolan.org/pub/videolan/dav1d/{VERSION}/dav1d-{VERSION}.tar.xz"
SHA256 = "401813f1f89fa8fd4295805aa5284d9aed9bc7fc1fdbe554af4292f64cbabe21"
ROOT = pathlib.Path(__file__).resolve().parents[2]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", required=True)
    ap.add_argument("--platform", default={"Windows": "windows-x64", "Darwin": "macos-universal"}.get(platform.system(), "linux-x64"))
    a = ap.parse_args()
    work = pathlib.Path(a.work); work.mkdir(parents=True, exist_ok=True)
    tar = work / f"dav1d-{VERSION}.tar.xz"
    if not tar.exists():
        urllib.request.urlretrieve(URL, tar)
    if hashlib.sha256(tar.read_bytes()).hexdigest() != SHA256:
        raise SystemExit("dav1d tarball SHA-256 mismatch")
    with tarfile.open(tar) as t:
        if hasattr(tarfile, "data_filter"):
            t.extractall(work, filter="data")
        else:
            t.extractall(work)
    src = work / f"dav1d-{VERSION}"
    # A Mac library holds both processors: one build each, joined with lipo.
    archs = ("arm64", "x86_64") if a.platform == "macos-universal" else (None,)
    libs = []
    for arch in archs:
        out, inst = work / f"out{arch or ''}", work / f"install{arch or ''}"
        shutil.rmtree(out, ignore_errors=True)
        cross = []
        if arch:
            cpu = "aarch64" if arch == "arm64" else "x86_64"
            flags = f"['-arch', '{arch}', '-mmacosx-version-min=11.0']"
            ini = work / f"{arch}.ini"
            ini.write_text(f"[binaries]\nc = 'clang'\nar = 'ar'\nstrip = 'strip'\nnasm = 'nasm'\n"
                           f"[built-in options]\nc_args = {flags}\nc_link_args = {flags}\n"
                           f"[host_machine]\nsystem = 'darwin'\ncpu_family = '{cpu}'\ncpu = '{cpu}'\nendian = 'little'\n")
            cross = ["--cross-file", str(ini)]
        subprocess.run(["meson", "setup", str(out), str(src), "--buildtype=release", "--default-library=static",
                        "-Denable_tools=false", "-Denable_tests=false", "-Denable_examples=false", "-Dbitdepths=8,16",
                        f"--prefix={inst.as_posix()}", *cross], check=True)
        subprocess.run(["ninja", "-C", str(out), "install"], check=True)
        libs.append(next(inst / d / "libdav1d.a" for d in ("lib", "lib64", "lib/x86_64-linux-gnu") if (inst / d / "libdav1d.a").exists()))
    dst = ROOT / "third_party/dav1d"
    shutil.copytree(inst / "include/dav1d", dst / "include/dav1d", dirs_exist_ok=True)
    (dst / "lib" / a.platform).mkdir(parents=True, exist_ok=True)
    built = dst / "lib" / a.platform / "libdav1d.a"
    if len(libs) > 1:
        subprocess.run(["lipo", "-create", *map(str, libs), "-output", str(built)], check=True)
    else:
        shutil.copy2(libs[0], built)
    shutil.copy2(src / "COPYING", dst / "COPYING")
    print("dav1d", VERSION, "->", dst / "lib" / a.platform / "libdav1d.a")


if __name__ == "__main__":
    main()
