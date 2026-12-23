#include "quality_detect.h"
#include "pc_menu.h"
#include "ui/graphics_options.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace gdl {
const char *quality_level_name(int level){
    static const char *const names[]={"Off","Low","Medium","High"};
    return names[std::clamp(level,0,3)];
}
std::string quality_aa_name(const std::string &aa){
    if(aa=="dlaa")return "NVIDIA DLAA";
    if(aa=="fsr_native")return "FSR Native AA";
    if(aa=="xess_native")return "XeSS Native AA";
    if(aa=="dlss_quality")return "DLSS Quality";
    if(aa=="fsr_quality")return "FSR Quality";
    if(aa=="xess_quality")return "XeSS Quality";
    if(aa=="xess_ultra_quality")return "XeSS Ultra Quality";
    if(aa=="dlss_performance")return "DLSS Performance";
    if(aa=="fsr_performance")return "FSR Performance";
    if(aa=="xess_performance")return "XeSS Performance";
    return {};
}
std::string quality_performance_upscaler(const std::string &aa){
    if(aa=="dlss_quality")return "dlss_performance";
    if(aa=="fsr_quality")return "fsr_performance";
    if(aa=="xess_quality")return "xess_performance";
    return {};
}
namespace {
// The share of the output's pixels an anti-aliasing / upscaling mode renders (per axis 1/1.5 Quality, 1/1.7 Balanced,
// 1/2 Performance, 1/3 Ultra Performance; XeSS Ultra Quality 1/1.3); native modes and off render all of them.
double rendered_pixel_share(const std::string &aa){
    auto ends=[&](const char *suffix){const size_t n=std::strlen(suffix);return aa.size()>=n&&aa.compare(aa.size()-n,n,suffix)==0;};
    if(ends("_ultra_quality"))return 1.0/(1.3*1.3);
    if(ends("_ultra_performance"))return 1.0/9.0;
    if(ends("_quality"))return 1.0/2.25;
    if(ends("_balanced"))return 1.0/(1.7*1.7);
    if(ends("_performance"))return 0.25;
    return 1.0;
}
}
double quality_target_fps(const PcSettings &s,double refresh_hz){
    const double hz=refresh_hz>1?refresh_hz:60.0;
    return std::max(std::min(drawn_frame_rate(s,hz),kMaxTargetHz),1.0);
}
bool quality_fits(double gpu_ms,double target_fps){
    return gpu_ms>0&&std::isfinite(gpu_ms)&&gpu_ms<=1000.0/target_fps*kQualityHeadroom;
}
PcSettings quality_candidate_settings(const PcSettings &base,int level,const std::string &aa_mode,const QualityEnvironment &env){
    PcSettings s=base;
    // Measured and suggested on the picture it will be played with: from Arcade (30 pictures a second, 4:3) every budget
    // was that of 30 FPS and the suggestion kept 30.
    if(level>0)leave_arcade_original(s,PcSettings{});
    pc_menu_apply_enhancement_level(s,level);
    if(level>0)s.scene_source=true;
    if(!env.ray_tracing)graphics_disable_ray_tracing(s);
    s.aa_mode=aa_mode.empty()?std::string("off"):aa_mode;
    // MSAA never goes with ray tracing or the enhanced water (the menu's rule); the candidates use none.
    if(s.aa_mode.compare(0,4,"msaa")==0)s.aa_mode="off";
    s.quality_source="detected";
    return s;
}

double quality_test_measurement(size_t index){
    const char *spec=std::getenv("GDL_QUALITY_TEST_MS");
    if(!spec||!*spec)return -1;
    std::stringstream in(spec);std::string item;size_t i=0;
    while(std::getline(in,item,',')){if(i++==index)return std::atof(item.c_str());}
    return -1;
}
void quality_test_environment(QualityEnvironment &env){
    const char *spec=std::getenv("GDL_QUALITY_TEST_ENV");
    if(!spec||!*spec)return;
    std::stringstream in(spec);std::string item;
    while(std::getline(in,item,';')){
        const auto eq=item.find('=');if(eq==std::string::npos)continue;
        const std::string k=item.substr(0,eq),v=item.substr(eq+1);
        if(k=="hz")env.refresh_hz=std::atof(v.c_str());else if(k=="rt")env.ray_tracing=v!="0";
        else if(k=="native")env.native_aa=v=="none"?std::string():v;else if(k=="up")env.upscaler=v=="none"?std::string():v;
        else if(k=="gpu")env.gpu_name=v;else if(k=="max")env.max_level=std::clamp(std::atoi(v.c_str()),1,3);
        else if(k=="rt_probe")env.allow_rt_probe=v!="0";
        else if(k=="out"){const auto x=v.find('x');if(x!=std::string::npos){env.output_width=std::atoi(v.c_str());env.output_height=std::atoi(v.c_str()+x+1);}}
        else if(k=="light")env.light_rt=v!="0";
    }
}

QualityProbe::QualityProbe(const PcSettings &base,QualityEnvironment env):base_(base),env_(std::move(env)){
    const int top=std::clamp(env_.max_level,1,3);
    const bool probe_rt=env_.ray_tracing&&env_.allow_rt_probe;
    QualityEnvironment probe_env=env_;
    if(!probe_rt)probe_env.ray_tracing=false;
    // A card that can trace rays, probed without (Low / Mid GPU tiers): the RT levels say so in the plaque.
    const bool rt_stripped=env_.ray_tracing&&!env_.allow_rt_probe;
    const bool uhd=env_.output_width>=3840||env_.output_height>=2160;
    const std::string performance=uhd?quality_performance_upscaler(probe_env.upscaler):std::string();
    auto add=[&](int level,const std::string &aa,const QualityEnvironment &e,bool rt_off,bool light){
        QualityCandidate c{level,aa.empty()?std::string("off"):aa,quality_candidate_settings(base_,level,aa,e),-1,rt_off};
        if(light){apply_light_ray_tracing(c.settings);c.light_rt=true;}
        candidates_.push_back(std::move(c));
    };
    for(int level=top;level>=1;--level){
        const std::string native=level==3?probe_env.native_aa:std::string("off");
        const bool stripped=rt_stripped&&level>=2;
        add(level,native,probe_env,stripped,false);
        if(!probe_env.upscaler.empty())add(level,probe_env.upscaler,probe_env,stripped,false);
        if(!performance.empty()&&level>=2)add(level,performance,probe_env,stripped,false);
        if(level==2&&probe_rt){
            if(env_.light_rt){
                add(level,"off",probe_env,false,true);
                if(!probe_env.upscaler.empty())add(level,probe_env.upscaler,probe_env,false,true);
                if(!performance.empty())add(level,performance,probe_env,false,true);
            }
            // Medium without its ray tracing (see quality_detect.h), before Low
            QualityEnvironment raster=probe_env;raster.ray_tracing=false;
            add(level,"off",raster,true,false);
            if(!probe_env.upscaler.empty())add(level,probe_env.upscaler,raster,true,false);
        }
    }
}
const QualityCandidate *QualityProbe::current()const{return done()?nullptr:&candidates_[next_];}
// An upscaled candidate renders a share of the pixels of the last measured step of the same level and ray-tracing set
// (Quality 1/2.25 of native, Performance 0.56 of Quality): when that measurement, scaled by the share with 12.5% margin,
// is still over the budget, the upscaled one cannot fit either; it is not shown.
void QualityProbe::skip_hopeless(){
    while(!done()){
        const auto &c=candidates_[next_];
        if(c.aa_mode=="off"||c.aa_mode==env_.native_aa)return;
        const QualityCandidate *measured=nullptr;
        for(size_t i=next_;i-->0;){
            const auto &prev=candidates_[i];
            if(prev.level!=c.level||prev.rt_off!=c.rt_off||prev.light_rt!=c.light_rt)break;
            if(prev.measured_ms>0){measured=&prev;break;}
        }
        if(!measured)return;
        const double share=std::min(1.0,1.125*rendered_pixel_share(c.aa_mode)/rendered_pixel_share(measured->aa_mode));
        if(measured->measured_ms*share<=1000.0/quality_target_fps(c.settings,env_.refresh_hz)*kQualityHeadroom)return;
        candidates_[next_].measured_ms=0;++next_;
    }
}
void QualityProbe::report(double gpu_ms){
    if(done())return;
    auto &c=candidates_[next_];
    c.measured_ms=gpu_ms>0&&std::isfinite(gpu_ms)?gpu_ms:0;
    if(quality_fits(c.measured_ms,quality_target_fps(c.settings,env_.refresh_hz))){chosen_=int(next_);next_=candidates_.size();return;}
    ++next_;
    skip_hopeless();
}
QualityResult QualityProbe::result()const{
    QualityResult r;
    if(chosen_>=0){
        const auto &c=candidates_[size_t(chosen_)];
        r.level=c.level;r.aa_mode=c.aa_mode;r.settings=c.settings;r.measured_ms=c.measured_ms;r.rt_off=c.rt_off;r.light_rt=c.light_rt;
    }else{
        r.level=0;r.aa_mode="off";r.settings=quality_candidate_settings(base_,0,"off",env_);
    }
    r.target_fps=quality_target_fps(r.settings,env_.refresh_hz);
    r.budget_ms=1000.0/r.target_fps;
    r.title=std::string("Quality set to ")+quality_level_name(r.level);
    const std::string aa=quality_aa_name(r.aa_mode);
    if(!aa.empty()&&r.aa_mode!="dlaa"&&r.aa_mode!="fsr_native"&&r.aa_mode!="xess_native")r.title+=" with "+aa;
    if(r.rt_off)r.title+=", ray tracing off";
    else if(r.light_rt)r.title+=", light ray tracing";
    r.detail=env_.gpu_name.empty()?std::string("for this PC"):"for your "+env_.gpu_name;
    return r;
}

QualityRun::QualityRun(const PcSettings &base,QualityEnvironment env,double settle,double sample)
    :probe_(base,std::move(env)),settle_(settle),sample_(sample){}
bool QualityRun::tick(double now,double gpu_ms,PcSettings &show){
    if(finished_)return false;
    if(phase_start_<0){
        if(const auto *c=probe_.current()){phase_start_=now;show=c->settings;++shown_;return true;}
        finished_=true;show=probe_.result().settings;return true;
    }
    const double t=now-phase_start_;
    if(t<settle_)return false;
    if(gpu_ms>0&&(last_sample_<0||now-last_sample_>=0.1)){samples_.push_back(gpu_ms);last_sample_=now;}
    if(t<settle_+sample_)return false;
    double ms=0;
    if(!samples_.empty()){
        std::sort(samples_.begin(),samples_.end());
        ms=samples_[samples_.size()/2];
    }
    samples_.clear();last_sample_=-1;
    probe_.report(ms);
    // candidates skipped as hopeless count as done steps
    size_t measured=0;for(const auto &c:probe_.candidates())if(c.measured_ms>=0)++measured;
    steps_done_=measured;
    if(const auto *c=probe_.current()){phase_start_=now;show=c->settings;++shown_;return true;}
    finished_=true;show=probe_.result().settings;return true;
}
}
