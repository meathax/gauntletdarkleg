#include "ui_sounds.h"
#include "audio_master_bus.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>

namespace gdl {
namespace {
constexpr double kPi=3.14159265358979323846;
constexpr int kRate=UiSounds::kRate;

// Deterministic noise (no global RNG state).
struct Noise {
    uint32_t state=0x9E3779B9u;
    float next(){state^=state<<13;state^=state>>17;state^=state<<5;return float(state)*(2.0f/4294967296.0f)-1.0f;}
};

// A soft knock on stone: low-passed noise with a very short decay over a dull low thump.
void stone_tap(std::vector<float> &mono,size_t at,float level,float thump_hz){
    Noise noise;float low=0;
    const size_t length=size_t(0.09*kRate);
    if(mono.size()<at+length)mono.resize(at+length,0.0f);
    for(size_t i=0;i<length;++i){
        const double t=double(i)/kRate;
        const float attack=float(std::min(1.0,t/0.0015));
        low+=0.16f*(noise.next()-low);                       // one-pole low-pass, about 1.3 kHz
        const float grit=low*float(std::exp(-t/0.012));
        const float body=float(std::sin(2*kPi*thump_hz*t)*std::exp(-t/0.035));
        mono[at+i]+=level*attack*(0.55f*grit+0.45f*body);
    }
}
// A struck bronze bell: inharmonic partials (ratios of a small church bell) decaying at
// their own rates; `muffle` shortens and darkens it, `bend` lets the pitch sag a little.
void bell(std::vector<float> &mono,size_t at,double f0,float level,double length_s,double muffle,double bend){
    static constexpr double ratio[6]={0.5,1.0,1.19,1.5,2.0,2.74};
    static constexpr double amp[6]={0.32,1.0,0.42,0.30,0.22,0.12};
    static constexpr double decay[6]={0.95,0.62,0.48,0.34,0.24,0.14};
    const size_t length=size_t(length_s*kRate);
    if(mono.size()<at+length)mono.resize(at+length,0.0f);
    double phase[6]={};
    for(size_t i=0;i<length;++i){
        const double t=double(i)/kRate;
        const double sag=1.0-bend*(1.0-std::exp(-t/0.25));
        const double attack=std::min(1.0,t/0.004);
        double v=0;
        for(int k=0;k<6;++k){
            const double hi=k>=4?1.0-muffle:1.0;
            phase[k]+=2*kPi*f0*ratio[k]*sag/kRate;
            v+=amp[k]*hi*std::sin(phase[k])*std::exp(-t/(decay[k]*(1.0-0.55*muffle)));
        }
        mono[at+i]+=float(level*attack*v);
    }
}
// Stereo with two faint early reflections (a stone hall), then peak-normalised.
std::vector<float> to_stereo(const std::vector<float> &mono,float peak){
    const size_t dl=size_t(0.071*kRate),dr=size_t(0.097*kRate);
    const size_t frames=mono.size()+std::max(dl,dr);
    std::vector<float> out(frames*2,0.0f);
    for(size_t i=0;i<mono.size();++i){
        out[2*i]+=mono[i];out[2*i+1]+=mono[i];
        out[2*(i+dl)]+=0.20f*mono[i];out[2*(i+dr)+1]+=0.20f*mono[i];
    }
    float top=0;for(float v:out)top=std::max(top,std::fabs(v));
    if(top>0)for(auto &v:out)v*=peak/top;
    // 5 ms fade at the end so nothing clicks.
    const size_t fade=size_t(0.005*kRate);
    for(size_t i=0;i<fade&&i<frames;++i){const float k=float(i)/float(fade);out[2*(frames-1-i)]*=k;out[2*(frames-1-i)+1]*=k;}
    return out;
}
}

std::vector<float> synthesise_ui_sound(UiSound sound){
    std::vector<float> mono;
    switch(sound){
    case UiSound::Move:stone_tap(mono,0,1.0f,165.0);return to_stereo(mono,0.06f);
    case UiSound::Select:
        stone_tap(mono,0,0.5f,140.0);bell(mono,0,329.63,0.6f,0.95,0.0,0.0);return to_stereo(mono,0.15f);
    case UiSound::Back:
        stone_tap(mono,0,0.6f,120.0);bell(mono,0,220.0,0.6f,0.55,0.6,0.015);return to_stereo(mono,0.11f);
    case UiSound::Turbo1:   // turbo tier 1: one bright bell (A5) over a light tap
        stone_tap(mono,0,0.35f,170.0);bell(mono,0,880.00,0.55f,0.7,0.0,0.0);return to_stereo(mono,0.13f);
    case UiSound::Turbo2:   // tier 2: a rising pair (A5, C#6), the second stronger
        stone_tap(mono,0,0.45f,150.0);bell(mono,0,880.00,0.45f,0.5,0.0,0.0);bell(mono,size_t(0.07*48000),1108.73,0.6f,0.8,0.0,0.0);
        return to_stereo(mono,0.15f);
    case UiSound::Turbo3:   // full: a heavy stone thump and a rising A major arpeggio ringing out (A4, E5, A5, C#6)
        stone_tap(mono,0,1.0f,95.0);bell(mono,0,440.00,0.5f,1.0,0.2,0.0);bell(mono,size_t(0.06*48000),659.26,0.5f,0.95,0.0,0.0);
        bell(mono,size_t(0.12*48000),880.00,0.55f,0.95,0.0,0.0);bell(mono,size_t(0.18*48000),1108.73,0.6f,1.0,0.0,0.0);
        return to_stereo(mono,0.19f);
    default:{
        // A player joins: the bell at that player's note (D, E, G, A: one open chord together).
        static constexpr double note[4]={293.66,329.63,392.00,440.00};
        const int p=int(sound)-int(UiSound::Join1);
        stone_tap(mono,0,0.45f,140.0);bell(mono,0,note[std::clamp(p,0,3)],0.6f,1.1,0.0,0.0);
        return to_stereo(mono,0.16f);
    }
    }
}

void UiSounds::close(){
    const bool sdl_audio=(SDL_WasInit(SDL_INIT_AUDIO)&SDL_INIT_AUDIO)!=0;
    for(auto *&s:streams_){
        if(s){
            if(sdl_audio){MasterBus::get().remove(static_cast<SDL_AudioStream*>(s));SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(s));}
            s=nullptr;
        }
    }
    device_=0;   // the device belongs to the master bus (audio_master_bus.h), which closes it
    ok_=false;
}
UiSounds::~UiSounds(){ close(); }
bool UiSounds::open(){
    if(ok_&&MasterBus::get().device())return true; // (SDL moves a logical device of the default to the new default itself when the old one goes away)
    if(ok_)close();   // the bus was closed under us: start over on the next device
    // A failed open is retried at most every 5 seconds, so menu sounds recover after the device returns.
    const uint64_t now=SDL_GetTicks();
    if(tried_&&now-last_try_ms_<5000)return false;
    tried_=true;last_try_ms_=now;
    if(const char *v=std::getenv("GDL_MENU_SOUNDS");v&&std::string(v)=="0")return false;
    if(!(SDL_WasInit(SDL_INIT_AUDIO)&SDL_INIT_AUDIO)&&!SDL_InitSubSystem(SDL_INIT_AUDIO))return false;
    // The menu sounds are sources of the master bus: they share the game's device (the sum of every sound goes through
    // one final limiter) and keep playing while the game is paused.
    SDL_AudioSpec spec{};spec.format=SDL_AUDIO_F32;spec.channels=2;spec.freq=kRate;
    auto &bus=MasterBus::get();
    const SDL_AudioDeviceID device=bus.open_current();
    SDL_AudioSpec dst{};
    if(!device||!bus.mix_spec(dst)){std::cout<<"Menu sounds: no playback device ("<<SDL_GetError()<<")"<<std::endl;return false;}
    device_=device;
    for(size_t i=0;i<size_t(UiSound::Count);++i){
        SDL_AudioStream *stream=SDL_CreateAudioStream(&spec,&dst);
        if(!stream)continue;
        bus.add(stream,false);
        streams_[i]=stream;pcm_[i]=synthesise_ui_sound(UiSound(i));
    }
    ok_=true;
    return true;
}
void UiSounds::play(UiSound sound,float volume){
    if(sound==UiSound::Count||volume<=0.0f||!open())return;
    auto *stream=static_cast<SDL_AudioStream*>(streams_[size_t(sound)]);
    if(!stream)return;
    // Each sound has its own stream: a new tap restarts the tap without cutting a ringing bell.
    SDL_ClearAudioStream(stream);
    SDL_SetAudioStreamGain(stream,std::clamp(volume,0.0f,1.0f));
    const auto &pcm=pcm_[size_t(sound)];
    SDL_PutAudioStreamData(stream,pcm.data(),int(pcm.size()*sizeof(float)));
}

}
