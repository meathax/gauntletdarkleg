#pragma once
#include "enemy_model.h"
#include "../console_play.h"
#include <atomic>
#include <mutex>
#include <bit>

namespace gdl::bestiary {
using Body = std::shared_ptr<const Model>;

// The UI publishes a fully decoded model. Only the simulation can put it
// into play. Readers keep a shared reference for the entire render pass.
class Party {
    struct Seat {
        Body active, pending;
        bool requested=false;
        int hero=-1,kind=-1;
        int companion=-1;
    };
    enum class Phase { Idle, Unloading, Loading, Attaching, Panel };
    struct Change {
        Phase phase=Phase::Idle;
        unsigned seat=0;
        uint32_t character=0,kind=0;
        uint64_t ra=0;
        Body body;
    } change_;
    mutable std::mutex lock_;
    std::array<Seat,4> seats_{};
    unsigned ai_=0;
    std::array<Body,4> defaults_{};
    std::atomic<unsigned> occupied_{0};
    void publish() {
        unsigned bits=0;
        for(unsigned i=0;i<4;++i) {
            if(seats_[i].active || seats_[i].requested || seats_[i].hero>=0 || defaults_[i]) bits|=1u<<i;
            active_forms[i].store((ai_&(1u<<i)) && seats_[i].active?unsigned(seats_[i].active->id)+1:0,std::memory_order_relaxed);
        }
        occupied_.store(bits,std::memory_order_release);
    }
public:
    bool any() const { return occupied_.load(std::memory_order_acquire)!=0; }
    void prepare(unsigned seat,Body body) {
        if(seat>=4 || (body && !form(body->id)))return;
        std::lock_guard guard(lock_);
        defaults_[seat]=std::move(body);
        publish();
    }
    Body current(unsigned seat, bool include_pending=false) const {
        if(seat>=4 || !(occupied_.load(std::memory_order_acquire)&(1u<<seat))) return {};
        std::lock_guard guard(lock_);
        if(!(ai_&(1u<<seat)))return {};
        const auto& s=seats_[seat];
        return include_pending && s.requested ? s.pending : s.active;
    }
    // A new seat can render immediately during the level introduction.
    // Mid-fight swaps keep the old rig until the safe combat handoff.
    Body visible(unsigned seat) const {
        if(seat>=4 || !(occupied_.load()&(1u<<seat)))return {};
        std::lock_guard guard(lock_);
        if(!(ai_&(1u<<seat)))return {};
        const auto& s=seats_[seat];
        if(s.active)return s.active;
        if(change_.phase!=Phase::Idle && change_.seat==seat)return change_.body;
        return s.pending;
    }
    void reset() {
        std::lock_guard guard(lock_);
        ai_=0;
        seats_={};
        change_={};
        publish();
    }
    void poll(const scene::GuestRam& ram, bool network,unsigned ai=0) {
        if(!any()) return;
        const unsigned state=ram.u32(0x8021CC00u);
        std::lock_guard guard(lock_);
        ai_=network?0:ai&15;
        if(change_.phase!=Phase::Idle){publish();return;}
        for(unsigned i=0;i<4;++i) {
            auto& seat=seats_[i];
            const unsigned base=console::record(i);
            if(network || (state&0xf000)==0x8000 || (!ram.u32(base+0xc8) && !ram.u32(base+0xc))) {
                seat={};
                if(network)defaults_[i].reset();
                continue;
            }
            // Stop rendering and driving the form immediately. Restore a
            // different donor only at the ordinary safe PlayerUpdate boundary.
            if(!(ai_&(1u<<i))) {
                seat.active.reset();
                seat.pending.reset();
                seat.companion=-1;
                seat.requested=seat.hero>=0;
                continue;
            }
            const int wanted=defaults_[i]?defaults_[i]->id:-1;
            if(wanted!=seat.companion) {
                seat.companion=wanted;
                seat.pending=defaults_[i];
                seat.requested=true;
            }
        }
        publish();
    }

    // InputDecodeMoves has resolved the AI's path and aim. Constrain only
    // stick strength, leaving collision, knockback and special moves native.
    void pace(console::Ram r) const {
        if(r.u32(0x8021cc00)!=0x400f)return;
        for(unsigned i=0;i<4;++i) {
            const auto* f=active_form(i);
            const auto p=console::record(i);
            if(!f || r.u32(p+0xc8)!=1 || r.u32(p+0x228)>14 || r.u32(p+0xfc)&0x400)continue;
            const auto stick=0x8021d720u+i*0x1c+0x18;
            const float input=r.f32(stick);
            if(!(input>0 && input<=1))continue;
            const float drive=r.f32(p+0xf0)*r.f32(p+0x92c)*r.f32(p+0x924);
            // The per-kind table is in units per 60 Hz field. Ease into
            // EnemyWalk's double-speed run when the party pulls away.
            const float walk=60.f*r.f32(0x80153624+4*f->kind());
            if(!(walk>0 && drive>walk && std::isfinite(drive)))continue;
            float nearest=8.f;
            for(unsigned j=0;j<4;++j) {
                const auto leader=console::record(j);
                if((ai_&(1u<<j)) || r.u32(leader+0xc8)!=1 || !(r.f32(leader+0x758)>0))continue;
                const float dx=r.f32(leader+0x34)-r.f32(p+0x34);
                const float dz=r.f32(leader+0x3c)-r.f32(p+0x3c);
                nearest=std::min(nearest,std::sqrt(dx*dx+dz*dz));
            }
            const float limit=walk*std::clamp(nearest*.25f,1.f,2.f)/drive;
            if(input>limit)r.put32(stick,std::bit_cast<uint32_t>(limit));
        }
    }
    // Simulation only. The original hero owns XP, passport items and saves.
    // The donor owns the loaded character data, missile sets and all Turbo tiers.
    void passport(unsigned i,uint64_t& value,bool kind=false) const {
        if(i>=4 || seats_[i].hero<0)return;
        value=kind?seats_[i].kind:seats_[i].hero;
    }
    void unload(unsigned i,console::Ram ram) {
        if(i>=4 || change_.phase!=Phase::Idle)return;
        std::lock_guard guard(lock_);
        auto& s=seats_[i];
        if(s.hero<0)return;
        ram.put32(console::record(i)+4,s.kind);
        ram.put32(console::record(i)+8,s.hero);
        s.hero=s.kind=-1;
        publish();
    }
    struct Call { uint32_t target=0,a0=0,a1=0; };
    // Like console Save Now, enter only at the argument-free PlayerUpdate
    // boundary. Each guest call returns here. Never hold a lock across it.
    Call update(console::Ram ram,uint64_t& ra) {
        std::lock_guard guard(lock_);
        auto& tx=change_;
        if(tx.phase!=Phase::Idle) {
            const auto p=console::record(tx.seat);
            if(tx.phase==Phase::Unloading) {
                tx.phase=Phase::Loading;
                ram.put32(p+4,tx.kind);
                ram.put32(p+8,tx.character);
                return {0x8001d6e4u,tx.seat,p}; // PlayerLoad, without PlayerStart's respawn/reset
            }
            if(tx.phase==Phase::Loading) {
                // PlayerLoad creates an identity root. Bind the existing
                // world matrix to it before PlayerUpdate reads it back.
                tx.phase=Phase::Attaching;
                return {0x80019b90u,p,1}; // PlayerFloorAttach, including moving platforms
            }
            if(tx.phase==Phase::Attaching) {
                tx.phase=Phase::Panel;
                // The textures used by the old blits belonged to the previous model.
                return {0x80021fe0u,tx.seat,ram.u32(p+0x93c)==2?2u:1u};
            }
            ra=tx.ra;
            auto& s=seats_[tx.seat];
            s.active=std::move(tx.body);
            if(s.active && !(ai_&(1u<<tx.seat))) {
                s.requested=true;
                s.companion=-1;
                s.pending.reset();
            }
            if(!s.active)s.hero=s.kind=-1;
            // Restart only animation state. Keep transform, stats, health,
            // power-ups, inventory, keys, XP and the live Turbo meter.
            for(unsigned off:{0x78u,0x224u,0x228u,0x22cu,0x87cu,0x934u})ram.put32(p+off,0);
            tx={};
            publish();
            return {};
        }
        if(ram.u32(0x8021cc00)!=0x400f || ram.u32(0x8021cf04))return {};
        for(unsigned i=0;i<4;++i) {
            auto& s=seats_[i];
            if(!s.requested && (!s.active || s.hero>=0))continue;
            const auto p=console::record(i);
            if(ram.u32(p+0xc8)!=1 || ram.u32(p)!=i || !ram.u32(p+0xc) || !ram.u32(p+0x5c) ||
               ram.u32(p+0x228)>=0x17 || ram.u32(p+0x610) || ram.u32(p+0x614) ||
               ram.u32(p+0x8d4) || ram.u32(p+0x8d8) || ram.u16(p+0x1ae) ||
               (ram.u16(p+0x8fe)&0x730) || (ram.u32(p+0xfc)&0x400) || !(ram.f32(p+0x758)>0) ||
               ram.u32(p+8)>=16 || ram.u32(p+4)>=8)continue;
            const auto& desired=s.requested?s.pending:s.active;
            if(s.hero<0) {s.hero=int(ram.u32(p+8));s.kind=int(ram.u32(p+4));}
            const unsigned character=desired?roster[desired->id].turbo_hero():s.hero;
            const unsigned kind=desired?character:unsigned(s.kind);
            s.requested=false;
            if(character==ram.u32(p+8) && kind==ram.u32(p+4)) {
                s.active=desired;
                s.pending.reset();
                if(!s.active)s.hero=s.kind=-1;
                publish();
                continue;
            }
            tx={Phase::Unloading,i,character,kind,ra,desired};
            s.pending.reset();
            return {0x8001e5d8u,i,0}; // PlayerUnload frees the previous trees and attached effects
        }
        return {};
    }
};
inline Party party;
} // namespace gdl::bestiary
