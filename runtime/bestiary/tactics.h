#pragma once
#include "enemy_roster.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>

namespace gdl::bestiary {
// How an AI companion fights in each of the bodies. Plain numbers in and
// out: runtime/autoplay.cpp asks, tests/bestiary_tests.cpp checks. The
// companion code is built as C++17, so nothing newer in here. The renderer
// includes it after windows.h: no variables named near or far.
//
// Every distance runs from the companion's centre to the SURFACE of the
// target (centre distance less the body radius), like the companion code.
// The figures behind the tables, all read from the arcade data:
//   * A blow lands while the target's surface is nearer than 4.5: the hero's
//     radius 1.5 plus 3 (PlayerActionUpdate). `strike` is where the weapon of
//     the form still visibly reaches at that moment (gdl_bestiary_tests --audit,
//     REACH), never more than the game accepts.
//   * An arrow flies 25 units a second and comes down 15 units out, a bomb 20
//     and 15 with a blast of 3 (0x80130C58, MissileFirePlayer).
//   * The Turbo reaches are the DAMG records of the donors' character files.
enum class Duty : uint8_t {
    Front,      // stands between the party and the pack, staggers groups
    Charger,    // rushes into a pack from a few steps away
    Fighter,    // close groups, one blow after the other
    Control,    // binds or chills the dangerous ones first
    Skirmisher, // in, strike, out of the answer's way
    Caster,     // strikes close by, throws its loaded fan from mid range
    Archer,     // long range, clear line
    Bomber      // groups at mid range, never at its own feet
};
inline constexpr float blow_reach=4.5f;  // the game's own limit, see above
struct Plan {
    Duty duty=Duty::Fighter;
    float strike=2.2f;  // attack from here on
    float least=0;      // step back from anything nearer
    bool shoots=false;  // the next blow is a missile, not the weapon in hand
    float blast=0;      // the radius of its explosion
    float group=0;      // a target counts for more with others this near to it
    float speed=0;      // of the missile
    bool nimble=false;  // springs aside from every blow, not only when hurt
    bool stubborn=false;// stands its ground: too heavy to hop about
};

inline constexpr Duty duty(const Form& f) {
    if(f.specialist())return f.shot==Arrow?Duty::Archer:Duty::Bomber;
    if(f.casts())return Duty::Caster;
    switch(f.family) {
    case Troll: case Knight: case Tree: case Golem: return Duty::Front;
    case Grunt: case Lizard: case Gargoyle: return Duty::Charger;
    case Mummy: case Ice: case Reaper: return Duty::Control;
    case Sorcerer: return Duty::Caster;
    case Imp: return Duty::Skirmisher;
    default: return Duty::Fighter; // skeletons, zombies, plague soldiers
    }
}
// The weapon's reach at the moment of contact, by family and rank.
inline constexpr float strike(const Form& f) {
    constexpr float reach[][3]={
        {3.4f,3.2f,3.4f}, // Grunt
        {3.6f,3.6f,3.2f}, // Troll
        {3.4f,3.2f,3.6f}, // Skeleton
        {3.6f,2.8f,3.6f}, // Knight
        {2.8f,3.4f,3.4f}, // Zombie
        {2.6f,2.6f,3.0f}, // Mummy
        {3.6f,3.4f,2.4f}, // Sorcerer
        {3.6f,3.4f,3.6f}, // Lizard
        {3.2f,3.2f,3.4f}, // Tree
        {3.4f,3.4f,3.6f}, // Ice
        {3.4f,3.4f,3.2f}, // Plague
        {3.0f,2.8f,2.4f}, // Imp
        {2.8f,2.8f,3.4f}, // Demon
        {4.0f,4.0f,4.0f}, // Golem
        {4.2f,4.2f,4.2f}, // Gargoyle
        {4.0f,4.0f,4.0f}, // Priest
        {3.6f,3.6f,3.6f}, // Reaper
    };
    static_assert(std::size(reach)==FamilyCount);
    return reach[f.family][f.rank()];
}
// `loaded`: a Turbo has filled the hand with a spread (Abilities::burst).
inline constexpr Plan plan(const Form& f,bool loaded=false) {
    const Duty d=duty(f);
    if(d==Duty::Archer)return {d,11.f,3.5f,true,0.f,loaded?3.5f:0.f,25.f};
    if(d==Duty::Bomber)return {d,9.f,3.5f,true,3.f,3.f,20.f};
    // The top ranks throw fire like the arcade's, everybody else in the hand's
    // reach. A loaded spread is the donor's, a Wizard's bolts or a Jester's
    // bombs, and lasts three seconds: throw it from where they stand.
    if(f.casts())return {d,9.f,loaded?0.f:2.5f,true,0.f,loaded?3.5f:0.f,f.fire_speed()};
    if(loaded && d==Duty::Caster)return {d,9.f,0.f,true,0.f,3.5f,40.f};
    if(loaded && d==Duty::Skirmisher)return {d,9.f,0.f,true,2.f,3.f,50.f,true};
    const bool packs=d==Duty::Charger || f.family==Skeleton || f.family==Golem || f.family==Demon;
    return {d,strike(f),0.f,false,0.f,packs?4.f:0.f,0.f,
            d==Duty::Skirmisher || f.family==Gargoyle || f.family==Reaper,f.family==Golem};
}

// The simulation tells the AI, which decides on another thread. Game time
// (0x8021CF58) until a seat's spread runs out, and a monster's mark.
inline std::array<std::atomic<float>,4> loaded_until{};
inline std::array<std::atomic<float>,28> marked_until{};
// And the other way round: the AI is after somebody, so run like the
// monsters do in an attack instead of strolling (Party::pace).
inline std::array<std::atomic<float>,4> hurry_until{};
// Exit to Menu and a reset of the board start that clock again at zero, and
// these live on. A time further ahead than anybody sets is from before.
inline constexpr float hurry_time=.4f, loaded_time=3.f, mark_time=4.f;
inline bool lasts(float until,float now,float most) {return now<until && until-now<=most+.5f;}

// How fast the monsters cross the line of fire. The AI samples them itself:
// the machine has no velocity for a creature that walks.
class Tracks {
    struct Spot {uint32_t id=0;float x=0,z=0,vx=0,vz=0,at=0;};
    std::array<Spot,28> spots_{};
public:
    void see(unsigned slot,uint32_t id,float x,float z,float now) {
        if(slot>=spots_.size())return;
        auto& s=spots_[slot];
        const float dt=now-s.at;
        if(s.id!=id || dt<0 || dt>.5f) {s={id,x,z,0,0,now};return;}
        if(dt<.06f)return; // two frames at least, or rounding counts as speed
        s.vx+=.5f*((x-s.x)/dt-s.vx);
        s.vz+=.5f*((z-s.z)/dt-s.vz);
        s.x=x;s.z=z;s.at=now;
    }
    // Units it moves aside while a missile of `speed` covers (dx,dz).
    float drift(unsigned slot,uint32_t id,float dx,float dz,float speed) const {
        if(slot>=spots_.size() || spots_[slot].id!=id || !(speed>0))return 0;
        return std::fabs(spots_[slot].vx*dz-spots_[slot].vz*dx)/speed;
    }
};

// One monster, seen by the form that chooses its target.
struct Target {
    float distance=0;   // ours to its surface
    float leader=0;     // the leader's to its centre
    float life=0;
    int group=0;        // others within Plan::group of it
    bool mine=false;    // it is after us,
    bool his=false;     // after the leader,
    bool taken=false;   // or after another hero
    bool held=false;    // bound, chilled or staggered at this moment
    bool marked=false;  // a plague soldier's mark still runs
    bool shoots=false;  // archers, bombers, fire throwers
    bool big=false;     // golem-sized
    bool human=false;   // a human stands in the line of fire, or in the blast there
    float drift=0;      // see Tracks
};
// How much rather this form takes that target. One is worth one step of
// distance in the companion code, which subtracts the result from its score.
inline float taste(const Form& f,const Plan& p,const Target& t,bool hurt) {
    float want=0;
    switch(p.duty) {
    case Duty::Front: // whoever comes near the leader, the big ones above all
        want=.8f*std::max(0.f,5.f-t.leader)+(t.his?2.f:0.f)+(t.big?2.f:0.f);
        break;
    case Duty::Charger: // over to those who shoot and never come: they do most of the harm
        want=(t.his?1.f:0.f)+(t.distance>p.strike && t.distance<8.f?.5f:0.f)+(t.shoots?1.5f:0.f);
        break;
    case Duty::Control: // free and dangerous first. Others finish the bound ones
        want=(t.held?-3.f:t.his?3.f:0.f)+(t.shoots?1.5f:0.f)+std::clamp((t.life-10.f)*.1f,0.f,2.f)+(t.big?1.5f:0.f);
        break;
    case Duty::Skirmisher: // strikes from the side at those busy with somebody else
        want=(t.taken || t.his?2.f:t.mine?-.5f:0.f)+(t.shoots?1.5f:0.f);
        break;
    case Duty::Caster:
        want=(t.shoots?1.f:0.f)-(t.human?1.5f:0.f)-std::min(2.f,std::max(0.f,t.drift-1.5f));
        break;
    case Duty::Archer: // far ones, the other side's shooters, nobody who runs across
        want=(t.shoots?2.f:0.f)+(t.distance>4.f && t.distance<=p.strike?1.5f:0.f)-(t.human?2.f:0.f)-
             std::min(3.f,1.5f*std::max(0.f,t.drift-1.5f));
        break;
    case Duty::Bomber:
        // Its bombs do a human no harm outside the few levels where the caller
        // rules this target out, but nobody wants them at their feet.
        want=(t.shoots?1.f:0.f)-(t.human?6.f:0.f)-std::min(2.f,std::max(0.f,t.drift-p.blast));
        break;
    case Duty::Fighter:
        if(f.family==Zombie && hurt)want=std::max(0.f,3.f-.5f*t.distance); // the next bite heals
        break;
    }
    // The rare ones have a mind of their own.
    switch(f.family) {
    case Golem: // too slow to run after anybody. It walks into whoever stands thickest
        want+=(t.big?1.5f:0.f)-.35f*std::max(0.f,t.distance-6.f)-(t.shoots && t.distance>7.f?1.5f:0.f);
        break;
    case Gargoyle: // comes down on those at the back, never on one already cornered
        want+=(t.distance>4.f && t.distance<11.f?1.f:0.f)+(t.shoots?1.f:0.f)-(t.taken?1.f:0.f);
        break;
    case Reaper: // each touch drains: the fullest life first, and any when its own runs low
        want+=std::clamp((t.life-15.f)*.06f,0.f,2.f)+(hurt?std::max(0.f,2.5f-.5f*t.distance):0.f);
        break;
    case Demon: // the claws like a fresh victim, the fire one that stands still
        if(!p.shoots)want+=(t.his?1.5f:0.f)+(t.taken?-.5f:.5f);
        else if(t.held)want+=1.f;
        break;
    case Priest: // its bolt is so fast that nobody sidesteps it: the dangerous ones first
        want+=(t.his?2.f:0.f)+(t.big?1.5f:0.f)+std::min(1.5f,std::max(0.f,t.drift-1.5f));
        break;
    default:break;
    }
    // The mark makes everybody's blows count for more: spread it, big ones first.
    if(f.family==Plague && !f.specialist())
        want+=(t.marked?-2.f:1.f)+std::clamp((t.life-10.f)*.1f,0.f,2.f)+(t.big?2.f:0.f);
    if(p.shoots && t.distance<p.least)want-=4.f;
    return want+1.2f*float(std::min(3,t.group));
}

// ---- Turbo ------------------------------------------------------------------
// The gauge alone picks the tier of a Turbo: A from 30, B from 60, C at 100.
inline constexpr int turbo_tier(float rage) {return rage>=100.f?3:rage>=60.f?2:rage>=30.f?1:0;}
// A monster around the hero: offset from us, body radius and life.
struct Near {float dx,dz,r,life;bool held=false;};
struct Yield {int foes=0;float life=0;}; // how many it hurts in earnest, and the health it takes
// What the blast does from here with the hero facing (fx,fz). `donor` is the
// hero class 0..7, so this serves heroes and forms alike. The damage falls off
// from a third of the radius on: D * min(1, 1.5 * (1 - distance / radius)).
inline Yield turbo_yield(int donor,int tier,float fx,float fz,const Near* foes,size_t n) {
    Yield y;
    const float damage=tier==1?50.f:75.f, area=tier==1?(donor==Bomb?8.f:5.f):tier==2?12.f:8.f;
    for(size_t i=0;i<n;++i) {
        const auto& f=foes[i];
        const float d=std::max(0.f,std::hypot(f.dx,f.dz)-f.r);
        const float ahead=f.dx*fx+f.dz*fz,side=std::fabs(f.dx*fz-f.dz*fx);
        float hit=tier>0 && d<area?damage*std::min(1.f,1.5f*(1.f-d/area)):0.f;
        // The Sorceress' first tier is only a small orb straight ahead.
        if(tier==1 && donor==Wand)hit=ahead>0 && ahead<6.f && side<1.f+f.r?20.f:0.f;
        // The third sends a wave 20 units wide forward after the ring.
        if(tier==3 && ahead>0 && side<10.f+f.r)hit=std::max(hit,100.f);
        if(hit<=0 || hit<std::min(f.life,10.f))continue;
        ++y.foes;y.life+=std::min(hit,f.life);
    }
    return y;
}
// The thrown first tier of an archer (five arrows) or a bomber (three bombs):
// each flies 15 units and stops at the first body in its way.
inline Yield fan_yield(int shots,float blast,float fx,float fz,const Near* foes,size_t n) {
    Yield y;
    unsigned struck=0;
    n=std::min<size_t>(n,32);
    for(int shot=0;shot<shots;++shot) {
        const float turn=.2618f*float((shot+1)/2)*(shot&1?1.f:-1.f); // 15 degrees apart
        const float x=fx*std::cos(turn)-fz*std::sin(turn),z=fx*std::sin(turn)+fz*std::cos(turn);
        int first=-1;
        float best=15.f;
        for(size_t i=0;i<n;++i) {
            const auto& f=foes[i];
            const float ahead=f.dx*x+f.dz*z,side=std::fabs(f.dx*z-f.dz*x);
            if(ahead>0 && ahead<best && side<f.r+.5f) {best=ahead;first=int(i);}
        }
        if(first<0)continue;
        for(size_t i=0;i<n;++i)
            if(int(i)==first || (blast>0 && std::hypot(foes[i].dx-foes[size_t(first)].dx,foes[i].dz-foes[size_t(first)].dz)<blast+foes[i].r))
                struck|=1u<<i;
    }
    for(size_t i=0;i<n;++i)if(struck>>i&1u) {++y.foes;y.life+=std::min(20.f,foes[i].life);}
    return y;
}
struct Need {
    float target=0;     // distance to the surface of the one we face
    Near tough{};       // that one if it is a giant or a spawner, else no life
    bool hurt=false;    // our own health is low
    bool pressed=false; // the leader is held, or we are cornered
    bool clear=true;    // open ground between us and the target
};
// Is one press of Fight+Turbo worth the gauge now? Two monsters at least inside
// the real blast of the tier the gauge would give, never one weak body, and
// enough health between them: two of the weakest are cheaper to strike down.
// The figures come from replaying 100 minutes of logged fights with other
// rules. A full gauge gains nothing by waiting.
inline bool turbo_pays(const Form& f,float rage,float fx,float fz,const Near* foes,size_t total,const Need& n) {
    const int tier=turbo_tier(rage),donor=f.turbo_hero();
    if(!tier)return false;
    const Duty d=duty(f);
    // Bites after the blast give a hurt zombie health back, if the blast leaves
    // it somebody to bite: three times or so, at 10 to 12 points each.
    if(f.family==Zombie && !f.specialist() && n.hurt && n.target<blow_reach) {
        float rest=n.tough.life;
        for(size_t i=0;i<total;++i)if(std::hypot(foes[i].dx,foes[i].dz)-foes[i].r<6.f)
            rest+=std::max(0.f,foes[i].life-(turbo_yield(donor,tier,fx,fz,foes+i,1).foes?20.f:0.f));
        if(rest>=30.f)return true;
    }
    // Bodies whose blast loads a spread get a second blow out of it.
    const bool spread=f.specialist() || f.family==Sorcerer || f.family==Imp;
    const float life=n.pressed || tier==3?0.f:tier==2 && !spread?40.f:30.f;
    const auto worth=[&](const Yield& y) {return y.foes>=2 && y.life>=life;};
    if(tier>1) // a giant or a spawner is worth it alone, if the blast really gets there
        return turbo_yield(donor,tier,fx,fz,&n.tough,1).life>=50.f || worth(turbo_yield(donor,tier,fx,fz,foes,total));
    if(n.target>=blow_reach) { // from here the first tier is thrown
        if(f.specialist())return fan_yield(f.shot==Arrow?5:3,f.shot==Arrow?0.f:3.f,fx,fz,foes,total).foes>=3;
        if(d!=Duty::Charger || !n.clear || n.target>8.f)return false;
        Yield ahead; // the rush carries the charger to them (Abilities::burst)
        for(size_t i=0;i<total;++i) {
            const auto& e=foes[i];
            const float dist=std::hypot(e.dx,e.dz);
            if(dist<9.f+e.r && e.dx*fx+e.dz*fz>.6f*dist) {++ahead.foes;ahead.life+=std::min(50.f,e.life);}
        }
        return worth(ahead);
    }
    if(worth(turbo_yield(donor,1,fx,fz,foes,total)))return true;
    if(!n.pressed || spread)return false;
    // Help the leader or ourselves out: bind, chill or stagger what is free.
    int free=0;
    for(size_t i=0;i<total;++i)if(!foes[i].held && std::hypot(foes[i].dx,foes[i].dz)<8.f)++free;
    return free>=2;
}
} // namespace gdl::bestiary
