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
        {"motion_blur","upscaling","Motion blur",
         "Subtle per-object and camera motion blur on the 3D scene. Never blurs the HUD, text or menus, and stays sharp while paused.",
         &PcSettings::motion_blur,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"high","High",C::Low}}},
        {"title_cinematic_camera","upscaling","Cinematic title camera",
         "Behind the title screen the attract scene slowly drifts, with a warm grade and soft background. Off during play; menus stay still.",
         &PcSettings::title_cinematic_camera,S,L,
         {{"off","Off",C::None},{"on","On",C::None}},"on"},   // title screen only: nothing in play (measured < 0.05 ms)
        {"color_grading","upscaling","Cinematic colour grading",
         "Per-realm dark gothic SDR split-toning and filmic contrast for gameplay only. Never alters the HUD, text or menus.",
         &PcSettings::color_grading,S,L,
         {{"off","Off",C::None},{"subtle","Subtle",C::Low},{"gothic","Gothic",C::Low}}},
        // ---- Lighting & Ray Tracing
        {"ray_traced_lighting","lighting","Ray-traced lighting",
         "Hardware-traced direct light, soft shadows, ambient occlusion and reflections. Off keeps the original arcade lighting.",
         &PcSettings::ray_traced_lighting,R,L,
         {{"off","Off",C::None},{"low","Low",C::Medium},{"medium","Medium",C::High},{"high","High",C::High},{"ultra","Ultra",C::High}}},
        {"ray_traced_gi","lighting","Global illumination",
         "Ray-traced bounced light so rooms and corridors pick up natural colour from surrounding surfaces and effects.",
         &PcSettings::ray_traced_gi,R,L,
         {{"off","Off",C::None},{"low","Low",C::Medium},{"medium","Medium",C::High},{"high","High",C::High}}},
        {"path_tracing","lighting","Path tracing",
         "Samples torches, lava, runes and spells as soft area lights with world-space bounce lighting. Overrides global illumination.",
         &PcSettings::path_tracing,R,L,
         {{"off","Off",C::None},{"low","Low",C::Medium},{"medium","Medium",C::High},{"high","High",C::High},{"ultra","Ultra (Unleashed)",C::High}}},
        {"rt_reflections","lighting","Ray-traced reflections",
         "Hardware-traced glossy reflections on wet stone, puddles, marble, ice and metal armour. Needs ray-traced lighting.",
         &PcSettings::rt_reflections,R,L,
         {{"off","Off",C::None},{"standard","Standard",C::Medium},{"high","High",C::High}}},
        {"bounce_quality","lighting","Bounce lighting quality",
         "Performance of ray-traced bounce light: how many bounce rays are cast and how fast the light cache updates. Off keeps direct light only.",
         &PcSettings::bounce_quality,R,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"medium","Medium",C::Medium},{"high","High",C::High}},"high"},
        {"bounce_depth","lighting","Bounce depth",
         "How many indirect bounces the path-traced light carries. More bounces light the scene more fully and cost more rays.",
         &PcSettings::bounce_depth,R,L,
         {{"1","1",C::None},{"2","2",C::Low},{"3","3",C::Medium},{"4","4",C::High}},"2"},   // cost over one bounce (the first choice is the baseline)
        {"translucent_shadows","lighting","Translucent shadows",
         "Water, glass and smoke cards cast partial shadows with their own transmittance instead of letting all light through.",
         &PcSettings::translucent_shadows,R,L,
         {{"off","Off",C::None},{"low","Subtle",C::Low},{"high","Deep",C::Low}}},
        {"volumetric_lighting","lighting","Volumetric fog",
         "Light shafts, torch halos and lava glow scattering through dungeon haze. Automatically enables ray-traced lighting if needed.",
         &PcSettings::volumetric_lighting,R,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"medium","Medium",C::Low},{"high","High",C::Low}}},
        {"god_rays","lighting","Volumetric god rays",
         "Volumetric sun and moon light shafts cutting through arches, pillars and mist across outdoor and vaulted stages.",
         &PcSettings::god_rays,S,L,
         {{"off","Off",C::None},{"standard","Standard",C::Low},{"high","High",C::Low}}},
        {"contact_shadows","lighting","Contact shadows",
         "Tight grounding shadows where characters, enemies and props meet floors and walls.",
         &PcSettings::contact_shadows,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"high","High",C::Low}}},
        {"lighting_mood","lighting","Lighting mood",
         "Arcade keeps the original flat lighting. Enhanced brings dark gothic fantasy lighting tuned for every stage and boss arena. Best with ray tracing.",
         &PcSettings::lighting_mood,S,L,
         {{"arcade","Arcade",C::None},{"enhanced","Enhanced",C::Low}}},
        {"auto_exposure","lighting","Auto exposure",
         "The picture adapts like an eye between bright and dark places, with a filmic tone curve and bloom from real light levels. Dark rooms stay dark; the HUD is never touched.",
         &PcSettings::auto_exposure,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"rt_specular","lighting","Ray-traced highlights",
         "Torches, lava and spells put real highlights on wet stone, metal and polished surfaces. Needs ray-traced lighting.",
         &PcSettings::rt_specular,R,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"baked_light_sources","lighting","Level light sources",
         "The light pools painted into each level become real lights that cast shadows and light characters as they pass. Needs ray-traced lighting.",
         &PcSettings::baked_light_sources,R,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"hero_light","lighting","Hero light",
         "Each hero carries a soft light tinted by their class, so the way ahead is visible in the darkest places. Needs ray-traced lighting.",
         &PcSettings::hero_light,R,L,
         {{"off","Off",C::None},{"soft","Soft",C::Low},{"strong","Strong",C::Low}}},
        {"living_flames","lighting","Living flames",
         "Torches, fires and braziers flicker and their shadows move. Lava, lamps and spells stay steady. Needs ray-traced lighting.",
         &PcSettings::living_flames,R,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"environment_lighting","lighting","Environment lighting",
         "Sky and ground ambient fill taken from each realm's palette while keeping dark dungeons dark.",
         &PcSettings::environment_lighting,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"high","High",C::Low}}},
        {"scene_depth_of_field","lighting","Cinematic depth of field",
         "Soft background focus in menus and cut-scenes only. Never active during gameplay and never affects the HUD.",
         &PcSettings::scene_depth_of_field,S,L,
         {{"off","Off",C::None},{"cinematic","On",C::Low}}},
        // ---- World, Models & Textures
        {"material_model","materials","PBR materials",
         "Physically based surface response with reconstructed normal/roughness detail, specular highlights, emissive glow and glass refraction.",
         &PcSettings::material_model,S,L,
         {{"original","Original",C::None},{"pbr","Enhanced PBR",C::Medium}}},
        {"parallax_relief","materials","Surface relief",
         "Adds depth and self-shadowing to stone, brick, tile and ground textures. High adds close-up surface displacement.",
         &PcSettings::parallax_relief,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"high","High",C::Medium}}},
        {"geometry_detail","materials","Geometry detail",
         "Smooths curved character and prop silhouettes without altering collision. Ultra adds GPU tessellation and higher displacement.",
         &PcSettings::geometry_detail,S,L,
         {{"original","Original",C::None},{"smoothed","Smoothed",C::Low},{"enhanced","Enhanced",C::Medium},{"ultra","Ultra",C::Medium}}},
        {"character_shading","materials","Character shading",
         "Dedicated skin, metal armour, cloth, hair and gem shading on heroes, enemies and bosses.",
         &PcSettings::character_shading,S,L,
         {{"off","Off",C::None},{"enhanced","Enhanced",C::Low},{"ultra","Ultra",C::Low}}},
        {"surface_weathering","materials","Surface weathering",
         "Ages stone, earth and timber: dirt in the joints, damp wall feet, shallow puddles, moss in the shade; dust and sand in dry realms, frost in the Ice realm.",
         &PcSettings::surface_weathering,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"high","High",C::Low}}},
        {"pickup_models","materials","3D pickups",
         "Draws keys, food and power-ups as lit 3D models instead of flat arcade sprites. Gameplay and pickup ranges stay identical.",
         &PcSettings::pickup_models,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"world_props","materials","3D barrels & chests",
         "Replaces wooden, explosive and poison barrels and treasure chests with high-detail 3D models and animated lids.",
         &PcSettings::world_props,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"hd_world_textures","materials","HD world textures",
         "Uses bundled redrawn character outfits and enhanced surfaces from the optional world texture pack.",
         &PcSettings::hd_world_textures,S,L,
         {{"original","Original",C::None},{"enhanced","Enhanced",C::Low}}},
        {"hd_movies","materials","HD cinematics",
         "Plays the cinematics upscaled with SeedVR2 when the optional hd_movies pack is installed. Original shows the arcade frames.",
         &PcSettings::hd_movies,S,L,
         {{"original","Original",C::None},{"enhanced","Enhanced",C::None}},"enhanced"},
        {"hd_hud_textures","materials","HD HUD textures",
         "Uses 4x enhanced HUD frames, icons and lettering when the optional hd_hud pack is installed.",
         &PcSettings::hd_hud_textures,S,L,
         {{"original","Original",C::None},{"enhanced","Enhanced",C::Low}}},
        {"water_quality","materials","Water quality",
         "Animated waves, shore reflections, depth absorption, foam edges and caustics on water surfaces, plus flowing rivers, glowing lava crust and glassy ice with reflections.",
         &PcSettings::water_quality,S,L,
         {{"off","Off",C::None},{"standard","Standard",C::Low},{"enhanced","Enhanced",C::Low},{"ultra","Ultra",C::Medium}}},
        {"living_fog","materials","Living fog",
         "Drifting fog in the air and on the floor that pools in pits, parts round heroes and glows near torches, lava and spells. Never hides an enemy or a pickup.",
         &PcSettings::living_fog,S,L,
         {{"off","Off",C::None},{"standard","Standard",C::Low},{"high","High",C::Low}}},
        {"dynamic_weather","materials","Dynamic realm weather",
         "Per-realm rain, alpine blizzards, drifting embers, desert dust and distant lightning with puddle ripples and wet stone.",
         &PcSettings::dynamic_weather,S,L,
         {{"off","Off",C::None},{"standard","Standard",C::Low},{"high","High",C::Low}}},
        {"interactive_surfaces","materials","Interactive water & trails",
         "Live water and puddle ripples around heroes, enemies and impacts, plus recessed boot trails in snow, sand and mud.",
         &PcSettings::interactive_surfaces,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"sky_quality","materials","Sky & atmosphere",
         "Smooth horizon skies, height fog, sun glare, an authored sun or moon per realm, realm mist colouring, ground fog and high clouds. Ultra adds volumetric cloud banks.",
         &PcSettings::sky_quality,S,L,
         {{"off","Off",C::None},{"enhanced","Enhanced",C::Low},{"ultra","Ultra",C::Low}}},
        {"draw_distance","materials","Draw distance",
         "Extended keeps off-screen scenery loaded during wide camera pans and pushes fog back; Max turns the fog wall into a soft haze.",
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
         "Dying enemies (never bosses) break into their real body parts, thrown by the blow and landing on the floor.",
         &PcSettings::dismemberment,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"living_slimes","effects","Living slimes",
         "Floor slimes become wet, glowing goo with a glossy trail and a puddle when they die; acid pools get the same goo.",
         &PcSettings::living_slimes,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}},"on"},   // measured about 0.01-0.1 ms at 1080p (scene_slime.inl)
        {"slime_generators","effects","Slime generators",
         "Slime generators become bubbling goo bowls and nests that breathe and pulse before a spawn and leave goo when broken.",
         &PcSettings::slime_generators,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}},"on"},
        {"summoning_effects","effects","Summoning effects",
         "Enemy generators glow and draw in embers as spawns charge, with a burst of light when creatures materialise.",
         &PcSettings::summoning_effects,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"keep_hero_weapon","effects","Hero weapon with power-ups",
         "Keeps your hero's primary weapon visible alongside active weapon power-ups.",
         &PcSettings::keep_hero_weapon,S,L,
         {{"off","Off",C::None},{"on","On",C::Low}}},
        {"special_fx","effects","Special attack effects",
         "Light and white-hot glow from turbo attacks, combos, magic and shots, taken from their own art. Originals keep shape and timing.",
         &PcSettings::special_fx,S,L,
         {{"off","Off",C::None},{"standard","Standard",C::Low},{"high","High",C::Low}}},
        {"special_fx_flash","effects","Special effect flashes",
         "Short screen flash and camera kick of the heaviest special attacks (at most 25 % of the screen).",
         &PcSettings::special_fx_flash,S,L,
         {{"on","On",C::None},{"off","Off",C::None}}},
        {"special_fx_distortion","effects","Special effect distortion",
         "Heat haze, shockwave rings and shimmer around special attacks.",
         &PcSettings::special_fx_distortion,S,L,
         {{"on","On",C::None},{"off","Off",C::None}}},
        {"reduced_motion","effects","Reduced motion",
         "Turns off the flashes, camera kick and distortion of special attack effects.",
         &PcSettings::reduced_motion,S,L,
         {{"off","Off",C::None},{"on","On",C::None}}},
        {"decals","effects","Impact decals & marks",
         "Persistent scorch marks, cracks, frost and battle stains projected onto dungeon floors and walls.",
         &PcSettings::decals,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"high","High",C::Low}}},
        {"gore","effects","Blood & Guts",
         "Persistent enemy gibs, blood splatter and ichor. Extreme multiplies spray and remains tenfold.",
         &PcSettings::gore,S,L,
         {{"off","Off",C::None},{"low","Low",C::Low},{"medium","Medium",C::Low},{"high","High",C::Medium},{"extreme","Extreme",C::High}}},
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
    static const char *const in_play[]={"motion_blur","scene_depth_of_field","title_cinematic_camera","damage_reactions","death_spectacle","dismemberment","summoning_effects",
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
}
#endif
