#!/usr/bin/env python3
"""Build the pinned dav1d AV1 decoder (third_party/dav1d, PINS.md) as a static library for the HD movie packs.

Needs meson (pip install meson), ninja, nasm and the C compiler of the game build (clang). Downloads the release
tarball from VideoLAN, checks its SHA-256, builds with assembly, 8- and 16-bit depths, no tools/tests, and installs
headers to third_party/dav1d/include and the library to third_party/dav1d/lib/<platform>/libdav1d.a.

  python tools/hd_movies/build_dav1d.py --work DIR [--platform windows-x64|linux-x64]
"""
import argparse, hashlib, pathlib, platform, shutil, subprocess, tarfile, urllib.request

VERSION = "1.5.1"
URL = f"https://downloads.videolan.org/pub/videolan/dav1d/{VERSION}/dav1d-{VERSION}.tar.xz"
SHA256 = "401813f1f89fa8fd4295805aa5284d9aed9bc7fc1fdbe554af4292f64cbabe21"
ROOT = pathlib.Path(__file__).resolve().parents[2]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", required=True)
    ap.add_argument("--platform", default="windows-x64" if platform.system() == "Windows" else "linux-x64")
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
    src, out, inst = work / f"dav1d-{VERSION}", work / "out", work / "install"
    shutil.rmtree(out, ignore_errors=True)
    subprocess.run(["meson", "setup", str(out), str(src), "--buildtype=release", "--default-library=static",
                    "-Denable_tools=false", "-Denable_tests=false", "-Denable_examples=false", "-Dbitdepths=8,16",
                    f"--prefix={inst.as_posix()}"], check=True)
    subprocess.run(["ninja", "-C", str(out), "install"], check=True)
    dst = ROOT / "third_party/dav1d"
    shutil.copytree(inst / "include/dav1d", dst / "include/dav1d", dirs_exist_ok=True)
    lib = next((inst / d / "libdav1d.a" for d in ("lib", "lib64", "lib/x86_64-linux-gnu") if (inst / d / "libdav1d.a").exists()))
    (dst / "lib" / a.platform).mkdir(parents=True, exist_ok=True)
    shutil.copy2(lib, dst / "lib" / a.platform / "libdav1d.a")
    shutil.copy2(src / "COPYING", dst / "COPYING")
    print("dav1d", VERSION, "->", dst / "lib" / a.platform / "libdav1d.a")


if __name__ == "__main__":
    main()
