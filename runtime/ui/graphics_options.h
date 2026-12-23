#ifndef GDL_GRAPHICS_OPTIONS_H
#define GDL_GRAPHICS_OPTIONS_H
// Streamlined visual enhancement options for the single Enhancements tab (runtime/pc_menu.cpp).
// Each entry defines its group, label, concise help text, GPU cost, hardware requirement, and choices.
// Header only; depends on settings.h alone.
#include "settings.h"
#include <cstring>
#include <string>
#include <vector>
namespace gdl {

enum class GpuCost { None,Low,Medium,High };
inline const char *gpu_cost_name(GpuCost cost) {
    return cost==GpuCost::Low?"Low":cost==GpuCost::Medium?"Medium":cost==GpuCost::High?"High":"None";
}
enum class OptionApply { Live,Restart };
enum class OptionNeeds { Nothing,Scene,RayTracing };

struct OptionChoice { const char *value,*label;GpuCost cost; };
struct GraphicsOption {
    const char *key;
    const char *group;   // GraphicsGroup::id
    const char *label;   // row label
    const char *tooltip; // one or two short sentences (<= 175 chars)
    std::string PcSettings::*member;
    OptionNeeds needs;
    OptionApply apply;
    // Weakest to strongest. choices[0] is the unenhanced baseline and default unless default_value names another.
    std::vector<OptionChoice> choices;
    const char *default_value=nullptr;
};
struct GraphicsGroup { const char *id,*label; };

inline const std::vector<GraphicsGroup> &graphics_groups() {
    static const std::vector<GraphicsGroup> groups={
        {"upscaling","Upscaling & Filters"},
        {"lighting","Lighting & Ray Tracing"},
        {"materials","World, Models & Textures"},
        {"effects","Combat & Particle Effects"},
    };
    return groups;
}

inline const std::vector<GraphicsOption> &graphics_options() {
    using C=GpuCost;
    const OptionApply L=OptionApply::Live;
    const OptionNeeds S=OptionNeeds::Scene,R=OptionNeeds::RayTracing;
    static const std::vector<GraphicsOption> options={
        // ---- Upscaling & Filters
        {"camera_smoothing","upscaling","Camera smoothing",
         "Ease camera movement. Subtle follows closely and Smooth glides farther.",
         &PcSettings::camera_smoothing,S,L,
         {{"off","Off",C::None},{"subtle","Subtle",C::None},{"smooth","Smooth",C::None}},"subtle"},
        {"camera_stick","upscaling","Right stick camera",
         "Move up or down to set zoom. Pan left or right and release to recenter.",
         &PcSettings::camera_stick,S,L,
         {{"off","Off",C::None},{"on","On",C::None}},"on"},
        // ---- Lighting & Ray Tracing
        {"ray_traced_lighting","lighting","Ray-traced lighting",
         "Trace light for softer shadows and more realistic reflections.",
         &PcSettings::ray_traced_lighting,R,L,
         {{"off","Off",C::None},{"low","Low",C::Medium},{"medium","Medium",C::High},{"high","High",C::High},{"ultra","Ultra",C::High}}},
        {"ray_traced_gi","lighting","Global illumination",
         "Bounce light between surfaces to spread colour into shadows.",
         &PcSettings::ray_traced_gi,R,L,
         {{"off","Off",C::None},{"low","Low",C::Medium},{"medium","Medium",C::High},{"high","High",C::High}}},
        {"path_tracing","lighting","Path tracing",
         "Use soft light from flames and spells. Replaces global illumination.",
         &PcSettings::path_tracing,R,L,
         {{"off","Off",C::None},{"low","Low",C::Medium},{"medium","Medium",C::High},{"high","High",C::High},{"ultra","Ultra (Unleashed)",C::High}}},
        {"rt_reflections","lighting","Ray-traced reflections",
         "Reflect the scene in water, stone and armour. Needs ray-traced lighting.",
         &PcSettings::rt_reflections,R,L,
         {{"off","Off",C::None},{"standard","Standard",C::Medium},{"high","High",C::High}}},
        {"bounce_quality","lighting","Bounce lighting quality",
         "Higher settings update indirect light more accurately. Conservative keeps a subtle, cheap bounce. Off keeps direct light only.",
         &PcSettings::bounce_quality,R,L,
         {{"off","Off",C::None},{"conservative","Conservative",C::Low},{"low","Low",C::Low},{"medium","Medium",C::Medium},{"high","High",C::High}},"high"},
        {"bounce_depth","lighting","Bounce depth",
         "More bounces spread light farther at a higher GPU cost.",
         &PcSettings::bounce_depth,R,L,
         {{"1","1",C::None},{"2","2",C::Low},{"3","3",C::Medium},{"4","4",C::High}},"2"},   // cost over one bounce (the first choice is the baseline)
        {"translucent_shadows","lighting","Translucent shadows",
         "Let glass, water and smoke cast partial shadows.",
         &PcSettings::translucent_shadows,R,L,
         {{"off","Off",C::None},{"low","Subtle",C::Low},{"high","Deep",C::Low}}},
        {"volumetric_lighting","lighting","Volumetric fog",
         "Light up haze around torches and lava. Enables ray tracing if needed.",
         &PcSettings::volumetric_lighting,R,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"medium","Medium",C::Low},{"high","High",C::Low}}},
        {"god_rays","lighting","Volumetric god rays",
         "Show shafts of sunlight and moonlight through arches and mist.",
         &PcSettings::god_rays,S,L,
         {{"off","Off",C::None},{"standard","Standard",C::Low},{"high","High",C::Low}}},
        {"contact_shadows","lighting","Contact shadows",
         "Tight grounding shadows where characters, enemies and props meet floors and walls.",
         &PcSettings::contact_shadows,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"high","High",C::Low}}},
        {"lighting_mood","lighting","World lighting & colour",
         "Choose bright arcade colours or deeper shadows and richer torchlight.",
         &PcSettings::lighting_mood,S,L,
         {{"arcade","Arcade",C::None},{"enhanced","Enhanced",C::Low}}},
        {"rt_specular","lighting","Ray-traced highlights",
         "Add highlights to metal and wet surfaces. Needs ray-traced lighting.",
         &PcSettings::rt_specular,R,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"baked_light_sources","lighting","Level light sources",
         "Make painted lights illuminate characters. Needs ray-traced lighting.",
         &PcSettings::baked_light_sources,R,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"character_lighting","lighting","Character lighting",
         "Keep heroes visible with adaptive rim light, soft mist and a pool of light at their feet.",
         &PcSettings::character_lighting,S,L,
         {{"off","Off",C::None},{"on","On",C::None}},"on"},   // CPU work only (no GPU cost)
        {"hero_light","lighting","Hero light",
         "Give each hero a class-coloured glow. Needs ray-traced lighting.",
         &PcSettings::hero_light,R,L,
         {{"off","Off",C::None},{"soft","Soft",C::Low},{"strong","Strong",C::Low}}},
        {"living_flames","lighting","Living flames",
         "Make flames and their shadows flicker. Needs ray-traced lighting.",
         &PcSettings::living_flames,R,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"environment_lighting","lighting","Environment lighting",
         "Sky and ground ambient fill taken from each realm's palette while keeping dark dungeons dark.",
         &PcSettings::environment_lighting,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"high","High",C::Low}}},
        {"scene_depth_of_field","lighting","Cinematic depth of field",
         "Soften backgrounds in menus and cutscenes only.",
         &PcSettings::scene_depth_of_field,S,L,
         {{"off","Off",C::None},{"cinematic","On",C::Low}}},
        // ---- World, Models & Textures
        {"material_model","materials","PBR materials",
         "Make stone, metal and glass respond differently to light.",
         &PcSettings::material_model,S,L,
         {{"original","Original",C::None},{"pbr","Enhanced PBR",C::Medium}}},
        {"parallax_relief","materials","Surface relief",
         "Give flat stone and brick textures depth and small shadows.",
         &PcSettings::parallax_relief,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"high","High",C::Medium}}},
        {"geometry_detail","materials","Geometry detail",
         "Smooth curved models. Enhanced also rounds barrels, pillars, monsters and terrain. Ultra adds surface detail.",
         &PcSettings::geometry_detail,S,L,
         {{"original","Original",C::None},{"smoothed","Smoothed",C::Low},{"enhanced","Enhanced",C::Medium},{"ultra","Ultra",C::Medium}}},
        {"character_models","materials","Character models",
         "Switch playable heroes between the original arcade models and the enhanced 3D models.",
         &PcSettings::character_models,S,L,
         {{"arcade","Arcade",C::None},{"enhanced","Enhanced",C::Low}},"enhanced"},
        {"hero_physics","materials","Cloth & hair physics",
         "Capes, skirts, hair and beards of the enhanced heroes swing and flow. Off makes them follow the body rigidly.",
         &PcSettings::hero_physics,S,L,
         {{"off","Off",C::None},{"on","On",C::None}},"on"},   // CPU work only (no GPU cost)
        {"character_shading","materials","Character shading",
         "Dedicated skin, metal armour, cloth, hair and gem shading on heroes, enemies and bosses.",
         &PcSettings::character_shading,S,L,
         {{"off","Off",C::None},{"enhanced","Enhanced",C::Low},{"ultra","Ultra",C::Low}}},
        {"surface_weathering","materials","Surface weathering",
         "Add moss, dust, frost and damp patches to suit each realm.",
         &PcSettings::surface_weathering,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"high","High",C::Low}}},
        {"pickup_models","materials","3D pickups",
         "Show food, keys and power-ups as 3D objects. Pickup range stays the same.",
         &PcSettings::pickup_models,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"hd_world_textures","materials","HD world textures",
         "Uses bundled redrawn character outfits and enhanced surfaces from the optional world texture pack.",
         &PcSettings::hd_world_textures,S,L,
         {{"original","Original",C::None},{"enhanced","Enhanced",C::Low}}},
        {"hd_movies","materials","HD cinematics",
         "Use higher-resolution cinematics from the optional HD movie pack.",
         &PcSettings::hd_movies,S,L,
         {{"original","Original",C::None},{"enhanced","Enhanced",C::None}},"enhanced"},
        {"hd_hud_textures","materials","HD HUD textures",
         "Uses 4x enhanced HUD frames, icons and lettering when the optional hd_hud pack is installed.",
         &PcSettings::hd_hud_textures,S,L,
         {{"original","Original",C::None},{"enhanced","Enhanced",C::Low}}},
        {"water_quality","materials","Water quality",
         "Reflect scenery and characters in rippling water. Also adds flowing lava and glossy ice.",
         &PcSettings::water_quality,S,L,
         {{"off","Off",C::None},{"standard","Standard",C::Low},{"enhanced","Enhanced",C::Low},{"ultra","Ultra",C::Medium}}},
        {"living_fog","materials","Living fog",
         "Let mist pool in low areas and part around heroes.",
         &PcSettings::living_fog,S,L,
         {{"off","Off",C::None},{"standard","Standard",C::Low},{"high","High",C::Low}}},
        {"dynamic_weather","materials","Dynamic realm weather",
         "Sweeping storms, lightning, blizzards, drifting ash and sand. High adds denser layers.",
         &PcSettings::dynamic_weather,S,L,
         {{"off","Off",C::None},{"standard","Standard",C::Low},{"high","High",C::Low}}},
        {"interactive_surfaces","materials","Interactive water & trails",
         "Leave ripples in water and footprints in snow, sand and mud.",
         &PcSettings::interactive_surfaces,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"sky_quality","materials","Sky & atmosphere",
         "Improve skies and horizon haze. Ultra adds 3D clouds.",
         &PcSettings::sky_quality,S,L,
         {{"off","Off",C::None},{"enhanced","Enhanced",C::Low},{"ultra","Ultra",C::Low}}},
        {"draw_distance","materials","Draw distance",
         "Keep distant scenery visible. Max softens the fog at the horizon.",
         &PcSettings::draw_distance,S,L,
         {{"arcade","Arcade",C::None},{"extended","Extended",C::None},{"max","Maximum",C::Low}}},
        // ---- Combat & Particle Effects
        {"particle_quality","effects","Particles & fluids",
         "Enhances embers, sparks and magic wisps on the GPU with softer blending and emissive glow.",
         &PcSettings::particle_quality,S,L,
         {{"original","Original",C::None},{"enhanced","Enhanced",C::Low},{"ultra","Ultra",C::Medium}}},
        {"gpu_fx","effects","GPU smoke & fire",
         "GPU-simulated smoke, flames, embers and spell wisps lit dynamically by nearby scene lights.",
         &PcSettings::gpu_fx,S,L,
         {{"off","Off",C::None},{"standard","Standard",C::Low},{"high","High",C::Low}}},
        {"damage_reactions","effects","Combat hit & shot effects",
         "Elemental hit flashes, impact sparks, weapon trails and power-up pulses during combat.",
         &PcSettings::damage_reactions,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"death_spectacle","effects","Spectacular deaths",
         "Elemental enemy death bursts with flying, material-specific debris.",
         &PcSettings::death_spectacle,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"dismemberment","effects","Dismemberment",
         "Break enemies apart even when Blood & Guts is off.",
         &PcSettings::dismemberment,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"living_slimes","effects","Living slimes",
         "Give slimes glossy trails and leave puddles when they die.",
         &PcSettings::living_slimes,S,L,
         {{"off","Off",C::None},{"on","On",C::None}},"on"},   // CPU work only (no GPU cost)   // measured about 0.01-0.1 ms at 1080p (scene_slime.inl)
        {"slime_generators","effects","Slime generators",
         "Make slime nests pulse before spawning and spill goo when destroyed.",
         &PcSettings::slime_generators,S,L,
         {{"off","Off",C::None},{"on","On",C::None}},"on"},   // CPU work only (no GPU cost)
        {"summoning_effects","effects","Summoning effects",
         "Make generators glow before enemies appear.",
         &PcSettings::summoning_effects,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"keep_hero_weapon","effects","Hero weapon with power-ups",
         "Keeps your hero's primary weapon visible alongside active weapon power-ups.",
         &PcSettings::keep_hero_weapon,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"special_fx","effects","Special attack effects",
         "Add a glow to spells, shots and turbo attacks.",
         &PcSettings::special_fx,S,L,
         {{"off","Off",C::None},{"standard","Standard",C::Low},{"high","High",C::Low}}},
        {"special_fx_flash","effects","Special effect flashes",
         "Allow storm lightning, hero hit flashes and heavy attack flashes and camera kicks.",
         &PcSettings::special_fx_flash,S,L,
         {{"on","On",C::None},{"off","Off",C::None}}},
        {"special_fx_distortion","effects","Special effect distortion",
         "Heat haze, shockwave rings and shimmer around special attacks.",
         &PcSettings::special_fx_distortion,S,L,
         {{"on","On",C::None},{"off","Off",C::None}}},
        {"reduced_motion","effects","Reduced motion",
         "Disable storm flashes and special attack flashes, camera kick and distortion.",
         &PcSettings::reduced_motion,S,L,
         {{"off","Off",C::None},{"on","On",C::None}}},
        {"decals","effects","Impact decals & marks",
         "Persistent scorch marks, cracks, frost and battle stains projected onto dungeon floors and walls.",
         &PcSettings::decals,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"high","High",C::Low}}},
        {"gore","effects","Blood & Guts",
         "Split defeated enemies into body parts and scatter blood and organs. Higher levels add more debris.",
         &PcSettings::gore,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"medium","Medium",C::Low},{"high","High",C::Medium},{"extreme","Extreme",C::High},
          {"carnage","Carnage",C::High}}},
    };
    return options;
}
inline const GraphicsOption *graphics_option(const char *key) {
    for(const auto &option:graphics_options())if(std::strcmp(option.key,key)==0)return &option;
    return nullptr;
}
inline const char *graphics_default(const GraphicsOption &option) {
    return option.default_value?option.default_value:option.choices.front().value;
}
inline const OptionChoice &graphics_choice(const GraphicsOption &option,const std::string &value) {
    for(const auto &choice:option.choices)if(value==choice.value)return choice;
    return option.choices.front();
}
// Live options whose result can be seen on the paused scene the options menu previews (runtime/pc_menu.cpp). The others
// apply just as live but show only in motion or at game events (motion blur, hit and death effects, spawns, simulated
// smoke, new decals and remains, power-up weapons) or outside play (depth of field), so the menu does not claim a preview.
inline bool graphics_previews_paused(const GraphicsOption &option) {
    static const char *const in_play[]={"scene_depth_of_field","camera_smoothing","camera_stick","damage_reactions","death_spectacle","dismemberment","summoning_effects",
        "keep_hero_weapon","gpu_fx","decals","gore","special_fx","special_fx_flash","special_fx_distortion","reduced_motion"};
    if(option.apply!=OptionApply::Live)return false;
    for(const char *key:in_play)if(std::strcmp(option.key,key)==0)return false;
    return true;
}
inline GpuCost graphics_cost(const GraphicsOption &option,const PcSettings &settings) {
    return graphics_choice(option,settings.*option.member).cost;
}
inline bool graphics_disable_ray_tracing(PcSettings &settings) {
    bool changed=false;
    for(const auto &option:graphics_options()) {
        if(option.needs!=OptionNeeds::RayTracing)continue;
        auto &value=settings.*option.member;
        if(value!=graphics_default(option)){value=graphics_default(option);changed=true;}
    }
    if(settings.delit_albedo!="auto"){settings.delit_albedo="auto";changed=true;}
    if(settings.rt_world_geometry!="nearby"){settings.rt_world_geometry="nearby";changed=true;}
    if(settings.rt_shadow_lights!="4"){settings.rt_shadow_lights="4";changed=true;}
    return changed;
}

// ---- The Enhancements tab's quality tiers: menu levels 0 Off, 1 Low, 2 Medium, 3 High, 4 Ultra (path tracing).
// Shared by the options menu (runtime/pc_menu.cpp), the first-start quality probe (runtime/quality_detect.cpp) and the
// hardware defaults (runtime/hardware_profile.h, runtime/ui/steam_presets.h), so that a default is a tier the menu shows
// by name. The enum columns of apply_enhancement_preset are not all menu tiers (the menu's Medium is the enum High
// column; enum Medium is no tier): the defaults used them and showed as Custom (audit c_presets-3, 2026-12-17).
// Ultra = every enhancement at its maximum, path tracing included (the only tier with it, the most taxing option).
// High = every other enhancement at its maximum with path tracing off and a lighter ray-tracing set.
// Every tier above Off draws the HD world and HUD textures with the HUD at output resolution.
constexpr int kEnhancementLevels=5;
inline void apply_menu_enhancement_level(PcSettings &s,int level){
    using P=EnhancementPreset;
    if(level<0||level>=kEnhancementLevels)return;
    apply_enhancement_preset(s,level==0?P::Off:level==1?P::Low:level==2?P::High:P::PathTraced);
    s.rt_shadow_lights="4";   // only High / Ultra raise it (below); every other level puts it back
    if(level>=1){s.hd_world_textures=s.hd_hud_textures="enhanced";if(s.hud_style=="original_pixels")s.hud_style="high_res";}
    if(level<3)return;
    // Maximum quality: the strongest choice of every enhancement. Motion blur is a taste filter, not quality; the
    // special-attack flash / distortion switches and reduced motion are comfort switches whose last choice is the
    // weaker one (flash off, distortion off, reduced motion on). No tier touches those four; every other table option is
    // set by visit_enhancement_preset() at every tier (tests/pc_menu_layout_tests.cpp checks the coverage).
    static constexpr const char *kept[]={"motion_blur","special_fx_flash","special_fx_distortion","reduced_motion"};
    for(const auto &option:graphics_options()) {
        bool keep=false;
        for(const char *k:kept)keep=keep||std::strcmp(option.key,k)==0;
        if(!keep)s.*option.member=option.choices.back().value;
    }
    s.rt_world_geometry="full";s.rt_shadow_lights="16";s.anisotropy=16;
    s.hero_light="soft";   // strong costs twice soft for about +1 of 255 (docs/NEXTGEN_OPTIONS_lightfix.md)
    s.material_remaster=true;s.pbr_texture_detail="derived";s.material_maps="high";s.transparent_surfaces="enhanced";
    s.realm_atmosphere=s.ground_mist=s.battle_marks=s.projectile_feedback="on";
    if(level==4)return;
    // High: no path tracing and a more conservative ray-tracing set (still above Medium's high lighting / medium GI).
    s.path_tracing="off";
    s.ray_traced_lighting="high";s.ray_traced_gi="high";s.rt_reflections="standard";s.volumetric_lighting="medium";
    s.bounce_quality="high";s.bounce_depth="2";s.translucent_shadows="low";
    s.rt_world_geometry="nearby";s.rt_shadow_lights="8";
}
// The menu level `s` is exactly (rt_blocked: as that level shows on a PC that cannot trace rays), or -1 (Custom).
inline int matching_menu_enhancement_level(const PcSettings &s,bool rt_blocked=false){
    for(int level=0;level<kEnhancementLevels;++level){
        PcSettings probe=s;apply_menu_enhancement_level(probe,level);
        if(rt_blocked)graphics_disable_ray_tracing(probe);
        if(probe==s)return level;
    }
    return -1;
}
// Light ray tracing on a tier that has ray tracing: the step between Medium (ray-traced lighting high, GI medium,
// reflections, volumetric light; measured 2026-12-10 at 1080p on the RTX 4090: 6.2 ms of ray tracing against 2.9 ms for
// all its other enhancements, Low 0.7 ms) and Medium with ray tracing off. Keeps traced key-light shadows, occlusion and
// a conservative bounce; drops the reflection pass, the volumetric froxels and translucent shadows. The quality probe's
// own candidate and the High-tier GPU default; no menu tier until tools/perf/benchmark.py has measured it (audit
// c_presets-8, 2026-12-17).
inline void apply_light_ray_tracing(PcSettings &s){
    if(s.ray_traced_lighting=="off"&&s.ray_traced_gi=="off")return;
    s.ray_traced_lighting="medium";s.ray_traced_gi="low";s.bounce_quality="conservative";
    s.rt_reflections="off";s.volumetric_lighting="off";s.translucent_shadows="off";
}
// How the Enhancements tab names a set of enhancements: a tier exactly, a tier with ray tracing off (the Mid GPU tier's
// default, the quality probe's "ray tracing off" steps), or Medium with light ray tracing (the High GPU tier's default and
// a probe step). The defaults and probe results are these variants, and the preset row showed them as "Custom" (review of
// audit c_presets-3, 2026-12-17). level -1: none of them (Custom).
enum class MenuTierVariant { Exact, RayTracingOff, LightRayTracing };
struct MenuTierMatch {
    int level=-1;
    MenuTierVariant variant=MenuTierVariant::Exact;
};
inline MenuTierMatch match_menu_enhancement_tier(const PcSettings &s){
    if(const int level=matching_menu_enhancement_level(s);level>=0)return {level,MenuTierVariant::Exact};
    // Off and Low trace no rays (they matched above if this is them); Ultra without ray tracing is no tier (its point is
    // path tracing).
    for(int level=2;level<=3;++level){
        PcSettings probe=s;apply_menu_enhancement_level(probe,level);graphics_disable_ray_tracing(probe);
        if(probe==s)return {level,MenuTierVariant::RayTracingOff};
    }
    {PcSettings probe=s;apply_menu_enhancement_level(probe,2);apply_light_ray_tracing(probe);
     if(probe==s)return {2,MenuTierVariant::LightRayTracing};}
    return {};
}
// The preset row's name for a set that is a tier variant ("Medium, ray tracing off"), "" for an exact tier or Custom.
inline std::string menu_tier_variant_label(const MenuTierMatch &m){
    static constexpr const char *names[kEnhancementLevels]={"Off","Low","Medium","High","Ultra (path tracing)"};
    if(m.level<0||m.level>=kEnhancementLevels||m.variant==MenuTierVariant::Exact)return {};
    return std::string(names[m.level])+(m.variant==MenuTierVariant::RayTracingOff?", ray tracing off":", light ray tracing");
}
}
#endif
