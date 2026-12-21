#pragma once
#include "enemy_roster.h"
#include "../console_play.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace gdl::bestiary {
// Three regular ranks per bank. The A and B trees use their own throw
// sequences. Never call EnemyAttackResolve with a player as its owner.
enum class Style { Cut, Thrust, Crush, Claw, Chill, Venom, Bow, Lob };
struct Weapon {
    const char* name;
    Style style;
    bool ranged() const {return style==Style::Bow || style==Style::Lob;}
    float recovery() const {
        switch(style) {
        case Style::Thrust:return .36f;
        case Style::Claw:return .32f;
        case Style::Crush:return .61f;
        case Style::Bow:return .54f;
        case Style::Lob:return .73f;
        default:return .46f;
        }
    }
};
inline constexpr Weapon weapon(const Form& f) {
    using enum Style;
    if(f.key[3]=='A')return {"Bow shot",Bow};
    if(f.key[3]=='B')return {"Bomb toss",Lob};
    constexpr Weapon moves[][3]={
        {{"Axe slash",Cut},{"Twin slash",Cut},{"Heavy cleave",Crush}},
        {{"Blade swipe",Cut},{"Sword slash",Cut},{"Heavy smash",Crush}},
        {{"Spear thrust",Thrust},{"Sword slash",Cut},{"Bone cleave",Crush}},
        {{"Blade strike",Cut},{"Hammer smash",Crush},{"Knight cleave",Crush}},
        {{"Pike thrust",Thrust},{"Sickle slash",Cut},{"Axe chop",Crush}},
        {{"Claw rake",Claw},{"Cursed grasp",Claw},{"Royal smash",Crush}},
        {{"Blade strike",Cut},{"Sword sweep",Cut},{"Arcane swipe",Claw}},
        {{"Claw strike",Claw},{"Hunter slash",Cut},{"Heavy chop",Crush}},
        {{"Branch lash",Thrust},{"Thorn sweep",Cut},{"Bough smash",Crush}},
        {{"Frost strike",Chill},{"Frozen pick",Chill},{"Ice cleave",Chill}},
        {{"Poison strike",Venom},{"Toxic slash",Venom},{"Plague blow",Venom}},
        {{"Imp swipe",Claw},{"Fiery rake",Claw},{"Hell swipe",Claw}}
    };
    static_assert(std::size(moves)==FamilyCount);
    return moves[f.family][f.key[3]-'1'];
}

inline std::array<std::atomic<unsigned>,4> weapon_pose{};
inline std::array<std::atomic<float>,4> weapon_start{};
// Only substitute the exact effect returned by MissileLaunch. Both its
// root and expiry must still match when a renderer reads a frame snapshot.
inline std::array<std::atomic<uint64_t>,48> missile_tags{};
class Weapons {
    unsigned pending_id_=0;
    struct Action {
        const Form* form=nullptr;
        float last=0,next=0,buffer=-1;
        bool active=false;
    };
    std::array<Action,4> actions_{};
    using Ram=console::Ram;
public:
    void animate(Ram r,unsigned p) {
        if(p<console::kPlayers || (p-console::kPlayers)%console::kPlayerSize)return;
        const unsigned i=(p-console::kPlayers)/console::kPlayerSize;
        if(i>=4)return;
        auto& a=actions_[i];
        const auto* f=active_form(i);
        const float now=r.f32(0x8021cf58);
        const unsigned cur=r.u32(p+0x228),req=r.u32(p+0x22c);
        if(!f || r.u32(0x8021cc00)!=0x400f || r.u32(p+0xc8)!=1 || !(r.f32(p+0x758)>0) ||
           r.u32(p+0x610)||r.u32(p+0x614)||r.u32(p+0x8d8)||r.u16(p+0x1ae)||
           (r.u32(p+0xfc)&0x400)||!std::isfinite(now)) {
            a={};weapon_pose[i]=0;return;
        }
        if(f!=a.form || now<a.last || now-a.last>1.f) {a={f};weapon_pose[i]=0;}
        a.last=now;
        const auto w=weapon(*f);
        const bool normal=cur<=0xe || (cur>=0x17 && cur<0x3d) || (cur>=0x4a && cur<=0x4f);
        const bool fight=req==0x17 || req==0x2f || req==0x38 || req==0x3b || req==0x4a;
        if(cur<=0xe || !normal) {a.active=false;weapon_pose[i]=0;}
        if(!normal || (req>0xe && !fight)) {
            // A hit reaction or pivot may end on this frame. Do not let
            // the original auto-selected attack through on that boundary.
            if(fight)r.put32(p+0x22c,0);
            a.buffer=-1;return;
        }
        // Consume the game's resolved Fight intent after bindings, aim and
        // combo selection. Never leak the donor's ranged fallback on cooldown.
        if(fight) {
            r.put32(p+0x22c,0);
            a.buffer=now+.14f;
        }
        if(now>a.buffer || cur>0xe || now<a.next)return;
        a.buffer=-1;a.active=true;a.next=now+w.recovery();
        weapon_start[i]=now;
        weapon_pose[i]=unsigned(f-roster)+1;
        // Attack start and throw start go through PlayerActionAnimate. All
        // contacts, obstacles, missile ownership, loot and XP stay native.
        r.put32(p+0x22c,w.ranged()?0x4au:0x17u);
        static const bool trace=std::getenv("GDL_BESTIARY_TRACE")!=nullptr;
        if(trace)std::fprintf(stderr,"Weapon P%u %s %s at %.3f meter %.1f\n",i+1,f->key,w.name,now,r.f32(p+0x75c));
    }
    const Form* current(unsigned i) const {
        const auto* f=active_form(i);
        return f && actions_[i].active && actions_[i].form==f ? f : nullptr;
    }
    // MissileFirePlayer has already computed the level-scaled player damage.
    // Supply the monster bank's own trajectory, impact radius, element and
    // sound. The player launch still owns the collision team and XP.
    void missile(Ram r,unsigned p,unsigned sp,uint64_t& def,uint64_t& tree,bool launch) {
        if(launch)pending_id_=0;
        if(p<console::kPlayers || (p-console::kPlayers)%console::kPlayerSize)return;
        const unsigned seat=(p-console::kPlayers)/console::kPlayerSize;
        const auto* f=current(seat);
        if(!f || !f->specialist() || (sp&0x1fffffffu)+0x110>r.size ||
           r.u32(sp+0x10c)!=1 || (r.u32(sp+0x108)&0x2580000) || (r.u32(p+0xfc)&0xc000))return;
        const unsigned kind=f->kind(),type=f->shot==Arrow?0:1;
        const unsigned bank=0x80130c58u+(3*kind+type)*0x34;
        if(!launch) {
            if(uint32_t(def)==0x80130a78u+0x34*f->turbo_hero() &&
               r.f32(bank+8)==(type?20.f:25.f) && r.f32(bank+0x10)>0)
                def=uint64_t(int64_t(int32_t(bank)));
            return;
        }
        if(uint32_t(def)!=bank)return;
        // A guest missile tree exists only on maps which loaded its bank.
        // Check the current file's directory so stale level pointers cannot
        // be handed to EffectCreate. Otherwise tag the effect for host rendering.
        const unsigned file=r.u32(0x80226590u+kind*4),candidate=r.u32(0x802351d0u+(kind*3+type)*4);
        bool resident=false;
        if(file>=0x80000000u && file<0x80800000u && candidate>file && candidate<0x80800000u) {
            const unsigned dir=r.u32(file+4),n=r.u32(file);
            if(dir>=file && dir<0x80800000u && n<=64)
                for(unsigned j=0;j<n;++j)
                    if(r.u32(dir+36*j+32)==candidate-file){resident=true;break;}
        }
        if(resident)tree=uint64_t(int64_t(int32_t(candidate)));
        else pending_id_=unsigned(f-roster)+1;
        static const bool trace=std::getenv("GDL_BESTIARY_TRACE")!=nullptr;
        if(trace)std::fprintf(stderr,"Weapon missile P%u %s def=%08x mesh=%s\n",seat+1,f->key,bank,resident?"resident":"private");
    }
    void launched(Ram r,unsigned slot) {
        if(slot>=missile_tags.size())return;
        const unsigned e=0x8022d610+slot*0xd8;
        const unsigned node=r.u32(e);
        missile_tags[slot]=pending_id_ && node>=0x80000000u && node<0x80800000u ?
            (uint64_t(r.u32(e+0x54))<<32)|(pending_id_<<24)|(node&0xffffffu) : 0;
        pending_id_=0;
    }
    void projectile(Ram r,unsigned p,unsigned sp,uint64_t& power) const {
        if(p<console::kPlayers || (p-console::kPlayers)%console::kPlayerSize)return;
        const auto* f=current((p-console::kPlayers)/console::kPlayerSize);
        if(!f || !weapon(*f).ranged() || (sp&0x1fffffffu)+24>r.size || r.u32(sp+20)!=1 ||
           (r.u32(sp+16)&0x2580000) || (r.u32(p+0xfc)&0xc000))return;
        if(uint32_t(power)==std::bit_cast<uint32_t>(1.f))
            power=std::bit_cast<uint32_t>(f->shot==Arrow?1.65f:1.9f);
    }
};
inline Weapons weapons;
}
