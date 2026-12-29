**[Visit the Gauntlet Dark Legacy game page](https://meathax.github.io/index.html)**

# Gauntlet: Dark Legacy Remaster

> [Visit my Patreon](https://www.patreon.com/cw/Meathax) for updates on my projects! Your support keeps these ports coming!
>
> [Join the Sloppy Goblins](https://discord.gg/9bxMVCFQgG) discord for updates and news!

[![Get it on RecompLauncher](docs/screenshots/readme/recomplauncher-badge.svg)](https://recomplauncher.com/game/gauntletdarkleg)

Play the arcade version of **Gauntlet: Dark Legacy** natively on Windows, Linux, Steam Deck and macOS. Recruit AI companions, team up with friends, or explore the realms solo. On Windows, switch between the overhead camera and a first-person view through your hero’s eyes.

**[Download v3.0](https://github.com/meathax/gauntletdarkleg/releases/tag/v3.0)** · [What’s new](#whats-new-in-v30) · [Installation and saves](#play)

![Gauntlet: Dark Legacy Arcade Enhanced title screen with Multiplayer, Hall of Heroes and Achievements](docs/screenshots/readme/title-screen-menu.webp)

| | |
| --- | --- |
| ![Maximum lighting and atmosphere across Castle, Underworld, Dungeon, Barracks, Ice Domain and Town](docs/screenshots/showcase/GDL-Lighting-MaxSettings-4K.webp) | ![Path tracing off and on in the same frame: dungeon torchlight, barracks fire and cauldron, underworld lava](docs/screenshots/readme/path-tracing-before-after.webp) |
| ![Widescreen gameplay on Mountain Peak with snow, combat gore and HD HUD](docs/screenshots/readme/mountain-peak-gore.webp) | ![Upscaled HD cinematic cutscene of an orc emerging from a generator](docs/screenshots/readme/hd-cinematic-orc.webp) |
| ![HD character select artwork for all eight heroes: Warrior, Valkyrie, Wizard, Archer, Dwarf, Knight, Jester and Sorceress](docs/screenshots/readme/heroes-character-select.webp) | ![Redrawn HD Mountain realm map screen with HD HUD](docs/screenshots/readme/mountain-realm-map-hd.webp) |

![Redrawn HD HUD player panels for Warrior, Falconess, Sorceress and Valkyrie](docs/screenshots/readme/hd-hud-player-panels.webp)

> [!IMPORTANT]
> Bring your own **Gauntlet Dark Legacy DL 2.52 arcade data**: the hard disk (`gauntdl.chd`, or a raw `gauntdl.img` dump) and the matching MAME ROM set `gauntdl.zip`. No original game data is included with this release — no disk image, ROMs, game art or audio — so you must provide your own legally obtained copy. First-run setup builds everything that needs it from your files.

## What's new in v3.0

- **All 64 heroes rebuilt (Windows).** Every class and alter ego has a new detailed body and outfit in all four player colours, with cloth, capes and hair that move, better grips and hand poses, and new animation. **Options → Character models & textures** switches between **Default** (arcade originals) and **New**.
- **New first-person arms, weapons and moves (Windows)** for all 16 classes, with a wider default view.
- **3D character select (Windows).** Live 3D heroes stand on the select stage, and the HD portraits are now rendered from the new models.
- **Bestiary.** Recruit 71 monster forms as AI companions in offline play, including demons, golems, gargoyles, hell priests and Death. Each has its own weapon, Turbo and fighting style.
- **Smarter companions.** They keep out of your way and your view, get off traps and out of corners, and hold together better in a fight.
- **Gore, explosions and mist (Windows).** Sculpted gore with flowing blood, filmed fire and smoke, wounds where the blow landed, reworked ground mist and Living Fog.
- **Remastered original sound.** The arcade music, effects and voices are remastered live from your own disk, and the in-game music slider works after a fast boot.
- **Online play on Linux.** Linux players can use online lobbies with other Linux players on the same version.
- **Faster.** Quicker first import, near-instant Exit to Menu, a shorter wait for character select and a faster software renderer.

### Fast loading & controller defaults

**Fast loading** keeps the route map at normal speed and lets the announcer finish speaking before skipping the level intro movie and speeding up the rest of the load. **Y** buys health by default, the **left stick** moves, and the **D-pad** navigates menus.

### First person on Windows

With the scene renderer active, press **D-pad Up** on your controller during play to switch views. Look around with the **right stick** and watch your hero’s own animated arms and equipment as you fight. Press **D-pad Up** again to return to the overhead camera.

Play solo, in split screen or online. **Each player with their own camera can choose independently**, including local guests in an online party. One player can aim from first person while another keeps an overhead view of the fight. For multiple players on one PC, choose split screen to give everyone their own camera.

| First-person action | Xbox controller |
| --- | --- |
| Move / look around | Left stick / right stick |
| Switch view | **D-pad Up** |
| Attack / Turbo / Magic | **RT** / **LT** / **B** |
| Send companions / recall them (offline) | **A** / **X** |
| Buy health | **Y** by default |

Open **Options** with **F1** or by pressing both sticks together. Under **First person**, adjust right-stick sensitivity, dead zone and field of view (70°–115° at 16:9). Your overhead view keeps its own field of view.

### AI companions that give you room

Recruit up to three teammates from the title or pause menu for offline solo or local co-op. In the overhead view, use **RT** to send them ahead or focus fire and **LT** to call them back. In first person, those orders move to **A** and **X**.

- **Moving together.** Companions ease off when they catch a teammate, give way in doorways and spread out again in open space. When a shortcut clips a corner, they try a closer step along the route you took.
- **Covering you.** If you’re knocked down, a companion can switch to the enemy attacking you. When another teammate already has that enemy covered, companions can split up to handle a second attacker. They still gang up on giants and lone threats.
- **Finding a way back.** A stuck companion checks for space to step out and tries another route. Even small steps toward you count as progress. If you double back and meet up during the recall wind-up, the teleport cancels before the fade.
- **Rejoining the fight.** A stranded companion looks for a clear spot behind your shoulder, even if you’re firing backward as you run. They turn toward you on arrival and guard you briefly. The Windows scene renderer adds a softer glow and a smaller arrival pulse.

### Combat, heroes and sound

- Slide past enemies more smoothly in crowded fights. Heavy combat also produces fewer audio clicks and less clipping.
- On Windows, each of the 16 hero classes gets distinct magic sigils and refreshed effects for Turbo attacks, team combos, rage and power-ups.
- Enhanced heroes keep their models during play, with revised weapon grips, armor, hair and stances. The Dwarf’s beard now follows his moving armor. Level fly-ins ease into your chosen camera framing.
- The Windows launcher waits for temporary file locks and repairs interrupted extractions. A new **universal macOS app** runs on Apple Silicon and Intel Macs.

## Key features

- **Enhanced 3D character models (all 64 heroes & alter egos)** — completely rebuilt high-resolution 3D hero models with sculpted weapons, heraldic textures, articulated strides and casting poses, simulated cloth and hair physics, dynamic scene and combat lighting, player-coloured rim lighting, and true motion vectors. Switch between **Enhanced** and **Arcade** character models anytime in Options.
- **[AI companions](#ai-companions-that-give-you-room)** — choose from the heroes and 71 Bestiary monster forms, with class-specific tactics, smooth analog steering, hazard avoidance and boss targeting.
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

| Platform | How to start | Default standalone saves |
| --- | --- | --- |
| Windows x64 | Extract the ZIP to a writable folder and run `GauntletDL.exe`. Leave at least 5 GB free for the offline restore, plus space for your arcade data. | `%LOCALAPPDATA%\GauntletDL\saves` |
| Linux x64 / Steam Deck | Extract the tarball and run `./GauntletDL`, or mark the AppImage executable and run it directly. | `~/.local/share/GauntletDL/saves` |
| macOS · Apple Silicon and Intel | Extract the universal ZIP and open `GauntletDL.app`. The app is ad hoc signed and has not been notarized by Apple. | `~/Library/Application Support/GauntletDL/saves` |

Use Easy Setup in RecompLauncher, or select your `gauntdl.chd` or `gauntdl.img` and matching `gauntdl.zip` on first launch and choose **Accept & install**. For online play, everyone in the party should use the same game version.

Full controller support is built in. Windows requires Windows 10 or 11, a Direct3D 12 GPU and the Microsoft Visual C++ 2015–2022 x64 runtime. First person, D3D12 lighting and HD world and HUD textures require Windows.

Linux and macOS use the software arcade renderer with HD sound and 1080p cinematics. Steam Deck supports `1280 × 800`. The prebuilt Linux packages need no compiler, extra system packages or SteamOS filesystem unlock.

Free play is enabled by default. For independent local cameras on Windows, choose **Split Screen** before creating, loading or continuing a profile. Additional players press **Start** to join. **Escape** or an active player's **Start** pauses by default. Use **F1** or press both sticks together to open Options. **F8** shows what uses the GPU and processor, as bars, and **F10** the stock arcade picture.

**Portable mode:** put an empty `portable.txt` next to `GauntletDL.exe`. Saves and settings then live beside the exe. Don't use it under Program Files.

## Build from source

Configure `CMakeLists.txt` with CMake and Ninja using Clang and Python, point `GDL_GENERATED_DIR` at the recompiled game code, build `gdl_port`, then package it with `tools/package/make_package.py`. Pinned dependencies live in `third_party/`; the arcade inputs are your own.

## Credits and license

Gauntlet Dark Legacy is by Midway Games; the Gauntlet series began at Atari Games. This is an unofficial port built with AI-assisted coding, automated tests and MAME 0.289 as the behavior reference. Thanks to Mr-Wiseguy and contributors (**[N64Recomp](https://github.com/N64Recomp/N64Recomp)**), Aaron Giles (the **MAME ADSP-21xx** core used for DCS sound), the **[MAME](https://www.mamedev.org/)** team for the Voodoo, DCS/ADSP, I/O and disk device behaviour this port follows, **[SDL 3](https://libsdl.org/)**, **[Dear ImGui](https://github.com/ocornut/imgui)** (Omar Cornut), **[libchdr](https://github.com/rtissera/libchdr)**, **[libwebp](https://chromium.googlesource.com/webm/libwebp)**, recomp-common / wiiparty-recomp menu widgets, Alegreya (Juan Pablo del Peral) and Cinzel (Natanael Gama) fonts, **[slang-shaders](https://github.com/libretro/slang-shaders)** and **[librashader](https://github.com/SnowflakePowered/librashader)**. Upscaling and frame generation use NVIDIA Streamline (DLSS, DLAA, Reflex), AMD FidelityFX (FSR) and Intel XeSS. Online lobbies use Epic Online Services. HD texture models: TextureDAT2 by Philip Hofmann (CC BY 4.0), 4x-PBRify by Kim2091, Real-ESRGAN by Xintao Wang et al., Kandinsky ImageSR 2.0 by the Kandinsky team (Sber AI), Stable Diffusion XL by Stability AI, ControlNet-Tile SDXL by xinsir, sdxl-vae-fp16-fix by madebyollin and CLIP by OpenAI; full attributions in `hd_textures/ATTRIBUTION.md`.

No original game data is included with this release: no disk image, ROMs, game art or sound are distributed. You must provide your own legally obtained Gauntlet Dark Legacy arcade data to play it.

The original code, art and audio belong to their rights holders; this source grants no right to redistribute them. Third-party components keep their own licenses: [notices](THIRD_PARTY_NOTICES.md).

## My other PC Recompilation projects

- **[Smash T.V. Remaster](https://github.com/meathax/smashport)**
- **[Sin & Punishment Star Successor Remaster](https://github.com/meathax/sinandpun)**
- **[In the Hunt Remaster](https://github.com/meathax/inthehunt)**
