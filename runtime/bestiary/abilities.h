#pragma once
#include "enemy_roster.h"
#include "journal.h"
#include "weapon.h"
#include "../console_play.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace gdl::bestiary {
// All timers run on game time. Stock commands, contact tests, damage
// resolution, kills and XP still run through the original game.
class Abilities {
    using Ram=console::Ram;
    static constexpr unsigned first=0x80220bb0, stride=0x368, enemies=28;
    struct Charge {
        const Form* form=nullptr;
        float at=0,rage=0,volley_until=0,drain_until=0;
        bool volley=false,drain=false;
        unsigned kills=0;
    };
    std::array<Charge,4> charges_{};
    struct Mark { uint32_t node=0,age=0; float at=0; };
    std::array<Mark,enemies> marks_{};
    static float time(Ram r) { return r.f32(0x8021cf58); }
    static bool valid(Ram r,unsigned p) {
        return r.u32(0x8021cc00)==0x400f && r.u32(p+0xc8)==1 && r.f32(p+0x758)>0 &&
               !(r.u32(p+0xfc)&0x400) && !r.u32(p+0x8d8) && !r.u16(p+0x1ae);
    }
    static bool target(Ram r,unsigned cr) {
        return cr>=first && cr<first+enemies*stride && (cr-first)%stride==0 &&
               r.u32(cr+0x9c)==1 && r.u32(cr)<0x18 && r.u32(cr)!=r.u32(0x8021d16c) &&
               r.u32(cr+4) && !r.u16(cr+0x2b4) && r.f32(cr+0x1e4)>0;
    }
    static void put(Ram r,unsigned a,float v) {if(std::isfinite(v))r.put32(a,std::bit_cast<uint32_t>(v));}
    static float rank(const Form& f) { return f.key[3]=='3'?1.2f:f.key[3]=='2'?1.1f:1.f; }
    static bool volley(const Form& f) {return f.specialist() || f.family==Sorcerer || f.family==Imp;}
    static bool turbo(unsigned action) {return action>=0x3f && action<=0x46;}
    static float distance2(Ram r,unsigned p,unsigned cr) {
        float x=r.f32(cr+0x2c)-r.f32(p+0x34),z=r.f32(cr+0x34)-r.f32(p+0x3c);
        return x*x+z*z;
    }
    void burst(Ram r,unsigned p,Charge& c,float cost) {
        const Form& f=*c.form;
        if(volley(f)) {
            // THROW already sent its native volley at release. A close
            // Turbo or a B/C earns the spread on the next ordinary shot.
            if(r.u32(p+0x228)!=0x43 && r.u32(p+0x228)!=0x44) {
                c.volley=true;c.volley_until=c.at+3;
            }
            return;
        }
        if(f.family==Zombie) {c.drain=true;c.drain_until=c.at+2;return;}
        float reach=8.f,cone=-1.f,stop=0,thrust=0;
        switch(f.family) {
        case Grunt:reach=9;cone=.3f;stop=18;thrust=13;break;
        case Troll:reach=10;stop=30;break;
        case Skeleton:reach=7;stop=16;break;
        case Knight:reach=10;cone=.55f;stop=36;thrust=10;break;
        case Mummy:reach=8;stop=58;break;
        case Lizard:reach=11;cone=.6f;stop=14;thrust=19;break;
        case Tree:reach=13;stop=35;break;
        case Ice:reach=10;cone=0;stop=62;break;
        case Plague:reach=10;break;
        default:return;
        }
        const float x=r.f32(p+0x28),z=r.f32(p+0x30);
        const float tier=cost>=90?1.35f:cost>=50?1.15f:1.f;
        reach*=tier;
        if(thrust>0 && !r.u32(p+0x610) && !r.u32(p+0x614)) {
            // Let the game's velocity decay and wall probes resolve the step.
            put(r,p+0x800,r.f32(p+0x800)+thrust*x);
            put(r,p+0x808,r.f32(p+0x808)+thrust*z);
        }
        for(unsigned i=0;i<enemies;++i) {
            const unsigned e=first+i*stride;
            if(!target(r,e) || std::abs(r.f32(e+0x30)-r.f32(p+0x38))>4)continue;
            const float d=distance2(r,p,e);
            if(!(d<=reach*reach))continue;
            const float dx=r.f32(e+0x2c)-r.f32(p+0x34),dz=r.f32(e+0x34)-r.f32(p+0x3c);
            if(cone>=0 && dx*x+dz*z<cone*std::sqrt(d))continue;
            if(f.family==Plague)marks_[i]={r.u32(e+4),r.u32(e+0x26c),c.at};
            else {
                const int fields=int(stop*tier*rank(f));
                if(int32_t(r.u32(e+0x1f0))<fields)r.put32(e+0x1f0,fields);
            }
        }
    }
public:
    void tick(Ram r) {
        const float now=time(r);
        for(unsigned i=0;i<4;++i) {
            const unsigned p=console::record(i);
            auto& c=charges_[i];
            const auto* f=active_form(i);
            if(!f || !valid(r,p)) {c={};continue;}
            const float rage=r.f32(p+0x75c);
            const unsigned kills=r.u32(p+0x1cc);
            if(f!=c.form || now<c.at || now-c.at>1.f) {
                c={f,now,rage};
                c.kills=kills;
            }
            const float spent=c.rage-rage;
            c.rage=rage;c.at=now;
            const bool fired=spent>=27 && turbo(r.u32(p+0x228));
            const unsigned delta=kills-c.kills;
            c.kills=kills;
            journal.record(int(f-roster),delta<=64?delta:0,fired);
            if(fired)burst(r,p,c,spent);
        }
        if(r.u32(0x8021cc00)!=0x400f)marks_={};
    }
    void shot(Ram r,unsigned p,unsigned sp) {
        if(p<console::kPlayers || (p-console::kPlayers)%console::kPlayerSize)return;
        const unsigned i=(p-console::kPlayers)/console::kPlayerSize;
        const auto* f=active_form(i);
        if(!f || !volley(*f) || !valid(r,p) || (sp&0x1fffffffu)+24>r.size)return;
        auto& c=charges_[i];
        const unsigned flags=r.u32(sp+16);
        const bool release=(flags&0x2000000) && r.u32(sp+20)==2;
        if(!release && !(c.form==f && c.volley && time(r)<=c.volley_until))return;
        c.volley=false;
        if((flags&0x580000) || (r.u32(p+0xfc)&0xc000))return;
        // Use the native three/five shot fan, preserving pickup precedence.
        unsigned free=0;
        for(unsigned n=0;n<48;++n)if(!r.u32(0x8022d610+n*0xd8))++free;
        if(free>=6)r.put32(sp+16,flags|(f->shot==Arrow && free>=9?0x400000u:0x80000u));
    }
    void hit(Ram r,unsigned p,unsigned cr) {
        if(p<console::kPlayers || (p-console::kPlayers)%console::kPlayerSize)return;
        const unsigned i=(p-console::kPlayers)/console::kPlayerSize;
        const auto* f=active_form(i);
        if(f && weapons.current(i)==f && !weapon(*f).ranged() && valid(r,p) && target(r,cr) &&
           distance2(r,p,cr)<=100 && r.u32(p+0x228)>=0x17 && r.u32(p+0x228)<0x3d) {
            const auto style=weapon(*f).style;
            if(style==Style::Venom)marks_[(cr-first)/stride]={r.u32(cr+4),r.u32(cr+0x26c),time(r)};
            const unsigned frames=style==Style::Chill?24:style==Style::Crush?15:style==Style::Thrust?7:0;
            if(frames>r.u32(cr+0x1f0))r.put32(cr+0x1f0,frames);
        }
        if(!f || f->family!=Zombie || f->specialist() || !valid(r,p) || !target(r,cr) || distance2(r,p,cr)>49)return;
        auto& c=charges_[i];
        if(c.form!=f || !c.drain || time(r)>c.drain_until)return;
        c.drain=false;
        const float hp=r.f32(p+0x758);
        if(hp<9999)put(r,p+0x758,std::min(9999.f,hp+10.f*rank(*f)));
    }
    void damage(Ram r,unsigned cr,unsigned i,uint64_t& bits) const {
        if(i>=4 || !valid(r,console::record(i)) || !target(r,cr))return;
        const auto& m=marks_[(cr-first)/stride];
        const float elapsed=time(r)-m.at;
        float factor=m.node && m.node==r.u32(cr+4) && r.u32(cr+0x26c)>=m.age && elapsed>=0 && elapsed<4?1.2f:1.f;
        const auto* f=active_form(i);
        const auto p=console::record(i);
        if(f && weapons.current(i)==f && !weapon(*f).ranged() && distance2(r,p,cr)<=100 &&
           r.u32(p+0x228)>=0x17 && r.u32(p+0x228)<0x3d) {
            const auto style=weapon(*f).style;
            factor+=style==Style::Crush?.95f:style==Style::Thrust?.7f:style==Style::Cut?.75f:.55f;
        }
        if(f && !f->specialist() && turbo(r.u32(console::record(i)+0x228))) {
            if(f->family==Skeleton)factor+=.18f*rank(*f);
            if(f->family==Grunt || f->family==Lizard)factor+=.12f*rank(*f);
        }
        const float base=std::bit_cast<float>(uint32_t(bits));
        if(factor>1 && base>0 && base<10000)bits=std::bit_cast<unsigned>(base*factor);
    }
};
inline Abilities abilities;
}
