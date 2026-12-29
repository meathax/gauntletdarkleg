#pragma once
#include "enemy_roster.h"
#include "../scene/scene_geometry.h"
#include <memory>
#include <cmath>
#include <algorithm>

namespace gdl::bestiary {
enum class Motion { Idle, Move, Strike, Shoot, Special, Hurt, Fall, Rise, Enter, Weapon, Count };
struct Part {
    unsigned mesh;
    scene::Mat34 transform;
    unsigned billboard=0;
    unsigned joint=0;
    bool glow=false;        // blended over the rest, without a depth of its own
};
struct Frame { std::vector<Part> parts; };
struct Pose {
    const Frame* frame;
    const Frame* next;
    float weight;
    const Part* match(size_t i) const {
        if(weight<=0 || !next || i>=next->parts.size())return nullptr;
        const auto& p=next->parts[i];
        return p.joint==frame->parts[i].joint?&p:nullptr;
    }
};
struct Clip {
    std::vector<Frame> frames;
    std::string sequence;
    unsigned release=0;
    // AnimState multiplies the 1/30 s tick by the ROM field / 30.
    // A 60 in a sequence header therefore plays at 15 frames per second.
    static constexpr float rate(int field) {return field>0?900.f/field:30.f;}
    float fps=30, recovery_fps=30;
    float duration() const {
        return release ? release/fps+(frames.size()-release)/recovery_fps : frames.size()/fps;
    }
    Pose sample(float seconds, bool loop = true) const {
        if (frames.empty()) return {nullptr, nullptr, 0.f};
        const float dur = duration();
        if (!(dur > 0.f) || !std::isfinite(dur)) return {&frames[0], &frames[0], 0.f};
        float t=std::isfinite(seconds)?std::max(0.f,seconds):0.f;
        t=loop?std::fmod(t,dur):std::min(t,dur);
        const float n=release && t>=release/fps ? release+(t-release/fps)*recovery_fps : t*fps;
        const auto i=std::min(frames.size()-1,size_t(n));
        const auto j=i+1<frames.size()?i+1:loop?0:i;
        return {&frames[i],&frames[j],i==j?0.f:n-float(i)};
    }
    const Frame& at(float seconds, bool loop = true) const {
        static const Frame empty{};
        const Pose p = sample(seconds,loop);
        return p.frame ? *p.frame : empty;
    }
};

// A decoded form owns its geometry and textures. It holds no pointers into
// either the running machine or the short-lived private animation store.
// Multiple seats may sample different poses of one immutable model.
struct Model {
    int id = -1;
    std::vector<scene::Mesh> meshes;
    std::unordered_map<uint32_t, scene::Image> textures;
    scene::Image nameplate;
    Clip projectile;
    std::array<Clip, size_t(Motion::Count)> clips;
    // Every attack of the tree, each with its recovery (see rage).
    std::vector<Clip> attacks;
    float top = 1e6f, bottom = -1e6f, radius = 0;
    float front = 0;        // how far it reaches ahead of its middle at rest
    // Ground the feet cover in a second of the Move clip at its own rate, in
    // units of the model. Zero: this body hovers or glides over the floor.
    float stride = 0;
    // The fall clip ends on the ground. A few banks only stagger or kneel.
    bool lies = false;
    // Those tip over as a whole: how far, and the height that then leaves
    // the body resting on the floor. Their clips end at different angles.
    float tip = 0, lift = 0;
    const Clip& clip(Motion m) const { return clips[size_t(m)]; }
};
// The measured height includes anything held overhead. A raised sword must
// not shrink a champion below the size the game draws the same monster at.
inline float body_scale(const Model& m) {
    const auto& t=roster[m.id].type();
    const float tall=m.bottom-m.top,scale=std::max(1.f,5.6f*t.height/tall);
    // A golem fills a hall and hides the players behind it. It has to pass doors.
    return t.most>0?std::min({scale,t.most/tall,4.7f/std::max(.1f,m.front)}):scale;
}
// Places a model on the floor. `fallen` runs from 0, upright, to 1.
inline scene::Mat34 stance(const Model& m, float scale, float fallen) {
    const float s=std::sin(m.tip*fallen)*scale,c=std::cos(m.tip*fallen)*scale;
    return {scale,0,0, 0,c,-s, 0,s,c, 0,m.lift*fallen*scale-m.top*c,m.top*s};
}
// When the blast of a hero's Turbo goes off and, for the third tier, when its
// wave leaves: the DAMG frames of the donors' character files, 30 a second.
struct Beats { float first=.1f, wave=0; };
inline constexpr Beats turbo_beats(int donor, int action) {
    constexpr float wave[]={9,9,22,29,28,34,11,30};
    if(unsigned(donor)>7)return {};
    if(action==0x45)return {.07f,0};
    if(action==0x46)return {.07f,wave[donor]/30.f};
    if(action>=0x47)return {.3f,0}; // moves with a partner, a cheer
    return {donor<2?.18f:.1f,0};
}
// No monster attacks for as long as a hero's Turbo lasts, up to 2.9 seconds.
// Play its own attacks one after the other: the first lands on the blast, one
// on the wave, and no rest in between.
inline Pose rage(const Model& m, float t, Beats beats) {
    float contact=beats.first;
    size_t n=0;
    auto blow=[&](size_t k)->const Clip& {return m.attacks[k%m.attacks.size()];};
    auto windup=[&](size_t k) {
        const auto& c=blow(k);
        return (c.release?c.release:c.frames.size()/2)/c.fps;
    };
    for(;n<63;++n) {
        float next=contact+std::clamp(blow(n).duration()-windup(n)+windup(n+1),.45f,1.1f);
        if(beats.wave>contact+.01f && next>beats.wave-.45f)next=beats.wave;
        // The next blow begins when its own wind-up needs to, not before
        // the last one has been seen to land.
        if(t<std::max(contact+.12f,next-windup(n+1)))break;
        contact=next;
    }
    const auto& c=blow(n);
    const float at=windup(n)+t-contact;
    if(at>=c.duration())return m.clip(Motion::Idle).sample(at-c.duration());
    return c.sample(at,false);
}
std::shared_ptr<Model> load(scene::FileSource& disk, int id, std::string& error);
std::shared_ptr<const Model> load_playable(scene::FileSource& disk, int id, std::string& error);
} // namespace gdl::bestiary
