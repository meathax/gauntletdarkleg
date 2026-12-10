#include "quality_detect.h"
#include "pc_menu.h"
#include "ui/graphics_options.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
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
    return {};
}
double quality_target_fps(const PcSettings &s,double refresh_hz){
    const double hz=refresh_hz>1?refresh_hz:60.0;
    double fps=s.interpolation?std::min(hz,kMaxTargetHz):std::min(hz,60.0);
    if(s.render_cap)fps=std::min(fps,double(s.render_cap));
    return std::max(fps,1.0);
}
bool quality_fits(double gpu_ms,double target_fps){
    return gpu_ms>0&&std::isfinite(gpu_ms)&&gpu_ms<=1000.0/target_fps*kQualityHeadroom;
}
PcSettings quality_candidate_settings(const PcSettings &base,int level,const std::string &aa_mode,const QualityEnvironment &env){
    PcSettings s=base;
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
        else if(k=="gpu")env.gpu_name=v;
    }
}

QualityProbe::QualityProbe(const PcSettings &base,QualityEnvironment env):base_(base),env_(std::move(env)){
    for(int level=3;level>=1;--level){
        const std::string native=level==3?env_.native_aa:std::string("off");
        candidates_.push_back({level,native.empty()?std::string("off"):native,quality_candidate_settings(base_,level,native,env_),-1});
        if(!env_.upscaler.empty())candidates_.push_back({level,env_.upscaler,quality_candidate_settings(base_,level,env_.upscaler,env_),-1});
        if(level==2&&env_.ray_tracing){
            // Medium without its ray tracing (see quality_detect.h), before Low
            QualityEnvironment raster=env_;raster.ray_tracing=false;
            candidates_.push_back({level,"off",quality_candidate_settings(base_,level,"off",raster),-1,true});
            if(!env_.upscaler.empty())candidates_.push_back({level,env_.upscaler,quality_candidate_settings(base_,level,env_.upscaler,raster),-1,true});
        }
    }
}
const QualityCandidate *QualityProbe::current()const{return done()?nullptr:&candidates_[next_];}
// An upscaled candidate renders at most about half the pixels of the native one (Quality: 1/2.25): when the native
// measurement of the same level is more than twice the budget, the upscaled one cannot fit either; it is not shown.
void QualityProbe::skip_hopeless(){
    while(!done()){
        const auto &c=candidates_[next_];
        if(next_==0||c.aa_mode!=env_.upscaler||env_.upscaler.empty())return;
        const auto &prev=candidates_[next_-1];
        if(prev.level!=c.level||prev.rt_off!=c.rt_off||prev.measured_ms<=0)return;
        if(prev.measured_ms*0.5<=1000.0/quality_target_fps(c.settings,env_.refresh_hz)*kQualityHeadroom)return;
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
        r.level=c.level;r.aa_mode=c.aa_mode;r.settings=c.settings;r.measured_ms=c.measured_ms;r.rt_off=c.rt_off;
    }else{
        r.level=0;r.aa_mode="off";r.settings=quality_candidate_settings(base_,0,"off",env_);
    }
    r.target_fps=quality_target_fps(r.settings,env_.refresh_hz);
    r.budget_ms=1000.0/r.target_fps;
    r.title=std::string("Quality set to ")+quality_level_name(r.level);
    const std::string aa=quality_aa_name(r.aa_mode);
    if(!aa.empty()&&r.aa_mode!="dlaa"&&r.aa_mode!="fsr_native"&&r.aa_mode!="xess_native")r.title+=" with "+aa;
    if(r.rt_off)r.title+=", ray tracing off";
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
