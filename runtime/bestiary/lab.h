#pragma once
#include "enemy_roster.h"
#include "../console_play.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace gdl::bestiary {
// GDL_BESTIARY_LAB=FILE writes one line for every action, shot, hit and Turbo
// of the four seats, heroes and forms alike. tools/companion/form_lab.py turns
// them into its table. This only reads: a run plays the same with or without it.
//   A time seat old new rage health          the action changed
//   S time seat action flags                 missiles left the hand
//   H time seat creature kind damage life distance action caller
//   T time seat spent action                 the gauge paid for a Turbo
//   B time seat family reached              ... and its burst caught this many
// GDL_BESTIARY_GAUGE=40, 70, 100 or a list of them is for pictures of the
// Turbos: it holds the gauge of every form at that tier between two of them,
// and goes on to the next one after each. This does write.
class Lab {
    using Ram=console::Ram;
    struct Seat {unsigned action=~0u;float rage=0;size_t tier=0;};
    std::array<Seat,4> seats_{};
    std::FILE* file_=nullptr;
    double now_=0;
    std::vector<float> gauge_;
public:
    Lab() {
        if(const char* path=std::getenv("GDL_BESTIARY_LAB");path && *path)file_=std::fopen(path,"w");
        for(const char* gauge=std::getenv("GDL_BESTIARY_GAUGE");gauge && *gauge;) {
            char* end=nullptr;
            const float value=std::strtof(gauge,&end);
            if(end==gauge)break;
            gauge_.push_back(value);
            gauge=*end==','?end+1:end;
        }
    }
    Lab(const Lab&)=delete;
    Lab& operator=(const Lab&)=delete;
    ~Lab() {if(file_)std::fclose(file_);}
    bool on() const {return file_!=nullptr;}
    void clock(double seconds) {now_=seconds;}
    void hold_gauge(Ram r) {
        if(gauge_.empty() || r.u32(0x8021cc00)!=0x400f)return;
        for(unsigned i=0;i<4;++i) {
            const unsigned p=console::record(i),action=r.u32(p+0x228);
            if(!active_form(i) || r.u32(p+0xc8)!=1)continue;
            const auto blast=[](unsigned a) {return a>=0x3f && a<=0x46;};
            if(!blast(action))r.put32(p+0x75c,std::bit_cast<unsigned>(gauge_[seats_[i].tier%gauge_.size()]));
            else if(seats_[i].action!=~0u && !blast(seats_[i].action))++seats_[i].tier;
        }
    }
    void frame(Ram r) {
        hold_gauge(r);
        if(!file_)return;
        for(unsigned i=0;i<4;++i) {
            const unsigned p=console::record(i);
            auto& s=seats_[i];
            if(r.u32(0x8021cc00)!=0x400f || r.u32(p+0xc8)!=1) {s.action=~0u;s.rage=0;continue;}
            const unsigned action=r.u32(p+0x228);
            const float rage=r.f32(p+0x75c);
            if(s.action!=~0u && s.rage-rage>=27)
                std::fprintf(file_,"T %.3f %u %.0f %x\n",now_,i,s.rage-rage,action);
            if(action!=s.action)
                std::fprintf(file_,"A %.3f %u %x %x %.1f %.1f\n",now_,i,s.action&0xffffu,action,rage,r.f32(p+0x758));
            s.action=action;s.rage=rage;
        }
    }
    void shot(Ram r,unsigned p,unsigned sp) {
        if(!file_ || p<console::kPlayers || (p-console::kPlayers)%console::kPlayerSize)return;
        std::fprintf(file_,"S %.3f %u %x %x\n",now_,(p-console::kPlayers)/console::kPlayerSize,r.u32(p+0x228),r.u32(sp+16));
    }
    void damage(Ram r,unsigned cr,unsigned seat,uint32_t bits,unsigned caller) {
        if(!file_ || seat>=4)return;
        const unsigned p=console::record(seat);
        const float x=r.f32(cr+0x2c)-r.f32(p+0x34),z=r.f32(cr+0x34)-r.f32(p+0x3c);
        std::fprintf(file_,"H %.3f %u %u %u %.2f %.2f %.2f %x %x\n",now_,seat,(cr-0x80220bb0u)/0x368u,r.u32(cr),
            std::bit_cast<float>(bits),r.f32(cr+0x1e4),std::sqrt(x*x+z*z),r.u32(p+0x228),caller);
    }
    void burst(unsigned seat,unsigned family,unsigned reached) {
        if(file_)std::fprintf(file_,"B %.3f %u %u %u\n",now_,seat,family,reached);
    }
};
inline Lab lab;
} // namespace gdl::bestiary
