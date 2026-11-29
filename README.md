# Gauntlet Dark Legacy

**Version 1.1** adds an HD HUD drawn at full output resolution, 3D models for every pickup, a rebuilt multiplayer
lobby browser with Quick Play, and per-realm ambient effects. The Windows x64 package is the full Direct3D 12 player
with the HD world texture, HD HUD and 3D pickup packs. The SDL Linux player (tarball and AppImage) uses the
software arcade renderer and does not load the HD packs yet; the universal macOS app follows once it has been tested on Mac hardware.


Take up to four heroes through Midway’s arcade adventure on PC. Play in the original 4:3 view or open up the camera for widescreen co-op. The native Windows port runs the statically recompiled arcade program at its original cadence and renders the action with Direct3D 12.

<p align="center"><img src="docs/screenshots/readme/hero-province-lich-boss.webp" alt="Three Warriors and a Dwarf fighting the Lich boss in the Province graveyard arena, with the HD HUD and HD world textures" width="960"></p>

| Sky realm | Forest realm | Province fields |
| --- | --- | --- |
| ![Three Valkyries and a Knight on a ship's deck over the water in the Sky realm](docs/screenshots/readme/sky-spire-four-heroes.webp) | ![Three Sorceresses and a Wizard fighting lizard warriors on a forest cliff](docs/screenshots/readme/forest-spider-camp.webp) | ![Four heroes fighting trident-wielding enemies among willow trees](docs/screenshots/readme/province-fields-battle.webp) |

| Ice realm | 3D pickups | Multiplayer lobbies |
| --- | --- | --- |
| ![Four heroes crossing the ice floes of the Yeti's cavern](docs/screenshots/readme/ice-yeti-floes.webp) | ![The Sorceress surrounded by 3D pickups: key, potion, apples, gold, ham and pineapple](docs/screenshots/readme/pickups-3d-castle-courtyard.webp) | ![The multiplayer screen with Quick Play, Host a lobby and the public lobby list](docs/screenshots/readme/multiplayer-lobby-browser.webp) |

Screenshots are 16:9 renders of recorded four-player gameplay with the High preset: ray-traced lighting and global illumination, PBR materials, HD world textures, the HD HUD at output resolution and 3D pickups. The pickup scene was staged with the auto-player; the lobby list shows sample lobbies. [Earlier screenshots](docs/screenshots/readme/hero-dragon-boss.webp): [four-player arena](docs/screenshots/readme/four-player-arena.webp), [throne room](docs/screenshots/readme/hell-throne.webp), [desert arena](docs/screenshots/readme/desert-genie.webp), [ice docks](docs/screenshots/readme/ice-docks.webp), [dream realm](docs/screenshots/readme/dream-realm.webp), [temple](docs/screenshots/readme/temple-library.webp).

### HD HUD

The HUD, hint banners and on-screen text are drawn at your display's resolution, and the HD HUD pack replaces the arcade's lettering, portraits and panels with sharp versions (155 images, 4x and 8x). Same frame, arcade HUD art (left) and HD HUD (right), with 1:1 and 2x crops. It is on by default with **HUD: High resolution**; **Original arcade pixels** keeps the arcade HUD.

![The same frame with the arcade HUD art and with the HD HUD pack, with 1:1 and 2x crops of the HUD](docs/screenshots/hd-hud/hd-hud-comparison-sky-spire.webp)

| Hardware ray-traced global illumination | Material remaster |
| --- | --- |
| ![Same bridge scene with RTGI off and on High](docs/screenshots/rtgi/sky-bridge.webp) | ![Original and remastered wood, metal and stone in two matched scenes](docs/screenshots/material-remaster/comparison.webp) |

The comparisons show development builds. The three-tier RTGI control and material remaster are previews of the local development version. [Second RTGI comparison](docs/screenshots/rtgi/sky-battle.webp)

### HD world textures

Every terrain, building and object texture in the game (2,660 unique images across all 64 levels and their item sets) has an enhanced 4x version in the package. Matched frames from recorded gameplay, identical settings, HD textures off (left) and on (right); the bottom row zooms in on the area that changed most. The HUD, players and enemies keep the original art.

![Castle wall: arcade texture against the HD texture](docs/screenshots/hd-textures/mountain-ground.webp)

![Forest bridge: arcade planks and ground against the HD textures](docs/screenshots/hd-textures/forest-bridge.webp)

## What the PC port adds

- **Widescreen and high refresh rates.** Choose 4:3, 16:9, 21:9, 32:9 or a custom aspect ratio. Set a frame cap or use uncapped output, interpolation, VSync and variable refresh. Position the HUD at the center or the screen edges.
- **Four-player co-op and online play.** Assign and remap each controller, adjust analog sensitivity and vibration, or enable hold-to-repeat Fight. The multiplayer screen has Online and Local network tabs, Quick Play, a searchable list of public lobbies with open slots and games in progress, a four-slot party view with ping, and join by IP address; friends can drop into a running game. Internet lobbies need a configured Epic Online Services client.
- **HD HUD.** The HUD, hint banners and text are drawn at output resolution in every aspect ratio and with every upscaler, and the HD HUD pack replaces the arcade lettering, portraits and panels (**Graphics > Surfaces > HD HUD textures**).
- **3D pickups.** Keys, potions, food, gold, the hourglass and the hammer are real 3D models that lean toward the camera and rock gently, instead of flat cards. On in every enhanced preset; switch under **Graphics > Surfaces > 3D pickups**.
- **HD world textures.** Terrain, buildings and objects such as chests, doors and stone use 4x enhanced textures that keep each level's colours and tile seamlessly. The 157 MB pack is on by default and has its own switch under **Graphics > Surfaces > HD world textures**. Players, enemies, effects and the HUD are left as they were.
- **Lighting and materials.** Direct ray tracing adds shadows, ambient occlusion and reflections on DXR 1.1 hardware. Independent RTGI adds bounced color. Its preview offers Low, Medium and High, with a second bounce on High. The optional material remaster reconstructs relief and roughness from the arcade textures. Water, glass and environment lighting have separate controls.
- **Combat and atmosphere.** Generators charge up before they summon and monsters materialise, each realm has its own drifting ambient motes, and elemental hit reactions, enemy death effects, blood and ichor, persistent battle marks, ground mist and airborne particles give fights a different look in each realm. Another option adds depth of field to cinematic scenes.
- **Anti-aliasing and upscaling.** Choose MSAA up to 8×, NVIDIA DLAA or DLSS, AMD FSR or Intel XeSS. Compatible systems can also use DLSS or FSR frame generation and NVIDIA Reflex.
- **Display and arcade presentation.** Choose fullscreen or windowed play, HDR, integer scaling, anisotropic filtering up to 16×, geometry detail, HUD filtering and CRT presets. The Arcade Original preset keeps the classic presentation.
- **PC menus and saves.** Import game data on first launch, set up controllers from the couch, and keep characters, high scores and operator settings between sessions. [Front end](docs/screenshots/readme/title-menu.webp) · [Settings screen](docs/screenshots/readme/settings-menu.webp)

## Play

On 64-bit Windows 10 or 11 with a Direct3D 12-capable GPU, extract the Windows ZIP from the [latest release](https://github.com/meathax/gauntletdarkleg/releases/latest) and run `GauntletDL.exe` (it needs the Microsoft Visual C++ 2015–2022 x64 runtime, which most PCs already have). On Linux x64 use the tarball or the AppImage. Each package can also be installed through RecompLauncher or Quiver. In first-run setup, select your legally obtained `gauntdl.chd` or raw `gauntdl.img` and the matching `gauntdl.zip`, then choose **Accept & install**.

Press **5** to insert a coin and **Enter** to start. Move with **WASD**, fight with **J**, use magic with **K**, and trigger Turbo with **L**. On a controller, use **Back/View** for a coin and **Start** to join. Open Options with **F1** or **L3 + R3**. Character saves live in `%LOCALAPPDATA%\GauntletDL\saves`.

## Decompilation progress

![Decompilation progress](docs/progress.svg)

Each square is one function of the original MIPS game code, grouped by subsystem. A function is green once `tools/decomp_verify` has shown its readable C ([src/](src/README.md)) equal to the original. The shade is its grade in `docs/symbols/decompiled.csv`: A full coverage, B fewer captured-state cases, C passes with a coverage waiver. The count includes 94 functions Ghidra did not find (`docs/symbols/extra_functions.tsv`) on top of its 3,109. Regenerate the image with `python tools/progress_grid.py`.

## Build from source

The Windows build uses Clang, CMake, Ninja, Python, the pinned dependencies in `third_party/` and your own arcade inputs. Configure with CMake and Ninja (`CMakeLists.txt`), pointing `GDL_GENERATED_DIR` at the recompiled game code, build `gdl_port`, then package it with `tools/package/make_package.py`. The `ready/` folder holds the current Windows release package.

## Credits

- **Gauntlet Dark Legacy** was made by Midway Games and belongs to its rights holders; the Gauntlet series began at Atari Games. The original game data is never included here.
- **The PC port, widescreen/co-op/lighting features and the HD world texture pack:** meathax.
- **[N64Recomp](https://github.com/N64Recomp/N64Recomp)** by Mr-Wiseguy and contributors turns the arcade program into portable C.
- **[MAME](https://www.mamedev.org/)** and its contributors for the documented Voodoo, DCS/ADSP, I/O and disk device behaviour this port follows.
- **[SDL 3](https://libsdl.org/)**, **[Dear ImGui](https://github.com/ocornut/imgui)** (Omar Cornut), **[libchdr](https://github.com/rtissera/libchdr)** and **[libwebp](https://chromium.googlesource.com/webm/libwebp)**; PC menu widgets from recomp-common / wiiparty-recomp; Alegreya (Juan Pablo del Peral) and Cinzel (Natanael Gama) fonts.
- **CRT and post-processing:** [slang-shaders](https://github.com/libretro/slang-shaders) presets and [librashader](https://github.com/SnowflakePowered/librashader).
- **Upscaling and frame generation:** NVIDIA Streamline (DLSS, DLAA, Reflex), AMD FidelityFX (FSR) and Intel XeSS, each under its own licence in the package. Online play uses Epic Online Services.
- **HD texture pack models:** TextureDAT2 by Philip Hofmann (CC BY 4.0), Real-ESRGAN by Xintao Wang et al., Stable Diffusion XL by Stability AI, ControlNet-Tile SDXL by xinsir, sdxl-vae-fp16-fix by madebyollin and CLIP by OpenAI. Full attributions are in `hd_textures/ATTRIBUTION.md`.

Licences and notices for everything above: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Gauntlet Dark Legacy belongs to its respective rights holders. This unofficial project distributes the port and its dependencies. Players supply the original arcade game data. [Third-party notices and credits](THIRD_PARTY_NOTICES.md)
