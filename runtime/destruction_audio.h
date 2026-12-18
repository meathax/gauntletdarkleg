#pragma once
// Layered, material-specific destruction audio for Blood & Guts death sequences (docs/NEXTGEN_GORE.md section 8).
//
// gore-core calls destruction_cue() from death-sequence stages. Each call queues 1..3 layers on the HD sound engine's
// host cue path (combat_audio.h push_gore_cue queue -> sound_engine_poll -> SoundEngine), so playback uses the
// engine's existing spatialisation (equal-power pan, head shadow, air absorption, distance roll-off), the HD sound
// volume controls and the 48 kHz host stream. Nothing here reads or writes guest RAM, the simulation or its timing:
// a cue only appends to a bounded host-side queue. With HD sound off (Settings > Audio > HD sound = Original) the
// call is a no-op, exactly like the existing gore cues; the arcade's own audio is never muted, replaced or delayed.
//
// Determinism: the layers chosen, their order, pitch, gain, stagger and the clip each layer picks from its pool are
// a pure function of (material, stage, intensity, seed). The same death replays the same sound.
// Voice limit: at most kDestructionVoiceLimit destruction layers sound at once (estimated from each layer's length,
// on the caller's game clock); primary layers may use the whole budget, secondary layers only kDestructionSoftLimit.
//
// Header only, like combat_audio.h, so every target that compiles scene_gore.cpp links without build changes. The API
// above the implementation section needs only <cstdint>. Thread safe (one internal mutex); cheap enough per stage.
// GDL_DESTRUCTION_AUDIO_LOG=1 prints one line per cue to stderr (verification).
#include <cstdint>

namespace gdl {

// The death-sequence stage that makes the sound.
enum class DestructionStage : uint8_t {
    kImpact,          // the killing blow lands
    kSeparation,      // a body part / fragment tears free
    kSplash,          // liquid release (blood, ichor, acid, meltwater)
    kBoneFracture,    // bones crack / snap
    kArmourHit,       // armour plate struck or sheared (metal)
    kStoneBreak,      // stone / golem body breaks apart
    kTimberBreak,     // wood splinters (wooden creatures, shields)
    kMagicDischarge,  // spectral / magical energy released
    kHeavyLanding,    // a large fragment or body hits the ground
    kCount
};

inline constexpr unsigned kDestructionVoiceLimit = 12;  // destruction layers sounding at once (all priorities)
inline constexpr unsigned kDestructionSoftLimit = 8;    // secondary layers only start below this

struct DestructionAudioStats {
    uint64_t cues = 0;            // destruction_cue() calls accepted (HD gore audio active, valid arguments)
    uint64_t layers_queued = 0;   // layers handed to the sound engine queue
    uint64_t layers_dropped = 0;  // layers refused by the voice limit (or a full queue)
    uint64_t inactive = 0;        // calls ignored because HD gore audio is off or arguments were invalid
    unsigned active = 0;          // layers estimated to be sounding at the last call
    unsigned peak_active = 0;     // highest `active` since the last reset
};

// material: gdl::scene::GoreMaterial as an integer (flesh 0, ichor 1, bone 2, wood 3, stone 4, ice 5, ectoplasm 6,
//           acid 7, charred 8, glow 9); unknown values are treated as flesh.
// pos:      world position (game units, same space as the gore remains); nullptr = the origin.
// intensity 0..1 (clamped): louder, heavier (lower pitched) and more layers as it rises.
// seed:     deterministic variation (e.g. the death's stable event id mixed with the stage index).
// game_time: the caller's game clock in seconds (frame.game_time); a jump back of > 0.5 s resets the voice window.
// Returns the number of layers queued (0 when inactive or limited).
inline unsigned destruction_cue(unsigned material, DestructionStage stage, const float pos[3], float intensity, uint32_t seed,
                                float game_time);

inline void destruction_audio_reset();  // scene / level change: forget the voices in flight and the stats
inline DestructionAudioStats destruction_audio_stats();

}  // namespace gdl

// ---------------------------------------------------------------------------------------------------------------------
// Implementation
// ---------------------------------------------------------------------------------------------------------------------
#include "combat_audio.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

namespace gdl {
namespace destruction_audio_detail {

// Material families that share a sound character.
enum Family : uint8_t { kFlesh, kSlime, kBone, kWood, kStone, kIce, kSpirit, kFamilies };
inline Family family_of(unsigned material) {
    // GoreMaterial order: flesh, ichor, bone, wood, stone, ice, ectoplasm, acid, charred, glow
    static constexpr Family k[10] = {kFlesh, kSlime, kBone, kWood, kStone, kIce, kSpirit, kSlime, kStone, kSpirit};
    return material < 10 ? k[material] : kFlesh;
}

// One layer of a recipe. Every name is a rule key of the HD sound map (tools/audio/maps/sound_design.map); only keys
// that already exist there are used, so no new audio files are needed. min_i / max_i gate the layer by intensity.
struct Layer {
    const char *bank, *name;
    float db, pitch, delay, min_i, max_i, length;
};
inline constexpr float kAny = 2.f;
#define GDL_L(bank, name, db, pitch, delay, min_i, max_i, len) Layer{bank, name, db, pitch, delay, min_i, max_i, len}
inline constexpr const char *kG = "GORE";
inline constexpr const char *kC = "COMMON";

// Up to three candidate layers per stage and family; the first one that passes the intensity gate is the primary.
using Recipe = std::array<Layer, 3>;
inline constexpr Layer kNone{nullptr, nullptr, 0, 1, 0, 0, 0, 0};

inline Recipe recipe(DestructionStage stage, Family f) {
    switch (stage) {
    case DestructionStage::kImpact:
        switch (f) {
        case kFlesh: return {GDL_L(kG, "BLOOD_SPRAY_HIT", 1, 1.f, 0, 0, kAny, .45f), GDL_L(kG, "GIB_FLESH_LAND", -4, .92f, .02f, .4f, kAny, .5f), kNone};
        case kSlime: return {GDL_L(kG, "GIB_SLIME_SPLAT", 1, 1.f, 0, 0, kAny, .5f), GDL_L(kG, "BLOOD_SPRAY_HIT", -5, .85f, .02f, .5f, kAny, .45f), kNone};
        case kBone:  return {GDL_L(kG, "GIB_BONE_SNAP", 1, 1.05f, 0, 0, kAny, .45f), GDL_L(kG, "GIB_STONE_CRUMBLE", -8, 1.35f, .015f, .5f, kAny, .5f), kNone};
        case kWood:  return {GDL_L(kG, "GIB_WOOD_CLACK", 1, 1.f, 0, 0, kAny, .45f), GDL_L(kC, "S_WEAPONHITWOOD", -5, 1.f, .01f, .45f, kAny, .6f), kNone};
        case kStone: return {GDL_L(kG, "GIB_STONE_CRUMBLE", 1, 1.f, 0, 0, kAny, .6f), GDL_L(kC, "S_WEAPONHITSTON", -5, .95f, 0, .45f, kAny, .6f), kNone};
        case kIce:   return {GDL_L(kG, "GIB_ICE_SHATTER", 1, 1.05f, 0, 0, kAny, .7f), kNone, kNone};
        default:     return {GDL_L(kG, "GIB_ECTO_WISP", 0, 1.f, 0, 0, kAny, .8f), kNone, kNone};
        }
    case DestructionStage::kSeparation:
        switch (f) {
        case kFlesh: return {GDL_L(kG, "BLOOD_SPRAY_HIT", 0, .9f, 0, 0, kAny, .45f), GDL_L(kG, "GIB_FLESH_LAND", -4, .85f, .035f, .35f, kAny, .5f), kNone};
        case kSlime: return {GDL_L(kG, "GIB_SLIME_SPLAT", 0, .9f, 0, 0, kAny, .5f), kNone, kNone};
        case kBone:  return {GDL_L(kG, "GIB_BONE_SNAP", 0, 1.1f, 0, 0, kAny, .45f), kNone, kNone};
        case kWood:  return {GDL_L(kG, "GIB_WOOD_CLACK", 0, .92f, 0, 0, kAny, .45f), kNone, kNone};
        case kStone: return {GDL_L(kG, "GIB_STONE_CRUMBLE", 0, .9f, 0, 0, kAny, .6f), kNone, kNone};
        case kIce:   return {GDL_L(kG, "GIB_ICE_SHATTER", 0, 1.1f, 0, 0, kAny, .7f), kNone, kNone};
        default:     return {GDL_L(kG, "GIB_ECTO_WISP", -2, .9f, 0, 0, kAny, .8f), kNone, kNone};
        }
    case DestructionStage::kSplash:
        switch (f) {
        case kFlesh: return {GDL_L(kG, "BLOOD_BURST", 0, 1.f, 0, .4f, kAny, .75f), GDL_L(kG, "BLOOD_SPRAY_HIT", 0, .95f, 0, 0, .4f, .45f), kNone};
        case kSlime: return {GDL_L(kG, "GIB_SLIME_SPLAT", 1, .88f, 0, 0, kAny, .5f), GDL_L(kG, "BLOOD_SPRAY_HIT", -5, .8f, .025f, .45f, kAny, .45f), kNone};
        case kIce:   return {GDL_L(kG, "GIB_ICE_SHATTER", -2, 1.15f, 0, 0, kAny, .6f), kNone, kNone};
        case kSpirit:return {GDL_L(kG, "GIB_ECTO_WISP", -2, 1.1f, 0, 0, kAny, .8f), kNone, kNone};
        default:     return {GDL_L(kG, "GIB_STONE_CRUMBLE", -6, 1.15f, 0, 0, kAny, .5f), kNone, kNone};       // dry dust
        }
    case DestructionStage::kBoneFracture:
        return {GDL_L(kG, "GIB_BONE_SNAP", 2, 1.05f, 0, 0, kAny, .45f),
                GDL_L(kG, "GIB_STONE_CRUMBLE", -8, 1.4f, .012f, .5f, kAny, .5f),
                f == kFlesh ? GDL_L(kG, "BLOOD_SPRAY_HIT", -5, .85f, .018f, .55f, kAny, .45f) : kNone};
    case DestructionStage::kArmourHit:
        return {GDL_L(kG, "GIB_ARMOUR_CRUNCH", 1, 1.f, 0, 0, kAny, .7f), GDL_L(kC, "S_WEAPONHITMETA", -4, 1.05f, .015f, .5f, kAny, .6f), kNone};
    case DestructionStage::kStoneBreak:
        return {GDL_L(kG, "GIB_STONE_CRUMBLE", 0, .9f, 0, 0, kAny, .6f), GDL_L(kC, "S_WEAPONHITSTON", -4, .85f, .01f, .4f, kAny, .6f),
                GDL_L(kG, "GIB_STONE_CRUMBLE", -6, .75f, .09f, .75f, kAny, .6f)};
    case DestructionStage::kTimberBreak:
        return {GDL_L(kG, "GIB_WOOD_CLACK", 0, .95f, 0, 0, kAny, .4f), GDL_L(kC, "S_WEAPONHITWOOD", -4, .9f, .01f, .4f, kAny, .6f),
                GDL_L(kG, "GIB_WOOD_CLACK", -5, 1.1f, .06f, .6f, kAny, .4f)};
    case DestructionStage::kMagicDischarge:
        return {GDL_L(kG, "GIB_ECTO_WISP", 0, 1.f, 0, 0, kAny, .8f), GDL_L("CASTLE", "S_FFIELDZAPA", -9, 1.1f, 0, .55f, kAny, 1.f), kNone};
    case DestructionStage::kHeavyLanding:
    default: {
        static constexpr Layer land[kFamilies] = {
            GDL_L(kG, "GIB_FLESH_LAND", 0, .8f, 0, 0, kAny, .5f),   GDL_L(kG, "GIB_SLIME_SPLAT", 0, .8f, 0, 0, kAny, .5f),
            GDL_L(kG, "GIB_WOOD_CLACK", -2, 1.1f, 0, 0, kAny, .4f), GDL_L(kG, "GIB_WOOD_CLACK", 0, .8f, 0, 0, kAny, .4f),
            GDL_L(kG, "GIB_STONE_CRUMBLE", 0, .75f, 0, 0, kAny, .6f), GDL_L(kG, "GIB_ICE_SHATTER", 0, .9f, 0, 0, kAny, .7f),
            GDL_L(kG, "GIB_ECTO_WISP", -3, .8f, 0, 0, kAny, .8f)};
        return {land[f], GDL_L(kC, "S_WEAPONHITSTON", -8, .7f, 0, .6f, kAny, .6f), kNone};
    }
    }
}
#undef GDL_L

// Optional dedicated design per stage and material: "GORE/DESTR_<STAGE>_<MATERIAL>" (e.g. DESTR_BONE_FRACTURE_BONE). When
// a sound map defines it, the primary layer plays it; otherwise the primary falls back to the recipe above.
inline const char *dedicated_key(DestructionStage stage, unsigned material) {
    static const auto table = [] {
        static constexpr const char *st[9] = {"IMPACT", "SEPARATION", "SPLASH", "BONE_FRACTURE", "ARMOUR_HIT",
                                              "STONE_BREAK", "TIMBER_BREAK", "MAGIC_DISCHARGE", "HEAVY_LANDING"};
        static constexpr const char *mt[10] = {"FLESH", "ICHOR", "BONE", "WOOD", "STONE", "ICE", "ECTOPLASM", "ACID", "CHARRED", "GLOW"};
        std::array<std::string, 90> t;
        for (unsigned s = 0; s < 9; ++s)
            for (unsigned m = 0; m < 10; ++m) t[s * 10 + m] = std::string("DESTR_") + st[s] + "_" + mt[m];
        return t;
    }();
    return table[static_cast<unsigned>(stage) * 10u + (material < 10u ? material : 0u)].c_str();  // unknown = flesh
}

inline uint32_t mix(uint32_t h) {  // lowbias32
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return h;
}
inline float unit(uint32_t h) { return float(mix(h) >> 8) / 16777216.f; }  // 0..1

struct State {
    std::mutex m;
    std::array<float, kDestructionVoiceLimit> ends{};  // game time each sounding layer ends (0 = free)
    float last_time = -1.f;
    DestructionAudioStats st;
    int log = -1;
};
inline State &state() { static State s; return s; }

}  // namespace destruction_audio_detail

inline unsigned destruction_cue(unsigned material, DestructionStage stage, const float pos[3], float intensity, uint32_t seed,
                                float game_time) {
    using namespace destruction_audio_detail;
    auto &S = state();
    std::lock_guard<std::mutex> lock(S.m);
    if (S.log < 0) { const char *e = std::getenv("GDL_DESTRUCTION_AUDIO_LOG"); S.log = e && *e && *e != '0'; }
    if (!hd_gore_audio_active.load(std::memory_order_relaxed) || stage >= DestructionStage::kCount || !std::isfinite(game_time) ||
        (pos && !(std::isfinite(pos[0]) && std::isfinite(pos[1]) && std::isfinite(pos[2])))) {
        ++S.st.inactive;
        return 0;
    }
    intensity = std::isfinite(intensity) ? std::clamp(intensity, 0.f, 1.f) : 0.f;
    // A rewind (replay, level reload) or a long gap: the window restarts.
    if (S.last_time >= 0.f && game_time < S.last_time - .5f) S.ends.fill(0.f);
    S.last_time = game_time;
    ++S.st.cues;
    unsigned active = 0;
    for (float e : S.ends) active += e > game_time;

    const Family fam = family_of(material);
    const Recipe r = recipe(stage, fam);
    const uint32_t base = mix(seed * 0x9E3779B1u ^ (static_cast<uint32_t>(stage) << 24) ^ (std::min(material, 15u) << 20));
    const float heavy = 1.04f - .08f * intensity;  // stronger blows sound heavier
    const float level = .55f + .45f * intensity;
    unsigned queued = 0, dropped = 0, index = 0;
    for (const Layer &l : r) {
        if (!l.name || intensity < l.min_i || intensity >= l.max_i) continue;
        const bool primary = index++ == 0;
        if (active >= (primary ? kDestructionVoiceLimit : kDestructionSoftLimit)) { ++dropped; continue; }
        const uint32_t h = mix(base + 0x632BE5ABu * index);
        PendingGoreCue c;
        if (primary) {
            c.name = dedicated_key(stage, material);
            c.fallback = l.name;
            c.fallback_bank = l.bank;
        } else {
            c.name = l.name;
            c.bank = l.bank;
        }
        if (pos) { c.pos[0] = pos[0]; c.pos[1] = pos[1]; c.pos[2] = pos[2]; }
        c.game_time = game_time;
        c.seed = h;
        c.pitch = l.pitch * heavy * (1.f + .06f * (2.f * unit(h ^ 0x51u) - 1.f));  // deterministic +-6%
        c.gain = std::pow(10.f, l.db / 20.f) * level;
        c.delay = l.delay + (primary ? 0.f : .008f * unit(h ^ 0xD3u));
        if (!push_gore_layer(c)) { ++dropped; continue; }
        // Claim the slot that ends first (a free one if any).
        auto slot = std::min_element(S.ends.begin(), S.ends.end());
        *slot = game_time + c.delay + l.length / std::max(c.pitch, .5f);
        ++active;
        ++queued;
    }
    S.st.layers_queued += queued;
    S.st.layers_dropped += dropped;
    S.st.active = active;
    S.st.peak_active = std::max(S.st.peak_active, active);
    if (S.log)
        std::fprintf(stderr, "destruction_cue t=%.3f material=%u stage=%u intensity=%.2f seed=%08x layers=%u dropped=%u active=%u\n",
                     game_time, material, static_cast<unsigned>(stage), intensity, seed, queued, dropped, active);
    return queued;
}

inline void destruction_audio_reset() {
    auto &S = destruction_audio_detail::state();
    std::lock_guard<std::mutex> lock(S.m);
    S.ends.fill(0.f);
    S.last_time = -1.f;
    S.st = {};
}

inline DestructionAudioStats destruction_audio_stats() {
    auto &S = destruction_audio_detail::state();
    std::lock_guard<std::mutex> lock(S.m);
    return S.st;
}

}  // namespace gdl
