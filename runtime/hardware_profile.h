#pragma once
// Cross-platform hardware classifier, form-factor detector (Desktop / Steam Deck / Steam Machine),
// and smart GPU-tier base defaults. Header-only (running_under_wine is in settings.cpp, linked by every user).
#include "ui/steam_presets.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

namespace gdl {

enum class FormFactor { Desktop, SteamDeck, SteamMachine };

// True when this Windows build runs under Wine or Proton (ntdll exports wine_get_version); always false elsewhere.
// Defined in runtime/settings.cpp, which every target using this header links.
bool running_under_wine();

inline const char *form_factor_name(FormFactor ff) {
    switch(ff){
        case FormFactor::SteamDeck: return "Steam Deck";
        case FormFactor::SteamMachine: return "Steam Machine";
        case FormFactor::Desktop: default: return "Desktop";
    }
}

inline const char *gpu_tier_name(GpuTier tier) {
    switch(tier){
        case GpuTier::Low: return "Low";
        case GpuTier::Mid: return "Mid";
        case GpuTier::High: return "High";
        case GpuTier::Enthusiast: return "Enthusiast";
    }
    return "Mid";
}

namespace hardware_detail {
inline bool env_truthy(const char *name) {
    const char *v=std::getenv(name);
    return v&&*v&&std::string(v)!="0";
}
inline bool env_nonempty(const char *name) {
    const char *v=std::getenv(name);
    return v&&*v;
}
inline std::string to_lower(const std::string &s) {
    std::string out=s;
    for(char &c:out)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
inline bool contains_icase(const std::string &haystack,const char *needle) {
    if(!needle||!*needle)return false;
    return to_lower(haystack).find(to_lower(needle))!=std::string::npos;
}
inline std::string trim_copy(std::string s) {
    while(!s.empty()&&std::isspace(static_cast<unsigned char>(s.back())))s.pop_back();
    size_t i=0;
    while(i<s.size()&&std::isspace(static_cast<unsigned char>(s[i])))++i;
    return s.substr(i);
}
// `model` occurs in `name` as a whole model number: the character after it is not a digit ("RX 560" is not "RX 5600 XT",
// "RTX 4080" is "RTX 4080 SUPER"). Case-insensitive.
inline bool has_model(const std::string &name,const char *model) {
    const std::string n=to_lower(name),m=to_lower(model);
    for(size_t at=n.find(m);at!=std::string::npos;at=n.find(m,at+1)) {
        const size_t end=at+m.size();
        if(end>=n.size()||!std::isdigit(static_cast<unsigned char>(n[end])))return true;
    }
    return false;
}
// The adapter description without trademark marks and with single spaces: DXGI reports "Intel(R) Arc(TM) A770 Graphics"
// and "NVIDIA GeForce RTX 4070", so "Arc A7" only matches once "(TM)" is gone (2026-12-17).
inline std::string normalize_adapter_name(const std::string &name) {
    std::string out;
    out.reserve(name.size());
    for(size_t i=0;i<name.size();) {
        bool mark=false;
        for(const char *m:{"(r)","(tm)","\xC2\xAE","\xE2\x84\xA2"}) {   // (R), (TM), UTF-8 registered / trademark signs
            const size_t n=std::strlen(m);
            if(name.size()-i>=n&&to_lower(name.substr(i,n))==m){i+=n;mark=true;break;}
        }
        if(mark)continue;
        const char c=std::isspace(static_cast<unsigned char>(name[i]))?' ':name[i];
        if(c!=' '||(!out.empty()&&out.back()!=' '))out+=c;
        ++i;
    }
    return trim_copy(out);
}
// A notebook GPU: "Laptop GPU", "Max-Q", "Mobile", or an AMD model number with an M / S suffix ("RX 6800M", "RX 7600S").
inline bool is_mobile_gpu(const std::string &name) {
    if(contains_icase(name,"Laptop")||contains_icase(name,"Max-Q")||contains_icase(name,"Mobile"))return true;
    const std::string n=to_lower(name);
    for(size_t at=n.find("rx ");at!=std::string::npos;at=n.find("rx ",at+1)) {
        size_t i=at+3,digits=0;
        while(i<n.size()&&std::isdigit(static_cast<unsigned char>(n[i]))){++i;++digits;}
        if(digits>=4&&i<n.size()&&(n[i]=='m'||n[i]=='s')&&(i+1>=n.size()||!std::isalnum(static_cast<unsigned char>(n[i+1]))))return true;
    }
    return false;
}
inline bool file_has_steamos_or_bazzite(const char *path) {
    std::ifstream in(path);
    if(!in)return false;
    std::string line;
    while(std::getline(in,line)){
        const std::string t=trim_copy(line);
        if(t=="ID=steamos"||t=="ID=\"steamos\""||
           t=="ID=bazzite"||t=="ID=\"bazzite\""||
           t=="VARIANT_ID=steamdeck"||t=="VARIANT_ID=\"steamdeck\"")
            return true;
    }
    return false;
}
} // namespace hardware_detail

inline FormFactor detect_form_factor(uint32_t vendor_id,uint32_t device_id,const std::string &adapter_name) {
    using namespace hardware_detail;
    // 1. Steam Deck: works on both Proton (_WIN32) and native Linux (__linux__).
    if(env_truthy("SteamDeck")||env_truthy("STEAM_DECK"))
        return FormFactor::SteamDeck;
    if(vendor_id==0x1002u&&device_id==0x163Fu)
        return FormFactor::SteamDeck;
    if(contains_icase(adapter_name,"VanGogh")||contains_icase(adapter_name,"Van Gogh")||
       contains_icase(adapter_name,"AMD Custom GPU 0405")||contains_icase(adapter_name,"AMD Custom GPU 0932"))
        return FormFactor::SteamDeck;
#if defined(__linux__)
    {
        std::ifstream dmi("/sys/devices/virtual/dmi/id/product_name");
        std::string product;
        if(dmi&&std::getline(dmi,product)){
            product=trim_copy(product);
            if(product=="Jupiter"||product=="Galileo")
                return FormFactor::SteamDeck;
        }
    }
#endif

    // 2. Steam Machine / living-room Big Picture / SteamOS / Bazzite (not Steam Deck).
    if(env_truthy("SteamTenfoot")||env_truthy("SteamGamepadUI")||env_nonempty("GAMESCOPE_WAYLAND_DISPLAY"))
        return FormFactor::SteamMachine;
    if(const char *mode=std::getenv("RECOMPLAUNCHER_MODE");mode&&contains_icase(mode,"bigpicture"))
        return FormFactor::SteamMachine;
#if defined(_WIN32)
    // Wine maps the Linux root to Z:. On a real Windows PC Z: is often a network drive, and opening a file on a
    // disconnected mapping blocks the first start for seconds (audit c_presets-11, 2026-12-17): only under Wine/Proton.
    if(running_under_wine()&&file_has_steamos_or_bazzite("Z:\\etc\\os-release"))
        return FormFactor::SteamMachine;
#else
    if(file_has_steamos_or_bazzite("/etc/os-release"))
        return FormFactor::SteamMachine;
#endif
    return FormFactor::Desktop;
}

// The GPU tier from the adapter DXGI reports. DedicatedVideoMemory of an "8 GB" board is a little under 8192 MB
// (typically 8031-8188), of a "4 GB" board about 3970-4080: the thresholds keep a margin, and model numbers match whole
// (audit c_presets-5, 2026-12-17). The tier sets the defaults below and the quality probe's ceiling
// (runtime/platform_quality_detect.inc); the probe measures what actually fits.
inline GpuTier classify_gpu_tier(uint32_t vendor_id,uint32_t device_id,const std::string &raw_adapter_name,
                                 uint64_t dedicated_vram_mb,bool is_uma,bool is_software,bool dxr_supported) {
    (void)device_id;
    using namespace hardware_detail;
    const std::string adapter_name=normalize_adapter_name(raw_adapter_name);
    // No adapter information at all (the query failed): the middle tier, as the probe treats a failed query (no cap),
    // not Low (audit c_presets-12, 2026-12-17).
    if(adapter_name.empty()&&!dedicated_vram_mb&&!is_uma&&!is_software)return GpuTier::Mid;
    // Low: software adapters, integrated/UMA GPUs, under 4 GB VRAM, or entry-level discrete cards.
    if(is_software||is_uma||dedicated_vram_mb<3500)
        return GpuTier::Low;
    // NVIDIA writes the MX parts without a space ("NVIDIA GeForce MX450").
    for(const char *entry:{"GTX 1050","GTX 1650","GTX 1630","GT 1030","RTX 2050","MX450","MX550","MX 450","MX 550",
                           "RX 550","RX 560","RX 6400","RX 6500","RX 5300","RX 5500",
                           "Arc A310","Arc A350","Arc A370","Arc A380"}){
        if(has_model(adapter_name,entry))return GpuTier::Low;
    }
    if(contains_icase(adapter_name,"UHD Graphics")||contains_icase(adapter_name,"Iris"))return GpuTier::Low;
    // Notebook parts reach about one desktop tier lower than their namesakes ("RTX 4090 Laptop GPU" is close to a desktop
    // RTX 4070 Ti): never Enthusiast (audit c_presets-6, 2026-12-17). The probe ceiling of High is the same.
    const bool mobile=is_mobile_gpu(adapter_name);

    // Enthusiast: DXR 1.1+ with 16 GB or more and a flagship model.
    if(dxr_supported&&dedicated_vram_mb>=14500){
        for(const char *flagship:{"RTX 3090","RTX 4080","RTX 4090","RTX 5080","RTX 5090",
                                  "RX 7900 XT","RX 9070 XT"}){
            if(has_model(adapter_name,flagship))return mobile?GpuTier::High:GpuTier::Enthusiast;
        }
    }

    // High: DXR 1.1+ with 8 GB or more and a performance-class model (flagships too: a notebook flagship, or one that
    // reports less memory).
    if(dxr_supported&&dedicated_vram_mb>=7500){
        for(const char *perf:{"RTX 2080","RTX 3070","RTX 3080","RTX 3090","RTX 4070","RTX 4080","RTX 4090",
                              "RTX 5070","RTX 5080","RTX 5090",
                              "RX 6800","RX 6900","RX 6950","RX 7700","RX 7800","RX 7900","RX 9070"}){
            if(has_model(adapter_name,perf))return GpuTier::High;
        }
    }

    // Mid: the known 4-8+ GB discrete classes (GTX 1060-1660, RTX 2060/2070/3050/3060/4060/5060, RX 5600-6750/7600,
    // Arc A580/A750/A770/B570/B580).
    for(const char *mid:{"GTX 1060","GTX 1070","GTX 1080","GTX 1660","RTX 2060","RTX 2070","RTX 3050","RTX 3060",
                         "RTX 4060","RTX 5060","RX 580","RX 590","RX 5600","RX 5700","RX 6600","RX 6650","RX 6700",
                         "RX 6750","RX 7600","RX 9060","Arc A5","Arc A7","Arc B5"}){
        const bool arc_family=std::strncmp(mid,"Arc ",4)==0;   // "Arc A7" covers A750 and A770
        if(arc_family?contains_icase(adapter_name,mid):has_model(adapter_name,mid))return GpuTier::Mid;
    }
    // A model this list does not know (a newer GeForce or Radeon, a workstation card such as "RTX 6000 Ada Generation")
    // with ray tracing and 12 GB or more is no mid-range card: High, so the probe may try ray tracing on it. Not Intel:
    // its discrete cards so far are mid-range whatever their memory (the A770 has 16 GB, the B580 12 GB), so an Arc the
    // list does not name stays Mid.
    const bool intel=vendor_id==0x8086u||contains_icase(adapter_name,"Intel")||contains_icase(adapter_name,"Arc ");
    if(dxr_supported&&dedicated_vram_mb>=12000&&!intel)return GpuTier::High;
    return GpuTier::Mid;
}

inline void apply_smart_base_defaults(PcSettings &s,FormFactor ff,GpuTier tier,
                                      int display_w,int display_h,int refresh_hz,
                                      bool gpu_pipeline,bool has_dlss,bool has_fsr,bool has_xess) {
    if(ff==FormFactor::SteamDeck){
        apply_steam_preset(s,SteamDevice::Deck,gpu_pipeline,has_fsr);
        return;
    }
    if(ff==FormFactor::SteamMachine){
        apply_steam_machine_defaults(s,tier,display_w,display_h,gpu_pipeline,has_dlss,has_fsr,has_xess);
        return;
    }

    // Desktop smart base defaults: crisp borderless native display, VRR-friendly pacing,
    // widescreen + high-res HUD, smooth interpolation when the GPU pipeline is active.
    // wide_gameplay is a gameplay option and keeps its value (default on).
    if(display_w>=320&&display_h>=240){
        s.width=display_w;
        s.height=display_h;
    }
    s.window_mode="borderless";
    s.fullscreen_refresh=0;
    s.vsync=true;
    s.vrr=true;
    s.render_cap=0;
    s.render_workers=0;
    s.widescreen=true;
    s.aspect_ratio="auto";
    s.hud_style="high_res";
    s.renderer=gpu_pipeline?"gpu_fast":"software";
    s.internal_scale=gpu_pipeline?0u:1u;
    s.scene_source=gpu_pipeline;
    s.interpolation=gpu_pipeline;
    s.interpolation_latency="automatic";
    s.frame_generation="off";
    s.low_latency=false;
    s.crt_preset="off";
    s.beam_simulation=false;

    if(!gpu_pipeline){
        graphics_disable_ray_tracing(s);
        s.volumetric_lighting=s.scene_depth_of_field=s.motion_blur="off";
        s.anisotropy=4u;
        s.hd_movies=s.hd_hud_textures="enhanced";
        s.audio_sound_design="enhanced";
        return;
    }
    // The window is borderless at the desktop's size: display_w/h and refresh_hz must be the desktop mode for the
    // upscaling choice (main.cpp passes them).
    apply_gpu_tier_enhancements(s,tier,display_w,display_h,refresh_hz,has_dlss,has_fsr,has_xess);
}

} // namespace gdl
