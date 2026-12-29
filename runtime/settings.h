#ifndef GDL_SETTINGS_H
#define GDL_SETTINGS_H
#include "presentation_clock.h"
#include <array>
#include <string>
#include <cstdint>
#include <utility>
#include <vector>
namespace gdl {
class OutputPathGuard;
// Cabinet switches on the IOASIC SYSTEM port that are not player controls.
// Order of PcSettings::operator_keys / operator_pad; masks in gamepad_bindings.h.
// No cabinet volume buttons: play mode locks the game volume (src/os/eeprom.c, gdl_cabinet_volume_locked).
enum OperatorSwitch:unsigned { OperatorTest=0,OperatorService=1,OperatorTilt=2,OperatorSwitchCount=3 };
struct PcSettings {
    int width=1920,height=1080;
    std::string window_mode="windowed";
    std::string aspect_mode="original";
    std::string joystick_mode="8way"; // GDL's reference DIP default; 49way uses calibrated axes.
    bool vsync=true;
    unsigned render_cap=0; // Displayed frame rate (kRenderCaps): 0 uncapped, 30 the arcade's own (Original); never changes the game clock.
    // Optional host graphics. Original rendering is retained by the defaults.
    bool integer_scaling=false;
    std::string scaling_filter="linear";
    std::string anti_aliasing="off";
    unsigned anisotropy=1;
    // Source B owns enhanced texture filtering. Source A remains the original
    // arcade framebuffer for readbacks and fallback; filtering it again on the
    // simulation CPU cannot improve Source B's displayed textures.
    // Off Windows there is no Source B: the arcade renderer draws the picture, whatever scene_source says.
#ifdef _WIN32
    unsigned arcade_anisotropy() const { return scene_source ? 1u : anisotropy; }
#else
    unsigned arcade_anisotropy() const { return anisotropy; }
#endif
    unsigned render_workers=0; // 0 automatic; 1 serial; 2-8 bounded workers.
    unsigned fullscreen_refresh=0; // 0 selects the display's preferred refresh.
    float gamma=1.0f,sharpness=0.0f,scanline_strength=0.0f;
    bool show_performance=false,pause_unfocused=false;
    bool skip_boot=true; // skip intro pages unseen; fade into the first actual attract gameplay
    bool fast_loading=true; // between levels: keep the map at normal speed, skip the intro movie and accelerate loading (main.cpp host_poll), sound muted meanwhile; never changes gameplay
    // Controller Start opens the pause menu; A gives the arcade START only while the
    // player is not in play (docs/pc_front_end.md). Off: Start is the arcade START.
    bool start_opens_pause=true;
    bool update_check=true; // title screen: a small note when a newer release is published (runtime/update_check.h)
    float volume=1.0f;
    float audio_boost_db=9.0f; // host makeup gain with limiter (audio_output.h), 0..24 dB
    float audio_music_volume=100.0f;   // music stem level 0..100 %, gain (p/100)^2 (needs audio_music = enhanced)
    float menu_music_volume=80.0f;     // title/main menu music playlist 0..100 %, perceptual gain (p/100)^1.5
    float audio_ambience_volume=75.0f; // HD ambience (beds, living wind, and gothic spots) 0..100 %, gain (p/100)^1.45
    // Host-only audio enhancement (audio_enhance.h, docs/AUDIO_ENHANCEMENTS.md).
    // The defaults leave the host stream byte-identical to the unenhanced path.
    std::string audio_resampler="high_quality"; // standard|high_quality (default high_quality since 2026-11-24, docs/AUDIO_ENHANCEMENTS.md)
    std::string audio_dynamics="full";      // full|tv|night
    std::string audio_spatial="stereo";     // stereo|wide|headphones|surround_5_1|surround_7_1
    std::string audio_reverb="off";         // off|subtle|realm
    std::string audio_music="enhanced";     // original|enhanced: the music is run apart from the effects and restored (docs/audio/STEMS.md)
    std::string audio_voice="enhanced";     // original|enhanced: narrator and character voices are run apart and made clearer
    std::string attract_sound="off";        // off|on: off mutes the arcade attract audio and loops the castle theme over the title fly-overs
    std::string audio_effects="enhanced";   // original|enhanced: the board's own effects get body, their missing top octave and a little room (docs/audio/REMASTER.md)
    std::string audio_ducking="on";         // off|on: the music dips under the narrator (needs audio_voice = enhanced)
    std::string audio_sound_design="enhanced";  // original|enhanced: host sound engine with the gothic sound map (docs/audio/SOUND_ENGINE.md)
    std::string audio_kill_sound="on";          // off|on: subtle dark gothic kill confirmation & spawner destruction sounds
    float ui_scale=1.0f;

    // ---- Enhancement and GPU options. High-speed GPU gameplay is enabled by default,
    // while visual enhancements start at Off and can be switched via EnhancementPreset.
    std::string preset="custom";          // custom|off|low|medium|high|maximum|arcade_original|arcade_clean|enhanced|enhanced_crt
    std::string renderer="gpu_fast";      // software|gpu_exact|gpu_fast
    unsigned internal_scale=0;            // 1..8 multiples of 512x384; 0 matches the output height
    std::string pixel_stats="fast";       // fast|exact (GPU renderer statistics registers)
    std::string depth_buffer="auto";      // auto|16bit (GPU renderer above 1x)
    std::string aa_mode="off";            // off|msaa2|msaa4|msaa8|dlaa|dlss_*|fsr_*|xess_*
    std::string texture_filter="original";// original|bilinear|trilinear|anisotropic
    std::string dither="original";        // original|off (remove the 16-bit ordered dither)
    // Widescreen (2026-11-12): on, the 3D view of the scene source fills the display's width (aspect_ratio
    // picks the shape; 4:3 there means automatic) and the HUD / 2D layer stays as at 4:3;
    // off, the 3D view is 4:3 as on the arcade. A file without this key (earlier builds) reads aspect_ratio.
    bool widescreen=true;
    bool ambient_light=true;              // soft glow of the picture's edge colours in the black bars beside a 4:3 picture
    // ---- Accessibility (agent options_extras, 2026-11-26; runtime/colour_assist.h, docs/pc_settings_menu.md "Accessibility").
    std::string colour_assist="off";      // off|protanopia|deuteranopia|tritanopia: presenter colour transform of the final picture
    unsigned hud_opacity=100;             // 40..100 percent: the 2D layer (HUD) over the 3D scene in play; 2D screens stay opaque
    bool menu_high_contrast=false;        // brighter text and a darker backdrop in the options menu
    // Who chose the enhancement settings: default (never chosen: a first start runs the quality detection), detected
    // (the detection chose them), player (saved from the menu). A settings file without this key (written before it existed) is never
    // detected over: main.cpp checks the file's text.
    std::string quality_source="default";
    std::string aspect_ratio="auto";      // 4:3|16:10|16:9|21:9|32:9|auto|custom
    float custom_aspect=16.0f/9.0f;       // width/height when aspect_ratio=custom
    // The 2D layer (HUD, text, menus of the game). GOAL.md 8b, 2026-11-11:
    // original_pixels rasterises it at the arcade 512x384 grid and scales it
    // without the upscaler, MSAA or interpolation; high_res draws it at output
    // resolution. hud_scale: fit (non-integer, hud_filter) or integer.
    std::string hud_style="high_res";       // original_pixels|high_res|inline (inside the 3D picture)
    bool minimal_hud=false;                 // gameplay: the split-screen HUD strips (ui/split_hud.h) instead of the arcade plates
    std::string hud_scale="fit";          // fit|integer (a number from an older file reads as fit)
    std::string hud_filter="sharp";       // sharp (sharp bilinear)|nearest, for hud_scale=fit
    float safe_area=1.0f;                 // legacy setting retained for old files
    bool wide_activation=false;           // legacy setting (files from before wide_gameplay); not read
    bool wide_gameplay=true;              // widescreen: the game's 4:3 screen rules (enemy/generator activation, placed
                                          // creatures, player screen limits, camera fit) follow the wide view's aspect
    // Source B: the native scene renderer draws the 3D view on the GPU (docs/gpu_live.md).
    bool scene_source=true;
    bool interpolation=true;              // interpolate between logic frames (scene source)
    std::string interpolation_latency="automatic"; // automatic|smoothest (3 fields)
    std::string frame_generation="off";   // off|dlss_g|fsr_fg (vendor frame generation; an older file's "interpolation" sets interpolation=1)
    std::string dlss_preset="auto";       // auto (K for DLAA)|j|k|l|m
    bool low_latency=false;               // NVIDIA Reflex
    bool vrr=true;                        // VRR-aware pacing
    // CRT / post chain (docs/post_chain.md, "Presenter stage"): the look, its
    // source mode and the native tube options. An older file's none and
    // arcade_medium_res* load as off and arcade_cabinet.
    std::string crt_preset="off";         // off|clean|arcade_cabinet|consumer_tv|custom
    std::string crt_preset_path;          // a user .slangp when crt_preset=custom
    std::string crt_source="native";      // native (384-line grid)|high_res (384-line scan structure)|as_is
    float crt_curvature=0.0f;             // native tube curvature 0..1 (looks without a preset)
    float crt_corner_radius=0.0f;         // rounded corners, fraction of the picture height
    bool crt_bezel=false;                 // native plain bezel instead of black bars
    bool crt_preset_curvature=false;       // false switches a preset's own curvature off
    bool crt_hot_reload=false;            // developer: reload the preset when its files change
    float beam_gain=0.7f;                 // beam simulation "brightness vs clarity", 0.5..1
    bool beam_lcd_anti_retention=true;    // on for LCD, off for OLED
    std::string hdr_sdr_decode="gamma22"; // gamma22|srgb: how the SDR picture is linearised for HDR
    float brightness=0.0f;                // added, -1..1
    float contrast=1.0f;                  // around mid grey, 0..2
    // Preset parameter overrides, file lines "crt_param.<name>=<value>".
    std::vector<std::pair<std::string,float>> crt_params;
    bool beam_simulation=false;
    unsigned beam_rate=0;                 // Hz; 0 follows the display
    bool hdr=false;
    unsigned hdr_paper_white=200,hdr_peak=1000; // nits
    bool hardware_fog=false;              // signed fog fade as the chip documentation implies
    bool arcade_slowdown=true;            // keep the arcade's slowdown under load
    float saturation=1.0f;
    std::string ray_traced_lighting="off"; // off|low|medium|high|ultra
    std::string ray_traced_gi="off";       // off|low|medium|high
    // World geometry that takes part in the ray-traced lighting: off (what the game drew), nearby (the level
    // around the camera), full (the whole level). Inert while both ray-traced options are off (docs/NEXTGEN_OPTIONS_world.md).
    std::string rt_world_geometry="nearby"; // off|nearby|full
    std::string draw_distance="arcade";     // arcade|extended|max (docs/NEXTGEN_OPTIONS_drawdistance.md; scene renderer only)
    // Motion blur from the scene renderer's own object and camera motion, a step of the upscale stage
    // (docs/NEXTGEN_OPTIONS_motion.md). A taste option: no quality tier turns it on.
    std::string motion_blur="off";        // off|low|high
    // Ray-traced volumetric fog lit by the ray-traced lights. Four levels now; the former off|low|high files load unchanged
    // (an old "high" is the new strongest level).
    std::string volumetric_lighting="off"; // off|low|medium|high
    std::string god_rays="off";            // off|standard|high: shadowed volumetric sun & moon crepuscular light shafts
    // Path tracing: light sampled as area lights with a world-space radiance cache; supersedes the RTGI tier while on
    // (the direct tier still selects shadows and ambient occlusion). Needs ray tracing hardware.
    std::string path_tracing="off";        // off|low|medium|high|ultra (Unleashed pure-PBR path tracing)
    std::string rt_reflections="off";      // off|standard|high: dedicated GGX VNDF RT glossy reflections pass
    // Bounce lighting of the ray-traced global illumination and path tracing: quality trades the bounce ray budget and
    // cache update rate against GPU cost, depth is the number of indirect bounces carried by the path-tracing cache
    // (docs/raytracing.md). Inert without ray-traced GI, path tracing or a ray-traced scene.
    std::string bounce_quality="high";     // off|conservative|low|medium|high
    std::string bounce_depth="2";          // 1|2|3|4
    // Translucent objects (water, glass, fading and smoke cards) join the ray-traced shadows as partial occluders
    // instead of being ignored. Inert without ray-traced lighting.
    std::string translucent_shadows="off"; // off|low|high
    // De-lit albedo: with ray-traced lighting, GI or path tracing on, surfaces use their texture minus the painted light, and
    // light-mapped surfaces blend the traced light with their baked light (docs/NEXTGEN_OPTIONS_delit.md). Inert without ray tracing.
    std::string delit_albedo="auto";       // off|auto|strong
    // Contact shadows and contact occlusion around characters, props and the ground: ray traced with ray-traced lighting,
    // otherwise screen space (single-sample pictures only).
    std::string contact_shadows="off";     // off|low|high
    // Ray-traced shadows of the scene's lights (torches, spells, lava, effect lights): this many of the brightest lights at each
    // spot cast their own shadow every frame, the rest share one sampled shadow. One shadow ray per pixel each.
    std::string rt_shadow_lights="4";      // 1|2|3|4|6|8|12|16
    std::string scene_depth_of_field="off"; // off|cinematic
    std::string title_cinematic_camera="on"; // on|off: slow host-side camera drift, warm grade and soft background behind the title (scene renderer)
    std::string camera_smoothing="subtle";   // off|subtle|smooth: the displayed camera eases after the game's own (scene_render/player_camera.h)
    std::string camera_stick="on";           // on|off: right stick dollies in/out (constant FOV, kept) and slides sideways (returns)
    float camera_fov=100.0f;                 // 70..130 percent: displayed field of view (100 = centre / default game FOV)
    float first_person_fov=95.f, look_sensitivity=100.f, look_vertical_sensitivity=100.f, look_deadzone=12.f;
    std::string particle_quality="original"; // original|enhanced|ultra
    // GPU smoke and fire simulation, and projected persistent decals (RenderOptions::gpu_fx / decals).
    std::string gpu_fx="off";             // off|standard|high
    std::string decals="off";             // off|low|high
    // Special-attack effects (docs/EFFECTS_OVERHAUL_PLAN.md, RenderOptions::special_fx): renderer only, never game state.
    std::string special_fx="off";         // off|standard|high (enhancement tiers: Medium/High standard, Maximum high)
    // Marker written with every file since special_fx joined the enhancement tiers (2026-11-28): a file without it
    // was saved when the tiers left special_fx alone, so a tier that was complete then is completed on load.
    bool special_fx_tiered=true;
    std::string special_fx_flash="on";    // on|off: screen flash, camera kick and stop-time tint of heavy effects
    std::string special_fx_distortion="on"; // on|off: heat haze, shockwave rings and shimmer
    std::string reduced_motion="off";     // off|on: forces special_fx flash and distortion off
    bool material_remaster=false;
    std::string material_model="original"; // original|pbr
    std::string pbr_texture_detail="original"; // original|derived
    // Authored normal/roughness/metal/height/emissive maps from the optional materials pack
    // (docs/NEXTGEN_OPTIONS_materials.md). Inert unless the PBR material model is on.
    std::string material_maps="standard";  // off|standard|high
    // Parallax relief on stone, brick, tile and ground; water surface rebuild (docs/NEXTGEN_OPTIONS_surfaces.md).
    std::string parallax_relief="off";     // off|low|high
    std::string water_quality="off";       // off|standard|enhanced|ultra (needs a single-sample picture)
    std::string transparent_surfaces="original"; // original|enhanced
    std::string environment_lighting="off"; // off|low|high
    std::string sky_quality="off";         // off|enhanced|ultra (docs/NEXTGEN_OPTIONS_sky.md; scene renderer only)
    // Dark world (docs/DARK_WORLD_PLAN.md): lighting mood, traced specular, auto exposure, light sources.
    std::string lighting_mood="arcade";    // arcade|enhanced (docs/NEXTGEN_OPTIONS_relight.md)
    std::string rt_specular="off";         // off|on (needs ray-traced lighting)
    std::string auto_exposure="off";       // off|on (docs/NEXTGEN_OPTIONS_exposure.md)
    std::string baked_light_sources="off"; // off|on (docs/NEXTGEN_OPTIONS_lights.md; needs ray-traced lighting)
    std::string hero_light="off";          // off|soft|strong
    std::string character_lighting="on"; // off|on
    std::string living_flames="off";       // off|on
    std::string surface_weathering="off";  // off|low|high (docs/NEXTGEN_OPTIONS_weathering.md)
    std::string living_fog="off";          // off|standard|high (docs/NEXTGEN_OPTIONS_fog.md; with or without ray tracing)
    std::string dynamic_weather="off";     // off|standard|high: per-realm rain, blizzard, ash/embers, sandstorm, storm lightning
    std::string interactive_surfaces="off";// off|on: 2D sliding-grid water/puddle ripples & recessed snow/sand/mud boot trails
    std::string geometry_detail="original"; // original|smoothed|enhanced|ultra (GPU PN-triangle tessellation + high-budget displacement)
    // Fitted 3D hero character models (arcade = original meshes, animation and outfit textures; enhanced = fitted hero packs in heroes/).
    std::string character_models="enhanced"; // arcade|enhanced
    // Simulated capes, skirts, hair and beards on the enhanced heroes (off: they follow the body rigidly).
    std::string hero_physics="on";          // on|off
    // Per-texel skin / metal / cloth / hair / leather / gem shading of heroes, enemies and bosses (docs/NEXTGEN_OPTIONS_characters.md).
    std::string character_shading="off";   // off|enhanced|ultra
    // Keys, food and power-ups drawn as textured 3D models with PBR maps instead of the arcade's flat cards (docs/NEXTGEN_OPTIONS_props.md).
    std::string pickup_models="off";       // off|on
    std::string color_grading="off";       // off|subtle|gothic: per-realm SDR cinematic split-toning & contrast (3D gameplay only)
    std::string select_3d_models="off";     // no effect: the 3D heroes of the select screen come with scene_source, their models with character_models
    // HD world textures: the optional hd_textures pack beside the program (docs/HD_WORLD_TEXTURES.md); inert without the pack.
    std::string hd_world_textures="original"; // original|enhanced (inert without the pack)
    // HD HUD textures: the optional hd_hud pack (docs/HD_HUD_TEXTURES.md); only with the HUD drawn at output resolution.
    std::string hd_hud_textures="original";   // original|enhanced (inert without the pack)
    // HD movies (docs/HD_MOVIES.md): the SeedVR2-upscaled cinematics of the optional hd_movies pack beside the
    // program, drawn in place of the movie blit with the game's own timing, fades and soundtrack; inert without the pack.
    std::string hd_movies="enhanced";         // enhanced|original
    std::string adaptive_quality="off"; // off|balanced|quality
    std::string damage_reactions="off";
    std::string projectile_feedback="off";
    std::string keep_hero_weapon="off";    // on = the hero's own weapon stays drawn while a weapon power-up hides it (scene renderer only)
    std::string dismemberment="off";       // on = dying enemies (never bosses) break into their real model parts (scene renderer only)
    std::string summoning_effects="off";   // on = generators glow/pulse while charging and spawns materialise in a burst of light (scene renderer only)
    std::string death_spectacle="off";
    std::string realm_atmosphere="off";
    std::string battle_marks="off";
    std::string ground_mist="off";
    std::string floor_arrows="smooth";   // smooth|original: floor guide arrows without (smooth) or with the arcade wipe-on gaps
    std::string living_slimes="on";      // on|off: GDL_SCENE_SLIME, floor slimes as wet goo with trails, splats and acid pools (scene renderer only)
    std::string slime_generators="on";   // on|off: GDL_SCENE_SLIME_SPAWNERS, slime generators as bubbling goo bowls / nests (scene renderer only)
    unsigned enhancement_mask() const {
        return (damage_reactions == "on" ? 1u : 0u) | (death_spectacle == "on" ? 2u : 0u) |
               (realm_atmosphere == "on" ? 8u : 0u) |
               (battle_marks == "on" ? 16u : 0u) | (ground_mist == "on" ? 32u : 0u) |
               (projectile_feedback == "on" ? 128u : 0u) | (keep_hero_weapon == "on" ? 256u : 0u) |
               (summoning_effects == "on" ? 512u : 0u) | (dismemberment == "on" ? 1024u : 0u);
    }
    std::string gore="off";           // off|low|medium|high|extreme|carnage persistent per-enemy death remains

    // Actions 0..8 are the arcade inputs (input_state.h PadButton order); 9 is Buy health (host action, never a game input).
    std::array<std::array<std::string,10>,4> keys{{
        {{"W","S","A","D","J","K","L","Return","5","H"}},
        {{"Up","Down","Left","Right","Keypad 1","Keypad 2","Keypad 3","Keypad Enter","6","Keypad 4"}},
        {{"","","","","","","","","",""}},{{"","","","","","","","","",""}}
    }};
    // Stable GDL tokens mapped explicitly to SDL enums by the host. Empty means
    // unbound; left_trigger/right_trigger are digital trigger actions.
    std::array<std::array<std::string,10>,4> gamepad_bindings{{
        {{"","","","","south","east","west","start","back","north"}},
        {{"","","","","south","east","west","start","back","north"}},
        {{"","","","","south","east","west","start","back","north"}},
        {{"","","","","south","east","west","start","back","north"}}
    }};
    // auto assigns an available pad, none disables the pad, and any other value
    // is an opaque host device identity. One explicit identity owns one player.
    std::array<std::string,4> gamepad_devices{{"auto","auto","auto","auto"}};
    std::array<int,4> analog_deadzone{{12000,12000,12000,12000}};
    bool smooth_analog=true;
    // Cheats tab (docs/cheats.md): every hidden character class can be chosen on the
    // character select screen, as if each class had reached level 10. Off by default;
    // never applied in an online or LAN session.
    bool cheat_unlock_characters=false;
    // Play style (docs/console_play.md): home-game rules instead of the coin-op ones.
    bool console_saves=true;        // save heroes at quit, at pause and every minute in a level (the game's own commit)
    bool free_play=true;            // no coins: the I/O ASIC free-play bit is held set
    // Per-profile overrides of the cabinet's Game Options. "cabinet" follows the operator's saved value.
    std::string arcade_health_drain="cabinet",arcade_difficulty="cabinet",arcade_health_per_credit="cabinet";
    std::string arcade_blood="cabinet",arcade_reduce_hints="cabinet",arcade_codes="cabinet",arcade_attract_audio="cabinet";
    float health_gold_cost=0.5f;    // gold per health point bought in free play (0: health is free, the arcade's free play)
    bool continue_countdown=false;  // off: the continue offer waits (Fight still counts it down to give up)
    bool ingame_notifications=false; // off: hide the arcade's central on-screen notification banners (turbo callouts, hints, tips, level-ups)
    // The 26 secret code characters (passport codes such as ICE/600) can be chosen by any player on the character select
    // screen, past the end of the row, like a normal hero (runtime/code_characters.h); off: only the arcade's code entry.
    // Off by default since 2026-12-12: one Left on the select screen put a player on the Ice General, whose arcade look
    // (purple body, cloud-textured hammer, another slot's panel colour) was reported as a broken Dwarf.
    bool code_characters=false;
    // AI team-mates (runtime/companions.h): per player slot "off", "auto" (a class nobody else plays) or a key from character_choices.h.
    // A slot set to AI joins a running game beside the human players, follows them and fights; a human pressing
    // anything on that slot's controller takes the hero over.
    std::string companion_p1="off",companion_p2="off",companion_p3="off",companion_p4="off";
    std::string health_hint="smart";  // smart|always|off: the Buy health pill over a player's HUD plate (ui/health_hint.h)
    std::string splitscreen_hud_size="normal";  // small|normal|large: split screen, each player's HUD strip (ui/split_hud.h)
    std::string splitscreen_2p_layout="auto";  // auto|side|stacked: split screen, how two players share the screen (scene_render/split_layout.h)
    std::string boss_pace="balanced"; // arcade|balanced|fast: boss damage table by players in play (runtime/boss_pace.h)
    // Cabinet switches: test, service credit, tilt.
    // Keyboard names are SDL scancode names; pad tokens as above, any controller.
    std::array<std::string,OperatorSwitchCount> operator_keys{{"F2","9",""}};
    std::array<std::string,OperatorSwitchCount> operator_pad{{"","",""}};
    // Hold Fight to repeat it `rate` times per second of game time.
    std::array<bool,4> hold_to_attack{{false,false,false,false}};
    std::array<unsigned,4> hold_to_attack_rate{{10,10,10,10}};
    // 49-way mode only: stick travel below this reads as centred (0 = original calibration).
    std::array<int,4> axis_deadzone{{0,0,0,0}};
    // Stick travel multiplier before the 8-way threshold / 49-way reading (1 = the controller's own).
    std::array<float,4> stick_sensitivity{{1.0f,1.0f,1.0f,1.0f}};
    // Controller vibration when the player's character is hurt (docs/controls.md, "Rumble").
    std::array<bool,4> rumble{{true,true,true,true}};
    float rumble_strength=0.7f;
    // Vibration event groups (all players): hits taken and deaths; kills, generators, magic and turbo attacks;
    // pickups (food, potions, keys, treasure, power-ups, runes); level complete, boss beaten, level-ups.
    bool rumble_hits=true,rumble_combat=true,rumble_pickups=true,rumble_progress=true;
    // Button prompts: auto follows the controller used last; xbox|playstation|nintendo force a style.
    std::string glyph_style="auto";
    // Playback device by SDL name; empty is the system default (follows Windows' choice).
    std::string audio_device;
    // Lines of the settings file this build does not know (a newer or older
    // build's keys). Kept and written back so no build loses another's options.
    std::vector<std::pair<std::string,std::string>> unknown_keys;

    void validate() const;
    bool first_person_layout(unsigned player) const;
    bool operator==(const PcSettings &other) const;
    bool operator!=(const PcSettings &other) const {return !(*this==other);}
    static PcSettings load(const std::string &path);
    // For starting the game with a damaged or badly edited file: every line load() would refuse the file for is left out
    // (that option keeps its default) and described in `skipped`. Still throws when the file exists but cannot be read.
    static PcSettings load_repaired(const std::string &path,std::vector<std::string> &skipped);
    // One key of the settings file (the same names and value syntax). Throws for
    // an unknown key or unreadable value; call validate() afterwards.
    void set(const std::string &key,const std::string &value);
    // Write and flush a complete temporary file before replacing the target.
    // Any validation, write, flush or replacement failure retains the old file.
    void save(const std::string &path,const OutputPathGuard *guard=nullptr) const;
private:
    friend class ProfileStore;
    static PcSettings load_file(const std::string &path,std::vector<std::string> *skipped);
    void save_with_header(const std::string &path,const OutputPathGuard *guard,const std::string &header) const;
};
// What "Apply & save" may write to the user's file. `session` is what the
// program was running with before the menu change (the file plus any
// command-line overrides such as --width or --volume), `next` is what the menu
// now asks for, `file` is what the user's file holds. A setting is taken from
// `next` only where the user changed it in the menu (next differs from
// session); every other setting keeps the file's value, so an override that
// was only meant for one run never becomes the saved preference.
// Displayed frame rate choices (settings render_cap, Display "Frame rate"), in menu order: 30 is Original, the arcade's
// own 30 pictures a second with no in-between frames; 0 is Uncapped. The game logic always runs at the arcade's 30.
inline constexpr unsigned kRenderCaps[]={30,60,90,120,144,165,180,240,360,0};
// The choice nearest a saved cap (an older build allowed any 1..1000); 0 stays Uncapped, a tie takes the higher rate.
inline unsigned nearest_render_cap(unsigned cap) {
    if(!cap)return 0;
    unsigned best=30;
    for(const unsigned c:kRenderCaps)if(c){
        const unsigned d=c>cap?c-cap:cap-c,bd=best>cap?best-cap:cap-best;
        if(d<bd||(d==bd&&c>best))best=c;
    }
    return best;
}
// Original (30): the arcade's own picture rate, so interpolation and frame generation add nothing whatever their settings.
inline bool original_frame_rate(const PcSettings &s){return s.render_cap==30;}
inline bool smooth_motion(const PcSettings &s){return s.interpolation&&!original_frame_rate(s);}
inline const std::string &frame_generation_in_use(const PcSettings &s){static const std::string off="off";return original_frame_rate(s)?off:s.frame_generation;}
// Most pictures a second `s` lets the 3D scene draw on a display of `hz` (0: rate not known).
inline double drawn_frame_rate(const PcSettings &s,double hz) {
    if(!smooth_motion(s))return 30.0;   // the arcade's own pictures only
    if(!(hz>1))return double(s.render_cap);
    if(s.vsync)return hz/vsync_refreshes_per_frame(hz,s.render_cap);
    return s.render_cap&&s.render_cap<hz?double(s.render_cap):hz;
}
PcSettings merge_menu_changes(const PcSettings &file,const PcSettings &session,const PcSettings &next);

// ---- Presets (GOAL.md 5.1). A preset sets individual options; nothing else.
struct PresetInfo { const char *id,*label,*summary; };
const std::vector<PresetInfo> &preset_catalog();           // without "custom"
// Sets the options of preset `id` in `settings` and names it in settings.preset.
// Throws std::invalid_argument for an unknown id. "custom" changes nothing else.
void apply_preset(PcSettings &settings,const std::string &id);
// True when every option the preset sets has the preset's value.
bool preset_matches(const PcSettings &settings,const std::string &id);

// The enhancement presets at the top of the Enhancements tab (Off, Low, Medium, High, Maximum). A tier sets
// the visual enhancement options and nothing else (window, upscaler, HDR, controls, GPU renderer stay as chosen).
enum class EnhancementPreset { Custom=-1, Off=0, Low, Medium, High, Maximum, Ultra, PathTraced };
void apply_enhancement_preset(PcSettings &settings,EnhancementPreset preset);
EnhancementPreset matching_enhancement_preset(const PcSettings &settings);
// The "Arcade" preset (and F10 stock view): every enhancement and picture option off, the arcade's own renderer, 4:3,
// no interpolation: the original arcade game. Window, vsync, audio, controls and start-up-only options are kept.
void apply_arcade_original(PcSettings &settings);
bool matches_arcade_original(const PcSettings &settings);
// Before another preset is applied to settings that hold Arcade: the picture options Arcade set which no quality tier
// sets (4:3, no interpolation, no ambient light, arcade floor arrows, no kill sound, the arcade renderer...) go back to
// `before` (the player's saved settings) or, when those are Arcade too, to the defaults. An option the player changed
// since keeps its value. Without it every tier chosen after Arcade kept the arcade's picture around it.
void leave_arcade_original(PcSettings &settings,const PcSettings &before);

// ---- What the port does with each setting today.
enum class SettingStatus { Live,Bridged,Stored };
struct SettingInfo {
    const char *key,*page,*label,*values,*default_text;
    SettingStatus status;
    const char *note; // for Stored: the short reason shown in the menu
    // true: the option works but has deliberately no row in the options menu: the enhancement presets or a companion option set
    // it, or it is an expert value kept in the settings file (the menu simplification of 2026-11-26). tools/boot/check_options.py
    // and tests/pc_menu_layout_tests.cpp exempt these from "every working option is shown" and require that they stay hidden.
    bool file_only=false;
};
const std::vector<SettingInfo> &setting_catalog();
const SettingInfo *setting_info(const std::string &key); // null for an unknown key
const char *setting_status_name(SettingStatus status);   // live|bridged|stored only
// Markdown table of the catalogue (docs/pc_settings_menu.md is generated from it).
std::string setting_catalog_markdown();

// The GDL_SCENE_* variables of the options the scene renderer re-reads on Apply (scene_source_apply in
// runtime/gpu/scene_source.cpp). explicit_values=false lists only what differs from the renderer's own default
// (what renderer_environment sets at start); true lists every one, with the off value for a disabled option, so a
// menu Apply can turn an option off again. Platform::apply_presentation_stages should use the explicit form.
std::vector<std::pair<std::string,std::string>> scene_option_environment(const PcSettings &settings,bool explicit_values);

// ---- Bridge to the renderer's start-up environment variables (docs/gpu_live.md).
// Returns the variables the current renderer code reads, for these settings.
// Software rendering with the scene source off returns none, so default
// settings change nothing.
std::vector<std::pair<std::string,std::string>> renderer_environment(const PcSettings &settings);
// The GDL_UPSCALER value for an aa_mode ("none" for off and MSAA), or "" for
// an unknown value (docs/pc_settings_menu.md).
std::string upscaler_variable_value(const std::string &aa_mode);
}
#endif
