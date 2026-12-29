#pragma once
// The companion's mind: turns a View into an Intent (companion_intent.h).
// One Brain per companion. No RAM, no clock, no randomness: the same views
// always give the same decisions, so every peer of a synced game agrees.
//
// The group (humans and companions) is the unit, as Left 4 Dead's survivor
// bots: a companion fights from beside the leader, steps out briefly for a
// threat near the group and goes straight back when it is dealt with.
// Priorities, highest first:
//   Rescue the leader (then a mate) > retreat when badly hurt or outnumbered >
//   never beyond the tether > follow a leader who travels away > Hunt >
//   finish a walk back or a wait > Scout (a few steps, leader standing) > Escort.
// A new plan is kept for a second (`commit`) unless one of the first three, a
// monster close by, a death or a missing route ends it.
// With two or more companions one always stays home (within `support` of the
// leader), unless several monsters close on the group. Who may leave rotates
// by frame, so no messages are needed.
#include "companion_intent.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace gdl::companion {
inline const char* goal_name(Goal g) {
    switch(g) {
    case Goal::Escort: return "escort";
    case Goal::Hunt:   return "hunt";
    case Goal::Scout:  return "scout";
    case Goal::Wait:   return "wait";
    case Goal::Return: return "return";
    case Goal::Rescue: return "rescue";
    }
    return "?";
}

// Every number a tuning run may change. Units and frames (30 per second).
struct BrainTuning {
    // Health.
    float low_health=200;        // retreat below this: above retreat_health, to leave a fight in time
    float low_clear=260;         // ... until above this
    float healthy=400;           // full daring from here up, scaled down to low_health
    float leader_low=150;        // the leader needs us near below this
    float leader_low_clear=200;  // ... until above this
    float leader_vulnerable=350; // attacked below this is an emergency (Tactics::eat_health)
    // Distances.
    float support=6;             // "home": close enough to cover the leader
    float home_slack=1;          // ... measured loosely, so a fight at the edge still counts
    float return_done=4.5f;      // a walk back ends here (inside `support`, so it cannot flicker)
    float tether=10;             // walking distance from the leader: drop everything but a rescue and go back
    float tether_clear=7;        // ... until within this again
    float target_slack=1;        // a chosen foe or place may drift this far past the range
    float after_fight=6;         // fight over away from home: another foe only this close to us and the leader
    float threat_group=9;        // monsters this close to the leader threaten the group
    unsigned threats_all=2;      // this many of them: every companion may step out
    float floor_weight=1.5f;     // height counts more than ground: another floor is a long walk
    // Hunt scoring. A lone monster next to us is worth 1.
    float travel=0.65f;          // cost of a walk as long as the whole range
    float hidden=1.35f;          // a foe behind a wall is a longer walk than it looks
    float spawner=0.7f;          // it keeps making monsters
    float fed=0.15f;             // ... and each monster around it (4 at most) adds this
    float threat=1.2f;           // monster beside the leader, fading to 0 at threat_range
    float threat_range=8;
    float chasing=0.6f;          // monster that is after the leader, near the leader
    float chasing_other=0.3f;    // monster that is after another human
    float defend=0.6f;           // monster that is after us, close by
    float finish=0.3f;           // nearly dead
    float tough=0.3f;            // cost of a foe with a lot of life left
    float tough_life=300;
    // Judging a pack: how many monsters we can take on, and what each one more costs.
    float able=5;                // alone at `healthy`; scales with health up to 1.25 times
    float able_friend=2;         // for every hero close to the fight
    float able_range=9;
    float outnumbered=0.4f;
    float engaged=0.3f;          // share of that cost once they are on us: fight, or fall back
    float pressed=0.3f;          // cost of a spawner for each monster (3 at most) already on us
    float press_range=4;
    float claimed=0.8f;          // a mate already has this ordinary monster
    float claimed_big=0.2f;      // ... or this spawner, giant or emergency: help is welcome
    float claim_nearer=4;        // we are this much nearer than the mate: take it over
    float big_radius=2.5f;       // golems and the like: ordinary monsters measure 1.5 to 2
    float pack_range=5;
    float ranged_reach=6;
    float melee_reach=2.5f;
    float plain_view=0.2f;       // least worth, above hunt_enter, of a monster a fresh hero can see
    float hunt_enter=0.25f,hunt_keep=-0.25f;   // the gap covers a sight line that comes and goes
    // Commitment.
    unsigned target_commit=30;   // shortest time on one target, emergencies apart
    float target_margin=0.45f;   // after that another one must be this much better
    float emergency_margin=0.9f; // an attacker this much better interrupts at once
    unsigned place_commit=60;
    float place_margin=0.3f;
    unsigned commit=30;          // shortest time on any plan, emergencies and arrivals apart
    unsigned place_grace=30;     // a place may be missing from the proposals this long
    unsigned rescue_hold=30;     // stay on a rescue this long after the danger has passed
    unsigned stall=150;          // no progress for this long: give the target or place up
    unsigned shun=240;           // ... and leave it alone for this long
    unsigned unreachable_shun=90;
    unsigned yield=60;           // a target left to a mate stays theirs this long
    // Scout, wait and return.
    float reached=1.5f;
    float new_place=3;           // a place nearer than this is not a trip
    float onward=3;              // from one place to the next: this much farther from the leader
    float place_enter=0.2f;      // below this the walk is not worth it
    unsigned no_route=45;        // rest after a place without a route; doubles while it goes on
    float place_travel=0.35f;    // cost of a walk as long as the range
    float place_out=0.45f;       // worth of a place as far from the leader as we may go: one long leg, not three hops
    float place_heading=0.3f;    // prefer the way the leader travels
    float place_behind=-0.3f;    // ... and none behind a moving leader (cosine)
    float place_fan=0.35f;       // avoid the direction a mate covers
    float place_claim=4;         // a mate this close to it has it
    float place_stale=0.5f;      // cost of a place we just came from
    unsigned stale_time=600;
    unsigned wait_time=60;       // hold for the leader: 2 seconds
    float scout_reach=6;         // a look round the corner: this far from the leader at most
    unsigned scout_still=45;     // ... and only once the leader has stood this long
    float came_closer=3;         // the leader is coming: carry on
    unsigned cooldown=120;       // after an unanswered trip; doubles every time
    unsigned cooldown_max=900;
    float moved_on=5;            // the leader left the spot: forget the cooldown
    // The leader's travel, over about a second.
    float coming=2;
    float marching=4;            // over up to two seconds: going somewhere
    float departing=6;           // ... and leaving us behind
    float departing_gap=2;       // past `support`
    float major_near=4;          // a spawner or giant this close is finished first
    float march_ahead=0.2f;      // new prey of a marching leader's companion lies ahead (cosine)
    float march_strike=4.5f;     // ... and only this close to us, beside the leader and ahead of them
    unsigned parked_after=45;    // no closer for this long on the way home: this is as close as it gets
    float escort_range=12;       // within this the escort code catches up by itself
    // Company.
    unsigned turn=8;             // frames each companion holds the right to leave home
    unsigned nobody_home=45;     // nobody near the leader for this long: the nearest goes back
    float mate_help=12;          // help a mate this close
};

class Brain {
public:
    BrainTuning tune;

    void reset() {const BrainTuning keep=tune;*this=Brain{};tune=keep;}
    // A foe's id is its pool slot: the next creature there is another one.
    void forget(std::uint32_t id) {for(auto& e:shunned)if(e.id==id)e={};}

    Intent decide(const View& v) {
        if(started&&v.frame<last_frame)reset();          // a save state was loaded
        const unsigned gap=started?v.frame-last_frame:0;
        if(gap>90)samples=0;                             // a cutscene: old steps mean nothing
        // Another human leads now. The way from the last one is nobody's travel.
        if(v.leader_seat!=followed){followed=v.leader_seat;samples=0;leaving=false;}
        const unsigned dt=std::min(gap,10u);
        started=true;last_frame=now=v.frame;
        read(v);
        track(v,dt);
        const Intent next=choose(v);
        commit(next);
        return out;
    }

private:
    struct Memory {std::uint32_t id=0;unsigned until=0;};
    static constexpr std::size_t foe_limit=128,place_limit=64;
    // Own state.
    Intent out;
    bool started=false;
    unsigned last_frame=0,now=0,plan_since=0,target_since=0,place_since=0;
    bool planned=false;                              // out was chosen by us, at plan_since
    // Sanitised view.
    Vec self,leader;
    float health=0,leader_health=0,walk=0,straight=0,limit=0,daring=0;
    unsigned seat=0;
    int hero=0;
    bool mate_on[4]{};
    Vec mate_at[4];
    float mate_gap[4]{};
    // Leader travel: a sample every 15 frames, newest first.
    struct Sample {Vec at;unsigned frame=0;};
    std::array<Sample,5> trail;
    unsigned samples=0;
    int followed=-1;             // seat of the human the samples belong to
    bool leaving=false,coming=false,leader_moving=false;
    float march_x=0,march_z=0;   // unit direction of a leader on the march, else zero
    // Latches.
    bool low=false,leader_low=false,overrun=false,owed=false,recalled=false,outmatched=false;
    unsigned threats=0,leader_still=0;   // monsters closing on the group; frames the leader has stood
    bool parked=false;           // on the way home, but no longer getting closer
    float home_walk=1e9f;
    unsigned home_since=0;
    unsigned pressing=0;         // monsters on us now
    bool pressing_pick=false;    // the prey hunt() chose cannot wait
    unsigned rescue_until=0,alone_for=0;
    // Progress on the current target or place.
    float best_gap=1e9f,best_life=1e9f;
    unsigned progress=0,place_seen=0;
    // Scouting.
    unsigned wait_used=0,trips=0,scout_after=0,lost_routes=0;
    float wait_walk=0;
    Vec anchor;
    bool anchored=false;
    std::array<Memory,8> shunned,blocked,stale;
    unsigned shun_at=0,block_at=0,stale_at=0;

    static bool ok(const Vec& a) {return std::isfinite(a.x)&&std::isfinite(a.y)&&std::isfinite(a.z);}
    static float num(float f) {return std::isfinite(f)?f:0.f;}
    float far(const Vec& a,const Vec& b) const {
        const float x=a.x-b.x,y=(a.y-b.y)*tune.floor_weight,z=a.z-b.z;
        return std::min(std::sqrt(x*x+y*y+z*z),1e6f);
    }
    bool held(const std::array<Memory,8>& m,std::uint32_t id) const {
        for(const auto& e:m)if(e.id==id&&e.until>now)return true;
        return false;
    }
    void hold(std::array<Memory,8>& m,unsigned& at,std::uint32_t id,unsigned frames) {
        for(auto& e:m)if(e.id==id){e.until=std::max(e.until,now+frames);return;}
        m[at++%m.size()]={id,now+frames};
    }

    void read(const View& v) {
        const auto& k=tune;
        seat=v.seat&3u;
        hero=v.hero_class&7;
        self=ok(v.self)?v.self:(ok(v.leader)?v.leader:Vec{});
        leader=ok(v.leader)?v.leader:self;
        health=num(v.health);leader_health=num(v.leader_health);
        straight=far(self,leader);
        walk=std::clamp(std::max(num(v.leader_walk),straight),0.f,1e6f);
        // Knights keep closer, Archers and Jesters roam the whole range.
        static constexpr float roam[8]={0.95f,0.9f,0.95f,1.f,0.95f,0.9f,0.95f,1.f};
        const float range=v.form_reach>0.f?1.f:roam[hero];
        limit=std::min(std::max(k.support,std::clamp(num(v.max_range),0.f,1e5f)*range),k.tether);
        leader_still=v.leader_still;
        daring=std::clamp((health-k.low_health)/(k.healthy-k.low_health),0.f,1.f);
        for(unsigned i=0;i<4;++i) {
            const auto& m=v.mates[i];
            mate_on[i]=i!=seat&&m.active&&ok(m.at)&&!(m.health<=0);
            if(mate_on[i]){mate_at[i]=m.at;mate_gap[i]=far(m.at,leader);}
        }
    }

    void track(const View& v,unsigned dt) {
        const auto& k=tune;
        low=health<(low?k.low_clear:k.low_health);
        leader_low=leader_health>0&&leader_health<(leader_low?k.leader_low_clear:k.leader_low);
        overrun=walk>(overrun?k.tether_clear:k.tether);
        // Has the leader been coming to us, or going away?
        leader_moving=coming=false;march_x=march_z=0;
        bool away=false;
        for(unsigned i=0;i<samples;++i) {
            const unsigned age=now-trail[i].frame;
            if(age<15)continue;
            const float x=leader.x-trail[i].at.x,z=leader.z-trail[i].at.z,moved=std::hypot(x,z);
            if(moved>1.f&&age<=45)leader_moving=true;
            const float tx=self.x-trail[i].at.x,tz=self.z-trail[i].at.z,t=std::hypot(tx,tz);
            const float toward=t>0.1f?(x*tx+z*tz)/t:0.f;
            if(age<=45&&moved>=k.coming&&(toward>=0.5f*moved||walk<=k.support))coming=true;
            if(moved>=k.marching){march_x=x/moved;march_z=z/moved;}
            if(moved>=k.departing&&toward<=-0.5f*moved)away=true;
        }
        if(!leader_moving)march_x=march_z=0;
        if(walk<=k.support||(leaving&&(coming||(!leader_moving&&v.leader_still>30))))leaving=false;
        else if(away&&leader_moving&&!coming&&walk>k.support+k.departing_gap)leaving=true;
        if(!samples||now-trail[0].frame>=15) {
            for(std::size_t i=trail.size()-1;i>0;--i)trail[i]=trail[i-1];
            trail[0]={leader,now};
            samples=std::min<unsigned>(samples+1,unsigned(trail.size()));
        }
        // The leader moved on: the level is open again.
        if(!anchored||far(leader,anchor)>k.moved_on) {
            anchored=true;anchor=leader;
            trips=0;scout_after=0;blocked={};
        }
        // The escort code may settle short of return_done. Standing there is home too.
        const bool homeward=out.goal==Goal::Return||out.goal==Goal::Escort;
        if(!homeward||walk>k.escort_range||walk<home_walk-0.5f||walk>home_walk+2.f){home_walk=walk;home_since=now;}
        parked=homeward&&walk<=k.escort_range&&now-home_since>=k.parked_after;
        if(parked||walk<=(leader_moving?k.support:k.return_done)){
            owed=false;
            if(out.goal!=Goal::Wait)wait_used=0;     // a wait beside the leader ends as well
        }
        if(leaving)owed=true;
        if(out.goal==Goal::Wait)wait_used+=dt;
        pressing=threats=0;
        for(std::size_t n=0;n<std::min(v.foes.size(),foe_limit);++n) {
            const auto& f=v.foes[n];
            if(f.spawner||!ok(f.at))continue;
            pressing+=f.visible&&far(f.at,self)-std::clamp(num(f.radius),0.f,5.f)<=k.press_range;
            threats+=(f.visible||f.victim>=0)&&far(f.at,leader)<=k.threat_group;
        }
        // Somebody has to be near the leader. If nobody is, the nearest goes.
        unsigned mates=0,home=0;bool nearest=true;
        for(unsigned i=0;i<4;++i)if(mate_on[i]) {
            ++mates;home+=mate_home(v,i);
            if(mate_gap[i]<straight||(mate_gap[i]==straight&&i<seat))nearest=false;
        }
        // Several monsters on the group: everybody fights, beside the leader anyway.
        alone_for=mates&&!home&&!is_home()&&threats<k.threats_all?alone_for+dt:0;
        if(alone_for>=k.nobody_home&&nearest)recalled=true;
        if(recalled&&(parked||walk<=k.return_done||!mates||home))recalled=false;
        // More on us than we can handle, away from help: leave while we can.
        if(parked||walk<=k.return_done)outmatched=false;
        else if(walk>k.support&&health<k.healthy&&float(pressing)>able_at(self)+1.f)outmatched=true;
    }

    float able_at(const Vec& at) const {
        const auto& k=tune;
        float n=k.able*std::clamp(health/k.healthy,0.2f,1.25f);
        if(far(at,leader)<=k.able_range)n+=k.able_friend;
        for(unsigned i=0;i<4;++i)if(mate_on[i]&&far(at,mate_at[i])<=k.able_range)n+=k.able_friend;
        return n;
    }
    float home() const {return tune.support+tune.home_slack;}
    bool mate_home(const View& v,unsigned i) const {
        const auto& m=v.mates[i];
        if(mate_gap[i]>home())return false;
        if(m.goal==Goal::Scout||m.goal==Goal::Wait)return ok(m.place)&&far(m.place,leader)<=home();
        if(m.goal!=Goal::Hunt)return true;
        for(std::size_t n=0;n<std::min(v.foes.size(),foe_limit);++n)
            if(v.foes[n].id==m.target)return ok(v.foes[n].at)&&far(v.foes[n].at,leader)<=home();
        return false;
    }
    bool is_home() const {
        if(parked)return true;
        if(straight>home())return false;
        if(out.goal==Goal::Scout||out.goal==Goal::Wait)return far(out.place,leader)<=home();
        return out.goal!=Goal::Hunt||far(out.place,leader)<=home();   // out.place: where the target was
    }
    // May we go beyond `support`? All companions compute the same turn from
    // the same positions, so two never leave at once.
    bool may_roam(const View& v) const {
        if(recalled)return false;
        unsigned count=1,mine=0;bool mates=false;
        for(unsigned i=0;i<4;++i)if(mate_on[i]) {
            mates=true;
            if(mate_home(v,i)){++count;if(i<seat)++mine;}
        }
        if(!mates||threats>=tune.threats_all)return true;
        // Out already: carry on. Merely lagging behind a running leader is not "out".
        if(!is_home())return count>=2||out.goal==Goal::Hunt||out.goal==Goal::Scout||out.goal==Goal::Wait;
        return count>=2&&(now/tune.turn)%count==mine;
    }
    bool is_leader(const View& v,int victim) const {   // an unnamed leader may be any human
        return v.leader_seat<0?human(v,victim):victim==v.leader_seat&&unsigned(victim)!=seat;
    }
    bool turn_coming(const View& v) const {
        if(recalled||!is_home())return false;
        for(unsigned i=0;i<4;++i)if(mate_on[i]&&mate_home(v,i))return true;
        return false;
    }
    bool human(const View& v,int victim) const {
        return victim>=0&&victim<4&&unsigned(victim)!=seat&&!v.mates[victim].active;
    }

    void commit(Intent next) {
        if(!ok(next.place))next.place=self;
        next.score=num(next.score);
        if(next.goal!=out.goal||next.target!=out.target||next.place_key!=out.place_key){plan_since=now;planned=true;}
        if(next.target!=out.target||(next.goal==Goal::Hunt)!=(out.goal==Goal::Hunt)) {
            target_since=now;best_gap=best_life=1e9f;progress=now;
        }
        if(next.goal==Goal::Scout&&(out.goal!=Goal::Scout||next.place_key!=out.place_key)) {
            place_since=place_seen=now;best_gap=far(self,next.place);progress=now;
        }
        if(next.goal==Goal::Wait&&out.goal!=Goal::Wait)wait_walk=walk;
        out=next;
    }
    Intent make(Goal g,const char* why,const Vec& place,float score=0,std::uint32_t target=0,std::uint32_t key=0) const {
        Intent i;i.goal=g;i.why=why;i.place=place;i.score=score;i.target=target;i.place_key=key;
        return i;
    }

    Intent choose(const View& v) {
        const auto& k=tune;
        Intent next;
        if(rescue(v,next))return next;
        if(low)return home_again("hurt, falling back");
        if(outmatched)return home_again("outnumbered, falling back");
        if(overrun&&!leaving){owed=true;return home_again("too far out");}
        // A plan gets its second before anything but an emergency replaces it.
        const bool fresh=planned&&now-plan_since<k.commit;
        if(hunt(v,next)&&(!fresh||out.goal==Goal::Hunt||pressing_pick))return next;
        if(fresh&&out.goal==Goal::Scout&&!overrun&&scout(v,next))return next;
        if(fresh&&out.goal==Goal::Wait&&!overrun)return make(Goal::Wait,"waiting for the leader",out.place,0,0,out.place_key);
        if(leaving||overrun)return home_again("leader is travelling on");
        if(recalled)return home_again("nobody is with the leader");
        // The fight is over: straight back to the group, no looking round out there.
        if((out.goal==Goal::Hunt||out.goal==Goal::Rescue)&&walk>k.return_done) {
            owed=true;
            return home_again("fight over, regrouping");
        }
        if(out.goal==Goal::Wait&&leader_moving&&!coming){give_up();return home_again("leader moved on");}
        if(out.goal==Goal::Wait) {
            // Net progress only: a leader fighting on the spot steps both ways.
            const bool came=walk<=wait_walk-k.came_closer;
            if(came||coming) {
                if(came){wait_used=0;trips=0;scout_after=0;wait_walk=walk;}
                if(scout(v,next))return next;
                if(walk<=k.return_done)return make(Goal::Escort,"leader caught up",leader);
                return make(Goal::Wait,"leader is coming",out.place,0,0,out.place_key);
            }
            if(wait_used<k.wait_time)return make(Goal::Wait,"waiting for the leader",out.place,0,0,out.place_key);
            give_up();
        }
        if(owed&&walk>k.return_done)return home_again("walking back to the leader");
        if(fresh&&(out.goal==Goal::Return||out.goal==Goal::Escort))return home_again("with the leader");
        if(scout(v,next))return next;
        // Nothing left to do out here. Escort is already on its way back.
        if(walk>k.support&&out.goal!=Goal::Escort) {
            if(out.goal==Goal::Scout||out.goal==Goal::Wait)give_up();
            return home_again("clear, going back");
        }
        return make(Goal::Escort,"with the leader",leader);
    }

    // Return walks the trail back, Escort keeps up with the leader. Both lead
    // home, so the one already chosen stays until it is done.
    Intent home_again(const char* why) const {
        const auto& k=tune;
        Goal g=out.goal;
        if(g==Goal::Return) {
            if((parked||walk<=k.return_done)&&now-plan_since>=k.commit)g=Goal::Escort;
        } else if(g!=Goal::Escort||!leaving)g=leaving||walk<=k.escort_range?Goal::Escort:Goal::Return;
        return make(g,why,leader);
    }

    // An unanswered trip: go back, and take longer before the next one.
    void give_up() {
        const auto& k=tune;
        const unsigned rest=std::min(k.cooldown<<std::min(trips,4u),k.cooldown_max);
        ++trips;
        // The rest starts at home, so the walk back is added.
        const unsigned back=unsigned(std::min(walk,100.f)/0.25f);
        scout_after=now+back+rest;
        if(out.place_key)hold(blocked,block_at,out.place_key,back+2*rest);
        owed=walk>k.return_done;
        wait_used=0;
    }

    float strike_range(const View& v) const {
        return v.form_reach>0.f?v.form_reach:v.melee?tune.melee_reach:tune.ranged_reach;
    }
    bool rescue(const View& v,Intent& next) {
        const auto& k=tune;
        const bool need=v.leader_helpless||leader_low||
            (v.leader_attacked&&leader_health>0&&leader_health<k.leader_vulnerable);
        Vec at=leader;int victim=-1;
        const char* why=v.leader_helpless?"leader is down":leader_low?"leader is badly hurt":
            need?"leader is attacked while weak":"making sure the leader is safe";
        if(need)rescue_until=now+k.rescue_hold;
        if(now>=rescue_until||!rescue_until) {
            // A hurt mate with a monster on it, when that does not strip the leader.
            if(low||leaving||overrun)return false;
            float best=k.mate_help;
            for(unsigned i=0;i<4;++i) {
                if(!mate_on[i]||!(v.mates[i].health<k.low_health)||mate_gap[i]>limit)continue;
                const float d=far(self,mate_at[i]);
                if(d>=best||(mate_gap[i]>k.support&&!may_roam(v)))continue;
                for(std::size_t n=0;n<std::min(v.foes.size(),foe_limit);++n) {
                    const auto& f=v.foes[n];
                    if(f.victim==int(i)&&!f.spawner&&ok(f.at)&&far(f.at,mate_at[i])<5.f) {
                        best=d;victim=int(i);at=mate_at[i];why="a team-mate is in trouble";break;
                    }
                }
            }
            if(victim<0)return false;
        }
        // The attacker that matters most: after the victim, close to it, close to us.
        std::uint32_t target=0;float best=1e9f;
        for(std::size_t n=0;n<std::min(v.foes.size(),foe_limit);++n) {
            const auto& f=v.foes[n];
            if(!ok(f.at)||!f.id)continue;
            const float d=far(f.at,at);
            if(d>k.threat_range)continue;
            // Without a route the leader is the goal: the way home can drop down a ledge, roving cannot.
            if(far(f.at,self)-std::clamp(num(f.radius),0.f,5.f)>strike_range(v)||!f.visible) {
                if(!f.reachable&&out.goal==Goal::Rescue&&out.target==f.id)hold(shunned,shun_at,f.id,2*k.shun);
                if(!f.reachable||held(shunned,f.id))continue;
            }
            float cost=d+0.3f*far(f.at,self)+(f.spawner?6.f:0.f);
            const bool attacker=victim<0?is_leader(v,f.victim):f.victim==victim;
            if(attacker)cost-=4.f;
            else if(human(v,f.victim))cost-=1.5f;
            // Cover a second attacker when a healthy ally is already in
            // striking range. Giants and lone threats still get joint fire.
            if(!f.spawner&&f.radius<k.big_radius)for(unsigned i=0;i<4;++i){
                if(!mate_on[i]||v.mates[i].target!=f.id||v.mates[i].health<k.low_health||
                   far(mate_at[i],f.at)>k.melee_reach+f.radius)continue;
                cost+=2.5f;break;
            }
            // Don't spend the first second of a rescue locked onto a
            // generator or bystander when the real attacker arrives.
            if(out.goal==Goal::Rescue&&out.target==f.id)
                cost-=attacker?(now-target_since<k.target_commit?50.f:3.f):0.75f;
            if(cost<best){best=cost;target=f.id;}
        }
        next=make(Goal::Rescue,why,at,target?20.f-best:0.f,target);
        return true;
    }

    bool hunt(const View& v,Intent& next) {
        const auto& k=tune;
        const std::size_t count=std::min(v.foes.size(),foe_limit);
        if(!count)return false;
        const bool hunting=out.goal==Goal::Hunt,roam=may_roam(v);
        const bool fresh=hunting&&now-target_since<k.target_commit;
        pressing_pick=false;
        const float weapon_reach=strike_range(v);
        const float span=std::max(limit,12.f);
        // Daring scales how far from the leader we fight.
        const bool marching=march_x!=0||march_z!=0;
        const float reach=roam?k.support+(limit-k.support)*daring:k.support;
        const Foe *pick=nullptr,*current=nullptr;
        float pick_score=-1e9f,current_score=-1e9f;
        bool pick_urgent=false,pick_close=false,contested=false;
        for(std::size_t n=0;n<count;++n) {
            const auto& f=v.foes[n];
            if(!f.id||!ok(f.at)||held(shunned,f.id))continue;
            const bool mine=hunting&&f.id==out.target,keep=mine&&fresh;
            const float radius=std::clamp(num(f.radius),0.f,5.f);
            const float d=std::max(0.f,far(f.at,self)-radius),dl=far(f.at,leader);
            const bool in_reach=d<=weapon_reach&&f.visible;
            if(!f.reachable&&!in_reach) {
                if(mine)hold(shunned,shun_at,f.id,k.unreachable_shun);
                continue;
            }
            const bool after_leader=!f.spawner&&is_leader(v,f.victim)&&dl<=k.threat_range;
            const bool after_other=!f.spawner&&human(v,f.victim)&&!is_leader(v,f.victim);
            const bool after_us=!f.spawner&&f.victim==int(seat)&&d<=(mine?7.f:5.f);
            const bool urgent=after_us||(after_leader&&dl<=5.f);
            const bool close=!f.spawner&&f.visible&&d<=k.press_range;
            const bool big=f.spawner||radius>=k.big_radius;
            if(dl>reach+(mine?k.target_slack:0.f)&&!after_us&&!keep)continue;
            if(leaving&&!keep&&!(mine&&big&&d<=k.major_near&&!overrun)&&!(after_leader&&dl<=(mine?8.f:6.f)))continue;
            // Only prey ahead of a leader on the march: we would be called away from the rest.
            if(!mine&&!urgent&&d>k.major_near&&(march_x!=0||march_z!=0)&&
               (f.at.x-leader.x)*march_x+(f.at.z-leader.z)*march_z<k.march_ahead*dl)continue;
            // A marching leader is not left behind: a hero runs no faster, so
            // every stop costs ground for good. Only an attack on the group, or
            // one just ahead on the way, is worth one.
            if(!keep&&!urgent&&!after_leader&&marching&&!(d<=k.march_strike&&dl<=k.support&&
               (f.at.x-leader.x)*march_x+(f.at.z-leader.z)*march_z>=0.7f*dl))continue;
            // Out of the group (walking back, or a fight just ended out there): a new
            // one only when it is close to us and to the leader.
            if(!mine&&!urgent&&(owed||recalled||walk>home())&&(d>k.after_fight||dl>k.threat_group))continue;

            unsigned pack=0;
            for(std::size_t m=0;m<count;++m) {
                const auto& o=v.foes[m];
                const float x=o.at.x-f.at.x,z=o.at.z-f.at.z;
                pack+=m!=n&&!o.spawner&&x*x+z*z<k.pack_range*k.pack_range&&std::fabs(o.at.y-f.at.y)<3.f;
            }
            const float friends=float(std::min(pack,4u));
            const float life=num(f.life);
            float cost=k.travel*d*(f.visible?1.f:k.hidden)/span*(2.f-daring);
            if(v.form_reach==0.f&&hero==3)cost*=0.75f;            // Archer: distance is no object
            float score=1.f-cost;
            // A pack too big for us and whoever is near it. The leader's attackers are not a choice.
            const float excess=std::clamp(float(pack)+(f.spawner?0.f:1.f)-able_at(f.at),0.f,5.f);
            if(!after_leader)score-=k.outnumbered*excess*(close||after_us?k.engaged:1.f);
            if(f.spawner)score+=k.spawner+(excess>0.f?0.f:k.fed*friends)-k.pressed*float(std::min(pressing,3u));
            else score+=k.threat*std::max(0.f,1.f-dl/k.threat_range);
            if(after_leader)score+=k.chasing;
            if(after_other)score+=k.chasing_other;
            if(after_us)score+=k.defend;
            if(life>0) {
                score+=k.finish*std::max(0.f,1.f-life/100.f);
                score-=k.tough*std::min(1.f,life/k.tough_life)*(f.spawner?0.5f:1.f);
            }
            // A monster chooses the same prey on the way in as it does in
            // combat. Cap its preference at a class bonus, below a mate's claim.
            if(v.form_reach>0.f)score+=std::clamp(.1f*num(f.preference),-.4f,.4f);
            else switch(hero) {
            case 0: if(radius>=k.big_radius)score+=0.35f;break;    // Warrior: the biggest one
            case 1: if(after_leader)score+=0.4f;break;              // Valkyrie: the leader's attackers
            case 2: score+=0.1f*std::min(friends,3.f);break;       // Wizard: packs
            case 3: if(!f.spawner&&d>k.melee_reach&&f.visible)score+=0.2f;break;   // Archer: clear shots
            case 4: score+=f.spawner?0.3f:0.07f*friends;break;     // Dwarf: spawners, then packs
            case 5: score+=0.3f*std::max(0.f,1.f-dl/k.support);break;              // Knight: the leader's ring
            case 6: if(life>0&&life<100)score+=0.3f;break;         // Sorceress: the weak
            case 7: if(after_us)score+=0.35f;break;                // Jester: whoever chases it
            }
            // In plain view of a fresh hero: always worth the walk, whatever the class.
            if(f.visible&&excess<=0.f&&daring>=0.5f)
                score=std::max(score,k.hunt_enter+k.plain_view*(1.f-std::min(1.f,d/(2.f*span))));
            // Split ordinary monsters. Two that picked the same one settle it
            // by distance, then seat, so only one of them moves on.
            for(unsigned i=0;i<4;++i) {
                if(!mate_on[i]||v.mates[i].target!=f.id||
                   (v.mates[i].goal!=Goal::Hunt&&v.mates[i].goal!=Goal::Rescue))continue;
                const float ours=far(f.at,self),theirs=far(f.at,mate_at[i]);
                const bool first=ours<theirs||(ours==theirs&&seat<i);
                if(mine&&first)continue;
                score-=big||urgent||close||(first&&ours+k.claim_nearer<theirs)?k.claimed_big:k.claimed;
                if(mine&&!big&&!urgent&&!close&&!fresh)contested=true;
            }
            if(mine) {
                if(d<best_gap-0.5f||(life>0&&life<best_life-0.5f)||(in_reach&&life<=0)) {
                    progress=now;best_gap=std::min(best_gap,d);
                    if(life>0)best_life=std::min(best_life,life);
                } else if(now-progress>=k.stall) {
                    hold(shunned,shun_at,f.id,k.shun);
                    continue;
                }
                current=&f;current_score=score;
            }
            if(score>pick_score||(score==pick_score&&pick&&f.id<pick->id)){pick=&f;pick_score=score;pick_urgent=urgent;pick_close=close;}
        }
        if(current&&!fresh&&current_score<(contested?k.hunt_enter:k.hunt_keep)) {
            if(contested)hold(shunned,shun_at,current->id,k.yield);
            if(pick==current)pick=nullptr;
            current=nullptr;
        }
        if(current&&pick!=current) {
            const float margin=contested?0.1f:!fresh?k.target_margin:pick_urgent?k.emergency_margin:1e9f;
            if(pick_score<current_score+margin){pick=current;pick_score=current_score;}
            else if(contested)hold(shunned,shun_at,current->id,k.yield);
        }
        if(!pick||(pick!=current&&pick_score<k.hunt_enter))return false;
        const char* why=pick->spawner?"closing a spawner":is_leader(v,pick->victim)&&far(pick->at,leader)<=k.threat_range?
            "clearing the leader's attacker":pick->victim==int(seat)?"fighting off an attacker":
            human(v,pick->victim)&&!is_leader(v,pick->victim)?"helping another player":
            far(pick->at,leader)<=k.support?"clearing around the leader":"hunting ahead";
        pressing_pick=pick_urgent||pick_close;
        next=make(Goal::Hunt,why,pick->at,pick_score,pick->id);
        return true;
    }

    Intent wait_here() const {return make(Goal::Wait,"reached, waiting for the leader",out.place,0,0,out.place_key);}
    bool scout(const View& v,Intent& next) {
        const auto& k=tune;
        const bool scouting=out.goal==Goal::Scout;
        // Only a look round while the leader stands: a moving leader is escorted.
        if(leader_moving||leader_still<k.scout_still)return false;
        const bool roam=may_roam(v);
        const float reach=std::min(k.scout_reach,roam?k.support+(limit-k.support)*daring:k.support);
        bool arrived=false;
        if(scouting) {
            const float d=far(self,out.place);
            if(d<best_gap-0.5f){best_gap=d;progress=now;}
            if(d<=k.reached) {
                if(out.place_key)hold(stale,stale_at,out.place_key,k.stale_time);
                arrived=true;lost_routes=0;
            } else if(walk>=limit&&!coming) {
                next=make(Goal::Wait,"far enough, waiting for the leader",self,0,0,out.place_key);
                return true;
            } else if(now-progress>=k.stall) {
                hold(blocked,block_at,out.place_key,k.shun);
            }
        }
        if(now<scout_after&&(!scouting||held(blocked,out.place_key)))return false;
        // Our turn to leave comes soon: no stroll round the leader until then.
        if(!scouting&&!roam&&turn_coming(v))return false;
        // The next stop leads outward, or we would hop about beside the leader.
        const bool onward=arrived||out.goal==Goal::Wait;
        const float span=std::max(limit,12.f);
        const float hx=num(v.leader_heading.x),hz=num(v.leader_heading.z);
        const Place *pick=nullptr,*current=nullptr;
        float pick_score=-1e9f,current_score=-1e9f;
        for(std::size_t n=0;n<std::min(v.places.size(),place_limit);++n) {
            const auto& p=v.places[n];
            if(!ok(p.at)||!(p.value>0)||!std::isfinite(p.value)||held(blocked,p.key))continue;
            const bool mine=scouting&&p.key==out.place_key;
            const float d=far(self,p.at),path=std::max(num(p.walk),d);
            // Both legs of the triangle: the leader cannot be nearer to it than this.
            const float dl=std::max(far(p.at,leader),std::fabs(path-walk));
            if(dl>reach+(mine?k.target_slack:0.f)||d<(mine?k.reached:k.new_place))continue;
            if(onward&&far(p.at,leader)<straight+k.onward)continue;
            float score=std::min(p.value,1.f)-k.place_travel*path/span+k.place_out*std::min(1.f,far(p.at,leader)/reach);
            const float px=p.at.x-leader.x,pz=p.at.z-leader.z,pl=std::hypot(px,pz);
            const float along=pl>1.f?std::clamp((px*hx+pz*hz)/pl,-1.f,1.f):0.f;
            // Never turn back past a leader on the march.
            if(leader_moving&&!mine&&along<k.place_behind)continue;
            score+=k.place_heading*along;
            if(held(stale,p.key)) {
                if(onward||leader_moving)continue;
                score-=k.place_stale;
            }
            bool taken=false;
            for(unsigned i=0;i<4;++i)if(mate_on[i]) {
                const auto& m=v.mates[i];
                const bool busy=(m.goal==Goal::Scout||m.goal==Goal::Wait)&&ok(m.place);
                const Vec to=busy?m.place:mate_at[i];
                if(busy&&far(to,p.at)<k.place_claim) {
                    const float ours=far(self,p.at),theirs=far(mate_at[i],p.at);
                    if(!mine||theirs<ours||(theirs==ours&&i<seat))taken=true;
                }
                const float mx=to.x-leader.x,mz=to.z-leader.z,ml=std::hypot(mx,mz);
                if(pl>1.f&&ml>3.f)score-=k.place_fan*std::max(0.f,(px*mx+pz*mz)/(pl*ml));
            }
            if(mine)place_seen=now;
            if(taken&&!(mine&&now-place_since<k.commit))continue;   // the mate's
            if(mine){current=&p;current_score=score;}
            if(score>pick_score&&(mine||score>=k.place_enter)){pick=&p;pick_score=score;}
        }
        if(current&&pick!=current&&(now-place_since<k.place_commit||pick_score<current_score+k.place_margin)) {
            pick=current;pick_score=current_score;
        }
        // Proposals are rebuilt all the time. Do not turn round for one gap.
        if(scouting&&!arrived&&!current&&!held(blocked,out.place_key)&&now>place_seen) {
            // Dropped although we never got closer: there was no route. Others
            // around it would fail the same way, so rest before the next.
            if(now-progress>=(progress==place_since?1u:k.no_route)) {
                hold(blocked,block_at,out.place_key,k.shun);
                scout_after=now+(k.no_route<<std::min(lost_routes++,3u));
                return false;
            }
            if(now-place_seen<k.place_grace){next=out;return true;}
        }
        if(!pick) {
            // A leader who is right here and walking needs no waiting for.
            if(!arrived||(walk<=k.return_done&&leader_moving))return false;
            next=wait_here();
            return true;
        }
        next=make(Goal::Scout,leader_moving?"advancing ahead of the leader":"scouting ahead",pick==current?out.place:pick->at,pick_score,0,pick->key);
        return true;
    }
};
}
