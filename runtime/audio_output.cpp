#include "combat_audio.h"
#include "audio_output.h"
#include "protected_outputs.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <stdexcept>

namespace gdl {
HostAudioRate host_audio_rate(uint32_t numerator,uint32_t denominator) {
    if(!numerator||!denominator)throw std::invalid_argument("audio source rate must be a positive rational");
    const double rate=double(numerator)/denominator;
    if(rate<8000.0||rate>192000.0)throw std::invalid_argument("audio source rate is outside the host backend range");
    const auto nominal=unsigned((uint64_t(numerator)+denominator/2)/denominator);
    return {nominal,float(rate/nominal)};
}
std::vector<float> vegas_pcm_to_stereo(const int16_t *samples,size_t frames) {
    if(frames&&!samples)throw std::invalid_argument("missing DCS PCM samples");
    if(frames>std::numeric_limits<int>::max()/8)throw std::invalid_argument("DCS PCM block exceeds host queue bounds");
    std::vector<float> result(frames*2);
    for(size_t i=0;i<frames;i++) {
        result[i*2]=float(samples[i*2+1])*(1.0f/32768.0f);
        result[i*2+1]=float(samples[i*2])*(1.0f/32768.0f);
    }
    return result;
}
namespace {
// GDL_AUDIO_GAIN_DB overrides the default until a setting calls the setter.
float initial_gain_db() {
    if(const char *p=std::getenv("GDL_AUDIO_GAIN_DB"))if(*p){char *end=nullptr;const float v=std::strtof(p,&end);
        if(end&&!*end&&std::isfinite(v))return std::clamp(v,0.0f,kMaxHostOutputGainDb);}
    return kDefaultHostOutputGainDb;
}
std::atomic<float> host_gain_db{initial_gain_db()};
struct HostLevelState {
    double envelope=1.0;
    size_t hold_left=0;
    std::vector<float> cap;
    HostOutputLevelStats stats;
} host_level;
std::mutex host_level_mutex;
// GDL_HOST_AUDIO_TAP=FILE: diagnostic copy of exactly what is handed to the
// host stream (after gain/limiter, before SDL volume and resampling). Records:
// float64 source rate, uint32 frame count, interleaved float32 L,R.
void tap(const std::vector<float> &out,size_t frames,double rate) {
    static FILE *file=nullptr;static bool checked=false;
    if(!checked){checked=true;if(const char *p=std::getenv("GDL_HOST_AUDIO_TAP"))if(*p)file=std::fopen(p,"wb");}
    if(!file||!frames)return;
    const uint32_t n=uint32_t(frames);
    std::fwrite(&rate,8,1,file);std::fwrite(&n,4,1,file);std::fwrite(out.data(),4,frames*2,file);std::fflush(file);
}
}
void set_host_output_gain_db(float db) {
    if(!std::isfinite(db))throw std::invalid_argument("host output gain must be finite");
    host_gain_db.store(std::clamp(db,0.0f,kMaxHostOutputGainDb),std::memory_order_relaxed);
}
float host_output_gain_db(){return host_gain_db.load(std::memory_order_relaxed);}
HostOutputLevelStats host_output_level_stats(){std::lock_guard lock(host_level_mutex);return host_level.stats;}
namespace {
CombatVoices host_combat_voices; // shared by both host paths; guarded by host_level_mutex
// Conversion, combat contact sounds and input level statistics; caller holds host_level_mutex.
void host_mix_input(std::vector<float> &out,size_t frames,double rate) {
    if (frames) {
        unsigned ev = pending_combat_sounds.exchange(0, std::memory_order_relaxed);
        if (hd_gore_audio_active.load(std::memory_order_relaxed)) ev &= ~kSyntheticGoreMask;
        host_combat_voices.mix(out, rate, ev);
    }
    auto &st=host_level.stats;st.frames+=frames;
    for(size_t i=0;i<frames;i++)st.peak_in=std::max({st.peak_in,std::abs(out[2*i]),std::abs(out[2*i+1])});
}
}
std::vector<float> host_pcm_to_stereo_unity(const int16_t *samples,size_t frames,double rate) {
    auto out=vegas_pcm_to_stereo(samples,frames);
    std::lock_guard lock(host_level_mutex);
    host_mix_input(out,frames,rate);
    tap(out,frames,rate);
    return out;
}
std::vector<float> host_pcm_to_stereo(const int16_t *samples,size_t frames,double rate) {
    auto out=vegas_pcm_to_stereo(samples,frames);
    const float db=host_output_gain_db();
    std::lock_guard lock(host_level_mutex);
    host_mix_input(out,frames,rate);
    auto &st=host_level.stats;
    if(db<=0.0f){for(float v:out)st.peak_out=std::max(st.peak_out,std::abs(v));tap(out,frames,rate);return out;}
    if(!frames){tap(out,frames,rate);return out;}
    const float gain=std::pow(10.0f,db/20.0f),ceiling=0.8912509f; // -1 dBFS
    const double r_hz=std::max(rate,8000.0);
    const size_t look=size_t(std::clamp(std::lround(r_hz*0.0015),8L,128L));   // 1.5 ms intra-block look-ahead attack
    const size_t hold=size_t(std::clamp(std::lround(r_hz*0.0020),8L,192L));   // 2.0 ms peak hold across half-cycles
    const double release=1.0-std::exp(-1.0/(r_hz*0.2));
    auto &cap=host_level.cap;
    cap.resize(frames);
    bool any_over=false;
    for(size_t i=0;i<frames;i++) {
        float l=out[2*i]*gain,r=out[2*i+1]*gain;
        if(!std::isfinite(l))l=0.0f;
        if(!std::isfinite(r))r=0.0f;
        out[2*i]=l;out[2*i+1]=r;
        const float peak=std::max(std::abs(l),std::abs(r));
        if(peak>ceiling){cap[i]=ceiling/peak;any_over=true;}
        else cap[i]=1.0f;
    }
    double env=host_level.envelope;
    size_t hold_left=host_level.hold_left;
    if(!any_over&&env>=1.0) {
        hold_left=0;
        for(size_t i=0;i<frames;i++)st.peak_out=std::max({st.peak_out,std::abs(out[2*i]),std::abs(out[2*i+1])});
        host_level.hold_left=0;
        tap(out,frames,rate);
        return out;
    }
    if(any_over) {
        // Backward linear-slope envelope: smoothly glides gain down over 1.5 ms ahead of each peak (zero flat-top
        // clipping, zero latency, and guaranteed env <= ceiling/peak at every frame).
        const float max_drop=1.0f/float(look);
        for(size_t i=frames-1;i-->0;)cap[i]=std::min(cap[i],cap[i+1]+max_drop);
    }
    for(size_t i=0;i<frames;i++) {
        const float l=out[2*i],r=out[2*i+1],peak=std::max(std::abs(l),std::abs(r));
        if(cap[i]<1.0f)hold_left=hold;
        if(hold_left>0)--hold_left;
        else env+=(1.0-env)*release;
        if(double(cap[i])<env)env=double(cap[i]);
        if(cap[i]>=1.0f&&hold_left==0&&env>0.9999)env=1.0;
        if(env<1.0)++st.limited_frames;
        const float g=float(env);
        float ol=l*g,or_=r*g;
        if(ol>ceiling)ol=ceiling; else if(ol<-ceiling)ol=-ceiling;
        if(or_>ceiling)or_=ceiling; else if(or_<-ceiling)or_=-ceiling;
        out[2*i]=ol;out[2*i+1]=or_;
        st.peak_out=std::max({st.peak_out,std::abs(ol),std::abs(or_)});
    }
    host_level.envelope=env;
    host_level.hold_left=hold_left;
    tap(out,frames,rate);
    return out;
}
PcmCapture::PcmCapture(const std::string &path,uint64_t limit,const OutputPathGuard *plan):frame_limit_(limit) {
    if(path.empty()||!limit)throw std::invalid_argument("PCM capture needs a path and a positive frame limit");
    auto guard=plan?*plan:make_output_path_guard();
    guard.add_output(path,"audio capture");guard.validate_output(path,"audio capture");
    output_.open(path,std::ios::binary|std::ios::trunc);
    if(!output_)throw std::runtime_error("cannot create PCM capture");
    output_.write("GDLPCM1\0",8);
    put32(2);put32(1);put32(0);put32(16); // channels; ch0=right,ch1=left; signed16.
    if(!output_)throw std::runtime_error("PCM capture header write failed");
}
void PcmCapture::put32(uint32_t value) {
    for(unsigned i=0;i<4;i++)output_.put(char(value>>(i*8)));
}
void PcmCapture::write(const int16_t *samples,size_t count,uint32_t numerator,uint32_t denominator) {
    if(finished_)throw std::runtime_error("PCM capture is already closed");
    if(!count)return;
    if(!samples||!numerator||!denominator||count>UINT32_MAX)
        throw std::invalid_argument("invalid PCM capture block");
    if(count>frame_limit_-frames_)throw std::runtime_error("PCM capture frame limit reached before the next complete block");
    put32(numerator);put32(denominator);put32(uint32_t(count));
    for(size_t i=0;i<count*2;i++) {
        uint16_t value=uint16_t(samples[i]);
        output_.put(char(value));output_.put(char(value>>8));
    }
    if(!output_)throw std::runtime_error("PCM capture block write failed");
    frames_+=count;records_++;
}
void PcmCapture::finish() {
    if(finished_)return;
    output_.flush();if(!output_)throw std::runtime_error("PCM capture flush failed");
    output_.close();if(!output_)throw std::runtime_error("PCM capture close failed");
    finished_=true;
}
}
