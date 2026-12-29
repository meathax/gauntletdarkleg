#include "move_file_retry.h"
#include "settings.h"
#include "arcade_options.h"
#include "character_choices.h"
#include "bestiary/enemy_roster.h"
#include "protected_outputs.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <random>
#include <sstream>
#include <stdexcept>
#include <system_error>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace {
namespace fs=std::filesystem;
constexpr const char *actions[]={"up","down","left","right","attack","magic","turbo","start","coin","health"};
// SDL 3.2.24 button enum suffixes, with GDL's two digital trigger bindings.
// Guide is deliberately reserved for opening the PC menu.
constexpr const char *gamepad_tokens[]={
    "south","east","west","north","back","start","left_stick","right_stick",
    "left_shoulder","right_shoulder","dpad_up","dpad_down","dpad_left","dpad_right",
    "misc1","right_paddle1","left_paddle1","right_paddle2","left_paddle2","touchpad",
    "misc2","misc3","misc4","misc5","misc6","left_trigger","right_trigger"
};
std::string trim(const std::string &s) {
    auto first=s.find_first_not_of(" \t\r\n");if(first==std::string::npos)return {};
    return s.substr(first,s.find_last_not_of(" \t\r\n")-first+1);
}
int integer(const std::string &s) {
    size_t used=0;int value=std::stoi(s,&used);
    if(used!=s.size())throw std::runtime_error("invalid integer: "+s);
    return value;
}
float real(const std::string &s) {
    std::istringstream in(s);in.imbue(std::locale::classic());
    float value=0;in>>std::noskipws>>value;
    if(!in||!in.eof())throw std::runtime_error("invalid decimal value: "+s);
    return value;
}
bool boolean(const std::string &s) {
    if(s=="1"||s=="true")return true;
    if(s=="0"||s=="false")return false;
    throw std::runtime_error("invalid boolean: "+s);
}
void text_value(const std::string &s,size_t limit,const char *label,bool allow_empty=true) {
    if((!allow_empty&&s.empty())||s.size()>limit||s!=trim(s)||
       std::any_of(s.begin(),s.end(),[](unsigned char c){return c<0x20||c==0x7f;}))
        throw std::runtime_error(std::string("invalid ")+label+" (length, whitespace or control character)");
}
std::runtime_error file_error(const char *operation,const fs::path &path,const std::error_code &ec={}) {
    return std::runtime_error(std::string(operation)+": "+path.u8string()+(ec?" ("+ec.message()+")":""));
}

// A private sibling directory avoids opening an existing or linked temporary
// filename. The final replacement stays on the target filesystem.
struct StagedSettings {
    fs::path directory,file;
    explicit StagedSettings(const fs::path &target) {
        std::random_device random;
        for(unsigned attempt=0;attempt<32;attempt++) {
            auto candidate=target.parent_path()/(".gdl-settings-"+std::to_string(random())+"-"+std::to_string(random()));
            std::error_code ec;
            if(fs::create_directory(candidate,ec)){directory=std::move(candidate);file=directory/"new.ini";return;}
            if(ec&&ec!=std::errc::file_exists)throw file_error("cannot stage PC settings",candidate,ec);
        }
        throw file_error("cannot reserve a PC settings staging directory",target.parent_path());
    }
    ~StagedSettings() {
        std::error_code ec;
        if(!file.empty())fs::remove(file,ec);
        ec.clear();if(!directory.empty())fs::remove(directory,ec);
    }
};

void flush_staged_file(const fs::path &file) {
#ifdef _WIN32
    HANDLE handle=CreateFileW(file.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(handle==INVALID_HANDLE_VALUE)
        throw file_error("cannot open staged settings for flush",file,std::error_code(GetLastError(),std::system_category()));
    const bool flushed=FlushFileBuffers(handle)!=0;
    const auto error=flushed?ERROR_SUCCESS:GetLastError();
    const bool closed=CloseHandle(handle)!=0;
    if(!flushed)throw file_error("cannot flush staged settings",file,std::error_code(error,std::system_category()));
    if(!closed)throw file_error("cannot close staged settings",file,std::error_code(GetLastError(),std::system_category()));
#else
    int handle=::open(file.c_str(),O_RDONLY|O_CLOEXEC);
    if(handle<0)throw file_error("cannot open staged settings for flush",file,std::error_code(errno,std::generic_category()));
    const bool flushed=::fsync(handle)==0;
    const auto error=flushed?0:errno;
    const bool closed=::close(handle)==0;
    if(!flushed)throw file_error("cannot flush staged settings",file,std::error_code(error,std::generic_category()));
    if(!closed)throw file_error("cannot close staged settings",file,std::error_code(errno,std::generic_category()));
#endif
}

void publish_staged_file(const fs::path &file,const fs::path &target) {
#ifdef _WIN32
    // No MOVEFILE_COPY_ALLOWED: never fall back to a cross-volume copy.
    if(!gdl::move_file_retrying(file.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        throw file_error("cannot replace PC settings",target,std::error_code(GetLastError(),std::system_category()));
#else
    std::error_code ec;fs::rename(file,target,ec);
    if(ec)throw file_error("cannot replace PC settings",target,ec);
#endif
}
}

namespace {
using gdl::PcSettings;
using gdl::OperatorSwitchCount;
// The enhancement options are table driven: one row gives the file key, the
// member and what is valid, and load, save, validate, compare and merge all
// walk the same rows.
struct StringField {const char *key;std::string PcSettings::*member;std::vector<const char*> allowed;}; // no list: free text
struct BoolField {const char *key;bool PcSettings::*member;};
struct UnsignedField {const char *key;unsigned PcSettings::*member;unsigned low,high;};
struct FloatField {const char *key;float PcSettings::*member;float low,high;};
const std::vector<const char*> &companion_values() {
    static const auto values=[]{
        std::vector<const char*> v{"off","auto"};
        for(const auto &hero:gdl::character_choices)v.push_back(hero.key);
        for(const auto &enemy:gdl::bestiary::roster)v.push_back(enemy.key);
        return v;
    }();
    return values;
}
const char *companion_options() {
    static const auto list=[]{
        std::string text;
        for(auto key:companion_values()){if(!text.empty())text+=", ";text+=key;}
        return text;
    }();
    return list.c_str();
}
const std::vector<StringField> &string_fields() {
    static const auto fields=[]{
    std::vector<StringField> list={
        {"renderer",&PcSettings::renderer,{"software","gpu_exact","gpu_fast"}},
        {"pixel_stats",&PcSettings::pixel_stats,{"fast","exact"}},
        {"depth_buffer",&PcSettings::depth_buffer,{"auto","16bit"}},
        {"aa_mode",&PcSettings::aa_mode,{"off","msaa2","msaa4","msaa8","dlaa","dlss_quality","dlss_balanced","dlss_performance",
            "dlss_ultra_performance","fsr_native","fsr_quality","fsr_balanced","fsr_performance","fsr_ultra_performance",
            "xess_native","xess_ultra_quality","xess_quality","xess_balanced","xess_performance"}},
        {"texture_filter",&PcSettings::texture_filter,{"original","bilinear","trilinear","anisotropic"}},
        {"dither",&PcSettings::dither,{"original","off"}},
        {"aspect_ratio",&PcSettings::aspect_ratio,{"4:3","16:10","16:9","21:9","32:9","auto","custom"}},
        {"hud_style",&PcSettings::hud_style,{"original_pixels","high_res","inline"}},
        {"hud_scale",&PcSettings::hud_scale,{"fit","integer"}},
        {"hud_filter",&PcSettings::hud_filter,{"sharp","nearest"}},
        {"interpolation_latency",&PcSettings::interpolation_latency,{"automatic","smoothest"}},
        {"frame_generation",&PcSettings::frame_generation,{"off","dlss_g","fsr_fg"}},
        {"dlss_preset",&PcSettings::dlss_preset,{"auto","j","k","l","m"}},
        {"crt_preset",&PcSettings::crt_preset,{"off","royale","kurozumi","guest","guest_hd","lottes","zfast","custom","arcade_cabinet","consumer_tv","clean"}},
        {"crt_preset_path",&PcSettings::crt_preset_path,{}},
        {"crt_source",&PcSettings::crt_source,{"native","high_res","as_is"}},
        {"hdr_sdr_decode",&PcSettings::hdr_sdr_decode,{"gamma22","srgb"}},
        {"glyph_style",&PcSettings::glyph_style,{"auto","xbox","playstation","nintendo"}},
        {"audio_device",&PcSettings::audio_device,{}},
        {"audio_resampler",&PcSettings::audio_resampler,{"standard","high_quality"}},
        {"audio_dynamics",&PcSettings::audio_dynamics,{"full","tv","night"}},
        {"audio_spatial",&PcSettings::audio_spatial,{"stereo","wide","headphones","surround_5_1","surround_7_1"}},
        {"audio_reverb",&PcSettings::audio_reverb,{"off","subtle","realm"}},
        {"audio_music",&PcSettings::audio_music,{"original","enhanced"}},
        {"audio_voice",&PcSettings::audio_voice,{"original","enhanced"}},
        {"audio_ducking",&PcSettings::audio_ducking,{"off","on"}},
        {"audio_effects",&PcSettings::audio_effects,{"original","enhanced"}},
        {"attract_sound",&PcSettings::attract_sound,{"off","on"}},
        {"audio_sound_design",&PcSettings::audio_sound_design,{"original","enhanced"}},
        {"audio_kill_sound",&PcSettings::audio_kill_sound,{"off","on"}},
        {"ray_traced_lighting",&PcSettings::ray_traced_lighting,{"off","low","medium","high","ultra"}},
        {"ray_traced_gi",&PcSettings::ray_traced_gi,{"off","low","medium","high"}},
        {"rt_world_geometry",&PcSettings::rt_world_geometry,{"off","nearby","full"}},
        {"draw_distance",&PcSettings::draw_distance,{"arcade","extended","max"}},
        {"motion_blur",&PcSettings::motion_blur,{"off","low","high"}},
        {"volumetric_lighting",&PcSettings::volumetric_lighting,{"off","low","medium","high"}},
        {"god_rays",&PcSettings::god_rays,{"off","standard","high"}},
        {"path_tracing",&PcSettings::path_tracing,{"off","low","medium","high","ultra"}},
        {"rt_reflections",&PcSettings::rt_reflections,{"off","standard","high"}},
        {"bounce_quality",&PcSettings::bounce_quality,{"off","conservative","low","medium","high"}},
        {"bounce_depth",&PcSettings::bounce_depth,{"1","2","3","4"}},
        {"translucent_shadows",&PcSettings::translucent_shadows,{"off","low","high"}},
        {"delit_albedo",&PcSettings::delit_albedo,{"off","auto","strong"}},
        {"contact_shadows",&PcSettings::contact_shadows,{"off","low","high"}},
        {"rt_shadow_lights",&PcSettings::rt_shadow_lights,{"1","2","3","4","6","8","12","16"}},
        {"scene_depth_of_field",&PcSettings::scene_depth_of_field,{"off","cinematic"}},
        {"title_cinematic_camera",&PcSettings::title_cinematic_camera,{"on","off"}},
        {"camera_smoothing",&PcSettings::camera_smoothing,{"off","subtle","smooth"}},
        {"camera_stick",&PcSettings::camera_stick,{"on","off"}},
        {"particle_quality",&PcSettings::particle_quality,{"original","enhanced","ultra"}},
        {"gpu_fx",&PcSettings::gpu_fx,{"off","standard","high"}},
        {"decals",&PcSettings::decals,{"off","low","high"}},
        {"special_fx",&PcSettings::special_fx,{"off","standard","high"}},
        {"special_fx_flash",&PcSettings::special_fx_flash,{"on","off"}},
        {"special_fx_distortion",&PcSettings::special_fx_distortion,{"on","off"}},
        {"reduced_motion",&PcSettings::reduced_motion,{"off","on"}},
        {"material_model",&PcSettings::material_model,{"original","pbr"}},
        {"pbr_texture_detail",&PcSettings::pbr_texture_detail,{"original","derived"}},
        {"material_maps",&PcSettings::material_maps,{"off","standard","high"}},
        {"parallax_relief",&PcSettings::parallax_relief,{"off","low","high"}},
        {"water_quality",&PcSettings::water_quality,{"off","standard","enhanced","ultra"}},
        {"transparent_surfaces",&PcSettings::transparent_surfaces,{"original","enhanced"}},
        {"environment_lighting",&PcSettings::environment_lighting,{"off","low","high"}},
        {"sky_quality",&PcSettings::sky_quality,{"off","enhanced","ultra"}},
        {"lighting_mood",&PcSettings::lighting_mood,{"arcade","enhanced"}},
        {"rt_specular",&PcSettings::rt_specular,{"off","on"}},
        {"auto_exposure",&PcSettings::auto_exposure,{"off","on"}},
        {"baked_light_sources",&PcSettings::baked_light_sources,{"off","on"}},
        {"hero_light",&PcSettings::hero_light,{"off","soft","strong"}},
        {"character_lighting",&PcSettings::character_lighting,{"off","on"}},
        {"living_flames",&PcSettings::living_flames,{"off","on"}},
        {"surface_weathering",&PcSettings::surface_weathering,{"off","low","high"}},
        {"living_fog",&PcSettings::living_fog,{"off","standard","high"}},
        {"dynamic_weather",&PcSettings::dynamic_weather,{"off","standard","high"}},
        {"interactive_surfaces",&PcSettings::interactive_surfaces,{"off","on"}},
        {"geometry_detail",&PcSettings::geometry_detail,{"original","smoothed","enhanced","ultra"}},
        {"character_models",&PcSettings::character_models,{"arcade","enhanced"}},
        {"hero_physics",&PcSettings::hero_physics,{"on","off"}},
        {"character_shading",&PcSettings::character_shading,{"off","enhanced","ultra"}},
        {"pickup_models",&PcSettings::pickup_models,{"off","on"}},
        {"color_grading",&PcSettings::color_grading,{"off","subtle","gothic"}},
        {"select_3d_models",&PcSettings::select_3d_models,{"off","on"}},
        {"hd_world_textures",&PcSettings::hd_world_textures,{"original","enhanced"}},
        {"hd_hud_textures",&PcSettings::hd_hud_textures,{"original","enhanced"}},
        {"hd_movies",&PcSettings::hd_movies,{"enhanced","original"}},
        {"damage_reactions",&PcSettings::damage_reactions,{"off","on"}},
        {"projectile_feedback",&PcSettings::projectile_feedback,{"off","on"}},
        {"keep_hero_weapon",&PcSettings::keep_hero_weapon,{"off","on"}},
        {"boss_pace",&PcSettings::boss_pace,{"arcade","balanced","fast"}},
        {"companion_p1",&PcSettings::companion_p1,companion_values()},
        {"companion_p2",&PcSettings::companion_p2,companion_values()},
        {"companion_p3",&PcSettings::companion_p3,companion_values()},
        {"companion_p4",&PcSettings::companion_p4,companion_values()},
        {"splitscreen_2p_layout",&PcSettings::splitscreen_2p_layout,{"auto","side","stacked"}},
        {"splitscreen_hud_size",&PcSettings::splitscreen_hud_size,{"small","normal","large"}},
        {"health_hint",&PcSettings::health_hint,{"smart","always","off"}},
        {"summoning_effects",&PcSettings::summoning_effects,{"off","on"}},
        {"dismemberment",&PcSettings::dismemberment,{"off","on"}},
        {"death_spectacle",&PcSettings::death_spectacle,{"off","on"}},
        {"realm_atmosphere",&PcSettings::realm_atmosphere,{"off","on"}},
        {"battle_marks",&PcSettings::battle_marks,{"off","on"}},
        {"ground_mist",&PcSettings::ground_mist,{"off","on"}},
        {"floor_arrows",&PcSettings::floor_arrows,{"smooth","original"}},
        {"living_slimes",&PcSettings::living_slimes,{"off","on"}},
        {"slime_generators",&PcSettings::slime_generators,{"off","on"}},
        {"gore",&PcSettings::gore,{"off","low","medium","high","extreme","carnage"}},
        {"colour_assist",&PcSettings::colour_assist,{"off","protanopia","deuteranopia","tritanopia"}},
        {"quality_source",&PcSettings::quality_source,{"default","detected","player"}},
    };
    for(const auto &o:gdl::arcade::options()){
        auto values=o.values;
        values.insert(values.begin(),"cabinet");
        list.push_back({o.key,o.member,std::move(values)});
    }
    return list;
    }();
    return fields;
}
constexpr BoolField bool_fields[]={
    {"smooth_analog",&PcSettings::smooth_analog},
    {"cheat_unlock_characters",&PcSettings::cheat_unlock_characters},
    {"console_saves",&PcSettings::console_saves},{"free_play",&PcSettings::free_play},{"continue_countdown",&PcSettings::continue_countdown},{"minimal_hud",&PcSettings::minimal_hud},{"ingame_notifications",&PcSettings::ingame_notifications},
    {"code_characters",&PcSettings::code_characters},
    {"material_remaster",&PcSettings::material_remaster},{"hdr",&PcSettings::hdr},{"hardware_fog",&PcSettings::hardware_fog},{"crt_hot_reload",&PcSettings::crt_hot_reload},{"start_opens_pause",&PcSettings::start_opens_pause},{"update_check",&PcSettings::update_check},{"fast_loading",&PcSettings::fast_loading},
    {"widescreen",&PcSettings::widescreen},{"ambient_light",&PcSettings::ambient_light},{"wide_activation",&PcSettings::wide_activation},{"wide_gameplay",&PcSettings::wide_gameplay},{"low_latency",&PcSettings::low_latency},{"vrr",&PcSettings::vrr},
    {"arcade_slowdown",&PcSettings::arcade_slowdown},{"scene_source",&PcSettings::scene_source},
    {"interpolation",&PcSettings::interpolation},{"crt_bezel",&PcSettings::crt_bezel},
    {"menu_high_contrast",&PcSettings::menu_high_contrast},
    {"special_fx_tiered",&PcSettings::special_fx_tiered},
    {"rumble_hits",&PcSettings::rumble_hits},{"rumble_combat",&PcSettings::rumble_combat},
    {"rumble_pickups",&PcSettings::rumble_pickups},{"rumble_progress",&PcSettings::rumble_progress},
};
constexpr UnsignedField unsigned_fields[]={
    {"internal_scale",&PcSettings::internal_scale,0,8},
    {"hdr_paper_white",&PcSettings::hdr_paper_white,80,500},{"hdr_peak",&PcSettings::hdr_peak,400,10000},
    {"hud_opacity",&PcSettings::hud_opacity,40,100},
};
constexpr FloatField float_fields[]={
    {"crt_corner_radius",&PcSettings::crt_corner_radius,0.0f,0.5f},{"brightness",&PcSettings::brightness,-1.0f,1.0f},
    {"custom_aspect",&PcSettings::custom_aspect,1.0f,4.0f},
    {"safe_area",&PcSettings::safe_area,0.5f,1.0f},{"saturation",&PcSettings::saturation,0.0f,2.0f},
    {"contrast",&PcSettings::contrast,0.0f,2.0f},{"audio_boost_db",&PcSettings::audio_boost_db,0.0f,24.0f},
    {"audio_music_volume",&PcSettings::audio_music_volume,0.0f,100.0f},{"audio_ambience_volume",&PcSettings::audio_ambience_volume,0.0f,100.0f},
    {"menu_music_volume",&PcSettings::menu_music_volume,0.0f,100.0f},
    {"health_gold_cost",&PcSettings::health_gold_cost,0.0f,4.0f},
    {"rumble_strength",&PcSettings::rumble_strength,0.0f,1.0f},
    {"camera_fov",&PcSettings::camera_fov,70.0f,130.0f},
    {"first_person_fov",&PcSettings::first_person_fov,75.f,120.f},
    {"look_sensitivity",&PcSettings::look_sensitivity,25.f,250.f},
    {"look_vertical_sensitivity",&PcSettings::look_vertical_sensitivity,25.f,250.f},
    {"look_deadzone",&PcSettings::look_deadzone,0.f,40.f},
};
constexpr const char *operator_names[gdl::OperatorSwitchCount]={"test","service","tilt"};
unsigned nonnegative(const std::string &value) {
    const int n=integer(value);if(n<0)throw std::runtime_error("negative value: "+value);return static_cast<unsigned>(n);
}
bool known_gamepad_token(const std::string &token) {
    return std::find(std::begin(gamepad_tokens),std::end(gamepad_tokens),token)!=std::end(gamepad_tokens);
}
// The options a preset governs. Display mode, frame cap, VSync, HDR, volume
// and controls belong to the player's machine and are never touched.
void set_preset_options(PcSettings &s,const std::string &id) {
    if(id=="off"||id=="maximum") {
        s.renderer="gpu_fast";s.internal_scale=0u;s.pixel_stats="fast";s.depth_buffer="auto";
        s.scene_source=true;s.interpolation=true;s.interpolation_latency="automatic";
        s.hud_style="high_res";s.hud_scale="fit";s.hud_filter="sharp";
        apply_enhancement_preset(s,id=="off"?gdl::EnhancementPreset::Off:gdl::EnhancementPreset::Maximum);
        return;
    }
    const bool low=id=="low",medium=id=="medium",high=id=="high";
    const bool original=id=="arcade_original",clean=id=="arcade_clean",crt=id=="enhanced_crt";
    const bool enhanced=id=="enhanced"||crt;
    if(!low&&!medium&&!high&&!original&&!clean&&!enhanced)throw std::invalid_argument("unknown preset: "+id);
    if(low||medium||high) {
        apply_enhancement_preset(s,low?gdl::EnhancementPreset::Low:medium?gdl::EnhancementPreset::Medium:gdl::EnhancementPreset::Maximum);
        s.renderer="gpu_fast";
        s.internal_scale=low?1u:0u;s.pixel_stats="fast";s.depth_buffer="auto";
        s.aa_mode="off";s.anti_aliasing="off";
        s.texture_filter=low?"bilinear":"anisotropic";s.anisotropy=low?1u:medium?8u:16u;s.dither="off";
        s.aspect_mode="original";s.aspect_ratio=low?"4:3":"auto";s.widescreen=!low;
        s.wide_activation=false;s.wide_gameplay=true;
        s.hud_style=low?"original_pixels":"high_res";s.hud_scale="fit";s.hud_filter="sharp";
        s.scene_source=!low;s.interpolation=!low;s.interpolation_latency="automatic";
        s.frame_generation="off";s.dlss_preset="auto";s.low_latency=high;
        s.crt_preset="off";s.crt_source="native";s.beam_simulation=false;
        s.hardware_fog=false;s.arcade_slowdown=true;
        s.ray_traced_lighting=high?"ultra":medium?"medium":"off";
        s.ray_traced_gi=high?"high":medium?"medium":"off";
        s.volumetric_lighting=high?"high":medium?"low":"off";
        s.god_rays=high?"high":medium?"standard":"off";
        s.rt_reflections=high?"high":"off";
        s.scene_depth_of_field=high?"cinematic":"off";
        s.particle_quality=high?"ultra":medium?"enhanced":"original";
        s.material_model="pbr";   // surfaces on at every tier (2026-12-11)
        s.pbr_texture_detail=high?"derived":"original";
        s.material_maps=low?"standard":"high"; // docs/NEXTGEN_OPTIONS_materials.md
        s.parallax_relief=low?"low":"high";    // docs/NEXTGEN_OPTIONS_surfaces.md
        s.water_quality=low?"off":medium?"standard":"ultra"; // these three presets use no MSAA, which the water needs
        s.rt_world_geometry="nearby";s.motion_blur="off";   // world: never full; motion blur is a taste option
        s.draw_distance=low?"arcade":medium?"extended":"max";   // docs/NEXTGEN_OPTIONS_drawdistance.md
        s.transparent_surfaces=high?"enhanced":medium?"enhanced":"original";
        s.environment_lighting=high?"high":medium?"low":"off";
        s.sky_quality=high?"ultra":medium?"enhanced":"off";   // docs/NEXTGEN_OPTIONS_sky.md
        s.lighting_mood="enhanced";s.auto_exposure="on";   // docs/DARK_WORLD_PLAN.md
        s.rt_specular=low?"off":"on";s.living_flames=low?"off":"on";
        s.baked_light_sources=high?"on":"off";s.hero_light=high?"soft":"off";
        s.character_lighting="on";
        s.surface_weathering=high?"high":"low";
        s.living_fog=high?"high":medium?"standard":"off";
        s.dynamic_weather=high?"high":medium?"standard":"off";
        s.interactive_surfaces=high?"on":"off";
        s.geometry_detail=high?"enhanced":medium?"smoothed":"original";
        s.character_models="enhanced";
        s.character_shading=high?"ultra":medium?"enhanced":"off";   // docs/NEXTGEN_OPTIONS_characters.md
        s.pickup_models=low?"off":"on";                              // docs/NEXTGEN_OPTIONS_props.md
        s.color_grading="gothic";   // follows lighting_mood (one world style: Arcade | Enhanced)
        s.select_3d_models="off";                                    // no effect any more (settings.h)
        s.hd_world_textures="enhanced";
        s.hd_hud_textures="enhanced";
        s.hd_movies="enhanced";
        s.adaptive_quality="off";
        s.gore=high?"high":medium?"medium":"off";
        s.keep_hero_weapon=(medium||high)?"on":"off";     // docs/NEXTGEN_OPTIONS_attachments.md
        s.summoning_effects=(medium||high)?"on":"off";
        s.dismemberment=(medium||high)?"on":"off";
        s.special_fx=high?"high":medium?"standard":"off";
        s.gamma=1.0f;s.sharpness=0.0f;s.saturation=1.0f;s.scanline_strength=0.0f;s.brightness=0.0f;s.contrast=1.0f;
        return;
    }
    // Decision log 2026-11-11: Arcade Original uses the exact GPU path, the
    // enhanced presets the fast path.
    apply_enhancement_preset(s,enhanced?gdl::EnhancementPreset::Medium:gdl::EnhancementPreset::Off);
    s.renderer=original?"gpu_exact":"gpu_fast";
    s.internal_scale=original?1u:0u;
    s.pixel_stats="fast";s.depth_buffer="auto";
    // Decision log 2026-11-11: MSAA with alpha-to-coverage is the default
    // anti-aliasing of the enhanced presets; DLAA is the RTX option.
    s.aa_mode=original?"off":"msaa4";
    s.texture_filter=enhanced?"anisotropic":"original";
    s.anisotropy=enhanced?16u:1u;
    s.dither=original?"original":"off";
    s.aspect_mode="original";
    s.aspect_ratio=enhanced?"auto":"4:3";
    // Widescreen round (2026-11-12): Enhanced = full-width 3D, HUD kept in its 4:3 layout; Arcade = 4:3.
    s.widescreen=enhanced;
    s.wide_activation=false;s.wide_gameplay=true;
    // 2D layer: drawn at output resolution so the HD HUD pack applies (2026-11-26); the exact preset keeps arcade pixels.
    s.hud_style=enhanced?"high_res":"original_pixels";s.hud_scale="fit";s.hud_filter="sharp";
    // Source B (native scene renderer) for every preset but the exact one;
    // interpolation only where the cadence is not the arcade's.
    s.scene_source=!original;s.interpolation=enhanced;s.interpolation_latency="automatic";
    s.frame_generation="off";s.dlss_preset="auto";s.low_latency=false;
    s.crt_preset=crt?"arcade_cabinet":"off";s.crt_source=crt?"high_res":"native";s.beam_simulation=false;
    s.hardware_fog=false;s.arcade_slowdown=true;
    // Enhanced lighting keeps Medium as the balanced default. Ultra is deliberately opt-in for high-end PCs.
    s.ray_traced_lighting=enhanced?"medium":"off";
    s.ray_traced_gi=enhanced?"high":"off";
    s.volumetric_lighting=enhanced?"high":"off";
    s.god_rays=enhanced?"standard":"off";
    s.rt_reflections=enhanced?"standard":"off";
    s.scene_depth_of_field=enhanced?"cinematic":"off";
    s.particle_quality=enhanced?"ultra":"original";
    s.material_model=enhanced?"pbr":"original";
    s.pbr_texture_detail=enhanced?"derived":"original";
    s.material_maps=enhanced?"high":"off";
    s.parallax_relief=enhanced?"high":"off";
    s.water_quality="off"; // the enhanced presets use MSAA 4x, with which the water keeps the arcade look
    s.rt_world_geometry="nearby";s.motion_blur="off";
    s.draw_distance=enhanced?"extended":"arcade";
    s.transparent_surfaces=enhanced?"enhanced":"original";
    s.environment_lighting=enhanced?"low":"off";
    s.sky_quality=enhanced?"enhanced":"off";
    s.lighting_mood=enhanced?"enhanced":"arcade";s.auto_exposure=enhanced?"on":"off";
    s.rt_specular=enhanced?"on":"off";s.living_flames=enhanced?"on":"off";
    s.baked_light_sources="off";s.hero_light="off";
    s.character_lighting=enhanced?"on":"off";
    s.surface_weathering=enhanced?"low":"off";
    s.living_fog=enhanced?"standard":"off";
    s.dynamic_weather=enhanced?"standard":"off";
    s.interactive_surfaces="off";
    s.geometry_detail=enhanced?"smoothed":"original";
    s.character_models=enhanced?"enhanced":"arcade";
    s.character_shading=enhanced?"enhanced":"off";
    s.pickup_models=enhanced?"on":"off";
    s.color_grading=enhanced?"gothic":"off";
    s.select_3d_models="off";   // no effect any more (settings.h)
    s.hd_world_textures=original?"original":"enhanced";
    s.hd_hud_textures=original?"original":"enhanced";
    s.hd_movies=enhanced?"enhanced":"original";   // Arcade Original keeps the arcade frames
    s.adaptive_quality="off";
    s.gore=enhanced?"medium":"off";
    s.keep_hero_weapon=enhanced?"on":"off";
    s.summoning_effects=enhanced?"on":"off";
    s.dismemberment=enhanced?"on":"off";
    s.special_fx=enhanced?"standard":"off";
    s.anti_aliasing="off";s.gamma=1.0f;s.sharpness=0.0f;s.saturation=1.0f;s.scanline_strength=0.0f;s.brightness=0.0f;s.contrast=1.0f;
}
// Assigns one "key=value" of the settings file. False for a key this build
// does not know; throws for a value that cannot be read.
bool assign_setting(PcSettings &s,const std::string &key,const std::string &value) {
    // Accept the retired key from older INI files and command lines.
    if(key=="hud_anchor"||key=="moving_scenery"||key=="living_dungeons"||key=="skip_code_entry")return true;   // retired: read and dropped
    // The game update rate (arcade|60|uncapped) was removed on 2026-12-18: the logic always runs at the arcade's 30.
    if(key=="game_rate")return true;
    if(key=="width")s.width=integer(value);
    else if(key=="height")s.height=integer(value);
    else if(key=="window_mode")s.window_mode=value;
    else if(key=="aspect_mode")s.aspect_mode=value;
    else if(key=="joystick_mode")s.joystick_mode=value;
    else if(key=="vsync")s.vsync=boolean(value);
    else if(key=="render_cap") {
        int n=integer(value);if(n<0)throw std::runtime_error("negative frame cap");
        s.render_cap=n<=1000?gdl::nearest_render_cap(unsigned(n)):unsigned(n);   // over 1000 is refused by validate()
    }
    else if(key=="volume")s.volume=real(value);
    else if(key=="ui_scale")s.ui_scale=real(value);
    else if(key=="integer_scaling")s.integer_scaling=boolean(value);
    else if(key=="scaling_filter")s.scaling_filter=value;
    else if(key=="anti_aliasing")s.anti_aliasing=value;
    else if(key=="anisotropy")s.anisotropy=nonnegative(value);
    else if(key=="render_workers")s.render_workers=nonnegative(value);
    else if(key=="fullscreen_refresh")s.fullscreen_refresh=nonnegative(value);
    else if(key=="gamma")s.gamma=real(value);
    else if(key=="sharpness")s.sharpness=real(value);
    else if(key=="scanline_strength")s.scanline_strength=real(value);
    else if(key=="show_performance")s.show_performance=boolean(value);
    else if(key=="pause_unfocused")s.pause_unfocused=boolean(value);
    else if(key=="skip_boot")s.skip_boot=boolean(value);
    // Retired menu option: old files remain readable, but the renderer always
    // uses the fixed Arcade treatment.
    else if(key=="movies"||key=="texture_enhancement"||key=="preset"||key=="scene_colour_treatment"||key=="adaptive_quality"||key=="beam_simulation"||key=="beam_rate"||key=="beam_gain"||key=="beam_lcd_anti_retention"||key=="crt_curvature"||key=="crt_preset_curvature"){}
    // The former experimental Path label becomes the strongest supported RTGI
    // tier; keeping the migration avoids rejecting a file made by that build.
    else if(key=="ray_traced_lighting"&&value=="path"){
        s.ray_traced_lighting="ultra";s.ray_traced_gi="high";
    }
    else if(key=="ray_traced_gi"&&value=="ultra")s.ray_traced_gi="high";
    // Legacy lighting_mood values from earlier builds ("faithful" -> arcade; "moody" / "dark" -> enhanced) migrate cleanly
    // instead of rejecting an existing settings file.
    else if(key=="lighting_mood"&&value=="faithful")s.lighting_mood="arcade";
    else if(key=="lighting_mood"&&(value=="moody"||value=="dark"))s.lighting_mood="enhanced";
    // "extreme" was accepted by earlier files and --set, but the renderer's level parser
    // (gdl::rt::parse_level) has no such tier and read it as off. Ultra is the strongest tier.
    else if(key=="ray_traced_lighting"&&value=="extreme")s.ray_traced_lighting="ultra";
    // The former boolean geometry setting used 1 for the single enhancement
    // tier. Keep those files readable after that tier became Enhanced.
    else if(key=="geometry_detail"&&(value=="0"||value=="1"))
        s.geometry_detail=value=="1"?"enhanced":"original";
    else if(key=="gore"&&(value=="0"||value=="1"))
        s.gore=value=="1"?"medium":"off";
    // Numeric levels as GDL_SCENE_GORE reads them (2 medium, 3 high, 4 extreme, 5 carnage).
    else if(key=="gore"&&value.size()==1&&value[0]>='2'&&value[0]<='5')
        s.gore=value=="2"?"medium":value=="3"?"high":value=="4"?"extreme":"carnage";
    // Values written by earlier builds: "interpolation" was a frame generation
    // choice, and the HUD scale was a size factor (stored only, never used).
    else if(key=="frame_generation"&&value=="interpolation"){s.interpolation=true;s.frame_generation="off";}
    // The first CRT model named the preset files; the post stage picks the
    // arcade monitor variant itself (docs/post_chain.md).
    else if(key=="crt_preset"&&value=="none")s.crt_preset="off";
    else if(key=="crt_preset"&&value.compare(0,17,"arcade_medium_res")==0&&(value=="arcade_medium_res"||value=="arcade_medium_res_1080p"||value=="arcade_medium_res_hdr"))s.crt_preset="arcade_cabinet";
    else if(key.compare(0,10,"crt_param.")==0) {
        const auto name=key.substr(10);
        if(name.empty()||name.size()>64||!std::all_of(name.begin(),name.end(),[](unsigned char ch){return std::isalnum(ch)||ch=='_';}))
            throw std::runtime_error("crt_param name must be letters, digits and _");
        const float number=real(value);
        auto old=std::find_if(s.crt_params.begin(),s.crt_params.end(),[&](const auto &entry){return entry.first==name;});
        if(old!=s.crt_params.end())old->second=number;else s.crt_params.emplace_back(name,number);
    }
    else if(key=="hud_scale"&&value!="fit"&&value!="integer"&&!value.empty()&&(std::isdigit(static_cast<unsigned char>(value[0]))||value[0]=='.')){
        const float factor=real(value);
        if(!std::isfinite(factor)||factor<0.5f||factor>2.0f)throw std::runtime_error("hud_scale must be fit or integer");
        s.hud_scale="fit";
    }
    else {
        bool found=false;
        for(const auto &field:string_fields())if(key==field.key){s.*field.member=value;found=true;}
        for(const auto &field:bool_fields)if(key==field.key){s.*field.member=boolean(value);found=true;}
        for(const auto &field:unsigned_fields)if(key==field.key){s.*field.member=nonnegative(value);found=true;}
        for(const auto &field:float_fields)if(key==field.key){s.*field.member=real(value);found=true;}
        // Removed cabinet volume buttons (volume is locked): older settings files still load.
        if(key=="key_volume_down"||key=="key_volume_up"||key=="pad_volume_down"||key=="pad_volume_up")found=true;
        for(unsigned n=0;n<OperatorSwitchCount&&!found;n++) {
            if(key==std::string("key_")+operator_names[n]){s.operator_keys[n]=value;found=true;}
            else if(key==std::string("pad_")+operator_names[n]){s.operator_pad[n]=value;found=true;}
        }
        for(unsigned p=0;p<4&&!found;p++) {
            const auto prefix="p"+std::to_string(p+1)+"_";
            if(key==prefix+"gamepad_device"){s.gamepad_devices[p]=value;found=true;}
            else if(key==prefix+"analog_deadzone"){s.analog_deadzone[p]=integer(value);found=true;}
            else if(key==prefix+"axis_deadzone"){s.axis_deadzone[p]=integer(value);found=true;}
            else if(key==prefix+"hold_to_attack"){s.hold_to_attack[p]=boolean(value);found=true;}
            else if(key==prefix+"turbo_cues"){found=true;}   // removed setting: older settings files still load
            else if(key==prefix+"hold_to_attack_rate"){s.hold_to_attack_rate[p]=nonnegative(value);found=true;}
            else if(key==prefix+"stick_sensitivity"){s.stick_sensitivity[p]=real(value);found=true;}
            else if(key==prefix+"rumble"){s.rumble[p]=boolean(value);found=true;}
            for(unsigned a=0;a<10;a++) {
                if(key==prefix+actions[a]){s.keys[p][a]=value;found=true;}
                else if(key==prefix+"pad_"+actions[a]){s.gamepad_bindings[p][a]=value;found=true;}
            }
        }
        return found;
    }
    return true;
}
}

namespace gdl {
// The trigger layout is a shortcut for the stock combat bindings. Keep
// custom actions (including unbound actions) and cabinet switches intact.
bool PcSettings::first_person_layout(unsigned player) const {
    const auto& pad=gamepad_bindings.at(player);
    if(pad[4]!="south"||pad[5]!="east"||pad[6]!="west")return false;
    const auto reserved=[](const std::string& b){
        return b=="south"||b=="west"||b=="east"||b=="right_trigger"||b=="left_trigger";
    };
    for(unsigned i=0;i<pad.size();++i)if((i<4||i>6)&&reserved(pad[i]))return false;
    return std::none_of(operator_pad.begin(),operator_pad.end(),reserved);
}

void PcSettings::validate() const {
    if(width<320||height<240||width>16384||height>16384)throw std::runtime_error("resolution outside supported bounds (320x240 to 16384x16384)");
    if(window_mode!="windowed"&&window_mode!="borderless"&&window_mode!="fullscreen")throw std::runtime_error("window mode must be windowed, borderless, or fullscreen");
    if(aspect_mode!="original"&&aspect_mode!="stretch")throw std::runtime_error("aspect mode must be original or stretch");
    if(joystick_mode!="8way"&&joystick_mode!="49way")throw std::runtime_error("joystick mode must be 8way or 49way");
    if(render_cap>1000)throw std::runtime_error("render cap must be 0 (uncapped) or at most 1000");
    if(scaling_filter!="nearest"&&scaling_filter!="linear"&&scaling_filter!="sharp")throw std::runtime_error("scaling filter must be nearest, linear or sharp");
    if(anti_aliasing!="off"&&anti_aliasing!="fxaa"&&anti_aliasing!="fxaa_high")throw std::runtime_error("anti-aliasing must be off, fxaa or fxaa_high");
    if(anisotropy!=1&&anisotropy!=2&&anisotropy!=4&&anisotropy!=8&&anisotropy!=16)throw std::runtime_error("anisotropy must be 1, 2, 4, 8 or 16");
    if(render_workers>8)throw std::runtime_error("renderer workers must be 0 (automatic) through 8");
    if(fullscreen_refresh>1000)throw std::runtime_error("fullscreen refresh must be 0 (automatic) through 1000 Hz");
    if(!std::isfinite(gamma)||gamma<0.5f||gamma>2.5f)throw std::runtime_error("gamma must be between 0.5 and 2.5");
    if(!std::isfinite(sharpness)||sharpness<0||sharpness>1)throw std::runtime_error("sharpness must be between 0 and 1");
    if(!std::isfinite(scanline_strength)||scanline_strength<0||scanline_strength>0.8f)throw std::runtime_error("scanline strength must be between 0 and 0.8");
    if(!std::isfinite(volume)||volume<0||volume>1)throw std::runtime_error("volume must be between 0 and 1");
    if(!std::isfinite(ui_scale)||ui_scale<0.75f||ui_scale>2.0f)throw std::runtime_error("UI scale must be between 0.75 and 2.0");
    for(const auto &field:string_fields()) {
        const auto &value=this->*field.member;
        if(field.allowed.empty()){text_value(value,512,field.key);continue;}
        if(std::none_of(field.allowed.begin(),field.allowed.end(),[&](const char *name){return value==name;})) {
            std::string list;for(const char *name:field.allowed){if(!list.empty())list+=", ";list+=name;}
            throw std::runtime_error(std::string(field.key)+" must be one of: "+list);
        }
    }
    for(const auto &field:unsigned_fields) {
        const unsigned value=this->*field.member;
        if(value<field.low||value>field.high)
            throw std::runtime_error(std::string(field.key)+" must be between "+std::to_string(field.low)+" and "+std::to_string(field.high));
    }
    for(const auto &field:float_fields) {
        const float value=this->*field.member;
        if(!std::isfinite(value)||value<field.low||value>field.high) {
            std::ostringstream text;text.imbue(std::locale::classic());
            text<<field.key<<" must be between "<<field.low<<" and "<<field.high;throw std::runtime_error(text.str());
        }
    }
    if(hdr_peak<hdr_paper_white)throw std::runtime_error("hdr_peak must not be below hdr_paper_white");
    // docs/upscalers.md 13: a generated in-between picture would blend two
    // phases of the beam pattern.

    for(unsigned p=0;p<4;p++) {
        if(analog_deadzone[p]<0||analog_deadzone[p]>30000)throw std::runtime_error("analog deadzone must be between 0 and 30000");
        if(axis_deadzone[p]<0||axis_deadzone[p]>30000)throw std::runtime_error("axis deadzone must be between 0 and 30000");
        if(hold_to_attack_rate[p]<2||hold_to_attack_rate[p]>30)throw std::runtime_error("hold-to-attack rate must be between 2 and 30 per second");
        if(!std::isfinite(stick_sensitivity[p])||stick_sensitivity[p]<0.25f||stick_sensitivity[p]>3.0f)throw std::runtime_error("stick sensitivity must be between 0.25 and 3");
        text_value(gamepad_devices[p],256,"gamepad device identity",false);
        if(gamepad_devices[p]!="auto"&&gamepad_devices[p]!="none")
            for(unsigned previous=0;previous<p;previous++)
                if(gamepad_devices[p]==gamepad_devices[previous])throw std::runtime_error("a gamepad device is assigned to more than one player");
        for(unsigned a=0;a<10;a++) {
            text_value(keys[p][a],128,"keyboard binding");
            const auto &binding=gamepad_bindings[p][a];
            if(binding=="guide")throw std::runtime_error("Guide is reserved for the PC settings menu");
            if(!binding.empty()&&!known_gamepad_token(binding))throw std::runtime_error("unknown gamepad binding: "+binding);
        }
    }
    for(unsigned n=0;n<OperatorSwitchCount;n++) {
        text_value(operator_keys[n],128,"cabinet switch key");
        if(operator_keys[n]=="F1"||operator_keys[n]=="Escape")throw std::runtime_error("F1 and Escape are reserved for the PC settings menu");
        if(operator_pad[n]=="guide")throw std::runtime_error("Guide is reserved for the PC settings menu");
        if(!operator_pad[n].empty()&&!known_gamepad_token(operator_pad[n]))throw std::runtime_error("unknown gamepad binding: "+operator_pad[n]);
    }
    if(crt_params.size()>256)throw std::runtime_error("too many crt_param lines");
    for(const auto &entry:crt_params) {
        if(entry.first.empty()||entry.first.size()>64||
           std::any_of(entry.first.begin(),entry.first.end(),[](unsigned char c){return !(std::isalnum(c)||c=='_');}))
            throw std::runtime_error("invalid crt_param key: "+entry.first);
        if(!std::isfinite(entry.second)||std::fabs(entry.second)>1.0e6f)throw std::runtime_error("crt_param."+entry.first+" must be a finite number");
    }
    if(unknown_keys.size()>512)throw std::runtime_error("too many unrecognised settings lines");
    for(const auto &entry:unknown_keys) {
        text_value(entry.first,128,"settings key",false);text_value(entry.second,1024,"settings value");
        if(entry.first.find('=')!=std::string::npos||entry.first[0]=='#'||entry.first[0]==';')throw std::runtime_error("invalid settings key: "+entry.first);
    }
}

bool PcSettings::operator==(const PcSettings &other) const {
    for(const auto &field:string_fields())if(this->*field.member!=other.*field.member)return false;
    for(const auto &field:bool_fields)if(this->*field.member!=other.*field.member)return false;
    for(const auto &field:unsigned_fields)if(this->*field.member!=other.*field.member)return false;
    for(const auto &field:float_fields)if(this->*field.member!=other.*field.member)return false;
    return width==other.width&&height==other.height&&window_mode==other.window_mode&&
           aspect_mode==other.aspect_mode&&joystick_mode==other.joystick_mode&&vsync==other.vsync&&
           render_cap==other.render_cap&&volume==other.volume&&ui_scale==other.ui_scale&&keys==other.keys&&
           integer_scaling==other.integer_scaling&&scaling_filter==other.scaling_filter&&anti_aliasing==other.anti_aliasing&&
           anisotropy==other.anisotropy&&render_workers==other.render_workers&&fullscreen_refresh==other.fullscreen_refresh&&
           gamma==other.gamma&&sharpness==other.sharpness&&scanline_strength==other.scanline_strength&&
           show_performance==other.show_performance&&pause_unfocused==other.pause_unfocused&&skip_boot==other.skip_boot&&
           gamepad_bindings==other.gamepad_bindings&&gamepad_devices==other.gamepad_devices&&analog_deadzone==other.analog_deadzone&&
           operator_keys==other.operator_keys&&operator_pad==other.operator_pad&&hold_to_attack==other.hold_to_attack&&
           hold_to_attack_rate==other.hold_to_attack_rate&&axis_deadzone==other.axis_deadzone&&unknown_keys==other.unknown_keys&&
           stick_sensitivity==other.stick_sensitivity&&rumble==other.rumble&&
           crt_params==other.crt_params;
}

PcSettings merge_menu_changes(const PcSettings &file,const PcSettings &session,const PcSettings &next) {
    PcSettings merged=file; // keeps the file's unrecognised lines
#define GDL_MERGE(field) if(!(next.field==session.field))merged.field=next.field
    GDL_MERGE(width);GDL_MERGE(height);GDL_MERGE(window_mode);GDL_MERGE(aspect_mode);GDL_MERGE(joystick_mode);
    GDL_MERGE(vsync);GDL_MERGE(render_cap);GDL_MERGE(integer_scaling);GDL_MERGE(scaling_filter);GDL_MERGE(anti_aliasing);
    GDL_MERGE(anisotropy);GDL_MERGE(render_workers);GDL_MERGE(fullscreen_refresh);GDL_MERGE(gamma);GDL_MERGE(sharpness);
    GDL_MERGE(scanline_strength);GDL_MERGE(show_performance);GDL_MERGE(pause_unfocused);GDL_MERGE(skip_boot);GDL_MERGE(volume);GDL_MERGE(ui_scale);
    for(unsigned player=0;player<4;++player) {
        GDL_MERGE(gamepad_devices[player]);GDL_MERGE(analog_deadzone[player]);
        GDL_MERGE(hold_to_attack[player]);GDL_MERGE(hold_to_attack_rate[player]);GDL_MERGE(axis_deadzone[player]);
        GDL_MERGE(stick_sensitivity[player]);GDL_MERGE(rumble[player]);
        for(unsigned action=0;action<10;++action){GDL_MERGE(keys[player][action]);GDL_MERGE(gamepad_bindings[player][action]);}
    }
    for(unsigned n=0;n<OperatorSwitchCount;++n){GDL_MERGE(operator_keys[n]);GDL_MERGE(operator_pad[n]);}
    GDL_MERGE(crt_params);
#undef GDL_MERGE
    for(const auto &field:string_fields())if(next.*field.member!=session.*field.member)merged.*field.member=next.*field.member;
    for(const auto &field:bool_fields)if(next.*field.member!=session.*field.member)merged.*field.member=next.*field.member;
    for(const auto &field:unsigned_fields)if(next.*field.member!=session.*field.member)merged.*field.member=next.*field.member;
    for(const auto &field:float_fields)if(next.*field.member!=session.*field.member)merged.*field.member=next.*field.member;
    return merged;
}

PcSettings PcSettings::load(const std::string &path){return load_file(path,nullptr);}
PcSettings PcSettings::load_repaired(const std::string &path,std::vector<std::string> &skipped){return load_file(path,&skipped);}
// skipped null: strict, one bad line refuses the file. Otherwise every line that is no setting, or whose value the program
// does not accept, is left out (the option keeps its default) and named in `skipped`.
PcSettings PcSettings::load_file(const std::string &path,std::vector<std::string> *skipped) {
    const auto assign=[](PcSettings &to,const std::string &key,const std::string &value){
        if(assign_setting(to,key,value)) {
            // Released builds accepted 70-115 degrees (70-130 for a while): bring those saves into today's 75-120.
            if(key=="first_person_fov"&&to.first_person_fov>=70.f&&to.first_person_fov<=130.f)
                to.first_person_fov=std::clamp(to.first_person_fov,75.f,120.f);
            return;
        }
        // A key of another build. Keep the line; the last one wins, as for known keys.
        auto old=std::find_if(to.unknown_keys.begin(),to.unknown_keys.end(),[&](const auto &entry){return entry.first==key;});
        if(old!=to.unknown_keys.end())old->second=value;else to.unknown_keys.emplace_back(key,value);
    };
    PcSettings s;const auto file=fs::u8path(path);std::ifstream in(file,std::ios::binary);
    if(!in) {
        std::error_code ec;const bool exists=fs::exists(file,ec);
        if(!ec&&!exists)return s;
        throw file_error("cannot read PC settings",file,ec);
    }
    std::string line;unsigned line_number=0;bool widescreen_seen=false,aspect_ratio_seen=false;
    bool projectile_feedback_seen=false,keep_hero_weapon_seen=false,summoning_effects_seen=false;
    bool pickup_models_seen=false,special_fx_tiered_seen=false,code_characters_reviewed=false,fast_loading_reviewed=false;
    bool pad_movement_reviewed=false,vertical_seen=false;
    while(std::getline(in,line)) {
        ++line_number;
        if(line_number==1&&line.compare(0,3,"\xef\xbb\xbf")==0)line.erase(0,3);
        line=trim(line);if(line.empty()||line[0]=='#'||line[0]==';')continue;
        try {
            auto eq=line.find('=');if(eq==std::string::npos)throw std::runtime_error("settings line missing '='");
            std::string key=trim(line.substr(0,eq)),value=trim(line.substr(eq+1));
            if(key.empty())throw std::runtime_error("settings line has no key");
            if(key=="companion_order")continue; // Ignore retired orders while keeping saved heroes.
            if(key=="game_rate_reviewed")continue;   // the removed game update rate's one-time reset
            if(key=="code_characters_reviewed"){code_characters_reviewed=true;continue;}
            if(key=="fast_loading_reviewed"){fast_loading_reviewed=true;continue;}
            if(key=="pad_movement_reviewed"){pad_movement_reviewed=true;continue;}
            if(!skipped)assign(s,key,value);
            else {   // `s` stays valid line by line
                PcSettings probe=s;assign(probe,key,value);
                if(probe.hdr_peak>=400&&probe.hdr_peak<probe.hdr_paper_white&&probe.hdr_paper_white<=500)
                    probe.hdr_peak=probe.hdr_paper_white;   // only repair crossed in-range values, never an invalid low peak
                probe.validate();assign(s,key,value);
            }
            if(key=="widescreen")widescreen_seen=true;
            if(key=="look_vertical_sensitivity")vertical_seen=true;
            if(key=="aspect_ratio")aspect_ratio_seen=true;
            if(key=="projectile_feedback")projectile_feedback_seen=true;
            if(key=="keep_hero_weapon")keep_hero_weapon_seen=true;
            if(key=="summoning_effects")summoning_effects_seen=true;
            if(key=="pickup_models")pickup_models_seen=true;
            if(key=="special_fx_tiered")special_fx_tiered_seen=true;
        }catch(const std::exception &e) {
            if(skipped){skipped->push_back("line "+std::to_string(line_number)+": "+e.what());continue;}
            throw std::runtime_error("settings line "+std::to_string(line_number)+": "+e.what());
        }
    }
    if(in.bad())throw file_error("PC settings read failed",file);
    if(!fast_loading_reviewed)s.fast_loading=true;   // one-time: on by default from 2026-12-15; files written before hold the old default (off)
    if(!code_characters_reviewed)s.code_characters=false;   // one-time: files written while it was on by default
    // Older builds bundled shot effects with damage reactions.
    if(!projectile_feedback_seen)s.projectile_feedback=s.damage_reactions;
    // A file saved before summoning effects existed follows its damage reactions (on in every tier).
    if(!summoning_effects_seen)s.summoning_effects=s.damage_reactions;
    if(!special_fx_tiered_seen) {
        // Special attack effects joined the tiers on 2026-11-28 (they carry the boss attack lights); a file saved
        // before that on a tier that was complete then is still that tier, with the tier's special_fx.
        s.special_fx_tiered=true;
        if(s.special_fx=="off")for(const char *value:{"standard","high"}) {
            PcSettings probe=s;probe.special_fx=value;
            if(!keep_hero_weapon_seen)probe.keep_hero_weapon="on";
            if(!pickup_models_seen)probe.pickup_models="on";
            if(matching_enhancement_preset(probe)!=EnhancementPreset::Custom&&matching_enhancement_preset(s)==EnhancementPreset::Custom){s.special_fx=value;break;}
        }
    }
    if(!keep_hero_weapon_seen) {
        // A file saved before this option existed: a tier that was complete then is still that tier now.
        PcSettings probe=s;probe.keep_hero_weapon="on";
        if(matching_enhancement_preset(probe)!=EnhancementPreset::Custom&&matching_enhancement_preset(s)==EnhancementPreset::Custom)
            s.keep_hero_weapon="on";
    }
    if(!pickup_models_seen) {
        // Same for 3D pickups (on in every tier but Low); a file older than both options probes both.
        PcSettings probe=s;probe.pickup_models="on";
        if(!keep_hero_weapon_seen)probe.keep_hero_weapon="on";
        if(matching_enhancement_preset(probe)!=EnhancementPreset::Custom&&matching_enhancement_preset(s)==EnhancementPreset::Custom) {
            s.pickup_models="on";
            if(!keep_hero_weapon_seen)s.keep_hero_weapon="on";
        }
    }
    if(!widescreen_seen&&aspect_ratio_seen) {
        // Older settings files inferred widescreen from the aspect ratio.
        s.widescreen=s.aspect_ratio!="4:3"&&!(s.aspect_ratio=="custom"&&s.custom_aspect<=4.0f/3.0f+0.01f);
    }
    // Each inside its own range but crossed (a hand-edited file): the peak follows paper white, as in the menu, instead of
    // refusing the whole file.
    if(s.hdr_peak<s.hdr_paper_white&&s.hdr_paper_white<=500)s.hdr_peak=s.hdr_paper_white;
    // Only migrate old files. A player can explicitly rebind all four directions.
    if(!pad_movement_reviewed)for(auto &pad:s.gamepad_bindings)
        if(pad[0]=="dpad_up"&&pad[1]=="dpad_down"&&pad[2]=="dpad_left"&&pad[3]=="dpad_right")
            for(unsigned i=0;i<4;++i)pad[i].clear();
    if(!vertical_seen)s.look_vertical_sensitivity=s.look_sensitivity;
    s.validate();return s;
}

void PcSettings::set(const std::string &key,const std::string &value) {
    if(!assign_setting(*this,trim(key),trim(value)))throw std::runtime_error("unknown settings key: "+key);
}

void PcSettings::save(const std::string &path,const OutputPathGuard *supplied_guard) const {
    save_with_header(path,supplied_guard,{});
}
void PcSettings::save_with_header(const std::string &path,const OutputPathGuard *supplied_guard,const std::string &header) const {
    validate();auto guard=supplied_guard?*supplied_guard:make_output_path_guard();
    if(path.empty())throw std::invalid_argument("settings output path must not be empty");
    const auto target=fs::absolute(fs::u8path(path));
    guard.add_output(target,"settings");guard.validate_output(target,"settings");
    std::ostringstream serialized;serialized.imbue(std::locale::classic());
    serialized<<header<<std::setprecision(std::numeric_limits<float>::max_digits10)
       <<"# PC presentation/input options. These never modify the arcade logic clock.\n"
       <<"width="<<width<<"\nheight="<<height<<"\nwindow_mode="<<window_mode<<"\naspect_mode="<<aspect_mode
       <<"\njoystick_mode="<<joystick_mode<<"\nvsync="<<vsync<<"\nrender_cap="<<render_cap<<"\nvolume="<<volume<<"\nui_scale="<<ui_scale<<"\n";
    serialized<<"integer_scaling="<<integer_scaling<<"\nscaling_filter="<<scaling_filter
       <<"\nanti_aliasing="<<anti_aliasing<<"\nanisotropy="<<anisotropy<<"\nrender_workers="<<render_workers
       <<"\nfullscreen_refresh="<<fullscreen_refresh<<"\ngamma="<<gamma<<"\nsharpness="<<sharpness
       <<"\nscanline_strength="<<scanline_strength<<"\nshow_performance="<<show_performance
       <<"\npause_unfocused="<<pause_unfocused<<"\nskip_boot="<<skip_boot<<"\ncode_characters_reviewed=1\nfast_loading_reviewed=1\npad_movement_reviewed=1\n";
    serialized<<"# Enhancement options. docs/pc_settings_menu.md lists which of them the port acts on today.\n";
    for(const auto &field:string_fields())serialized<<field.key<<"="<<this->*field.member<<"\n";
    for(const auto &field:unsigned_fields)serialized<<field.key<<"="<<this->*field.member<<"\n";
    for(const auto &field:float_fields)serialized<<field.key<<"="<<this->*field.member<<"\n";
    for(const auto &field:bool_fields)serialized<<field.key<<"="<<this->*field.member<<"\n";
    for(const auto &entry:crt_params)serialized<<"crt_param."<<entry.first<<"="<<entry.second<<"\n";
    serialized<<"# Cabinet switches (keyboard key, and a button on any controller)\n";
    for(unsigned n=0;n<OperatorSwitchCount;n++)
        serialized<<"key_"<<operator_names[n]<<"="<<operator_keys[n]<<"\npad_"<<operator_names[n]<<"="<<operator_pad[n]<<"\n";
    for(unsigned p=0;p<4;p++) {
        serialized<<"p"<<p+1<<"_gamepad_device="<<gamepad_devices[p]<<"\np"<<p+1<<"_analog_deadzone="<<analog_deadzone[p]<<"\n";
        serialized<<"p"<<p+1<<"_axis_deadzone="<<axis_deadzone[p]<<"\np"<<p+1<<"_hold_to_attack="<<hold_to_attack[p]
                  <<"\np"<<p+1<<"_hold_to_attack_rate="<<hold_to_attack_rate[p]<<"\n";
        serialized<<"p"<<p+1<<"_stick_sensitivity="<<stick_sensitivity[p]<<"\np"<<p+1<<"_rumble="<<rumble[p]<<"\n";
        for(unsigned a=0;a<10;a++) {
            serialized<<"p"<<p+1<<"_"<<actions[a]<<"="<<keys[p][a]<<"\n";
            serialized<<"p"<<p+1<<"_pad_"<<actions[a]<<"="<<gamepad_bindings[p][a]<<"\n";
        }
    }
    if(!unknown_keys.empty()) {
        serialized<<"# Lines this build does not use, kept for the build that wrote them\n";
        for(const auto &entry:unknown_keys)serialized<<entry.first<<"="<<entry.second<<"\n";
    }
    if(!serialized)throw std::runtime_error("cannot serialize PC settings");
    const auto contents=serialized.str();
    if(target.has_parent_path()) {
        std::error_code dir_ec;
        fs::create_directories(target.parent_path(),dir_ec);
    }
    StagedSettings staged(target);
    guard.validate_output(staged.file,"settings staging");
    {
        std::ofstream out(staged.file,std::ios::binary|std::ios::trunc);
        if(!out)throw file_error("cannot write staged settings",staged.file);
        out.write(contents.data(),static_cast<std::streamsize>(contents.size()));out.flush();
        if(!out)throw file_error("settings write failed",staged.file);
        out.close();if(!out)throw file_error("settings close failed",staged.file);
    }
    flush_staged_file(staged.file);
    guard.validate_output(target,"settings");
    publish_staged_file(staged.file,target);
}

const std::vector<PresetInfo> &preset_catalog() {
    static const std::vector<PresetInfo> presets={
        {"off","Off","All visual enhancements off on the fast GPU renderer."},
        {"low","Low","Lightweight combat and texture enhancements with minimal GPU cost."},
        {"medium","Medium","Balanced PBR materials, 3D pickups, sky, water and low ray-traced lighting."},
        {"high","High","Rich ray-traced lighting and global illumination, volumetric fog, surface relief and effects."},
        {"maximum","Maximum","Every visual enhancement at maximum quality."},
        {"arcade_original","Arcade Original","512x384, 4:3, original filtering, dither and frame cadence. The reference experience."},
        {"arcade_clean","Arcade Clean","Original cadence and 4:3, rendered at display resolution with anti-aliasing."},
        {"enhanced","Enhanced","Display resolution, widescreen, interpolated high frame rate, MSAA 4x, 16x anisotropic filtering."},
        {"enhanced_crt","Enhanced CRT","Enhanced rendering shown through the arcade-monitor CRT shader chain."},
    };
    return presets;
}
void apply_preset(PcSettings &settings,const std::string &id) {
    if(id!="custom")set_preset_options(settings,id);
    settings.preset=id;
}
bool preset_matches(const PcSettings &settings,const std::string &id) {
    if(id=="custom")return true;
    PcSettings expected=settings;set_preset_options(expected,id);expected.preset=settings.preset;
    return expected==settings;
}

// Keep applying and recognizing a tier on the same list of enhancement fields.
// Menu tiers: Off, Low, Medium, High, Maximum (plus legacy C++ enum aliases Ultra and PathTraced).
template<class Visit>
static void visit_enhancement_preset(EnhancementPreset preset,Visit visit) {
    const auto i=static_cast<size_t>(preset);
    auto field=[&](auto member,auto off,auto low,auto medium,auto high,auto maximum,auto ultra,auto traced){
        visit(member,std::array{off,low,medium,high,maximum,ultra,traced}[i]);
    };
    //                                      Off         Low         Medium      High        Maximum     Ultra       Path traced
    field(&PcSettings::anisotropy,          1u,         4u,         8u,         16u,        16u,        16u,        16u);
    field(&PcSettings::damage_reactions,    "off",      "on",       "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::projectile_feedback, "off",      "on",       "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::keep_hero_weapon,    "off",      "on",       "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::summoning_effects,   "off",      "on",       "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::death_spectacle,     "off",      "off",      "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::dismemberment,       "off",      "off",      "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::realm_atmosphere,    "off",      "off",      "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::battle_marks,        "off",      "off",      "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::ground_mist,         "off",      "off",      "off",      "on",       "on",       "on",       "on");
    field(&PcSettings::ray_traced_lighting, "off",      "off",      "low",      "high",     "ultra",    "ultra",    "ultra");
    field(&PcSettings::ray_traced_gi,       "off",      "off",      "off",      "medium",   "high",     "medium",   "high");
    field(&PcSettings::rt_world_geometry,   "nearby",   "nearby",   "nearby",   "nearby",   "nearby",   "nearby",   "nearby");
    field(&PcSettings::draw_distance,       "arcade",   "arcade",   "extended", "max",      "max",      "max",      "max");
    field(&PcSettings::volumetric_lighting, "off",      "off",      "off",      "low",      "high",     "medium",   "high");
    field(&PcSettings::god_rays,            "off",      "off",      "standard", "standard", "high",     "high",     "high");
    field(&PcSettings::path_tracing,        "off",      "off",      "off",      "off",      "off",      "off",      "ultra");
    field(&PcSettings::rt_reflections,      "off",      "off",      "off",      "standard", "high",     "standard", "high");
    // Low and Medium trace no bounce (no ray-traced GI or path tracing: the value is inert there) and keep "low" and
    // "medium", so settings saved with these columns still match them; "conservative" is light ray tracing's
    // (apply_light_ray_tracing) (2026-12-17).
    field(&PcSettings::bounce_quality,      "high",     "low",      "medium",   "high",     "high",     "high",     "high");
    field(&PcSettings::bounce_depth,        "2",        "1",        "2",        "2",        "3",        "3",        "4");
    field(&PcSettings::translucent_shadows, "off",      "off",      "low",      "low",      "high",     "high",     "high");
    field(&PcSettings::contact_shadows,     "off",      "off",      "low",      "high",     "high",     "high",     "high");
    field(&PcSettings::scene_depth_of_field,"off",      "off",      "off",      "cinematic","cinematic","cinematic","cinematic");
    field(&PcSettings::particle_quality,    "original", "original", "enhanced", "enhanced", "ultra",    "ultra",    "ultra");
    field(&PcSettings::gpu_fx,              "off",      "off",      "off",      "standard", "high",     "standard", "high");
    field(&PcSettings::special_fx,          "off",      "off",      "standard", "standard", "high",     "standard", "high");
    field(&PcSettings::decals,              "off",      "off",      "low",      "high",     "high",     "high",     "high");
    field(&PcSettings::gore,                "off",      "off",      "low",      "high",     "extreme",  "high",     "extreme");
    field(&PcSettings::material_remaster,   false,      false,      true,       true,       true,       true,       true);
    field(&PcSettings::material_model,      "original", "pbr",      "pbr",      "pbr",      "pbr",      "pbr",      "pbr");
    field(&PcSettings::pbr_texture_detail,  "original", "original", "derived",  "derived",  "derived",  "derived",  "derived");
    field(&PcSettings::material_maps,       "standard", "standard", "high",     "high",     "high",     "high",     "high");
    field(&PcSettings::parallax_relief,     "off",      "low",      "high",     "high",     "high",     "high",     "high");
    field(&PcSettings::water_quality,       "off",      "off",      "standard", "enhanced", "ultra",    "enhanced", "ultra");
    field(&PcSettings::transparent_surfaces,"original", "original", "enhanced", "enhanced", "enhanced", "enhanced", "enhanced");
    field(&PcSettings::environment_lighting,"off",      "off",      "low",      "low",      "high",     "high",     "high");
    field(&PcSettings::sky_quality,         "off",      "off",      "enhanced", "enhanced", "ultra",    "ultra",    "ultra");
    field(&PcSettings::lighting_mood,       "arcade",   "enhanced", "enhanced", "enhanced", "enhanced", "enhanced", "enhanced");
    field(&PcSettings::auto_exposure,       "off",      "on",       "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::rt_specular,         "off",      "off",      "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::living_flames,       "off",      "off",      "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::baked_light_sources, "off",      "off",      "off",      "on",       "on",       "on",       "on");
    field(&PcSettings::hero_light,          "off",      "off",      "off",      "soft",     "soft",     "soft",     "soft");
    field(&PcSettings::character_lighting,  "off",      "on",       "on",      "on",      "on",      "on",      "on");
    field(&PcSettings::surface_weathering,  "off",      "low",      "low",      "high",     "high",     "high",     "high");
    field(&PcSettings::living_fog,          "off",      "off",      "standard", "high",     "high",     "high",     "high");
    field(&PcSettings::dynamic_weather,     "off",      "off",      "standard", "standard", "high",     "high",     "high");
    field(&PcSettings::interactive_surfaces,"off",      "off",      "off",      "on",       "on",       "on",       "on");
    field(&PcSettings::geometry_detail,     "original", "original", "smoothed", "smoothed", "ultra",    "enhanced", "ultra");
    field(&PcSettings::character_models,    "arcade",   "enhanced", "enhanced", "enhanced", "enhanced", "enhanced", "enhanced");
    field(&PcSettings::hero_physics,        "on",       "on",       "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::character_shading,   "off",      "off",      "enhanced", "enhanced", "ultra",    "ultra",    "ultra");
    field(&PcSettings::pickup_models,       "off",      "off",      "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::color_grading,       "off",      "gothic",   "gothic",   "gothic",   "gothic",   "gothic",   "gothic");
    field(&PcSettings::hd_world_textures,   "original", "enhanced", "enhanced", "enhanced", "enhanced", "enhanced", "enhanced");
    field(&PcSettings::hd_hud_textures,     "original", "enhanced", "enhanced", "enhanced", "enhanced", "enhanced", "enhanced");
    // On by default and close to free, so on at every tier (Off stays equal to the default settings): choosing a preset
    // puts them back on. Motion blur (taste) and the flash / distortion / reduced-motion comfort switches are the only
    // table options no preset touches.
    field(&PcSettings::living_slimes,       "on",       "on",       "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::slime_generators,    "on",       "on",       "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::hd_movies,           "enhanced", "enhanced", "enhanced", "enhanced", "enhanced", "enhanced", "enhanced");
    field(&PcSettings::title_cinematic_camera,"on",     "on",       "on",       "on",       "on",       "on",       "on");
    field(&PcSettings::camera_smoothing,    "subtle",   "subtle",   "subtle",   "subtle",   "subtle",   "subtle",   "subtle");
}

void apply_enhancement_preset(PcSettings &settings,EnhancementPreset preset) {
    if(preset<EnhancementPreset::Off||preset>EnhancementPreset::PathTraced)return;
    visit_enhancement_preset(preset,[&](auto member,auto value){settings.*member=value;});
}

void apply_arcade_original(PcSettings &s) {
    const PcSettings mine=s;
    apply_enhancement_preset(s,EnhancementPreset::Off);
    apply_preset(s,"arcade_original");
    // start-up only / non-visual options keep the player's values (window, vsync, frame rate, audio and controls are never touched)
    s.renderer=mine.renderer;s.pixel_stats=mine.pixel_stats;s.depth_buffer=mine.depth_buffer;s.render_workers=mine.render_workers;
    s.preset=mine.preset;s.quality_source=mine.quality_source;
    s.scene_source=false;s.internal_scale=1u;s.interpolation=false;s.frame_generation="off";
    s.aa_mode="off";s.anti_aliasing="off";s.texture_filter="original";s.anisotropy=1u;s.dither="original";
    s.aspect_mode="original";s.aspect_ratio="4:3";s.widescreen=false;s.integer_scaling=false;s.ambient_light=false;
    s.hud_style="original_pixels";s.minimal_hud=false;s.hd_world_textures="original";s.hd_hud_textures="original";s.hd_movies="original";
    s.crt_preset="off";s.beam_simulation=false;s.hdr=false;
    s.gamma=1.0f;s.sharpness=0.0f;s.saturation=1.0f;s.scanline_strength=0.0f;s.brightness=0.0f;s.contrast=1.0f;
    s.colour_assist="off";s.hud_opacity=100u;
    s.motion_blur="off";s.draw_distance="arcade";s.special_fx="off";s.adaptive_quality="off";s.hardware_fog=false;
    s.title_cinematic_camera="off";s.camera_smoothing="off";s.camera_fov=100.0f;s.select_3d_models="off";s.floor_arrows="original";s.living_slimes="off";s.slime_generators="off";
    s.damage_reactions=s.projectile_feedback=s.keep_hero_weapon=s.dismemberment=s.summoning_effects="off";
    s.death_spectacle=s.realm_atmosphere=s.battle_marks=s.ground_mist=s.gore="off";
    s.audio_kill_sound="off";
}

void leave_arcade_original(PcSettings &s,const PcSettings &before) {
    if(s.scene_source)return;   // only Arcade (or a file edited by hand) turns the 3D scene renderer off
    const PcSettings base=before.scene_source?before:PcSettings{};
    PcSettings arcade=s;apply_arcade_original(arcade);
    const auto back=[&](auto... member){((s.*member==arcade.*member?void(s.*member=base.*member):void()),...);};
    using P=PcSettings;
    back(&P::internal_scale,&P::interpolation,&P::interpolation_latency,&P::frame_generation,&P::aa_mode,&P::anti_aliasing,
         &P::texture_filter,&P::dither,&P::aspect_mode,&P::aspect_ratio,&P::widescreen,&P::integer_scaling,&P::ambient_light,
         &P::hud_style,&P::minimal_hud,&P::hud_scale,&P::hud_filter,&P::hud_opacity,&P::crt_preset,&P::beam_simulation,&P::hdr,&P::gamma,
         &P::sharpness,&P::saturation,&P::scanline_strength,&P::brightness,&P::contrast,&P::colour_assist,&P::motion_blur,
         &P::adaptive_quality,&P::camera_fov,&P::floor_arrows,&P::audio_kill_sound,&P::dlss_preset,&P::hardware_fog,
         &P::arcade_slowdown,&P::select_3d_models,&P::low_latency,&P::wide_gameplay,&P::crt_source,
         &P::title_cinematic_camera);
    s.scene_source=true;
}

bool matches_arcade_original(const PcSettings &settings) {
    PcSettings probe=settings;apply_arcade_original(probe);
    return probe==settings;
}

EnhancementPreset matching_enhancement_preset(const PcSettings &settings) {
    for(auto preset:{EnhancementPreset::Off,EnhancementPreset::Low,EnhancementPreset::Medium,EnhancementPreset::High,
                     EnhancementPreset::Maximum,EnhancementPreset::Ultra,EnhancementPreset::PathTraced}){
        bool matches=true;
        visit_enhancement_preset(preset,[&](auto member,auto value){matches=matches&&settings.*member==value;});
        if(matches)return preset;
    }
    return EnhancementPreset::Custom;
}

const char *setting_status_name(SettingStatus status) {
    return status==SettingStatus::Live?"live":status==SettingStatus::Bridged?"bridged":"stored only";
}
const std::vector<SettingInfo> &setting_catalog() {
    using S=SettingStatus;
    static const char *const scene="the native scene renderer has no switch for this yet";
    static const char *const post="the presenter's CRT stage does not take this option yet (it takes the look, preset file, source and beam)";
    static const std::vector<SettingInfo> catalog={
        {"window_mode","Display","Window mode","windowed, borderless, fullscreen","windowed",S::Live,""},
        {"width","Display","Output width","320-16384","1920",S::Live,""},
        {"height","Display","Output height","240-16384","1080",S::Live,""},
        {"fullscreen_refresh","Display","Fullscreen refresh","0 (automatic), 1-1000 Hz","0",S::Live,""},
        {"aspect_mode","Display","Picture fit","original, stretch","original",S::Live,"",true},
        {"integer_scaling","Display","Integer scaling","0, 1","0",S::Live,"",true},
        {"widescreen","Display","Widescreen","0, 1","1",S::Live,"with the scene source on, switches on Apply (GDL_SCENE_ASPECT through scene_source_apply, the presenter's wide fill): the 3D view fills the display width (shape from aspect_ratio; 4:3 there means automatic) while HUD, text and the game's 2D screens keep their 4:3 size and place; off: GDL_SCENE_ASPECT=4:3, the arcade view"},
        {"ambient_light","Display","Ambient light","0, 1","1",S::Live,"the black bars beside a 4:3 picture (arcade picture, 4:3 2D screens in widescreen) get a soft, time-smoothed glow of the picture's edge colours; off: plain black bars. Picture art is never drawn outside the 4:3 area"},
        {"colour_assist","Display","Colour-blind assist","off, protanopia, deuteranopia, tritanopia","off",S::Live,"a fixed colour transform of the final picture and HUD in the presenter (runtime/colour_assist.h), tuned so the four player colours stay apart under the chosen colour vision deficiency; the game itself is unchanged"},
        {"hud_opacity","Display","HUD opacity","40-100 (percent)","100",S::Live,"the 2D layer over the 3D scene in play (scene renderer on); the game's 2D screens stay opaque"},
        {"menu_high_contrast","Display","High-contrast menu text","0, 1","0",S::Live,"brighter text and labels and a darker backdrop in the options menu"},
        {"quality_source","Display","Enhancement choice","default, detected, player","default",S::Live,"default runs the quality detection once at the first game start; detected and player never run it; a settings file written before this key existed is never detected over (main.cpp)",true},
        {"aspect_ratio","Display","Widescreen shape","4:3, 16:10, 16:9, 21:9, 32:9, auto, custom","auto",S::Live,"GDL_SCENE_ASPECT (re-read on Apply) with widescreen and the scene source on (4:3 and auto: the display's shape); wide views use the port-side cull, margin 1.15 (GDL_SCENE_CULL_MARGIN)",true},
        {"custom_aspect","Display","Custom aspect (width/height)","1.0-4.0","1.7777778",S::Live,"GDL_SCENE_ASPECT (re-read on Apply) when aspect_ratio=custom; values up to 1.3 give 4:3",true},
        {"hud_style","Display","HUD and text","original_pixels, high_res, inline","high_res",S::Live,"with the scene source on; GDL_HUD_STYLE at start, re-read on Apply"},
        {"minimal_hud","Display","Minimal HUD","0, 1","0",S::Live,"with the scene source on: in levels the arcade's bottom HUD plates are replaced by one slim strip per player in the game, centred along the bottom (the split-screen HUD)"},
        {"hud_scale","Display","HUD scaling","fit, integer","fit",S::Live,"with the scene source on; GDL_HUD_SCALE at start, re-read on Apply",true},
        {"hud_filter","Display","HUD filter (fit)","sharp, nearest","sharp",S::Live,"with the scene source on; GDL_HUD_FILTER at start, re-read on Apply",true},
        {"safe_area","Display","Legacy widescreen play area","0.5-1.0","1",S::Stored,"Retained for old settings files. Gameplay movement and enemy activation always use the arcade's 4:3 limits."},
        {"wide_activation","Display","Legacy widescreen gameplay","0, 1","0",S::Stored,"Retained for old settings files (replaced by wide_gameplay); not read."},
        {"wide_gameplay","Display","Widescreen gameplay","0, 1","1",S::Live,"GDL_WIDE_ACTIVATION (live on Apply) with widescreen on and a view wider than 4:3: the game's own 4:3 screen rules follow the drawn view's aspect: enemies and generators activate, AI sees and aim assist targets across the whole wide view, placed creatures appear in the side bands (reach widened sideways only, never in depth), players walk to the wide screen edges and the camera fits them to the wide width (runtime/widescreen_gameplay.cpp, docs/widescreen_gameplay.md); off: the arcade's 4:3 rules"},
        {"ui_scale","Display","Interface size","0.75-2.0","1",S::Live,""},
        {"show_performance","Display","Performance overlay","0, 1","0",S::Live,""},
        {"pause_unfocused","Display","Pause when unfocused","0, 1","0",S::Live,""},
        {"update_check","Display","Check for updates","0, 1","1",S::Live,"once per run on the title screen; shows a small 'Update available' note only when a newer release is published, silent otherwise"},
        {"fast_loading","Display","Fast loading","0, 1","1",S::Live,"On by default. Keeps the route map up for at least three seconds and lets the announcer finish, then skips the level intro and speeds up remaining loading. Sound fades out and back in over 30 ms at each transition. Off keeps arcade timing and level intros. Changes take effect immediately. Disabled online, in stock arcade view (F10), in attract demos, during input replays and while paused. Story movies and gameplay keep their original timing."},
        {"skip_boot","Display","Skip start-up screens","0, 1","1",S::Live,"applies at the next start or board reset; skip intro pages through arcade inputs, then fade into the first attract gameplay"},
        {"renderer","Advanced","Renderer","software, gpu_exact, gpu_fast","gpu_fast",S::Bridged,"GDL_RENDERER and GDL_RENDER_EXACT; read once, so a change applies at the next start",true},
        {"internal_scale","Advanced","Internal resolution","1-8 (multiples of 512x384), 0 (match output)","0",S::Bridged,"GDL_RENDER_SCALE for gpu_fast; gpu_exact and software always render 1x",true},
        {"pixel_stats","Advanced","Pixel statistics registers","fast, exact","fast",S::Bridged,"GDL_RENDER_STATS for the GPU renderers; read once, so a change applies at the next start",true},
        {"depth_buffer","Advanced","Depth buffer above 1x","auto, 16bit","auto",S::Bridged,"GDL_RENDER_DEPTH for gpu_fast; read once, so a change applies at the next start",true},
        {"texture_filter","Advanced","Texture filtering","original, bilinear, trilinear, anisotropic","original",S::Stored,"no renderer takes a filter override yet"},
        {"anisotropy","Surfaces","Anisotropic filtering","1, 2, 4, 8, 16","1",S::Live,"native scenes filter on the GPU and retain original arcade sampling in the auxiliary framebuffer; without native scenes this controls software filtering"},
        {"dither","Advanced","16-bit dither and banding","original, off","original",S::Stored,scene},
        {"hardware_fog","Advanced","Hardware fog fade","0, 1","0",S::Stored,"the fog fade is not implemented in either renderer yet"},
        {"arcade_slowdown","Advanced","Arcade slowdown under load","0, 1","1",S::Stored,"the port always keeps the arcade timing; there is no switch yet"},
        {"render_workers","Advanced","Software renderer workers","0 (automatic), 1-8","0",S::Live,"",true},
        {"ray_traced_lighting","Lighting","Ray-traced lighting","off, low, medium, high, ultra","off",S::Live,"GDL_SCENE_RT with the native scene renderer; dynamic direct light, emissive effects, shadows, ambient occlusion, reflections and denoising. Needs DXR 1.1. Switches on Apply."},
        {"ray_traced_gi","Lighting","Ray-traced global illumination","off, low, medium, high","off",S::Live,"GDL_SCENE_RT_GI. Hardware-traced indirect diffuse light on the native scene renderer, independent of direct RT. Medium adds a sample. High adds a second bounce."},
        {"rt_world_geometry","Lighting","World geometry in ray tracing","off, nearby, full","nearby",S::Live,"GDL_SCENE_RT_WORLD (GDL_SCENE_RT_WORLD_RADIUS sets the nearby radius, 20-5000 world units, default 140). Which level geometry joins the ray-traced scene: off (what the game drew plus a few remembered props), nearby (the level around the camera: about +0.4 ms and +82 MB on an RTX 4090 at 1440p), full (the whole level: about +0.7 ms and +212 MB). Inert while ray-traced lighting and global illumination are both off.",true},
        {"draw_distance","Surfaces","Draw distance","arcade, extended, max","arcade",S::Live,"GDL_SCENE_DRAW_DISTANCE (arcade, extended, max). Scene renderer only; the game's own culling, spawning and AI are never changed. Arcade: the game's cull. Extended: objects are kept 25 percent beyond the edges of the view so nothing appears at the screen edge during camera moves or between interpolated frames, and level fog reaches 2.5 times farther. Max: 35 percent margin, the finest LOD and no draw-distance limit for every object, and the fog wall becomes a soft exponential haze in the level's fog colour. No object record of the game sets a draw distance or a second LOD and only the forest realm uses fog, so the visible change is the fog there and the screen edges in motion; cost below 0.1 ms. Changing it recreates the scene renderer on Apply."},
        {"path_tracing","Lighting","Path tracing","off, low, medium, high, ultra","off",S::Live,"GDL_SCENE_PT (off, low, medium, high, ultra; on = medium). Light sampled as area lights (every torch, lava pool, rune, gem, spell and emissive surface) with bounce rays ending in a world-space radiance cache. While on it supersedes the ray-traced global illumination tier (the saved GI value is kept); ray-traced lighting still selects key-light shadows and ambient occlusion and may be off. DLSS Ray Reconstruction takes over the denoising when active. Needs DXR 1.1 and the native scene renderer; the sample budget adapts to the measured GPU time (about 2.5 / 4 / 6 ms at 1440p on low / medium / high); 16 MB of video memory. A change from or to off recreates the scene renderer on Apply."},
        {"bounce_quality","Lighting","Bounce lighting quality","off, conservative, low, medium, high","high",S::Live,"GDL_SCENE_BOUNCE_QUALITY (0 off, 4 conservative, 1 low, 2 medium, 3 high). Scales the ray-traced bounce: how many diffuse bounce rays each sample casts and how fast the world-space light cache updates. Off drops the bounce (direct ray-traced light and shadows stay); conservative keeps a subtle, stable bounce with one short ray, a slower cache and two thirds of the strength (least GPU cost, no light leaking through thin walls); low is the cheapest full-strength bounce, high is the full tier. The performance knob for global illumination and path tracing; inert without a ray-traced scene."},
        {"bounce_depth","Lighting","Bounce depth","1, 2, 3, 4","2",S::Live,"GDL_SCENE_BOUNCE_DEPTH (1-4). How many indirect bounces the path-tracing light cache carries (1 = one bounce, 4 = deepest); more bounces cost more rays per cache cell and light the scene more fully. Inert without path tracing."},
        {"translucent_shadows","Lighting","Translucent shadows","off, low, high","off",S::Live,"GDL_SCENE_TRANSLUCENT_SHADOWS (off, low, high). Water, glass, fading and smoke cards join the ray-traced shadows as partial occluders: light passing through them is attenuated by their own transmittance instead of being ignored. Low keeps more light, high casts a deeper shadow. Inert without ray-traced lighting."},
        {"delit_albedo","Lighting","De-lit textures (ray tracing)","off, auto, strong","auto",S::Live,"GDL_SCENE_DELIT (off, auto, strong). With ray-traced lighting, ray-traced GI or path tracing on, opaque surfaces use a copy of their texture with the painted light, occlusion and highlights taken out (made at load from the game's own textures; nothing is stored), so the traced light is not counted twice; light-mapped surfaces take the traced light only where their baked light leaves room. Strong removes more and includes characters. Inert without ray tracing (the arcade textures are untouched). A change recreates the scene renderer on Apply.",true},
        {"contact_shadows","Lighting","Contact shadows","off, low, high","off",S::Live,"GDL_SCENE_CONTACT_SHADOWS (off, low, high). Contact shadows and occlusion on characters, props and the ground around them: ray traced while ray-traced lighting is on (low about 0.1 ms, high 0.15 ms at 1440p on an RTX 4090), otherwise screen space (0.1 / 0.2 ms; single-sample pictures only, so not with MSAA). Works with and without ray tracing. Changing it recreates the scene renderer on Apply."},
        {"rt_shadow_lights","Lighting","Shadow-casting lights","1, 2, 3, 4, 6, 8, 12, 16","4",S::Live,"GDL_SCENE_RT_SHADOW_LIGHTS (1-16). With ray-traced lighting or path tracing: the brightest scene lights at each spot (torches, braziers, lava, spells, effect lights) that cast their own shadow every frame, so a character between several torches throws one shadow per torch; the other lights share one sampled shadow. Each step costs one shadow ray per pixel. While ray-traced lighting is on, the game's round blob shadows under characters, enemies and items are left out: the traced shadows replace them. Changing it recreates the scene renderer on Apply.",true},
        {"volumetric_lighting","Lighting","Volumetric fog","off, low, medium, high","off",S::Live,"GDL_SCENE_RT_VOLUMETRICS (off, low, medium, high; the legacy GDL_SCENE_VOLUMETRICS 0/1/2 is sent too: medium reads as low there). Fog and haze that the scene's real lights shine through (torch halos, lava glow, dust in sunlight, shafts through gaps), inside the game's own fog, never hiding enemies or hazards; low is the cheapest grid, high the finest (about 0.05 / 0.1 / 0.3 ms on an RTX 4090). Sent as off unless ray-traced lighting or global illumination is on. Older files with off, low or high load unchanged. Changing it recreates the scene renderer on Apply."},
        {"camera_smoothing","Graphics","Camera smoothing","off, subtle, smooth","subtle",S::Live,"The displayed camera follows the game's own camera through a critically damped spring, so starts, stops and the arcade's 30 Hz camera steps ease; pull-backs follow more slowly than the pan; the lag is limited and camera cuts snap. Scene renderer with frame interpolation only; presentation only (runtime/scene_render/player_camera.h)."},
        {"camera_stick","Graphics","Right stick camera","on, off","on",S::Live,"Right stick forward / back dollies the camera closer / further (1.6x to 0.4x; constant FOV, remembered per hero), left / right slides it sideways and returns to centre on release. Presentation only: never affects enemy spawning. Scene renderer only (runtime/scene_render/player_camera.h)."},
        {"camera_fov","Graphics","Field of view","70-130 (percent)","100",S::Live,"Scales the displayed field of view around the game's default (100% centre). Presentation only: never affects enemy spawning. Scene renderer only (runtime/scene_render/player_camera.h)."},
        {"title_cinematic_camera","Graphics","Cinematic title camera","on, off","on",S::Live,"GDL_SCENE_TITLE_CAMERA (1, 0). While the title screen is shown over the attract sequence, the 3D scene behind it slowly drifts (push-in, slight parallax and sway), with a warm grade and a soft background. Presentation only: the game, its camera and its culling are unchanged, the drift stays inside what the arcade drew, restarts at the attract's camera cuts, and eases back in 0.5 s for Start Game, other screens and gameplay. HUD, logo and menus stay fixed. Needs the native scene renderer.",true},
        {"scene_depth_of_field","Lighting","Depth of field","off, cinematic","off",S::Live,"GDL_SCENE_DOF. Cinematic applies a restrained depth-dependent finish only outside player-controlled level play; HUD and text remain separate."},
        {"particle_quality","Effects","Particles and fluid effects","original, enhanced, ultra","original",S::Live,"GDL_SCENE_PARTICLES. Enhanced softens captured particle coverage on the GPU; Ultra adds a bounded additive emissive lift. Original preserves the exact captured effect."},
        {"gpu_fx","Effects","GPU smoke and fire","off, standard, high","off",S::Live,"GDL_SCENE_GPU_FX (0, 1, 2). Smoke, flames, embers and spell wisps simulated on the graphics card, lit by the scene's lights, starting where the game's own effects start (timing stays the game's). Standard: smoke, flames and embers; high: about three times the particles, spell wisps, and the simulated flame replaces the flat flame picture of torches and braziers. Needs the native scene renderer. Cost on an RTX 4090 at 1440p: 0.01-0.04 ms for recorded scenes, 0.6 ms with the particle pool full; about 1 MB of video memory. Changing it recreates the scene renderer on Apply."},
        {"decals","Effects","Projected decals","off, low, high","off",S::Live,"GDL_SCENE_DECALS (0, 1, 2). Scorch marks, cracks, blood, acid, frost and rune glows that stay where an impact happened, and wet footprints after walking through blood, projected onto floors and walls, fading with time and distance. Low keeps up to 64 marks, high up to 192. Never drawn over the HUD. With decals on they replace the flat floor ellipses of the persistent battle marks. Needs the native scene renderer. Cost on an RTX 4090 at 1440p: 0.002-0.04 ms for recorded scenes, 0.6 ms with 74 large overlapping decals. Changing it recreates the scene renderer on Apply."},
        {"special_fx","Effects","Special attack effects","off, standard, high","off",S::Live,"GDL_SCENE_SPECIAL_FX (0, 1, 2). Turbo attacks, team combos, magic, shots and power-ups get light and glow taken from their own art: the hot core of each additive effect lifts towards white-hot and fades softly where it meets the floor, and each effect lights the walls and floor around it. Every original effect still draws with its own shape and timing; one budget per weight class keeps four players readable. Standard: unshadowed lights; high: brighter, and the nearest four lights cast ray-traced shadows (with ray-traced lighting). Never changes gameplay. Needs the native scene renderer. Changing it recreates the scene renderer on Apply."},
        {"special_fx_flash","Effects","Special effect flashes","on, off","on",S::Live,"GDL_SCENE_SPFX_FLASH (1, 0). Storm lightning and the short screen flash, camera kick and stop-time tint of heavy special attacks. Off with reduced motion."},
        {"special_fx_distortion","Effects","Special effect distortion","on, off","on",S::Live,"GDL_SCENE_SPFX_DISTORTION (1, 0). Heat haze, shockwave rings and the invisibility shimmer of special attacks. Off with reduced motion."},
        {"reduced_motion","Effects","Reduced motion","off, on","off",S::Live,"GDL_SCENE_REDUCED_MOTION (0, 1). Turns off storm flashes and the flashes, camera kick, stop-time tint and distortion of special attacks."},
        {"damage_reactions","Effects","Damage reactions","off, on","off",S::Live,"Elemental hit flashes and impact sparks."},
        {"projectile_feedback","Effects","Projectile feedback","off, on","off",S::Live,"Weapon trails, spell impacts, powerup pulses and combat sounds.",true},
        {"keep_hero_weapon","Effects","Hero weapon with power-ups","off, on","off",S::Live,"While a weapon power-up (super shot, hammer, boss gauntlet) is active the arcade hides the hero's own weapon. On keeps it drawn beside the power-up weapon. Rendering only; gameplay never changes. Needs the native scene renderer."},
        {"summoning_effects","Effects","Summoning effects","off, on","off",S::Live,"Enemy generators glow, pulse and draw in embers as their next spawn charges, and creatures materialise in a burst of light with a ground shockwave. Rendering only; gameplay never changes. Needs the native scene renderer."},
        {"death_spectacle","Effects","Spectacular deaths","off, on","off",S::Live,"Elemental death bursts with flying enemy-specific debris."},
        {"dismemberment","Effects","Dismemberment","off, on","off",S::Live,"Break enemies into their real body parts even when Blood & Guts is off. Requires the native scene renderer."},
        {"realm_atmosphere","Surfaces","Realm atmosphere","off, on","off",S::Live,"Give the air and mist a distinct palette based on the realm and its original lighting.",true},
        {"battle_marks","Effects","Persistent battle marks","off, on","off",S::Live,"Keep impact stains, ash and residue on the floor through the level.",true},
        {"floor_arrows","Effects","Floor guide arrows","smooth, original","smooth",S::Live,"GDL_SCENE_ARROWS. The red arrows on the floor that point the way. Original plays the arcade's wipe-on animation, in which sections of each arrow blink out and fill back in; Smooth keeps the arrow whole. Needs the native scene renderer.",true},
        {"living_slimes","Effects","Living slimes","off, on","on",S::Live,"GDL_SCENE_SLIME. The small floor slimes become wet, translucent, glowing goo with a lobed outline, a wet glint and rim that read at the play camera, a contact shadow and green glow on the floor, a glossy trail that dries in a few seconds, and a puddle that soaks into the floor when one dies. Green-barrel acid pools get the same goo surface. Rendering only. Needs the native scene renderer. Changing it recreates the scene renderer on Apply."},
        {"slime_generators","Effects","Slime generators","off, on","on",S::Live,"GDL_SCENE_SLIME_SPAWNERS. The generators of the slimes become bubbling goo bowls, wet shells and goo-soaked nests that breathe, pulse before a spawn and stain the floor; a broken one leaves a goo puddle. Rendering only. Needs the native scene renderer. Changing it recreates the scene renderer on Apply."},
        {"ground_mist","Surfaces","Layered ground mist","off, on","off",S::Live,"Animated world-space fog gathers near the floor in two layers.",true},
        {"gore","Effects","Blood & Guts","off, low, medium, high, extreme, carnage","off",S::Live,"GDL_SCENE_GORE. Every active level includes dismemberment and anatomy-specific remains. Higher levels increase chunks and spray. Carnage adds overkill variants and extended aftermath. Body stains fade over 30 seconds. Gameplay is unchanged."},
        {"material_model","Surfaces","Material model","original, pbr","original",S::Live,"GDL_SCENE_MATERIALS. Original preserves the captured arcade material response; PBR uses physically based diffuse and specular response without changing geometry."},
        {"material_remaster","Surfaces","Material remaster","0, 1","0",S::Live,"Reconstructs textured surfaces and effect highlights on the native scene renderer (GDL_SCENE_MATERIALS / GDL_SCENE_PBR_TEXTURES, re-read on Apply).",true},
        {"pbr_texture_detail","Surfaces","PBR texture detail","original, derived","original",S::Live,"GDL_SCENE_PBR_TEXTURES. Derived locally reconstructs bounded normal, roughness and emissive detail from captured texels; it adds GPU texture samples and is intended for the PBR material model.",true},
        {"material_maps","Surfaces","Authored material maps","off, standard, high","standard",S::Live,"GDL_SCENE_MATERIAL_MAPS (GDL_SCENE_MATERIAL_PACK names another pack folder). Hand-tuned normal, roughness, metal, height and emissive maps from the optional materials pack (materials/materials.gdlmat beside the program) for stone, wood, metal, gold, water, lava, gems and runes; a texture the pack does not list keeps the derived look. Standard keeps maps up to 128 pixels (96 MB budget), High keeps them at full size (256 MB). Inert unless the PBR material model is on. Changing it recreates the scene renderer on Apply.",true},
        {"parallax_relief","Surfaces","Surface relief","off, low, high","off",S::Live,"GDL_SCENE_PARALLAX_RELIEF (off, low, high). Real depth for flat stone, brick, tile, timber and ground: joints, cracks and carved detail that shift with the viewing angle, with self-shadowing. High adds true displacement of close walls and floors. Uses the height maps of the authored material pack where there are any (needs the PBR model and material maps); stone without maps gets a cautious relief derived from the texture, and High has no displacement there. Characters, cloth, metal, foliage, particles and the HUD are never touched. Low costs 0.1-0.4 ms on an RTX 4090 in stone-heavy scenes, high about twice that. Changing it recreates the scene renderer on Apply."},
        {"water_quality","Water","Water","off, standard, enhanced, ultra","off",S::Live,"GDL_SCENE_WATER_QUALITY (off, standard, enhanced, ultra). Standard and above render a mirrored view of nearby scenery and characters on flat water. Waves distort the reflections and the view of the bottom. Water deepens in colour with depth, with foam along shores and caustics on the bottom. Ultra also traces reflection and refraction rays when ray-traced lighting is on. This setting also controls river flow, lava and glossy ice. Enabling it switches MSAA off and keeps the selected upscaler. The cost depends on how much geometry the water reflects. Changing it recreates the scene renderer on Apply."},
        {"transparent_surfaces","Surfaces","Transparent surfaces","original, enhanced","original",S::Live,"GDL_SCENE_TRANSPARENCY. Enhanced adds screen-space refraction, absorption and Fresnel reflection for classified water and glass while Original preserves captured blend behavior.",true},
        {"environment_lighting","Lighting","Environment lighting","off, low, high","off",S::Live,"GDL_SCENE_ENVIRONMENT. Low adds restrained per-scene sky/ground material and reflection fill; High adds a stronger bounded response. Off keeps the captured lighting response."},
        {"sky_quality","Water","Sky and atmosphere","off, enhanced, ultra","off",S::Live,"GDL_SCENE_SKY (off, enhanced, ultra). Takes each level's sky colours from its own backdrop art: smooth, de-banded distant backdrops, height fog and aerial perspective so distant scenery fades into its horizon, an authored sun or moon per realm with glare, a high cloud layer, and that sky lighting ray-traced and environment lighting. Ultra adds ray-marched cloud banks over the void of the sky levels. Indoor levels get no sky. Off is the arcade picture."},
        {"lighting_mood","Lighting","World lighting & colour","arcade, enhanced","arcade",S::Live,"GDL_SCENE_LIGHTING_MOOD (arcade, enhanced). Compresses the baked fill light per stage and boss arena for a dark gothic fantasy look; actors keep their key light (docs/NEXTGEN_OPTIONS_relight.md)."},
        {"auto_exposure","Lighting","Auto exposure","off, on","off",S::Live,"GDL_SCENE_AUTO_EXPOSURE (off, on). Histogram exposure of the 3D picture, white-preserving tone curve, bloom of real intensities; limits follow the lighting mood (docs/NEXTGEN_OPTIONS_exposure.md). Follows lighting_mood since the single world style (Arcade | Enhanced): the stored value is not read.",true},
        {"rt_specular","Lighting","Ray-traced highlights","off, on","off",S::Live,"GDL_SCENE_RT_SPECULAR (off, on). GGX highlight of each traced light on the material's roughness and metal; needs ray-traced lighting."},
        {"baked_light_sources","Lighting","Level light sources","off, on","off",S::Live,"GDL_SCENE_BAKED_LIGHTS (off, on). Light pools of the level's light maps become shadowed lights; daylight pools are left out (docs/NEXTGEN_OPTIONS_lights.md)."},
        {"hero_light","Lighting","Hero light","off, soft, strong","off",S::Live,"GDL_SCENE_HERO_LIGHT (off, soft, strong). A class-tinted light carried by each hero; strength follows the lighting mood."},
        {"character_lighting","Lighting","Character lighting","off, on","on",S::Live,"GDL_SCENE_CHARACTER_LIGHTING. Adapt fitted hero lighting to the background with soft mist, highlights and light spill."},
        {"living_flames","Lighting","Living flames","off, on","off",S::Live,"GDL_SCENE_LIVING_FLAMES (off, on). Torch-class lights flicker and move their shadows; lava, lamps and spells stay steady."},
        {"rt_reflections","Lighting","Ray-traced glossy reflections","off, standard, high","off",S::Live,"GDL_SCENE_RT_REFLECTIONS (off, standard, high). Dedicated GGX VNDF specular ray-traced reflection pass on wet stone, puddles, marble, ice and metal armour with roughness-adaptive bilateral denoising. Needs ray-traced lighting."},
        {"god_rays","Lighting","Volumetric god rays","off, standard, high","off",S::Live,"GDL_SCENE_GOD_RAYS (off, standard, high). Shadowed volumetric sun and moon crepuscular light shafts through arches, columns and mist across outdoor and vaulted stages."},
        {"living_fog","Water","Living fog","off, standard, high","off",S::Live,"GDL_SCENE_LIVING_FOG (off, standard, high). Drifting volumetric air and a ground mist that lies on the floor, pools in pits, parts round heroes and blasts and glows in the scene's light; with or without ray tracing; replaces the layered ground mist while on (docs/NEXTGEN_OPTIONS_fog.md)."},
        {"dynamic_weather","Surfaces","Dynamic realm weather","off, standard, high","off",S::Live,"GDL_SCENE_WEATHER (off, standard, high). Wind-driven rain, snow, ash and sand, moving cloud shadows and lightning. Enable sky for storm clouds and surface weathering for wet stone, ripples and runoff."},
        {"interactive_surfaces","Surfaces","Interactive water & trails","off, on","off",S::Live,"GDL_SCENE_INTERACTIVE_SURFACES (off, on). 2D world-anchored wave-equation water and puddle ripples driven by heroes, enemies and impacts, plus recessed persistent boot trails in snow, sand and mud."},
        {"surface_weathering","Surfaces","Surface weathering","off, low, high","off",S::Live,"GDL_SCENE_WEATHERING (off, low, high). World-space grime, damp, puddles, moss, dust and frost on the light-mapped world; characters, pickups, liquids and glowing surfaces are left alone (docs/NEXTGEN_OPTIONS_weathering.md)."},
        {"geometry_detail","Surfaces","Geometry detail","original, smoothed, enhanced, ultra","original",S::Live,"GDL_SCENE_GEOMETRY (0, 1, 2, 3). Original uses the exact triangle list, Smoothed refines the silhouettes of the models that carry normals. Enhanced and Ultra also draw round what the arcade built from a few flat plates (barrels, pillars, monsters, the ground), with even baked light; GDL_SCENE_ROUND=0 leaves that out. Ultra adds adaptive GPU PN-triangle tessellation and high-budget surface displacement. Collision and gameplay stay unchanged."},
        {"character_models","Surfaces","Character models & textures","arcade, enhanced","enhanced",S::Live,"GDL_HD_HEROES (0, 1). Draws playable heroes with the fitted high-detail 3D models and animated cloth, hair and weapons instead of the original arcade meshes, in play and on the character select screen. Shown in the menu as Default (arcade) and New (enhanced). Arcade keeps the original low-poly models, animation and outfit textures, whatever HD world textures says. Gameplay collision and ray-tracing proxies stay unchanged. Switches on Apply."},
        {"hero_physics","Surfaces","Cloth & hair physics","on, off","on",S::Live,"GDL_SCENE_HERO_PHYSICS (0, 1). Capes, skirts, robes, hair and beards of the enhanced heroes swing, flow and react to wind and movement. The full solve runs 30 times a game second and every rendered frame in between carries the mesh with its bones, so the cost no longer grows with the frame rate. Off: they follow the body rigidly and nothing is simulated (runtime/scene_render/hero_physics_signal.h)."},
        {"character_shading","Surfaces","Character shading","off, enhanced, ultra","off",S::Live,"GDL_SCENE_CHARACTER_SHADING (off, enhanced, ultra). Heroes, enemies and bosses get a shading model per painted region instead of one generic surface: skin with soft scattering past the shadow line, metal armour with sharp highlights and reflections, cloth with a soft sheen, hair and fur with strand highlights, leather, and gems that glint (Ultra). A rim light follows the scene light and keeps characters readable in dark dungeons. Works with ray-traced lighting on or off. Costs under 0.1 ms on an RTX 4090 at 1440p; changing it recreates the scene renderer on Apply."},
        {"pickup_models","Surfaces","3D pickups","off, on","off",S::Live,"GDL_SCENE_PROPS (0, 1). Keys, apples and the hammer power-up are drawn as textured 3D models instead of the arcade's flat picture cards: gold, fruit skin, steel and wood with their own normal, roughness and metal maps, lit by the game's lights, casting and receiving ray-traced and path-traced light. They stand where the card stood, at its size, and turn like it. Other pickups keep their cards. Keys, food, bottles and the time and invulnerability icons carry a glint (a light sweep over the model, four-ray sparkles and a few drifting motes) so they stand out on a dark floor. Pickup behaviour is unchanged. No measurable cost on an RTX 4090; changing it recreates the scene renderer on Apply."},
        {"color_grading","Post & HDR","Cinematic colour grading","off, subtle, gothic","off",S::Live,"GDL_SCENE_COLOR_GRADING (off, subtle, gothic). Per-realm dark gothic fantasy SDR split-toning and filmic contrast applied to 3D gameplay only. Never touches the HUD, text or menus. Follows lighting_mood since the single world style (Arcade | Enhanced): the stored value is not read.",true},
        {"select_3d_models","Surfaces","3D heroes on select screen (no longer a choice)","off, on","off",S::Stored,"the select screen always shows the 3D heroes with the 3D scene renderer, new or arcade as character_models says, and the arcade's painted ones without it"},
        {"hd_world_textures","Surfaces","HD world textures","original, enhanced","original",S::Live,"GDL_HD_TEXTURES (0, 1). Uses bundled redrawn character outfits (heroes only with character_models=enhanced) and the optional hd_textures pack for terrain, buildings and props. Unlisted textures keep their arcade art. Switches on Apply."},
        {"hd_movies","Surfaces","HD cinematics","enhanced, original","enhanced",S::Live,"Shows the cinematics upscaled offline with SeedVR2-7B (optional hd_movies pack beside the program) in the 4:3 picture, with the game's own timing, fades and soundtrack; text the game prints over a movie stays the original. Original shows the arcade's 256 x 256 frames. Inert without the pack. The pack holds only derived art; the game still reads the player's own data. Arcade Original preset: original."},
        {"hd_hud_textures","Surfaces","HD HUD textures","original, enhanced","original",S::Live,"GDL_HD_HUD (0, 1). Replaces the HUD's frames, panels, icons and lettering with the 4x enhanced images of the optional hd_hud pack beside the program, when the HUD is drawn at output resolution (HUD and text: High resolution or Inside the 3D picture); Original arcade pixels always keeps the arcade texels. A texture the pack does not list keeps the original. Inert without the pack. The pack holds only derived art; the game still reads the player's own data. Switches on Apply."},
        {"scene_source","Advanced","Native scene renderer (source B)","0, 1","1",S::Bridged,"GDL_SCENE_SOURCE; draws the 3D view from captured scenes at output resolution; falls back to the arcade picture on system screens",true},
        {"scaling_filter","Post & HDR","Scaling filter","nearest, linear, sharp","linear",S::Live,"",true},
        {"anti_aliasing","Post & HDR","Post-process smoothing (FXAA)","off, fxaa, fxaa_high","off",S::Stored,"the Direct3D 12 presenter has no FXAA pass; acts only with GDL_PRESENTER=sdl"},
        {"gamma","Post & HDR","Gamma","0.5-2.5","1",S::Live,""},
        {"sharpness","Post & HDR","Sharpening","0-1","0",S::Live,"",true},
        {"saturation","Post & HDR","Saturation","0-2","1",S::Live,"",true},
        {"brightness","Post & HDR","Brightness","-1-1","0",S::Live,"",true},
        {"contrast","Post & HDR","Contrast","0-2","1",S::Live,"",true},
        {"aa_mode","Graphics","Anti-aliasing and upscaler","off, msaa2, msaa4, msaa8, dlaa, dlss_quality, dlss_balanced, dlss_performance, dlss_ultra_performance, fsr_native, fsr_quality, fsr_balanced, fsr_performance, fsr_ultra_performance, xess_native, xess_ultra_quality, xess_quality, xess_balanced, xess_performance","off",S::Live,"MSAA and upscalers switch on Apply in the native 3D renderer. Choosing MSAA in Options switches off ray-traced lighting and global illumination; water above off switches MSAA off, and MSAA is not used on levels that have water. If the GPU cannot use the requested sample count, the renderer uses a lower supported count."},
        {"dlss_preset","Advanced","DLSS / DLAA preset","auto, j, k, l, m","auto",S::Live,"GDL_DLSS_PRESET at start (with a DLSS or DLAA choice), re-read on Apply",true},
        {"interpolation","Graphics","Interpolated frame rate","0, 1","1",S::Live,"GDL_SCENE_INTERPOLATE with the scene source on, re-read on Apply (request_scene): in-between frames from the game's 30 up to the frame rate; off with render_cap=30 (Original); game logic keeps its own cadence",true},
        {"motion_blur","Graphics","Motion blur","off, low, high","off",S::Live,"GDL_MOTION_BLUR. A step of the upscale stage, from the scene renderer's own object and camera motion: low is a light smear (35% shutter, at most 1.2% of the picture height), high a 180 degree shutter (2.5%). Depth aware, never on the HUD, text or menus, never across a camera cut, sharp while paused. Needs the native scene renderer. Costs 0.2-0.5 ms of GPU time at 4K. Takes effect on the next frame.",true},
        {"interpolation_latency","Advanced","Interpolation latency","automatic, smoothest","automatic",S::Bridged,"GDL_SCENE_LATENCY: 0 (automatic) or 3 fields (smoothest)",true},
        {"frame_generation","Graphics","Frame generation (DLSS / FSR)","off, dlss_g, fsr_fg","off",S::Live,"GDL_FRAMEGEN; DLSS-G switches on Apply (Streamline is started with its frame-generation feature at every window start), FSR frame generation at the next swap-chain change. Suspended in menus, movies, loading, pause and on frames without depth and motion; not available with beam simulation; DLSS-G needs window focus"},
        {"low_latency","Graphics","NVIDIA Reflex","0, 1","0",S::Live,"GDL_REFLEX: Reflex low-latency mode through Streamline; on whenever DLSS-G runs"},
        {"vsync","Display","VSync","0, 1","1",S::Live,""},
        {"vrr","Advanced","Variable refresh rate pacing","0, 1","1",S::Live,"with VSync off, each picture is presented the moment it is ready",true},
        {"render_cap","Display","Frame rate","30 (Original), 60, 90, 120, 144, 165, 180, 240, 360, 0 (uncapped)","0",S::Live,"caps presentation; the game logic always runs at the arcade's 30. 30 is the arcade's own picture rate (no interpolation or frame generation); a file's other value 1-1000 reads as the nearest choice"},
        {"crt_preset","Post & HDR","CRT Shader","off, custom, arcade_cabinet, consumer_tv, clean, royale, kurozumi, guest, guest_hd, lottes, zfast","off",S::Live,"GDL_CRT at start, re-read on Apply; a preset compiles in the background (0.2-1 s)"},
        {"crt_preset_path","Post & HDR","User preset file (.slangp)","path","(empty)",S::Live,"GDL_CRT_PRESET with crt_preset=custom",true},
        {"crt_source","Post & HDR","CRT source image","native, high_res, as_is","native",S::Live,"GDL_CRT_SOURCE with a CRT look or the beam on",true},
        {"crt_corner_radius","Post & HDR","Rounded corners","0-0.5 (of the picture height)","0",S::Stored,post},
        {"crt_bezel","Post & HDR","Plain bezel","0, 1","0",S::Stored,post},
        {"crt_param.NAME","Post & HDR","Preset parameter override","a number per parameter","(none)",S::Stored,post},
        {"crt_hot_reload","Post & HDR","Reload the preset when its files change (developer)","0, 1","0",S::Stored,post},
        {"scanline_strength","Post & HDR","Simple scanlines","0-0.8","0",S::Live,"",true},
        {"hdr","Post & HDR","HDR output","0, 1","0",S::Live,"HDR10 swap chain when Windows HDR is on for the display; otherwise SDR with the reason (docs/gpu_live.md Round 5)"},
        {"hdr_paper_white","Post & HDR","HDR paper white","80-500 nits","200",S::Live,""},
        {"hdr_peak","Post & HDR","HDR peak brightness","400-10000 nits","1000",S::Live,""},
        {"hdr_sdr_decode","Post & HDR","SDR decoding for HDR","gamma22, srgb","gamma22",S::Live,"",true},
        {"joystick_mode","Controls","Arcade stick type","8way, 49way","8way",S::Live,"a change made while the game runs applies at the next start",true},
        {"console_saves","Play style","Save progress automatically","0, 1","1",S::Live,"heroes in a level are saved with the game's own commit (PassportPlayerCommit) every minute, when the pause menu opens and when the window closes; the save files are written within 2 s of a change (docs/console_play.md)"},
        {"free_play","Play style","Free play","0, 1","1",S::Live,"holds the I/O ASIC free-play bit (0x8020E214 bit 0): starting, joining and continuing need no coins; off: the operator's pricing (coins); local play only"},
        {"arcade_health_drain","Arcade","Health drain","cabinet, off, slow, normal, fast","cabinet",S::Live,"Passive health loss for all local players. Off keeps combat damage."},
        {"arcade_difficulty","Arcade","Difficulty","cabinet, 1, 2, 3, 4, 5, 6, 7, 8","cabinet",S::Live,"Base difficulty before realm adjustments."},
        {"arcade_health_per_credit","Arcade","Health per credit","cabinet, 300, 400, 500, 600, 700, 800, 900, 1000","cabinet",S::Live,"Health for each credit or top-up, including gold purchases."},
        {"arcade_blood","Arcade","Arcade blood","cabinet, on, off","cabinet",S::Live,"Original blood effects, independent of enhanced gore."},
        {"arcade_reduce_hints","Arcade","Reduce hints","cabinet, off, on","cabinet",S::Live,"Skip optional arcade hints."},
        {"arcade_codes","Arcade","Codes enabled","cabinet, none, some, all","cabinet",S::Live,"Cabinet secret code policy."},
        {"arcade_attract_audio","Arcade","Attract audio","cabinet, never, rarely, often, always","cabinet",S::Live,"Audio frequency in the arcade title sequence when Title audio is Arcade attract."},
        {"health_gold_cost","Play style","Health cost in gold","0-4 gold per health point","0.5",S::Live,"free play only: buying health and continuing cost this much gold per health point of one purchase (operator option, 300-1000 health); a top-up needs the full price; a continue with the price comes back at full health, without it free at half health; 0: free"},
        {"health_hint","Play style","Buy health hint","smart, always, off","smart",S::Live,"free play with gold-priced health: just under a player's HEALTH number in their HUD plate, their Buy health button (default Y / triangle / X, H or Keypad 4; rebind pN_health / pN_pad_health) and \"Buy\", whenever they can pay for a top-up (a slow heartbeat while health is under 400); hidden while a pick-up card covers the plate; smart and always behave the same; off: never (runtime/ui/health_hint.h)"},
        {"splitscreen_2p_layout","Local Co-op","Two-player split screen","auto, side, stacked","auto",S::Live,"split screen (beta) with two players: side by side (each half the width, full height) or top and bottom (full width, half height); auto: side by side below a 2.0 picture aspect (4:3, 16:10, 16:9), top and bottom at 2.0 and wider (21:9, 32:9); GDL_SPLITSCREEN_LAYOUT=auto|side|stacked overrides it (runtime/scene_render/split_layout.h)"},
        {"splitscreen_hud_size","Local Co-op","Player HUD size","small, normal, large","normal",S::Live,"split screen (beta): the size of each player's HUD strip at the bottom of their view (0.8x, 1x, 1.25x; runtime/ui/split_hud.h)"},
        {"boss_pace","Play style","Boss pace","arcade, balanced, fast","balanced",S::Live,"damage factor of each hero against bosses by heroes in play (table 0x801570B8, CritterHurt): arcade 1/0.5/0.3/0.2 for 1-4 players, balanced 2/0.9/0.55/0.4, fast 3/1.25/0.75/0.55; local play only (runtime/boss_pace.h)"},
        {"companion_p1","Play style","AI team-mate in player 1's slot",companion_options(),"off",S::Live,"Choose a companion for the next join. Auto balances the party. A human can take over with their controller. Offline play only (single player, couch co-op, split screen): online and LAN games have no AI companions."},
        {"companion_p2","Play style","AI team-mate in player 2's slot",companion_options(),"off",S::Live,"Choose a companion for the next join. Auto balances the party. A human can take over with their controller. Offline play only (single player, couch co-op, split screen): online and LAN games have no AI companions."},
        {"companion_p3","Play style","AI team-mate in player 3's slot",companion_options(),"off",S::Live,"Choose a companion for the next join. Auto balances the party. A human can take over with their controller. Offline play only (single player, couch co-op, split screen): online and LAN games have no AI companions."},
        {"companion_p4","Play style","AI team-mate in player 4's slot",companion_options(),"off",S::Live,"Choose a companion for the next join. Auto balances the party. A human can take over with their controller. Offline play only (single player, couch co-op, split screen): online and LAN games have no AI companions."},
        {"continue_countdown","Play style","Continue countdown","0, 1","0",S::Live,"off: the continue offer does not time out; Fight, Magic or Turbo still count it down to give up"},
        {"ingame_notifications","Play style","On-screen notifications","0, 1","0",S::Live,"off: hides the arcade's central parchment notification banners in play (turbo attack callouts, hints, tips, level-ups) without a reading pause; the game still runs them, so their narrator lines play exactly as with the banners on (runtime/console_play.h); local play only"},
        {"code_characters","Cheats","Code characters on the select screen","0, 1","0",S::Live,"Left/Right past either end of the character select row (clamp at 0x80084174; after the hidden twins with the Unlock cheat) walks the 26 code characters of G_PASSPORT_MODELS 0x80152F4C for any player, without initials or PIN; the game loads the base class (entry +4) and PlayerLoad (0x8001D7E0) gets the character's model directory in record +0xD0; off: only the arcade's passport code in the bound player slot; online and LAN it applies to the player at this PC only and travels in that player's synced input (PadState::flags), so every peer loads the same models (runtime/code_characters.h)"},
        {"start_opens_pause","Controls","Controller Start opens the pause menu","0, 1","1",S::Live,"on: a controller's Start pauses and A presses the arcade START only while that player is not in play (joining, continue); off: Start is the arcade START"},
        {"pN_gamepad_device","Controls","Player N controller","auto, none, a controller identity","auto",S::Live,"N is 1-4"},
        {"smooth_analog","Controls","Smooth analog movement","0, 1","1",S::Live,"Continuous stick direction and speed for local play; off restores arcade movement."},
        {"pN_analog_deadzone","Controls","Stick dead zone / 8-way threshold","0-30000","12000",S::Live,"Radial dead zone for smooth analog movement; digital threshold otherwise."},
        {"first_person_fov","Controls","First-person field of view","75-120 degrees","95",S::Live,"Horizontal field of view at 16:9. Other displays preserve vertical framing."},
        {"look_sensitivity","Controls","Horizontal sensitivity","25-250 percent","100",S::Live,"Turn speed in first person."},
        {"look_vertical_sensitivity","Controls","Vertical sensitivity","25-250 percent","100",S::Live,"Look up and down speed in first person."},
        {"look_deadzone","Controls","Right stick dead zone","0-40 percent","12",S::Live,"Ignore drift near the centre of the aiming stick."},
        {"pN_axis_deadzone","Controls","49-way stick dead zone","0-30000","0",S::Live,"",true},
        {"pN_hold_to_attack","Controls","Hold Fight to repeat","0, 1","0",S::Live,""},
        {"pN_stick_sensitivity","Controls","Stick sensitivity","0.25-3","1",S::Live,"multiplies the left stick's travel before the 8-way threshold and the 49-way reading",true},
        {"pN_rumble","Controls","Vibration","0, 1","1",S::Live,"that player's controller vibrates at game events (the groups below); 0 switches all vibration off for that player"},
        {"rumble_strength","Controls","Vibration strength","0-1","0.7",S::Live,""},
        {"rumble_hits","Controls","Vibrate: hits and deaths","0, 1","1",S::Live,"damage taken (stronger for bigger hits), death, falling, revival"},
        {"rumble_combat","Controls","Vibrate: combat","0, 1","1",S::Live,"enemy kills (a light tick), generators destroyed, magic potion blasts, turbo attacks"},
        {"rumble_pickups","Controls","Vibrate: pickups","0, 1","1",S::Live,"food, magic potions, keys, treasure, power-ups, runes"},
        {"rumble_progress","Controls","Vibrate: progress","0, 1","1",S::Live,"level complete, boss defeated, character level-up"},
        {"glyph_style","Controls","Button prompts","auto, xbox, playstation, nintendo","auto",S::Live,"auto follows the controller used last"},
        {"pN_hold_to_attack_rate","Controls","Repeat rate","2-30 per second","10",S::Live,""},
        {"pN_up .. pN_health","Controls","Keyboard bindings (up, down, left, right, attack, magic, turbo, start, coin, health = buy health)","SDL key name or empty","see docs/controls.md",S::Live,""},
        {"pN_pad_up .. pN_pad_health","Controls","Controller bindings","button token or empty","see docs/controls.md",S::Live,""},
        {"key_test","Controls","Operator test switch (keyboard)","SDL key name or empty","F2",S::Live,""},
        {"key_service","Controls","Service credit (keyboard)","SDL key name or empty","9",S::Live,""},
        {"key_tilt","Controls","Tilt switch (keyboard)","SDL key name or empty","(empty)",S::Live,""},
        {"pad_test .. pad_tilt","Controls","Cabinet switches on any controller","button token or empty","(empty)",S::Live,""},
        {"cheat_unlock_characters","Cheats","Unlock all characters","0, 1","0",S::Live,"the select screen's level-10 test (PassportClassLevel, 0x80064590, at 0x800841A4 and 0x8008427C) is answered true, and Left/Right past either end of the row (clamp at 0x80084174) or a Turbo press (tests at 0x8008418C and 0x8008425C) toggles the hidden twin, so the cursor cycles all sixteen heroes; read every frame, so it applies on the character select screen; ignored in online and LAN sessions (docs/cheats.md)"},
        {"volume","Audio","Master volume","0-1","1",S::Live,""},
        {"audio_device","Audio","Output device","a playback device name, empty for the system default","(empty)",S::Live,"switches on Apply; a device that is gone falls back to the system default"},
        {"audio_boost_db","Audio","Output boost","0-24 dB","9",S::Live,"makeup gain for the quiet arcade mix; a limiter prevents clipping; GDL_AUDIO_GAIN_DB in the environment wins"},
        {"audio_music_volume","Audio","Music volume","0-100 %","100",S::Live,"level of the music; gain (percent/100)^2, so 50 % is about -12 dB; needs Music = enhanced, which runs the music apart from the effects"},
        {"menu_music_volume","Audio","Menu music volume","0-100 %","80",S::Live,"level of the main menu soundtrack (Castle Stronghold, castle1.s, from your own game data); perceptual curve (percent/100)^1.5, matched to in-game music"},
        {"audio_ambience_volume","Audio","Ambience volume","0-100 %","75",S::Live,"level of the HD gothic ambience (each level's soundscape, wind gusts, and positional spots under the music); gain (percent/100)^1.45, default 75 % (~-3.6 dB); needs HD sound = enhanced"},
        {"audio_resampler","Audio","Resampler","standard, high_quality","high_quality",S::Live,"high_quality (default) converts the 31.25 kHz DCS stream to the device rate with a 128-tap band-limited filter (no imaging above 15.6 kHz); standard is SDL's converter",true},
        {"audio_dynamics","Audio","Dynamic range","full, tv, night","full",S::Live,"full keeps the original dynamics; tv and night compress loud and quiet passages closer together for speakers and late-night play"},
        {"audio_spatial","Audio","Speaker layout","stereo, wide, headphones, surround_5_1, surround_7_1","stereo",S::Live,"headphones = virtual speakers with a spherical-head model; surround upmixes to 5.1/7.1 when the device has the channels, otherwise plays stereo"},
        {"audio_sound_design","Audio","HD sound","original, enhanced","enhanced",S::Live,"enhanced plays the HD sound pack (hd_sound/sound_design.gdlsnd next to the game, docs/audio/SOUND_ENGINE.md): heavy impacts, creature voices, fire, stone and magic placed around you, and an ambience bed for every realm, on its own 48 kHz stream; original plays only the arcade sound and music"},
        {"audio_kill_sound","Audio","Kill sound","off, on","on",S::Live,"on plays a subtle dark gothic confirmation cue the instant an enemy you kill dies, and a distinct cathedral bell shatter cue when you destroy an enemy spawner"},
        {"audio_reverb","Audio","Room ambience","off, subtle, realm","off",S::Live,"a quiet synthetic room; realm picks open air, hall, chamber or cavern from the current realm"},
        {"audio_music","Audio","Music","original, enhanced","enhanced",S::Live,"enhanced plays the level music from the full-quality recording on your own game disk instead of the sound board's quiet copy, remastered while it plays (balance, sub bass, top octave, width), and opens up the map and shop music; original plays the arcade mix untouched (docs/audio/REMASTER.md)"},
        {"audio_voice","Audio","Voices","original, enhanced","enhanced",S::Live,"enhanced runs the narrator and character voices apart from the effects and clears them up (rumble filter, presence, de-esser, level matching, rebuilt top octave); original leaves them in the arcade mix"},
        {"attract_sound","Audio","Attract sound","off, on","off",S::Live,"off mutes the arcade's own attract audio (announcer, demo sound) on the title screen and plays the castle theme (castle1.s, from your own game data) without a break over every fly-over and transition; on plays the arcade attract audio"},
        {"audio_ducking","Audio","Music ducking","off, on","on",S::Live,"on lowers the music a few dB while the narrator speaks (character shouts dip it a third as far); needs Voices = enhanced"},
        {"audio_effects","Audio","Arcade effects","original, enhanced","enhanced",S::Live,"enhanced gives the arcade board's own effects a fuller body, the top octave its sample codec cuts off at 10 kHz, stronger attacks and a little room; original leaves them as the board plays them (docs/audio/REMASTER.md)"},
    };
    return catalog;
}
const SettingInfo *setting_info(const std::string &key) {
    for(const auto &info:setting_catalog())if(key==info.key)return &info;
    return nullptr;
}
std::string setting_catalog_markdown() {
    std::string text="| Page | Setting | Key | Values | Default | Status | Note | Menu |\n|---|---|---|---|---|---|---|---|\n";
    for(const auto &info:setting_catalog())
        text+=std::string("| ")+info.page+" | "+info.label+" | `"+info.key+"` | "+info.values+" | "+info.default_text+" | "
            +setting_status_name(info.status)+" | "+info.note+" | "+(info.file_only?"file only":"row")+" |\n";
    return text;
}

std::string upscaler_variable_value(const std::string &aa_mode) {
    static const std::pair<const char*,const char*> map[]={{"dlaa","dlaa"},{"dlss_quality","dlss_q"},{"dlss_balanced","dlss_b"},
        {"dlss_performance","dlss_p"},{"fsr_native","fsr_aa"},{"fsr_quality","fsr_q"},{"xess_native","xess_aa"},{"xess_quality","xess_q"},
        {"dlss_ultra_performance","dlss_up"},{"fsr_balanced","fsr_b"},{"fsr_performance","fsr_p"},{"fsr_ultra_performance","fsr_up"},
        {"xess_ultra_quality","xess_uq"},{"xess_balanced","xess_b"},{"xess_performance","xess_p"}};
    if(aa_mode=="off"||aa_mode.compare(0,4,"msaa")==0)return "none";
    for(const auto &entry:map)if(aa_mode==entry.first)return entry.second;
    return {};
}
std::vector<std::pair<std::string,std::string>> scene_option_environment(const PcSettings &settings,bool explicit_values) {
    std::vector<std::pair<std::string,std::string>> variables;
    // A value is listed when it differs from what the renderer does with the variable unset, or always when explicit.
    const auto add=[&](const char *name,std::string value,bool differs){if(explicit_values||differs)variables.emplace_back(name,std::move(value));};
    // A ray-traced scene exists with ray-traced lighting or global illumination; the volumetric fog needs one of them (the
    // renderer is told off otherwise), the world geometry also serves path tracing.
    const bool lit=settings.ray_traced_lighting!="off"||settings.ray_traced_gi!="off";
    const bool traced=lit||settings.path_tracing!="off";
    add("GDL_SCENE_RT",settings.ray_traced_lighting,settings.ray_traced_lighting!="off");
    add("GDL_SCENE_RT_GI",settings.ray_traced_gi,settings.ray_traced_gi!="off");
    add("GDL_SCENE_PT",settings.path_tracing,settings.path_tracing!="off");
    add("GDL_SCENE_RT_REFLECTIONS",traced?settings.rt_reflections:std::string("off"),traced&&settings.rt_reflections!="off");
    add("GDL_SCENE_GOD_RAYS",settings.god_rays,settings.god_rays!="off");
    // Bounce lighting controls (numbers, the renderer reads them with atoi): quality scales the bounce ray/cache budget,
    // depth is the path-tracing indirect bounce count. Translucent shadows and wind are read by the renderer/shader too.
    add("GDL_SCENE_BOUNCE_QUALITY",settings.bounce_quality=="high"?"3":settings.bounce_quality=="medium"?"2":settings.bounce_quality=="low"?"1":
        settings.bounce_quality=="conservative"?"4":"0",settings.bounce_quality!="high");
    add("GDL_SCENE_BOUNCE_DEPTH",settings.bounce_depth,settings.bounce_depth!="2");
    add("GDL_SCENE_TRANSLUCENT_SHADOWS",settings.translucent_shadows=="high"?"2":settings.translucent_shadows=="low"?"1":"0",settings.translucent_shadows!="off");
    // De-lit albedo: the renderer reads an unset variable as auto (on whenever a ray-traced scene exists).
    add("GDL_SCENE_DELIT",settings.delit_albedo,settings.delit_albedo!="auto");
    // The renderer reads an unset GDL_SCENE_RT_WORLD as nearby; it only matters with ray tracing on.
    add("GDL_SCENE_RT_WORLD",settings.rt_world_geometry,traced||settings.rt_world_geometry!="nearby");
    // Draw distance: unset = arcade (the capture keeps the game's own cull; byte-identical pictures).
    add("GDL_SCENE_DRAW_DISTANCE",settings.draw_distance,settings.draw_distance!="arcade");
    // Four levels by name for the renderer, and the legacy 0|1|2 variable (off, low, high) that the live scene source still
    // forwards: medium maps down to low there. The renderer prefers GDL_SCENE_RT_VOLUMETRICS when both are set.
    const bool fog=lit&&settings.volumetric_lighting!="off";
    add("GDL_SCENE_RT_VOLUMETRICS",lit?settings.volumetric_lighting:std::string("off"),fog);
    add("GDL_SCENE_VOLUMETRICS",!lit?"0":settings.volumetric_lighting=="high"?"2":settings.volumetric_lighting=="off"?"0":"1",fog);
    add("GDL_SCENE_CONTACT_SHADOWS",settings.contact_shadows,settings.contact_shadows!="off");
    add("GDL_SCENE_RT_SHADOW_LIGHTS",settings.rt_shadow_lights,settings.rt_shadow_lights!="4");
    add("GDL_SCENE_DOF",settings.scene_depth_of_field=="off"?"0":"1",settings.scene_depth_of_field!="off");
    add("GDL_SCENE_TITLE_CAMERA",settings.title_cinematic_camera=="off"?"0":"1",settings.title_cinematic_camera=="off");   // unset = on
    add("GDL_SCENE_PARTICLES",settings.particle_quality=="ultra"?"2":settings.particle_quality=="enhanced"?"1":"0",settings.particle_quality!="original");
    // The renderer reads these with atoi, so the value must be a number.
    add("GDL_SCENE_GPU_FX",settings.gpu_fx=="high"?"2":settings.gpu_fx=="standard"?"1":"0",settings.gpu_fx!="off");
    add("GDL_SCENE_ARROWS",settings.floor_arrows=="original"?"0":"1",settings.floor_arrows!="smooth");
    add("GDL_SCENE_SLIME",settings.living_slimes=="off"?"0":"1",settings.living_slimes=="off");               // unset = on
    add("GDL_SCENE_SLIME_SPAWNERS",settings.slime_generators=="off"?"0":"1",settings.slime_generators=="off"); // unset = on
    add("GDL_SCENE_DECALS",settings.decals=="high"?"2":settings.decals=="low"?"1":"0",settings.decals!="off");
    // special attack effects (numbers; the renderer also accepts off/standard/high and on/off words)
    add("GDL_SCENE_SPECIAL_FX",settings.special_fx=="high"?"2":settings.special_fx=="standard"?"1":"0",settings.special_fx!="off");
    add("GDL_SCENE_SPFX_FLASH",settings.special_fx_flash=="off"?"0":"1",settings.special_fx_flash=="off");
    add("GDL_SCENE_SPFX_DISTORTION",settings.special_fx_distortion=="off"?"0":"1",settings.special_fx_distortion=="off");
    add("GDL_SCENE_REDUCED_MOTION",settings.reduced_motion=="on"?"1":"0",settings.reduced_motion=="on");
    const bool materials=settings.material_remaster||settings.material_model!="original";
    add("GDL_SCENE_MATERIALS",materials?"1":"0",materials);
    const bool pbr_textures=settings.material_remaster||settings.pbr_texture_detail!="original";
    add("GDL_SCENE_PBR_TEXTURES",settings.material_remaster?"2":settings.pbr_texture_detail!="original"?"1":"0",pbr_textures);
    // Maps decide a shader variant and only apply with the PBR material model; the renderer reads an unset variable as
    // standard there and off elsewhere.
    add("GDL_SCENE_MATERIAL_MAPS",materials?settings.material_maps:std::string("off"),materials&&settings.material_maps!="standard");
    add("GDL_SCENE_PARALLAX_RELIEF",settings.parallax_relief,settings.parallax_relief!="off");
    add("GDL_SCENE_WATER_QUALITY",settings.water_quality,settings.water_quality!="off");
    add("GDL_SCENE_TRANSPARENCY",settings.transparent_surfaces!="original"?"1":"0",settings.transparent_surfaces!="original");
    add("GDL_SCENE_ENVIRONMENT",settings.environment_lighting=="high"?"2":settings.environment_lighting=="low"?"1":"0",settings.environment_lighting!="off");
    add("GDL_SCENE_SKY",settings.sky_quality,settings.sky_quality!="off");   // sky and atmosphere (scene_sky.h)
    add("GDL_SCENE_LIGHTING_MOOD",settings.lighting_mood,settings.lighting_mood!="arcade");   // scene_relight.h
    add("GDL_SCENE_RT_SPECULAR",settings.rt_specular,settings.rt_specular!="off");
    // One world style (2026-12-08): the exposure and the colour grade are parts of lighting_mood = enhanced, not choices of
    // their own; the auto_exposure / color_grading keys of older files are read and ignored here.
    const bool world_enhanced=settings.lighting_mood!="arcade";
    add("GDL_SCENE_AUTO_EXPOSURE",world_enhanced?"on":"off",world_enhanced);      // scene_exposure.h
    add("GDL_SCENE_BAKED_LIGHTS",settings.baked_light_sources,settings.baked_light_sources!="off");   // scene_light_sources.h
    add("GDL_SCENE_HERO_LIGHT",settings.hero_light,settings.hero_light!="off");
    add("GDL_SCENE_CHARACTER_LIGHTING",settings.character_lighting,settings.character_lighting!="on");
    add("GDL_SCENE_LIVING_FLAMES",settings.living_flames,settings.living_flames!="off");
    add("GDL_SCENE_WEATHERING",settings.surface_weathering,settings.surface_weathering!="off");   // scene_weathering.h
    add("GDL_SCENE_LIVING_FOG",settings.living_fog,settings.living_fog!="off");
    add("GDL_SCENE_WEATHER",settings.dynamic_weather,settings.dynamic_weather!="off");
    add("GDL_SCENE_INTERACTIVE_SURFACES",settings.interactive_surfaces,settings.interactive_surfaces!="off");
    add("GDL_SCENE_GEOMETRY",settings.geometry_detail=="ultra"?"3":settings.geometry_detail=="enhanced"?"2":settings.geometry_detail=="smoothed"?"1":"0",settings.geometry_detail!="original");
    add("GDL_HD_HEROES",settings.character_models=="enhanced"?"1":"0",settings.character_models!="enhanced");
    add("GDL_SCENE_HERO_PHYSICS",settings.hero_physics=="off"?"0":"1",settings.hero_physics=="off");   // cloth & hair physics (hero_physics_signal.h)
    add("GDL_SCENE_CHARACTER_SHADING",settings.character_shading,settings.character_shading!="off");
    add("GDL_SCENE_PROPS",settings.pickup_models=="on"?"1":"0",settings.pickup_models!="off");   // 3D pickup models (scene_props.h)
    add("GDL_SCENE_COLOR_GRADING",world_enhanced?"gothic":"off",world_enhanced);         // per-realm SDR cinematic grading (scene_grade.h)
    add("GDL_HD_TEXTURES",settings.hd_world_textures=="enhanced"?"1":"0",settings.hd_world_textures!="enhanced");
    add("GDL_HD_HUD",settings.hd_hud_textures=="enhanced"?"1":"0",settings.hd_hud_textures!="enhanced");
    add("GDL_SCENE_ENHANCEMENTS",std::to_string(settings.enhancement_mask()),true);
    add("GDL_SCENE_GORE",settings.gore,settings.gore!="off");
    // Presenter-stage option (stage_glue.cpp reads it from the same list): an unset variable means off.
    add("GDL_MOTION_BLUR",settings.motion_blur,settings.motion_blur!="off");
    return variables;
}
std::vector<std::pair<std::string,std::string>> renderer_environment(const PcSettings &settings) {
    std::vector<std::pair<std::string,std::string>> variables;
    // CRT look (presenter post stage; docs/post_chain.md). Off is the stage's
    // default and sets nothing, so default settings change nothing.
    if(settings.crt_preset!="off")variables.emplace_back("GDL_CRT",settings.crt_preset);
    if(settings.crt_preset=="custom"&&!settings.crt_preset_path.empty())variables.emplace_back("GDL_CRT_PRESET",settings.crt_preset_path);

    if(settings.crt_preset!="off")variables.emplace_back("GDL_CRT_SOURCE",settings.crt_source);
    if(settings.renderer!="software") {
        variables.emplace_back("GDL_RENDERER","gpu");
        variables.emplace_back("GDL_RENDER_STATS",settings.pixel_stats);
        if(settings.renderer=="gpu_exact") {
            // The bit-exact path is the 1x arcade framebuffer by definition.
            variables.emplace_back("GDL_RENDER_EXACT","1");variables.emplace_back("GDL_RENDER_SCALE","1");
        } else {
            variables.emplace_back("GDL_RENDER_EXACT","0");
            // 0: the renderer's own "match" (smallest multiple of 384 lines that
            // covers the height of the display). With the scene renderer on, the arcade picture is never shown (the
            // presenter holds the last scene picture instead), so the Voodoo path draws at 1x and the scene keeps the
            // internal resolution (GDL_SCENE_INTERNAL below): benchmark 2026-12-05, MAX 4K 32 -> 43 fps.
            variables.emplace_back("GDL_RENDER_SCALE",settings.scene_source?std::string("1"):
                                   settings.internal_scale?std::to_string(settings.internal_scale):std::string("match"));
            if(settings.scene_source)variables.emplace_back("GDL_SCENE_INTERNAL",settings.internal_scale?std::to_string(settings.internal_scale):std::string("match"));
            if(settings.depth_buffer=="16bit")variables.emplace_back("GDL_RENDER_DEPTH","16");
        }
    }
    // HDR output (docs/gpu_live.md "Round 5"); nothing is set while HDR is off.
    if(settings.hdr){variables.emplace_back("GDL_HDR","hdr10");variables.emplace_back("GDL_HDR_PAPER_WHITE",std::to_string(settings.hdr_paper_white));variables.emplace_back("GDL_HDR_PEAK",std::to_string(settings.hdr_peak));variables.emplace_back("GDL_HDR_SDR_DECODE",settings.hdr_sdr_decode);}
    if(!settings.scene_source)return variables;
    // Source B (runtime/gpu/scene_source.cpp, docs/gpu_live.md "Round 2").
    variables.emplace_back("GDL_SCENE_SOURCE","1");
    variables.emplace_back("GDL_SCENE_ANISO",std::to_string(settings.anisotropy));
    variables.emplace_back("GDL_SCENE_INTERPOLATE",smooth_motion(settings)?"1":"0");
    if(smooth_motion(settings))variables.emplace_back("GDL_SCENE_LATENCY",settings.interpolation_latency=="smoothest"?"3":"0");
    for(auto &entry:scene_option_environment(settings,false))variables.push_back(std::move(entry));
    // Keep single-sample input for temporal AA, including while the upscaler starts.
    variables.emplace_back("GDL_SCENE_MSAA",settings.aa_mode.compare(0,4,"msaa")==0?settings.aa_mode.substr(4):"1");
    if(const auto upscaler=upscaler_variable_value(settings.aa_mode);!upscaler.empty()) {
        variables.emplace_back("GDL_UPSCALER",upscaler);
        if(upscaler.compare(0,4,"dlss")==0||upscaler=="dlaa")if(settings.dlss_preset!="auto")variables.emplace_back("GDL_DLSS_PRESET",settings.dlss_preset);
    }
    // Vendor frame generation and Reflex (docs/gpu_live.md "Round 5").
    if(frame_generation_in_use(settings)!="off")variables.emplace_back("GDL_FRAMEGEN",frame_generation_in_use(settings));
    if(settings.low_latency)variables.emplace_back("GDL_REFLEX","1");
    // 2D layer (docs/gpu_live.md "Round 3").
    variables.emplace_back("GDL_HUD_STYLE",settings.hud_style=="original_pixels"?"original":settings.hud_style=="high_res"?"highres":"inline");
    variables.emplace_back("GDL_HUD_SCALE",settings.hud_scale);
    variables.emplace_back("GDL_HUD_FILTER",settings.hud_filter);
    // Widescreen toggle (2026-11-12): off is the arcade's 4:3 view; on, aspect_ratio picks the shape and
    // "4:3" (the value of files that never chose one) means the display's shape.
    std::string aspect=settings.widescreen?settings.aspect_ratio:std::string("4:3");
    if(settings.widescreen&&aspect=="4:3")aspect="auto";
    if(aspect=="auto")aspect="window";
    else if(aspect=="16:10")aspect="1.6";
    else if(aspect=="32:9")aspect="3.5555556";
    else if(aspect=="custom") {
        std::ostringstream text;text.imbue(std::locale::classic());
        text<<std::setprecision(7)<<std::min(settings.custom_aspect,3.999f);aspect=text.str();
    }
    variables.emplace_back("GDL_SCENE_ASPECT",aspect);
    const bool wide=settings.widescreen&&(settings.aspect_ratio=="custom"?settings.custom_aspect>4.0f/3.0f+0.01f:true);
    if(wide)variables.emplace_back("GDL_SCENE_CULL_MARGIN","1.15");
    // Widescreen gameplay (runtime/widescreen_gameplay.cpp): the game's 4:3 screen rules follow the drawn view's
    // aspect, resolved live from the scene source; always emitted so Apply can switch it off again.
    variables.emplace_back("GDL_WIDE_ACTIVATION",wide&&settings.wide_gameplay?"1":"0");
    return variables;
}

// runtime/hardware_profile.h: Wine and Proton export wine_get_version from their ntdll; Windows does not.
bool running_under_wine() {
#ifdef _WIN32
    const HMODULE ntdll=GetModuleHandleW(L"ntdll.dll");
    return ntdll&&GetProcAddress(ntdll,"wine_get_version")!=nullptr;
#else
    return false;
#endif
}
}
