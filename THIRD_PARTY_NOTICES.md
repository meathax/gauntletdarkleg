# Third-party notices

This file identifies the upstream code and behavioral references used by the native
host. It does not describe the ownership or licensing of the original game assets.

## N64Recomp

Base revision: 598ce208 (the full revision is recorded by the vendor Git checkout).
The Vegas/R5000 changes are local modifications, saved in
`patches/n64recomp-vegas-r5000.patch`. The runtime header also retains its upstream
license in `runtime/LICENSE.N64Recomp`.

Copyright (c) 2024 Wiseguy

The MIT License (MIT)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

## MAME 0.289 device references and adapted register behavior

The host's bounded hardware model follows the individually BSD-3-Clause licensed
MAME source files listed here. It is not a complete implementation of these devices.
Exact source hashes are recorded in `extract/ide_verification.json` and
`docs/mame289_instruction_costs.md`; further reference hashes are in
`extract/reference_sources.json`.

- `src/devices/machine/vrc5074.cpp`: Ted Green.
- `src/devices/machine/pci.cpp`: Olivier Galibert.
- `src/devices/machine/pci-ide.cpp`: Ted Green.
- `src/devices/machine/atahle.cpp`, `atastorage.cpp`, `idectrl.cpp`: smf.
- `src/devices/video/voodoo_pci.cpp`: Ted Green.
- `src/devices/video/voodoo.cpp`, `voodoo.h`, `voodoo_2.cpp`, `voodoo_2.h`,
  `voodoo_regs.h`, `voodoo_render.cpp`, `voodoo_render.h`: Aaron Giles.
  Their actual pixel pipeline, texture/state handling, register definitions,
  FIFO accounting, and timed device behavior are reused or adapted in
  `runtime/voodoo_raster.*`, `runtime/voodoo_fifo.*`,
  `runtime/voodoo_device.*`, and `runtime/glide_bridge.*`.
- `src/devices/video/poly.h`: Ville Linde, Aaron Giles.
- `src/emu/video/rgbutil.cpp`, `rgbutil.h`: Vas Crabb, Ryan Holtz.
- `src/lib/util/palette.h`: Aaron Giles.
- `src/lib/util/endianness.h`: Aaron Giles, Vas Crabb.
- `src/emu/screen.cpp`, `screen.h`, `attotime.h`: Aaron Giles.
  The clocked graphics adapter follows their integer clock, beam-position,
  screen-period and partial-update semantics.
- `src/devices/cpu/adsp2100/adsp2100.cpp`, `adsp2100.h`, `2100ops.hxx`:
  Aaron Giles. The original ADSP instruction bodies are adapted in
  `runtime/adsp2104.h`, `runtime/adsp2104.cpp`, and
  `runtime/adsp2104_ops.inc`.
- `src/mame/shared/dcs.cpp`, `dcs.h`: Aaron Giles. The DCS2 board behavior,
  ROM boot, SDRC, host protocol, timers and SPORT are adapted in
  `runtime/dcs2.h` and `runtime/dcs2.cpp`.
- `src/mame/williams/vegas.cpp`: Aaron Giles.
- `src/devices/cpu/mips/mips3drc.cpp`: Aaron Giles. Its exact-PC/opcode
  hotspot cycle-charge rule and the four confirmed GDL entries in `vegas.cpp`
  supply the explicitly optional polling-loop profile. This reuses those
  source-defined charges, not the complete dynamic recompiler or its scheduler.
  Source identities, excerpts and a dedicated BSD-3-Clause notice are retained
  in `third_party/mame_hotspots`.
- `src/devices/machine/timekpr.cpp`: Aaron Giles, smf.
- `src/mame/williams/midwayic.cpp`: Aaron Giles.

Copyright holders: Ted Green, Olivier Galibert, smf, Aaron Giles, Ville Linde,
Vas Crabb, Ryan Holtz, and the contributors named in each upstream source file.

The twelve exact Voodoo/raster/polygon/utility source files are retained under
`third_party/mame_voodoo`, with per-file SHA-256 hashes in its `manifest.json`.
`tools/prepare_voodoo_sources.py` verifies those originals before generating the
adapter excerpts. The generated raster compilation copy replaces one unaligned
64-bit load and two unaligned stores with byte-identical `memcpy` operations;
the original vendor files remain unchanged. Generated setup-method excerpts also
replace 36 nonportable floating casts and 12 signed subpixel expressions with
defined equivalents of the independently captured x86-64 reference results;
empty scanline spans retain their counters while avoiding unused overflowing
interpolator arithmetic. See `docs/voodoo_setup_degenerate.md` and
`voodoo_portability.json`.
These adaptations and the synchronous
host compatibility layer are local changes, not an unmodified MAME distribution.
ADSP/DCS source hashes and adaptation details appear in `docs/dcs_backend.md`;
graphics details appear in `docs/voodoo_raster.md` and `docs/voodoo_device.md`.

BSD 3-Clause License

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
3. Neither the name of the copyright holder nor the names of its contributors
   may be used to endorse or promote products derived from this software
   without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

The MAME executable is used separately as the functional reference. This notice
does not relicense MAME as a whole; see the original MAME distribution's COPYING
and docs/legal files.

## SDL 3.2.24

The unmodified vendor source and complete notice are retained under
`third_party/SDL3`.

Copyright (C) 1997-2025 Sam Lantinga <slouken@libsdl.org>

This software is provided 'as-is', without any express or implied warranty.
In no event will the authors be held liable for any damages arising from the
use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it freely,
subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not claim
   that you wrote the original software. If you use this software in a product,
   an acknowledgment in the product documentation would be appreciated but
   is not required.
2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.

## Filesystem format references

The fsys readers are independently implemented from disk evidence and these
primary sources:

- Dave Shepperd's `afsys`, revision
  `837616f242a95451a82b05d8156c2ea1ea098dae` (MIT).
- MosesofEgypt's `gdl_tools`, revision
  `47799f19ec85fa49af87eec4c64a27ee1fc87d7c`.

The parser and ABI notes identify the structures verified against the original
image. No third-party filesystem source is vendored into the runtime.

## NS16550 UART and serial bit timing

`runtime/uart16550.cpp/.h` adapt the NS16550 register/FIFO behavior and serial
shift implementation from MAME 0.289. `ins8250.cpp/.h` credit smf and Carl;
`diserial.cpp` credits Carl and Miodrag Milanovic; `diserial.h` additionally
credits Vas Crabb. All four files use BSD-3-Clause. The exact originals and their
license text remain in `third_party/mame_uart`, with per-file SHA-256 identities
and hashes of the 36 reused function bodies. Portable timer plumbing, diagnostics
and an explicitly idle-only state import are the native adapter's additions.
See `docs/uart16550.md` for the independent reference fixture and scope.

## PC settings widgets: recomp-common / wiiparty-recomp

The high-resolution settings widgets in `third_party/recomp_common_ui` are
adapted from `tmcleroy/recomp-common`, revision
`8997f5107edb4510ce0e3de5269650cc2dad7756`, specifically
`launcher/src/ui.cpp` and `ui.h`. Those files credit arelkair's wiiparty-recomp
launcher and are explicitly licensed **GPL-3.0-or-later**. The recomp-common
repository as a whole uses GPL-3.0-only; its complete original licence and
third-party notices are retained beside the selected files.

The local compilation copy uses the embedded OFL fonts below (or Dear ImGui's
built-in scalable font), supplies English labels directly, resets widget state
for each host context and takes an optional palette, rounding and bevel from
the PC menu theme. It
does not import the upstream launcher's application loop, embedded Inter fonts,
updater or settings schema. The unmodified original `ui.cpp` is retained in
`third_party/recomp_common_ui/upstream`, and the changes are documented in
`ADAPTATIONS.md`. This code introduces GPL source/notice obligations for its
use and distribution; it is not covered by the runtime's MIT notices.

## Dear ImGui 1.92.9b

The unmodified core and SDL3/SDL_Renderer backends in `third_party/imgui` come
from `ocornut/imgui` at commit
`f1cc2ae15e53a861a874c3034aae6798fde194ab` (tag `v1.92.9b`).
Copyright (c) 2014-2026 Omar Cornut. MIT licence; the complete text remains in
`third_party/imgui/LICENSE.txt` and the bundled headers retain their notices.

The embedded ProggyForever font in `imgui_draw.cpp` is MIT licensed and credits
Copyright (c) 2026 Disco Hello and Copyright (c) 2019,2023 Tristan Grimmer.
The embedded ProggyClean data and stb support headers also retain their original
licence/copyright notices. No game font or extracted game artwork is included.

## PC menu fonts: Alegreya and Cinzel (SIL Open Font License 1.1)

`third_party/fonts/alegreya/Alegreya-Variable.ttf` (upstream
`ofl/alegreya/Alegreya[wght].ttf`) and `third_party/fonts/cinzel/Cinzel-Variable.ttf`
(upstream `ofl/cinzel/Cinzel[wght].ttf`) are unmodified copies from
`google/fonts` at commit `199711f8c8d2cafc88f26c174152abfa18eb62c3`, renamed
only. Alegreya: Copyright 2011 The Alegreya Project Authors
(https://github.com/huertatipografica/Alegreya). Cinzel: Copyright 2020 The
Cinzel Project Authors (https://github.com/NDISCOVER/Cinzel). Both are licensed
under the SIL Open Font License, Version 1.1; the complete licence texts are in
`third_party/fonts/*/OFL.txt`. The fonts are embedded in the program as byte
arrays by `tools/embed_files.py` and are not sold on their own. Hashes are
pinned in `third_party/dependency_downloads.json`.

The PC menu also draws, at run time, the game's own logo, parchment scroll,
pewter frames and title lettering, read from the user's disk image into memory.
None of that art is part of this repository or of the program.

## Menu lettering: New Rocker (SIL Open Font License 1.1)

`third_party/fonts/new_rocker/NewRocker-Regular.ttf` (upstream `ofl/newrocker/NewRocker-Regular.ttf`) is an
unmodified copy from `google/fonts` at commit `199711f8c8d2cafc88f26c174152abfa18eb62c3`. Copyright (c) 2011,
Pablo Impallari, Brenda Gallo and Rodrigo Fuenzalida, with Reserved Font Name "New Rocker". Licensed under the SIL Open Font License, Version 1.1;
the complete licence text is in `third_party/fonts/new_rocker/OFL.txt`. It is embedded in the program as a byte
array by `tools/embed_files.py` and is not sold on its own. Hashes are pinned in
`third_party/dependency_downloads.json`.

## Achievement pop-up font: Grenze Gotisch (SIL Open Font License 1.1)

`third_party/fonts/grenze_gotisch/GrenzeGotisch-Variable.ttf` (upstream
`ofl/grenzegotisch/GrenzeGotisch[wght].ttf`) is an unmodified copy from `google/fonts` at
commit `199711f8c8d2cafc88f26c174152abfa18eb62c3`, renamed only. Copyright 2020 The Grenze Gotisch
Project Authors (https://github.com/Omnibus-Type/Grenze-Gotisch). Licensed under the SIL Open
Font License, Version 1.1; the complete licence text is in `third_party/fonts/grenze_gotisch/OFL.txt`.
It is embedded in the program as a byte array by `tools/embed_files.py` and is not sold on its
own. Hashes are pinned in `third_party/dependency_downloads.json`.

## Video settings transaction workflow

`runtime/settings_transaction.*` adapts the preview/confirm/timeout/revert
workflow of `src/game/menu/VideoSettings.*` from
`sabishii-bit/Gauntlet-Dark-Legacy-PC-Port`, revision
`1abe4d96ef6e631e33f2300307a26396d6b2ffd0` (**GPL-3.0-only**). The original
reference files and licence are retained in
`third_party/gdl_video_settings_reference`. This reuses the settings workflow;
it does not import GameCube gameplay, assets, saves or the donor's renderer.

All newly vendored PC-menu sources are pinned with SHA-256 hashes in
`third_party/dependency_downloads.json`. The setup helper verifies them without
network access during normal builds. The existing SDL 3.2.24 vendor remains
unchanged.

## Post-processing chain (`runtime/post/`): shader runtime, shaders and algorithms

Versions, commits, hashes and the build recipe are in `third_party/PINS_crt.md`;
the release file list is in the same file ("What a release must ship").

**librashader 0.12.0** (SnowflakePowered/librashader, commit
`87e8a97b50516d997defeaa168173dcd185d4022`), Copyright (c) Ronny Chan and
contributors. Mozilla Public License 2.0 (alternatively GPL-3.0); texts in
`third_party/librashader/LICENSE.md` and `LICENSE-GPL.md`. Used unmodified,
built from source with only its Direct3D 12 runtime, and loaded at run time as
`librashader.dll`; it is not linked into the executable. The loader header
`librashader_ld.h` and the C API definitions compiled into
`runtime/post/post_chain.cpp` are MIT licensed, Copyright 2022 chyyran; the
notice is kept in `third_party/librashader/include/librashader_ld.h`.

**DirectX Shader Compiler 1.9.2609** (microsoft/DirectXShaderCompiler),
`dxcompiler.dll`, unmodified, a run-time dependency of librashader. University
of Illinois/NCSA Open Source License (LLVM) and MIT; texts in
`third_party/librashader/dxc/`.

**Blur Busters CRT Beam Simulator** (blurbusters/crt-beam-simulator, commit
`734786a6c48f954af11cb390e38a9e06107ffdd9`). MIT License, Copyright 2024 Mark
Rejhon (@BlurBusters) & Timothy Lottes (@NOTimothyLottes). The beam-simulation
pass in `runtime/post/post_chain.cpp` (`ps_beam`) is a port of this shader;
the original files and licence are kept in `runtime/post/blurbusters/`.

**AMD FidelityFX Contrast Adaptive Sharpening**: the sharpening in the final
pass of `runtime/post/post_chain.cpp` is written from the published CAS formula
(MIT License, Copyright (c) Advanced Micro Devices, Inc.). No AMD source file
is included.

**Shader presets from libretro/slang-shaders** (commit
`2345ee91602a7404d3a1a6a5df6108d7305fdad4`), shipped only as separate,
unmodified, user-replaceable data files selected by
`tools/post/make_shader_package.py`; none is compiled into or linked with the
executable. Each file keeps its own notice:
CRT-Guest-Advanced (guest(r) and Dr. Venom), CRT-Royale (TroggleMonkey) with
the Kurozumi tuning and `grade`, and zfast-crt (Greg Hogan) are
GPL-2.0-or-later; Mega Bezel (HyperspaceMadness and contributors) is GPL-3.0;
CRT-Lottes (Timothy Lottes) is public domain. The project presets in
`presets/` are parameter files that reference CRT-Guest-Advanced.
Sony Megatron (Major Pain The Cactus) carries no licence statement at this
commit and is not shipped; the module can load it from a user's own copy of
the collection.

## Upscaler module (`runtime/upscale/`): optional vendor runtime DLLs

The upscaler module contains no vendor source code. It is compiled against the
vendors' public headers and loads the DLLs below at run time from the folder
`runtime_dlls` beside the executable. Every one of them is optional: when a
file is absent the corresponding option is not offered. The DLLs are shipped
unmodified, in object-code form, with the vendors' signatures intact; they are
**not** covered by this project's licence and none of them may be extracted and
redistributed on its own. Licence texts are shipped in `runtime_dlls/licenses/`
(staged by `tools/upscale/stage_dlls.py`). Versions, hashes and a summary of
each licence: `third_party/PINS_upscale.md`.

**NVIDIA Streamline SDK 2.14.16** (NVIDIA-RTX/Streamline, tag `v2.14.16`):
`sl.interposer.dll`, `sl.common.dll`, `sl.dlss.dll`, `sl.dlss_g.dll`,
`sl.reflex.dll`, `sl.pcl.dll`. MIT License, Copyright (c) 2023 NVIDIA
CORPORATION. All rights reserved. The Streamline headers
(`third_party/streamline/include/`) are used at build time under the same
licence. Permission notice: `runtime_dlls/licenses/streamline.license.txt`.

**NVIDIA DLSS and DLSS Frame Generation 310.9.16** (`nvngx_dlss.dll`,
`nvngx_dlssg.dll`): (c) NVIDIA Corporation. Provided under the NVIDIA RTX SDKs
License (v. March 14, 2024) and its RTX supplement
(`runtime_dlls/licenses/nvngx_dlss.license.txt`). Licensed for use on systems
with NVIDIA GPUs only. This software contains NVIDIA DLSS technology; NVIDIA,
the NVIDIA logo, DLSS and RTX are trademarks and/or registered trademarks of
NVIDIA Corporation in the U.S. and other countries. The licence requires the
NVIDIA marks on splash screens, in the about box and in the credits of an
application that incorporates DLSS, and notification of NVIDIA before a
commercial release.

**NVIDIA Reflex** (through `sl.reflex.dll` / `sl.pcl.dll`): (c) NVIDIA
Corporation, License Agreement for NVIDIA Software Development Kits with the
Reflex supplement (`runtime_dlls/licenses/reflex.license.txt`). Licensed for
systems with NVIDIA GPUs; the feature is to be labelled "NVIDIA Reflex" as the
Reflex UI guidelines require.

**AMD FidelityFX SDK 1.1.4, FSR 3.1.4** (GPUOpen-LibrariesAndSDKs/FidelityFX-SDK,
tag `v1.1.4`): `amd_fidelityfx_dx12.dll` (AMD-signed prebuilt), headers
`ffx-api/include/` at build time. MIT License, Copyright (C) 2024 Advanced
Micro Devices, Inc. Permission notice:
`runtime_dlls/licenses/fidelityfx.license.txt`.

**Intel XeSS SDK 3.0.2, XeSS-SR 2.0.2** (intel/xess, tag `v3.0.2`):
`libxess.dll`, headers `inc/xess/` at build time. Intel Simplified Software
License (Version October 2022), Intel(R) Xe Super Sampling (XeSS) SDK:
Copyright (C) 2025 Intel Corporation. Binary redistribution without
modification is permitted provided the copyright notice and the licence terms
accompany it (`runtime_dlls/licenses/xess.license.txt`); third-party components
inside the DLL are listed in `runtime_dlls/licenses/xess.third-party-programs.txt`.
No reverse engineering, decompilation or modification.

## libchdr (first-run import of the player's CHD, `runtime/import/`)

Source: https://github.com/rtissera/libchdr at commit `47d794151b2b64f6aba60304e6480f4f5a2bc24b`, unmodified,
in `third_party/libchdr` (pin and tree hash in `third_party/PINS.md`). Used to decompress the player's own
MAME hard-disk CHD once into the per-user data folder; no game data is shipped or downloaded.

- libchdr: BSD-3-Clause, Copyright Romain Tisserand (`third_party/libchdr/LICENSE.txt`).
- LZMA SDK 26.02 decoder (`deps/lzma-26.02`): public domain (Igor Pavlov; `deps/lzma-26.02/LICENSE`).
- miniz 3.1.2 (`deps/miniz-3.1.2`): released into the public domain ("unlicense" statement at the end of `miniz.h`; Rich Geldreich).
  Its raw-deflate decoder also reads the player's ROM set ZIP during the import.
- zstd 1.5.7 single-file decoder (`deps/zstd-1.5.7`): BSD-3-Clause or GPLv2, used under BSD-3-Clause (Meta Platforms).
- dr_flac (`include/dr_libs/dr_flac.h`): public domain or MIT No Attribution (David Reid).

## Enhanced movies (`runtime/import/movie_*`, `runtime/ui/movie_overlay.*`)

The Enhanced movies are made on the player's PC from the player's own disk image during the first-run import;
no game data and no upscaled frames are shipped.

- Real-ESRGAN network weights (`third_party/realesrgan/realesr-general-x4v3-dni015.gdlsr`, shipped next to the
  program): derived from the Real-ESRGAN v0.2.5.0 release files `realesr-general-x4v3.pth` and
  `realesr-general-wdn-x4v3.pth` (https://github.com/xinntao/Real-ESRGAN, tag `v0.2.5.0` = `685d429c81888252bdb10f56c7754baededc3823`)
  by the denoise blend 0.15 x general + 0.85 x wdn (`tools/movies/export_weights.py`, pinned in `third_party/PINS.md`).
  BSD-3-Clause, Copyright (c) 2021, Xintao Wang (`third_party/realesrgan/LICENSE`). The network architecture
  (SRVGGNetCompact) is re-implemented here as Direct3D 12 compute shaders (`runtime/import/movie_sr.cpp`).
- libwebp 1.6.0 (`third_party/libwebp`, unmodified; https://chromium.googlesource.com/webm/libwebp tag `v1.6.0`):
  BSD-3-Clause, Copyright (c) 2010, Google Inc. (`third_party/libwebp/COPYING`), with Google's additional
  patent grant (`third_party/libwebp/PATENTS`). Encodes and decodes the per-movie WebP packs.
- libopus 1.4 (`third_party/opus`, unmodified sources; https://downloads.xiph.org/releases/opus/opus-1.4.tar.gz):
  BSD-3-Clause, Copyright 2001-2023 Xiph.Org, Skype Limited, Octasic, Jean-Marc Valin, Timothy B. Terriberry,
  CSIRO, Gregory Maxwell, Mark Borgerding, Erik de Castro Lopo (`third_party/opus/COPYING`, which also states the
  Opus patent licences). Decodes the HD sound pack (version 3 clips and streamed ambience beds).

## Epic Online Services

This application integrates the Epic Online Services (EOS) SDK for Internet
lobbies and peer-to-peer transport. EOS SDK and its Windows and Linux shipping runtimes
are copyright Epic Games, Inc. and provided under the Epic Online Services
Developer Agreement. Epic Online Services is not the game's publisher.

The unmodified Windows x64 `EOSSDK-Win64-Shipping.dll` and Linux x64
`libEOSSDK-Linux-Shipping.so` are staged from the project's EOS SDK 1.19.2.1
installation. Exact versions and SHA-256 values are recorded in `third_party/eos_runtime.json`; packaging rejects a different binary.
Product/deployment client configuration is local to the player and is never
included in this package.

Official SDK and terms: https://onlineservices.epicgames.com/en-US/sdk
Windows integration: https://dev.epicgames.com/docs/epic-online-services/platforms/windows

## Material-map pack (`materials/`)

`materials/materials.gdlmat` and `materials.json` are generated by `tools/materials/` (this project's own code, deterministic,
no third-party model or network) from the game's decoded textures. They hold only derived normal, roughness/metal and
height/emissive maps keyed by texture hash, never the textures themselves. The pack is optional; the game runs without it.

## LZMA SDK 26.02 (full Windows package launcher, `third_party/lzma_sdk/`)

Unmodified C 7z/LZMA/LZMA2/BCJ2/Bra/Delta decoder sources from Igor Pavlov's official LZMA SDK 26.02
(`https://www.7-zip.org/a/lzma2602.7z`, pinned in `third_party/PINS.md`). Placed in the public domain by Igor Pavlov
(`third_party/lzma_sdk/LICENSE.txt`). Compiled into the full Windows ZIP launcher (`tools/package/full_windows/pack.py`)
so offline extraction works on Windows 10 and 11 without relying on Windows `tar.exe`.

## bc7enc and rgbcx (full Windows package launcher, `third_party/bc7enc/`)

BC7 and BC4/BC5 block encoders by Richard Geldreich, Jr. from https://github.com/richgel999/bc7enc_rdo (MIT,
`third_party/bc7enc/LICENSE`), unchanged. The launcher rebuilds the hero and effect textures with them on first start, from
pictures it decodes with dav1d (BSD-2-Clause, `third_party/dav1d/COPYING`).
