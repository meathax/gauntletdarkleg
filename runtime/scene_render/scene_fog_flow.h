#pragma once
// Living fog (GDL_SCENE_LIVING_FOG, docs/NEXTGEN_OPTIONS_fog.md): what a frame feeds the fog besides its light.
//   fog_gather_actors()  things that move near the ground push a wake through the ground layer (the flow field of rt_fog.hlsl)
//   fog_gather_blasts()  spell impacts, rings, weapon pulses, hits, spawns and elemental deaths blow it outwards
//   FogSourceList        local sources by texture name: fires, lava, water and swamp pools, graves, grates and vents
//   fog_wind_travel()    how far the wind of scene_wind.h has carried the air (the gusts integrated, so the drift never jumps)
// Plain data in, gdl::rt::FogParams out; nothing here touches the GPU or guest memory.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "gpu/rt/rt_volume.h"
#include "scene_capture.h"
#include "scene_wind.h"

namespace gdl::scene_render {

enum class FogSourceKind : uint8_t { None = 0, Fire, Lava, Water, Grave, Vent };

// Class of a world texture name (upper or lower case); None for everything that neither smokes nor steams
inline FogSourceKind fog_source_kind(std::string_view raw) {
    std::string n(raw);
    for (char& c : n) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    // "has": anywhere in the name (words long enough to be safe); "word": at the start of the name or of a part after '_'
    // (short words: LAKE must not catch SNOWFLAKE, VENT not EVENT, and FXCOMBOGRNTEX is no bog)
    const auto has = [&](std::initializer_list<const char*> words) {
        for (const char* w : words) if (n.find(w) != std::string::npos) return true;
        return false;
    };
    const auto word = [&](std::initializer_list<const char*> words) {
        for (const char* w : words)
            for (size_t at = n.find(w); at != std::string::npos; at = n.find(w, at + 1))
                if (at == 0 || n[at - 1] == '_') return true;
        return false;
    };
    // effects of spells, weapons, deaths and creatures carry the same words: they are lights, not places
    if (has({"FIRE_AXE", "AMFIRE", "FIRE_AMULET", "FIREBALL", "FBALL", "DEATH", "DTH_", "ATCK", "BOSS", "POTION", "POT_", "CHAR_", "MAGIC", "_HIT"})) return FogSourceKind::None;
    if (has({"LAVA", "MAGMA"})) return FogSourceKind::Lava;
    if (has({"TORCH", "FIRE_BOWL", "FIREBOWL", "FIREWOOD", "FIREPIT", "BRAZIER", "CAMPFIRE"}) || word({"CNDL", "CANDLE"})) return FogSourceKind::Fire;
    if (has({"CRYPT", "COFFIN", "CASKET", "SARCOPH"}) || word({"GRAVE", "TOMB"})) return FogSourceKind::Grave;
    if (has({"SEWER", "STEAM", "GEYSER", "CHIMNEY", "MOUNTFOG", "POISON_GAS"}) || word({"GRATE", "DRAIN", "VENT"})) return FogSourceKind::Vent;
    if (has({"WATER", "MURKY", "SWAMP"}) || word({"RIVER", "LAKE", "MARSH", "SLIME", "OOZE"})) return FogSourceKind::Water;
    return FogSourceKind::None;
}

// Sources of a frame: merged by place, the ones nearest the camera's point of interest kept
class FogSourceList {
public:
    void add(FogSourceKind kind, const float pos[3], float radius) {
        if (kind == FogSourceKind::None || !(radius > 0.0f)) return;
        float ground = 0.0f, air = 0.0f;
        switch (kind) {
        case FogSourceKind::Fire:  air = 0.8f; break;                       // smoke haze round a flame
        case FogSourceKind::Lava:  ground = 0.25f; air = 0.7f; break;        // heat haze over the glow
        case FogSourceKind::Water: ground = 0.9f; air = 0.2f; break;         // mist lies on pools
        case FogSourceKind::Grave: ground = 0.9f; break;                     // seeps out and spreads low
        case FogSourceKind::Vent:  ground = 0.6f; air = 0.6f; break;         // steam: both
        default: return;
        }
        for (Entry& e : entries_) {
            const float dx = e.s.pos[0] - pos[0], dy = e.s.pos[1] - pos[1], dz = e.s.pos[2] - pos[2];
            const float reach = 0.6f * std::max(e.s.radius, radius);
            if (e.kind != kind || dx * dx + dy * dy + dz * dz > reach * reach) continue;
            const float w = 1.0f / static_cast<float>(++e.count);            // running mean of the place, the widest radius
            for (int k = 0; k < 3; ++k) e.s.pos[k] += (pos[k] - e.s.pos[k]) * w;
            e.s.radius = std::max(e.s.radius, radius);
            return;
        }
        if (entries_.size() >= 256) return;
        Entry e;
        e.kind = kind;
        for (int k = 0; k < 3; ++k) e.s.pos[k] = pos[k];
        e.s.radius = radius; e.s.ground = ground; e.s.air = air;
        entries_.push_back(e);
    }
    // nearest first; strength scales both amounts
    void finish(const float focus[3], float strength, gdl::rt::FogParams& out) {
        const auto d2 = [&](const Entry& e) {
            const float dx = e.s.pos[0] - focus[0], dz = e.s.pos[2] - focus[2];
            return dx * dx + dz * dz;
        };
        std::sort(entries_.begin(), entries_.end(), [&](const Entry& a, const Entry& b) { return d2(a) < d2(b); });
        out.source_count = 0;
        for (const Entry& e : entries_) {
            if (out.source_count >= 16) break;
            gdl::rt::FogSource s = e.s;
            s.ground *= strength; s.air *= strength;
            out.sources[out.source_count++] = s;
        }
    }
    size_t size() const { return entries_.size(); }

private:
    struct Entry { gdl::rt::FogSource s; FogSourceKind kind = FogSourceKind::None; unsigned count = 1; };
    std::vector<Entry> entries_;
};

// Distance the air has drifted by time t (seconds) at the base speed: the integral of speed * (0.75 + 0.5 * gust), with the
// gust of scene_wind_gust() at the origin, in closed form. Monotonic, so a gust speeds the drift up without a jump.
inline double fog_wind_travel(double t, double speed) {
    return speed * (t - 0.16 / 0.37 * std::cos(0.37 * t) - 0.09 / 0.83 * std::cos(0.83 * t + 1.7));
}

// Moving things near the ground push the fog: the fastest objects of the frame that were also drawn in the previous one.
// ground_y: the reference floor when known (things far above it do not reach the layer).
inline void fog_gather_actors(const gdl::scene::SceneFrame& f, const gdl::scene::SceneFrame* prev, float dt, float ground_y, bool ground_known,
                              gdl::rt::FogParams& out) {
    out.actor_count = 0;
    if (!prev || !(dt > 1e-4f) || prev == &f) return;
    static thread_local std::unordered_map<uint64_t, uint32_t> before;
    before.clear();
    before.reserve(prev->objects.size());
    for (uint32_t i = 0; i < prev->objects.size(); ++i)
        before.emplace((static_cast<uint64_t>(prev->objects[i].generation) << 32) | prev->objects[i].node, i);
    struct Cand { gdl::rt::FogActor a; float score; };
    static thread_local std::vector<Cand> cands;
    cands.clear();
    for (const gdl::scene::SceneObject& o : f.objects) {
        if (!(o.radius > 0.5f) || o.radius > 14.0f) continue;
        const auto it = before.find((static_cast<uint64_t>(o.generation) << 32) | o.node);
        if (it == before.end()) continue;
        const gdl::scene::SceneObject& b = prev->objects[it->second];
        const float d[3] = {o.world[9] - b.world[9], o.world[10] - b.world[10], o.world[11] - b.world[11]};
        const float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        if (!(dist > 1e-4f) || dist > 8.0f) continue;                    // still, or a teleport
        const float speed = dist / dt;
        if (speed < 0.4f) continue;
        if (ground_known && o.world[10] - o.radius > ground_y + 3.5f) continue;
        Cand c;
        for (int k = 0; k < 3; ++k) { c.a.pos[k] = o.world[9 + k]; c.a.vel[k] = d[k] / dt * std::min(1.0f, 40.0f / speed); }
        c.a.radius = std::clamp(o.radius * 0.6f, 0.9f, 3.5f);
        c.a.strength = 1.0f;
        c.score = std::min(speed, 40.0f) * std::min(o.radius, 4.0f);
        cands.push_back(c);
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
    for (const Cand& c : cands) {
        bool merged = false;
        for (uint32_t i = 0; i < out.actor_count && !merged; ++i) {       // the parts of one body count once
            const gdl::rt::FogActor& a = out.actors[i];
            const float dx = a.pos[0] - c.a.pos[0], dz = a.pos[2] - c.a.pos[2];
            const float reach = 0.8f * std::max(a.radius, c.a.radius);
            merged = dx * dx + dz * dz < reach * reach;
        }
        if (merged) continue;
        out.actors[out.actor_count++] = c.a;
        if (out.actor_count >= 16) break;
    }
}

// Blasts: the combat cues and bursts the capture already tracks (scene_gore.h). time = seconds of game time.
inline void fog_gather_blasts(const gdl::scene::SceneFrame& f, float time, gdl::rt::FogParams& out) {
    struct Cand { gdl::rt::FogBlast b; float score; };
    static thread_local std::vector<Cand> cands;
    cands.clear();
    const auto add = [&](const float pos[3], float radius, float strength, float age) {
        if (!(age >= 0.0f) || age >= 1.0f || !(radius > 0.0f)) return;
        Cand c;
        for (int k = 0; k < 3; ++k) c.b.pos[k] = pos[k];
        c.b.radius = std::clamp(radius, 1.0f, 14.0f); c.b.strength = strength; c.b.age = age;
        c.score = strength * (1.0f - age) * c.b.radius;
        cands.push_back(c);
    };
    for (const auto& cue : f.gore.combat) {
        if (cue.cue == gdl::scene::CombatCue::Chips || cue.cue == gdl::scene::CombatCue::Shot) continue;
        const float life = cue.cue == gdl::scene::CombatCue::Ring ? 0.36f : cue.cue == gdl::scene::CombatCue::WeaponPulse ? 0.32f : 0.16f;
        add(cue.position, 2.0f + cue.scale * 2.5f, cue.cue == gdl::scene::CombatCue::Ring ? 1.0f : 0.7f, cue.age / life);
    }
    const auto burst = [&](const gdl::scene::GoreBurst& b) {
        const float life = b.life > 0.0f ? b.life : b.kind == 6 ? 0.24f : 0.72f;
        add(b.origin, 1.5f + b.radius * 1.5f, b.kind == 7 ? 1.0f : 0.5f, (time - b.born) / life);
    };
    for (const auto& b : f.gore.bursts) burst(b);
    for (const auto& b : f.gore.impacts) burst(b);
    for (const auto& s : f.gore.summons) add(s.origin, std::max(2.0f, s.height * 1.3f), 0.8f, (time - s.born) / 0.6f);
    for (const auto& e : f.gore.elemental) add(e.position, std::max(2.0f, e.height * 1.6f), 0.9f, (time - e.born) / 0.8f);
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
    out.blast_count = 0;
    for (const Cand& c : cands) {
        out.blasts[out.blast_count++] = c.b;
        if (out.blast_count >= 8) break;
    }
}

// Blasts and flying lights from the dynamic light list of the frame (the same lights that light the haze), for captures
// that carry no combat cues (recorded streams) and for everything the cues do not cover: a strong light that appears inside
// the picture is a blast (an explosion, a spell impact), a light that flies is a projectile and drags a wake. Lights that
// enter at the edge of the picture (a torch coming into view) and lights that only flicker are neither.
class FogLightTracker {
public:
    void update(const gdl::rt::VolumeParams& q, float time, float dt, bool cut, gdl::rt::FogParams& out) {
        std::vector<Seen>& now = scratch_;
        now.clear();
        const float half_w = 0.40f * q.screen[0], half_h = 0.40f * q.screen[1];
        for (uint32_t i = 0; i < std::min<uint32_t>(q.light_count, 24); ++i) {
            const gdl::rt::DynamicLight& l = q.lights[i];
            if (l.direction_kind[3] > 0.5f || !(l.color_intensity[3] > 0.0f)) continue;
            const float* v = l.position_range;
            Seen s;
            for (int r = 0; r < 3; ++r) s.pos[r] = q.view_to_world[r * 4 + 0] * v[0] + q.view_to_world[r * 4 + 1] * v[1] + q.view_to_world[r * 4 + 2] * v[2] + q.view_to_world[r * 4 + 3];
            s.range = v[3]; s.energy = l.color_intensity[3];
            s.centred = v[2] > 1.0f && std::fabs(v[0] * q.viewp[0] / v[2]) < half_w && std::fabs(v[1] * q.viewp[1] / v[2]) < half_h;
            now.push_back(s);
        }
        const bool continuous = !cut && time >= last_time_ && time - last_time_ < 0.5f;
        if (!continuous) active_.clear();
        if (continuous && dt > 1e-4f) {
            for (const Seen& n : now) {
                const Seen* same = nullptr;
                float best = 9.0f;                                     // the same light, at most 3 units further on
                for (const Seen& p : prev_) {
                    const float d = dist2(n.pos, p.pos);
                    if (d < best) { best = d; same = &p; }
                }
                if (same && n.energy > 2.0f * same->energy && n.energy >= 1.2f) same = nullptr;     // it flared up: something went off there
                if (!same) {
                    if (!n.centred || n.energy < 0.6f) continue;
                    bool recent = false;                               // one blast per place and moment (a pulsing effect is not a volley)
                    for (const Blast& b : active_) recent = recent || dist2(b.b.pos, n.pos) < 25.0f;
                    if (recent || active_.size() >= 16) continue;
                    Blast b;
                    for (int k = 0; k < 3; ++k) b.b.pos[k] = n.pos[k];
                    b.b.radius = std::clamp(n.range * 0.35f, 2.0f, 8.0f);
                    b.b.strength = std::clamp(n.energy * 0.5f, 0.5f, 1.0f);
                    b.born = time;
                    active_.push_back(b);
                } else if (out.actor_count < 16) {
                    const float speed = std::sqrt(best) / dt;
                    if (speed < 6.0f || speed > 90.0f) continue;
                    bool known = false;                                // the projectile's own mesh may already push
                    for (uint32_t i = 0; i < out.actor_count; ++i) known = known || dist2(out.actors[i].pos, n.pos) < 4.0f;
                    if (known) continue;
                    gdl::rt::FogActor a;
                    for (int k = 0; k < 3; ++k) { a.pos[k] = n.pos[k]; a.vel[k] = (n.pos[k] - same->pos[k]) / dt * std::min(1.0f, 40.0f / speed); }
                    a.radius = 1.2f; a.strength = 0.8f;
                    out.actors[out.actor_count++] = a;
                }
            }
        }
        for (size_t i = 0; i < active_.size();) {
            const float age = (time - active_[i].born) / kBlastLife;
            if (age < 0.0f || age >= 4.0f) { active_[i] = active_.back(); active_.pop_back(); continue; }      // kept past its life: the cooldown
            if (age < 1.0f && out.blast_count < 8) {
                gdl::rt::FogBlast b = active_[i].b;
                b.age = age;
                out.blasts[out.blast_count++] = b;
            }
            ++i;
        }
        prev_.swap(now);
        last_time_ = time;
    }

private:
    static constexpr float kBlastLife = 0.5f;
    struct Seen { float pos[3]; float range, energy; bool centred; };
    struct Blast { gdl::rt::FogBlast b; float born = 0.0f; };
    static float dist2(const float a[3], const float b[3]) { const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2]; return x * x + y * y + z * z; }
    std::vector<Seen> prev_, scratch_;
    std::vector<Blast> active_;
    float last_time_ = -1.0f;
};

} // namespace gdl::scene_render
