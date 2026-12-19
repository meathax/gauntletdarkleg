**[Visit the Gauntlet Dark Legacy game page](https://meathax.github.io/index.html)**

# Gauntlet: Dark Legacy - Enhanced, Native PC Recompilation

> [Visit my Patreon](https://www.patreon.com/cw/Meathax) for updates on my projects! Your support keeps these ports coming!
>
> [Join the Sloppy Goblins](https://discord.gg/aeMXqasU5) discord for updates and news!

[![Get it on RecompLauncher](docs/screenshots/readme/recomplauncher-badge.svg)](https://recomplauncher.com/game/gauntletdarkleg)

An enhanced native PC port of Gauntlet: Dark Legacy arcade version: sculpted 3D hero models for all 64 heroes and alter egos, AI companions, widescreen co-op with split-screen and online play, ray tracing and path tracing, planar water reflections, HD textures, an HD HUD, and unlocked frame rates.

![Gauntlet: Dark Legacy Arcade Enhanced title screen with Multiplayer, Hall of Heroes and Achievements](docs/screenshots/readme/title-screen-menu.webp)

| | |
| --- | --- |
| ![Maximum lighting and atmosphere across Castle, Underworld, Dungeon, Barracks, Ice Domain and Town](docs/screenshots/showcase/GDL-Lighting-MaxSettings-4K.webp) | ![Path tracing off and on in the same frame: dungeon torchlight, barracks fire and cauldron, underworld lava](docs/screenshots/readme/path-tracing-before-after.webp) |
| ![Widescreen gameplay on Mountain Peak with snow, combat gore and HD HUD](docs/screenshots/readme/mountain-peak-gore.webp) | ![Upscaled HD cinematic cutscene of an orc emerging from a generator](docs/screenshots/readme/hd-cinematic-orc.webp) |
| ![HD character select artwork for all eight heroes: Warrior, Valkyrie, Wizard, Archer, Dwarf, Knight, Jester and Sorceress](docs/screenshots/readme/heroes-character-select.webp) | ![Redrawn HD Mountain realm map screen with HD HUD](docs/screenshots/readme/mountain-realm-map-hd.webp) |

![Redrawn HD HUD player panels for Warrior, Falconess, Sorceress and Valkyrie](docs/screenshots/readme/hd-hud-player-panels.webp)

> [!IMPORTANT]
> Bring your own **Gauntlet Dark Legacy DL 2.52 arcade data**: the hard disk (`gauntdl.chd`, or a raw `gauntdl.img` dump) and the matching MAME ROM set `gauntdl.zip`. No original game data is included with this release — no disk image, ROMs, game art or audio — so you must provide your own legally obtained copy. First-run setup builds everything that needs it from your files.

## Key features

- **Enhanced 3D character models (all 64 heroes & alter egos)** — completely rebuilt high-resolution 3D hero models with sculpted weapons, heraldic textures, articulated strides and casting poses, simulated cloth and hair physics, dynamic scene and combat lighting, player-coloured rim lighting, and true motion vectors. Switch between **Enhanced** and **Arcade** character models anytime in Options.
- **AI Companions** — recruit up to three AI teammates from the title or pause menus (choose from all 42 heroes) in solo, local co-op, and split-screen play. Direct companions on the fly with **RT** (focus fire / push ahead) and recall them with **LT**. Companions use class-specific combat tactics, 360-degree smooth analog steering, wall-clearance pathfinding, hazard avoidance, boss targeting, and group-minded decision making.
- **Widescreen and ultrawide support**
- **Fully uncapped frame rates** — arcade 30 Hz game logic paired with smooth interpolated display rates (**Original 30 FPS**, **60–360 FPS**, or **Uncapped**), plus Steam Deck and Steam Machine presets.
- **Next-generation path-traced lighting** — ray-traced shadows, checkerboard direct RT lighting above 1440p, DLSS, DLAA, FSR, XeSS, and frame generation. Quality presets from Low to Ultra (path tracing), picked for your PC on first start; Arcade restores the original picture.
- **Planar water reflections & high-quality hazards** — real-time planar scene reflections blended with waves and ray hits, alongside rebuilt water, flowing ice rivers, burning lava lakes, and misty green swamps.
- **Insane gore** — enemies burst apart as actual character models separate their body parts and spurt blood and gore as they bounce on the ground leaving gore trails, with per-enemy destruction profiles and boss finales (including Carnage mode). Every enemy has its own unique gore and death — e.g., an ice enemy shatters into icy chunks with a white cloud of ice mist instead of blood, a toxic enemy bursts with green blood and chunks, and more.
- **Split-screen co-op (beta)** — up to four players on one PC (Windows), picked from **Play (Splitscreen Beta)** on the title screen. Every player gets their own camera, so heroes are no longer tied to one shared screen: **players can wander off on their own**, explore different parts of a level and meet up again later. Each pane has its own slim HUD, sound and pause options, players can drop in and out, and defeated players keep their pane until they continue. Two players can play side by side or stacked; three or four share a full-window widescreen grid. Ray tracing, path tracing and the upscalers work in every pane.
- **Multiplayer** — drop-in, drop-out play for up to four players with public online lobbies, LAN, and direct connection (LAN or port-forwarded). **Every player has their own camera** online too, so the party can split up and explore separately, just like in split screen. A PC with one player gets the full picture with that player's own HUD choice. **Controllers 2–4 can join a running party as local guests** on the same PC, which then splits its screen with the split-screen HUD, and guests drop out from their pause menu. Your saved hero joins the party, the party menus work as in single player, and every PC runs one rule set with an in-session out-of-sync check.
- **Complete texture & PBR overhaul** — every texture in the game redrawn/upscaled with attention to the game's aesthetic, detailed materials, and PBR.
- **Redrawn HD HUD & character portraits** — every HUD element redrawn with high-quality, true-to-aesthetic artwork, including new high-quality large character portraits for all characters and secret characters.
- **3D models replacing 2D artwork** — high-quality 3D models replace much of the low-resolution 2D artwork, with all pickups, power-ups, food, keys, and more replaced by real 3D models with special effects.
- **HD world objects** — barrels, treasure chests, gates, switches, exit portals and monster generators keep their original arcade models with new detailed HD textures (Kandinsky ImageSR 2.0, upscaled from the arcade art).
- **True living fog** — volumetric fog fills the scene with fantasy ambience, moving, breathing, and interacting with objects.
- **Total sound overhaul** — hundreds of new sounds fill the game with ambience, including crunchy, chunky arcade sounds for enemy hits, kills, and gibs; actions with no sounds before get high-quality audio, every enemy has their own unique new sounds, and every realm gets its own ambient soundscape.
- **Weather** — subtle rain, snow, and sheltered realm storm effects tuned for level visibility.
- **Minimal HUD option** — slim per-player strips with painted gold, health, key, potion, runestone, quest and power-up icons instead of the full HUD plates; the same HUD is used in split screen.
- **Full controller vibration** — rumble for gameplay events, with per-group toggles.
- **Per-object motion blur**
- **Built-in performance overlay (F8)** — live GPU and CPU timing per render pass and thread group, frame-time bars, and bottleneck readout.
- **Achievements** — full achievement system with RecompLauncher achievement support.
- **Update check** — the title screen shows when a newer release is out and opens its release page.
- **Hall of Heroes** — tracks your progress.
- **And so much more!**

## Play

Get it from **[RecompLauncher](https://recomplauncher.com/game/gauntletdarkleg)** or **[Quiver Launcher](https://quiverlauncher.com)**, or from the [latest release](https://github.com/meathax/gauntletdarkleg/releases/latest).

Launcher catalogs and release pages can take time to sync, so check that you have the latest version — if a new release does not appear yet, refresh the launcher or check back shortly.

Windows x64 (Windows 10 or 11, Direct3D 12 GPU, Microsoft Visual C++ 2015–2022 x64 runtime): extract the release ZIP, then use Easy Setup in RecompLauncher or run `GauntletDL.exe`, select your `gauntdl.chd` or `gauntdl.img` and the matching `gauntdl.zip`, and choose **Accept & install**.

Linux x64 & Steam Deck: download the prebuilt `.tar.gz` or `.AppImage` from the [latest release](https://github.com/meathax/gauntletdarkleg/releases/latest) (or install via RecompLauncher / Quiver Launcher), extract it, and run `./GauntletDL` (or the `.AppImage`). **No compiler (`clang`), extra system packages, or SteamOS read-only filesystem unlock is needed.** Includes the software arcade renderer, full HD sound overhaul, 1080p HD cinematics, and Steam Deck `1280 x 800` support (Windows-only features such as D3D12 ray tracing and HD world/HUD texture packs are not yet on Linux).

Full controller support is built in. Saves live in `%LOCALAPPDATA%\GauntletDL\saves` on Windows and `~/.local/share/GauntletDL/saves` on Linux.

Free play is enabled by default. For independent local cameras on Windows, choose **Split Screen** before creating, loading or continuing a profile. Additional players press **Start** to join. **Escape** or an active player's **Start** pauses by default. Use **F1** or press both sticks together to open Options. **F8** shows what uses the GPU and processor, as bars, and **F10** the stock arcade picture.

**Portable mode:** put an empty `portable.txt` next to `GauntletDL.exe`. Saves and settings then live beside the exe. Don't use it under Program Files.

## Build from source

Configure `CMakeLists.txt` with CMake and Ninja using Clang and Python, point `GDL_GENERATED_DIR` at the recompiled game code, build `gdl_port`, then package it with `tools/package/make_package.py`. Pinned dependencies live in `third_party/`; the arcade inputs are your own.

## Credits and license

Gauntlet Dark Legacy is by Midway Games; the Gauntlet series began at Atari Games. This is an unofficial port built with AI-assisted coding, automated tests and MAME 0.289 as the behavior reference. Thanks to Mr-Wiseguy and contributors (**[N64Recomp](https://github.com/N64Recomp/N64Recomp)**), Aaron Giles (the **MAME ADSP-21xx** core used for DCS sound), the **[MAME](https://www.mamedev.org/)** team for the Voodoo, DCS/ADSP, I/O and disk device behaviour this port follows, **[SDL 3](https://libsdl.org/)**, **[Dear ImGui](https://github.com/ocornut/imgui)** (Omar Cornut), **[libchdr](https://github.com/rtissera/libchdr)**, **[libwebp](https://chromium.googlesource.com/webm/libwebp)**, recomp-common / wiiparty-recomp menu widgets, Alegreya (Juan Pablo del Peral) and Cinzel (Natanael Gama) fonts, **[slang-shaders](https://github.com/libretro/slang-shaders)** and **[librashader](https://github.com/SnowflakePowered/librashader)**. Upscaling and frame generation use NVIDIA Streamline (DLSS, DLAA, Reflex), AMD FidelityFX (FSR) and Intel XeSS. Online lobbies use Epic Online Services. HD texture models: TextureDAT2 by Philip Hofmann (CC BY 4.0), 4x-PBRify by Kim2091, Real-ESRGAN by Xintao Wang et al., Kandinsky ImageSR 2.0 by the Kandinsky team (Sber AI), Stable Diffusion XL by Stability AI, ControlNet-Tile SDXL by xinsir, sdxl-vae-fp16-fix by madebyollin and CLIP by OpenAI; full attributions in `hd_textures/ATTRIBUTION.md`.

No original game data is included with this release: no disk image, ROMs, game art or sound are distributed. You must provide your own legally obtained Gauntlet Dark Legacy arcade data to play it.

The original code, art and audio belong to their rights holders; this source grants no right to redistribute them. Third-party components keep their own licenses: [notices](THIRD_PARTY_NOTICES.md).

## My other PC Recompilation projects

- **[Smash T.V. Enhanced PC Recompilation](https://github.com/meathax/smashport)**
- **[Sin & Punishment: Star Successor PC Recompiled](https://github.com/meathax/sinandpun)**
- **[In the Hunt Enhanced PC Recompilation](https://github.com/meathax/inthehunt)**
