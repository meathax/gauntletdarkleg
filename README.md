# Gauntlet: Dark Legacy Arcade Enhanced

> [Visit my Patreon](https://www.patreon.com/cw/Meathax) for updates on my projects! Your support keeps these ports coming!
>
> [Join the Sloppy Goblins](https://discord.gg/aeMXqasU5) discord for updates and news!

[![Get it on RecompLauncher](docs/screenshots/readme/recomplauncher-badge.svg)](https://recomplauncher.com/)

An enhanced native PC port of Gauntlet: Dark Legacy arcade version: widescreen co-op, with online play, ray tracing, HD textures, an HD HUD and unlocked frame rates.

| | |
| --- | --- |
| ![HD character select artwork for all eight heroes: Warrior, Valkyrie, Wizard, Archer, Dwarf, Knight, Jester and Sorceress](docs/screenshots/readme/heroes-character-select.webp) | ![The HD HUD: original arcade art vs 4K HD HUD pack in gameplay](docs/screenshots/showcase/GDL-HD-HUD-4K.webp) |
| ![Path tracing off and on in the same frame: dungeon torchlight, barracks fire and cauldron, underworld lava](docs/screenshots/readme/path-tracing-before-after.webp) | ![Maximum lighting and atmosphere across Castle, Underworld, Dungeon, Barracks, Ice Domain and Town](docs/screenshots/showcase/GDL-Lighting-MaxSettings-4K.webp) |
| ![HD world and environment textures before and after across Castle, Mountain, Desert and Forest](docs/screenshots/showcase/GDL-HD-Environment-BeforeAfter-4K.webp) | ![Combat gore: dismemberment, gib bursts, blood pools and elemental shards](docs/screenshots/showcase/GDL-Gore-Collage-4K.webp) |
| ![HD hero textures before and after comparison](docs/screenshots/showcase/GDL-HD-Heroes-Textures-BeforeAfter-4K.webp) | ![HD enemy textures before and after comparison](docs/screenshots/showcase/GDL-HD-Enemies-Textures-BeforeAfter-4K.webp) |

> [!IMPORTANT]
> Bring your own **Gauntlet Dark Legacy DL 2.52 arcade data**: the hard disk (`gauntdl.chd`, or a raw `gauntdl.img` dump) and the matching MAME ROM set `gauntdl.zip`. No original game data is included with this release — no disk image, ROMs, game art or audio — so you must provide your own legally obtained copy. First-run setup builds everything that needs it from your files.

## Key features

- **Widescreen** - 16:9 and ultrawide supported.
- **High framerates** - real 60 FPS, or higher uncapped framerates with interpolation.
- **Controller support** - Xbox or PS5 button prompts.
- **Public multiplayer lobbies** - drop-in, drop-out public lobbies, or direct connection and LAN.
- **Path tracing** - ReSTIR light sampling with DLSS Ray Reconstruction.
- **Ray-traced lighting** - soft shadows, ambient occlusion, reflections and global illumination.
- **HD assets** - a complete HD texture overhaul built in, a complete HD HUD, and cinematics upscaled with SeedVR2.
- **3D models replace 2D items** - high-quality 3D models with special effects replace all of the 2D items in the game world.
- **Dynamic, interactive living fog** - volumetric fog that actually moves, shifts and interacts with the players, enemies and objects in the world.
- **Combat** - dismemberment, blood and gore; gibs and guts fly, with elemental death bursts and lasting impact decals.
- **Upscaling** - DLSS, FSR and XeSS upscaling, with frame generation, Ray Reconstruction and Reflex.
- **PBR materials** - surface relief, glowing materials, glass refraction, and separate shading for skin, metal and cloth.
- **Rebuilt water** - waves, reflections, refraction, foam and caustics, plus flowing rivers, glowing lava and glassy ice.
- **Sky and atmosphere** - a sun or moon per realm, volumetric clouds and living fog.
- **Auto exposure and lighting mood** - bloom, a filmic tone curve and genuinely dark dungeons.
- **GPU effects** - smoke and fire, special attacks with glow, heat haze and shockwaves.
- **And more** - many more features to discover!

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
