# Gauntlet Dark Legacy Enhanced

[![Gauntlet Dark Legacy Enhanced video](https://img.youtube.com/vi/Yo5ApAVgavo/maxresdefault.jpg)](https://youtu.be/Yo5ApAVgavo)

> Visit [my Patreon](https://www.patreon.com/cw/Meathax) for development updates and previews of what's coming next! Your support keeps these ports coming!

[![Get it on RecompLauncher](docs/screenshots/readme/recomplauncher-badge.svg)](https://recomplauncher.com/)

An enhanced native PC port of the Gauntlet Dark Legacy arcade game: take up to four heroes through Midway's arcade adventure in the original 4:3 view or widescreen co-op, with online play, ray tracing, HD textures, an HD HUD and unlocked frame rates.

| | |
| --- | --- |
| ![Three Warriors and a Dwarf fighting the Lich boss in the Province graveyard arena](docs/screenshots/readme/hero-province-lich-boss.webp) | ![Four heroes facing the dragon boss](docs/screenshots/readme/hero-dragon-boss.webp) |
| ![Three Valkyries and a Knight on a ship's deck over the water in the Sky realm](docs/screenshots/readme/sky-spire-four-heroes.webp) | ![Three Sorceresses and a Wizard fighting lizard warriors on a forest cliff](docs/screenshots/readme/forest-spider-camp.webp) |
| ![Four heroes fighting trident-wielding enemies among willow trees](docs/screenshots/readme/province-fields-battle.webp) | ![Four heroes crossing the ice floes of the Yeti's cavern](docs/screenshots/readme/ice-yeti-floes.webp) |
| ![The Sorceress surrounded by 3D pickups: key, potion, apples, gold, ham and pineapple](docs/screenshots/readme/pickups-3d-castle-courtyard.webp) | ![Four heroes in the throne room of the underworld](docs/screenshots/readme/hell-throne.webp) |
| ![Desert arena fight against the genie](docs/screenshots/readme/desert-genie.webp) | ![The dream realm](docs/screenshots/readme/dream-realm.webp) |
| ![Forest bridge: arcade planks and ground against the HD world textures](docs/screenshots/hd-textures/forest-bridge.webp) | ![The same bridge scene with ray-traced global illumination off and on High](docs/screenshots/rtgi/sky-bridge.webp) |
| ![Arcade HUD art against the HD HUD pack in the same frame](docs/screenshots/hd-hud/hd-hud-comparison-sky-spire.webp) | ![Original and remastered wood, metal and stone in two matched scenes](docs/screenshots/material-remaster/comparison.webp) |

> [!IMPORTANT]
> Bring your own **Gauntlet Dark Legacy DL 2.52 arcade data**: the hard disk (`gauntdl.chd`, or a raw `gauntdl.img` dump) and the matching MAME ROM set `gauntdl.zip`. No original game data is included with this release — no disk image, ROMs, game art or audio — so you must provide your own legally obtained copy. First-run setup builds everything that needs it from your files.

## Key features

- **Widescreen and high refresh rates** - 4:3, 16:9, 21:9, 32:9 or a custom aspect, with the camera opened up for widescreen co-op. Frame cap or uncapped output, interpolation, VSync and variable refresh.
- **Four-player co-op and online play** - Online and Local network tabs, Quick Play, a searchable list of public lobbies, join by IP, and friends can drop into a running game. Per-controller remapping, analog sensitivity and vibration.
- **HD world textures** - every terrain, building and object texture, spawners, barrels and chests included, has a 4x enhanced version that keeps each level's colours, grain and seamless tiling.
- **HD HUD** - the HUD, hint banners and text are drawn at your display's resolution, with sharp lettering, portraits and panels (155 images, 4x and 8x).
- **3D pickups and boss keys** - keys, potions, food, gold, the hourglass and the hammer are real 3D models, and the realm boss keys turn on the stage-select rune wheel.
- **Ray tracing and lighting** - optional DXR shadows, ambient occlusion, reflections and global illumination, level light sources, a hero light and living flames, with Arcade, Moody and Dark lighting moods and auto exposure.
- **Material remaster** - relief and roughness rebuilt from the arcade textures, plus surface weathering, living fog and per-realm ambient effects.
- **Living world** - generators charge up before they summon, slimes crawl as translucent goo, and elemental hits, death effects, battle marks and mist give every realm its own look.
- **Gold economy** - enemy drops, level bounties, cheaper health and Hoard ranks with on-screen progress.
- **Secret characters** - the arcade's code characters for every player, with select-screen portraits, icons, a Cheats switch and online sync.
- **Dark-gothic PC menus** - one look for title, pause, options, achievements and multiplayer, sharp at 4K, with couch-friendly controller setup.
- **Upscaling and anti-aliasing** - MSAA up to 8x, NVIDIA DLAA/DLSS, AMD FSR or Intel XeSS, frame generation and NVIDIA Reflex on compatible systems.
- **Display options** - fullscreen or windowed, HDR, integer scaling, anisotropic filtering up to 16x and CRT presets. The Arcade Original preset keeps the classic presentation.
- **Native PC port, not an emulator** - the arcade's MIPS game program is statically recompiled to C with N64Recomp and runs natively on a PC runtime that replaces the arcade hardware: Direct3D 12 instead of the 3dfx graphics, native disk, I/O and input handling. Only the DCS sound DSP still runs as an adapted MAME ADSP-21xx core.

## Play

Get it from **[RecompLauncher](https://recomplauncher.com)** or **[Quiver Launcher](https://quiverlauncher.com)**, or from the [latest release](https://github.com/meathax/gauntletdarkleg/releases/latest).

Launcher catalogs and release pages can take time to sync, so check that you have the latest version — if a new release does not appear yet, refresh the launcher or check back shortly.

Windows x64 (Windows 10 or 11, Direct3D 12 GPU, Microsoft Visual C++ 2015–2022 x64 runtime): extract the release ZIP, then use Easy Setup in RecompLauncher or run `GauntletDL.exe`, select your `gauntdl.chd` or `gauntdl.img` and the matching `gauntdl.zip`, and choose **Accept & install**. Linux x64: use the tarball or the AppImage (software arcade renderer, no HD packs yet).

Press **5** to insert a coin and **Enter** to start. Move with **WASD**, fight with **J**, magic with **K** and Turbo with **L**. On a controller, **Back/View** inserts a coin and **Start** joins. Open Options with **F1** or **L3 + R3**. Saves live in `%LOCALAPPDATA%\GauntletDL\saves`.

**Portable mode:** put an empty `portable.txt` next to `GauntletDL.exe`. Saves and settings then live beside the exe. Don't use it under Program Files.

## Build from source

Configure `CMakeLists.txt` with CMake and Ninja using Clang and Python, point `GDL_GENERATED_DIR` at the recompiled game code, build `gdl_port`, then package it with `tools/package/make_package.py`. Pinned dependencies live in `third_party/`; the arcade inputs are your own.

## Credits and license

Gauntlet Dark Legacy is by Midway Games; the Gauntlet series began at Atari Games. This is an unofficial port built with AI-assisted coding, automated tests and MAME 0.289 as the behavior reference. Thanks to Mr-Wiseguy and contributors (**[N64Recomp](https://github.com/N64Recomp/N64Recomp)**), Aaron Giles (the **MAME ADSP-21xx** core used for DCS sound), the **[MAME](https://www.mamedev.org/)** team for the Voodoo, DCS/ADSP, I/O and disk device behaviour this port follows, **[SDL 3](https://libsdl.org/)**, **[Dear ImGui](https://github.com/ocornut/imgui)** (Omar Cornut), **[libchdr](https://github.com/rtissera/libchdr)**, **[libwebp](https://chromium.googlesource.com/webm/libwebp)**, recomp-common / wiiparty-recomp menu widgets, Alegreya (Juan Pablo del Peral) and Cinzel (Natanael Gama) fonts, **[slang-shaders](https://github.com/libretro/slang-shaders)** and **[librashader](https://github.com/SnowflakePowered/librashader)**. Upscaling and frame generation use NVIDIA Streamline (DLSS, DLAA, Reflex), AMD FidelityFX (FSR) and Intel XeSS. Online lobbies use Epic Online Services. HD texture models: TextureDAT2 by Philip Hofmann (CC BY 4.0), 4x-PBRify by Kim2091, Real-ESRGAN by Xintao Wang et al., Stable Diffusion XL by Stability AI, ControlNet-Tile SDXL by xinsir, sdxl-vae-fp16-fix by madebyollin and CLIP by OpenAI; full attributions in `hd_textures/ATTRIBUTION.md`.

No original game data is included with this release: no disk image, ROMs, game art or sound are distributed. You must provide your own legally obtained Gauntlet Dark Legacy arcade data to play it.

The original code, art and audio belong to their rights holders; this source grants no right to redistribute them. Third-party components keep their own licenses: [notices](THIRD_PARTY_NOTICES.md).
