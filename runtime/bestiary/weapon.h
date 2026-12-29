#pragma once
#include "enemy_roster.h"
#include "tactics.h"
#include "../console_play.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace gdl::bestiary {
// Three regular ranks per bank. The A and B trees use their own throw
// sequences. Never call EnemyAttackResolve with a player as its owner.
enum class Style { Cut, Thrust, Crush, Claw, Chill, Venom, Drain, Bow, Lob };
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
    if(f.specialist() && f.shot==Arrow)return {"Bow shot",Bow};
    if(f.specialist())return {"Bomb toss",Lob};
    constexpr Weapon moves[][3]={
        {{"Axe slash",Cut},{"Twin slash",Cut},{"Heavy cleave",Crush}},
        {{"Blade swipe",Cut},{"Sword slash",Cut},{"Heavy smash",Crush}},
        {{"Spear thrust",Thrust},{"Sword slash",Cut},{"Bone cleave",Crush}},
        {{"Blade strike",Cut},{"Hammer smash",Crush},{"Knight cleave",Crush}},
        {{"Pike thrust",Thrust},{"Sickle slash",Cut},{"Axe chop",Crush}},
        {{"Claw rake",Claw},{"Cursed grasp",Claw},{"Royal smash",Crush}},
        {{"Blade strike",Cut},{"Sword sweep",Cut},{"Arcane fireball",Claw}},
        {{"Claw strike",Claw},{"Hunter slash",Cut},{"Heavy chop",Crush}},
        {{"Branch lash",Thrust},{"Thorn sweep",Cut},{"Bough smash",Crush}},
        {{"Frost strike",Chill},{"Frozen pick",Chill},{"Ice cleave",Chill}},
        {{"Poison strike",Venom},{"Toxic slash",Venom},{"Plague fireball",Venom}},
        {{"Imp swipe",Claw},{"Fiery rake",Claw},{"Hell swipe",Claw}},
        {{"Demon claw",Claw},{"Horned rake",Cut},{"Hellfire",Cut}},
        {{"Stone fist",Crush},{"Stone fist",Crush},{"Stone fist",Crush}},
        {{"Talon strike",Claw},{"Serpent bite",Thrust},{"Lion's maw",Crush}},
        {{"Hell bolt",Cut},{"Hell bolt",Cut},{"Hell bolt",Cut}},
        {{"Reaping touch",Drain},{"Reaping touch",Drain},{"Reaping touch",Drain}}
    };
    static_assert(std::size(moves)==FamilyCount);
    // What the realm made of the golem.
    if(f.family==Golem && f.key[3]=='5')return {"Molten fist",Crush};
    if(f.family==Golem && f.key[3]=='7')return {"Ice claws",Chill};
    return moves[f.family][f.rank()];
}

// Between two fireballs. A blow with the claws takes the weapon's own time.
inline constexpr float fire_recovery=.8f;

inline std::array<std::atomic<unsigned>,4> weapon_pose{};
inline std::array<std::atomic<float>,4> weapon_start{};
// Seconds from the start of the swing to the native contact or release.
inline std::array<std::atomic<float>,4> weapon_contact{};
inline bool trace() {
    static const bool on=[] {const char* v=std::getenv("GDL_BESTIARY_TRACE");return v && *v;}();
    return on;
}
// Only substitute the exact effect returned by MissileLaunch. Both its
// root and expiry must still match when a renderer reads a frame snapshot.
// Expiry, 128 for a Turbo's volley, roster index + 1, root node.
inline std::array<std::atomic<uint64_t>,48> missile_tags{};
class Weapons {
    unsigned pending_id_=0;
    struct Action {
        const Form* form=nullptr;
        float last=0,next=0,buffer=-1;
        bool active=false,thrown=false,landed=false;
        float contact[2]{};
    };
    std::array<Action,4> actions_{};
    std::array<float,4> charged_{};
    using Ram=console::Ram;
    // The rule of EnemyAttackResolve for the ranks that throw fire: claws for
    // whoever stands in reach, the fireball for everybody else.
    static bool in_reach(Ram r,unsigned p) {
        for(unsigned e=0x80220bb0;e<0x80220bb0+28*0x368;e+=0x368) {
            if(r.u32(e+0x9c)!=1 || !(r.f32(e+0x1e4)>0) || !(std::abs(r.f32(e+0x30)-r.f32(p+0x38))<4))continue;
            const float dx=r.f32(e+0x2c)-r.f32(p+0x34),dz=r.f32(e+0x34)-r.f32(p+0x3c),d=std::sqrt(dx*dx+dz*dz);
            if(d-r.f32(e+0x21c)<blow_reach && dx*r.f32(p+0x28)+dz*r.f32(p+0x30)>.4f*d)return true;
        }
        return false;
    }
public:
    // A caster's Turbo loads one spread of the donor's own shots. Its next
    // attack has to be a throw, or the melee weapon would never release it.
    void charge(unsigned i,float until) {if(i<4)charged_[i]=until;}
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
        const bool cast=!w.ranged() && charged_[i]>0.f && now<=charged_[i];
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
        const bool fire=!cast && f->casts() && !in_reach(r,p);
        a.buffer=-1;a.active=true;a.next=now+(fire?fire_recovery:w.recovery());
        weapon_start[i]=now;
        weapon_pose[i]=unsigned(f-roster)+1;
        // Attack start and throw start go through PlayerActionAnimate. All
        // contacts, obstacles, missile ownership, loot and XP stay native.
        a.thrown=w.ranged() || cast || fire;a.landed=false;
        r.put32(p+0x22c,a.thrown?0x4au:0x17u);
        const float seen=a.contact[a.thrown];
        weapon_contact[i]=seen>0?seen:!a.thrown?.17f:f->shot==Arrow?.13f:.165f;
        if(trace())std::fprintf(stderr,"Weapon P%u %s %s at %.3f meter %.1f flags %08x %08x\n",i+1,f->key,w.name,now,
            r.f32(p+0x75c),r.u32(p+0xf4),r.u32(p+0xfc));
    }
    // The donors' clips differ, and power-ups change their speed. Time the
    // pose of the next swing by the last one. Attacks that turn first
    // (0x1f to 0x2e) take longer and do not count.
    void landed(Ram r,unsigned i,const char* what) {
        auto& a=actions_[i];
        if(!a.active || a.landed)return;
        a.landed=true;
        const unsigned action=r.u32(console::record(i)+0x228);
        const float after=r.f32(0x8021cf58)-weapon_start[i].load();
        if((action<0x1f || action>0x2e) && after>.05f && after<.5f)a.contact[a.thrown]=after;
        if(trace())std::fprintf(stderr,"Weapon P%u %s action %02x after %.3f expected %.3f\n",i+1,what,
            action,after,weapon_contact[i].load());
    }
    const Form* current(unsigned i) const {
        const auto* f=active_form(i);
        return f && actions_[i].active && actions_[i].form==f ? f : nullptr;
    }
    // MissileFirePlayer has already computed the level-scaled player damage.
    // Supply the monster bank's own trajectory, impact radius, element and
    // sound, for a single shot and for every shot of a loaded fan. The player
    // launch still owns the collision team and XP.
    // The effect is tagged and the renderer draws the form's own missile on
    // it: the level has the guest's tree only where the same enemy lives, and
    // the donor's axe or star would still hang on the effect.
    void missile(Ram r,unsigned p,unsigned sp,uint64_t& def,bool launch) {
        if(launch)pending_id_=0;
        if(p<console::kPlayers || (p-console::kPlayers)%console::kPlayerSize)return;
        const unsigned seat=(p-console::kPlayers)/console::kPlayerSize;
        const auto* f=active_form(seat);
        if(seat>=4 || !f || !(f->specialist() || f->casts()) || (sp&0x1fffffffu)+0x110>r.size || (r.u32(p+0xfc)&0xc000))return;
        const unsigned flags=r.u32(sp+0x108),id=unsigned(f-roster)+1;
        if(flags&0x100000)return;
        if(flags&0x2000000) { // the strong volley of a thrown Turbo is the donor's in all but looks
            if(launch)pending_id_=id|128;
            return;
        }
        if(current(seat)!=f || !actions_[seat].thrown || r.u32(sp+0x10c)!=1)return;
        const unsigned type=f->casts()?2:f->shot==Arrow?0:1;
        const unsigned bank=0x80130c58u+(3*f->kind()+type)*0x34;
        if(!launch) {
            const float speed=type==2?f->fire_speed():type==0?25.f:20.f;
            if(uint32_t(def)==0x80130a78u+0x34*f->turbo_hero() && r.f32(bank+8)==speed && r.f32(bank+0x10)>0)
                def=uint64_t(int64_t(int32_t(bank)));
            return;
        }
        if(uint32_t(def)!=bank)return;
        pending_id_=id;
        if(trace())std::fprintf(stderr,"Weapon missile P%u %s def=%08x flags=%08x\n",seat+1,f->key,bank,flags);
    }
    void launched(Ram r,unsigned slot) {
        if(slot>=missile_tags.size())return;
        const unsigned e=0x8022d610+slot*0xd8;
        const unsigned node=r.u32(e);
        missile_tags[slot]=pending_id_ && node>=0x80000000u && node<0x80800000u ?
            (uint64_t(r.u32(e+0x54))<<32)|(pending_id_<<24)|(node&0xffffffu) : 0;
        pending_id_=0;
    }
    void projectile(Ram r,unsigned p,unsigned sp,uint64_t& power) {
        if(p<console::kPlayers || (p-console::kPlayers)%console::kPlayerSize)return;
        const unsigned seat=(p-console::kPlayers)/console::kPlayerSize;
        const auto* f=current(seat);
        if(!f || !actions_[seat].thrown || (sp&0x1fffffffu)+24>r.size || r.u32(sp+20)!=1 || (r.u32(sp+16)&0x2100000))return;
        landed(r,seat,"release");
        // A fan carries the plain strength in each of its shots.
        if(weapon(*f).ranged() && !(r.u32(sp+16)&0x480000) && !(r.u32(p+0xfc)&0xc000) &&
           uint32_t(power)==std::bit_cast<uint32_t>(1.f))
            power=std::bit_cast<uint32_t>(f->shot==Arrow?1.65f:1.9f);
    }
};
inline Weapons weapons;
}
