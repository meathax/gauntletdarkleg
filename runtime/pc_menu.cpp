#include "pc_menu.h"
#include "arcade_options.h"
#include "ui/companion_party.h"
#include "character_choices.h"
#include "bestiary/enemy_roster.h"
#include "front_end.h"
#include "ui/layout.h"
#include "gamepad_bindings.h"
#include "rally_input.h"
#include "menu_theme.h"
#include "settings_transaction.h"
#include "ui.h"
#include "ui/graphics_options.h"
#include "ui/steam_presets.h"
#include "ui/option_previews.h"
#include "ui/performance_estimate.h"
#include "quality_detect.h"
#include "settings_profiles.h"
#include "ui_gdl.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cctype>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <utility>

namespace {
namespace theme=gdl::menu_theme;
namespace previews=gdl::previews;
// Legacy page IDs 0..15 stay valid (select_page, GDL_MENU_PAGE) and map onto the tabs; 16 is the Cheats tab.
constexpr int page_count=18;
enum Tab {TGeneral,TEnhancements,TAudio,TControls,TCheats,tab_count};
constexpr const char *tab_names[]={"General","Enhancements","Audio","Controls","Cheats"};
constexpr int map_legacy_page(unsigned page){
    constexpr int table[page_count]={
        TGeneral,      // 0 Display
        TControls,     // 1 Controls
        TAudio,        // 2 Audio
        TGeneral,      // 3 About
        TEnhancements, // 4 Graphics
        TEnhancements, // 5 Presets
        TEnhancements, // 6 Upscaling
        TEnhancements, // 7 CRT & HDR
        TGeneral,      // 8 Data
        TGeneral,      // 9 Gameplay
        TGeneral,      // 10 Accessibility
        TEnhancements, // 11 Lighting
        TEnhancements, // 12 Surfaces
        TEnhancements, // 13 Effects
        TEnhancements, // 14 Post
        TGeneral,      // 15 Advanced
        TCheats,       // 16 Cheats (2026-11-26)
        TGeneral       // 17 Arcade
    };
    return page<page_count?table[page]:TGeneral;
}

// ---- The Enhancements tab's quality preset: Off, Low, Medium, High, Ultra (path tracing). The tiers live in
// runtime/ui/graphics_options.h (apply_menu_enhancement_level), shared with the quality probe and the hardware defaults.
constexpr int enhancement_levels=gdl::kEnhancementLevels;
void apply_enhancement_level(gdl::PcSettings &s,int level){gdl::apply_menu_enhancement_level(s,level);}
int matching_enhancement_level(const gdl::PcSettings &s,bool rt_blocked=false){return gdl::matching_menu_enhancement_level(s,rt_blocked);}
// ---- Options extras (agent options_extras, 2026-11-26): which options each tab shows, for Revert tab and Restore
// defaults for this tab (pc_menu_copy_tab). Every keyed row of a tab is covered (tests/pc_menu_layout_tests.cpp checks it),
// with the companions that row's control sets.
void copy_preview_fields(gdl::PcSettings &to,const gdl::PcSettings &from);
bool copy_tab_fields(gdl::PcSettings &to,const gdl::PcSettings &from,int tab){
    switch(tab){
    case 0: // General: screen, interface, accessibility
        to.window_mode=from.window_mode;to.width=from.width;to.height=from.height;to.fullscreen_refresh=from.fullscreen_refresh;
        to.widescreen=from.widescreen;to.wide_gameplay=from.wide_gameplay;to.aspect_ratio=from.aspect_ratio;to.ambient_light=from.ambient_light;to.vsync=from.vsync;
        to.render_cap=from.render_cap;to.gamma=from.gamma;to.hdr=from.hdr;to.hdr_peak=from.hdr_peak;to.hdr_paper_white=from.hdr_paper_white;
        to.ui_scale=from.ui_scale;to.show_performance=from.show_performance;to.pause_unfocused=from.pause_unfocused;to.skip_boot=from.skip_boot;to.fast_loading=from.fast_loading;to.update_check=from.update_check;
        for(const auto &option:gdl::arcade::options())to.*option.member=from.*option.member;
        to.console_saves=from.console_saves;to.free_play=from.free_play;to.health_gold_cost=from.health_gold_cost;
        to.continue_countdown=from.continue_countdown;to.ingame_notifications=from.ingame_notifications;to.boss_pace=from.boss_pace;to.companion_p1=from.companion_p1;to.companion_p2=from.companion_p2;to.companion_p3=from.companion_p3;to.companion_p4=from.companion_p4;to.health_hint=from.health_hint;to.splitscreen_2p_layout=from.splitscreen_2p_layout;to.splitscreen_hud_size=from.splitscreen_hud_size;
        to.colour_assist=from.colour_assist;to.hud_opacity=from.hud_opacity;to.menu_high_contrast=from.menu_high_contrast;
        return true;
    case 1: // Enhancements: the preset's options, upscaling and frame rate, HUD style, CRT look
        // The Arcade preset is this tab's, but it also sets options of General and Audio, and the 3D scene's resolution
        // (internal_scale, on no tab): leaving it here takes all of them back, not a 512x384 scene in 4:3 without interpolation.
        if(from.scene_source)leave_arcade_original(to,from);
        to.internal_scale=from.internal_scale;to.interpolation_latency=from.interpolation_latency;
        to.camera_fov=from.camera_fov;
        for(const auto &option:gdl::graphics_options())to.*option.member=from.*option.member;
        {const std::string assist=to.colour_assist;const unsigned opacity=to.hud_opacity;
         copy_preview_fields(to,from);to.colour_assist=assist;to.hud_opacity=opacity;}
        to.aa_mode=from.aa_mode;to.interpolation=from.interpolation;to.frame_generation=from.frame_generation;
        to.low_latency=from.low_latency;to.scene_source=from.scene_source;to.preset=from.preset;
        return true;
    case 2: // Audio
        to.volume=from.volume;to.audio_boost_db=from.audio_boost_db;to.audio_music_volume=from.audio_music_volume;to.menu_music_volume=from.menu_music_volume;to.audio_ambience_volume=from.audio_ambience_volume;to.audio_device=from.audio_device;
        to.audio_spatial=from.audio_spatial;to.audio_dynamics=from.audio_dynamics;to.audio_reverb=from.audio_reverb;
        to.audio_sound_design=from.audio_sound_design;
        to.audio_kill_sound=from.audio_kill_sound;
        to.audio_resampler=from.audio_resampler;
        to.audio_music=from.audio_music;to.audio_voice=from.audio_voice;to.audio_ducking=from.audio_ducking;to.audio_effects=from.audio_effects;to.attract_sound=from.attract_sound;
        return true;
    case 3: // Controls: every player, bindings, cabinet switches, prompts
        to.first_person_fov=from.first_person_fov;to.look_sensitivity=from.look_sensitivity;to.look_deadzone=from.look_deadzone;
        to.look_vertical_sensitivity=from.look_vertical_sensitivity;
        to.gamepad_devices=from.gamepad_devices;to.analog_deadzone=from.analog_deadzone;to.smooth_analog=from.smooth_analog;
        to.rumble=from.rumble;to.rumble_strength=from.rumble_strength;
        to.rumble_hits=from.rumble_hits;to.rumble_combat=from.rumble_combat;to.rumble_pickups=from.rumble_pickups;to.rumble_progress=from.rumble_progress;
        to.hold_to_attack=from.hold_to_attack;
        to.hold_to_attack_rate=from.hold_to_attack_rate;to.keys=from.keys;to.gamepad_bindings=from.gamepad_bindings;
        to.operator_keys=from.operator_keys;to.operator_pad=from.operator_pad;to.axis_deadzone=from.axis_deadzone;
        to.stick_sensitivity=from.stick_sensitivity;to.joystick_mode=from.joystick_mode;
        to.glyph_style=from.glyph_style;to.start_opens_pause=from.start_opens_pause;
        return true;
    case 4: // Cheats
        to.cheat_unlock_characters=from.cheat_unlock_characters;to.code_characters=from.code_characters;
        return true;
    default:return false;
    }
}
int g_tab=0;
std::function<bool(const std::string&,float)> &gallery_hook(){static std::function<bool(const std::string&,float)> hook;return hook;}
constexpr unsigned operator_player=4;
gdl::PcMenuHostInfo &host_info(){static gdl::PcMenuHostInfo info;return info;}
std::atomic<unsigned> operator_inputs{0};
constexpr const char *actions[]={"Up","Down","Left","Right","Fight","Magic","Turbo","Start","Coin","Buy health"};
constexpr int trigger_threshold=16000;
float available_width(){return std::max(40.0f,ImGui::GetContentRegionAvail().x/ui::scale());}
void words(const std::string &text,ImU32 color,float size=ui::size::kBody){
    ui::text(text.c_str(),ui::Font::Regular,size,color,ImGui::GetContentRegionAvail().x);
}

// ---- Synced companion settings for consolidated enhancement controls.
// The tiers do not all pair a row with the same companions (Low keeps the plain PBR textures, Medium has mist under its
// plain sky). When the row's value completes a tier, that tier's companions are the right ones, so that putting a row
// back also puts the preset back.
bool companions_of_a_tier(gdl::PcSettings &s,const std::string &key){
    for(int level=0;level<enhancement_levels;++level){
        gdl::PcSettings tier=s,probe=s;apply_enhancement_level(tier,level);
        if(key=="material_model"){
            if(tier.material_model!=s.material_model)continue;
            probe.material_remaster=tier.material_remaster;probe.pbr_texture_detail=tier.pbr_texture_detail;
            probe.material_maps=tier.material_maps;probe.transparent_surfaces=tier.transparent_surfaces;
        }else if(key=="sky_quality"){
            if(tier.sky_quality!=s.sky_quality)continue;
            probe.realm_atmosphere=tier.realm_atmosphere;probe.ground_mist=tier.ground_mist;
        }else return false;
        if(gdl::match_menu_enhancement_tier(probe).level!=level)continue;
        s=probe;return true;
    }
    return false;
}
void sync_companions(gdl::PcSettings &s,const std::string &key){
    if(companions_of_a_tier(s,key))return;
    if(key=="material_model"){
        const bool pbr=s.material_model=="pbr";
        s.material_remaster=pbr;
        s.pbr_texture_detail=pbr?"derived":"original";
        s.material_maps=pbr?"high":"standard";
        s.transparent_surfaces=pbr?"enhanced":"original";
    }else if(key=="lighting_mood"){   // one world style: the exposure and the colour grade follow it
        const bool enhanced=s.lighting_mood!="arcade";
        s.auto_exposure=enhanced?"on":"off";
        s.color_grading=enhanced?"gothic":"off";
    }else if(key=="sky_quality"){
        s.realm_atmosphere=s.sky_quality!="off"?"on":"off";
        s.ground_mist=s.sky_quality=="ultra"?"on":"off";
    }else if(key=="damage_reactions"){
        s.projectile_feedback=s.damage_reactions;
    }else if(key=="decals"){
        s.battle_marks=s.decals!="off"?"on":"off";
    }else if(key=="widescreen"){
        if(s.widescreen&&s.aspect_ratio=="4:3")s.aspect_ratio="auto";
    }else if(key=="crt_preset"){
        if(s.crt_preset!="off"&&s.scene_source)s.crt_source="high_res";
    }
}

// ---- When a change takes effect (pc_menu_apply_timing; audited 2026-11-26, agent options_nextgen).
// Every table option (graphics_options.h) is re-read by the scene renderer through scene_source_apply on Apply (a change
// recreates it; the paused capture is drawn again with the new renderer, which builds its textures itself), anisotropy
// (GDL_SCENE_ANISO), the CRT look (presenter stage) and the HUD style (request_hud) likewise. Display mode rows ask to keep
// or revert. A catalogue note that says "next start" (skip_boot, renderer, joystick_mode) marks what is read once.
const char *apply_timing_of(const std::string &key){
    if(key=="window_mode"||key=="resolution"||key=="width"||key=="height"||key=="fullscreen_refresh")return "confirm";
    if(key=="ui_scale"||key=="menu_high_contrast"||key=="fast_loading")return "instant";
    if(key=="colour_assist"||key=="hud_opacity")return "preview";   // presenter options (options extras)
    if(const auto *option=gdl::graphics_option(key.c_str())){
        if(option->apply==gdl::OptionApply::Restart)return "restart";
        return gdl::graphics_previews_paused(*option)?"preview":"play";
    }
    if(key=="anisotropy"||key=="crt_preset"||key=="hud_style")return "preview";
    if(const auto *info=gdl::setting_info(key);info&&info->note&&std::strstr(info->note,"next start"))return "restart";
    return "apply";
}
// What a preview sends: the saved settings with every option the scene renderer and the presenter's CRT / HUD stages
// re-read taken from the draft (the table options, their companions set by the preset and consolidated rows, filtering,
// CRT look and HUD style). Everything else (display mode, upscaler, frame generation, audio, controls) stays as saved.
void copy_preview_fields(gdl::PcSettings &to,const gdl::PcSettings &from){
    for(const auto &option:gdl::graphics_options())if(option.apply==gdl::OptionApply::Live)to.*option.member=from.*option.member;
    to.anisotropy=from.anisotropy;
    to.material_remaster=from.material_remaster;to.pbr_texture_detail=from.pbr_texture_detail;to.material_maps=from.material_maps;
    to.transparent_surfaces=from.transparent_surfaces;to.realm_atmosphere=from.realm_atmosphere;to.ground_mist=from.ground_mist;
    to.projectile_feedback=from.projectile_feedback;to.battle_marks=from.battle_marks;to.floor_arrows=from.floor_arrows;
    to.rt_world_geometry=from.rt_world_geometry;to.rt_shadow_lights=from.rt_shadow_lights;to.delit_albedo=from.delit_albedo;
    to.crt_preset=from.crt_preset;to.crt_source=from.crt_source;to.hud_style=from.hud_style;to.minimal_hud=from.minimal_hud;
    to.colour_assist=from.colour_assist;to.hud_opacity=from.hud_opacity;
    to.auto_exposure=from.auto_exposure;to.color_grading=from.color_grading;   // the lighting_mood row's companions (sync_companions), no longer table options
}

#define GDL_MENU_FIELDS(X) \
    X("arcade_health_drain",arcade_health_drain) X("arcade_health_per_credit",arcade_health_per_credit) X("arcade_difficulty",arcade_difficulty) \
    X("arcade_blood",arcade_blood) X("arcade_reduce_hints",arcade_reduce_hints) X("arcade_codes",arcade_codes) X("arcade_attract_audio",arcade_attract_audio) \
    X("first_person_fov",first_person_fov) X("look_sensitivity",look_sensitivity) X("look_deadzone",look_deadzone) \
    X("look_vertical_sensitivity",look_vertical_sensitivity) \
    X("smooth_analog",smooth_analog) X("cheat_unlock_characters",cheat_unlock_characters) \
    X("console_saves",console_saves) X("free_play",free_play) X("health_gold_cost",health_gold_cost) X("continue_countdown",continue_countdown) X("ingame_notifications",ingame_notifications) X("code_characters",code_characters) X("boss_pace",boss_pace) X("companion_p1",companion_p1) X("companion_p2",companion_p2) X("companion_p3",companion_p3) X("companion_p4",companion_p4) X("health_hint",health_hint) X("splitscreen_2p_layout",splitscreen_2p_layout) X("splitscreen_hud_size",splitscreen_hud_size) \
    X("window_mode",window_mode) X("fullscreen_refresh",fullscreen_refresh) \
    X("ui_scale",ui_scale) X("show_performance",show_performance) X("pause_unfocused",pause_unfocused) X("skip_boot",skip_boot) X("fast_loading",fast_loading) X("update_check",update_check) X("volume",volume) \
    X("audio_boost_db",audio_boost_db) X("audio_music_volume",audio_music_volume) X("menu_music_volume",menu_music_volume) X("audio_ambience_volume",audio_ambience_volume) X("widescreen",widescreen) X("wide_gameplay",wide_gameplay) X("ambient_light",ambient_light) \
    X("hud_style",hud_style) X("minimal_hud",minimal_hud) X("renderer",renderer) X("internal_scale",internal_scale) \
    X("scene_source",scene_source) X("anisotropy",anisotropy) \
    X("gamma",gamma) X("aa_mode",aa_mode) X("interpolation",interpolation) \
    X("frame_generation",frame_generation) X("low_latency",low_latency) X("vsync",vsync) \
    X("vrr",vrr) X("render_cap",render_cap) X("crt_preset",crt_preset) \
    X("hdr",hdr) X("hdr_paper_white",hdr_paper_white) X("hdr_peak",hdr_peak) X("start_opens_pause",start_opens_pause) \
    X("glyph_style",glyph_style) X("rumble_strength",rumble_strength) X("rumble_hits",rumble_hits) X("rumble_combat",rumble_combat) X("rumble_pickups",rumble_pickups) X("rumble_progress",rumble_progress) X("audio_device",audio_device) \
    X("audio_dynamics",audio_dynamics) X("audio_spatial",audio_spatial) X("audio_reverb",audio_reverb) X("audio_sound_design",audio_sound_design) X("audio_kill_sound",audio_kill_sound) \
    X("audio_music",audio_music) X("audio_voice",audio_voice) X("audio_ducking",audio_ducking) X("audio_effects",audio_effects) X("attract_sound",attract_sound) \
    X("ray_traced_lighting",ray_traced_lighting) X("ray_traced_gi",ray_traced_gi) X("draw_distance",draw_distance) \
    X("motion_blur",motion_blur) X("gpu_fx",gpu_fx) X("decals",decals) X("path_tracing",path_tracing) X("rt_reflections",rt_reflections) X("bounce_quality",bounce_quality) X("bounce_depth",bounce_depth) X("translucent_shadows",translucent_shadows) X("god_rays",god_rays) \
    X("special_fx",special_fx) X("special_fx_flash",special_fx_flash) X("special_fx_distortion",special_fx_distortion) X("reduced_motion",reduced_motion) \
    X("contact_shadows",contact_shadows) X("parallax_relief",parallax_relief) X("water_quality",water_quality) \
    X("volumetric_lighting",volumetric_lighting) X("scene_depth_of_field",scene_depth_of_field) X("title_cinematic_camera",title_cinematic_camera) X("camera_smoothing",camera_smoothing) X("camera_stick",camera_stick) X("camera_fov",camera_fov) \
    X("keep_hero_weapon",keep_hero_weapon) X("summoning_effects",summoning_effects) X("living_slimes",living_slimes) X("slime_generators",slime_generators) X("dismemberment",dismemberment) X("damage_reactions",damage_reactions) \
    X("death_spectacle",death_spectacle) X("particle_quality",particle_quality) \
    X("material_model",material_model) X("environment_lighting",environment_lighting) X("sky_quality",sky_quality) \
    X("lighting_mood",lighting_mood) X("auto_exposure",auto_exposure) X("rt_specular",rt_specular) \
    X("baked_light_sources",baked_light_sources) X("hero_light",hero_light) X("living_flames",living_flames) \
    X("character_lighting",character_lighting) \
    X("surface_weathering",surface_weathering) X("living_fog",living_fog) X("dynamic_weather",dynamic_weather) X("interactive_surfaces",interactive_surfaces) \
    X("geometry_detail",geometry_detail) X("character_models",character_models) X("hero_physics",hero_physics) X("character_shading",character_shading) X("pickup_models",pickup_models) X("color_grading",color_grading) X("select_3d_models",select_3d_models) /* select3d */ \
    X("hd_world_textures",hd_world_textures) X("hd_hud_textures",hd_hud_textures) X("hd_movies",hd_movies) X("gore",gore) \
    X("colour_assist",colour_assist) X("hud_opacity",hud_opacity) X("menu_high_contrast",menu_high_contrast)
#define GDL_MENU_PLAYER_FIELDS(X) \
    X("p.device",gamepad_devices) X("p.threshold",analog_deadzone) X("p.hold",hold_to_attack) X("p.hold_rate",hold_to_attack_rate) \
    X("p.rumble",rumble)

std::string shown(const std::string &v){return v.empty()?std::string("(empty)"):v;}
std::string shown(bool v){return v?"on":"off";}
std::string shown(unsigned v){return std::to_string(v);}
std::string shown(int v){return std::to_string(v);}
std::string shown(float v){char text[32];std::snprintf(text,sizeof(text),"%.3g",double(v));return text;}

std::string row_value(const gdl::PcSettings &s,const std::string &key,int player){
    if(key=="widescreen")return s.widescreen?"widescreen":"4:3";
    if(key=="frame_generation")return s.frame_generation!="off"?s.frame_generation:(s.interpolation?std::string("smooth"):std::string("arcade"));
#define GDL_VALUE(name,field) if(key==name)return shown(s.field);
    GDL_MENU_FIELDS(GDL_VALUE)
#undef GDL_VALUE
#define GDL_PLAYER_VALUE(name,field) if(key==name)return shown(s.field[size_t(std::clamp(player,0,3))]);
    GDL_MENU_PLAYER_FIELDS(GDL_PLAYER_VALUE)
#undef GDL_PLAYER_VALUE
    if(key=="resolution")return std::to_string(s.width)+" x "+std::to_string(s.height);
    return {};
}

void row_reset(gdl::PcSettings &s,const std::string &key,int player){
    const gdl::PcSettings d;
    if(key=="widescreen"){s.widescreen=d.widescreen;s.wide_gameplay=d.wide_gameplay;sync_companions(s,key);return;}
    if(key=="frame_generation"){s.frame_generation=d.frame_generation;s.interpolation=d.interpolation;return;}
#define GDL_RESET(name,field) if(key==name){s.field=d.field;sync_companions(s,key);return;}
    GDL_MENU_FIELDS(GDL_RESET)
#undef GDL_RESET
#define GDL_PLAYER_RESET(name,field) if(key==name){const size_t p=size_t(std::clamp(player,0,3));s.field[p]=d.field[p];return;}
    GDL_MENU_PLAYER_FIELDS(GDL_PLAYER_RESET)
#undef GDL_PLAYER_RESET
    if(key=="resolution"){s.width=d.width;s.height=d.height;}
}

void log_row(const char *key,const char *label,bool usable){
    static const char *path=std::getenv("GDL_MENU_ROWS_LOG");
    if(!path||!*path)return;
    static std::unordered_map<std::string,bool> seen;
    const char *tab=tab_names[std::clamp(g_tab,0,int(tab_count)-1)];
    const std::string id=std::string(key?key:"-")+"\t"+label+"\t"+tab+(host_info().gpu_pipeline?"":"\treduced");   // the reduced menu is logged apart
    static std::unordered_map<std::string,int> frame_of;
    const int frame=ImGui::GetCurrentContext()?ImGui::GetFrameCount():0;
    // A fresh ImGui context starts the frame counter over. A row visible
    // only on the takeover frame can have the same number in two contexts.
    static int previous_frame=0;
    if(frame<previous_frame)frame_of.clear();
    previous_frame=frame;
    auto &last=frame_of[id];
    if(last==frame&&frame!=0)if(FILE *f=std::fopen(path,"ab")){std::fprintf(f,"!duplicate\t%s\t0\t%s\n",label,tab);std::fclose(f);}
    last=frame;
    if(seen.count(id))return;
    seen[id]=true;
    if(FILE *f=std::fopen(path,"ab")){std::fprintf(f,"%s\t%s\t%d\t%s\n",key?key:"-",label,usable?1:0,tab);std::fclose(f);}
}

struct RowInfo {
    std::string key,label,text;
    int player=0;
    bool usable=true,changed=false,non_default=false;
    std::string value,default_value;
    gdl::GpuCost cost=gdl::GpuCost::None;
    const char *timing="";  // apply_timing_of(key); empty for rows without a setting (buttons)
};
// Labels of the keyed rows drawn so far (the note after Apply names the options that wait for the next start).
std::unordered_map<std::string,std::string> &row_labels(){static std::unordered_map<std::string,std::string> labels;return labels;}
bool &restart_tags_enabled(){static bool on=true;return on;}

gdl::GpuCost hand_drawn_cost(const std::string &key,const gdl::PcSettings &s){
    using gdl::GpuCost;
    if(key=="aa_mode"){
        if(s.aa_mode=="msaa2")return GpuCost::Low;
        if(s.aa_mode=="msaa4"||s.aa_mode=="dlaa")return GpuCost::Medium;
        if(s.aa_mode=="msaa8")return GpuCost::High;
        return GpuCost::None;
    }
    if(key=="frame_generation")return s.frame_generation=="off"?GpuCost::None:GpuCost::Low;
    if(key=="interpolation")return s.interpolation?GpuCost::Low:GpuCost::None;
    if(key=="anisotropy")return s.anisotropy>=8?GpuCost::Low:GpuCost::None;
    if(key=="crt_preset")return s.crt_preset=="off"?GpuCost::None:(s.crt_preset=="arcade_cabinet"||s.crt_preset=="royale"||s.crt_preset=="kurozumi"||s.crt_preset=="guest"||s.crt_preset=="guest_hd")?GpuCost::Medium:GpuCost::Low;
    return GpuCost::None;
}

struct Rows {
    const gdl::PcSettings *draft=nullptr,*saved=nullptr;
    int player=0;
    std::vector<std::string> keys;
    RowInfo focus,hover;
    const char* companion_hint=nullptr;
    bool roster=false;
    bool have_focus=false,have_hover=false;
    float focus_top=0,focus_bottom=-1;
    float next_top=0,next_bottom=-1;
    ImGuiID focus_window=0,next_window=0;
    ImGuiID last_nav_id=0,seen_nav_id=0;
    bool focus_first=false,saw_first_row=false,nav_moved_y=false,scroll_override=false;
};
Rows &rows(){static Rows value;return value;}
// Rows with multiple actions can claim initial focus on the first one.
void focus_first_control(){
    if(rows().focus_first&&GImGui->LastItemData.ID){
        auto *window=ImGui::GetCurrentWindow();
        ImGui::SetFocusID(GImGui->LastItemData.ID,window);
        if(rows().roster&&!window->ClipRect.Contains(GImGui->LastItemData.Rect))ImGui::SetScrollHereY(0.5f);
        GImGui->NavCursorVisible=true;rows().focus_first=false;
    }
}

const char *current_tab_name(){return tab_names[std::clamp(g_tab,0,int(tab_count)-1)];}
void nav_log(char kind,const std::string &label){
    static const char *path=std::getenv("GDL_UI_NAV_LOG");
    if(!path||!*path)return;
    static std::unordered_map<std::string,bool> seen;
    const std::string line=std::string(1,kind)+"\t"+current_tab_name()+"\t"+label;
    if(seen.count(line))return;
    seen[line]=true;
    if(FILE *f=std::fopen(path,"ab")){std::fprintf(f,"%s\n",line.c_str());std::fclose(f);}
}

void section(const char *title){
    const auto &p=ui::palette();
    ui::gap(10);
    gdl::ui_layout::Hideable hide;hide.begin();
    const ImVec2 at=ImGui::GetCursorScreenPos();
    const float width=ImGui::GetContentRegionAvail().x;
    std::string upper=title;for(auto &ch:upper)ch=char(std::toupper(static_cast<unsigned char>(ch)));
    const ImVec2 e=gdl::ui_layout::text(ImGui::GetWindowDrawList(),"body",std::string("section:")+title,at,upper,ui::Font::Semibold,ui::size::kDetail,p.accent,width);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(at.x+e.x+ui::px(12),at.y+e.y*0.55f),ImVec2(at.x+width,at.y+e.y*0.55f),ui::fade(p.accent,0.25f),std::max(1.0f,ui::scale()));
    ImGui::Dummy(ImVec2(width,e.y));
    hide.end(at.y,at.y+e.y,std::string("section:")+title);
    ui::gap(3);
}

void note(const std::string &text,ImU32 color){
    gdl::ui_layout::Hideable hide;hide.begin();
    const ImVec2 at=ImGui::GetCursorScreenPos();
    const float width=ImGui::GetContentRegionAvail().x;
    const ImVec2 e=ui::text_size(text.c_str(),ui::Font::Regular,ui::size::kDetail,width);
    ui::text(text.c_str(),ui::Font::Regular,ui::size::kDetail,color,width);
    gdl::ui_layout::item("body","note:"+text.substr(0,24),ImRect(at,at+ImVec2(std::min(e.x,width),e.y)),std::min(e.x,width),width);
    hide.end(at.y,at.y+e.y,"note:"+text.substr(0,24));
    ui::gap(6);
}

template<class Control>
void row(const char *label,const char *description,Control control,const char *key=nullptr,bool usable=true){
    log_row(key,label,usable);
    auto &r=rows();
    const auto &p=ui::palette();
    ImGui::PushID(label);
    gdl::ui_layout::Hideable hide;hide.begin();
    ImGuiWindow *window=ImGui::GetCurrentWindow();
    const float top=ImGui::GetCursorPosY();
    const ImVec2 screen_top=ImGui::GetCursorScreenPos();
    RowInfo info;info.label=label;info.text=description?description:"";info.player=r.player;info.usable=usable;
    if(key&&r.draft&&r.saved){
        info.key=key;info.value=row_value(*r.draft,key,r.player);
        info.changed=info.value!=row_value(*r.saved,key,r.player);
        static const gdl::PcSettings defaults;   // built once: a PcSettings is large and this runs for every keyed row every frame
        info.default_value=row_value(defaults,key,r.player);
        info.non_default=info.value!=info.default_value;
        if(usable)r.keys.push_back(key);
        info.timing=apply_timing_of(key);
        row_labels()[key]=label;
        if(const auto *option=gdl::graphics_option(key))info.cost=gdl::graphics_cost(*option,*r.draft);
        else info.cost=hand_drawn_cost(key,*r.draft);
    }
    const float width=ImGui::GetContentRegionAvail().x;
    if(r.focus_bottom>r.focus_top&&r.focus_window==window->ID&&std::fabs(r.focus_top-top)<0.5f)
        gdl::ui_layout::focus_bar(window->DrawList,ImRect(ImVec2(screen_top.x-ui::px(10),screen_top.y),ImVec2(screen_top.x+width+ui::px(4),screen_top.y+(r.focus_bottom-r.focus_top))),ui::scale());
    const float gutter=ui::px(14),pad=ui::px(3);
    const float control_x=std::floor(width*(r.roster?0.34f:0.48f)),control_w=width-control_x;
    const float label_w=std::floor(width*(r.roster?0.32f:0.46f))-gutter;
    ImGui::SetCursorScreenPos(ImVec2(screen_top.x+control_x,screen_top.y+pad));
    ImGui::BeginGroup();
    control(control_w/ui::scale());
    const bool operable=usable&&!(GImGui->LastItemData.ItemFlags&ImGuiItemFlags_Disabled);
    const bool is_first_row=operable&&!r.saw_first_row;
    if(operable){r.saw_first_row=true;focus_first_control();}
    ImGui::EndGroup();
    if(operable)nav_log('D',label);
    const bool control_focused=ImGui::IsItemFocused()||ImGui::IsItemActive();
    gdl::ui_layout::last_item("body",std::string("control:")+label);
    const ImRect control_rect(ImGui::GetItemRectMin(),ImGui::GetItemRectMax());
    const float first_line=control_rect.GetHeight()<=ui::px(40)?control_rect.GetHeight():ui::px(36);
    {
        const ImVec2 e=ui::text_size(label,ui::Font::Semibold,ui::size::kBody);
        const float mid=control_rect.GetHeight()>1?control_rect.Min.y+first_line*0.5f:screen_top.y+pad+ui::px(11);
        const ImVec2 at(screen_top.x+gutter,std::round(mid-e.y*0.5f));
        if(info.changed)theme::gem(window->DrawList,ImVec2(screen_top.x+ui::px(4),at.y+e.y*0.5f),ui::px(4.5f),p.accent);
        gdl::ui_layout::text(window->DrawList,"body",std::string("label:")+label,at,label,ui::Font::Semibold,ui::size::kBody,
            usable?(info.changed?p.accent:p.text):ui::fade(p.text,0.45f),label_w);
        // Right end of the label column: the GPU cost as three small gems (1 Low, 2 Medium, 3 High; nothing when free) and,
        // left of it, a "Restart" tag on options that wait for the next start. Each is left out when the label needs the room.
        float right=screen_top.x+std::floor(width*0.47f)-ui::px(6);
        const float min_left=at.x+e.x+ui::px(12);
        if(info.cost!=gdl::GpuCost::None&&usable){
            const float r=std::max(2.5f,ui::px(4.2f)),step=std::round(r*2.6f),w=step*2+r*2;
            if(right-w>=min_left){
                const float cy=std::round(mid);
                const int filled=int(info.cost);
                for(int i=0;i<3;++i){
                    const ImVec2 c(right-w+r+step*float(i),cy);
                    if(i<filled)theme::gem(window->DrawList,c,r,ui::fade(p.accent,0.9f));
                    else{
                        const ImVec2 q[4]={c+ImVec2(0,-r),c+ImVec2(r*0.8f,0),c+ImVec2(0,r),c+ImVec2(-r*0.8f,0)};
                        window->DrawList->AddPolyline(q,4,ui::fade(p.tertiary,0.55f),std::max(1.0f,r*0.28f),ImDrawFlags_Closed);
                    }
                }
                gdl::ui_layout::item("body",std::string("cost:")+label,ImRect(ImVec2(right-w,cy-r),ImVec2(right,cy+r)));
                right-=w+ui::px(10);
            }
        }
        if(usable&&restart_tags_enabled()&&std::strcmp(info.timing,"restart")==0){
            const char *tag="Restart";
            const ImVec2 te=ui::text_size(tag,ui::Font::Regular,ui::size::kDetail);
            const float padx=ui::px(6),h=std::round(te.y+ui::px(3)),w=te.x+padx*2;
            if(right-w>=min_left){
                const ImVec2 a(std::round(right-w),std::round(mid-h*0.5f)),b(std::round(right),std::round(mid+h*0.5f));
                window->DrawList->AddRectFilled(a,b,ui::fade(p.tertiary,0.10f),h*0.5f);
                window->DrawList->AddRect(a,b,ui::fade(p.tertiary,0.55f),h*0.5f,std::max(1.0f,ui::scale()));
                gdl::ui_layout::text(window->DrawList,"body",std::string("restart:")+label,ImVec2(a.x+padx,std::round(mid-te.y*0.5f)),tag,ui::Font::Regular,ui::size::kDetail,p.tertiary);
            }
        }
    }
    const float bottom_screen=std::max(control_rect.Max.y,screen_top.y+pad+ui::px(22))+pad;
    ImGui::SetCursorScreenPos(ImVec2(screen_top.x,bottom_screen));
    ImGui::Dummy(ImVec2(width,0));
    const float bottom=top+(bottom_screen-screen_top.y);
    ImGuiContext &g=*GImGui;
    bool here=control_focused;
    if(!here&&g.NavWindow==window&&g.NavId){
        const ImRect nav=ImGui::WindowRectRelToAbs(window,window->NavRectRel[0]);
        const float mid=(nav.Min.y+nav.Max.y)*0.5f;
        here=mid>=screen_top.y&&mid<screen_top.y+(bottom-top);
    }
    if(!(here&&g.NavCursorVisible))hide.end(screen_top.y,bottom_screen,std::string("row:")+label);
    if(here){
        r.focus=info;r.have_focus=true;r.next_top=top;r.next_bottom=bottom;r.next_window=window->ID;
        if(g.NavCursorVisible){
            nav_log('V',label);
            if(!r.scroll_override&&g.NavId){
                r.seen_nav_id=g.NavId;
                if(g.NavId!=r.last_nav_id||r.nav_moved_y){
                    const float vis_top=window->ClipRect.Min.y,vis_bot=window->ClipRect.Max.y;
                    const float margin=std::min(ui::px(28),std::max(0.0f,(vis_bot-vis_top-(bottom_screen-screen_top.y))*0.5f));
                    if(is_first_row){
                        if(window->Scroll.y>0.0f)ImGui::SetScrollY(0.0f);
                    }else if(screen_top.y<vis_top+margin){
                        ImGui::SetScrollY(std::max(0.0f,window->Scroll.y-((vis_top+margin)-screen_top.y)));
                    }else if(bottom_screen>vis_bot-margin){
                        ImGui::SetScrollY(std::min(window->ScrollMax.y,window->Scroll.y+(bottom_screen-(vis_bot-margin))));
                    }
                }
            }
        }
    }
    if(ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)&&ImGui::IsMouseHoveringRect(ImVec2(window->Pos.x,screen_top.y),ImVec2(window->Pos.x+window->Size.x,screen_top.y+(bottom-top)),false)){
        r.hover=info;r.have_hover=true;
    }
    // Diagnostic (headless captures of the help strip, docs/option_previews.md): GDL_MENU_HELP_KEY=KEY shows that row's help
    // as if the pointer were over it.
    if(static const char *const help_key=std::getenv("GDL_MENU_HELP_KEY");help_key&&key&&std::strcmp(help_key,key)==0){r.hover=r.focus=info;r.have_hover=r.have_focus=true;}
    ImGui::PopID();
}

template<class Control>
void field(float width,Control control){
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(ui::px(10),ui::px(6)));
    ImGui::PushStyleColor(ImGuiCol_FrameBg,ui::palette().control);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered,ui::palette().control_hover);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive,ui::palette().control_active);
    ImGui::PushStyleColor(ImGuiCol_SliderGrab,ui::palette().primary);
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive,ui::palette().primary_hover);
    ImGui::SetNextItemWidth(ui::px(width));control();
    ImGui::PopStyleColor(5);ImGui::PopStyleVar();
}

template<class Control>
void dimmed(bool dim,Control control){
    ImDrawList *list=ImGui::GetWindowDrawList();const int first=list->VtxBuffer.Size;
    ImGui::BeginDisabled(dim);control();ImGui::EndDisabled();
    if(!dim)return;
    for(int i=first;i<list->VtxBuffer.Size;++i){
        ImU32 &color=list->VtxBuffer[i].col;
        const ImU32 alpha=((color>>IM_COL32_A_SHIFT)&0xffu)*45u/100u;
        color=(color&~IM_COL32_A_MASK)|(alpha<<IM_COL32_A_SHIFT);
    }
}

// Rules every PC in a party shares (main.cpp network_inputs): the rows that set them are shown, greyed, with the reason.
// The Frame rate row's names for gdl::kRenderCaps.
std::string render_cap_name(unsigned cap){return cap==30?"Original (30 FPS)":cap==0?"Uncapped":std::to_string(cap)+" FPS";}
std::string party_fixed(){return gdl::pc_menu_multiplayer()?"online and LAN games use shared rules":"";}
template<class Control>
void setting_row(const char *key,const char *label,const char *description,Control control,const std::string &blocked={}){
    // Build limitations are permanent. Keep temporary locks (e.g. party
    // rules) visible with their reason, so players know how to change them.
    if(!host_info().gpu_pipeline&&!gdl::pc_menu_platform_block(key).empty())return;
    const auto *info=gdl::setting_info(key);
    const bool stored=info&&info->status==gdl::SettingStatus::Stored;
    if(stored&&!std::getenv("GDL_MENU_SHOW_HIDDEN"))return;
    std::string text=description?description:"";
    const bool off=!blocked.empty();
    if(stored)text=std::string("Not available yet: ")+info->note+".";
    else if(!blocked.empty())text=std::string("Unavailable - ")+blocked+".";

    row(label,text.c_str(),[&](float width){dimmed(stored||off,[&]{control(width);});},key,!stored&&!off);
}

int index_of(const std::vector<const char*> &values,const std::string &value){
    for(size_t i=0;i<values.size();++i)if(value==values[i])return int(i);
    return 0;
}

bool choice(const char *id,const std::vector<const char*> &values,const std::vector<std::string> &names,std::string &value,float width){
    int index=index_of(values,value);
    if(!ui::dropdown(id,names,index,width))return false;
    value=values[size_t(index)];return true;
}

bool has_dll(const gdl::PcMenuHostInfo &info,const char *name){
    return std::any_of(info.runtime_dlls.begin(),info.runtime_dlls.end(),[&](const std::string &file){
        if(file.size()!=std::strlen(name))return false;
        for(size_t i=0;i<file.size();++i)if(std::tolower(static_cast<unsigned char>(file[i]))!=std::tolower(static_cast<unsigned char>(name[i])))return false;
        return true;
    });
}

bool escape_event(const SDL_Event &event){
    return (event.type==SDL_EVENT_KEY_DOWN&&!event.key.repeat&&(event.key.scancode==SDL_SCANCODE_ESCAPE||event.key.scancode==SDL_SCANCODE_F1))||
        (event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN&&event.gbutton.button==SDL_GAMEPAD_BUTTON_GUIDE)||gdl::is_menu_chord(event);
}

theme::Pad pad_kind(SDL_GamepadType type){
    switch(type){
    case SDL_GAMEPAD_TYPE_PS3:case SDL_GAMEPAD_TYPE_PS4:case SDL_GAMEPAD_TYPE_PS5:return theme::Pad::PlayStation;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:return theme::Pad::Nintendo;
    case SDL_GAMEPAD_TYPE_XBOX360:case SDL_GAMEPAD_TYPE_XBOXONE:return theme::Pad::Xbox;
    default:return theme::Pad::Generic;
    }
}
}

namespace gdl {
bool is_menu_chord(const SDL_Event &event){
    if(event.type!=SDL_EVENT_GAMEPAD_BUTTON_DOWN)return false;
    const auto button=event.gbutton.button;
    if(button!=SDL_GAMEPAD_BUTTON_LEFT_STICK&&button!=SDL_GAMEPAD_BUTTON_RIGHT_STICK)return false;
    SDL_Gamepad *pad=SDL_GetGamepadFromID(event.gbutton.which);
    return pad&&SDL_GetGamepadButton(pad,button==SDL_GAMEPAD_BUTTON_LEFT_STICK?SDL_GAMEPAD_BUTTON_RIGHT_STICK:SDL_GAMEPAD_BUTTON_LEFT_STICK);
}

struct PcMenu::Impl {
    enum class BindingDialog { None,Choose,Waiting };
    PcMenuCallbacks host;
    SettingsTransaction transaction;
    bool opened=false,request_focus=false;
    bool coop_only=false;   // open_coop: the Local Co-op page alone (split-screen pause menu)
    unsigned squad_humans=0;
    RallyBindings squad_bindings;
    std::array<uint8_t,4> squad_controls{};
    bool saved_squad=false;
    CompanionParty companion_party() const {
        return {squad_humans|(host.companion_humans?host.companion_humans():0u)};
    }
    int page=0,player=0;
    // Disclosure is local to the menu. It never changes a preset or a save.
    bool lighting_details=false,world_details=false,effect_details=false,vibration_details=false;
    bool details_row(bool &expanded,const char *label,const char *help){
        row(label,help,[&](float width){
            // Stable ID keeps controller focus on the button as its text changes.
            if(ui::button(expanded?"Show less###details":"Show more###details",ui::Kind::Secondary,width))
                expanded=!expanded;
        });
        return expanded;
    }
    BindingDialog binding_dialog=BindingDialog::None;
    unsigned binding_player=0,binding_action=0;
    bool binding_gamepad=false,open_binding_popup=false;
    uint32_t capture_instance=0;
    std::unordered_map<uint32_t,std::array<bool,2>> trigger_armed;
    std::vector<MenuGamepad> devices;
    // The host's display-mode and audio-device lists allocate and query SDL: asked at most twice a second, not on every drawn frame.
    double caps_at=-10,audio_list_at=-10;MenuDisplayCapabilities caps_cache;std::vector<std::string> audio_cache;
    const MenuDisplayCapabilities &display_caps(){
        const double now=ImGui::GetTime();
        if(now-caps_at>0.5||now<caps_at){caps_at=now;caps_cache=host.display_capabilities();}   // may throw: the caller keeps its guard
        return caps_cache;
    }
    const std::vector<std::string> &audio_device_names(){
        const double now=ImGui::GetTime();
        if(now-audio_list_at>0.5||now<audio_list_at){audio_list_at=now;audio_cache=host.audio_devices();}
        return audio_cache;
    }
    std::string feedback,error;
    float previous_volume=1.0f;
    // Each tab remembers its section. Returning always starts on a visible control,
    // even when a preset or a different player changed which rows are available.
    std::array<int,tab_count> groups{};
    const std::vector<std::string> &sections()const{
        static const std::vector<std::string> none, general={"Display","Gameplay","Arcade","Interface","Co-op","System"},
            graphics={"Quality","Lighting","World","Effects","Camera & HUD"},
            audio={"Volume & output","Sound & music"}, controls={"Controller","Bindings","Vibration"};
        if(coop_only)return none;
        switch(page){
        case TGeneral:return general;
        case TEnhancements:return host_info().gpu_pipeline?graphics:none;
        case TAudio:return audio;
        case TControls:return controls;
        default:return none;
        }
    }
    int current_group()const{return sections().empty()?0:groups[page];}
    void select_legacy(unsigned id){
        page=map_legacy_page(id);
        constexpr int section_ids[page_count]={0,0,0,5,0,0,0,4,5,1,3,1,2,3,4,5,0,2};
        groups[page]=section_ids[id];
        focus_content=true;
    }
    void step_section(int direction){
        const int count=int(sections().size());
        if(!count)return;
        groups[page]=(current_group()+direction+count)%count;
        focus_content=true;
    }
    void section_bar(ImRect &area,float s){
        const auto &names=sections();
        if(names.empty())return;
        ImGui::PushID(page);
        ImGui::SetCursorScreenPos(area.Min);
        const auto dev=prompt_device();
        const char *pad_hint=dev==gdl::ui_layout::Device::PlayStation?"L1 / R1":dev==gdl::ui_layout::Device::Nintendo?"L / R":"LB / RB";
        const char *hint=gdl::ui_layout::gamepad_last()?pad_hint:"[   ]";
        const float hint_width=ui::text_size(hint,ui::Font::Semibold,ui::size::kDetail).x+ui::px(18);
        const float width=(area.GetWidth()-hint_width)/s;
        const float cell=(width-6.0f*(names.size()-1))/names.size();
        const bool compact=std::any_of(names.begin(),names.end(),[&](const auto &name){
            return ui::text_size(name.c_str(),ui::Font::Semibold,ui::size::kBody).x>ui::px(cell-42);
        });
        if(compact){
            if(ui::dropdown("##section",names,groups[page],width))focus_content=true;
            gdl::ui_layout::last_item("body","section picker");
        }else{
            for(int i=0;i<int(names.size());++i){
                if(i)ImGui::SameLine(0,ui::px(6));
                if(ui::button(names[i].c_str(),i==current_group()?ui::Kind::Primary:ui::Kind::Secondary,cell,true,32)){
                    groups[page]=i;focus_content=true;
                }
                gdl::ui_layout::last_item("body","section:"+names[i]);
            }
        }
        const float bottom=ImGui::GetItemRectMax().y;
        const float hint_y=(area.Min.y+bottom-ui::text_size(hint,ui::Font::Semibold,ui::size::kDetail).y)*0.5f;
        gdl::ui_layout::text(ImGui::GetWindowDrawList(),"body","section shortcut",
            ImVec2(area.Max.x-hint_width+ui::px(10),hint_y),hint,ui::Font::Semibold,ui::size::kDetail,ui::palette().secondary);
        area.Min.y=std::min(area.Max.y-1,bottom+ui::px(4));
        ImGui::PopID();
    }
    ImGuiWindow *content_window=nullptr;
    bool focus_content=false,busy_last=false;
    int shown_page=-1,shown_group=-1,open_frames=0;
    bool open_on_page=false;
    RowInfo last_focus;bool last_focus_valid=false;
    bool gamepad_last=false;
    theme::Pad pad_style=theme::Pad::Xbox;

    // ======== Live preview, before / after compare and the performance readout (2026-11-26, agent options_nextgen) ========
    // The host shows `previewed` on the paused scene (nullopt: the saved settings). The target is the saved settings with
    // the draft's preview-class options (pc_menu_preview_settings), or the highlighted entry of an open list after it has
    // been highlighted for a moment, or the saved settings while Before is held. Back, Revert and closing return to the
    // saved settings; Apply hands the scene over to the applied settings.
    enum class Peek { None,Before,After };
    Peek peek=Peek::None;
    bool preview_failed=false;
    std::optional<PcSettings> previewed,highlight;
    std::string highlight_key;double highlight_since=0,preview_sent_at=-10;
    bool highlight_seen=false;
    MenuPerformance perf;bool perf_valid=false;double perf_at=-10;
    std::string restart_note;
    // Diagnostics for headless pictures of the in-game states (docs: build receipts only): GDL_MENU_TEST_SCENE=FILE.ppm draws
    // that picture as the paused game behind the menu and makes the menu behave as in a game session (previews go nowhere);
    // GDL_MENU_TEST_PERF="play_fps=..;play_ms=..;ms=..;hz=..;w=..;h=..;vram_gb=..;budget_gb=..;gpu=NAME" stands in for the host's
    // measurements; GDL_MENU_TEST_PEEK=before|after holds the compare.
    ImTextureData *test_scene=nullptr;bool test_scene_tried=false;
    static const char *test_env(const char *name){const char *v=std::getenv(name);return v&&*v?v:nullptr;}
    bool scene_behind()const{return host_info().game_session||test_scene;}
    // The fullscreen live preview on the paused game (and its Before / After compare) was removed 2026-11-29: recreating the
    // renderer while options changed crashed the game. Options now take effect only with Apply.
    bool can_preview()const{return false;}
    void load_test_scene(){
        if(test_scene_tried)return;
        test_scene_tried=true;
        const char *path=test_env("GDL_MENU_TEST_SCENE");
        if(!path)return;
        std::ifstream in(std::filesystem::u8path(path),std::ios::binary);
        std::string magic;int w=0,h=0,maxv=0;
        in>>magic>>w>>h>>maxv;in.get();
        if(!in||magic!="P6"||w<=0||h<=0||w>8192||h>8192||maxv!=255){std::cout<<"GDL_MENU_TEST_SCENE: not a binary PPM: "<<path<<std::endl;return;}
        std::vector<unsigned char> rgb(size_t(w)*size_t(h)*3);
        in.read(reinterpret_cast<char*>(rgb.data()),std::streamsize(rgb.size()));
        if(!in){std::cout<<"GDL_MENU_TEST_SCENE: short file: "<<path<<std::endl;return;}
        auto *tex=IM_NEW(ImTextureData)();
        tex->Create(ImTextureFormat_RGBA32,w,h);
        unsigned char *px=static_cast<unsigned char*>(tex->GetPixels());
        for(size_t i=0;i<size_t(w)*size_t(h);++i){px[i*4]=rgb[i*3];px[i*4+1]=rgb[i*3+1];px[i*4+2]=rgb[i*3+2];px[i*4+3]=255;}
        tex->UseColors=true;
        ImGui::RegisterUserTexture(tex);
        test_scene=tex;
    }
    void draw_test_scene(ImDrawList *bg,ImVec2 display){
        if(!test_scene)return;
        // Cover the window, keeping the picture's shape (as the game fills a widescreen window).
        const float sw=float(test_scene->Width),sh=float(test_scene->Height);
        const float k=std::max(display.x/sw,display.y/sh);
        const ImVec2 size(sw*k,sh*k),a((display.x-size.x)*0.5f,(display.y-size.y)*0.5f);
        bg->AddImage(test_scene->GetTexRef(),a,a+size);
    }
    void read_performance(){
        if(ImGui::GetTime()-perf_at<0.5)return;
        perf_at=ImGui::GetTime();
        if(const char *spec=test_env("GDL_MENU_TEST_PERF")){
            MenuPerformance t;std::stringstream in(spec);std::string item;
            while(std::getline(in,item,';')){
                const auto eq=item.find('=');if(eq==std::string::npos)continue;
                const std::string k=item.substr(0,eq),v=item.substr(eq+1);const double x=std::atof(v.c_str());
                if(k=="play_fps")t.play_fps=x;else if(k=="play_ms")t.play_scene_gpu_ms=x;else if(k=="ms")t.scene_gpu_ms=x;
                else if(k=="hz")t.refresh_hz=x;else if(k=="w")t.output_width=uint32_t(x);else if(k=="h")t.output_height=uint32_t(x);
                else if(k=="vram_gb")t.vram_used=uint64_t(x*1073741824.0);else if(k=="budget_gb")t.vram_budget=uint64_t(x*1073741824.0);
                else if(k=="gpu")t.gpu_name=v;
            }
            perf=t;perf_valid=true;return;
        }
        if(!host.performance){perf_valid=false;return;}
        try{perf=host.performance();perf_valid=true;}catch(const std::exception&){perf_valid=false;}
    }
    PcSettings preview_target()const{
        const auto &saved=transaction.saved();
        if(peek==Peek::Before)return saved;
        const bool dwelt=highlight&&ImGui::GetTime()-highlight_since>=0.35;
        return pc_menu_preview_settings(saved,dwelt?*highlight:transaction.draft());
    }
    void send_preview(const PcSettings &target){
        const bool restoring=target==transaction.saved();
        if(!preview_failed||restoring){
            try{
                if(host.preview)host.preview(target);
            }catch(const std::exception &e){
                preview_failed=true;error=std::string("Live preview stopped: ")+e.what();
            }
        }
        preview_sent_at=ImGui::GetTime();
        if(restoring)previewed.reset();else previewed=target;
    }
    void update_preview(){
        if(quality_run)return;   // options extras: the detection shows its own candidates
        if(!highlight_seen)highlight.reset();
        highlight_seen=false;
        if(!can_preview()){if(previewed)send_preview(transaction.saved());return;}
        const PcSettings target=preview_target();
        if(target==(previewed?*previewed:transaction.saved()))return;
        // A held compare switches at once; edits are sent at most every 0.15 s (the renderer is recreated each time).
        if(peek==Peek::None&&ImGui::GetTime()-preview_sent_at<0.15)return;
        send_preview(target);
    }
    void end_preview(){if(previewed)send_preview(transaction.saved());highlight.reset();peek=Peek::None;}
    // The highlighted entry of the open list of the dropdown just drawn (`id`), as a whole draft with it chosen.
    void note_highlight(const char *id,const std::string &key,const std::function<void(PcSettings&,int)> &choose){
        const int index=ui::dropdown_highlight(id);
        if(index<0)return;
        PcSettings candidate=transaction.draft();
        choose(candidate,index);
        if(!highlight||highlight_key!=key||!(*highlight==candidate)){highlight=candidate;highlight_key=key;highlight_since=ImGui::GetTime();}
        highlight_seen=true;
    }
    // Apply & save, then the note on what waits for the next start. A display preview pending confirmation is not
    // touched; otherwise Apply (or its failed restore) leaves the session on one of the full settings, so no preview remains.
    SettingsTransaction::Result apply_and_save(){
        const bool blocked=transaction.requires_revert();
        // Play continues behind the menu. A controller taken over
        // since editing started keeps its saved choice, even after Fill.
        if(!blocked&&opened){
            // In an online or LAN party nothing edits the companions (a preset or a reset either): they wait for offline play.
            const bool party_game=gdl::pc_menu_multiplayer();
            const auto party=companion_party();
            for(unsigned i=0;i<4;++i)if(party_game||!party.available(i)){
                const auto field=CompanionParty::slots[i];
                transaction.draft().*field=transaction.saved().*field;
            }
        }
        // options extras: once the player saves anything, the first-start quality detection never runs on its own
        if(!blocked&&!squad_humans&&transaction.changed()&&transaction.draft().quality_source=="default")transaction.draft().quality_source="player";
        const PcSettings before=transaction.saved();
        const auto result=transaction.apply_and_save();
        if(blocked)return result;
        if(squad_humans&&result==SettingsTransaction::Result::Saved)saved_squad=close_after=true;
        if(squad_humans&&result==SettingsTransaction::Result::Unchanged)close_after=true;
        previewed.reset();highlight.reset();
        if(result==SettingsTransaction::Result::Saved||result==SettingsTransaction::Result::Confirm){
            std::string names;
#define GDL_RESTART(name,field) if(std::strcmp(apply_timing_of(name),"restart")==0&&!(before.field==transaction.draft().field)){ \
                const auto found=row_labels().find(name);const auto *info=setting_info(name); \
                const std::string label=found!=row_labels().end()?found->second:info?std::string(info->label):std::string(name); \
                names+=(names.empty()?"":", ")+label;}
            GDL_MENU_FIELDS(GDL_RESTART)
#undef GDL_RESTART
            restart_note=names.empty()?std::string():"Next start: "+names;
        }
        return result;
    }
    // The performance readout under the preset (Enhancements): measured frame rate and GPU time, video memory, and the
    // estimate for the draft settings against the display's refresh rate, in one recessed stone strip.
    struct ReadoutLine { std::string id,label,value;ImU32 color;bool wide=false; };
    void readout_block(const std::vector<ReadoutLine> &lines){
        const auto &p=ui::palette();
        ui::gap(2);
        gdl::ui_layout::Hideable hide;hide.begin();
        const ImVec2 at=ImGui::GetCursorScreenPos();
        const float width=ImGui::GetContentRegionAvail().x,gutter=ui::px(14),pad=ui::px(7),gap=ui::px(3);
        const float control_x=std::floor(width*0.48f),control_w=width-control_x-ui::px(10);
        const float size=ui::size::kDetail+1.0f;
        const float line_h=ui::text_size("Ag",ui::Font::Regular,size).y;
        const float h=pad*2+line_h*float(lines.size())+gap*float(lines.size()>0?lines.size()-1:0);
        ImDrawList *list=ImGui::GetWindowDrawList();
        theme::stone_panel(list,ImVec2(at.x+ui::px(4),at.y),ImVec2(at.x+width,at.y+h),4*ui::scale(),false,scene_behind()?0.75f:1.0f);
        float y=at.y+pad;
        for(const auto &l:lines){
            if(!l.wide)gdl::ui_layout::text(list,"body","readout:"+l.id,ImVec2(at.x+gutter,y),l.label,ui::Font::Semibold,size,p.secondary,control_x-gutter*2);
            const float x=l.wide?at.x+gutter:at.x+control_x+ui::px(2);
            gdl::ui_layout::text(list,"body","note:readout_"+l.id,ImVec2(x,y),l.value,ui::Font::Regular,size,l.color,l.wide?width-gutter*2:control_w);
            y+=line_h+gap;
        }
        ImGui::Dummy(ImVec2(width,h));
        hide.end(at.y,at.y+h,"readout");
        ui::gap(2);
    }
    static std::string fixed(double v,int digits){char t[32];std::snprintf(t,sizeof t,"%.*f",digits,v);return t;}
    void performance_readout(){
        read_performance();
        const auto &p=ui::palette();
        const PcSettings &draft=transaction.draft(),&saved=transaction.saved();
        const bool session=scene_behind();
        const bool rebuilding=session&&perf_valid&&perf.rebuilding;
        const bool settled=!rebuilding&&(ImGui::GetTime()-preview_sent_at>0.8||test_env("GDL_MENU_TEST_PERF"));
        std::vector<ReadoutLine> lines;
        // The new options are built on a background thread (scene_source.cpp start_build): the picture keeps the old ones until then.
        if(rebuilding)lines.push_back({"applying","Applying","Preparing the new graphics in the background; the picture switches when ready.",p.secondary});
        // Measured in play (the saved settings, before the menu paused the game).
        if(session&&perf_valid&&perf.play_fps>0){
            std::string v=fixed(perf.play_fps,0)+" FPS";
            if(perf.play_scene_gpu_ms>0)v+="  \xC2\xB7  3D scene "+fixed(perf.play_scene_gpu_ms,1)+" ms per frame";
            lines.push_back({"measured","Measured in play",v,p.text});
        }else lines.push_back({"measured","Measured in play",session?std::string("Not measured yet: play a few seconds, then open the options."):
                               std::string("Open the options from the game to measure this PC."),p.tertiary});
        if(session&&perf_valid&&perf.vram_budget>0)
            lines.push_back({"vram","Video memory",fixed(double(perf.vram_used)/1073741824.0,1)+" GB in use of "+fixed(double(perf.vram_budget)/1073741824.0,1)+" GB available",p.text});
        // The estimate for the draft. With the whole draft on the paused game (nothing but preview options changed) and the
        // picture settled, the scene's own GPU time now is the answer. Otherwise this session's measurement of the saved
        // settings plus the measured cost difference (scaled by this PC's speed when the saved settings cost enough to tell),
        // or, without a measurement, the RTX 4090 figures alone.
        uint32_t w=perf_valid?perf.output_width:0,h=perf_valid?perf.output_height:0;
        uint32_t saved_w=w,saved_h=h;
        if(!saved_w||!saved_h){saved_w=uint32_t(saved.width);saved_h=uint32_t(saved.height);}
        if(!w||!h||((draft.width!=saved.width||draft.height!=saved.height)&&draft.window_mode!="borderless")){w=uint32_t(draft.width);h=uint32_t(draft.height);}
        if(!perf::estimate_covers(draft)){
            lines.push_back({"estimate","Estimate for these settings","Not estimated with MSAA: there is no measurement of it.",p.tertiary});
            readout_block(lines);return;
        }
        const double model_draft=perf::scene_gpu_ms(draft,double(w)*double(h));
        double ms=model_draft;std::string basis="RTX 4090 figures";
        const bool whole_draft_shown=previewed&&!highlight&&*previewed==draft&&peek==Peek::None;
        if(session&&perf_valid&&perf.scene_gpu_ms>0&&whole_draft_shown&&settled){ms=perf.scene_gpu_ms;basis="measured now";}
        else if(session&&perf_valid&&perf.play_scene_gpu_ms>0&&perf::estimate_covers(saved)){
            const double model_saved=perf::scene_gpu_ms(saved,double(saved_w)*double(saved_h));
            const double k=model_saved>=1.5?std::clamp(perf.play_scene_gpu_ms/model_saved,0.5,6.0):1.0;
            ms=std::max(0.05,perf.play_scene_gpu_ms+(model_draft-model_saved)*k);basis="from this PC";
            if(session&&perf.scene_gpu_ms>0&&previewed&&settled&&!whole_draft_shown&&peek==Peek::None)
                lines.push_back({"preview","Preview now","3D scene "+fixed(perf.scene_gpu_ms,1)+" ms per frame on the paused game",p.text});
        }
        lines.push_back({"estimate","Estimate for these settings","About "+fixed(ms,1)+" ms per frame at "+std::to_string(w)+" x "+std::to_string(h)+" ("+basis+")",p.secondary});
        const double hz=perf_valid&&perf.refresh_hz>0?perf.refresh_hz:draft.window_mode=="fullscreen"&&draft.fullscreen_refresh?double(draft.fullscreen_refresh):0.0;
        // Frames the scene draws each second: the display's (VSync keeps each one for whole refreshes) or the chosen rate.
        const double need=gdl::drawn_frame_rate(draft,hz);
        if(need>0){
            const double budget=1000.0/need;
            const std::string rate=hz>0&&need==hz?fixed(hz,0)+" Hz":fixed(need,0)+" FPS";
            if(ms>budget*1.02)
                lines.push_back({"warning","","Over the "+fixed(budget,1)+" ms a "+rate+" frame allows: about "+fixed(std::floor(1000.0/ms),0)+" FPS. Try a lower preset or DLSS, FSR or XeSS.",p.danger,true});
            else lines.push_back({"fits","","Within the "+fixed(budget,1)+" ms a "+rate+" frame allows (the 3D scene; the HUD and upscaling add a little).",p.tertiary,true});
        }
        readout_block(lines);
    }

    Impl(const PcSettings &initial,PcMenuCallbacks callbacks):host(std::move(callbacks)),
        transaction(initial,host.apply,host.save),previous_volume(initial.volume>0?initial.volume:1.0f){}

    void read_devices(){
        try{devices=host.devices?host.devices():std::vector<MenuGamepad>{};}
        catch(const std::exception &e){error=std::string("Could not read controllers: ")+e.what();devices.clear();}
    }
    void edit_binding(unsigned action,bool gamepad){
        binding_player=static_cast<unsigned>(player);binding_action=action;binding_gamepad=gamepad;
        binding_dialog=BindingDialog::Choose;open_binding_popup=true;feedback.clear();
    }
    bool operator_binding()const{return binding_player==operator_player;}
    std::string &binding(){
        auto &s=transaction.draft();
        if(operator_binding())return binding_gamepad?s.operator_pad[binding_action]:s.operator_keys[binding_action];
        return binding_gamepad?s.gamepad_bindings[binding_player][binding_action]:s.keys[binding_player][binding_action];
    }
    std::string device_choice()const{return operator_binding()?std::string("auto"):transaction.draft().gamepad_devices[binding_player];}
    void set_binding(std::string value){
        bool swapped=false;
        auto assign=[&](auto &bindings){
            const auto previous=bindings[binding_action];
            if(!value.empty())for(unsigned a=0;a<bindings.size();++a)if(a!=binding_action&&bindings[a]==value){bindings[a]=previous;swapped=true;}
            bindings[binding_action]=std::move(value);
        };
        auto &draft=transaction.draft();
        if(operator_binding()){if(binding_gamepad)assign(draft.operator_pad);else assign(draft.operator_keys);}
        else{
            const std::string said=pc_menu_bind(draft,binding_player,binding_action,binding_gamepad,value);
            binding_dialog=BindingDialog::None;set_feedback(said);
            transaction.clear_message();error.clear();
            return;
        }
        binding_dialog=BindingDialog::None;
        set_feedback(swapped?"Binding updated; the previous action was swapped":"Binding updated");
        transaction.clear_message();error.clear();
    }
    void start_capture(){
        binding_dialog=BindingDialog::Waiting;capture_instance=0;trigger_armed.clear();read_devices();
        const auto chosen=device_choice();
        for(const auto &device:devices){
            if(!operator_binding()&&(chosen==device.id||(chosen=="auto"&&device.assigned_player==int(binding_player))))capture_instance=device.instance_id;
            std::array<bool,2> armed{{true,true}};
            if(auto *pad=SDL_GetGamepadFromID(device.instance_id)){
                armed[0]=SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_LEFT_TRIGGER)<trigger_threshold;
                armed[1]=SDL_GetGamepadAxis(pad,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)<trigger_threshold;
            }
            trigger_armed.emplace(device.instance_id,armed);
        }
    }
    bool accepts_device(uint32_t instance)const{
        const auto chosen=device_choice();
        if(chosen=="none")return false;
        if(capture_instance)return instance==capture_instance;
        if(chosen=="auto")return true;
        for(const auto &device:devices)if(device.instance_id==instance&&device.id==chosen)return true;
        return false;
    }
    bool close(){
        binding_dialog=BindingDialog::None;
        quality_run.reset();profile_dialog=ProfileDialog::None;profiles_listed=false;
        end_preview();
        if(!transaction.cancel())return false;
        opened=false;
        if(ImGui::GetCurrentContext()&&!ImGui::GetCurrentContext()->OpenPopupStack.empty())ImGui::ClosePopupToLevel(0,true);
        return true;
    }
    bool process_event(const SDL_Event &event){
        if(!opened)return false;
        if(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN||(event.type==SDL_EVENT_GAMEPAD_AXIS_MOTION&&std::abs(int(event.gaxis.value))>16000)) {
            gamepad_last=true;
            pad_style=pad_kind(SDL_GetGamepadTypeForID(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN?event.gbutton.which:event.gaxis.which));
            if(const int forced=prompt_style_override();forced>=0)pad_style=forced==1?theme::Pad::PlayStation:forced==2?theme::Pad::Nintendo:theme::Pad::Xbox;
        }
        else if(event.type==SDL_EVENT_KEY_DOWN||event.type==SDL_EVENT_MOUSE_BUTTON_DOWN||event.type==SDL_EVENT_MOUSE_WHEEL)gamepad_last=false;
        if(escape_event(event)){
            if(binding_dialog!=BindingDialog::None){binding_dialog=BindingDialog::None;set_feedback("Binding edit cancelled");return true;}
            if(transaction.requires_revert()){transaction.revert();return true;}
            if(event.type==SDL_EVENT_KEY_DOWN&&event.key.scancode==SDL_SCANCODE_ESCAPE&&ImGui::GetCurrentContext()){
                if(ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel)){
                    profile_dialog=ProfileDialog::None;
                    ImGui::ClosePopupToLevel(0,true);return true;
                }
                if(ImGui::GetActiveID()){ImGui::ClearActiveID();return true;}
                back();return true;
            }
            return false;
        }
        if(binding_dialog!=BindingDialog::Waiting)return false;
        if(event.type==SDL_EVENT_GAMEPAD_REMOVED&&capture_instance==event.gdevice.which){
            binding_dialog=BindingDialog::None;set_feedback("Controller disconnected; binding unchanged");return false;
        }
        if(event.type==SDL_EVENT_KEY_DOWN){
            if(const char *held=SDL_GetScancodeName(event.key.scancode);!binding_gamepad&&!event.key.repeat&&held&&pc_menu_reserved_key(held)){
                set_feedback(std::string(held)+(event.key.scancode==SDL_SCANCODE_F1?" is reserved for the settings menu; press another key":   // validate() would reject the draft at Apply
                    event.key.scancode==SDL_SCANCODE_F8?" shows the diagnostic overlay in the game; press another key":" switches the arcade view in the game; press another key"));
            }else if(!binding_gamepad&&!event.key.repeat&&event.key.scancode!=SDL_SCANCODE_UNKNOWN){
                const char *name=SDL_GetScancodeName(event.key.scancode);
                if(name&&*name)set_binding(name);
            }
            return true;
        }
        if(event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN){
            if(binding_gamepad&&accepts_device(event.gbutton.which)){
                if(const char *token=gamepad_binding_token(event.gbutton.button))set_binding(token);
            }
            return true;
        }
        if(event.type==SDL_EVENT_GAMEPAD_AXIS_MOTION){
            if(binding_gamepad&&accepts_device(event.gaxis.which)&&
                (event.gaxis.axis==SDL_GAMEPAD_AXIS_LEFT_TRIGGER||event.gaxis.axis==SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)){
                const unsigned axis=event.gaxis.axis==SDL_GAMEPAD_AXIS_LEFT_TRIGGER?0:1;
                auto found=trigger_armed.find(event.gaxis.which);
                if(found==trigger_armed.end())found=trigger_armed.emplace(event.gaxis.which,std::array<bool,2>{{true,true}}).first;
                if(event.gaxis.value<4000)found->second[axis]=true;
                if(found->second[axis]&&event.gaxis.value>trigger_threshold)set_binding(axis==0?"left_trigger":"right_trigger");
            }
            return true;
        }
        return event.type==SDL_EVENT_TEXT_INPUT;
    }

    // ======== 1. General: screen, interface, game and system ========
    void general_page(){
        auto &s=transaction.draft();
        const auto &info=host_info();
        if(current_group()==0){
            section("Display mode");
            row("Window mode","Borderless uses your desktop. Exclusive fullscreen lets you choose a refresh rate.",[&](float width){
                const std::vector<std::string> names={"Windowed","Borderless fullscreen","Exclusive fullscreen"};
                int index=s.window_mode=="borderless"?1:s.window_mode=="fullscreen"?2:0;
                if(ui::dropdown("##mode",names,index,width))s.window_mode=index==1?"borderless":index==2?"fullscreen":"windowed";
            },"window_mode");
            if(s.window_mode!="borderless")row("Resolution","Choose the window size or fullscreen resolution.",[&](float width){
                std::vector<std::array<int,2>> sizes={{1280,720},{1280,800},{1600,900},{1920,1080},{2560,1080},{2560,1440},{3440,1440},{3840,2160},{1024,768},{1280,960},{1600,1200},{1920,1440}};
                if(host.display_capabilities){try{const auto &caps=display_caps();for(const auto &m:caps.modes)
                    if(std::none_of(sizes.begin(),sizes.end(),[&](const std::array<int,2> &v){return v[0]==m.width&&v[1]==m.height;}))sizes.push_back({m.width,m.height});}catch(const std::exception&){}}
                std::vector<std::string> names;int index=-1;
                for(size_t i=0;i<sizes.size();++i){names.push_back(std::to_string(sizes[i][0])+" x "+std::to_string(sizes[i][1]));if(s.width==sizes[i][0]&&s.height==sizes[i][1])index=int(i);}
                if(index<0){names.push_back(std::to_string(s.width)+" x "+std::to_string(s.height)+" (custom)");index=int(names.size()-1);}
                if(ui::dropdown("##resolution",names,index,width)&&index<int(sizes.size())){s.width=sizes[size_t(index)][0];s.height=sizes[size_t(index)][1];}
            },"resolution");
            else note("Borderless fullscreen uses your desktop resolution.",ui::palette().tertiary);
            if(s.window_mode=="fullscreen")row("Refresh rate","Choose a fullscreen refresh rate. Auto uses your monitor's preferred rate.",[&](float width){
                static constexpr unsigned rates[]={0,60,75,90,100,120,144,165,180,200,240,360};
                std::vector<std::string> names={"Automatic","60 Hz","75 Hz","90 Hz","100 Hz","120 Hz","144 Hz","165 Hz","180 Hz","200 Hz","240 Hz","360 Hz"};
                int index=-1;for(unsigned i=0;i<12;++i)if(s.fullscreen_refresh==rates[i])index=int(i);
                if(index<0){names.push_back(std::to_string(s.fullscreen_refresh)+" Hz (custom)");index=int(names.size()-1);}
                if(ui::dropdown("##refresh",names,index,width)&&index>=0&&index<12)s.fullscreen_refresh=rates[index];
            },"fullscreen_refresh");
            setting_row("widescreen","Aspect ratio","Widescreen fills your display and widens the play area. 4:3 matches the original arcade screen.",[&](float width){
                int mode=s.widescreen?0:1;
                if(ui::dropdown("##widescreen",{"Widescreen","4:3"},mode,width)){
                    s.widescreen=mode==0;
                    if(s.widescreen)s.wide_gameplay=true;
                    sync_companions(s,"widescreen");
                    if(s.widescreen)need_scene();
                }
            });
            setting_row("ambient_light","Side border glow","Fill the borders of 4:3 scenes and menus with a soft glow.",[&](float){
                if(ui::toggle("##ambient_light",s.ambient_light))s.ambient_light=!s.ambient_light;
            });
            setting_row("vsync","VSync","Match screen updates to your display to prevent tearing.",[&](float){if(ui::toggle("##vsync",s.vsync))s.vsync=!s.vsync;});
            // The game logic always runs at the arcade's 30; above Original, Motion smoothing adds the frames in between.
            setting_row("render_cap","Frame rate",info.gpu_pipeline?"Original shows the arcade's own 30 FPS. Higher rates add smooth in-between frames. VSync uses the nearest rate your display can show evenly."
                                                      :"How often the picture is shown. The game always makes the arcade's own 30 pictures a second.",[&](float width){
                const auto names=gdl::pc_menu_frame_rate_names();
                int index=0;const unsigned shown=gdl::nearest_render_cap(s.render_cap);
                for(size_t i=0;i<std::size(gdl::kRenderCaps);++i)if(gdl::kRenderCaps[i]==shown)index=int(i);
                if(ui::dropdown("##cap",names,index,width)){
                    s.render_cap=gdl::kRenderCaps[size_t(index)];
                    if(!gdl::original_frame_rate(s)&&s.interpolation)need_scene();
                }
                if(!gdl::original_frame_rate(s)&&!s.interpolation&&s.frame_generation=="off"&&info.gpu_pipeline){
                    ui::gap(5);words("Motion smoothing (Graphics) is off: new pictures still come at the arcade's 30 FPS.",ui::palette().tertiary,ui::size::kDetail);
                }
            });
            section(info.gpu_pipeline?"Brightness & HDR":"Brightness");
            setting_row("gamma","Brightness","Raise this to see dark corridors. 1.00 matches the arcade.",[&](float width){
                field(width,[&]{ImGui::SliderFloat("##gamma",&s.gamma,.5f,2.5f,"%.2f",ImGuiSliderFlags_AlwaysClamp);});
            });
            if(!info.gpu_pipeline)return;
            // A saved On remains reachable after changing displays.
            bool sdr_only=false;
            if(host.display_capabilities){try{const auto &caps=display_caps();sdr_only=caps.hdr_known&&!caps.hdr;}catch(const std::exception&){}}
            if(!sdr_only||s.hdr)setting_row("hdr","HDR",sdr_only?"This display is using SDR. You can turn off the saved HDR preference.":"High dynamic range output. Needs an HDR display with Windows HDR on.",[&](float){if(ui::toggle("##hdr",s.hdr))s.hdr=!s.hdr;});
            if(s.hdr&&!sdr_only){
                setting_row("hdr_peak","HDR peak brightness","Match your display's peak brightness in nits.",[&](float width){
                    int nits=int(s.hdr_peak);
                    field(width,[&]{if(ImGui::SliderInt("##peak",&nits,400,10000,"%d nits",ImGuiSliderFlags_AlwaysClamp))s.hdr_peak=unsigned(std::max(nits,int(s.hdr_paper_white)));});
                });
                setting_row("hdr_paper_white","HDR menu & HUD brightness","Brightness of menus, text and the HUD in HDR.",[&](float width){
                    int nits=int(s.hdr_paper_white);
                    field(width,[&]{if(ImGui::SliderInt("##paper",&nits,80,500,"%d nits",ImGuiSliderFlags_AlwaysClamp)){s.hdr_paper_white=unsigned(nits);s.hdr_peak=std::max(s.hdr_peak,s.hdr_paper_white);}});
                });
            }
            return;
        }
        if(current_group()==1){
            section("Health & progress");
            setting_row("console_saves","Save progress automatically","Save every minute, when you pause and when you quit.",[&](float){
                if(ui::toggle("##console_saves",s.console_saves))s.console_saves=!s.console_saves;
            },party_fixed());
            setting_row("free_play","Free play","Start, join and continue without inserting coins.",[&](float){
                if(ui::toggle("##free_play",s.free_play))s.free_play=!s.free_play;
            },party_fixed());
            if(s.free_play)setting_row("health_gold_cost","Health cost in gold","Set gold per health point. Zero makes health free. Short on gold? Continue at half health.",[&](float width){
                field(width,[&]{ImGui::SliderFloat("##health_gold",&s.health_gold_cost,0.0f,4.0f,s.health_gold_cost>0.0f?"%.2f gold":"Free",ImGuiSliderFlags_AlwaysClamp);});
            },party_fixed());
            if(s.free_play)row("Buy health hint","Show the Buy button below your health when you can afford a top-up.",[&](float width){
                static const std::vector<const char*> values={"smart","always","off"};
                static const std::vector<std::string> names={"Smart","Always","Off"};
                choice("##health_hint",values,names,s.health_hint,width);
            },"health_hint");
            setting_row("continue_countdown","Continue countdown","Limit how long a fallen hero has to continue.",[&](float){
                if(ui::toggle("##continue_countdown",s.continue_countdown))s.continue_countdown=!s.continue_countdown;
            },party_fixed());
            setting_row("ingame_notifications","On-screen notifications","Show hints and level-up banners. The narrator still speaks when hidden.",[&](float){
                if(ui::toggle("##ingame_notifications",s.ingame_notifications))s.ingame_notifications=!s.ingame_notifications;
            },party_fixed());
            setting_row("boss_pace","Boss pace","Balanced shortens solo fights most. Fast cuts fights to about a third.",[&](float width){
                static const std::vector<const char*> values={"arcade","balanced","fast"};
                static const std::vector<std::string> names={"Arcade (original)","Balanced","Fast"};
                choice("##boss_pace",values,names,s.boss_pace,width);
            },party_fixed());
            section("Pause & loading");
            row("Pause when unfocused","Pauses the game and sound when you switch to another window.",[&](float){
                if(ui::toggle("##focus_pause",s.pause_unfocused))s.pause_unfocused=!s.pause_unfocused;
            },"pause_unfocused");
            row("Skip start-up screens","Skip arcade self-tests and go straight to the title screen on next launch.",[&](float){
                if(ui::toggle("##skip_boot",s.skip_boot))s.skip_boot=!s.skip_boot;
            },"skip_boot");
            row("Fast loading","Shows the route map and lets the announcer finish, then skips the level intro movie and speeds up loading. Off keeps arcade timing.",[&](float){
                if(ui::toggle("##fast_loading",s.fast_loading))s.fast_loading=!s.fast_loading;
            },"fast_loading");
            return;
        }
        if(current_group()==2){
            section("Arcade game options");
            note("Cabinet follows the original operator menu. Other choices apply to all local players.",ui::palette().secondary);
            const auto cabinet=gdl::arcade::cabinet_display.load(std::memory_order_relaxed);
            for(const auto &o:gdl::arcade::options()){
                setting_row(o.key,o.label,o.help,[&](float width){
                    auto names=o.names;
                    const unsigned index=(cabinet>>o.shift)&o.mask;
                    const bool known=cabinet!=gdl::arcade::unknown&&index<names.size();
                    names.insert(names.begin(),known?"Cabinet ("+names[index]+")":"Cabinet");
                    auto values=o.values;
                    values.insert(values.begin(),"cabinet");
                    choice(o.key,values,names,s.*o.member,width);
                },party_fixed());
            }
            return;
        }
        if(current_group()==3){
            section("Menu & overlays");
            row("Menu text size","Size of this menu and the overlays.",[&](float width){
                int index=s.ui_scale<0.87f?0:s.ui_scale<1.12f?1:s.ui_scale<1.37f?2:3;
                if(ui::dropdown("##uiscale",{"Small","Normal","Large","Largest"},index,width))s.ui_scale=0.75f+0.25f*float(index);
            },"ui_scale");
            row("Show FPS","Shows the frame rate and game speed in the corner. F8 in the game shows what uses the GPU and processor.",[&](float){
                if(ui::toggle("##perf",s.show_performance))s.show_performance=!s.show_performance;
            },"show_performance");
            accessibility_rows();    // options extras: under Interface
            return;
        }
        if(current_group()==4){
            companion_rows();
            if(info.gpu_pipeline){
                section("Split screen (beta)");
                split_screen_rows();
            }
            return;
        }
        profile_rows();
        row("Check for updates","On the title screen, shows a small note when a newer version is released.",[&](float){
            if(ui::toggle("##update_check",s.update_check))s.update_check=!s.update_check;
        },"update_check");
        section("Game & System");
        const bool operator_ok=info.game_session&&bool(host.host_action)&&!gdl::pc_menu_multiplayer();   // a party never sees operator switches
        if(operator_ok)row("Arcade operator menu","Opens the original service menu and restarts the game. For live changes, use General > Arcade.",[&](float width){
            if(ui::button("Open operator menu",ui::Kind::Secondary,width,operator_ok))host_action("operator_menu");
        });
        if(host.host_action)row("Set up game files","Runs the ROM and disk setup again.",[&](float width){
            if(ui::button("Run setup again",ui::Kind::Secondary,width,bool(host.host_action)))host_action("reimport");
        });
        if(!info.save_folder.empty())row("Reset saves","Backs up your saves to a dated folder and starts fresh at the next launch.",[&](float width){
            const bool armed=ImGui::GetTime()-reset_saves_armed<5.0;
            if(ui::button(armed?"Press again to confirm":"Reset saves",armed?ui::Kind::Primary:ui::Kind::Secondary,width,!info.save_folder.empty())){
                if(!armed)reset_saves_armed=ImGui::GetTime();
                else{
                    reset_saves_armed=-10.0;
                    try{
                        const auto marker=std::filesystem::u8path(info.save_folder)/"reset_on_next_start";
                        std::ofstream out(marker,std::ios::binary|std::ios::trunc);out<<"Written by the settings menu: the next start moves saves into backup-<date>.\n";
                        if(!out)throw std::runtime_error("cannot write "+marker.u8string());
                        set_feedback("Saves will be backed up and reset at next start");
                    }catch(const std::exception &e){error=std::string("Could not mark saves for reset: ")+e.what();}
                }
            }
        });
        row("Reset all settings","Restores every option and control to its default. Apply to save.",[&](float width){
            if(ui::button("Reset all settings",ui::Kind::Secondary,width)){
                auto &d=transaction.draft();const PcSettings defaults;const auto unknown=d.unknown_keys;d=defaults;d.unknown_keys=unknown;rt_for_fog=false;
                set_feedback("All settings restored to defaults; apply to save");transaction.clear_message();
            }
        });
        if(host_info().gpu_pipeline&&(s.renderer!="gpu_fast"||!s.scene_source))
            note("This settings file selects a reference renderer; Reset all settings restores the fast GPU renderer.",ui::palette().tertiary);

        section("About");
        if(!info.save_folder.empty())note("Saves: "+info.save_folder,ui::palette().tertiary);
        if(!info.disk_image.empty())note("Disk: "+info.disk_image,ui::palette().tertiary);
        note(info.build.empty()?std::string("Gauntlet Dark Legacy PC port"):info.build,ui::palette().tertiary);
        if(pc_menu_ships_nvidia(info))note("NVIDIA, DLSS, GeForce RTX and NVIDIA Reflex are trademarks of NVIDIA Corporation.",ui::palette().tertiary);
    }

    // ======== 2. Enhancements (Unified Tab + Single Top Preset) ========
    void need_scene(){
        auto &s=transaction.draft();
        if(!host_info().gpu_pipeline)return;   // the arcade renderer's HD options work without the scene renderer
        if(!s.scene_source){s.scene_source=true;set_feedback("Native 3D GPU pipeline enabled for this enhancement");}
    }
    void clear_msaa_if_needed(const char *for_what){
        auto &s=transaction.draft();
        if(s.aa_mode.compare(0,4,"msaa")==0){
            s.aa_mode="off";
            set_feedback(std::string("MSAA turned off for ")+for_what);
        }
    }
    void enable_ray_tracing(){
        need_scene();
        clear_msaa_if_needed("ray tracing");
    }
    // Volumetric fog needs ray-traced lighting or GI (scene_option_environment tells the renderer the fog is off without
    // them). Switching the fog on sets ray-traced lighting to Low when both are off, and that Low is remembered: switching
    // the fog off again puts lighting back to Off (before, the Low stayed and with it the traced shadows in place of the
    // game's blob shadows). Switching both lighting options off switches the fog off, so no row shows an effect that is
    // not drawn. `commit` false: a preview of the highlighted entry, which neither remembers nor reports anything.
    bool rt_for_fog=false;
    void fog_companion(PcSettings &c,const char *key,bool commit){
        const bool fog_row=std::strcmp(key,"volumetric_lighting")==0;
        const bool lit_row=std::strcmp(key,"ray_traced_lighting")==0||std::strcmp(key,"ray_traced_gi")==0;
        if(fog_row&&c.volumetric_lighting!="off"&&c.ray_traced_lighting=="off"&&c.ray_traced_gi=="off"){
            c.ray_traced_lighting="low";
            if(commit){rt_for_fog=true;set_feedback("Ray-traced lighting set to Low (needed for volumetric fog)");}
        }else if(fog_row&&c.volumetric_lighting=="off"&&rt_for_fog&&c.ray_traced_lighting=="low"){
            c.ray_traced_lighting="off";
            if(commit){rt_for_fog=false;set_feedback("Ray-traced lighting back to Off (it was only on for volumetric fog)");}
        }else if(lit_row&&c.ray_traced_lighting=="off"&&c.ray_traced_gi=="off"&&c.volumetric_lighting!="off"){
            c.volumetric_lighting="off";
            if(commit)set_feedback("Volumetric fog turned off (it needs ray-traced lighting or global illumination)");
        }
        if(commit&&(std::strcmp(key,"ray_traced_lighting")==0||std::strcmp(key,"ray_traced_gi")==0))rt_for_fog=false;   // the player chose the lighting tier
    }
    std::string ray_tracing_block()const{
        const auto status=pc_menu_ray_tracing_status();
        return status.available?std::string():status.reason;
    }
    void option_row(const char *key){
        const GraphicsOption *option=graphics_option(key);
        if(!option)return;
        if(!host_info().gpu_pipeline && option->member==&PcSettings::character_models){
            // Same saved choice as the scene renderer. The software path keeps the arcade geometry.
            static const GraphicsOption outfits={
                "character_models","materials","Character textures",
                "Choose original arcade outfits or HD textures on the arcade hero models.",
                &PcSettings::character_models,OptionNeeds::Nothing,OptionApply::Live,
                {{"arcade","Original",GpuCost::None},{"enhanced","HD",GpuCost::Low}},"enhanced"};
            option=&outfits;
        }
        auto &s=transaction.draft();
        setting_row(key,option->label,option->tooltip,[&](float width){
            std::vector<const char*> values;std::vector<std::string> names;
            for(const auto &entry:option->choices){values.push_back(entry.value);names.emplace_back(entry.label);}
            std::string &value=s.*option->member;
            const std::string before=value;
            const std::string id=std::string("##")+key;
            if(choice(id.c_str(),values,names,value,width)&&value!=before){
                sync_companions(s,key);
                fog_companion(s,key,true);
                if(value!=option->choices.front().value){
                    if(option->needs==OptionNeeds::RayTracing){
                        enable_ray_tracing();
                    }else if(option->needs==OptionNeeds::Scene){
                        need_scene();
                        if(std::strcmp(key,"water_quality")==0||std::strcmp(key,"contact_shadows")==0)
                            clear_msaa_if_needed(option->label);
                        // Water quality needs the material pack's water classes (green swamp water fails the colour rule), which
                        // load only with PBR materials (lesson 60548), as surface relief does.
                        if((std::strcmp(key,"parallax_relief")==0||std::strcmp(key,"water_quality")==0)&&s.material_model=="original"){
                            s.material_model="pbr";
                            sync_companions(s,"material_model");
                            set_feedback(std::string("PBR materials enabled for ")+option->label);
                        }
                    }
                }
            }
            // Preview the entry highlighted in the open list (the same companions a choice sets).
            note_highlight(id.c_str(),key,[&](PcSettings &c,int i){
                c.*option->member=values[size_t(i)];sync_companions(c,key);fog_companion(c,key,false);
                if(std::strcmp(key,"parallax_relief")==0&&values[size_t(i)]!=std::string("off")&&c.material_model=="original"){c.material_model="pbr";sync_companions(c,"material_model");}
            });
        });
    }

    // The best native-resolution anti-aliasing this PC can run (High preset); empty when none can.
    std::string best_native_aa(){
        for(const char *mode:{"dlaa","fsr_native","xess_native"})if(technique(mode).available)return mode;
        return {};
    }
    void preset_row(bool gpu){
        auto &s=transaction.draft();
        const bool fsr=gpu&&technique("fsr_quality").available;
        static const std::vector<std::string> full={"Arcade","Off","Low","Medium","High","Ultra (path tracing)","Steam Machine","Steam Deck"};
        static const std::vector<std::string> native={"Steam Machine","Steam Deck"};
        const int first_device=gpu?enhancement_levels+1:0;
        auto apply=[&](PcSettings &c,int i){
            if(gpu&&i!=0)leave_arcade_original(c,transaction.saved());
            if(i>=first_device)apply_steam_preset(c,i==first_device?SteamDevice::Machine:SteamDevice::Deck,gpu,fsr);
            else if(i==0)apply_arcade_original(c);
            else apply_enhancement_level(c,i-1);
        };
        row("Preset",gpu?
            "Arcade restores the original picture. Ultra uses path tracing. Steam presets also set display mode and FPS.":
            "Both Steam presets use borderless at the display's refresh. Steam Deck caps at 60 FPS.",[&](float width){
            int index=-1;
            std::string unlisted="Custom";   // a tier variant (GPU-tier default, probe result) is named, not "Custom"
            if(matches_steam_preset(s,SteamDevice::Machine,gpu,fsr))index=first_device;
            else if(matches_steam_preset(s,SteamDevice::Deck,gpu,fsr))index=first_device+1;
            else if(gpu&&matches_arcade_original(s))index=0;
            else if(gpu){
                const auto tier=gdl::match_menu_enhancement_tier(s);
                if(tier.variant==gdl::MenuTierVariant::Exact)index=tier.level<0?-1:tier.level+1;
                else unlisted=gdl::menu_tier_variant_label(tier);
            }
            if(ui::dropdown("##enhancement_preset",gpu?full:native,index,width,unlisted.c_str())){
                rt_for_fog=false;
                apply(s,index);
                if(index>1&&index<first_device){
                    need_scene();
                    if(index>=4)if(const auto aa=best_native_aa();!aa.empty()&&(s.aa_mode=="off"||s.aa_mode.compare(0,4,"msaa")==0))s.aa_mode=aa;
                    if(s.ray_traced_lighting!="off"||s.ray_traced_gi!="off"||s.path_tracing!="off"||s.water_quality!="off")
                        clear_msaa_if_needed("the selected preset");
                }
            }
            note_highlight("##enhancement_preset","preset",apply);
        });
    }
    void enhancements_page(){
        auto &s=transaction.draft();
        if(!host_info().gpu_pipeline){
            // No Direct3D 12 pipeline (Linux, macOS): the rows that work with the arcade renderer, and one line for the rest.
            section("Picture");
            preset_row(false);
            note("This version draws the game with the original arcade renderer. Ray tracing, materials, effects, upscaling, widescreen and the CRT filter need the Direct3D 12 renderer of the Windows version and are not shown here.",ui::palette().tertiary);
            setting_row("anisotropy","Texture filtering","Keeps floor and wall textures sharp at steep angles. Uses a little more processor time.",[&](float width){
                static constexpr unsigned levels[]={1,2,4,8,16};
                int index=0;for(unsigned i=0;i<5;++i)if(s.anisotropy==levels[i])index=int(i);
                if(ui::dropdown("##aniso",{"Off","2x","4x","8x","16x"},index,width))s.anisotropy=levels[index];
            });
            option_row("character_models");
            option_row("hd_movies");
            option_row("hd_hud_textures");
            return;
        }
        if(current_group()==0){
            section("Quality preset");
            preset_row(true);
            quality_rows();          // options extras: Detect best settings
            section("Resolution & Frame Rate");
            setting_row("aa_mode","Anti-aliasing & upscaling","DLSS, FSR and XeSS boost FPS. DLAA smooths edges. MSAA skips levels with water.",[&](float width){
                const bool selected=technique_choice("##aamode",
                    {"off","dlaa","fsr_native","xess_native","dlss_quality","dlss_balanced","dlss_performance","dlss_ultra_performance",
                     "fsr_quality","fsr_balanced","fsr_performance","fsr_ultra_performance",
                     "xess_ultra_quality","xess_quality","xess_balanced","xess_performance","msaa2","msaa4","msaa8"},
                    {"Off","NVIDIA DLAA (best)","FSR Native AA","XeSS Native AA","DLSS Quality","DLSS Balanced","DLSS Performance","DLSS Ultra Performance",
                     "FSR Quality","FSR Balanced","FSR Performance","FSR Ultra Performance",
                     "XeSS Ultra Quality","XeSS Quality","XeSS Balanced","XeSS Performance","MSAA 2x (no ray tracing)","MSAA 4x (no ray tracing)","MSAA 8x (no ray tracing)"},s.aa_mode,width);
                if(selected&&s.aa_mode!="off")need_scene();
                if(selected&&s.aa_mode.compare(0,4,"msaa")==0){
                    const bool cleared_rt=gdl::graphics_disable_ray_tracing(s);
                    const bool cleared_extra=s.water_quality!="off"||s.contact_shadows!="off"||s.volumetric_lighting!="off";
                    if(cleared_rt||cleared_extra){
                        s.water_quality=s.contact_shadows=s.volumetric_lighting="off";rt_for_fog=false;
                        set_feedback("Ray tracing, water and contact shadows turned off for MSAA (use DLAA or an upscaler to combine them).");
                    }
                }
            });
            // One control for smooth high frame rates: built-in motion interpolation, optionally with vendor frame generation.
            setting_row("frame_generation","Motion smoothing","Add in-between frames above the arcade's 30 FPS. Game speed is unchanged.",[&](float width){
                const std::vector<const char*> values={"arcade","smooth","dlss_g","fsr_fg"};
                const std::vector<std::string> names={"Off (arcade frame rate)","Smooth motion","Smooth motion + DLSS Frame Generation","Smooth motion + FSR Frame Generation"};
                // Never greyed or refused on what was detected (a wrong detection must not lock the player out): a choice
                // this PC really cannot run is skipped by the game, and the line below says what was detected.
                int index=s.frame_generation=="dlss_g"?2:s.frame_generation=="fsr_fg"?3:s.interpolation?1:0;
                if(ui::dropdown("##framerate",names,index,width)){
                    s.interpolation=index>0;
                    s.frame_generation=index>=2?values[size_t(index)]:"off";
                    if(index>0)need_scene();
                }
                if(index>=2)if(const auto status=technique(values[size_t(index)]);!status.available){ui::gap(5);words(names[size_t(index)]+" was not detected on this PC: "+status.reason+". If it cannot run, the game plays without it.",ui::palette().tertiary,ui::size::kDetail);}
                if(index>0&&gdl::original_frame_rate(s)){ui::gap(5);words("Frame rate (Display) is Original: no frames are added.",ui::palette().tertiary,ui::size::kDetail);}
            });
            if(s.low_latency||technique("reflex").available)setting_row("low_latency","NVIDIA Reflex","Lowers input latency on NVIDIA graphics cards.",[&](float){
                if(ui::toggle("##reflex",s.low_latency))s.low_latency=!s.low_latency;
            });
            performance_readout();
            return;
        }
        if(current_group()==1){
            section("Lighting & Ray Tracing");
            if(const auto reason=ray_tracing_block();!reason.empty())
                note("Ray tracing was not detected on this graphics card ("+reason+"). The options stay selectable; they have no effect if the card really cannot trace rays.",ui::palette().tertiary);
            option_row("ray_traced_lighting");
            option_row("path_tracing");
            const bool path=s.path_tracing!="off";
            if(!path)option_row("ray_traced_gi");
            const bool traced=path||s.ray_traced_lighting!="off"||s.ray_traced_gi!="off";
            if(traced)option_row("rt_reflections");
            section("Atmosphere");
            option_row("volumetric_lighting");
            option_row("lighting_mood");
            option_row("character_lighting");
            if(details_row(lighting_details,"Advanced lighting","Adjust shadows, light shafts, light sources and indirect lighting.")){
                option_row("god_rays");
                option_row("contact_shadows");
                option_row("environment_lighting");
                option_row("hero_light");
                option_row("living_flames");
                if(traced){
                    option_row("bounce_quality");
                    if(path&&s.bounce_quality!="off")option_row("bounce_depth");
                    option_row("translucent_shadows");
                    option_row("rt_specular");
                    option_row("baked_light_sources");
                }
            }
            return;
        }
        if(current_group()==2){
            section("World & Textures");
            option_row("material_model");
            option_row("geometry_detail");
            option_row("character_models");
            option_row("hero_physics");
            option_row("character_shading");
            option_row("pickup_models");
            option_row("hd_world_textures");
            section("Environment");
            option_row("water_quality");
            option_row("sky_quality");
            option_row("draw_distance");
            if(!details_row(world_details,"Surface & weather details","Adjust texture filtering, surface relief, weather, fog and trails."))return;
            option_row("parallax_relief");
            option_row("surface_weathering");
            setting_row("anisotropy","Texture filtering","Keeps floor and wall textures sharp at steep angles. Costs almost nothing.",[&](float width){
                static constexpr unsigned levels[]={1,2,4,8,16};
                int index=0;for(unsigned i=0;i<5;++i)if(s.anisotropy==levels[i])index=int(i);
                if(ui::dropdown("##aniso",{"Off","2x","4x","8x","16x"},index,width))s.anisotropy=levels[index];
                note_highlight("##aniso","anisotropy",[&](PcSettings &c,int i){c.anisotropy=levels[size_t(i)];});
            });
            option_row("living_fog");
            option_row("dynamic_weather");
            option_row("interactive_surfaces");
            return;
        }
        if(current_group()==3){
            section("Combat & Effects");
            option_row("particle_quality");
            option_row("damage_reactions");
            option_row("keep_hero_weapon");
            option_row("special_fx");
            option_row("reduced_motion");
            if(s.reduced_motion!="on"){
                // Hero damage and combat flashes also use this preference
                // when the separate special attack effects are off.
                option_row("special_fx_flash");
                if(s.special_fx!="off")option_row("special_fx_distortion");
            }
            if(details_row(effect_details,"Extra effects","Adjust smoke, fire, enemy deaths, generators, slimes and impact marks.")){
                option_row("gpu_fx");
                option_row("death_spectacle");
                option_row("summoning_effects");
                option_row("living_slimes");
                option_row("slime_generators");
                option_row("decals");
            }
            section("Violence");
            option_row("gore");
            option_row("dismemberment");
            return;
        }
        section("Camera & Screen Filters");
        option_row("camera_smoothing");         // [player camera]
        option_row("camera_stick");
        setting_row("camera_fov","Field of view","Widen or narrow the camera's field of view. Centre (100%) is the game's default.",[&](float width){
            field(width,[&]{
                const bool is_def=std::fabs(s.camera_fov-100.0f)<0.5f;
                if(ImGui::SliderFloat("##camera_fov",&s.camera_fov,70.0f,130.0f,is_def?"100%% (Default)":"%.0f%%",ImGuiSliderFlags_AlwaysClamp)) {
                    if(std::fabs(s.camera_fov-100.0f)<0.75f)s.camera_fov=100.0f;
                    else s.camera_fov=std::round(s.camera_fov);
                }
            });
        });
        option_row("scene_depth_of_field");
        setting_row("hud_style","HUD","Sharp uses screen resolution for text and icons. Original uses arcade pixels.",[&](float width){
            std::vector<const char*> values={"high_res","original_pixels"};
            std::vector<std::string> names={"Sharp (recommended)","Original arcade pixels"};
            if(s.hud_style=="inline"){values.push_back("inline");names.emplace_back("Inside the 3D picture");}
            choice("##hudstyle",values,names,s.hud_style,width);
            note_highlight("##hudstyle","hud_style",[&](PcSettings &c,int i){c.hud_style=values[size_t(i)];});
        });
        setting_row("minimal_hud","Minimal HUD","Replace large player panels with slim bars along the bottom of the screen.",[&](float){
            if(ui::toggle("##minimal_hud",s.minimal_hud))s.minimal_hud=!s.minimal_hud;
        });
        setting_row("crt_preset","CRT filter","Optional retro CRT tube and scanline look.",[&](float width){
            std::vector<const char*> looks={"off","royale","kurozumi","guest","guest_hd","lottes","zfast"};
            std::vector<std::string> names={"Off","CRT Royale","CRT Royale Kurozumi","CRT Guest Advanced","CRT Guest Advanced HD","CRT Lottes","zfast CRT"};
            if(s.crt_preset=="arcade_cabinet"){looks.push_back("arcade_cabinet");names.emplace_back("Arcade cabinet");}
            else if(s.crt_preset=="consumer_tv"){looks.push_back("consumer_tv");names.emplace_back("Consumer TV");}
            else if(s.crt_preset=="clean"){looks.push_back("clean");names.emplace_back("Clean");}
            else if(s.crt_preset=="custom"){looks.push_back("custom");names.emplace_back("Custom (.slangp)");}
            if(choice("##crt",looks,names,s.crt_preset,width))sync_companions(s,"crt_preset");
            note_highlight("##crt","crt_preset",[&](PcSettings &c,int i){c.crt_preset=looks[size_t(i)];sync_companions(c,"crt_preset");});
        });
        section("HD interface & movies");
        option_row("hd_hud_textures");
        option_row("hd_movies");   // HD cinematics (movie_playback.h)
    }

    // ======== 3. Audio ========
    void audio_page(){
        auto &s=transaction.draft();
        if(current_group()==0){
            section("Volume");
            row("Master volume","Overall game volume.",[&](float width){
                float percent=s.volume*100.0f;
                field(width,[&]{if(ImGui::SliderFloat("##volume",&percent,0.0f,100.0f,"%.0f%%",ImGuiSliderFlags_AlwaysClamp)){s.volume=percent/100.0f;if(s.volume>0)previous_volume=s.volume;}});
            },"volume");
            setting_row("audio_boost_db","Loudness boost","Boost quiet sounds while limiting loud peaks.",[&](float width){
                field(width,[&]{ImGui::SliderFloat("##boost",&s.audio_boost_db,0.0f,24.0f,"+%.0f dB",ImGuiSliderFlags_AlwaysClamp);});
            });
            if(s.audio_music=="enhanced")setting_row("audio_music_volume","Music volume","Adjust music separately from sound effects.",[&](float width){
                field(width,[&]{ImGui::SliderFloat("##musicvol",&s.audio_music_volume,0.0f,100.0f,"%.0f%%",ImGuiSliderFlags_AlwaysClamp);});
            });
            if(s.audio_sound_design=="enhanced")setting_row("audio_ambience_volume","Ambience volume","Adjust background sounds such as wind, bells and distant echoes.",[&](float width){
                field(width,[&]{ImGui::SliderFloat("##ambiencevol",&s.audio_ambience_volume,0.0f,100.0f,"%.0f%%",ImGuiSliderFlags_AlwaysClamp);});
            });
            if(s.attract_sound=="off")setting_row("menu_music_volume","Menu music volume","Adjust the Castle Stronghold theme in the main menu.",[&](float width){
                field(width,[&]{ImGui::SliderFloat("##menumusicvol",&s.menu_music_volume,0.0f,100.0f,"%.0f%%",ImGuiSliderFlags_AlwaysClamp);});
            });
            section("Output");
            setting_row("audio_device","Output device","Playback device. System default follows the system's choice.",[&](float width){
                std::vector<std::string> names={"System default"},values={""};
                if(host.audio_devices){try{for(const auto &n:audio_device_names()){values.push_back(n);names.push_back(n);}}catch(const std::exception&){}}
                int index=0;for(size_t i=0;i<values.size();++i)if(values[i]==s.audio_device)index=int(i);
                if(index==0&&!s.audio_device.empty()){values.push_back(s.audio_device);names.push_back(s.audio_device+" (not connected)");index=int(values.size()-1);}
                if(ui::dropdown("##audiodevice",names,index,width))s.audio_device=values[size_t(index)];
            });
            setting_row("audio_spatial","Speaker layout","Match the mix to your headphones, stereo speakers or surround system.",[&](float width){
                choice("##spatial",{"stereo","wide","headphones","surround_5_1","surround_7_1"},{"Stereo","Wide stereo","Headphones (3D)","Surround 5.1","Surround 7.1"},s.audio_spatial,width);
            });
            setting_row("audio_dynamics","Dynamic range","TV and Night soften loud effects and bring out quiet sounds.",[&](float width){
                choice("##dynamics",{"full","tv","night"},{"Full","TV","Night"},s.audio_dynamics,width);
            });
            return;
        }
        section("Music & voices");
        setting_row("audio_music","Music","Enhanced remasters the soundtrack and unlocks music volume.",[&](float width){
            choice("##music",{"original","enhanced"},{"Original","Enhanced"},s.audio_music,width);
        });
        setting_row("audio_voice","Voices","Enhanced makes speech fuller, clearer and more even.",[&](float width){
            choice("##voices",{"original","enhanced"},{"Original","Enhanced"},s.audio_voice,width);
        });
        if(s.audio_music=="enhanced"&&s.audio_voice=="enhanced")setting_row("audio_ducking","Music ducking","Lowers the music a little while the narrator speaks.",[&](float width){
            choice("##ducking",{"off","on"},{"Off","On"},s.audio_ducking,width);
        });
        setting_row("attract_sound","Title audio","Choose the menu theme or the original arcade audio for title scenes.",[&](float width){
            choice("##attractsound",{"off","on"},{"Menu theme","Arcade attract"},s.attract_sound,width);
        });
        section("Sound effects");
        setting_row("audio_effects","Arcade effects","Enhanced gives the original effects more weight and sparkle.",[&](float width){
            choice("##arcadeeffects",{"original","enhanced"},{"Original","Enhanced"},s.audio_effects,width);
        });
        setting_row("audio_sound_design","HD sound","Enhanced adds richer effects and unlocks ambience volume.",[&](float width){
            choice("##sounddesign",{"original","enhanced"},{"Original","Enhanced (HD)"},s.audio_sound_design,width);
        });
        setting_row("audio_kill_sound","Kill sound","Play distinct cues for defeating enemies and destroying generators.",[&](float width){
            choice("##killsound",{"off","on"},{"Off","On"},s.audio_kill_sound,width);
        });
        setting_row("audio_reverb","Room ambience","Add a subtle echo or match the acoustics to each realm.",[&](float width){
            choice("##reverb",{"off","subtle","realm"},{"Off","Subtle","Match current realm"},s.audio_reverb,width);
        });
    }

    // ======== 4. Controls ========
    void player_selector(){
        gdl::ui_layout::Hideable hide;hide.begin();
        const float top_y=ImGui::GetCursorScreenPos().y;
        const float width=available_width();
        const float button_width=std::max(40.0f,(width-24.0f)/4.0f);
        for(int p=0;p<4;++p){
            if(p)ImGui::SameLine(0,ui::px(8));
            const auto label="Player "+std::to_string(p+1);
            if(ui::button(label.c_str(),player==p?ui::Kind::Primary:ui::Kind::Secondary,button_width,true,34.0f))player=p;
            gdl::ui_layout::last_item("body","player"+std::to_string(p+1));
        }
        hide.end(top_y,ImGui::GetItemRectMax().y,"players");
        ui::gap(4);
    }
    std::string device_line(){
        const auto active=std::find_if(devices.begin(),devices.end(),[&](const MenuGamepad &d){return d.assigned_player==player;});
        return active!=devices.end()?"Active controller: "+active->name:"No controller assigned (keyboard active)";
    }
    void controls_page(){
        auto &s=transaction.draft();read_devices();
        player_selector();
        rows().player=player;
        if(current_group()==0){
            section("Device & movement");
            row("Controller","Assign a controller to this player. Saved devices reconnect to the same slot.",[&](float width){
                std::vector<std::string> ids={"auto","none"},names={"Automatic (next free)","Keyboard only"};
                for(size_t i=0;i<devices.size();++i){
                    auto label=devices[i].name.empty()?"Controller":devices[i].name;
                    const auto duplicates=std::count_if(devices.begin(),devices.end(),[&](const MenuGamepad &d){return d.name==devices[i].name;});
                    if(duplicates>1)label+=" #"+std::to_string(i+1);
                    ids.push_back(devices[i].id);names.push_back(label);
                }
                auto found=std::find(ids.begin(),ids.end(),s.gamepad_devices[player]);
                if(found==ids.end()){ids.push_back(s.gamepad_devices[player]);names.emplace_back("Saved controller (unplugged)");found=std::prev(ids.end());}
                int index=int(found-ids.begin());
                if(ui::dropdown("##device",names,index,width)){
                    const auto old=s.gamepad_devices[player],chosen=ids[static_cast<size_t>(index)];
                    if(chosen!="auto"&&chosen!="none")for(unsigned p=0;p<4;++p)if(int(p)!=player&&s.gamepad_devices[p]==chosen){s.gamepad_devices[p]=old;set_feedback("Controllers swapped between players");}
                    s.gamepad_devices[player]=chosen;
                }
            },"p.device");
            note(device_line(),ui::palette().secondary);
            if(host.host_action)row("Controller join screen","Let each player press a button on their pad to claim a slot.",[&](float width){
                if(ui::button("Open join screen",ui::Kind::Secondary,width,bool(host.host_action)))host_action("players");
            });
            setting_row("smooth_analog","Smooth analog movement","Use the stick for full-circle steering and speed control. Off uses eight directions.",[&](float){
                if(ui::toggle("##smoothanalog",s.smooth_analog))s.smooth_analog=!s.smooth_analog;
            });
            if(s.gamepad_devices[player]!="none")row("Stick dead zone","Stick travel ignored near the centre to prevent drift.",[&](float width){
                float percent=100.0f*s.analog_deadzone[player]/32767.0f;
                field(width,[&]{if(ImGui::SliderFloat("##threshold",&percent,0.0f,3000000.0f/32767.0f,"%.0f%%",ImGuiSliderFlags_AlwaysClamp))s.analog_deadzone[player]=std::clamp(int(std::lround(percent*32767.0f/100.0f)),0,30000);});
            },"p.threshold");
            row("Hold Fight to repeat","Automatically repeats attacks while Fight is held down.",[&](float){if(ui::toggle("##hold",s.hold_to_attack[player]))s.hold_to_attack[player]=!s.hold_to_attack[player];},"p.hold");
            if(s.hold_to_attack[player])row("Repeat rate","Attacks per second while Fight is held.",[&](float width){
                int rate=int(s.hold_to_attack_rate[player]);
                field(width,[&]{if(ImGui::SliderInt("##holdrate",&rate,2,30,"%d / sec",ImGuiSliderFlags_AlwaysClamp))s.hold_to_attack_rate[player]=unsigned(rate);});
            },"p.hold_rate");
#ifdef _WIN32
            section("First person");
            const auto &pad=s.gamepad_bindings[player];
            if(std::find(s.operator_pad.begin(),s.operator_pad.end(),"dpad_up")!=s.operator_pad.end())
                note("D-pad Up is a cabinet switch in this settings file, so first person is off. Reset entire tab, below, clears it.",ui::palette().secondary);
            else if(std::find(pad.begin(),pad.end(),"dpad_up")!=pad.end())
                note("Clear this player's D-pad Up binding to enable first person.",ui::palette().secondary);
            else if(s.first_person_layout(player)){
                note("D-pad Up  Toggle view     RT  Attack     LT  Turbo     B  Magic",ui::palette().secondary);
                note("A  Send companions     X  Recall",ui::palette().secondary);
            } else note("D-pad Up  Toggle view     Your controller bindings apply in both views.",ui::palette().secondary);
            setting_row("look_sensitivity","Horizontal sensitivity","Adjust first-person turning speed.",[&](float width){
                field(width,[&]{ImGui::SliderFloat("##look_speed",&s.look_sensitivity,25,250,"%.0f%%",ImGuiSliderFlags_AlwaysClamp);});
            });
            setting_row("look_vertical_sensitivity","Vertical sensitivity","Adjust how fast you look up and down.",[&](float width){
                field(width,[&]{ImGui::SliderFloat("##look_vertical",&s.look_vertical_sensitivity,25,250,"%.0f%%",ImGuiSliderFlags_AlwaysClamp);});
            });
            setting_row("look_deadzone","Right stick dead zone","Raise this if the first-person camera drifts when you let go.",[&](float width){
                field(width,[&]{ImGui::SliderFloat("##look_zone",&s.look_deadzone,0,40,"%.0f%%",ImGuiSliderFlags_AlwaysClamp);});
            });
            setting_row("first_person_fov","First-person field of view","Horizontal angle at 16:9. Your overhead view keeps its own field of view.",[&](float width){
                field(width,[&]{if(ImGui::SliderFloat("##fp_fov",&s.first_person_fov,75,120,"%.0f deg",ImGuiSliderFlags_AlwaysClamp))s.first_person_fov=std::round(s.first_person_fov);});
            });
#endif
            section("Menu & Prompts");
            setting_row("glyph_style","Button prompts","Automatic matches the controller you touched last.",[&](float width){
                choice("##glyphs",{"auto","xbox","playstation","nintendo"},{"Automatic","Xbox","PlayStation","Nintendo"},s.glyph_style,width);
            });
            row("Start button pauses","Use Start to pause and the bottom face button to join. Off keeps arcade Start.",[&](float){
                if(ui::toggle("##start_pause",s.start_opens_pause))s.start_opens_pause=!s.start_opens_pause;
            },"start_opens_pause");
            return;
        }
        if(current_group()==1){
            section("Button Mapping");
            chip_header();
            for(unsigned a=0;a<10;++a)binding_row(a);
            row("Reset buttons","Restores default keyboard and controller bindings for this player.",[&](float width){
                if(ui::button("Reset to defaults",ui::Kind::Secondary,width)){
                    const PcSettings defaults;s.keys[player]=defaults.keys[player];s.gamepad_bindings[player]=defaults.gamepad_bindings[player];
                    set_feedback("Player "+std::to_string(player+1)+" buttons reset; apply to keep");transaction.clear_message();
                }
            });
            return;
        }
        section("Vibration");
        if(s.gamepad_devices[player]=="none"){
            note("This player uses the keyboard only. Choose a gamepad under Controller to set up vibration.",ui::palette().secondary);
            return;
        }
        row("Vibration","Enable rumble for this player. Strength and event settings apply to everyone.",[&](float){if(ui::toggle("##rumble",s.rumble[player]))s.rumble[player]=!s.rumble[player];},"p.rumble");
        if(s.rumble[player])setting_row("rumble_strength","Vibration strength","Rumble intensity across all players with vibration enabled.",[&](float width){
            float percent=s.rumble_strength*100.0f;
            const bool test=bool(host.host_action);
            const float half=test?std::max(40.0f,(width-8.0f)*0.6f):width;
            field(half,[&]{if(ImGui::SliderFloat("##rumblestrength",&percent,0.0f,100.0f,"%.0f%%",ImGuiSliderFlags_AlwaysClamp))s.rumble_strength=percent/100.0f;});
            if(test){ImGui::SameLine(0,ui::px(8));if(ui::button("Test",ui::Kind::Ghost,width-half-8.0f))host_action("rumble_test:"+std::to_string(player)+":"+std::to_string(int(std::lround(s.rumble_strength*100.0f))));}
        });
        if(s.rumble[player]&&details_row(vibration_details,"Vibration events","Choose which events trigger vibration for all players.")){
            setting_row("rumble_hits","Vibrate on hits and deaths","Rumble when hurt, falling, dying or reviving. Applies to all players.",[&](float){
                if(ui::toggle("##rumblehits",s.rumble_hits))s.rumble_hits=!s.rumble_hits;});
            setting_row("rumble_combat","Vibrate in combat","Rumble on kills, generator hits, magic and turbo attacks for all players.",[&](float){
                if(ui::toggle("##rumblecombat",s.rumble_combat))s.rumble_combat=!s.rumble_combat;});
            setting_row("rumble_pickups","Vibrate on pickups","Enable pickup rumble for all players.",[&](float){
                if(ui::toggle("##rumblepickups",s.rumble_pickups))s.rumble_pickups=!s.rumble_pickups;});
            setting_row("rumble_progress","Vibrate on progress","Rumble on level-ups, boss wins and level completion for all players.",[&](float){
                if(ui::toggle("##rumbleprogress",s.rumble_progress))s.rumble_progress=!s.rumble_progress;});
        }
    }

    void chip_header(){
        gdl::ui_layout::Hideable hide;hide.begin();
        const ImVec2 at=ImGui::GetCursorScreenPos();
        const float width=ImGui::GetContentRegionAvail().x,control_x=std::floor(width*0.48f),control_w=width-control_x;
        const float half=std::max(ui::px(40),(control_w-ui::px(8))*0.5f);
        const auto &p=ui::palette();
        const ImVec2 e=gdl::ui_layout::text(ImGui::GetWindowDrawList(),"body","column:keyboard",ImVec2(at.x+control_x+ui::px(10),at.y),"Keyboard",ui::Font::Semibold,ui::size::kDetail,p.tertiary,half-ui::px(10));
        gdl::ui_layout::text(ImGui::GetWindowDrawList(),"body","column:controller",ImVec2(at.x+control_x+half+ui::px(18),at.y),"Controller",ui::Font::Semibold,ui::size::kDetail,p.tertiary,half-ui::px(10));
        ImGui::Dummy(ImVec2(width,e.y+ui::px(2)));
        hide.end(at.y,at.y+e.y,"columns");
    }

    void binding_row(unsigned a){
        auto &s=transaction.draft();
        const std::string help=std::string("Choose a binding. Used inputs swap actions.")+
            (a==7&&s.start_opens_pause?" With 'Start button pauses' on, A also starts and joins.":"");
        row(actions[a],help.c_str(),[&](float width){
            const float half=std::max(40.0f,(width-8.0f)*0.5f);
            ImRect rect;
            const auto key=s.keys[player][a].empty()?std::string("None"):s.keys[player][a];
            auto label=ui::fit_end(key,ui::Font::Regular,ui::size::kDetail+0.5f,ui::px(half-20));
            if(ui::key_chip("##key",label.c_str(),false,half,rect))edit_binding(a,false);
            gdl::ui_layout::last_item("body",std::string("key:")+actions[a]);
            ImGui::SameLine(0,ui::px(8));
            std::string pad=gamepad_binding_label(s.gamepad_bindings[player][a]);
            if(s.gamepad_bindings[player][a].empty())pad="None";
            label=ui::fit_end(pad,ui::Font::Regular,ui::size::kDetail+0.5f,ui::px(half-20));
            if(ui::key_chip("##pad",label.c_str(),false,half,rect))edit_binding(a,true);
        });
    }

    MenuTechniqueStatus technique(const std::string &name)const{
        if(host.technique_status){try{return host.technique_status(name);}catch(const std::exception &e){return {false,e.what()};}}
        return pc_menu_technique_status(name,host_info());
    }
    bool technique_choice(const char *id,const std::vector<const char*> &values,const std::vector<std::string> &names,std::string &value,float width){
        // Never greyed or refused on what was detected: see the frame generation row.
        int index=index_of(values,value);
        if(ui::dropdown(id,names,index,width)){value=values[size_t(index)];return true;}
        if(const auto status=technique(value);!status.available){ui::gap(5);words(names[size_t(index_of(values,value))]+" was not detected on this PC: "+status.reason+". If it cannot run, the game plays without it.",ui::palette().tertiary,ui::size::kDetail);}
        return false;
    }
    double reset_saves_armed=-10.0;
    void host_action(const std::string &action){
        try{if(host.host_action)host.host_action(action);}
        catch(const std::exception &e){error=e.what();}
    }

    void binding_popup(){
        if(open_binding_popup){ImGui::OpenPopup("Edit binding##gdl");open_binding_popup=false;}
        const auto screen=ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(ui::px(420),screen.x-ui::px(24)),0),ImVec2(std::max(120.0f,screen.x-ui::px(24)),std::max(100.0f,screen.y-ui::px(24))));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(ui::px(20),ui::px(20)));
        ImGui::SetNextWindowPos(ImVec2(screen.x*0.5f,screen.y*0.5f),ImGuiCond_Always,ImVec2(0.5f,0.5f));
        if(ImGui::BeginPopupModal("Edit binding##gdl",nullptr,ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoMove)){
            {ImGuiWindow *w=ImGui::GetCurrentWindow();gdl::ui_layout::region("modal",ImRect(w->Pos,w->Pos+w->Size));}
            if(binding_dialog==BindingDialog::None){ImGui::CloseCurrentPopup();}
            else{
                const auto title=operator_binding()?std::string("Cabinet / ")+operator_switch_bindings[binding_action].label:
                    "Player "+std::to_string(binding_player+1)+" / "+actions[binding_action];
                ui::text(title.c_str(),ui::Font::Semibold,ui::size::kLead,ui::palette().text);ui::gap(12);
                if(binding_dialog==BindingDialog::Choose){
                    const auto current=binding_gamepad?std::string(gamepad_binding_label(binding())):binding().empty()?std::string("Unbound"):binding();
                    words(std::string(binding_gamepad?"Controller: ":"Keyboard: ")+current,ui::palette().secondary);ui::gap(16);
                    const bool has_device=!binding_gamepad||device_choice()!="none";
                    if(!has_device){words("Choose a controller in Controller to bind a gamepad button.",ui::palette().secondary,ui::size::kDetail);ui::gap(10);}
                    if(ui::button("Change binding",ui::Kind::Primary,available_width(),has_device))start_capture();
                    ImGui::SetItemDefaultFocus();ui::gap(8);
                    if(ui::button("Clear binding",ui::Kind::Secondary,available_width()))set_binding({});
                    ui::gap(8);
                    if(ui::button("Cancel",ui::Kind::Ghost,available_width())||ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight,false))binding_dialog=BindingDialog::None;
                }else{
                    words(binding_gamepad?"Press a controller button or trigger.":"Press the keyboard key you want to use.",ui::palette().accent);ui::gap(10);
                    words("Escape, F1, Guide or L3 + R3 cancels. Release a held trigger before pressing it again.",ui::palette().secondary,ui::size::kDetail);ui::gap(16);
                    if(ui::button("Cancel capture",ui::Kind::Secondary,available_width()))binding_dialog=BindingDialog::None;
                }
                if(binding_dialog==BindingDialog::None)ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
    }

    void confirmation_popup(){
        // A timeout or an Escape handled before drawing cancels the
        // pending departure as well as the display trial.
        if(!transaction.requires_revert())leave_on_confirm=false;
        if(transaction.requires_revert()&&!ImGui::IsPopupOpen("Display settings##gdl"))ImGui::OpenPopup("Display settings##gdl");
        const auto screen=ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowSizeConstraints(ImVec2(std::min(ui::px(440),screen.x-ui::px(24)),0),ImVec2(std::max(120.0f,screen.x-ui::px(24)),std::max(100.0f,screen.y-ui::px(24))));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(ui::px(20),ui::px(20)));
        if(ImGui::BeginPopupModal("Display settings##gdl",nullptr,ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings)){
            if(!transaction.requires_revert())ImGui::CloseCurrentPopup();
            else{
                if(transaction.rollback_failed()){
                    ui::text("Restore previous settings",ui::Font::Semibold,ui::size::kLead,ui::palette().text);ui::gap(10);
                    words(transaction.error(),ui::palette().danger);ui::gap(16);
                    if(ui::button("Retry restore",ui::Kind::Primary,available_width()))transaction.revert();
                }else{
                    ui::text("Keep these display settings?",ui::Font::Semibold,ui::size::kLead,ui::palette().text);ui::gap(10);
                    words("Reverting in "+std::to_string(transaction.remaining())+" seconds.",ui::palette().secondary);ui::gap(14);
                    ui::progress_bar(ImGui::GetID("##timer"),float(transaction.remaining())/SettingsTransaction::confirm_seconds,available_width(),5);ui::gap(18);
                    if(ui::button("Keep and save",ui::Kind::Primary,available_width())){
                        const auto result=transaction.confirm();
                        if(leave_on_confirm&&result==SettingsTransaction::Result::Saved)close_after=true;
                    }
                    ImGui::SetItemDefaultFocus();ui::gap(8);
                    if(ui::button("Revert",ui::Kind::Secondary,available_width())||ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight,false))transaction.revert();
                }
                if(!transaction.requires_revert())ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
    }

    // ======== 5. Cheats (docs/cheats.md) ========
    // Local Co-op (split screen, beta): opened from the pause menu while the players share split views (open_coop).
    // The two split-screen choices: on General (Play style) and on the pause menu's Local Co-op page.
    void split_screen_rows(){
        auto &s=transaction.draft();
        row("Two-player split screen","Auto stacks views on ultrawide displays and splits them side by side otherwise.",[&](float width){
            static const std::vector<const char*> values={"auto","side","stacked"};
            static const std::vector<std::string> names={"Auto","Side by side","Top and bottom"};
            choice("##splitscreen_2p_layout",values,names,s.splitscreen_2p_layout,width);
        },"splitscreen_2p_layout");
        row("Player HUD size","The size of each player's health, gold and items strip at the bottom of their view.",[&](float width){
            static const std::vector<const char*> values={"small","normal","large"};
            static const std::vector<std::string> names={"Small","Normal","Large"};
            choice("##splitscreen_hud_size",values,names,s.splitscreen_hud_size,width);
        },"splitscreen_hud_size");
    }
    // Three rows per page keep the whole picker visible on small displays.
    struct HeroPage { const char *title; int first,end; };
    inline static constexpr HeroPage hero_pages[]={
        {"Heroes",-1,8},{"Alter egos",8,first_secret},
        {"Secret 1",first_secret,25},{"Secret 2",25,34},{"Secret 3",34,character_count}
    };
    int class_seat=-1,hero_page=0,return_seat=-1;

    // Standard buttons expand to the label plus 40 units. Keep long secret
    // names inside their column, including both Evil Wizard colours.
    bool hero_button(const char *name,const char *id,ui::Kind kind,float width){
        const auto font=ui::Font::Semibold;
        const auto size=ui::text_size(name,font,ui::size::kBody);
        if(size.x+ui::px(40)<=ui::px(width))
            return ui::button((std::string(name)+id).c_str(),kind,width);
        const bool pressed=ui::button(id,kind,width);
        const ImRect box(ImGui::GetItemRectMin(),ImGui::GetItemRectMax());
        const float scale=std::min(1.f,(box.GetWidth()-ui::px(10))/size.x);
        ui::push_font(font,ui::size::kBody);
        ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(),ImGui::GetFontSize()*scale,
            box.GetCenter()-size*(scale*0.5f),ui::palette().text,name);
        ui::pop_font();
        return pressed;
    }

    bool book_button(const std::string& caption,float width_units=0) {
        const bool row=width_units>0;
        const float w=row?ui::px(width_units):ImGui::GetContentRegionAvail().x,h=ui::px(row?36:48);
        const bool clicked=ImGui::Button(row?"###class":"###bestiary",{w,h});
        const bool hot=ImGui::IsItemHovered()||ImGui::IsItemFocused();
        const ImRect box(ImGui::GetItemRectMin(),ImGui::GetItemRectMax());
        auto* list=ImGui::GetWindowDrawList();
        const ImU32 gold=hot?IM_COL32(255,229,158,255):IM_COL32(231,184,103,255);
        list->AddRectFilled(box.Min,box.Max,hot?IM_COL32(118,30,39,255):IM_COL32(61,15,26,255),ui::px(3));
        list->AddRect(box.Min,box.Max,gold,ui::px(3),ui::px(hot?2:1));
        auto* face=ui::font(ui::Font::Regular);
        const float fs=ui::px(row?21:25);
        const float width=face->CalcTextSizeA(fs,FLT_MAX,0,caption.c_str()).x;
        // Equal whole-pixel insets keep the book clear of the focus rim
        // and its texture aligned to the pixel grid at fractional UI scales.
        const float inset=ui::px(7);
        const float icon=box.GetHeight()-2*inset;
        const float icon_space=row?0.f:icon+ui::px(9);
        const float fit=std::clamp((w-icon_space-ui::px(20))/width,.1f,1.f);
        const float left=std::round(box.GetCenter().x-(icon_space+width*fit)*.5f);
        if(!row) {
            const ImVec2 a(left,box.Min.y+inset);
            theme::companion_art(list,a,a+ImVec2(icon,icon),true);
        }
        const float top=std::round(box.GetCenter().y-fs*fit*.5f);
        list->AddText(face,fs*fit,ImVec2(left+icon_space,top),gold,caption.c_str());
        return clicked;
    }

    // As tall as the companions' seats, but plainly nothing to press.
    void human_seat(float width){
        const ImVec2 size(ui::px(width),ui::px(36)),at=ImGui::GetCursorScreenPos();
        const char *text="Human player";
        auto *list=ImGui::GetWindowDrawList();
        list->AddRect(at,at+size,ui::fade(ui::palette().accent,0.28f),ui::px(3),std::max(1.f,ui::scale()));
        const ImVec2 e=ui::text_size(text,ui::Font::Semibold,ui::size::kBody);
        gdl::ui_layout::text(list,"body","seat:human",ImVec2(std::round(at.x+(size.x-e.x)*0.5f),std::round(at.y+(size.y-e.y)*0.5f)),
            text,ui::Font::Semibold,ui::size::kBody,ui::palette().accent,size.x);
        ImGui::Dummy(size);
    }

    void companion_picker(CompanionParty party){
        if(class_seat<0)return;
        // Centre the grid so the last seat has as much room as the first.
        const auto screen=ImGui::GetIO().DisplaySize;
        const float width=std::min(690.f,(screen.x-16)/ui::scale());
        const float pad=10,gap=6;
        ImGui::SetNextWindowPos(ImVec2(screen.x*0.5f,screen.y*0.5f),ImGuiCond_Always,ImVec2(0.5f,0.5f));
        ImGui::SetNextWindowSize(ImVec2(ui::px(width),0));
        ImGui::PushStyleColor(ImGuiCol_Border,ui::palette().accent);
        ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize,std::max(1.f,ui::px(2)));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(ui::px(pad),ui::px(pad)));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(ui::px(gap),ui::px(gap)));
        if(ImGui::BeginPopup("##companion-class",ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings)){
            if(!party.available(class_seat)){
                ImGui::CloseCurrentPopup();
                focus_content=true;
            }else{
                auto &value=transaction.draft().*CompanionParty::slots[class_seat];
                const int pages=int(std::size(hero_pages));
                const bool left=ImGui::IsKeyPressed(ImGuiKey_LeftBracket,false)||ImGui::IsKeyPressed(ImGuiKey_GamepadL1,false);
                const bool right=ImGui::IsKeyPressed(ImGuiKey_RightBracket,false)||ImGui::IsKeyPressed(ImGuiKey_GamepadR1,false);
                hero_page=(hero_page+pages+int(right)-int(left))%pages;
                const auto &page=hero_pages[hero_page];
                const std::string title="Companion "+std::to_string(class_seat+1)+"   /   "+page.title;
                const auto at=ImGui::GetCursorScreenPos();
                auto* face=ui::font(ui::Font::Regular);
                const float fs=ui::px(24),w=ImGui::GetContentRegionAvail().x;
                const float fit=std::min(1.f,w/face->CalcTextSizeA(fs,FLT_MAX,0,title.c_str()).x);
                ImGui::GetWindowDrawList()->AddText(face,fs*fit,at,ui::palette().accent,title.c_str());
                ImGui::Dummy({w,fs});
                if(host.companion_bestiary && pc_menu_host_info().gpu_pipeline) {
                    const int selected=bestiary::lookup(value);
                    const std::string caption=selected>=0?std::string("The Bestiary   /   ")+bestiary::roster[selected].name:"The Bestiary";
                    if(book_button(caption)) {
                        ImGui::CloseCurrentPopup();
                        return_seat=class_seat;
                        host.companion_bestiary(class_seat,selected,[this,seat=class_seat](int id){
                            if(!companion_party().available(seat))return;
                            transaction.draft().*CompanionParty::slots[seat]=bestiary::form(id)?bestiary::roster[id].key:"auto";
                        });
                    }
                    if(selected>=0)ImGui::SetItemDefaultFocus();
                }
                const float cell=std::floor((ImGui::GetContentRegionAvail().x-2*ui::px(gap))/3)/ui::scale();
                for(int i=page.first;i<page.end;++i){
                    if((i-page.first)%3)ImGui::SameLine();
                    const char *key=i<0?"auto":character_choices[i].key;
                    const char *name=i<0?"Auto class":character_choices[i].name;
                    const bool selected=value==key;
                    ImGui::PushID(i);
                    if((left||right)&&i==page.first)ImGui::SetKeyboardFocusHere();
                    if(hero_button(name,"###pick",selected?ui::Kind::Primary:ui::Kind::Secondary,cell)){
                        value=key;
                        ImGui::CloseCurrentPopup();
                    }
                    if(selected||(value=="off"&&i<0))ImGui::SetItemDefaultFocus();
                    ImGui::PopID();
                }
                const int prev=(hero_page+pages-1)%pages,next=(hero_page+1)%pages;
                if(ui::button((std::string("< ")+hero_pages[prev].title+"###prev").c_str(),ui::Kind::Ghost,cell))hero_page=prev;
                ImGui::SameLine();
                if(ui::button("Back",ui::Kind::Ghost,cell))ImGui::CloseCurrentPopup();
                ImGui::SameLine();
                if(ui::button((std::string(hero_pages[next].title)+" >###next").c_str(),ui::Kind::Ghost,cell))hero_page=next;
            }
            ImGui::EndPopup();
        }
        // A tab switch can follow a selection immediately. Release the footer
        // here, even if the next frame no longer draws the roster.
        if(!ImGui::IsPopupOpen("##companion-class"))class_seat=-1;
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor();
    }
    // The Companions menu (squad) never scrolls: its scale is capped so that the seats and this bar share one screen.
    inline static constexpr float kSquadUnits=440.f;
    bool squad_focus_save=false;
    void squad_actions(CompanionParty party){
        auto &s=transaction.draft();
        const float height=ui::px(46),end=ImGui::GetWindowHeight()-ImGui::GetStyle().WindowPadding.y;
        ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(),end-height));
        const ImVec2 at=ImGui::GetCursorScreenPos();
        const float width=ImGui::GetContentRegionAvail().x/ui::scale();
        hairline(ImGui::GetWindowDrawList(),at.x,at.x+ui::px(width),at.y);
        ImGui::SetCursorScreenPos(at+ImVec2(0,ui::px(9)));
        const float side=std::floor((width-16)*0.29f);
        const auto hint=[&](const char *text){
            if(ImGui::IsItemHovered()||(ImGui::IsItemFocused()&&GImGui->NavCursorVisible))rows().companion_hint=text;
        };
        const bool changed=transaction.changed();
        if(ui::button(changed?"Save & back###finish":"Back###finish",ui::Kind::Primary,width-2*side-16)){
            if(changed)apply_and_save();else close_after=true;
        }
        // Fill and Remove all switch themselves off: the next thing to do is to save.
        if(squad_focus_save){squad_focus_save=false;rows().focus_first=true;}
        focus_first_control();
        gdl::ui_layout::last_item("body","control:Finish");
        if(changed)hint("Save your companions and return.");
        if(gdl::pc_menu_multiplayer())return;
        const CompanionParty quick{party.reserved?party.reserved:1u};
        ImGui::SameLine(0,ui::px(8));
        if(ui::button(side<170?"Fill###fill":"Fill open seats###fill",ui::Kind::Secondary,side,quick.next(s)>=0)){quick.recruit(s,true);squad_focus_save=true;}
        gdl::ui_layout::last_item("body","control:Fill");
        hint("Add a companion to every open seat. The game picks their classes and keeps the ones you chose.");
        ImGui::SameLine(0,ui::px(8));
        if(ui::button("Remove all###clear",ui::Kind::Ghost,side,party.count(s)>0)){party.dismiss(s);squad_focus_save=true;}
        gdl::ui_layout::last_item("body","control:Remove all");
        hint("Remove every companion when you save. Human players keep their seats.");
    }
    void companion_rows(){
        auto &s=transaction.draft();
        // AI companions play offline only. In a party the page says so and offers nothing to set.
        if(gdl::pc_menu_multiplayer()){
            section("Companions   /   Offline play only");
            note("AI companions do not join online or LAN games. Your companions are kept and return when you play offline.",ui::palette().secondary);
            if(squad_humans)squad_actions(companion_party());
            return;
        }
        const auto party=companion_party();
        // A standalone settings editor may explicitly configure P1. Always
        // leave someone to start the game when filling seats automatically.
        const CompanionParty quick{party.reserved?party.reserved:1u};
        const int next=quick.next(s);
        const unsigned count=party.count(s),capacity=party.capacity();
        const std::string title=std::string(squad_humans?"Local party":"Companions")+"   /   "+
            (capacity?std::to_string(count)+" of "+std::to_string(capacity)+" ready":"All seats taken");
        section(title.c_str());
        rows().roster=true;
        if(!capacity)note("All seats belong to players. A seat must open before a companion can join.",ui::palette().secondary);
        else if(squad_humans&&ImGui::GetContentRegionAvail().y>=ui::px(262))
            note("Choose a companion for each open seat. Press Attack on its controller to take over.",ui::palette().secondary);
        else if(!squad_humans)
            note("For offline play: single player, couch co-op and split screen. Online and LAN games are players only.",ui::palette().secondary);
        if(next>=0&&!squad_humans){
            const bool multiple=quick.capacity()-quick.count(s)>1;
            const std::string help="Add a companion to player "+std::to_string(next+1)+
                (multiple?". Fill adds one to every open seat and keeps your picks.":". Auto class picks a hero for you.");
            row("Quick setup",help.c_str(),[&](float width){
                const float w=multiple?(width-8)*0.5f:width;
                const bool add=ui::button(w<122?"Add###one":"Add one###one",ui::Kind::Primary,w);
                focus_first_control();
                bool fill=false;
                if(multiple){
                    ImGui::SameLine(0,ui::px(8));
                    fill=ui::button(w<150?"Fill###fill":"Fill open seats###fill",ui::Kind::Secondary,w);
                }
                if(add||fill){
                    quick.recruit(s,fill);
                    if(quick.next(s)<0)focus_content=true;
                }
            });
        }
        int open_seat=-1;
        // Spare height goes between the seats of the Companions menu.
        const float air=squad_humans?std::clamp((ImGui::GetContentRegionAvail().y/ui::scale()-242.f)/5.f,0.f,12.f):0.f;
        for(int n=0;n<4;++n){
            const std::string label="Player "+std::to_string(n+1);
            if(air>=1.f)ui::gap(air);
            if(!party.available(n)){
                row(label.c_str(),"Reserved for a human player.",[&](float width){
                    if(squad_humans)human_seat(width);
                    else words("Human player",ui::palette().accent,ui::size::kBody);
                },nullptr,false);
                continue;
            }
            const std::string key="companion_p"+std::to_string(n+1);
            const auto &value=s.*CompanionParty::slots[n];
            const bool occupied=party.assigned(s,n);
            const char *help=bestiary::lookup(value)>=0?"Open the roster to change this companion. Save to bring them into battle.":
                !occupied?"Choose a companion or use Add for an automatic pick.":
                value=="auto"?"Auto class picks an unused hero to balance melee and ranged classes.":
                "Changes take effect the next time this companion chooses a hero.";
            setting_row(key.c_str(),label.c_str(),help,[&](float width){
                const float action=std::clamp(width*0.28f,96.f,150.f);
                const int pick=companion_choice(value);
                const auto* form=bestiary::form(bestiary::lookup(value));
                const char *name=form?form->name:pick>=0?character_choices[pick].name:pick==-1?"Auto class":"Choose";
                if(form?book_button(name,width-action-8):hero_button(name,"###class",ui::Kind::Secondary,width-action-8))open_seat=n;
                if(return_seat==n){
                    ImGui::FocusWindow(ImGui::GetCurrentWindow());
                    rows().focus_first=true;
                }
                focus_first_control();
                ImGui::SameLine(0,ui::px(8));
                if(ui::button(occupied?"Remove###seat":"Add###seat",occupied?ui::Kind::Ghost:ui::Kind::Secondary,action))
                    party.toggle(s,n);
                if(ImGui::IsItemHovered()||(ImGui::IsItemFocused()&&GImGui->NavCursorVisible))
                    rows().companion_hint=occupied?"Remove only this companion when you save.":
                        "Add a companion here and let the game choose a class.";
            });
        }
        return_seat=-1;
        if(open_seat>=0){
            class_seat=open_seat;
            const int pick=companion_choice(s.*CompanionParty::slots[class_seat]);
            hero_page=0;
            while(pick>=hero_pages[hero_page].end)++hero_page;
            ImGui::OpenPopup("##companion-class");
        }
        companion_picker(party);
        if(party.count(s)&&!squad_humans){
            row("Clear party","Remove all companions when you save. Human players keep their seats.",[&](float width){
                if(ui::button("Remove all",ui::Kind::Ghost,width)){
                    party.dismiss(s);focus_content=true;
                }
            });
        }
        if(squad_humans)squad_actions(party);
        rows().roster=false;
    }
    void coop_page(){
        auto &s=transaction.draft();
        note("Split screen (beta): each player has their own view. Changes show as soon as you apply them.",ui::palette().tertiary);
        section("Views");
        if(host_info().gpu_pipeline)split_screen_rows();   // the split views are drawn by the scene renderer
        companion_rows();
        section("Shared rules");
        setting_row("continue_countdown","Continue countdown","Limit how long a fallen hero has to continue.",[&](float){
            if(ui::toggle("##continue_countdown",s.continue_countdown))s.continue_countdown=!s.continue_countdown;
        },party_fixed());
        setting_row("boss_pace","Boss pace","Balanced shortens solo fights most. Fast cuts fights to about a third.",[&](float width){
            static const std::vector<const char*> values={"arcade","balanced","fast"};
            static const std::vector<std::string> names={"Arcade (original)","Balanced","Fast"};
            choice("##boss_pace",values,names,s.boss_pace,width);
        },party_fixed());
    }
    void cheats_page(){
        auto &s=transaction.draft();
        note("Cheats change how the game plays. Every cheat is off by default.",ui::palette().tertiary);
        section("Characters");
        // Peers do not exchange settings: a network session always keeps the original roster rule.
        const std::string blocked=gdl::pc_menu_multiplayer()?"paused during online and LAN play, so every player keeps the same roster":"";
        setting_row("cheat_unlock_characters","Unlock all characters",
            "Move past the last hero to find hidden classes. Press Turbo to switch between twins.",
            [&](float){if(ui::toggle("##unlock_characters",s.cheat_unlock_characters))s.cheat_unlock_characters=!s.cheat_unlock_characters;},blocked);
        // Only a model swap: allowed online and LAN, each player's own choice travels in their synced input.
        setting_row("code_characters","Code characters",
            "Browse 26 extra looks past the last hero. Class abilities stay the same.",
            [&](float){if(ui::toggle("##code_characters",s.code_characters))s.code_characters=!s.code_characters;});
    }

    // ======== Frame: 5-Tab Header, Scrollable Page, Help Strip, Footer ========
    bool request_back=false,open_leave_popup=false,close_after=false,leave_on_confirm=false;
    float tab_glide=-1;
    void step_page(int direction){
        if(coop_only)return;
        page=(page+direction+tab_count)%tab_count;
        focus_content=true;
    }
    gdl::ui_layout::Device prompt_device()const{
        return gdl::ui_layout::current_device();
    }
    void hairline(ImDrawList *list,float x0,float x1,float y){
        list->AddLine(ImVec2(x0,std::round(y)+0.5f),ImVec2(x1,std::round(y)+0.5f),ui::fade(ui::palette().accent,0.22f),1.0f);
    }
    void header(ImDrawList *list,const ImRect &band,float s){
        const auto &c=ui::palette();
        // Local Co-op alone: one title in the tab's place.
        const char *const coop_names[]={squad_humans?"Companions":"Local Co-op"};
        const char *const *names=coop_only?coop_names:tab_names;
        const int count=coop_only?1:int(tab_count),current=coop_only?0:page;
        // The tabs in the game's lettering; the open one in gold with a gem under it.
        const float tab_h=std::round(36*s),y=band.Max.y-tab_h-std::round(5*s);
        const float room=band.GetWidth();
        ImFont *lettering=theme::title_font();
        std::array<float,tab_count> widths{};float total=0,tab_size=std::round((squad_humans?29:21)*s),pad=std::round(22*s);
        auto tab_width=[&](int t){return lettering->CalcTextSizeA(tab_size,FLT_MAX,0,names[t]).x;};
        for(int attempt=0;attempt<8;++attempt){
            float text=0;for(int t=0;t<count;++t)text+=tab_width(t);
            pad=std::clamp(std::floor((room-text)/(2.0f*count)),std::round(6*s),std::round(28*s));
            total=0;for(int t=0;t<count;++t){widths[size_t(t)]=tab_width(t)+2*pad;total+=widths[size_t(t)];}
            if(total<=room)break;
            tab_size=std::max(8.0f,tab_size-std::max(1.0f,std::round(s)));
        }
        float x=std::max(std::round(band.Min.x+(band.GetWidth()-total)*0.5f),band.Min.x);
        const float tabs_x=x;
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav,true);
        for(int t=0;t<count;++t){
            const ImRect r(ImVec2(x,y),ImVec2(x+widths[size_t(t)],y+tab_h));
            ImGui::SetCursorScreenPos(r.Min);
            ImGui::PushID(t);
            if(ImGui::InvisibleButton("##tab",r.GetSize())&&current!=t&&!coop_only){page=t;focus_content=true;}
            const bool hovered=ImGui::IsItemHovered();
            ImGui::PopID();
            const bool active=current==t;
            const ImVec2 e=lettering->CalcTextSizeA(tab_size,FLT_MAX,0,names[t]);
            const ImVec2 at(r.Min.x+pad,r.Min.y+std::round((tab_h-e.y)*0.5f));
            const int first=list->VtxBuffer.Size;
            gdl::ui_layout::title(list,"header",std::string("tab:")+names[t],at,names[t],tab_size,
                active?IM_COL32_WHITE:hovered?c.text:ui::fade(c.secondary,0.85f));
            if(active){
                const int n=list->VtxBuffer.Size-first;
                ImGui::ShadeVertsLinearColorGradientKeepAlpha(list,first+n/2,list->VtxBuffer.Size,ImVec2(0,at.y+e.y*0.2f),ImVec2(0,at.y+e.y*0.95f),
                                                              IM_COL32(255,238,190,255),IM_COL32(226,160,62,255));
            }
            x+=widths[size_t(t)];
        }
        ImGui::PopItemFlag();
        float ux=tabs_x;for(int t=0;t<current;++t)ux+=widths[size_t(t)];
        if(tab_glide<0)tab_glide=ux;
        tab_glide+=(ux-tab_glide)*std::min(1.0f,ImGui::GetIO().DeltaTime*18.0f);
        {
            const float x0=tab_glide+pad*0.5f,x1=tab_glide+widths[size_t(current)]-pad*0.5f,ly=y+tab_h-std::max(2.0f,2*s);
            const ImU32 gold=c.accent,clear=ui::fade(c.accent,0.0f);const float mid=(x0+x1)*0.5f,t=std::max(1.0f,std::round(1.5f*s));
            list->AddRectFilledMultiColor(ImVec2(x0,ly),ImVec2(mid,ly+t),clear,gold,gold,clear);
            list->AddRectFilledMultiColor(ImVec2(mid,ly),ImVec2(x1,ly+t),gold,clear,clear,gold);
            theme::gem(list,ImVec2(mid,ly+t*0.5f),std::round(4.5f*s),gold);
        }

        hairline(list,band.Min.x,band.Max.x,band.Max.y-1);
    }

    static std::vector<std::string> two_lines(const std::string &text,float width,ui::Font font,float size){
        std::vector<std::string> out;std::string rest=text;
        while(!rest.empty()&&out.size()<2){
            if(ui::text_size(rest.c_str(),font,size).x<=width||out.size()==1){
                out.push_back(out.size()==1?ui::fit_end(rest,font,size,width):rest);break;
            }
            size_t cut=rest.size();
            while(cut>0){cut=rest.rfind(' ',cut-1);if(cut==std::string::npos){cut=0;break;}if(ui::text_size(rest.substr(0,cut).c_str(),font,size).x<=width)break;}
            if(cut==0){out.push_back(ui::fit_end(rest,font,size,width));break;}
            out.push_back(rest.substr(0,cut));rest=rest.substr(cut+1);
        }
        return out;
    }

    // ======== Option preview images (runtime/ui/option_previews.h, docs/option_previews.md) ========
    // The help strip of an Enhancements option shows its "off" and strongest pictures side by side when the player's PC
    // has made them ("Generate preview images" at the end of the Enhancements page). Drawn at whole pixels: shrunk with an
    // area filter to the size that fits, or doubled with nearest sampling on large displays, never stretched.
    struct PreviewPictures {
        static constexpr size_t kMaxCache=24;
        struct CachedPair { std::string key; int w=0,h=0; bool ok=false; std::vector<uint32_t> rgba; };
        struct DecodeRequest { std::string key; std::filesystem::path off,on; int w=0,h=0; };

        ImTextureData *texture=nullptr;   // off | on, side by side, at the drawn size (2*w x h) in its top-left corner
        std::string loaded;               // option|size|generation the texture holds
        int w=0,h=0;bool ok=false;
        std::filesystem::path folder;std::string version;previews::Manifest manifest;
        previews::FolderIndex index;
        std::string settings_file,build;
        bool initialized=false;unsigned generation=0;bool any=false;

        std::vector<CachedPair> lru;      // UI thread only (MRU at back)
        std::mutex worker_mutex;
        std::condition_variable worker_cv;
        std::thread worker;
        bool worker_stop=false,worker_has_req=false;
        DecodeRequest pending_req;
        std::string in_flight_key;
        std::vector<CachedPair> completed;

        ~PreviewPictures(){
            {
                std::lock_guard lock(worker_mutex);
                worker_stop=true;
            }
            worker_cv.notify_one();
            if(worker.joinable())worker.join();
            if(texture){
                if(ImGui::GetCurrentContext())ImGui::UnregisterUserTexture(texture);
                IM_DELETE(texture);
                texture=nullptr;
            }
        }
        static previews::Image fit_thumb(const previews::Image &im,int w,int h){
            // A file of another size (damaged or foreign cache entry) is resampled, never indexed as a thumbnail.
            if(im.w!=previews::kThumbW||im.h!=previews::kThumbH)return previews::downscale(im,w,h);
            if(h==2*previews::kThumbH){ // nearest 2x
                previews::Image out;out.w=w;out.h=h;out.rgba.resize(size_t(w)*size_t(h));
                for(int y=0;y<h;++y)for(int x=0;x<w;++x)out.rgba[size_t(y)*size_t(w)+size_t(x)]=im.rgba[size_t(y/2)*size_t(im.w)+size_t(x/2)];
                return out;
            }
            return h==im.h?im:previews::downscale(im,w,h);
        }
        void ensure_worker(){
            if(worker.joinable())return;
            worker=std::thread([this]{
                for(;;){
                    DecodeRequest req;
                    {
                        std::unique_lock lock(worker_mutex);
                        worker_cv.wait(lock,[this]{return worker_stop||worker_has_req;});
                        if(worker_stop)return;
                        req=std::move(pending_req);
                        worker_has_req=false;
                        in_flight_key=req.key;
                    }
                    CachedPair res;res.key=req.key;res.w=req.w;res.h=req.h;
                    previews::Image off,on;
                    if(previews::read_png(req.off,off)&&previews::read_png(req.on,on)){
                        const previews::Image a=fit_thumb(off,req.w,req.h),b=fit_thumb(on,req.w,req.h);
                        res.rgba.resize(size_t(2*req.w)*size_t(req.h));
                        for(int y=0;y<req.h;++y){
                            std::memcpy(&res.rgba[size_t(y)*size_t(2*req.w)],&a.rgba[size_t(y)*size_t(req.w)],size_t(req.w)*4);
                            std::memcpy(&res.rgba[size_t(y)*size_t(2*req.w)+size_t(req.w)],&b.rgba[size_t(y)*size_t(req.w)],size_t(req.w)*4);
                        }
                        res.ok=true;
                    }
                    {
                        std::lock_guard lock(worker_mutex);
                        in_flight_key.clear();
                        completed.push_back(std::move(res));
                    }
                }
            });
        }
        void drain_completed(){
            std::vector<CachedPair> done;
            {
                std::lock_guard lock(worker_mutex);
                if(completed.empty())return;
                done.swap(completed);
            }
            for(auto &item:done){
                auto it=std::find_if(lru.begin(),lru.end(),[&](const CachedPair &e){return e.key==item.key;});
                if(it!=lru.end())*it=std::move(item);
                else{
                    if(lru.size()>=kMaxCache)lru.erase(lru.begin());
                    lru.push_back(std::move(item));
                }
            }
        }
        void request_decode(const std::string &key,const std::filesystem::path &off,const std::filesystem::path &on,int rw,int rh){
            ensure_worker();
            {
                std::lock_guard lock(worker_mutex);
                if(in_flight_key==key||(worker_has_req&&pending_req.key==key))return;
                pending_req=DecodeRequest{key,off,on,rw,rh};
                worker_has_req=true;
            }
            worker_cv.notify_one();
        }
        // One texture of the largest pair size (2 x 640 by 360) for the whole session; a pair fills its top-left corner and
        // the draw takes its UVs from the texture's size. Re-Create()ing a live texture on a size change (another UI scale
        // or help band height) gave it a new presenter id and leaked the old slot (audit c_ui-5, 2026-12-17).
        void upload_pair(const CachedPair &pair){
            constexpr int kTexW=4*previews::kThumbW,kTexH=2*previews::kThumbH;
            const int tw=std::min(2*pair.w,kTexW),th=std::min(pair.h,kTexH);
            if(tw<=0||th<=0||pair.rgba.size()<size_t(2*pair.w)*size_t(pair.h))return;
            if(!texture){
                texture=IM_NEW(ImTextureData)();
                texture->Create(ImTextureFormat_RGBA32,kTexW,kTexH);
                ImGui::RegisterUserTexture(texture);
            }
            for(int y=0;y<th;++y)std::memcpy(texture->GetPixelsAt(0,y),pair.rgba.data()+size_t(y)*size_t(2*pair.w),size_t(tw)*4);
            if(texture->Status==ImTextureStatus_OK||texture->Status==ImTextureStatus_WantUpdates){   // a pending update stays an update: WantCreate on a live texture leaks its presenter slot
                const ImTextureRect r{0,0,uint16_t(tw),uint16_t(th)};
                texture->Updates.resize(0);
                texture->Updates.push_back(r);texture->UpdateRect=r;texture->SetStatus(ImTextureStatus_WantUpdates);
            }else if(texture->Status!=ImTextureStatus_WantCreate)texture->SetStatus(ImTextureStatus_WantCreate);
            w=pair.w;h=pair.h;ok=true;
        }
    } pictures;
    void preview_refresh(){
        const auto &info=host_info();
        const unsigned generation=previews::job_generation();
        if(!pictures.initialized||generation!=pictures.generation||info.settings_file!=pictures.settings_file||info.build!=pictures.build){
            pictures.initialized=true;
            pictures.generation=generation;
            pictures.settings_file=info.settings_file;
            pictures.build=info.build;
            pictures.folder=previews::cache_folder(info.settings_file);
            pictures.version=previews::cache_version(info.build);
            previews::load_manifest(pictures.folder,pictures.manifest);
            pictures.index=previews::scan_folder(pictures.folder,pictures.version);
            pictures.lru.clear();
            pictures.loaded.clear();
            pictures.ok=false;
        }
        const auto state=previews::job_status().state;
        pictures.any=pictures.manifest.version==pictures.version||state==previews::JobState::Running||state==previews::JobState::Cancelling;
    }
    // Whether the Enhancements help strip is drawn tall enough for the pictures.
    bool preview_band(){
        if(page!=TEnhancements||current_group()==0||ImGui::GetIO().DisplaySize.y<480)return false;
        preview_refresh();
        return pictures.any;
    }
    // Draws the pictures of `key` at the right of `band`; returns the width they take (0: none) and sets `note` to the
    // line that stands in for them (being prepared, skipped and why).
    float preview_images(ImDrawList *list,const ImRect &band,float s,const std::string &key,std::string &note){
        note.clear();
        if(key.empty()||!graphics_option(key.c_str())||!preview_band())return 0;
        const bool running=previews::job_status().state==previews::JobState::Running;
        const auto p=previews::preview_for(key,pictures.folder,pictures.version,pictures.manifest,running,&pictures.index);
        note=p.note;
        if(p.status!=previews::OptionPreview::Status::Ready)return 0;
        const auto &c=ui::palette();
        const float label=ui::text_size("Off",ui::Font::Semibold,ui::size::kDetail).y;
        const float room=band.GetHeight()-std::round(12*s)-label-std::round(22*s);   // clear of the footer rule
        int h=int(room);
        if(h>=2*previews::kThumbH)h=2*previews::kThumbH;else if(h>=previews::kThumbH)h=previews::kThumbH;
        if(h<36)return 0;
        const int w=h*previews::kThumbW/previews::kThumbH;
        const std::string want=key+"|"+std::to_string(h)+"|"+std::to_string(pictures.generation);
        pictures.drain_completed();
        bool have_image=false;
        if(pictures.loaded==want){
            if(!pictures.ok)return 0;
            have_image=pictures.texture!=nullptr;
        }else{
            auto it=std::find_if(pictures.lru.begin(),pictures.lru.end(),[&](const PreviewPictures::CachedPair &e){return e.key==want;});
            if(it!=pictures.lru.end()){
                // LRU hit: promote to most-recently-used and upload immediately (0 disk I/O).
                if(it+1!=pictures.lru.end())std::rotate(it,it+1,pictures.lru.end());
                const auto &hit=pictures.lru.back();
                pictures.loaded=want;
                if(hit.ok){pictures.upload_pair(hit);have_image=true;}
                else{pictures.ok=false;return 0;}
            }else{
                // Cache miss: decode/downscale off the UI thread; hold the framed slot so layout stays steady.
                pictures.request_decode(want,p.off,p.on,w,h);
            }
        }
        const float gap=std::round(10*s),rim=std::max(1.0f,std::round(2*s));
        const float total=2*(w+2*rim)+gap;
        const float x0=std::round(band.Max.x-total),y0=std::round(band.Min.y+std::round(12*s));
        const float tw=have_image?float(pictures.texture->Width):1.0f,th=have_image?float(pictures.texture->Height):1.0f;
        for(int k=0;k<2;++k){
            const float x=x0+k*(w+2*rim+gap);
            const std::string &name=k?p.on_label:p.off_label;
            gdl::ui_layout::text(list,"help",std::string("preview_label")+char('0'+k),ImVec2(x,y0),name,ui::Font::Semibold,ui::size::kDetail,k?c.accent:c.secondary,float(w));
            const ImVec2 a(x+rim,std::round(y0+label+std::round(4*s))+rim),b(a.x+w,a.y+h);
            list->AddRect(a-ImVec2(rim*2,rim*2),b+ImVec2(rim*2,rim*2),IM_COL32(0,0,0,220),0,rim*2);
            list->AddRect(a-ImVec2(rim,rim),b+ImVec2(rim,rim),IM_COL32(150,142,160,255),0,rim);
            if(have_image)list->AddImage(pictures.texture->GetTexRef(),a,b,ImVec2(k*w/tw,0),ImVec2((k+1)*w/tw,h/th));
            else list->AddRectFilled(a,b,IM_COL32(14,12,18,220));
            gdl::ui_layout::item("help",std::string("preview_image")+char('0'+k),ImRect(a,b),float(w),float(w));
        }
        return total+std::round(16*s);
    }

    std::string squad_shortcut(bool send,unsigned humans)const{
        using Device=ui_layout::Device;
        const auto device=prompt_device();
        const auto &keys=send?squad_bindings.send_keys:squad_bindings.keys;
        const auto &codes=send?RallyBindings::send_codes:RallyBindings::codes;
        const auto &triggers=send?squad_bindings.send_triggers:squad_bindings.triggers;
        const char *prefix="P";
        unsigned pads=0;
        std::string result;
        for(unsigned p=0;p<4;++p)if(humans&(1u<<p)){
            const unsigned c=squad_controls[p];
            if(c>=4)continue;
            if(triggers[c]&&transaction.draft().gamepad_devices[c]!="none"&&(device!=Device::Keyboard||!keys[c])){
                pads|=1u<<p;
            }else if(keys[c]){
                if(!result.empty())result+=", ";
                result+=SDL_GetScancodeName(codes[c]);
                if(humans!=(1u<<p))result+=std::string(" (")+prefix+std::to_string(p+1)+")";
            }
        }
        if(pads){
            if(!result.empty())result+=", ";
            result+=device==Device::PlayStation?(send?"R2":"L2"):device==Device::Nintendo?(send?"ZR":"ZL"):
                    device==Device::Xbox?(send?"RT":"LT"):(send?"Right trigger":"Left trigger");
            if(pads!=humans){
                result+=" (";
                for(unsigned p=0;p<4;++p)if(pads&(1u<<p)){
                    if(result.back()!='(')result+=", ";
                    result+=prefix+std::to_string(p+1);
                }
                result+=")";
            }
        }
        return result;
    }

    void help_strip(ImDrawList *list,const ImRect &band,float s){
        auto &r=rows();const auto &c=ui::palette();
        ImGuiContext &g=*GImGui;
        hairline(list,band.Min.x,band.Max.x,band.Min.y+std::round(4*s));
        const bool use_focus=r.have_focus&&(g.NavCursorVisible||ImGui::GetActiveID()!=0);
        const RowInfo *info=use_focus?&r.focus:r.have_hover?&r.hover:nullptr;
        std::string status;ImU32 status_color=c.secondary;
        if(!transaction.error().empty()){status=transaction.error();status_color=c.danger;}
        else if(!error.empty()){status=error;status_color=c.danger;}
        else if(!feedback.empty()&&ImGui::GetTime()-feedback_time<6.0)status=feedback;
        else if(!transaction.notice().empty()){status=transaction.notice();status_color=c.success;}
        else if(transaction.changed()){status="Unsaved changes";status_color=c.accent;}
        std::string detail,cost;
        if(info&&!info->key.empty()&&info->usable){
            const std::string t=info->timing;
            if(t=="preview")detail=can_preview()?"Previewed live on the paused game":"On save";
            else if(t=="play")detail="Visible in gameplay";
            else if(t=="restart")detail="Applies at next start";
            else if(t=="confirm")detail="Asks to keep or revert";
            else if(t=="apply")detail="On save";
            if(info->cost!=GpuCost::None)cost=std::string("GPU cost: ")+gpu_cost_name(info->cost);
        }
        std::string picture_note;
        const float pictures_w=info&&info->usable?preview_images(list,band,s,info->key,picture_note):0.0f;
        if(!picture_note.empty())cost=picture_note;   // the cost chip is also on the row label
        const float top=band.Min.y+std::round(12*s),right_w=std::round((band.GetWidth()-pictures_w)*0.30f);
        float left_w=band.GetWidth()-pictures_w-right_w-std::round(16*s);
        std::string body=info?(info->text.empty()?info->label:info->text):
            sections().empty()?"Select an option to see what it does.":
            gdl::ui_layout::gamepad_last()?"LB and RB switch tabs. LT and RT switch categories.":
            "Choose a section above or press [ and ]. Q and E switch categories.";

        if(r.companion_hint)body=r.companion_hint;
        if(class_seat>=0)body="Browse heroes, alter egos and secrets with the page buttons.";
        // Gamepad navigation always has a focused row. Finish can give its two lines to the commands.
        std::vector<std::string> lines;
        // Companion orders are offline only: a party's menus never show the LT/RT squad commands.
        const unsigned humans=squad_humans&&!gdl::pc_menu_multiplayer()?companion_party().reserved&15u:0u;
        if(humans&&humans!=15u&&!info&&!r.companion_hint&&class_seat<0){
            const auto send=squad_shortcut(true,humans),regroup=squad_shortcut(false,humans);
            if(status.empty())left_w=band.GetWidth();
            const auto command=[&](const std::string &binding,const char *action,const char *compact,const char *blocked){
                if(binding.empty()){lines.emplace_back(blocked);return;}
                const std::string full=binding+"   "+action;
                lines.push_back(ui::text_size(full.c_str(),ui::Font::Regular,ui::size::kDetail+0.5f).x<=left_w?
                    full:binding+"  "+compact);
            };
            command(send,"Target an enemy or send allies where you aim.","Target or send ahead.",
                    "Free the right trigger in Controls to send allies.");
            command(regroup,"Regroup for help.","Regroup.",
                    "Free the left trigger in Controls to regroup.");
        }else lines=two_lines(body,left_w,ui::Font::Regular,ui::size::kDetail+0.5f);
        float y=top;
        for(size_t i=0;i<lines.size();++i){
            const ImVec2 e=gdl::ui_layout::text(list,"help","help"+std::to_string(i),ImVec2(band.Min.x,y),lines[i],ui::Font::Regular,ui::size::kDetail+0.5f,info||squad_humans?c.text:c.tertiary,left_w);
            y+=e.y+std::round(3*s);
        }
        const float rx=band.Max.x-pictures_w-right_w;
        float ry=top;
        auto right_text=[&](const std::string &id,const std::string &value,ImU32 color,ui::Font font){
            const ImVec2 full=ui::text_size(value.c_str(),font,ui::size::kDetail+0.5f);
            const float w=std::min(full.x,right_w);
            const ImVec2 e=gdl::ui_layout::text(list,"help",id,ImVec2(rx+right_w-w,ry),value,font,ui::size::kDetail+0.5f,color,right_w);
            ry+=e.y+std::round(3*s);
        };
        // Two lines at most: the status (or else when the option takes effect), then its default when it differs
        // (or else its GPU cost, or else when it takes effect).
        const bool show_default=!squad_humans&&info&&!info->key.empty()&&info->usable&&info->non_default&&picture_note.empty();
        if(!status.empty())right_text("status",status,status_color,ui::Font::Semibold);
        else if(!detail.empty())right_text("detail",detail,c.tertiary,ui::Font::Regular);
        if(show_default)right_text("default","Default: "+info->default_value,c.tertiary,ui::Font::Regular);
        else if(!cost.empty())right_text("cost",cost,c.tertiary,ui::Font::Regular);
        else if(!status.empty()&&!detail.empty())right_text("detail",detail,c.tertiary,ui::Font::Regular);
    }

    void footer(ImDrawList *list,const ImRect &band,float s){
        const auto d=prompt_device();
        const bool changed=class_seat<0&&transaction.changed();
        enum Act{ASelect,ABack,APage,ASection,AApply,ARevert,ADefault,ACompare,ARevertTab};
        std::vector<gdl::ui_layout::Prompt> items;std::vector<Act> acts;
        items.push_back({theme::Prompt::Confirm,-1,"Enter",nullptr,"Select"});acts.push_back(ASelect);
        items.push_back({theme::Prompt::Back,-1,"Esc",nullptr,class_seat<0&&!squad_humans&&host.close_label=="Resume game"?"Resume":"Back"});acts.push_back(ABack);
        if(class_seat>=0){
            items.push_back({theme::Prompt::PagePrev,int(theme::Prompt::PageNext),"[","]","Roster"});acts.push_back(ASection);
        }
        if(class_seat<0&&!coop_only){
            items.push_back({theme::Prompt::Before,int(theme::Prompt::After),"Q","E","Category"});acts.push_back(APage);
            if(!sections().empty()){items.push_back({theme::Prompt::PagePrev,int(theme::Prompt::PageNext),"[","]","Tab"});acts.push_back(ASection);}
        }
        if(changed){
            // options extras: Revert tab (this tab's changes), and Revert all when other tabs have changes too
            const bool here=!squad_humans&&tab_changed(page);
            items.push_back({theme::Prompt::Alternate,-1,"Ctrl+S",nullptr,squad_humans?"Save & back":"Apply & Save"});acts.push_back(AApply);
            items.push_back({theme::Prompt::Select,-1,"Ctrl+Z",nullptr,squad_humans?"Undo changes":here?"Revert tab":"Revert all"});acts.push_back(here?ARevertTab:ARevert);
            if(here&&changes_elsewhere()){items.push_back({theme::Prompt::Start,-1,"Ctrl+Shift+Z",nullptr,"Revert all"});acts.push_back(ARevert);}
        }
        // Hold to compare the paused game with the saved settings (Before) and with the changes (After).
        if(can_preview()&&(page==TEnhancements||previewed)&&d==gdl::ui_layout::Device::Keyboard){items.push_back({theme::Prompt::Before,int(theme::Prompt::After),"C","V","Before / After"});acts.push_back(ACompare);}
        if(class_seat<0&&last_focus_valid&&last_focus.non_default&&last_focus.usable&&!last_focus.key.empty()){
            items.push_back({theme::Prompt::Extra,-1,"Del",nullptr,last_focus.key.rfind("companion_p",0)==0?"Remove":"Default"});
            acts.push_back(ADefault);
        }
        const float ph=std::round(24*s);
        std::vector<ImRect> rects;
        const float used=gdl::ui_layout::prompts(list,ImVec2(band.Min.x,band.Min.y+std::round((band.GetHeight()-ph)*0.5f)),ph,band.GetWidth(),items,d,false,&rects);
        peek_prompt_valid=false;
        for(size_t i=0;i<rects.size();++i)if(acts[i]==ACompare){peek_prompt=rects[i];peek_prompt_valid=true;}
        // After Apply: what waits for the next start, at the right end of the footer.
        if(!restart_note.empty()){
            const float gap=std::round(24*s),room=band.GetWidth()-used-gap;
            const ImVec2 e=ui::text_size(restart_note.c_str(),ui::Font::Regular,ui::size::kDetail+0.5f);
            if(room>std::round(80*s)){
                const float w=std::min(e.x,room);
                gdl::ui_layout::text(list,"footer","note:restart",ImVec2(band.Max.x-w,std::round(band.Min.y+(band.GetHeight()-e.y)*0.5f)),restart_note,ui::Font::Regular,ui::size::kDetail+0.5f,ui::palette().accent,room);
            }
        }
        hairline(list,band.Min.x,band.Max.x,band.Min.y);
        if(class_seat>=0||transaction.requires_revert()||binding_dialog!=BindingDialog::None)return;
        const int clicked=gdl::ui_layout::prompt_clicks(rects);
        if(clicked<0)return;
        switch(acts[size_t(clicked)]){
        case ABack:request_back=true;break;
        case APage:step_page(ImGui::GetIO().MousePos.x>(rects[size_t(clicked)].Min.x+rects[size_t(clicked)].Max.x)*0.5f?1:-1);break;
        case ASection:step_section(ImGui::GetIO().MousePos.x>(rects[size_t(clicked)].Min.x+rects[size_t(clicked)].Max.x)*0.5f?1:-1);break;
        case AApply:feedback.clear();error.clear();apply_and_save();break;
        case ARevert:revert_all();break;
        case ARevertTab:revert_tab();break;
        case ADefault:reset_focused();break;
        default:break;
        }
    }

    void revert_all(){transaction.cancel();transaction.clear_message();rt_for_fog=false;set_feedback("Changes reverted");error.clear();}
    void reset_focused(){
        if(last_focus_valid&&!last_focus.key.empty()&&last_focus.usable&&last_focus.non_default){
            row_reset(transaction.draft(),last_focus.key,last_focus.player);
            set_feedback(last_focus.label+(last_focus.key.rfind("companion_p",0)==0?" companion removed":" reset to default"));transaction.clear_message();
        }
    }
    double feedback_time=-10;
    void set_feedback(std::string text){feedback=std::move(text);feedback_time=ImGui::GetTime();}

    void leave_dialog(){
        if(open_leave_popup){ImGui::OpenPopup("Unsaved changes##gdl");open_leave_popup=false;}
        const auto screen=ImGui::GetIO().DisplaySize;
        ImGui::SetNextWindowPos(ImVec2(screen.x*0.5f,screen.y*0.5f),ImGuiCond_Always,ImVec2(0.5f,0.5f));
        ImGui::SetNextWindowSize(ImVec2(std::min(ui::px(420),screen.x-ui::px(24)),0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(ui::px(22),ui::px(20)));
        if(ImGui::BeginPopupModal("Unsaved changes##gdl",nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoMove)){
            ImGuiWindow *w=ImGui::GetCurrentWindow();
            gdl::ui_layout::region("modal",ImRect(w->Pos,w->Pos+w->Size));
            ui::text(squad_humans?"Save your companions?":"Keep your changes?",ui::Font::Semibold,ui::size::kLead,ui::palette().text);ui::gap(14);
            const float bw=available_width();
            if(ui::button(squad_humans?"Save & back":"Apply and leave",ui::Kind::Primary,bw)){
                const auto result=apply_and_save();
                ImGui::CloseCurrentPopup();
                leave_on_confirm=result==SettingsTransaction::Result::Confirm;
                if(result==SettingsTransaction::Result::Saved||result==SettingsTransaction::Result::Unchanged)close_after=true;
            }
            ImGui::SetItemDefaultFocus();ui::gap(8);
            if(ui::button("Discard and leave",ui::Kind::Secondary,bw)){ImGui::CloseCurrentPopup();close_after=true;}
            ui::gap(8);
            if(ui::button("Keep editing",ui::Kind::Ghost,bw)||ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight,false)||ImGui::IsKeyPressed(ImGuiKey_Escape,false))ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();
    }

    void back(){
        if(transaction.changed()){open_leave_popup=true;return;}
        close();
    }

    int walk_frame=0,walk_steps=0,walk_tab_start=-1;std::string walk_last;int walk_same=0;
    int walk_button=-1;bool walk_done=false;
    void walk(){
        static const bool on=[]{const char *v=std::getenv("GDL_UI_NAV_WALK");return v&&*v=='1';}();
        if(!on)return;
        static SDL_Joystick *pad=[]{
            SDL_VirtualJoystickDesc desc{};SDL_INIT_INTERFACE(&desc);
            desc.type=SDL_JOYSTICK_TYPE_GAMEPAD;desc.vendor_id=0x045e;desc.product_id=0x028e;
            desc.naxes=SDL_GAMEPAD_AXIS_COUNT;desc.nbuttons=SDL_GAMEPAD_BUTTON_COUNT;
            desc.axis_mask=(1u<<SDL_GAMEPAD_AXIS_COUNT)-1;desc.button_mask=(1u<<SDL_GAMEPAD_BUTTON_COUNT)-1;
            desc.name="GDL menu walk controller";
            const SDL_JoystickID id=SDL_AttachVirtualJoystick(&desc);
            SDL_Joystick *j=id?SDL_OpenJoystick(id):nullptr;
            std::cout<<"Nav walk: virtual controller "<<(j?"attached":"FAILED")<<std::endl;
            return j;
        }();
        if(!pad)return;
        ++walk_frame;if(walk_frame<8)return;
        if(walk_tab_start<0)walk_tab_start=page;
        const int phase=walk_frame%3;
        const std::string now=rows().have_focus?rows().focus.label:std::string();
        if(phase==0){
            if(now==walk_last)++walk_same;else{walk_same=0;walk_last=now;}
            if(walk_same>=4||walk_steps>200){
                walk_same=0;walk_steps=0;walk_last.clear();
            if(current_group()+1<int(sections().size())){step_section(1);return;}
                if((page+1)%tab_count==walk_tab_start){if(!walk_done){walk_done=true;std::cout<<"Nav walk: done"<<std::endl;}return;}
                SDL_SetJoystickVirtualButton(pad,SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,true);walk_button=SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER;
                return;
            }
            ++walk_steps;SDL_SetJoystickVirtualButton(pad,SDL_GAMEPAD_BUTTON_DPAD_DOWN,true);walk_button=SDL_GAMEPAD_BUTTON_DPAD_DOWN;
        }else if(phase==1&&walk_button>=0){SDL_SetJoystickVirtualButton(pad,walk_button,false);walk_button=-1;}
    }

    ImRect peek_prompt;bool peek_prompt_valid=false;
    void read_peek(){
        peek=Peek::None;
        if(const char *forced=test_env("GDL_MENU_TEST_PEEK");forced&&can_preview()){peek=std::string(forced)=="before"?Peek::Before:Peek::After;return;}
        if(!can_preview()||busy_last||transaction.requires_revert()||binding_dialog!=BindingDialog::None||
           ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel))return;
        const auto &io=ImGui::GetIO();
        const bool keys=!io.WantTextInput&&!io.KeyCtrl&&!io.KeyAlt;
        if(keys&&ImGui::IsKeyDown(ImGuiKey_C))peek=Peek::Before;
        else if(keys&&ImGui::IsKeyDown(ImGuiKey_V))peek=Peek::After;
        else if(peek_prompt_valid&&ImGui::IsMouseDown(ImGuiMouseButton_Left)&&peek_prompt.Contains(io.MousePos)&&peek_prompt.Contains(io.MouseClickedPos[0]))
            peek=io.MousePos.x<(peek_prompt.Min.x+peek_prompt.Max.x)*0.5f?Peek::Before:Peek::After;
    }
    // The plaque shown at the top while Before / After is held.
    void peek_banner(const gdl::ui_layout::Frame &f,float s){
        ImDrawList *fg=ImGui::GetForegroundDrawList();
        const auto &c=ui::palette();
        const char *title=peek==Peek::Before?"Before":"After";
        const bool same=pc_menu_preview_settings(transaction.saved(),transaction.draft())==transaction.saved();
        const std::string sub=same?std::string("No changes to compare yet"):peek==Peek::Before?std::string("The saved settings"):std::string("Your changes");
        const auto device=prompt_device();
        const char *other=device==gdl::ui_layout::Device::Keyboard?(peek==Peek::Before?"V":"C"):
            device==gdl::ui_layout::Device::PlayStation?(peek==Peek::Before?"R2":"L2"):device==gdl::ui_layout::Device::Nintendo?(peek==Peek::Before?"ZR":"ZL"):(peek==Peek::Before?"RT":"LT");
        const std::string hint=std::string("Hold ")+other+(peek==Peek::Before?" for After":" for Before")+", release to return to the options";
        const float title_px=std::round(30*s),pad=std::round(22*s),gap=std::round(4*s);
        const ImVec2 te=theme::title_font()->CalcTextSizeA(title_px,FLT_MAX,0,title);
        const ImVec2 se=ui::text_size(sub.c_str(),ui::Font::Semibold,ui::size::kBody),he=ui::text_size(hint.c_str(),ui::Font::Regular,ui::size::kDetail);
        const float w=std::max({te.x,se.x,he.x})+pad*2,h=te.y+se.y+he.y+gap*2+pad*1.2f;
        const ImVec2 a(std::round(f.display.x*0.5f-w*0.5f),f.safe.Min.y),b(a.x+w,a.y+h);
        theme::stone_panel(fg,a,b,6*s,true,0.92f);
        theme::frame(fg,a,b);
        float y=a.y+pad*0.6f;
        gdl::ui_layout::title(fg,"modal","peek:title",ImVec2(std::round(f.display.x*0.5f-te.x*0.5f),y),title,title_px,c.accent);
        y+=te.y+gap;
        gdl::ui_layout::text(fg,"modal","peek:sub",ImVec2(std::round(f.display.x*0.5f-se.x*0.5f),y),sub,ui::Font::Semibold,ui::size::kBody,c.text);
        y+=se.y+gap;
        gdl::ui_layout::text(fg,"modal","peek:hint",ImVec2(std::round(f.display.x*0.5f-he.x*0.5f),y),hint,ui::Font::Regular,ui::size::kDetail,c.secondary);
    }
    void draw(){
        if(!opened)return;
        transaction.tick();
        const auto display=ImGui::GetIO().DisplaySize;
        if(display.x<=0||display.y<=0)return;
        ImGuiContext &g=*GImGui;
        theme::ensure_loaded(host_info().disk_image);
        theme::apply();
        if(high_contrast())ui::set_palette(&contrast_palette());   // options extras: high-contrast menu text
        const float scale=transaction.draft().ui_scale;
        const float base=gdl::ui_layout::menu_scale_for(display,scale);
        const float s=squad_humans?std::min(std::max(base,1.35f*gdl::ui_layout::scale_for(display,scale)),
            (display.y-2*std::max(12.0f,display.y*0.045f))/kSquadUnits):base;
        ui::set_dark(true);ui::apply_style(s);ui::begin_frame(ImGui::GetIO().DeltaTime);
        g_tab=page;
        if(draw_gallery(s))return;
        walk();
        auto &r=rows();
        r.draft=&transaction.draft();r.saved=&transaction.saved();r.player=player;r.keys.clear();
        r.focus_top=r.next_top;r.focus_window=r.next_window;r.focus_bottom=r.have_focus&&(g.NavCursorVisible||ImGui::GetActiveID()!=0)?r.next_bottom:-1.0f;
        r.have_focus=r.have_hover=false;r.next_bottom=-1;r.companion_hint=nullptr;
        r.saw_first_row=false;r.seen_nav_id=0;
        r.scroll_override=std::getenv("GDL_MENU_SCROLL")!=nullptr;
        r.nav_moved_y=ImGui::IsKeyPressed(ImGuiKey_UpArrow)||ImGui::IsKeyPressed(ImGuiKey_DownArrow)||
            ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp)||ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown)||
            ImGui::IsKeyPressed(ImGuiKey_GamepadLStickUp)||ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown);

        if(!busy_last&&!transaction.requires_revert()&&binding_dialog==BindingDialog::None){
            auto &io=ImGui::GetIO();
            int direction=int(ImGui::IsKeyPressed(ImGuiKey_GamepadR2,false))-int(ImGui::IsKeyPressed(ImGuiKey_GamepadL2,false));
            if(!io.WantTextInput&&!io.KeyCtrl)direction+=int(ImGui::IsKeyPressed(ImGuiKey_E,false))-int(ImGui::IsKeyPressed(ImGuiKey_Q,false));
            if(io.KeyCtrl&&ImGui::IsKeyPressed(ImGuiKey_Tab,false))direction+=io.KeyShift?-1:1;
            if(direction)step_page(direction>0?1:-1);
            else if(!io.WantTextInput){
                const bool next=ImGui::IsKeyPressed(ImGuiKey_RightBracket,false)||ImGui::IsKeyPressed(ImGuiKey_GamepadR1,false);
                const bool prev=ImGui::IsKeyPressed(ImGuiKey_LeftBracket,false)||ImGui::IsKeyPressed(ImGuiKey_GamepadL1,false);
                const int step=int(next)-int(prev);
                if(step&&!io.KeyCtrl&&!io.KeyAlt)step_section(step);
            }
            const bool reset=ImGui::IsKeyPressed(ImGuiKey_GamepadFaceUp,false)||(!io.WantTextInput&&ImGui::IsKeyPressed(ImGuiKey_Delete,false));
            if(reset)reset_focused();
            // options extras: View / Ctrl+Z revert this tab (or all when it has none), Start (Menu) / Ctrl+Shift+Z revert all
            const bool every=ImGui::IsKeyPressed(ImGuiKey_GamepadStart,false)||(io.KeyCtrl&&io.KeyShift&&!io.WantTextInput&&ImGui::IsKeyPressed(ImGuiKey_Z,false));
            const bool revert=!every&&(ImGui::IsKeyPressed(ImGuiKey_GamepadBack,false)||(io.KeyCtrl&&!io.WantTextInput&&ImGui::IsKeyPressed(ImGuiKey_Z,false)));
            if((every||(squad_humans&&revert))&&transaction.changed())revert_all();
            else if(revert&&transaction.changed())revert_smart();
            const bool apply=ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft,false)||(io.KeyCtrl&&ImGui::IsKeyPressed(ImGuiKey_S,false));
            if(apply&&transaction.changed()){feedback.clear();error.clear();apply_and_save();}
            if(ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight,false))request_back=true;
        }
        if(request_back){request_back=false;if(!ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel))back();if(!opened)return;}
        load_test_scene();
        read_peek();
        gdl::ui_layout::begin((std::string("options:")+(squad_humans?"Companions":coop_only?"Local Co-op":tab_names[page])).c_str(),display);
        const auto f=gdl::ui_layout::make_frame(display,s,42,46,preview_band()?136.0f:48.0f);
        const float column_width=squad_humans?706.f:1120.f;
        const ImRect col_header=gdl::ui_layout::column(f.header,column_width,s),col_body=gdl::ui_layout::column(f.body,column_width,s);
        const ImRect col_help=gdl::ui_layout::column(f.help,column_width,s),col_footer=gdl::ui_layout::column(f.footer,column_width,s);
        ImRect col_list(col_body.Min,ImVec2(col_body.Max.x,std::max(col_body.Min.y+1.0f,col_body.Max.y-std::round(14*s))));   // never negative: ImGui reads a negative child size as "the rest"
        gdl::ui_layout::region("header",col_header);gdl::ui_layout::region("body",col_body);
        gdl::ui_layout::region("help",col_help);gdl::ui_layout::region("footer",col_footer);
        // In a game session the game stays visible so applied changes are seen at once: only a light dim instead of the
        // opaque backdrop, and a see-through shell as wide as the column (the scene shows at both sides and, darkened,
        // through it). stone_panel stacks two fills, so 0.45 is about 70 % cover behind the text: still readable on the
        // brightest realms; high contrast keeps it nearly solid.
        const bool game_behind=scene_behind();
        draw_test_scene(ImGui::GetBackgroundDrawList(),display);
        if(squad_humans || coop_only){
            auto* bg=ImGui::GetBackgroundDrawList();
            theme::companion_art(bg,{0,0},display);
            theme::atmosphere(bg,display,ImGui::GetTime());
        } else if(peek==Peek::None)gdl::ui_layout::backdrop(ImGui::GetBackgroundDrawList(),display,game_behind?(high_contrast()?150:40):255);
        ImGui::SetNextWindowPos(ImVec2(0,0));ImGui::SetNextWindowSize(display);
        if(request_focus&&open_frames==0)ImGui::SetNextWindowFocus();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
        ImGui::Begin("PC settings##gdl-root",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoBackground|ImGuiWindowFlags_NoScrollbar);
        ImGuiWindow *root=ImGui::GetCurrentWindow();
        // X / Square applies settings. Reserve it for the next input frame
        // so ImGui's window switcher cannot clear row focus on release.
        ImGui::SetKeyOwner(ImGuiKey_GamepadFaceLeft,root->ID);
        const float shell_inset=std::round(10*s);
        ImRect area=f.safe;
        if(game_behind||squad_humans){
            const float side=std::round(24*s);
            area=ImRect(ImVec2(std::max(f.safe.Min.x,col_body.Min.x-side),f.safe.Min.y),ImVec2(std::min(f.safe.Max.x,col_body.Max.x+side),f.safe.Max.y));
        }
        const ImRect shell(area.Min-ImVec2(shell_inset,shell_inset),area.Max+ImVec2(shell_inset,shell_inset));
        if((squad_humans||coop_only)&&!high_contrast())theme::companion_panel(root->DrawList,shell.Min,shell.Max,s);
        else theme::stone_panel(root->DrawList,shell.Min,shell.Max,6*s,true,game_behind?(high_contrast()?0.9f:0.45f):1.0f);
        theme::frame(root->DrawList,shell.Min,shell.Max);
        ImGui::BeginDisabled(transaction.requires_revert()||binding_dialog!=BindingDialog::None);
        header(root->DrawList,col_header,s);
        section_bar(col_list,s);
        const bool entering=page!=shown_page||current_group()!=shown_group||focus_content;
        shown_page=page;shown_group=current_group();
        if(entering){
            ImGui::SetNextWindowScroll(ImVec2(0,0));
            r.focus_bottom=-1;
            r.last_nav_id=0;
        }

        const float inset=std::round(12*s);
        const bool show_scrollbar=display.x>=640.0f;
        ImGui::SetCursorScreenPos(col_list.Min);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(inset,std::round(6*s)));
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize,std::max(4.0f,std::round(6*s)));
        ImGui::PushStyleColor(ImGuiCol_ChildBg,IM_COL32(0,0,0,0));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarBg,IM_COL32(0,0,0,0));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab,ui::fade(ui::palette().secondary,0.45f));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered,ui::fade(ui::palette().accent,0.75f));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive,ui::palette().accent);
        ImGui::BeginChild("##page-content",col_list.GetSize(),ImGuiChildFlags_AlwaysUseWindowPadding,
            show_scrollbar?ImGuiWindowFlags_None:ImGuiWindowFlags_NoScrollbar);
        content_window=ImGui::GetCurrentWindow();
        if(entering||(request_focus&&open_frames<=1)){ImGui::SetWindowFocus();focus_content=true;}
        if(static const char *const scroll=std::getenv("GDL_MENU_SCROLL");scroll)ImGui::SetScrollY(ui::px(float(std::atof(scroll))));
        r.focus_first=focus_content;
        focus_content=false;
        if(auto &draft=transaction.draft();!squad_humans&&draft.preset!="custom"&&!preset_matches(draft,draft.preset))draft.preset="custom";
        g_tab=page;
        if(squad_humans)companion_rows();
        else if(coop_only)coop_page();
        else switch(page){
            case TEnhancements:enhancements_page();break;
            case TAudio:audio_page();break;
            case TControls:controls_page();break;
            case TCheats:cheats_page();break;
            default:general_page();break;
        }
        if(!coop_only)tab_tools_rows();        // options extras: Restore defaults for this tab
        if(!squad_humans)ui::gap(18);
        const float scroll_y=ImGui::GetScrollY(),scroll_max=ImGui::GetScrollMaxY();
        const ImVec2 page_min=content_window->Pos,page_max=content_window->Pos+content_window->Size;
        ImGui::EndChild();
        if(r.seen_nav_id)r.last_nav_id=r.seen_nav_id;
        ImGui::PopStyleColor(5);ImGui::PopStyleVar(2);

        {
            ImDrawList *cue=root->DrawList;const ImU32 shade=IM_COL32(8,5,10,230),clear=IM_COL32(8,5,10,0);const float band=std::round(26*s);
            if(scroll_max-scroll_y>1.0f){
                cue->AddRectFilledMultiColor(ImVec2(page_min.x,page_max.y-band),page_max,clear,clear,shade,shade);
                const float mid=(page_min.x+page_max.x)*0.5f,w=std::round(7*s),y=page_max.y-std::round(8*s);
                cue->AddTriangleFilled(ImVec2(mid-w,y-w*0.6f),ImVec2(mid+w,y-w*0.6f),ImVec2(mid,y+w*0.4f),ui::fade(ui::palette().accent,0.8f));
            }
            if(scroll_y>1.0f)cue->AddRectFilledMultiColor(page_min,ImVec2(page_max.x,page_min.y+band),shade,shade,clear,clear);
        }
        help_strip(root->DrawList,col_help,s);
        ImGui::EndDisabled();
        footer(root->DrawList,col_footer,s);
        binding_popup();confirmation_popup();leave_dialog();profile_popup();quality_tick();
        if(close_after){close_after=false;close();}

        busy_last=ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel)||ImGui::GetActiveID()!=0||ImGui::GetIO().WantTextInput;
        last_focus=r.focus;last_focus_valid=r.have_focus&&g.NavCursorVisible;
        if(!last_focus_valid&&r.have_hover){last_focus=r.hover;last_focus_valid=true;}
        if(opened)update_preview();
        if(peek!=Peek::None){
            // Held compare: the menu is still laid out (focus and scroll stay where they are) but drawn fully transparent.
            for(ImDrawList *list:{root->DrawList,content_window?content_window->DrawList:nullptr})
                if(list)for(int i=0;i<list->VtxBuffer.Size;++i)list->VtxBuffer[i].col&=~IM_COL32_A_MASK;
            peek_banner(f,s);
        }
        ImGui::End();ImGui::PopStyleVar();
        gdl::ui_layout::end();
        if(++open_frames>=2)request_focus=false;
    }


    bool draw_gallery(float s){
        static const std::string which=[]{const char *v=std::getenv("GDL_UI_GALLERY");return std::string(v?v:"");}();
        if(which.empty()||which.rfind("options",0)==0)return false;
        static FrontEnd front;
        static bool shown=false;
        if(which=="title"||which=="pause"||which=="pause_confirm"){
            if(!shown){shown=true;if(which=="title"){front.show_title();front.set_game_ready(true);}else front.show_pause(0,true);}
            if(which=="pause_confirm"&&!front.confirming()){SDL_Event e{};e.type=SDL_EVENT_KEY_DOWN;e.key.scancode=SDL_SCANCODE_UP;front.process_event(e);front.process_event(e);
                e.key.scancode=SDL_SCANCODE_RETURN;front.process_event(e);}
            ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0,0),ImGui::GetIO().DisplaySize,IM_COL32(40,34,30,255));
            front.draw(transaction.draft().ui_scale);
            gallery_walk_front(front);
            return true;
        }
        if(gallery_hook()&&gallery_hook()(which,transaction.draft().ui_scale))return true;
        (void)s;return false;
    }

    void gallery_walk_front(FrontEnd &front){
        static const bool on=[]{const char *v=std::getenv("GDL_UI_NAV_WALK");return v&&*v=='1';}();
        if(!on)return;
        static int frame=0;static int moves=0;
        if(++frame<4||(frame&1)||moves>=8)return;
        nav_log('V',front.selected_label());
        SDL_Event e{};e.type=SDL_EVENT_GAMEPAD_BUTTON_DOWN;e.gbutton.button=SDL_GAMEPAD_BUTTON_DPAD_DOWN;front.process_event(e);++moves;
    }

#include "pc_menu_extras.inc"
    ~Impl(){
        if(test_scene){
            if(ImGui::GetCurrentContext())ImGui::UnregisterUserTexture(test_scene);
            IM_DELETE(test_scene);
            test_scene=nullptr;
        }
    }
};

PcMenu::PcMenu(const PcSettings &initial,PcMenuCallbacks callbacks):impl(std::make_unique<Impl>(initial,std::move(callbacks))){}
PcMenu::~PcMenu()=default;
void PcMenu::open(){
    if(impl->opened)return;
    impl->transaction.cancel();impl->transaction.clear_message();impl->feedback.clear();impl->error.clear();impl->opened=true;impl->request_focus=true;
    impl->previewed.reset();impl->highlight.reset();impl->peek=Impl::Peek::None;impl->restart_note.clear();impl->perf_at=-10;
    impl->coop_only=std::getenv("GDL_MENU_COOP")!=nullptr;   // diagnostic: the Local Co-op page alone
    impl->squad_humans=0;impl->saved_squad=false;impl->class_seat=-1;
    impl->shown_page=-1;impl->open_frames=0;impl->open_on_page=false;impl->busy_last=false;impl->last_focus_valid=false;
    impl->open_leave_popup=impl->request_back=impl->close_after=impl->leave_on_confirm=false;   // a close from the host must not leave a stale request for the next open
    menu_theme::ensure_loaded(host_info().disk_image);
    if(const char *prompts=std::getenv("GDL_MENU_PROMPTS")){
        const std::string v=prompts;impl->gamepad_last=v!="keyboard";
        impl->pad_style=v=="playstation"?menu_theme::Pad::PlayStation:v=="nintendo"?menu_theme::Pad::Nintendo:menu_theme::Pad::Xbox;
    }
    if(const char *focus=std::getenv("GDL_MENU_FOCUS");focus&&std::string(focus)=="page")impl->focus_content=impl->open_on_page=true;
    if(const char *start=std::getenv("GDL_MENU_PAGE")){const int number=std::atoi(start);if(number>=0&&number<page_count)impl->select_legacy(unsigned(number));}
    if(const char *tab=std::getenv("GDL_MENU_TAB")){const int number=std::atoi(tab);if(number>=0&&number<tab_count)impl->page=number;}
    // Offscreen checks can visit every section, including Show more rows.
    if(const char *section=Impl::test_env("GDL_MENU_SECTION")){
        const int group=std::atoi(section);
        if(group>=0&&group<int(impl->sections().size()))impl->groups[impl->page]=group;
    }
    if(Impl::test_env("GDL_MENU_EXPAND")||Impl::test_env("GDL_MENU_HELP_KEY"))
        impl->lighting_details=impl->world_details=impl->effect_details=impl->vibration_details=true;
    impl->focus_content=true;
    // Diagnostics for headless pictures (with GDL_MENU_TEST_SCENE, see Impl): GDL_MENU_TEST_DRAFT_LEVEL=0..3 puts that
    // enhancement preset into the draft (unsaved changes, previewed); GDL_MENU_TEST_RESTART_NOTE=1 changes Skip start-up
    // screens and applies, so the footer shows what waits for the next start.
    if(const char *level=Impl::test_env("GDL_MENU_TEST_DRAFT_LEVEL")){
        apply_enhancement_level(impl->transaction.draft(),std::atoi(level));
        impl->transaction.draft().scene_source=true;
    }
    if(Impl::test_env("GDL_MENU_TEST_RESTART_NOTE")){
        impl->transaction.draft().skip_boot=!impl->transaction.draft().skip_boot;
        impl->apply_and_save();
    }
    if(const char *g=std::getenv("GDL_UI_GALLERY");g&&std::string(g)=="options_remap"){
        impl->page=TControls;impl->player=0;impl->edit_binding(4,true);impl->binding_dialog=Impl::BindingDialog::Waiting;
    }
}
void PcMenu::open_coop(){
    if(impl->opened)return;
    open();
    impl->coop_only=true;impl->focus_content=true;impl->page=0;   // the co-op settings belong to General (tab_changed, Revert)
}
void PcMenu::open_companions(unsigned human_slots,std::array<uint8_t,4> controls){
    if(impl->opened)return;
    open_coop();
    impl->squad_humans=human_slots;
    // The squad editor doesn't edit bindings. Resolve them once on entry,
    // accounting for players who changed slots on the hero select screen.
    impl->squad_bindings.resolve(impl->transaction.draft());
    impl->squad_controls=controls;
}
bool PcMenu::squad_saved()const{return impl->saved_squad;}
bool PcMenu::close(){return impl->close();}
bool PcMenu::is_open()const{return impl->opened;}
void PcMenu::set_player_devices(const std::array<std::string,4> &ids){
    impl->transaction.draft().gamepad_devices=ids;impl->feedback.clear();impl->error.clear();
    impl->apply_and_save();
    impl->set_feedback(impl->transaction.error().empty()?"Players assigned and saved":"");
}
namespace{std::atomic<int> g_prompt_style{-1};}
void set_prompt_style(const std::string &style){g_prompt_style.store(style=="xbox"?0:style=="playstation"?1:style=="nintendo"?2:-1);}
int prompt_style_override(){return g_prompt_style.load();}
bool PcMenu::capturing()const{return impl->binding_dialog==Impl::BindingDialog::Waiting;}
bool PcMenu::confirmation_pending()const{return impl->transaction.requires_revert();}
const PcSettings &PcMenu::saved_settings()const{return impl->transaction.saved();}
void PcMenu::adopt_settings(const PcSettings &settings){impl->transaction.adopt(settings);}
bool PcMenu::process_event(const SDL_Event &event){return impl->process_event(event);}
void PcMenu::tick(){if(impl->opened)impl->transaction.tick();}
void PcMenu::draw(){impl->draw();}
// ---- Options extras (agent options_extras, 2026-11-26)
void pc_menu_apply_enhancement_level(PcSettings &s,int level){apply_enhancement_level(s,level);}
void pc_menu_sync_companions(PcSettings &s,const std::string &key){sync_companions(s,key);}
bool pc_menu_copy_tab(PcSettings &to,const PcSettings &from,int tab){return copy_tab_fields(to,from,tab);}
bool pc_menu_reserved_key(const std::string &name){return name=="F1"||name=="Escape"||name=="F8"||name=="F10";}
std::string pc_menu_bind(PcSettings &s,unsigned player,unsigned action,bool gamepad,const std::string &value){
    auto &profiles=gamepad?s.gamepad_bindings:s.keys;
    auto &own=profiles.at(player);
    const std::string previous=own.at(action);
    std::string said="Binding updated";
    if(!value.empty()){
        for(unsigned a=0;a<own.size();++a)if(a!=action&&own[a]==value){own[a]=previous;said="Binding updated; the previous action was swapped";}
        auto &cabinet=gamepad?s.operator_pad:s.operator_keys;
        for(unsigned n=0;n<cabinet.size();++n)if(cabinet[n]==value){
            cabinet[n].clear();
            std::string label=operator_switch_bindings[n].label;label[0]=char(std::tolower(static_cast<unsigned char>(label[0])));
            said="Binding updated; the cabinet's "+label+" no longer uses it";
        }
        if(!gamepad)for(unsigned p=0;p<profiles.size();++p)for(unsigned a=0;a<profiles[p].size();++a)   // each player has their own controller
            if(p!=player&&profiles[p][a]==value)said="Binding updated; player "+std::to_string(p+1)+" also uses this key ("+actions[a]+")";
    }
    own[action]=value;
    return said;
}
bool pc_menu_tab_differs(const PcSettings &a,const PcSettings &b,int tab){
    PcSettings probe=a;
    return copy_tab_fields(probe,b,tab)&&probe!=a;
}
bool PcMenu::apply_and_save(const PcSettings &next,std::string &error){
    impl->transaction.draft()=next;
    const auto result=impl->apply_and_save();
    error=impl->transaction.error();
    return result==SettingsTransaction::Result::Saved||result==SettingsTransaction::Result::Unchanged||result==SettingsTransaction::Result::Confirm;
}
bool PcMenu::apply_and_save_for_test(const PcSettings &draft,std::string &error){
    impl->transaction.draft()=draft;
    auto result=impl->apply_and_save();
    if(result==SettingsTransaction::Result::Confirm)result=impl->transaction.confirm();
    error=impl->transaction.error();
    return result==SettingsTransaction::Result::Saved||result==SettingsTransaction::Result::Unchanged;
}
void PcMenu::select_page(unsigned page){
    if(page>=unsigned(page_count))throw std::out_of_range("unknown settings page");
    impl->select_legacy(page);
}
void set_ui_gallery_hook(std::function<bool(const std::string&,float)> hook){gallery_hook()=std::move(hook);}
int pc_menu_enhancement_level(const PcSettings &settings){return matching_enhancement_level(settings);}
void pc_menu_set_enhancement_level(PcSettings &settings,int level){apply_enhancement_level(settings,level);}
const char *pc_menu_apply_timing(const std::string &key){return apply_timing_of(key);}
PcSettings pc_menu_preview_settings(const PcSettings &saved,const PcSettings &draft){
    PcSettings out=saved;copy_preview_fields(out,draft);return out;
}
void PcMenu::set_close_label(const std::string &label){impl->host.close_label=label;}
void set_pc_menu_host_info(PcMenuHostInfo info){host_info()=std::move(info);}
std::vector<std::string> pc_menu_frame_rate_names(){
    std::vector<std::string> names;
    for(const unsigned cap:kRenderCaps)names.push_back(render_cap_name(cap));
    return names;
}
std::string pc_menu_platform_block(const char *key){
    if(!key||host_info().gpu_pipeline)return {};
    static const char *const works[]={"character_models","hd_movies","hd_hud_textures"};
    static const char *const needs[]={"widescreen","wide_gameplay","ambient_light","hdr","hdr_peak","hdr_paper_white","aa_mode","frame_generation",
        "low_latency","hud_style","minimal_hud","crt_preset","colour_assist","hud_opacity","splitscreen_2p_layout","splitscreen_hud_size","title_cinematic_camera","motion_blur"};
    const auto in=[&](const char *const *list,size_t n){for(size_t i=0;i<n;++i)if(std::strcmp(list[i],key)==0)return true;return false;};
    if(in(works,std::size(works)))return {};
    if(in(needs,std::size(needs))||graphics_option(key))return "it needs the Direct3D 12 renderer, which this version of the game does not have";
    return {};
}
const PcMenuHostInfo &pc_menu_host_info(){return host_info();}
void publish_operator_inputs(unsigned held){operator_inputs.store(held,std::memory_order_relaxed);}
bool pc_menu_ships_nvidia(const PcMenuHostInfo &info){
    return has_dll(info,"nvngx_dlss.dll")||has_dll(info,"nvngx_dlssg.dll")||has_dll(info,"sl.dlss.dll")||has_dll(info,"sl.reflex.dll");
}
namespace {
struct RayTracingState {std::mutex lock;bool reported=false,supported=true;std::string reason;};
RayTracingState &ray_tracing_state(){static RayTracingState state;return state;}
}
namespace {std::atomic<bool> multiplayer_session{false};}
void set_pc_menu_multiplayer(bool active){multiplayer_session.store(active,std::memory_order_relaxed);}
bool pc_menu_multiplayer(){return multiplayer_session.load(std::memory_order_relaxed);}
void set_pc_menu_ray_tracing(bool supported,const std::string &reason){
    auto &state=ray_tracing_state();std::lock_guard<std::mutex> hold(state.lock);
    state.reported=true;state.supported=supported;state.reason=supported?std::string():(reason.empty()?std::string("this graphics card cannot trace rays"):reason);
}
MenuTechniqueStatus pc_menu_ray_tracing_status(){
    auto &state=ray_tracing_state();std::lock_guard<std::mutex> hold(state.lock);
    if(!state.reported||state.supported)return {};
    return {false,state.reason};
}
MenuTechniqueStatus pc_menu_technique_status(const std::string &name,const PcMenuHostInfo &info){
    if(name=="ray_tracing")return pc_menu_ray_tracing_status();
    if(name=="off"||name.compare(0,4,"msaa")==0)return {};
    const char *missing=nullptr;
    if(name=="dlaa"||name.compare(0,5,"dlss_")==0) {
        if(name=="dlss_g"){
            if(!has_dll(info,"sl.interposer.dll")||!has_dll(info,"sl.common.dll")||!has_dll(info,"sl.dlss.dll")||
               !has_dll(info,"nvngx_dlss.dll")||!has_dll(info,"sl.dlss_g.dll")||!has_dll(info,"nvngx_dlssg.dll")||
               !has_dll(info,"sl.reflex.dll")||!has_dll(info,"sl.pcl.dll"))missing="the NVIDIA DLSS Frame Generation files are not in runtime_dlls";
        }
        else if(!has_dll(info,"nvngx_dlss.dll")||!has_dll(info,"sl.dlss.dll"))missing="the NVIDIA DLSS files are not in runtime_dlls";
    }
    else if(name.compare(0,4,"fsr_")==0){if(!has_dll(info,"amd_fidelityfx_dx12.dll"))missing="the AMD FidelityFX file is not in runtime_dlls";}
    else if(name.compare(0,5,"xess_")==0){if(!has_dll(info,"libxess.dll"))missing="the Intel XeSS file is not in runtime_dlls";}
    else if(name=="reflex"){if(!has_dll(info,"sl.reflex.dll"))missing="the NVIDIA Reflex files are not in runtime_dlls";}
    else return {false,"unknown technique"};
    if(missing)return {false,missing};
    if(name=="dlss_g"||name=="fsr_fg"||name=="reflex")return {};
    if(upscaler_variable_value(name).empty())return {false,"unknown upscaler quality"};
    return {};
}
}
