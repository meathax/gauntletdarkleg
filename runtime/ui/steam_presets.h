#pragma once
#include "graphics_options.h"

namespace gdl {
enum class SteamDevice { Machine, Deck };
enum class GpuTier { Low, Mid, High, Enthusiast };

// Both devices keep arcade simulation timing. Only the D3D12 player (including
// Proton) can interpolate the scene independently of the emulated CPU.
// Gameplay options (wide_gameplay and the like) are the player's: a picture preset never changes them.
inline void apply_steam_preset(PcSettings &s,SteamDevice device,bool gpu_pipeline,bool fsr_quality){
    const bool deck=device==SteamDevice::Deck;
    s.width=deck?1280:1920;
    s.height=deck?800:1080;
    // Borderless follows the desktop/Gamescope output (including LCD 60Hz, OLED 90Hz, and 4K TVs).
    s.window_mode="borderless";
    s.fullscreen_refresh=0;
    s.vsync=true;
    s.vrr=true;
    // The Deck keeps its 60 FPS limit: with smooth motion the scene renderer otherwise draws one frame per refresh (90 on
    // the OLED panel, which has no VRR, so a missed refresh halves the rate), for battery and an unmeasured GPU budget
    // (audit c_presets-4, 2026-12-17). A Steam Machine on a TV follows the display.
    s.render_cap=deck?60u:0u;
    s.render_workers=0;
    // A larger interface on the TV / handheld, unless the player already chose a scale (an accessibility value). The
    // default and the two presets' own scales are no player choice: Deck then Machine gives the Machine's 1.1.
    if(s.ui_scale==1.0f||s.ui_scale==1.15f||s.ui_scale==1.1f)s.ui_scale=deck?1.15f:1.1f;
    s.scaling_filter="linear";
    s.integer_scaling=false;
    s.renderer=gpu_pipeline?"gpu_fast":"software";
    s.internal_scale=gpu_pipeline?0u:1u;
    s.scene_source=gpu_pipeline;
    s.interpolation=gpu_pipeline;
    s.interpolation_latency="automatic";
    s.frame_generation="off";
    s.low_latency=false;
    s.aa_mode=gpu_pipeline&&!deck&&fsr_quality?"fsr_quality":"off";
    s.anti_aliasing="off";
    s.crt_preset="off";
    s.beam_simulation=false;
    if(!gpu_pipeline){
        graphics_disable_ray_tracing(s);
        s.volumetric_lighting=s.scene_depth_of_field=s.motion_blur="off";
        // The native Linux player filters the arcade framebuffer on the CPU.
        s.hd_movies=s.hd_hud_textures="enhanced";
        s.anisotropy=deck?4u:8u;
        return;
    }
    s.widescreen=true;
    s.aspect_ratio="auto";
    s.hud_style="high_res";
    if(deck){
        apply_enhancement_preset(s,EnhancementPreset::Low);
        graphics_disable_ray_tracing(s);
        // Heavy passes off for a locked 60 FPS at native 800p.
        s.volumetric_lighting="off";
        s.scene_depth_of_field="off";
        s.motion_blur="off";
        s.ground_mist="off";
        s.god_rays="off";
        s.interactive_surfaces="off";
        s.geometry_detail="original";
        s.gpu_fx="off";
        // Extra passes and memory stay as before 8027baa21 until they are measured on Deck hardware (audit
        // c_presets-4, 2026-12-17): no water mirror pass, no living fog volume, the arcade draw distance, the original
        // world textures (the HD set competes for the Deck's shared 16 GB).
        s.water_quality="off";
        s.living_fog="off";
        s.draw_distance="arcade";
        s.hd_world_textures="original";
        // High-impact, low-cost raster enhancements on.
        s.anisotropy=8u;
        s.material_model="pbr";
        s.pbr_texture_detail="derived";
        s.material_maps="standard";
        s.parallax_relief="low";
        s.sky_quality="enhanced";
        s.lighting_mood="enhanced";
        s.auto_exposure="on";
        s.color_grading="gothic";
        s.character_models="enhanced";
        s.character_lighting="on";
        s.character_shading="enhanced";
        s.pickup_models="on";
        s.dynamic_weather="standard";
        s.contact_shadows="low";
        s.particle_quality="enhanced";
        s.special_fx="standard";
        s.decals="low";
        s.gore="low";
        s.hd_hud_textures="enhanced";
        s.hd_movies="enhanced";
        s.damage_reactions="on";
        s.projectile_feedback="on";
        s.keep_hero_weapon="on";
        s.summoning_effects="on";
        s.death_spectacle="on";
        s.dismemberment="on";
        s.realm_atmosphere="on";
        s.battle_marks="on";
    }else{
        apply_enhancement_preset(s,EnhancementPreset::High);
        graphics_disable_ray_tracing(s);
        s.volumetric_lighting=s.scene_depth_of_field=s.motion_blur="off";
        s.draw_distance="extended";
        s.ground_mist="off";
        s.living_fog="standard";
        s.contact_shadows="low";
    }
}

// The best upscaler / native anti-aliasing the PC has: Quality mode, or Performance mode (2160p and up: a quarter of
// the pixels, still above 1080p internally).
inline std::string best_upscaler(bool has_dlss,bool has_fsr,bool has_xess,bool performance){
    if(has_dlss)return performance?"dlss_performance":"dlss_quality";
    if(has_fsr)return performance?"fsr_performance":"fsr_quality";
    if(has_xess)return performance?"xess_performance":"xess_quality";
    return "off";
}
inline std::string best_native_aa(bool has_dlss,bool has_fsr,bool has_xess){
    return has_dlss?"dlaa":has_fsr?"fsr_native":has_xess?"xess_native":"off";
}

// The enhancements of a GPU tier at an output size, as Enhancements-tab tiers (apply_menu_enhancement_level) so the menu
// names them (audit c_presets-3, 2026-12-17). The first-start quality probe (runtime/quality_detect.cpp) measures and
// replaces these on a desktop; they are the starting point and what stays if the player opens the options first.
//   Low         Low, upscaled at 1440p and above.
//   Mid         Medium with ray tracing off (the probe's "Medium, ray tracing off"), upscaled at 1440p and above.
//   High        Medium with light ray tracing (apply_light_ray_tracing), upscaled at 1440p / 100 Hz and above.
//   Enthusiast  Medium (ray-traced lighting high, GI medium): native AA up to 1080p, Quality upscaling at 1440p,
//               Performance upscaling at 2160p (a 2160p frame of Medium at DLSS Balanced measured 10 ms of scene on an
//               RTX 4090, 2026-12-17; native 2160p would be about three times the traced pixels).
// High (all maximum) and Ultra (path tracing) are the player's choice: their CPU and GPU cost is not a safe default.
inline void apply_gpu_tier_enhancements(PcSettings &s,GpuTier tier,int display_w,int display_h,int refresh_hz,
                                        bool has_dlss,bool has_fsr,bool has_xess){
    const bool hi_res=display_w>=2560||display_h>=1440;
    const bool uhd=display_w>=3840||display_h>=2160;
    const bool hi_hz=refresh_hz>=100;
    const std::string quality_up=best_upscaler(has_dlss,has_fsr,has_xess,false);
    const std::string native=best_native_aa(has_dlss,has_fsr,has_xess);
    switch(tier){
        case GpuTier::Low:
            apply_menu_enhancement_level(s,1);
            s.aa_mode=hi_res?quality_up:"off";
            break;
        case GpuTier::Mid:
            apply_menu_enhancement_level(s,2);
            graphics_disable_ray_tracing(s);
            s.aa_mode=hi_res?quality_up:"off";
            break;
        case GpuTier::High:
            apply_menu_enhancement_level(s,2);
            apply_light_ray_tracing(s);
            s.aa_mode=((hi_res||hi_hz)&&quality_up!="off")?quality_up:native;
            break;
        case GpuTier::Enthusiast:
            apply_menu_enhancement_level(s,2);
            if(uhd&&quality_up!="off")s.aa_mode=best_upscaler(has_dlss,has_fsr,has_xess,true);
            else s.aa_mode=(hi_res&&quality_up!="off")?quality_up:native;
            break;
    }
    s.path_tracing="off";
}

inline void apply_steam_machine_defaults(PcSettings &s,GpuTier tier,int display_w,int display_h,
                                         bool gpu_pipeline,bool has_dlss,bool has_fsr,bool has_xess=false){
    apply_steam_preset(s,SteamDevice::Machine,gpu_pipeline,has_fsr);
    if(display_w>=320&&display_h>=240){
        s.width=display_w;
        s.height=display_h;
    }
    if(!gpu_pipeline)return;
    // A TV at 60 Hz: the refresh does not raise the upscaling choice here.
    apply_gpu_tier_enhancements(s,tier,display_w,display_h,60,has_dlss,has_fsr,has_xess);
}

inline void apply_steam_machine_defaults(PcSettings &s,GpuTier tier,int display_w,int display_h,
                                         bool has_dlss,bool has_fsr){
    apply_steam_machine_defaults(s,tier,display_w,display_h,true,has_dlss,has_fsr,false);
}

inline bool matches_steam_preset(const PcSettings &s,SteamDevice device,bool gpu_pipeline,bool fsr_quality){
    PcSettings probe=s;
    apply_steam_preset(probe,device,gpu_pipeline,fsr_quality);
    return probe==s;
}
}
