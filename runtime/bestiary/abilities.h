#pragma once
#include "enemy_roster.h"
#include "journal.h"
#include "lab.h"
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
        float at=0,rage=0,volley_until=0,feed_until=0,bitten=0;
        bool volley=false;
        unsigned kills=0;
        float rush_until=0,rush_x=0,rush_z=0;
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
    static float rank(const Form& f) { return 1.f+.1f*float(f.rank()); }
    static bool volley(const Form& f) {return f.specialist() || f.family==Sorcerer || f.family==Imp;}
    static bool turbo(unsigned action) {return action>=0x3f && action<=0x46;}
    static float distance2(Ram r,unsigned p,unsigned cr) {
        float x=r.f32(cr+0x2c)-r.f32(p+0x34),z=r.f32(cr+0x34)-r.f32(p+0x3c);
        return x*x+z*z;
    }
    // The step of a charge, a pounce or a thrust. PlayerActionUpdate leaves a
    // push out while a Turbo runs (action class 7), so none of them ever left
    // the spot. Class 6, a throw, lets it through: the game writes the real
    // class again at the end of the same update. Its own walls, ledges, screen
    // edge and bodies stop the step like any other. Keep it up for a moment,
    // the game takes a third of a push away with every frame.
    void rush(Ram r,unsigned p,Charge& c) {
        if(!(c.at<c.rush_until))return;
        bool stop=!turbo(r.u32(p+0x228)) || r.u32(p+0x610) || r.u32(p+0x614);
        for(unsigned i=0;i<enemies && !stop;++i) {
            const unsigned e=first+i*stride;
            if(!target(r,e) || std::abs(r.f32(e+0x30)-r.f32(p+0x38))>4)continue;
            const float dx=r.f32(e+0x2c)-r.f32(p+0x34),dz=r.f32(e+0x34)-r.f32(p+0x3c),d=std::sqrt(dx*dx+dz*dz);
            stop=d-r.f32(e+0x21c)<1.8f && dx*c.rush_x+dz*c.rush_z>0;
        }
        if(stop) {c.rush_until=0;return;}
        r.put32(p+0x87c,6);
        put(r,p+0x800,c.rush_x);
        put(r,p+0x808,c.rush_z);
    }
    void burst(Ram r,unsigned p,Charge& c,float cost) {
        const Form& f=*c.form;
        if(volley(f)) {
            // THROW already sent its native volley at release. A close
            // Turbo or a B/C earns the spread on the next ordinary shot.
            if(r.u32(p+0x228)!=0x43 && r.u32(p+0x228)!=0x44) {
                c.volley=true;c.volley_until=c.at+loaded_time;
            }
            return;
        }
        if(f.family==Zombie) {c.feed_until=c.at+loaded_time;return;}
        // The game lets nobody move at more than 13.5 units a second.
        float reach=8.f,cone=-1.f,stop=0,thrust=0;
        switch(f.family) {
        case Grunt:reach=9;cone=.3f;stop=18;thrust=.33f;break;
        case Troll:reach=10;stop=30;break;
        case Skeleton:reach=7;stop=16;break;
        case Knight:reach=10;cone=.55f;stop=36;thrust=.2f;break;
        case Mummy:reach=8;stop=58;break;
        case Lizard:reach=11;cone=.6f;stop=14;thrust=.45f;break;
        case Tree:reach=13;stop=35;break;
        case Ice:reach=10;cone=0;stop=62;break;
        case Plague:reach=10;break;
        case Demon:reach=9;stop=20;break;
        case Golem:reach=14;stop=48;break;
        case Gargoyle:reach=11;cone=.35f;stop=30;thrust=.42f;break;
        case Priest:reach=11;stop=32;break;
        case Reaper:reach=9;stop=40;break;
        default:return;
        }
        const float x=r.f32(p+0x28),z=r.f32(p+0x30);
        const float tier=cost>=90?1.35f:cost>=50?1.15f:1.f;
        reach*=tier;
        if(thrust>0 && !r.u32(p+0x610) && !r.u32(p+0x614)) {
            c.rush_until=c.at+thrust;c.rush_x=13.f*x;c.rush_z=13.f*z;
            rush(r,p,c);
        }
        unsigned reached=0;
        for(unsigned i=0;i<enemies;++i) {
            const unsigned e=first+i*stride;
            if(!target(r,e) || std::abs(r.f32(e+0x30)-r.f32(p+0x38))>4)continue;
            const float d=distance2(r,p,e);
            if(!(d<=reach*reach))continue;
            const float dx=r.f32(e+0x2c)-r.f32(p+0x34),dz=r.f32(e+0x34)-r.f32(p+0x3c);
            if(cone>=0 && dx*x+dz*z<cone*std::sqrt(d))continue;
            ++reached;
            if(f.family==Plague)marks_[i]={r.u32(e+4),r.u32(e+0x26c),c.at};
            else {
                const int fields=int(stop*tier*rank(f));
                if(int32_t(r.u32(e+0x1f0))<fields)r.put32(e+0x1f0,fields);
            }
        }
        // Death takes what it drains. A crowd is no fountain of health.
        if(f.family==Reaper && reached) {
            const float hp=r.f32(p+0x758);
            if(hp<9999)put(r,p+0x758,std::min(9999.f,hp+9.f*float(std::min(reached,5u))));
        }
        lab.burst((p-console::kPlayers)/console::kPlayerSize,f.family,reached);
    }
public:
    void tick(Ram r) {
        const float now=time(r);
        for(unsigned i=0;i<4;++i) {
            const unsigned p=console::record(i);
            auto& c=charges_[i];
            const auto* f=active_form(i);
            if(!f || !valid(r,p)) {c={};weapons.charge(i,0);loaded_until[i]=0;continue;}
            float rage=r.f32(p+0x75c);
            const unsigned kills=r.u32(p+0x1cc);
            if(f!=c.form || now<c.at || now-c.at>1.f) {
                c={f,now,rage};
                c.kills=kills;
            }
            // The gauge fills in every class below 7, but never during a
            // Turbo. A push must not pay part of its price back.
            if(c.at<c.rush_until && rage>c.rage && rage<c.rage+20)put(r,p+0x75c,rage=c.rage);
            const float spent=c.rage-rage;
            c.rage=rage;c.at=now;
            const bool fired=spent>=27 && turbo(r.u32(p+0x228));
            const unsigned delta=kills-c.kills;
            c.kills=kills;
            journal.record(int(f-roster),delta<=64?delta:0,fired);
            if(fired)burst(r,p,c,spent);
            else rush(r,p,c);
            if(c.volley && now>c.volley_until)c.volley=false;
            // The spread waits for the end of the Turbo animation, and so
            // does a zombie's hunger: nobody bites during the blast.
            if(turbo(r.u32(p+0x228))) {
                if(c.volley)c.volley_until=now+loaded_time;
                if(now<c.feed_until)c.feed_until=now+loaded_time;
            }
            weapons.charge(i,c.volley && !f->specialist()?c.volley_until:0);
            loaded_until[i]=c.volley?c.volley_until:0;
        }
        if(r.u32(0x8021cc00)!=0x400f)marks_={};
        for(unsigned i=0;i<enemies;++i) { // for the companions' choice of target
            const auto& m=marks_[i];
            marked_until[i]=m.node && m.node==r.u32(first+i*stride+4)?m.at+mark_time:0;
        }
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
        c.volley=false;weapons.charge(i,0);loaded_until[i]=0.f;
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
            weapons.landed(r,i,"contact");
            const auto style=weapon(*f).style;
            if(style==Style::Venom)marks_[(cr-first)/stride]={r.u32(cr+4),r.u32(cr+0x26c),time(r)};
            // The countdown runs two fields at a time and can rest at -1.
            const int frames=style==Style::Chill?24:style==Style::Crush?15:style==Style::Thrust?7:0;
            if(frames && frames>int32_t(r.u32(cr+0x1f0)))r.put32(cr+0x1f0,frames);
        }
        if(f && f->family==Reaper && valid(r,p) && target(r,cr) && distance2(r,p,cr)<=49 && r.u32(p+0x228)>=0x17 && r.u32(p+0x228)<0x3d) {
            auto& c=charges_[i];
            const float hp=r.f32(p+0x758);
            // A little life with each touch, at most three times a second.
            if(c.form==f && time(r)>=c.bitten && hp<9999) {c.bitten=time(r)+.3f;put(r,p+0x758,std::min(9999.f,hp+2.f));}
        }
        if(!f || f->family!=Zombie || f->specialist() || !valid(r,p) || !target(r,cr) || distance2(r,p,cr)>49)return;
        auto& c=charges_[i];
        // Every bite heals, but once for each, however many it goes through.
        if(c.form!=f || time(r)>c.feed_until || time(r)<c.bitten)return;
        c.bitten=time(r)+.3f;
        const float hp=r.f32(p+0x758);
        if(hp<9999)put(r,p+0x758,std::min(9999.f,hp+10.f*rank(*f)));
    }
    void damage(Ram r,unsigned cr,unsigned i,uint64_t& bits) const {
        if(i>=4 || !valid(r,console::record(i)) || !target(r,cr))return;
        const auto& m=marks_[(cr-first)/stride];
        const float elapsed=time(r)-m.at;
        float factor=m.node && m.node==r.u32(cr+4) && r.u32(cr+0x26c)>=m.age && elapsed>=0 && elapsed<mark_time?1.2f:1.f;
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
            if(f->family==Demon || f->family==Priest)factor+=.2f*rank(*f);
            if(f->family==Golem || f->family==Gargoyle)factor+=.1f*rank(*f);
        }
        const float base=std::bit_cast<float>(uint32_t(bits));
        if(factor>1 && base>0 && base<10000)bits=std::bit_cast<unsigned>(base*factor);
    }
};
inline Abilities abilities;
}
