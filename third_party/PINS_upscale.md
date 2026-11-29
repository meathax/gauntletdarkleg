# Upscaler and frame-generation SDKs

Downloaded 2026-11-11 by agent "upscale" under the user approval of the same
day, from the vendors' official GitHub organisations only. Nothing else was
downloaded. Streamline was initialised with over-the-air updates switched off
(`sl::PreferenceFlags::eAllowOTA` and `eLoadDownloadedPlugins` cleared), so the
SDK itself fetched nothing either.

All three folders should be ignored by git (size, and the NVIDIA and Intel
binaries may not be re-published as stand-alone files):

```
third_party/streamline/
third_party/fidelityfx/
third_party/xess/
```

| Folder | Upstream | Version | How it was fetched | Size on disk |
|---|---|---|---|---|
| `third_party/streamline` | https://github.com/NVIDIAGameWorks/Streamline (redirects to https://github.com/NVIDIA-RTX/Streamline, the same repository renamed) | Streamline SDK 2.14.16, tag `v2.14.16` (commit `625db07d4bca5abc67d781c42af7e7fb0761f1b6`) | release asset `streamline-sdk-v2.14.16.zip`, unpacked as is | 486 MB |
| `third_party/fidelityfx` | https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK | FidelityFX SDK 1.1.4 (FSR 3.1.4), tag `v1.1.4` (commit `c6efa6bf7f2027b3ec94f28578bb5965eabb9e55`) | sparse shallow git clone of `PrebuiltSignedDLL/`, `ffx-api/include/`, `docs/`, plus `LICENSE.txt` and `readme.md`; `.git` not kept | 104 MB (89 MB of it is `docs/`) |
| `third_party/xess` | https://github.com/intel/xess | XeSS SDK 3.0.2, tag `v3.0.2` (commit `8fe81bdbbaf00b3c1b733fd0d830c333dc84e6f0`) | release asset `XeSS_SDK_3.0.2.zip`, unpacked as is | 106 MB |

Archive hashes (SHA-256):

```
32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b  streamline-sdk-v2.14.16.zip   (276,016,170 bytes)
88b8a373f30e33f3558a77a93e634f11b8132fc3047ea1a8edeead32b8471990  XeSS_SDK_3.0.2.zip            (76,839,749 bytes)
```

Restore:

```bash
curl -L -o sl.zip   https://github.com/NVIDIA-RTX/Streamline/releases/download/v2.14.16/streamline-sdk-v2.14.16.zip
curl -L -o xess.zip https://github.com/intel/xess/releases/download/v3.0.2/XeSS_SDK_3.0.2.zip
unzip -q sl.zip -d third_party/streamline ; unzip -q xess.zip -d third_party/xess
git clone --depth 1 --branch v1.1.4 --filter=blob:none --sparse https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK.git ffx
git -C ffx sparse-checkout set PrebuiltSignedDLL ffx-api/include docs
cp -r ffx/PrebuiltSignedDLL ffx/ffx-api ffx/docs ffx/LICENSE.txt ffx/readme.md third_party/fidelityfx/
```

The Streamline archive also contains agent plug-in files
(`plugins/streamline-agent-skills/`, `.claude-plugin/`, `.agents/`). They were
not installed or followed; they are documentation as far as this project is
concerned.

## Files the harness loads (all Authenticode-signed, signature status "Valid")

`runtime/upscale` links none of the SDK import libraries. It loads these DLLs
at run time from `runtime_dlls` beside the executable, after a signature check.

| File | Version | Signer | SHA-256 |
|---|---|---|---|
| `streamline/bin/x64/sl.interposer.dll` | 2.14.16.0 | NVIDIA Corporation | `b1d7395aebd7b9722841d64dcf7433680020b6a8e421f851c16d5ba0c2182edf` |
| `streamline/bin/x64/sl.common.dll` | 2.14.16.0 | NVIDIA Corporation | `38eea3b4209afc455636ea372b5933d65fcc13becec6c84d101dcfc4d8648f75` |
| `streamline/bin/x64/sl.dlss.dll` | 2.14.16.0 | NVIDIA Corporation | `18871eea87c90345da97d8109faa81ea7d5840e8d99b51b55b0e46cfa177f84e` |
| `streamline/bin/x64/sl.dlss_g.dll` | 2.14.16.0 | NVIDIA Corporation | `3ed9538df724993bea8a050195a6a78b9c8c8a566d5b05ade477aab3c390e90f` |
| `streamline/bin/x64/sl.reflex.dll` | 2.14.16.0 | NVIDIA Corporation | `443577e869352436ff7ec8f4d9c90418d3e95368436ce219261e0f4f07a38122` |
| `streamline/bin/x64/sl.pcl.dll` | 2.14.16.0 | NVIDIA Corporation | `5698c38e722318681f215c9fe68e45b9bedd51378acc699d8eee26e961e57770` |
| `streamline/bin/x64/nvngx_dlss.dll` (DLSS Super Resolution / DLAA model) | 310.9.16.0 | NVIDIA Corporation | `d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e` |
| `streamline/bin/x64/nvngx_dlssg.dll` (DLSS Frame Generation) | 310.9.16.0 | NVIDIA Corporation | `8d59d49b36410dd6b62fef2503a5871d347415bd85d943fa0848563a95dd50c7` |
| `streamline/bin/x64/sl.dlss_d.dll` (DLSS Ray Reconstruction plug-in, added 2026-11-18 by r9_raytrace; part of the same SDK archive, nothing downloaded) | 2.14.16.0 | NVIDIA Corporation | `8dff36fd063094eb1f659e8d4dcd52c7423859a9c4a3df3796084c48412d60ac` |
| `streamline/bin/x64/nvngx_dlssd.dll` (DLSS Ray Reconstruction model) | 310.9.16.0 | NVIDIA Corporation | `b49435ae346f227feafe7bbe937d88277ea0ee7323975ec06488f377fdb46cee` |
| `fidelityfx/PrebuiltSignedDLL/amd_fidelityfx_dx12.dll` (FSR 3.1.4 upscaler and frame generation) | 1.0.1.41314 | Advanced Micro Devices | `12a5081257ec95b0b53ad51b4a87fb3c03f97fe0bbb59f9496968f8d50ef93a6` |
| `xess/bin/libxess.dll` (XeSS-SR 2.0.2) | 2.0.2.68 | Intel Corporation | `251659dd84a3e84de67c886a4186e01f3eca49b00641906fe38bb6b807e5d5b7` |

Present but not loaded by the module: `streamline/bin/x64/development/*`
(development builds of the same DLLs with on-screen debug text and
`sl.imgui.dll`; usable through `--dll-dir`), `nvngx_dlssd.dll` (ray reconstruction),
`nvngx_deepdvc.dll`, `sl.nis.dll`, `sl.nvperf.dll`, `sl.directsr.dll`,
`NvLowLatencyVk.dll`, `xess/bin/libxess_fg.dll` (XeSS-FG 1.3.1),
`xess/bin/libxell.dll` (XeLL 1.3.2), `xess/bin/libxess_dx11.dll`,
`fidelityfx/PrebuiltSignedDLL/amd_fidelityfx_vk.dll`.

`tools/upscale/stage_dlls.py THIRD_PARTY DEST` copies exactly the shippable
subset (the ten DLLs above plus six licence files) into a `runtime_dlls`
folder; the harness build runs it as a post-build step.

Other SDK DLL hashes can be regenerated with
`Get-FileHash -Algorithm SHA256` over the three folders.

## Licences: what each one requires

These are summaries made by reading the licence files in the downloads. They
are not legal advice. None of the three SDKs needed a login or an interactive
acceptance to download. The NVIDIA and Intel licences state that *using* the
software is acceptance of their terms; the user approved the use for this
test, and should read the two files named below before the port ships them.

### NVIDIA Streamline, DLSS, DLSS Frame Generation, Reflex

| Part | Licence file | Kind |
|---|---|---|
| Streamline framework: headers, `sl.*.dll`, source | `streamline/license.txt` | MIT |
| DLSS / DLSS-G model DLLs `nvngx_dlss.dll`, `nvngx_dlssg.dll` | `streamline/bin/x64/nvngx_dlss.license.txt` (SHA-256 `3027f23c...`) | "NVIDIA RTX SDKs License" (v. March 14, 2024) with the RTX supplement |
| Reflex | `streamline/bin/x64/reflex.license.txt` (SHA-256 `ebf83c07...`) | "License Agreement for NVIDIA Software Development Kits" with a Reflex supplement |
| NIS, NvPerf, third parties | `streamline/bin/x64/nis.license.txt`, the Nsight Perf PDF, `streamline/3rd-party-licenses.md` | not used by the port |

What the RTX SDKs licence requires for shipping DLSS / DLSS-G:

1. The DLLs may be distributed only in object-code form as part of an
   application that "has material additional functionality"; never as a
   stand-alone package. Developer tools in the SDK are internal-use only.
2. The application must be distributed under terms at least as protective as
   the licence, and must not make the SDK subject to an open-source licence
   (section 4e: no terms that require the SDK to be disclosed in source form,
   licensed for derivative works, or redistributable at no charge). The port
   must therefore keep the NVIDIA DLLs as separate, optional, closed binaries
   and state that the project licence does not cover them.
3. The SDK is licensed only for use on systems with NVIDIA GPUs
   (supplement 1); the application must remain fully interoperable with them.
4. NVIDIA must be notified before a *commercial* release
   (supplement 4, https://developer.nvidia.com/sw-notification). A free fan
   port is not a commercial release, but the clause is the reason to keep
   records.
5. Attribution: applications that incorporate DLSS "must attribute the use of
   the applicable SDK and include the NVIDIA Marks on splash screens, in the
   about box of the application (if present), and in credits"
   (supplement 7.1b). Marketing statements that name NVIDIA need its approval.
6. NVIDIA may update the DLLs over the air and may, as a last resort, disable
   a broken integration (supplement 6).
7. No reverse engineering; no bypassing of technical limitations; export
   rules; licence terminates on breach.

Application identity: Streamline needs either an NVIDIA-issued
`applicationId` or, for a custom engine, `engine = eCustom` plus a
`projectId` GUID chosen by the developer. The port uses the second form.
**Project GUID of the port: `754abb53-63e1-4cba-9c0a-3f4e44b18da9`** (generated
2026-11-11, constant `gdl::upscale::streamline::kPortProjectId` in
`runtime/upscale/sl_device.h`; keep it unchanged across releases, it is how
NVIDIA's driver and the NVIDIA app identify the title). An NVIDIA-issued application ID is only needed for
per-title driver profiles and is obtained through the NVIDIA developer
programme (not done).

Development versus production DLLs: ship only `bin/x64/*.dll` (production,
signed, no overlay). `bin/x64/development/*.dll` draw debug text and load
`sl.imgui.dll`; the Streamline README says "Only use production builds when
releasing your software", and to keep the original NVIDIA signatures and
verify the signature of `sl.interposer.dll` before loading it
(`sl_security.h`).
`sl_security.h` itself does not compile with llvm-mingw (its `wintrust.h` has
no `WINTRUST_SIGNATURE_SETTINGS`), so the module performs the equivalent
`WinVerifyTrust` embedded-signature check and requires the signer name
"NVIDIA Corporation" (`runtime/upscale/upscaler.cpp`, `verifySigner`); the same
check with the vendor's name is applied to the AMD and Intel DLLs. Streamline
additionally verifies each of its plug-ins itself when it loads them.

DLLs the port would ship for DLSS + DLSS-G + Reflex: `sl.interposer.dll`,
`sl.common.dll`, `sl.dlss.dll`, `sl.dlss_g.dll`, `sl.reflex.dll`,
`sl.pcl.dll`, `nvngx_dlss.dll`, `nvngx_dlssg.dll`, together with
`nvngx_dlss.license.txt` and `reflex.license.txt`.

Reflex supplement: licensed for systems with NVIDIA GPUs; the feature must be
attributed with an "NVIDIA Reflex" reference following the Reflex UI
guidelines.

### AMD FidelityFX SDK (FSR 3.1)

`fidelityfx/LICENSE.txt`: MIT. Requirement: keep the copyright notice and the
permission notice with copies of the software (put them in the third-party
notices). No GPU-vendor restriction, no notification, no trademark duty.
`docs/getting-started/ffx-api.md` adds a technical rule: "An application
using the FidelityFX API must use one of the provided signed DLLs", loaded
with `LoadLibrary`/`GetProcAddress`; the signature is what lets AMD drivers
replace the DLL with a newer FSR. Ship `amd_fidelityfx_dx12.dll` unmodified.

### Intel XeSS SDK

`xess/LICENSE.txt`: Intel Simplified Software License (October 2022).
Binary-only, redistribution allowed without modification provided that the
copyright notice and the licence terms are reproduced in the documentation or
other materials of the distribution; Intel's name may not be used for
endorsement; no reverse engineering or modification "including during
execution". Third-party components are listed in
`xess/third-party-programs.txt` and keep their own licences. No GPU-vendor
restriction (XeSS-SR runs on any GPU with DP4a support). Ship `libxess.dll`
(and `libxess_fg.dll` + `libxell.dll` if XeSS frame generation is added)
with `LICENSE.txt` and `third-party-programs.txt`.

## Required project and release runtime (2026-11-21)

The production shipping subset is now committed in `third_party/upscale_runtime/`
with all six license/notice files. `third_party/upscale_runtime.json` records
upstream releases and SHA-256 hashes. These are unmodified copies of the official
SDK downloads documented above, not a new SDK version. The full SDK directories
remain ignored. The runtime binaries retain their vendor licenses.

Staging validates the committed bundle before copying. Release packaging includes
it by default and rejects missing or modified files; package verification requires
the same hashes. `--no-vendor-dlls` is rejected. This guarantees inclusion, not GPU
compatibility or successful frame generation. READY is refreshed only on request.
