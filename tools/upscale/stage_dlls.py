#!/usr/bin/env python3
"""Copy the vendor DLLs the upscaler module loads, with their licence files, into a runtime_dlls folder.

usage: python -I tools/upscale/stage_dlls.py THIRD_PARTY_DIR DEST_DIR [--techniques dlss,dlssg,fsr,xess]

This list is the shipping list of docs/upscalers.md section 14: production (not development)
Streamline DLLs only, every file unmodified. The committed production bundle is required and hash-checked before copying.
"""
import filecmp, os, shutil, sys, pathlib, hashlib, json

FILES = {
    "dlss": [
        "streamline/bin/x64/sl.interposer.dll",
        "streamline/bin/x64/sl.common.dll",
        "streamline/bin/x64/sl.dlss.dll",
        "streamline/bin/x64/nvngx_dlss.dll",
        # DLSS Ray Reconstruction (denoiser of the ray-traced lighting, docs/raytracing.md)
        ("streamline/bin/x64/nvngx_dlss.license.txt", "licenses/nvngx_dlss.license.txt"),
        ("streamline/license.txt", "licenses/streamline.license.txt"),
    ],
    "dlssg": [
        "streamline/bin/x64/sl.dlss_g.dll",
        "streamline/bin/x64/sl.reflex.dll",
        "streamline/bin/x64/sl.pcl.dll",
        "streamline/bin/x64/nvngx_dlssg.dll",
        ("streamline/bin/x64/reflex.license.txt", "licenses/reflex.license.txt"),
    ],
    "fsr": [
        "fidelityfx/PrebuiltSignedDLL/amd_fidelityfx_dx12.dll",
        ("fidelityfx/LICENSE.txt", "licenses/fidelityfx.license.txt"),
    ],
    "xess": [
        "xess/bin/libxess.dll",
        ("xess/LICENSE.txt", "licenses/xess.license.txt"),
        ("xess/third-party-programs.txt", "licenses/xess.third-party-programs.txt"),
    ],
}


def main():
    src, dst = sys.argv[1], sys.argv[2]
    techniques = ["dlss", "dlssg", "fsr", "xess"]
    if "--techniques" in sys.argv:
        techniques = sys.argv[sys.argv.index("--techniques") + 1].split(",")
    bundle = pathlib.Path(src) / "upscale_runtime"
    pins = json.loads((pathlib.Path(src) / "upscale_runtime.json").read_text())["files"]
    selected = {entry[1] if isinstance(entry, tuple) else os.path.basename(entry)
                for t in techniques for entry in FILES[t]}
    if "dlssg" in techniques:
        selected.update(entry[1] if isinstance(entry, tuple) else os.path.basename(entry)
                        for entry in FILES["dlss"])
    for name in sorted(selected):
        path = bundle / name
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != pins[name]:
            raise SystemExit(f"missing or changed pinned runtime: {path}")
    for name in sorted(selected):
        target = pathlib.Path(dst) / name
        if target.is_file() and hashlib.sha256(target.read_bytes()).hexdigest() == pins[name]:
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(bundle / name, target)
    print(f"runtime_dlls: {len(selected)} pinned files staged")



if __name__ == "__main__":
    main()
