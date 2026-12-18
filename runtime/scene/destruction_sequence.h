#pragma once
// Next-generation destruction (docs/NEXTGEN_GORE.md sections 7 and 10): the confirmed death of one enemy
// (DeathContext) and its deterministic, game-time scheduled stages (DeathSequence / DeathSequencer).
//
// Header-only and free of scene_gore.h so that scene_gore.h can hold a DeathSequencer inside GoreTracker.
// Everything here is bounded, preallocated storage; nothing is written to guest memory and nothing depends on
// the host clock, so a replay produces the same sequences on every machine and at every frame rate.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace gdl::scene {

enum class DeathStyle : uint8_t;     // scene_gore.h
enum class GoreMaterial : uint8_t;   // scene_gore.h

// What killed the enemy, from verified game-state evidence only (section 5). Melee is the existing BlowSource
// melee category: the port has no verified per-weapon evidence, so slashing and crushing are never produced
// (they stay listed for a future verified weapon read). Explosive is the bomber's own detonation (AI 0x12).
enum class AttackClass : uint8_t {
    kUnknown,      // nearest player only or no attacker found: category, direction and strength fall back
    kMelee,        // a player in melee reach (BlowSource::kMelee)
    kSlash,        // reserved: needs verified weapon evidence
    kCrush,        // reserved: needs verified weapon evidence
    kProjectile,   // a tracked attack projectile whose path crossed the body (BlowSource::kProjectile)
    kExplosive,    // kamikaze barrel detonation
    kFire,         // elemental flash base 1
    kLightning,    // elemental flash base 2
    kIce,          // elemental flash base 3
    kAcid,         // elemental flash base 4
    kMagic,        // reserved: needs verified spell evidence
};

// Stages of one death on game time (section 7). Boss finales stretch the later stages (finale up to ~3 s).
enum class DeathStage : uint8_t {
    kHit,          // 0-40 ms: hit response, initial flash, directional emission
    kSeparation,   // 40-100 ms: primary body separation
    kRupture,      // 100-250 ms: secondary rupture and fragment trails
    kImpacts,      // 250-600 ms: heavy impacts, bouncing debris, secondary splashes
    kSettle,       // 600-1500 ms: settling remains, dripping, expanding pools
    kAftermath,    // 1.5 s onward: persistent aftermath and ageing
    kCount,
};
inline constexpr std::array<float, 6> kDeathStageStart = {0.0f, 0.040f, 0.100f, 0.250f, 0.600f, 1.500f};

// Confirmed enemy identity, attack, pose summary and intensity of one death.
struct DeathContext {
    uint64_t id = 0;               // stable event identity (death_event_id)
    uint32_t kind = 0, slot = 0, node = 0;
    AttackClass attack = AttackClass::kUnknown;
    float attack_confidence = 0.0f;
    uint8_t element = 0;           // 0 none, 1 fire, 2 lightning, 3 ice, 4 acid
    bool boss = false;             // a boss finale (terminal disappearance), never a creature
    bool overkill = false;
    float intensity = 0.0f;        // 0..1 visual overkill intensity (overkill_intensity)
    float born = 0.0f;             // game time of the hit
    float center[3] = {};          // body centre
    float floor_y = 0.0f, height = 2.0f;
    float dir[2] = {};             // unit horizontal blow direction (0, 0 = none)
    DeathStyle style{};
    float energy = 1.0f;
    uint32_t seed = 1;
    uint16_t pool_group = 0;      // stable before later deaths join a chain
    uint16_t chain_group = 0;      // deaths grouped within kChainWindow (0 = alone)
    uint8_t chain_index = 0;       // order inside the group (0 = leader)
    uint8_t chain_size = 1;
    float wave_delay = 0.0f;  // cosmetic travel time from the first kill
    float separation = 0.04f;
};

// The strongest visible death wins. Sampling at game time makes pauses and
// interpolated frames stable, without adding camera displacement to the simulation.
inline std::array<float, 2> death_kick(const DeathContext& c, float now, float horizontal) {
    const float t = (now - c.born - c.wave_delay) / (c.boss ? 0.22f : 0.145f);
    if (t <= 0 || t >= 1 || c.chain_index || (!c.boss && !c.overkill && c.chain_size < 3)) return {};
    const float impulse = std::sin(t * 6.2831853f) * (1 - t) * (1 - t) * (c.boss ? 2.8f : 1.45f);
    return {-impulse * std::clamp(horizontal, -1.0f, 1.0f), impulse * 0.62f};
}

// A travelling pressure front briefly lifts settled remains. Return exactly to
// the probed landing point so pieces cannot drift through scenery or off a ledge.
inline float debris_heave(float age, float distance, float radius) {
    if (distance >= radius) return 0;
    const float t = (age - 0.028f * distance) / 0.24f;
    if (t <= 0 || t >= 1) return 0;
    return 4 * t * (1 - t) * (1 - distance / radius);
}

// Gather once per frame, never scan the entire death list per fragment.
struct DebrisWaves {
    const DeathContext* active[4]{};
    unsigned count = 0;
    void consider(const DeathContext& d, float now) {
        const float age = now - d.born - d.wave_delay;
        if (count == 4 || age <= 0 || age > 0.55f || d.chain_index ||
            !(d.boss || d.attack == AttackClass::kExplosive || (d.overkill && d.element == 1))) return;
        active[count++] = &d;
    }
    float lift(float now, float x, float floor, float z, float settled) const {
        float amount = 0;
        for (unsigned k = 0; k < count; ++k) {
            const auto& d = *active[k];
            if (settled > d.born || std::fabs(floor - d.floor_y) > 1.6f) continue;
            const float dx = x - d.center[0], dz = z - d.center[2];
            const float r = d.boss ? 8.0f : 5.0f;
            if (dx * dx + dz * dz >= r * r) continue;
            amount = std::max(amount, debris_heave(now - d.born - d.wave_delay, std::sqrt(dx * dx + dz * dz), r));
        }
        return amount;
    }
};

// One scheduled death. `fired` holds one bit per DeathStage that has run.
struct DeathSequence {
    DeathContext ctx;
    float stretch = 1.0f;          // later stages scale by this (bosses: finale / 1.5 s)
    uint8_t fired = 0;
    // Signature beats: game times of the secondary rupture and the delayed aftershocks (troll's late rupture,
    // plague's chain of bursts, a boss's successive collapses), each run once like a stage. Kept sorted.
    std::array<float, 8> beats{};
    uint8_t beat_count = 0, beats_fired = 0;
    void add_beat(float t) {
        if (beat_count >= beats.size() || !std::isfinite(t)) return;
        unsigned i = beat_count++;
        while (i > 0 && beats[i - 1] > t) { beats[i] = beats[i - 1]; --i; }
        beats[i] = t;
    }
    float stage_time(DeathStage s) const {
        if (s == DeathStage::kSeparation) return ctx.born + ctx.wave_delay + ctx.separation;
        const float t = kDeathStageStart[static_cast<unsigned>(s)];
        return ctx.born + (s == DeathStage::kHit ? 0.0f : ctx.wave_delay) + (t <= kDeathStageStart[2] ? t : kDeathStageStart[2] + (t - kDeathStageStart[2]) * stretch);
    }
    float end_time() const {
        const float last = beat_count ? beats[beat_count - 1u] : ctx.born;
        return std::max(stage_time(DeathStage::kAftermath), last);
    }
};

inline constexpr float kChainWindow = 0.150f;  // section 7: deaths grouped within 150 ms
inline constexpr unsigned kMaxDeathSequences = 64;
inline constexpr unsigned kDeathIdHistory = 256;

// Stable identity of one death: level epoch, the creature slot (bosses: 0x100 + critter slot) and the life of
// that slot (a counter bumped whenever a new creature occupies it). Interpolated frames, slot reuse and a death
// seen again on a later capture (retired record, late death animation) all map to the same id.
inline uint64_t death_event_id(uint64_t epoch, uint32_t slot, uint32_t life) {
    uint64_t x = (epoch << 40) ^ (uint64_t(slot & 0xFFFFu) << 24) ^ uint64_t(life & 0xFFFFFFu);
    x ^= x >> 33; x *= 0xFF51AFD7ED558CCDull; x ^= x >> 33; x *= 0xC4CEB9FE1A85EC53ull; x ^= x >> 33;
    return x ? x : 1ull;
}

// Bounded scheduler: up to kMaxDeathSequences live deaths, plus a ring of recent ids that rejects duplicates.
// When full, the oldest sequence is retired first (its remains are already spawned; only its pending cues go).
class DeathSequencer {
public:
    void clear() { count_ = 0; ids_ = {}; id_head_ = 0; next_group_ = 0; }

    bool seen(uint64_t id) const {
        for (uint64_t v : ids_) if (v == id) return true;
        return false;
    }

    // Groups the death with confirmed nearby deaths of the last kChainWindow seconds (cosmetic only), then
    // schedules it. Returns the stored sequence, or nullptr for a duplicate id.
    DeathSequence* begin(DeathContext ctx, float stretch, float chain_radius) {
        if (!ctx.id || seen(ctx.id)) return nullptr;
        ids_[id_head_] = ctx.id;
        id_head_ = (id_head_ + 1u) % kDeathIdHistory;
        ctx.pool_group = static_cast<uint16_t>(1u + ((ctx.id ^ (ctx.id >> 32)) % 65535u));
        DeathSequence* leader = nullptr;
        unsigned members = 0;
        if (!ctx.boss) {
            for (unsigned i = 0; i < count_; ++i) {
                DeathSequence& s = seq_[i];
                if (s.ctx.boss || !(ctx.born - s.ctx.born >= 0.0f && ctx.born - s.ctx.born <= kChainWindow)) continue;
                const float dx = s.ctx.center[0] - ctx.center[0], dz = s.ctx.center[2] - ctx.center[2];
                if (!(dx * dx + dz * dz <= chain_radius * chain_radius)) continue;
                if (!leader || s.ctx.chain_index == 0) leader = &s;
            }
        }
        if (leader) {
            // Only the group actually joined is counted: a neighbour of another group (or one left alone) is not a
            // member, and a member outside this death's radius still is.
            if (!leader->ctx.chain_group)
                leader->ctx.chain_group = static_cast<uint16_t>(++next_group_ ? next_group_ : ++next_group_);
            for (unsigned i = 0; i < count_; ++i)
                if (seq_[i].ctx.chain_group == leader->ctx.chain_group) ++members;
            ctx.chain_group = leader->ctx.chain_group;
            ctx.pool_group = leader->ctx.pool_group;
            const float radius = std::hypot(ctx.center[0] - leader->ctx.center[0], ctx.center[2] - leader->ctx.center[2]);
            ctx.wave_delay = std::clamp(radius * 0.022f - (ctx.born - leader->ctx.born), 0.0f, 0.14f);
            ctx.chain_index = static_cast<uint8_t>(std::min(members, 255u));
            const uint8_t size = static_cast<uint8_t>(std::min(members + 1u, 255u));
            for (unsigned i = 0; i < count_; ++i)
                if (seq_[i].ctx.chain_group == ctx.chain_group) seq_[i].ctx.chain_size = size;
            ctx.chain_size = size;
        }
        if (count_ == seq_.size()) {                 // retire the oldest
            for (unsigned i = 1; i < count_; ++i) seq_[i - 1] = seq_[i];
            --count_;
        }
        DeathSequence& out = seq_[count_++];
        out = DeathSequence{};
        out.ctx = ctx;
        out.stretch = std::isfinite(stretch) && stretch >= 1.0f ? (stretch > 2.0f ? 2.0f : stretch) : 1.0f;
        return &out;
    }

    // Runs every stage and beat whose game time has been reached (each once, in order), then retires finished
    // sequences. `run(sequence, stage)` / `beat(sequence, index)` are called with the sequence still stored.
    template <class Run, class Beat>
    void advance(float now, Run&& run, Beat&& beat) {
        for (unsigned i = 0; i < count_; ++i) {
            DeathSequence& s = seq_[i];
            for (unsigned st = 0; st < static_cast<unsigned>(DeathStage::kCount); ++st) {
                if (s.fired & (1u << st)) continue;
                if (!(now >= s.stage_time(static_cast<DeathStage>(st)))) break;
                s.fired |= static_cast<uint8_t>(1u << st);
                run(s, static_cast<DeathStage>(st));
            }
            while (s.beats_fired < s.beat_count && now >= s.beats[s.beats_fired]) beat(s, s.beats_fired++);
        }
        unsigned w = 0;
        for (unsigned i = 0; i < count_; ++i) {
            const DeathSequence& s = seq_[i];
            const bool done = (s.fired & (1u << static_cast<unsigned>(DeathStage::kAftermath))) && s.beats_fired >= s.beat_count;
            if (!done) seq_[w++] = s;
        }
        count_ = w;
    }
    DeathSequence* find(uint64_t id) {
        for (unsigned i = 0; i < count_; ++i) if (seq_[i].ctx.id == id) return &seq_[i];
        return nullptr;
    }

    unsigned active() const { return count_; }
    const DeathSequence& operator[](unsigned i) const { return seq_[i]; }

private:
    std::array<DeathSequence, kMaxDeathSequences> seq_{};
    unsigned count_ = 0;
    std::array<uint64_t, kDeathIdHistory> ids_{};
    unsigned id_head_ = 0;
    uint16_t next_group_ = 0;
};

} // namespace gdl::scene
