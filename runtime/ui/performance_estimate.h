#ifndef GDL_PERFORMANCE_ESTIMATE_H
#define GDL_PERFORMANCE_ESTIMATE_H
// GPU time estimate for the Enhancements tab's readout (runtime/pc_menu.cpp). Header only; depends on settings.h and
// graphics_options.h.
//
// Every figure is a measurement from docs/NEXTGEN_SUMMARY.md section 2 (RTX 4090, scene renderer GPU time, medians of
// eight scenes at 2560 x 1440 and 3840 x 2160), docs/scene_render.md 19.5 (water, swamp scene) and the catalogue note
// of contact_shadows (ray-traced contact shadows, 1440p). A cost is linear in the rendered pixel count between the two
// measured sizes (and extrapolated outside them, never below zero). Levels below the measured one use the measured
// level's cost (an upper bound: only the strongest level of most options was measured). The options with no measurement
// of their own share the remainder of the measured "everything max" row (6.41 ms / 11.07 ms) in proportion to their
// GpuCost weights, so the model reproduces that row exactly. Motion blur is a presenter step costed at the output size.
// The result is the 3D scene's GPU time per drawn frame on an RTX 4090; the menu scales it by the ratio between the
// time measured in this session and this model for the same (saved) settings when the host measured one.
#include "graphics_options.h"
#include "settings.h"
#include <algorithm>
#include <cstring>
#include <string>

namespace gdl::perf {

constexpr double kPixels1440=2560.0*1440.0,kPixels4k=3840.0*2160.0,kPixels1080=1920.0*1080.0;

// A measured pair: GPU ms at 1440p and at 4K render size.
struct Cost { double at1440=0,at4k=0; };
inline double at(Cost c,double pixels){
    const double t=(pixels-kPixels1440)/(kPixels4k-kPixels1440);
    return std::max(0.0,c.at1440+(c.at4k-c.at1440)*t);
}

// Per-axis render scale of an anti-aliasing / upscaler choice (aa_mode): 1 renders at the output size.
inline double render_axis_scale(const std::string &aa_mode){
    auto ends=[&](const char *suffix){const size_t n=std::strlen(suffix);return aa_mode.size()>=n&&aa_mode.compare(aa_mode.size()-n,n,suffix)==0;};
    if(aa_mode.rfind("dlss_",0)!=0&&aa_mode.rfind("fsr_",0)!=0&&aa_mode.rfind("xess_",0)!=0)return 1.0;
    if(ends("_native"))return 1.0;
    if(ends("ultra_quality"))return 1.0/1.3;
    if(ends("ultra_performance"))return 1.0/3.0;
    if(ends("quality"))return 1.0/1.5;
    if(ends("balanced"))return 1.0/1.7;
    if(ends("performance"))return 0.5;
    return 1.0;
}

// The options the measurements name. Anything else in graphics_options() shares the remainder.
inline bool measured_option(const char *key){
    static const char *const keys[]={"ray_traced_lighting","ray_traced_gi","path_tracing","volumetric_lighting","contact_shadows",
        "parallax_relief","water_quality","gpu_fx","decals","special_fx","motion_blur","scene_depth_of_field","material_model"};
    for(const char *k:keys)if(std::strcmp(k,key)==0)return true;
    return false;
}
// material_model is not in that list for its shading (unmeasured) but for its material maps; it is weighted below.
inline double unmeasured_weight(const PcSettings &s){
    double weight=0;
    for(const auto &option:graphics_options()){
        // Depth of field (measured_option) runs only outside play (menus, cut-scenes): no cost in play frames.
        const bool shared=!measured_option(option.key)||std::strcmp(option.key,"material_model")==0;
        if(!shared)continue;
        // Weighed against the option's own default: the measured rows were taken with the defaults (bounce quality high,
        // bounce depth 2, living slimes and slime generators on), so a default costs nothing extra and a choice below it
        // is not credited.
        weight+=double(std::max(0,int(graphics_cost(option,s))-int(graphics_choice(option,graphics_default(option)).cost)));
    }
    return weight;
}
inline double unmeasured_weight_max(){
    PcSettings s;
    for(const auto &option:graphics_options())s.*option.member=option.choices.back().value;
    return unmeasured_weight(s);
}

// The measured terms alone (no remainder), GPU ms at `pixels` rendered pixels.
inline double measured_terms(const PcSettings &s,double pixels){
    double ms=at({0.25,0.51},pixels);                                  // arcade (everything off)
    const bool rt=s.ray_traced_lighting!="off",gi=s.ray_traced_gi!="off",pt=s.path_tracing!="off";
    const bool traced=rt||gi||pt,lit=rt||gi;
    if(traced)ms+=at({1.79,4.69},pixels);                              // a ray-traced scene (RT High row)
    if(s.ray_traced_lighting=="ultra")ms+=at({0.37,0.29},pixels);     // RT Ultra over High
    if(gi&&!pt)ms+=at({1.01,1.78},pixels);                             // GI High on RT High
    if(pt)ms+=at({1.47,2.93},pixels);                                  // path tracing High (replaces GI)
    if(traced&&s.rt_world_geometry=="full")ms+=at({0.30,0.10},pixels);
    if(lit&&s.volumetric_lighting!="off")ms+=at({0.63,0.16},pixels);  // fog High on RT High
    if(s.contact_shadows!="off"){
        if(rt)ms+=at(s.contact_shadows=="high"?Cost{0.15,0.15*kPixels4k/kPixels1440}:Cost{0.10,0.10*kPixels4k/kPixels1440},pixels);
        else ms+=at({0.31,0.85},pixels);                               // screen space, High
    }
    const bool pbr=s.material_model!="original"||s.material_remaster;
    if(pbr&&s.material_maps=="high")ms+=at({0.15,0.32},pixels);
    if(s.parallax_relief!="off")ms+=at({0.26,0.51},pixels);
    if(s.water_quality!="off"){
        if(traced&&s.water_quality=="ultra")ms+=at({0.24,0.24*kPixels4k/kPixels1440},pixels);
        else ms+=at(s.water_quality=="standard"?Cost{0.07,0.16}:s.water_quality=="enhanced"?Cost{0.08,0.17}:Cost{0.08,0.19},pixels);
    }
    if(s.gpu_fx!="off")ms+=at({0.02,0.03},pixels);
    if(s.decals!="off")ms+=at({0.01,0.00},pixels);
    if(s.special_fx!="off")ms+=at(s.special_fx=="high"?Cost{0.03,0.06}:Cost{0.02,0.04},pixels);   // special_fx lights + L1 (fxcore estimate)
    return ms;
}
// The measured "everything max" row (PT High, RT Ultra, every option at its strongest), docs/NEXTGEN_SUMMARY.md 2.1.
inline PcSettings everything_max(){
    PcSettings s;
    for(const auto &option:graphics_options())if(std::strcmp(option.key,"motion_blur")!=0)s.*option.member=option.choices.back().value;
    s.rt_world_geometry="full";s.material_remaster=true;s.material_maps="high";
    return s;
}
inline double remainder_at(double pixels){
    static const double r1440=std::max(0.0,6.41-measured_terms(everything_max(),kPixels1440));
    static const double r4k=std::max(0.0,11.07-measured_terms(everything_max(),kPixels4k));
    return at({r1440,r4k},pixels);
}

// Estimated 3D scene GPU ms per drawn frame on an RTX 4090. `output_pixels` is the window's pixel count; the scene is
// rendered at the upscaler's input size.
inline double scene_gpu_ms(const PcSettings &s,double output_pixels){
    const double axis=render_axis_scale(s.aa_mode);
    const double pixels=output_pixels*axis*axis;
    double ms=measured_terms(s,pixels);
    static const double max_weight=unmeasured_weight_max();
    if(max_weight>0)ms+=remainder_at(pixels)*unmeasured_weight(s)/max_weight;
    // MSAA multiplies the scene's shading of edges; no measurement exists, so it is not estimated (the menu says so).
    if(s.motion_blur!="off"){
        const bool high=s.motion_blur=="high";
        const double t=(output_pixels-kPixels1080)/(kPixels4k-kPixels1080);
        ms+=std::max(0.0,(high?0.12:0.10)+((high?0.50:0.35)-(high?0.12:0.10))*t);
    }
    return ms;
}
// Whether the estimate covers these settings: MSAA was never measured with the scene renderer.
inline bool estimate_covers(const PcSettings &s){return s.aa_mode.compare(0,4,"msaa")!=0;}

}
#endif
