#pragma once
// Living fog (GDL_SCENE_LIVING_FOG, docs/NEXTGEN_OPTIONS_fog.md): what a frame feeds the fog besides its light.
//   fog_gather_actors()  things that move near the ground push a wake through the ground layer (the flow field of rt_fog.hlsl)
//   fog_gather_blasts()  spell impacts, rings, weapon pulses, hits, spawns and elemental deaths blow it outwards
//   FogSourceList        local sources by texture name: fires, lava, water and swamp pools, graves, grates and vents
//   fog_wind_travel()    how far the wind of scene_wind.h has carried the air (the gusts integrated, so the drift never jumps)
// Plain data in, gdl::rt::FogParams out; nothing here touches the GPU or guest memory.

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "gpu/rt/rt_volume.h"
#include "scene_capture.h"
#include "scene_wind.h"

namespace gdl::scene_render {

enum class FogSourceKind : uint8_t { None = 0, Fire, Lava, Water, Grave, Vent, Burst, Swamp,   // Swamp (fog layer pass): murky pools and bogs breathe a thick green mist   // Burst (smoke pass): an explosion or burning impact: a puff of smoke, no source
    // fog sources pass (agent fog-sources, 2026-12-04): the game's smoke cards as lit plumes (grey, black, green); flame traps and
    // fire walls (heat haze while they burn, a burst of soot each time they fire); acid and poison (a low green cloud where they
    // splash or land: AcidShot = a flying spit, its cloud where it ends); blue fire (a cold puff; ColdShot = the flying blue
    // fireball, its puff where it ends); water splashes (mist on the ground); a boss's fire and rings (a short haze, never a source)
    Smoke, SmokeBlack, SmokeGreen, Trap, Acid, AcidShot, Cold, ColdShot, Splash, BossFire,
    // fog events pass (agent fog-events, 2026-12-04): a magic potion's screen blast (one shockwave that blows the fog away, rolling
    // back in over a few seconds), lightning (a brief flash scattered through the air; MagicFlash: the potion's own light card),
    // an enemy's death effect (a small puff), a warp / transporter pad (a slow glowing swirl round it, a place); Spawn and Dust are
    // made by FogSmoke itself (a hero landing: a ring of dust; running feet in sand, mud and snow)
    Nuke, Lightning, MagicFlash, Death, Warp, Spawn, Dust, Ice,
    BigBurst, AcidBurst, BlastRing, AcidRing,
    DeathShroud, DeathTrail, BloodMist,
    MagicShield, MagicFire, MagicFireRing, MagicElec, MagicElecRing, MagicLight, MagicLightRing, MagicAcid, MagicAcidRing,
    TurboFlame, TurboFrost, TurboArcane, TurboVenom, TurboComic, TurboRing, TurboAura };
static_assert(static_cast<unsigned>(FogSourceKind::TurboAura) < 64u, "FogSmoke counts kinds in arrays of 64");

// fog sources pass: GDL_SCENE_FOG_SOURCES=hex switches its effects (default 7f; 0 = the smoke pass's sources only, for A/B):
// 1 smoke cards, 2 flame traps and fire walls, 4 acid and poison, 8 blue fire, 16 water splashes, 32 generators' smoke,
// 64 boss fire, 128 the sky decks' chimney and engine smoke drawn by the fog instead of gpu_fx's particle plumes (off by default:
// the particle plume also runs without living fog, is lit and simulated, and a chimney that loses its fog slot to a nearer source
// would switch between the two from frame to frame; see docs/NEXTGEN_OPTIONS_fog.md section 14)
inline unsigned fog_effects() {
    static const unsigned mask = [] { const char* e = std::getenv("GDL_SCENE_FOG_SOURCES"); return (e && *e) ? static_cast<unsigned>(std::strtoul(e, nullptr, 16)) : 0x7Fu; }();
    return mask;
}
// fog events pass: GDL_SCENE_FOG_EVENTS=hex switches its effects (default 2f; 0 = none, for A/B): 1 magic potion blast, 2 lightning
// flash, 4 death puffs, 8 hero landing ring, 32 footstep dust / snow (bit 16 warp pad swirl removed)
inline unsigned fog_events() {
    static const unsigned mask = [] { const char* e = std::getenv("GDL_SCENE_FOG_EVENTS"); return (e && *e) ? static_cast<unsigned>(std::strtoul(e, nullptr, 16)) : 0x2Fu; }();
    return mask;
}
inline int fog_events_log() {
    static const int level = [] { const char* e = std::getenv("GDL_SCENE_FOG_EVENTS_LOG"); return (e && *e) ? std::atoi(e) : 0; }();
    return level;
}
inline bool fog_card_kind(FogSourceKind k) { return k == FogSourceKind::Smoke || k == FogSourceKind::SmokeBlack || k == FogSourceKind::SmokeGreen; }
// a puff, not a place (FogSmoke): explosions, acid, blue fire, splashes, boss fire (a flame trap is both)
inline bool fog_event_kind(FogSourceKind k) {
    switch (k) {
    case FogSourceKind::Burst: case FogSourceKind::BigBurst: case FogSourceKind::AcidBurst:
    case FogSourceKind::BlastRing: case FogSourceKind::AcidRing:
    case FogSourceKind::Trap: case FogSourceKind::Acid: case FogSourceKind::AcidShot: case FogSourceKind::Cold:
    case FogSourceKind::ColdShot: case FogSourceKind::Splash: case FogSourceKind::BossFire:
    case FogSourceKind::Nuke: case FogSourceKind::Lightning: case FogSourceKind::MagicFlash: case FogSourceKind::Death: return true;
    default: return false;
    }
}
struct FogEvent { float pos[3] = {}; float radius = 1.0f; FogSourceKind kind = FogSourceKind::Burst; };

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
    // smoke pass: explosions and burning impacts (the classes of scene_gpu_fx.inl) leave a puff of smoke that drifts and fades
    {
        std::string_view b(n);
        while (!b.empty() && b.back() >= '0' && b.back() <= '9') b.remove_suffix(1);
        // fog sources pass (names as scene_gpu_fx.inl classes them; drawn in the recorded streams: FLAMEJET, DTH_ACID, POT_ACID(_FX),
        // ACID_STUN, GREEN_SPIT, SPITBALL_ACID, GAS_AMULET, FBALL_EXP_GRN / _ARC, SPLASH, BIGSPLASH, SUICIDE_RING)
        const unsigned fx = fog_effects();
        if ((fx & 1u) && b == "SMOKE") return FogSourceKind::Smoke;
        if ((fx & 1u) && b == "BLACKSMOKES") return FogSourceKind::SmokeBlack;
        if ((fx & 128u) && (b.starts_with("SKYBLACKSMOKE") || b == "BLACKSMOKENEW")) return FogSourceKind::SmokeBlack;
        if ((fx & 128u) && b.find("GREENSMOKE") != std::string_view::npos) return FogSourceKind::SmokeGreen;
        if ((fx & 2u) && (b.find("FLAMEJET") != std::string_view::npos || b == "FIRE_WALL")) return FogSourceKind::Trap;
        if ((fx & 4u) && (b == "POT_ACID" || b == "FBALL_EXP_GRN")) return FogSourceKind::AcidBurst;
        if ((fx & 4u) && (b == "DTH_ACID" || b == "ACID_STUN" || b == "POT_ACID_FX")) return FogSourceKind::Acid;
        if ((fx & 4u) && (b == "CHAR_SPITBALL_ACID" || b == "SPITBALL_ACID" || b == "GREEN_SPIT")) return FogSourceKind::AcidShot;
        if ((fx & 8u) && (b == "CFLAMEBLUEXP" || b == "FBALL_EXP_ARC")) return FogSourceKind::Cold;
        if ((fx & 8u) && b == "CFLAMEBLUEBIG") return FogSourceKind::ColdShot;
        if ((fx & 16u) && (b == "SPLASH" || b == "BIGSPLASH")) return FogSourceKind::Splash;
        if ((fx & 64u) && (b == "BOSSES_FIRE" || b == "WIZ_TA3_CIRC" || b == "SUICIDE_RING")) return FogSourceKind::BossFire;
        // fog events pass (drawn in the recorded streams, GDL_SCENE_FX_NAMES: POT_LIGHT_EFX is the magic potion's screen-wide blast,
        // object radius 42.6; MAGIC_FX_LIGHT its light card, 5.8; POT_LIGHT, LIGHT_AMULET, DTH_LIGHT, LIGHTNING_BOSS, CHAR_LIGHTNING_BOSS
        // bolts; DTH_BLOOD, DTH_PLASMA, DTH_ARMOR death effects; transporter pads TRANSBASE / PUR_TRAN no longer emit warp mist)
        const unsigned ev = fog_events();
        if ((ev & 1u) && b == "POT_LIGHT_EFX") return FogSourceKind::Nuke;
        if ((ev & 2u) && (b == "POT_ARC" || b == "POT_LIGHT" || b == "LIGHT_AMULET" || b == "DTH_LIGHT" || b == "LIGHTNING_BOSS" || b == "CHAR_LIGHTNING_BOSS")) return FogSourceKind::Lightning;
        if ((ev & 2u) && b == "MAGIC_FX_LIGHT") return FogSourceKind::MagicFlash;
        if ((ev & 4u) && (b == "DTH_BLOOD" || b == "DTH_PLASMA" || b == "DTH_ARMOR" || b == "DTH_YMAGIC")) return FogSourceKind::Death;
        // Note: EXPLBIG_ / EXPLDSML_ are HITDIEFFACE / HITCOLFFACE (normal barrel/crate/skeleton hit & death puffs), NOT explosions!
        // Note: GEN_DEST_FX (enemy spawner destruction) excluded — big spawner explosion removed.
        if (b.starts_with("EXPLOSION") || b == "POT_FIRE_EFX") return FogSourceKind::BigBurst;
        if (b.starts_with("EXPSMALL") || b.starts_with("FBALL_EXP") ||
            b == "CFLAMEXP" || b == "DTH_FIRE" || b == "FIRE_HIT" || b == "FIRE_POTION") return FogSourceKind::Burst;
        // plain flame cards and burning debris (battlefield fires, burning floor patches; the torch class of scene_gpu_fx.inl)
        if (b == "FIRE" || b == "FIREX" || b == "FIRECUT" || b == "FLAME" || b.starts_with("FIRE_PART")) return FogSourceKind::Fire;
    }
    // effects of spells, weapons, deaths and creatures carry the same words: they are lights, not places
    if (has({"FIRE_AXE", "AMFIRE", "FIRE_AMULET", "FIREBALL", "FBALL", "DEATH", "DTH_", "ATCK", "BOSS", "POTION", "POT_", "CHAR_", "MAGIC", "_HIT"})) return FogSourceKind::None;
    if (has({"LAVA", "MAGMA", "EMBER", "FORGE", "FURNACE", "SMELT", "BRIMSTONE"})) return FogSourceKind::Lava;
    if (has({"TORCH", "FIRE_BOWL", "FIREBOWL", "FIREWOOD", "FIREPIT", "BRAZIER", "CAMPFIRE", "LANTERN", "CHANDEL", "CANDEL", "SCONCE"}) || word({"CNDL", "CANDLE", "LAMP"})) return FogSourceKind::Fire;
    if (has({"CRYPT", "COFFIN", "CASKET", "SARCOPH", "CATACOMB", "MAUSOL", "OSSUAR"}) || word({"GRAVE", "TOMB", "SKULL", "BONE", "ALTAR"})) return FogSourceKind::Grave;
    if (has({"SEWER", "STEAM", "GEYSER", "CHIMNEY", "MOUNTFOG", "POISON_GAS", "CAULDRON"}) || word({"GRATE", "DRAIN", "VENT"})) return FogSourceKind::Vent;
    // fog layer pass: stagnant water (swamp, bog, marsh, slime, murky pools) is a swamp: a thick, low, green mist that spreads
    // (S1_SEA*: the green water of the forest's swamp, forest-d1)
    if (has({"MURKY", "SWAMP", "MARSH", "S1_SEA", "TOXIC", "CESS", "SEWAGE", "PLAGUE"}) || word({"BOG", "SLIME", "OOZE", "SLUDGE", "MIRE", "MUCK"})) return FogSourceKind::Swamp;
    if (has({"ICEWATER", "GLACIER", "FROST"}) || word({"ICEPOOL"})) return FogSourceKind::Ice;
    if (has({"WATER", "FOUNTAIN", "WATERFALL", "CASCADE"}) || word({"RIVER", "LAKE", "SEA", "MOAT"})) return FogSourceKind::Water;
    return FogSourceKind::None;
}

// Sources of a frame: merged by place, the ones nearest the camera's point of interest kept
class FogSourceList {
public:
    void add(FogSourceKind kind, const float pos[3], float radius) {
        if (kind == FogSourceKind::None || !(radius > 0.0f)) return;
        if (fog_event_kind(kind)) {                                          // smoke pass: not a place, a puff (FogSmoke)
            if (bursts_.size() < 64) bursts_.push_back({{pos[0], pos[1], pos[2]}, radius, kind});
            if (kind != FogSourceKind::Trap) return;
        }
        float ground = 0.0f, air = 0.0f, plume = 0.0f, plume_h = 0.0f;
        uint32_t style = gdl::rt::kSmokeSoot;
        const float at[3] = {pos[0], pos[1] - (fog_card_kind(kind) ? 0.35f * radius : kind == FogSourceKind::Warp ? 1.5f : kind == FogSourceKind::DeathShroud ? 0.45f : 0.0f), pos[2]};   // a smoke card's picture centre is mid-air: its foot (fog events pass: a warp pad's batch centre lies over its floor)
        pos = at;
        switch (kind) {
        case FogSourceKind::Fire:  ground = 0.22f; air = 0.85f; plume = 1.0f; plume_h = std::clamp(radius * 3.0f, 4.5f, 9.0f); break;   // warm haze round a flame, a wisp rising from it
        case FogSourceKind::Lava:  ground = 0.45f; air = 0.80f; plume = 0.70f; plume_h = std::clamp(radius * 1.6f, 6.0f, 12.5f); break; // glowing magma haze over lava, smoke rising off it
        case FogSourceKind::Water: ground = 0.95f; air = 0.25f; break;       // cool mist lies on pools, moats & waterfalls
        case FogSourceKind::Ice:   ground = 0.90f; air = 0.30f; break;       // crisp frosty mist over ice & glacial water
        case FogSourceKind::Swamp: ground = 1.55f; air = 0.50f; plume_h = -1.0f; break;   // thick eldritch swamp mist, tinted green (plume height < 0 marks it, rt_fog.hlsl)
        case FogSourceKind::Grave:                                           // spectral necro-mist seeps out of crypts, tombs & bone generators
            ground = 1.05f; air = 0.25f;
            if (fog_effects() & 32u) { plume = 0.85f; plume_h = std::clamp(radius * 2.5f, 4.5f, 8.0f); style = gdl::rt::kSmokeThin; }
            break;
        case FogSourceKind::Vent:  ground = 0.6f; air = 0.6f; break;         // steam: both
        // fog sources pass: the game's smoke cards become lit plumes rising from the card's foot
        case FogSourceKind::Smoke: case FogSourceKind::SmokeBlack: case FogSourceKind::SmokeGreen:
            air = 0.2f; plume = 1.5f; plume_h = std::clamp(radius * 2.4f, 5.0f, 14.0f);
            style = kind == FogSourceKind::Smoke ? gdl::rt::kSmokeCard : kind == FogSourceKind::SmokeBlack ? gdl::rt::kSmokeBlack : gdl::rt::kSmokeGreen;
            break;
        // fog sources pass: a flame trap or fire wall while it burns: a faint warm haze shimmering over it (its bursts: FogSmoke)
        case FogSourceKind::Trap:  air = 0.3f; plume = 0.8f; plume_h = std::clamp(radius * 0.8f, 2.5f, 5.0f); style = gdl::rt::kSmokeHeat; break;
        // fog events pass: a warp pad: mist gathers round it and turns slowly in a pale glowing ring (hollow: the pad stays clear)
        case FogSourceKind::Warp:  ground = 0.4f; plume = 1.0f; plume_h = std::clamp(radius * 2.0f, 3.5f, 5.0f); style = gdl::rt::kSmokeSwirl; radius *= 2.2f; break;
        // Enemy Death character: swirling pitch-black volumetric vortex around his cloak + chilling dark ground mist
        case FogSourceKind::DeathShroud: ground = 0.14f; plume = 0.41f; plume_h = std::clamp(radius * 2.8f, 4.8f, 7.4f); style = gdl::rt::kSmokeDeath; radius *= 1.25f; break;
        case FogSourceKind::MagicShield: ground = 0.35f; air = 0.45f; plume = 1.45f; plume_h = std::clamp(radius * 1.15f, 4.2f, 7.2f); style = gdl::rt::kSmokeMagicShield; radius *= 1.12f; break;
        case FogSourceKind::TurboAura:   ground = 0.26f; air = 0.34f; plume = 1.40f; plume_h = std::clamp(radius * 1.12f, 3.8f, 6.0f); style = gdl::rt::kSmokeTurboAura;   radius *= 1.04f; break;
        default: return;
        }
        for (Entry& e : entries_) {
            const float dx = e.s.pos[0] - pos[0], dy = e.s.pos[1] - pos[1], dz = e.s.pos[2] - pos[2];
            const float reach = 0.6f * std::max(e.s.radius, radius);
            // (fog sources pass: a flame trap's batches lie over each other: one place)
            if (e.kind != kind || dx * dx + (kind == FogSourceKind::Trap ? 0.0f : dy * dy) + dz * dz > reach * reach) continue;
            const float w = 1.0f / static_cast<float>(++e.count);            // running mean of the place, the widest radius
            for (int k = 0; k < 3; ++k) e.s.pos[k] += (pos[k] - e.s.pos[k]) * w;
            e.s.radius = std::max(e.s.radius, radius);
            return;
        }
        if (entries_.size() >= 256) return;
        Entry e;
        e.kind = kind;
        for (int k = 0; k < 3; ++k) e.s.pos[k] = pos[k];
        e.s.radius = radius; e.s.ground = ground; e.s.air = air; e.s.plume = plume; e.s.plume_height = plume_h; e.s.style = style;
        // fog colour pass: the hue the ground mist takes round the place
        e.s.tint = kind == FogSourceKind::Swamp ? gdl::rt::kTintSwamp : kind == FogSourceKind::Lava ? gdl::rt::kTintLava
                 : (kind == FogSourceKind::Grave || kind == FogSourceKind::DeathShroud) ? gdl::rt::kTintGrave : kind == FogSourceKind::Water ? gdl::rt::kTintWater
                 : kind == FogSourceKind::Fire ? gdl::rt::kTintFire : kind == FogSourceKind::Vent ? gdl::rt::kTintVent
                 : kind == FogSourceKind::Warp ? gdl::rt::kTintWarp : kind == FogSourceKind::Ice ? gdl::rt::kTintCold
                 : gdl::rt::kTintNone;
        entries_.push_back(e);
    }
    // Turbo+Magic elemental swirling volumetric shield collar around a caster (hollow vortex in the potion's colour)
    void add_magic_shield(const float pos[3], float radius, const float rgb[3], uint32_t tint, float intensity = 1.0f) {
        if (entries_.size() >= 256 || !(radius > 0.0f) || !(intensity > 0.02f)) return;
        Entry e;
        e.kind = FogSourceKind::MagicShield;
        e.s.pos[0] = pos[0]; e.s.pos[1] = pos[1] - 0.25f; e.s.pos[2] = pos[2];
        e.s.radius = std::clamp(radius * 0.92f, 2.2f, 6.2f);
        e.s.ground = 0.32f * intensity;
        e.s.air = 0.42f * intensity;
        e.s.plume = 1.55f * intensity;
        e.s.plume_height = std::clamp(radius * 1.05f, 4.0f, 7.0f);
        e.s.style = gdl::rt::kSmokeMagicShield;
        e.s.tint = tint;
        e.s.has_custom_rgb = true;
        for (int k = 0; k < 3; ++k) e.s.custom_rgb[k] = std::max(rgb[k], 0.04f);
        entries_.push_back(e);
    }
    // Compact swirling hollow volumetric collar around a hero (Rage 100 aura, Fire/Lightning Shields, Team Combo Setup)
    void add_turbo_aura(const float pos[3], float radius, const float rgb[3], uint32_t tint, float intensity = 1.0f) {
        if (entries_.size() >= 256 || !(radius > 0.0f) || !(intensity > 0.02f)) return;
        Entry e;
        e.kind = FogSourceKind::TurboAura;
        e.s.pos[0] = pos[0]; e.s.pos[1] = pos[1] - 0.20f; e.s.pos[2] = pos[2];
        e.s.radius = std::clamp(radius * 0.88f, 2.2f, 5.2f);
        e.s.ground = 0.26f * intensity;
        e.s.air = 0.34f * intensity;
        e.s.plume = 1.40f * intensity;
        e.s.plume_height = std::clamp(radius * 1.10f, 3.8f, 6.0f);
        e.s.style = gdl::rt::kSmokeTurboAura;
        e.s.tint = tint;
        e.s.has_custom_rgb = true;
        for (int k = 0; k < 3; ++k) e.s.custom_rgb[k] = std::max(rgb[k], 0.04f);
        entries_.push_back(e);
    }
    // smoke pass (transparent-effects audit, dream-j1): a character, an enemy or a pickup that stands still clears the ground
    // layer round it (a negative ground amount: the flow field rests thinner there), so mist pooled in a booth or a corner never
    // veils it; moving ones part it with their wake (fog_gather_actors)
    void add_clear(const float pos[3], float radius) {
        if (clears_.size() < 64) clears_.push_back({pos[0], pos[1], pos[2], radius});
    }
    // nearest first; strength scales the amounts; keep: slots left free at the end (smoke puffs). The hero clear zones nearest
    // the focus come first, so the puffs (FogSmoke) replace the farthest sources, never a clear zone
    void finish(const float focus[3], float strength, gdl::rt::FogParams& out, uint32_t keep = 0) {
        const auto c2 = [&](const std::array<float, 4>& c) { const float dx = c[0] - focus[0], dz = c[2] - focus[2]; return dx * dx + dz * dz; };
        std::sort(clears_.begin(), clears_.end(), [&](const auto& a, const auto& b) { return c2(a) < c2(b); });
        uint32_t nc = 0;
        for (const auto& c : clears_) {
            if (nc >= 4) break;
            gdl::rt::FogSource s;
            for (int k = 0; k < 3; ++k) s.pos[k] = c[k];
            s.radius = c[3]; s.ground = -0.26f;
            out.sources[nc++] = s;
        }
        const auto d2 = [&](const Entry& e) {
            if (e.kind == FogSourceKind::MagicShield) return -2.0f;   // Active Turbo+Magic shield vortex keeps top priority
            if (e.kind == FogSourceKind::TurboAura) return -1.5f;     // Active Rage 100 / Shield / Combo Setup collar keeps high priority
            if (e.kind == FogSourceKind::DeathShroud) return -1.0f;   // Death's swirling black shroud always keeps priority
            const float dx = e.s.pos[0] - focus[0], dz = e.s.pos[2] - focus[2];
            return dx * dx + dz * dz;
        };
        std::sort(entries_.begin(), entries_.end(), [&](const Entry& a, const Entry& b) { return d2(a) < d2(b); });
        out.source_count = nc;
        unsigned swamps = 0, graves = 0, traps = 0, warps = 0;
        for (const Entry& e : entries_) {
            if (out.source_count + keep >= 16) break;
            if (e.kind == FogSourceKind::Swamp && ++swamps > 6) continue;   // fog layer pass: the six swamp cells nearest the focus (fires keep their slots)
            gdl::rt::FogSource s = e.s;
            // fog sources pass: smoke rises from the three generators nearest the focus (a room holds many: more read as a smoky room)
            if (e.kind == FogSourceKind::Grave && s.plume > 0.0f && ++graves > 3) { s.plume = 0.0f; s.plume_height = 0.0f; s.style = 0; }
            if (e.kind == FogSourceKind::Trap && ++traps > 2) continue;      // ... and the haze over the two flame traps nearest it
            if (e.kind == FogSourceKind::Warp && ++warps > 2) continue;      // fog events pass: the swirl round the two warp pads nearest it
            s.ground *= strength; s.air *= strength; s.plume *= strength;
            out.sources[out.source_count++] = s;
        }
    }
    size_t size() const { return entries_.size(); }
    const std::vector<FogEvent>& bursts() const { return bursts_; }   // the puffs' events of this frame: explosions, acid, splashes, traps ...

private:
    std::vector<FogEvent> bursts_;
    std::vector<std::array<float, 4>> clears_;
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
        if ((o.obj_id >> 16) == 9u || o.in_alpha_subtree || o.tex_override) continue;
        if (!(o.radius >= 1.15f) || o.radius > 6.5f) continue;            // grounded bodies only (no pickups, projectiles or props)
        const auto it = before.find((static_cast<uint64_t>(o.generation) << 32) | o.node);
        if (it == before.end()) continue;
        const gdl::scene::SceneObject& b = prev->objects[it->second];
        const float d[3] = {o.world[9] - b.world[9], o.world[10] - b.world[10], o.world[11] - b.world[11]};
        const float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        const float dh = std::sqrt(d[0] * d[0] + d[2] * d[2]);
        if (!(dh > 1e-4f) || dist > 7.0f) continue;                       // still, bobbing in place, or a teleport
        const float speed = dh / dt;
        if (speed < 1.8f) continue;
        if (ground_known && (o.world[10] - o.radius * 0.65f > ground_y + 2.4f || o.world[10] + o.radius < ground_y - 3.0f)) continue;
        Cand c;
        const float v_cap = std::min(1.0f, 6.5f / speed);
        for (int k = 0; k < 3; ++k) { c.a.pos[k] = o.world[9 + k]; c.a.vel[k] = d[k] / dt * v_cap; }
        c.a.radius = std::clamp(o.radius * 0.50f, 0.80f, 1.95f);
        c.a.strength = 0.30f;
        c.score = std::min(speed, 16.0f) * std::min(o.radius, 3.5f);
        // heroes keep priority and part a gentle, soft path through the mist
        if (f.heroes_valid) {
            for (int p = 0; p < 4; ++p) {
                if (!f.heroes[p].present) continue;
                const float hx = o.world[9] - f.heroes[p].feet[0], hz = o.world[11] - f.heroes[p].feet[2];
                if (hx * hx + hz * hz < 6.25f) { c.a.strength = 0.48f; c.score *= 2.5f; break; }
            }
        }
        cands.push_back(c);
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
    for (const Cand& c : cands) {
        bool merged = false;
        for (uint32_t i = 0; i < out.actor_count && !merged; ++i) {       // the parts of one body count once
            const gdl::rt::FogActor& a = out.actors[i];
            const float dx = a.pos[0] - c.a.pos[0], dz = a.pos[2] - c.a.pos[2];
            const float reach = 1.25f * std::max(a.radius, c.a.radius);
            merged = dx * dx + dz * dz < reach * reach;
        }
        if (merged) continue;
        out.actors[out.actor_count++] = c.a;
        if (out.actor_count >= 8) break;
    }
}

// fog events pass: the heroes of the frame as fog_gather_blasts saw them (FogSmoke reads them: landings, running feet)
struct FogHeroFrame {
    double time = -1.0;
    bool present[4] = {};
    float feet[4][3] = {};
    float centre_y[4] = {};
};
inline FogHeroFrame& fog_hero_frame() { static thread_local FogHeroFrame h; return h; }

// Blasts: the combat cues and bursts the capture already tracks (scene_gore.h). time = seconds of game time.
inline void fog_gather_blasts(const gdl::scene::SceneFrame& f, float time, gdl::rt::FogParams& out) {
    {
        FogHeroFrame& hf = fog_hero_frame();
        hf.time = time;
        for (int p = 0; p < 4; ++p) {
            hf.present[p] = f.heroes_valid && f.heroes[p].present && std::isfinite(f.heroes[p].feet[1]);
            for (int k = 0; k < 3; ++k) hf.feet[p][k] = hf.present[p] ? f.heroes[p].feet[k] : 0.0f;
            hf.centre_y[p] = hf.present[p] ? f.heroes[p].centre[1] : 0.0f;
        }
        if (fog_events_log() >= 3) std::fprintf(stderr, "fog heroes: t %.2f valid %d present %d%d%d%d feet0 %.1f %.1f %.1f\n", time, f.heroes_valid ? 1 : 0, f.heroes[0].present, f.heroes[1].present, f.heroes[2].present, f.heroes[3].present, f.heroes[0].feet[0], f.heroes[0].feet[1], f.heroes[0].feet[2]);
    }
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
        if (cue.cue != gdl::scene::CombatCue::Ring || cue.scale < 1.35f) continue;   // major shockwaves only (never shots or routine hits)
        add(cue.position, 2.2f + cue.scale * 1.8f, 0.32f, cue.age / 1.35f);
    }
    for (const auto& b : f.gore.bursts) {
        if (b.kind != 7) continue;                                                   // heavy detonations only
        const float life = std::max(b.life, 1.5f);
        add(b.origin, 2.0f + b.radius * 1.1f, 0.40f, (time - b.born) / life);
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.score > b.score; });
    out.blast_count = 0;
    for (const Cand& c : cands) {
        out.blasts[out.blast_count++] = c.b;
        if (out.blast_count >= 4) break;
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
        flares_.clear();
        const float half_w = 0.40f * q.screen[0], half_h = 0.40f * q.screen[1];
        for (uint32_t i = 0; i < std::min<uint32_t>(q.light_count, 24); ++i) {
            const gdl::rt::DynamicLight& l = q.lights[i];
            if (l.direction_kind[3] > 0.5f || !(l.color_intensity[3] > 0.0f)) continue;
            const float* v = l.position_range;
            Seen s;
            for (int r = 0; r < 3; ++r) s.pos[r] = q.view_to_world[r * 4 + 0] * v[0] + q.view_to_world[r * 4 + 1] * v[1] + q.view_to_world[r * 4 + 2] * v[2] + q.view_to_world[r * 4 + 3];
            s.range = v[3]; s.energy = l.color_intensity[3];
            for (int k = 0; k < 3; ++k) s.rgb[k] = l.color_intensity[k];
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
                if (same && n.energy > 2.2f * same->energy && n.energy >= 2.2f) same = nullptr;     // a real explosion flared up there
                if (!same) {
                    if (!n.centred || n.energy < 2.2f) continue;
                    bool recent = false;                               // one blast per place and moment (a pulsing effect is not a volley)
                    for (const Blast& b : active_) recent = recent || dist2(b.b.pos, n.pos) < 36.0f;
                    if (recent || active_.size() >= 8) continue;
                    Blast b;
                    for (int k = 0; k < 3; ++k) b.b.pos[k] = n.pos[k];
                    b.b.radius = std::clamp(n.range * 0.25f, 2.0f, 5.5f);
                    b.b.strength = std::clamp(n.energy * 0.14f, 0.22f, 0.40f);
                    b.born = time;
                    active_.push_back(b);
                    // smoke pass: a fire-coloured flare (an explosion, a fireball's impact) leaves a puff of smoke (FogSmoke)
                    if (n.rgb[0] > 1.3f * n.rgb[2] && n.rgb[0] >= 0.9f * n.rgb[1] && flares_.size() < 8)
                        flares_.push_back({{n.pos[0], n.pos[1], n.pos[2]}, b.b.radius,
                                           n.energy >= 2.8f ? FogSourceKind::BigBurst : FogSourceKind::Burst});
                    // green acid flare (green barrel / acid explosion)
                    else if ((fog_effects() & 4u) && n.rgb[1] > 1.35f * n.rgb[0] && n.rgb[1] > 1.35f * n.rgb[2] && flares_.size() < 8)
                        flares_.push_back({{n.pos[0], n.pos[1], n.pos[2]}, b.b.radius, FogSourceKind::AcidBurst});
                    // fog sources pass: a deep blue flare (blue fire going off; not the white-blue of lightning) leaves a cold puff
                    else if ((fog_effects() & 8u) && n.rgb[2] > 1.45f * n.rgb[0] && n.rgb[2] > 1.15f * n.rgb[1] && flares_.size() < 8)
                        flares_.push_back({{n.pos[0], n.pos[1], n.pos[2]}, b.b.radius, FogSourceKind::Cold});
                }
            }
        }
        for (size_t i = 0; i < active_.size();) {
            const float age = (time - active_[i].born) / kBlastLife;
            if (age < 0.0f || age >= 2.5f) { active_[i] = active_.back(); active_.pop_back(); continue; }      // kept past its life: the cooldown
            if (age < 1.0f && out.blast_count < 4) {
                gdl::rt::FogBlast b = active_[i].b;
                b.age = age;
                out.blasts[out.blast_count++] = b;
            }
            ++i;
        }
        prev_.swap(now);
        last_time_ = time;
    }

    const std::vector<FogEvent>& flares() const { return flares_; }   // smoke pass: fire-coloured (and deep blue) flares born this frame

private:
    std::vector<FogEvent> flares_;
    static constexpr float kBlastLife = 1.6f;
    struct Seen { float pos[3]; float range, energy; float rgb[3]; bool centred; };
    struct Blast { gdl::rt::FogBlast b; float born = 0.0f; };
    static float dist2(const float a[3], const float b[3]) { const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2]; return x * x + y * y + z * z; }
    std::vector<Seen> prev_, scratch_;
    std::vector<Blast> active_;
    float last_time_ = -1.0f;
};

struct FogDeathInput {
    uint64_t key = 0;
    float pos[3] = {};
    float radius = 1.6f;
    float speed = 0.0f;
    float intensity = 1.0f;
    bool dying_onset = false;
};

struct FogMagicInput {
    uint64_t key = 0;
    uint8_t element = 0;      // 0 Fire, 1 Electric, 2 Light, 3 Acid
    uint8_t mode = 0;         // 0 Blast, 1 Shot, 2 Shield, 3 Cast
    bool onset = false;
    float pos[3] = {};
    float feet[3] = {};
    float radius = 6.0f;
    float area_radius = 22.0f;
    float age = 0.0f;
    float intensity = 1.0f;
    float lift = 1.0f;
};

// Active Turbo, Team Combo, Rage Aura, Elemental Breath, Hammer Chop, and Power-Up Shield input for FogSmoke::update_turbo().
// kind mirrors TurboKind (scene_turbo_fx.h):
//   0=RageAura, 1=TurboA, 2=TurboB, 3=TurboC, 4=ComboSetup, 5=ComboActive, 6=ComboFinisher,
//   7=BreathFire, 8=BreathElec, 9=BreathAcid, 10=HammerChop, 11=SuperShot, 12=GauntletElec,
//   13=GauntletAcid, 14=FireShield, 15=LightShield, 16=ReflectArmor, 17=Invuln, 18=InvulnGold,
//   19=AntiDeathRevive, 20=Phoenix, 21=SpeedBoost, 22=TransformBurst
struct FogTurboInput {
    uint64_t key = 0;
    uint8_t kind = 0;
    uint8_t tier = 0;
    int8_t char_kind = -1;       // 0..15 (optional; if < 0, inferred from kind / is_cartoon / primary_rgb)
    bool is_cartoon = false;
    bool onset = false;
    float pos[3] = {};
    float feet[3] = {};
    float vel[3] = {};
    float heading = 0.0f;
    float radius = 4.0f;
    float primary_rgb[3] = {1.0f, 0.55f, 0.20f};
    float smoke_rgb[3] = {1.0f, 0.55f, 0.20f};
    float age = 0.0f;
    float intensity = 1.0f;
    float lift = 1.0f;
};

// Smoke pass (agent smoke, 2026-12-03): puffs of smoke left by explosions and burning impacts. Each starts over the blast as it
// goes off, swells, rises and drifts with the shared wind (the same travel as the fog's noise), and fades over a few seconds; it
// is handed to the fog as a source with a negative plume amount (a puff in rt_fog.hlsl, no ground amount), in the last slots of the list.
// Fog sources pass (agent fog-sources, 2026-12-04): every event kind has its own puff (FogSmoke::recipe): a low green cloud that
// lingers after acid, a cold blue-white puff after blue fire, a brief mist on the ground after a splash, a burst of soot each time a
// flame trap fires, a short haze after a boss's fire. Things drawn for a while (a trap, an acid splat, a ring) are followed from frame
// to frame (tracks), so each makes one puff when it appears (onset) or, for flying ones (a spit, a blue fireball), where it ends.
class FogSmoke {
public:
    static constexpr uint32_t kSlots = 6;
    static constexpr uint32_t kDeathSlots = 5;
    static constexpr uint32_t kBloodSlots = 4;
    static constexpr uint32_t kMagicSlots = 6;
    static constexpr uint32_t kTurboSlots = 6;
    static constexpr uint32_t kTurboAuraSlots = 4;
    // Feed active Turbo attacks, Team Combos, Rage Auras, Elemental Breaths, Hammer Chops, and Power-Up Shields to emit
    // class-elemental Froxel clouds, expanding ground-hugging shockwave tori, radial ground-mist blasts, atmospheric flashes,
    // and orbiting hollow hero aura collars (zero per-frame heap allocations).
    void update_turbo(double time, float dt, bool cut, float wind_speed, const FogTurboInput* sites, uint32_t count) {
        const bool restart = cut || time < last_ || time - last_ > 0.5;
        if (restart) clear_for_restart();
        turbo_aura_count_ = 0u;
        turbo_aura_time_ = time;
        if (!sites || count == 0u) return;
        const bool allow_step = (dt > 1e-4f) || restart;
        static constexpr uint8_t kTkRageAura        = 0u;
        static constexpr uint8_t kTkTurboA          = 1u;
        static constexpr uint8_t kTkTurboB          = 2u;
        static constexpr uint8_t kTkTurboC          = 3u;
        static constexpr uint8_t kTkComboSetup      = 4u;
        static constexpr uint8_t kTkComboActive     = 5u;
        static constexpr uint8_t kTkComboFinisher   = 6u;
        static constexpr uint8_t kTkBreathFire      = 7u;
        static constexpr uint8_t kTkBreathElec      = 8u;
        static constexpr uint8_t kTkBreathAcid      = 9u;
        static constexpr uint8_t kTkHammerChop      = 10u;
        static constexpr uint8_t kTkSuperShot       = 11u;
        static constexpr uint8_t kTkGauntletElec    = 12u;
        static constexpr uint8_t kTkGauntletAcid    = 13u;
        static constexpr uint8_t kTkFireShield      = 14u;
        static constexpr uint8_t kTkLightShield     = 15u;
        static constexpr uint8_t kTkReflectArmor    = 16u;
        static constexpr uint8_t kTkInvuln          = 17u;
        static constexpr uint8_t kTkInvulnGold      = 18u;
        static constexpr uint8_t kTkAntiDeathRevive = 19u;
        static constexpr uint8_t kTkPhoenix         = 20u;
        static constexpr uint8_t kTkSpeedBoost      = 21u;
        static constexpr uint8_t kTkTransformBurst  = 22u;
        const auto valid_rgb = [](const float c[3]) { return (c[0] + c[1] + c[2]) > 0.01f; };
        const auto mix_rgb = [](const float a[3], const float b[3], float t, float out[3]) {
            for (int k = 0; k < 3; ++k) out[k] = std::max(a[k] + (b[k] - a[k]) * t, 0.04f);
        };
        const auto cloud_kind_of = [](const FogTurboInput& s) -> FogSourceKind {
            if (s.kind == kTkBreathFire || s.kind == kTkHammerChop || s.kind == kTkFireShield || s.kind == kTkPhoenix) return FogSourceKind::TurboFlame;
            if (s.kind == kTkBreathElec || s.kind == kTkGauntletElec || s.kind == kTkLightShield) return FogSourceKind::TurboFrost;
            if (s.kind == kTkBreathAcid || s.kind == kTkGauntletAcid) return FogSourceKind::TurboVenom;
            if (s.kind == kTkAntiDeathRevive) return FogSourceKind::TurboArcane;
            if (s.is_cartoon) return FogSourceKind::TurboComic;
            if (s.char_kind >= 0 && s.char_kind < 16) {
                switch (s.char_kind & 7) {
                case 0: case 4: return FogSourceKind::TurboFlame;   // Warrior/Minotaur, Dwarf/Ogre
                case 1: case 5: return FogSourceKind::TurboFrost;   // Valkyrie/Falconess, Knight/Unicorn
                case 2: case 3: return FogSourceKind::TurboArcane;  // Wizard/Jackal, Archer/Tigress
                case 6:         return FogSourceKind::TurboVenom;   // Sorceress/Medusa
                case 7:         return FogSourceKind::TurboComic;   // Jester/Hyena
                }
            }
            const float r = s.primary_rgb[0], g = s.primary_rgb[1], b = s.primary_rgb[2];
            if (g > r * 1.25f && g > b * 1.25f) return FogSourceKind::TurboVenom;
            if (b > r * 1.20f && g > r * 0.85f) return FogSourceKind::TurboFrost;
            if (r > b * 1.35f && r >= g * 0.95f) return FogSourceKind::TurboFlame;
            return FogSourceKind::TurboArcane;
        };
        const auto tint_of = [](FogSourceKind ck) -> uint32_t {
            switch (ck) {
            case FogSourceKind::TurboFlame:  return gdl::rt::kTintFire;
            case FogSourceKind::TurboFrost:  return gdl::rt::kTintCold;
            case FogSourceKind::TurboArcane: return gdl::rt::kTintWarp;
            case FogSourceKind::TurboVenom:  return gdl::rt::kTintSwamp;
            case FogSourceKind::TurboComic:  return gdl::rt::kTintWarp;
            default:                         return gdl::rt::kTintNone;
            }
        };
        const auto find_mark = [&](uint64_t key) -> TurboMark& {
            uint32_t oldest = 0u;
            double oldest_t = 1e30;
            for (uint32_t i = 0u; i < kMaxTurboMarks; ++i) {
                if (turbo_marks_[i].used && turbo_marks_[i].key == key) return turbo_marks_[i];
                if (!turbo_marks_[i].used) { oldest = i; oldest_t = -1e30; }
                else if (turbo_marks_[i].last_drop < oldest_t) { oldest_t = turbo_marks_[i].last_drop; oldest = i; }
            }
            TurboMark& m = turbo_marks_[oldest];
            m = TurboMark{};
            m.used = true;
            m.key = key;
            return m;
        };
        const auto push_turbo = [&](FogSourceKind k, const float at[3], float r0, float life_mul, float amt_mul, float climb_mul,
                                    double born_t, const float rgb[3], float push_vx = 0.0f, float push_vz = 0.0f) {
            if (turbo_puff_count_ >= kTurboSlots) {
                for (uint32_t j = 1u; j < kTurboSlots; ++j) turbo_puffs_[j - 1u] = turbo_puffs_[j];
                turbo_puff_count_ = kTurboSlots - 1u;
            }
            Puff p;
            p.r = recipe(k);
            p.r.life *= life_mul;
            p.r.amount *= amt_mul;
            p.r.climb *= climb_mul;
            p.kind = k;
            for (int c = 0; c < 3; ++c) p.pos[c] = at[c];
            p.r0 = std::clamp(r0, p.r.rmin, p.r.rmax);
            p.born = born_t;
            p.travel = fog_wind_travel(born_t, wind_speed);
            p.has_custom_rgb = true;
            for (int c = 0; c < 3; ++c) p.custom_rgb[c] = std::max(rgb[c], 0.04f);
            p.push_vel[0] = push_vx;
            p.push_vel[1] = push_vz;
            turbo_puffs_[turbo_puff_count_++] = p;
        };
        const auto push_aura = [&](const float feet[3], float radius, float height, float inten, const float rgb[3], uint32_t tint, uint8_t prio) {
            if (!(inten > 0.04f)) return;
            LiveAura la;
            for (int c = 0; c < 3; ++c) { la.pos[c] = feet[c]; la.rgb[c] = std::max(rgb[c], 0.04f); }
            la.radius = std::clamp(radius, 2.2f, 5.2f);
            la.height = std::clamp(height, 3.6f, 6.0f);
            la.intensity = std::clamp(inten, 0.10f, 1.35f);
            la.tint = tint;
            la.priority = prio;
            if (turbo_aura_count_ < kTurboAuraSlots) {
                turbo_auras_[turbo_aura_count_++] = la;
                return;
            }
            uint32_t weak = 0u;
            for (uint32_t j = 1u; j < kTurboAuraSlots; ++j)
                if (turbo_auras_[j].priority < turbo_auras_[weak].priority) weak = j;
            if (turbo_auras_[weak].priority < la.priority) turbo_auras_[weak] = la;
        };
        for (uint32_t i = 0u; i < count; ++i) {
            const FogTurboInput& s = sites[i];
            const float inten = std::clamp(s.intensity, 0.15f, 1.50f);
            const float lift = std::clamp(s.lift > 0.01f ? s.lift : 1.0f, 0.55f, 1.65f);
            const bool has_feet = (s.feet[0] * s.feet[0] + s.feet[1] * s.feet[1] + s.feet[2] * s.feet[2]) > 1e-6f;
            const float* ft = has_feet ? s.feet : s.pos;
            const float fx = std::sin(s.heading), fz = std::cos(s.heading);   // GDL heading = atan2(x, z)
            const FogSourceKind ck = cloud_kind_of(s);
            const uint32_t tint = tint_of(ck);
            float prim[3] = {1.00f, 0.55f, 0.20f};
            if (valid_rgb(s.primary_rgb)) for (int c = 0; c < 3; ++c) prim[c] = std::max(s.primary_rgb[c], 0.04f);
            float smk[3] = {prim[0], prim[1], prim[2]};
            if (valid_rgb(s.smoke_rgb)) for (int c = 0; c < 3; ++c) smk[c] = std::max(s.smoke_rgb[c], 0.04f);
            float cloud_rgb[3];
            mix_rgb(smk, prim, s.is_cartoon ? 0.80f : 0.44f, cloud_rgb);
            TurboMark& mk = find_mark(s.key != 0u ? s.key : (static_cast<uint64_t>(s.kind) << 32) ^ static_cast<uint64_t>(i + 1u));
            const bool onset_ok = s.onset && (!mk.seen || (time - mk.last_onset) >= 0.12);
            const bool first = !mk.seen || onset_ok;
            const float init_age = std::max(std::min(std::max(s.age, 0.0f), 1.2f), (dt < 1e-4f) ? 0.16f : 0.0f);
            const double born_t = first ? std::max(0.0, time - static_cast<double>(init_age)) : time;
            const float up[3] = {ft[0], ft[1] + 2.8f, ft[2]};

            if (s.kind == kTkTurboA) {
                // Turbo A: snappy forward burst puff along hero heading + light ground dust/energy puff
                if (first) {
                    const float fwd_pt[3] = {ft[0] + fx * 2.2f, ft[1] + 0.35f, ft[2] + fz * 2.2f};
                    const float gnd_pt[3] = {ft[0] + fx * 0.85f, ft[1], ft[2] + fz * 0.85f};
                    const float spd = std::sqrt(s.vel[0] * s.vel[0] + s.vel[2] * s.vel[2]);
                    const float push = (spd > 4.0f) ? 4.2f : 2.5f;
                    push_turbo(ck, fwd_pt, std::clamp(s.radius * 0.56f, 1.45f, 2.8f), 0.58f, 0.94f * inten, 0.62f * lift,
                               born_t, cloud_rgb, fx * push, fz * push);
                    float dust_rgb[3];
                    mix_rgb(smk, prim, 0.28f, dust_rgb);
                    push_turbo(s.is_cartoon ? FogSourceKind::TurboComic : ck, gnd_pt, std::clamp(s.radius * 0.44f, 1.30f, 2.2f),
                               0.44f, 0.58f * inten, 0.24f, born_t, dust_rgb, fx * 1.1f, fz * 1.1f);
                    const float fup[3] = {fwd_pt[0], ft[1] + 2.4f, fwd_pt[2]};
                    start_flash(fup, 18.0f, 0.38f * inten, born_t, prim[0], prim[1], prim[2]);
                    mk.seen = true; mk.last_onset = time; mk.last_drop = time;
                    for (int c = 0; c < 3; ++c) mk.pos[c] = ft[c];
                }
            } else if (s.kind == kTkTurboB) {
                // Turbo B: strong volumetric plume + expanding ground-hugging shockwave ring + subtle atmospheric tint pulse
                if (first) {
                    const float fwd_pt[3] = {ft[0] + fx * 1.6f, ft[1] + 0.2f, ft[2] + fz * 1.6f};
                    push_turbo(ck, fwd_pt, std::clamp(s.radius * 0.62f, 2.2f, 4.2f), 0.86f, 1.12f * inten, 0.95f * lift,
                               born_t, cloud_rgb, fx * 1.8f, fz * 1.8f);
                    push_turbo(FogSourceKind::TurboRing, ft, std::clamp(s.radius * 0.72f, 2.5f, 4.8f), 0.88f, 1.06f * inten, 1.0f,
                               born_t, prim);
                    add_blast(ft, std::clamp(s.radius * 1.9f, 7.5f, 13.5f), 0.36f * inten, born_t, 1.5f);
                    start_flash(up, std::clamp(s.radius * 3.8f, 22.0f, 34.0f), 0.58f * inten, born_t, prim[0], prim[1], prim[2]);
                    mk.seen = true; mk.last_onset = time; mk.last_drop = time;
                    for (int c = 0; c < 3; ++c) mk.pos[c] = ft[c];
                }
            } else if (s.kind == kTkTurboC || s.kind == kTkComboFinisher || s.kind == kTkHammerChop) {
                // Turbo C / Combo Finisher / Hammer Chop: multi-layered elemental Froxel cloud + wide TurboRing + mist blast + room flash
                if (first) {
                    const bool is_hammer = (s.kind == kTkHammerChop);
                    const float imp[3] = {ft[0] + (is_hammer ? fx * 2.6f : 0.0f), ft[1], ft[2] + (is_hammer ? fz * 2.6f : 0.0f)};
                    const float crown[3] = {imp[0] + fx * 1.1f, imp[1] + 1.35f, imp[2] + fz * 1.1f};
                    const float imp_up[3] = {imp[0], imp[1] + 3.2f, imp[2]};
                    static constexpr float kHammerRgb[3] = {1.00f, 0.46f, 0.12f};
                    const float* ring_rgb = is_hammer ? kHammerRgb : prim;
                    float crown_rgb[3];
                    mix_rgb(is_hammer ? kHammerRgb : cloud_rgb, ring_rgb, 0.52f, crown_rgb);
                    push_turbo(ck, imp, std::clamp(s.radius * 0.54f, 2.8f, 5.2f), 1.04f, (s.is_cartoon ? 0.62f : 0.76f) * inten, 0.88f * lift,
                               born_t, is_hammer ? kHammerRgb : cloud_rgb, fx * 0.9f, fz * 0.9f);
                    push_turbo(ck, crown, std::clamp(s.radius * 0.42f, 2.2f, 4.0f), 0.90f, (s.is_cartoon ? 0.52f : 0.62f) * inten, 1.35f * lift,
                               born_t, crown_rgb, fx * 1.4f, fz * 1.4f);
                    push_turbo(FogSourceKind::TurboRing, imp, std::clamp(s.radius * 0.72f, 3.6f, 6.4f), 1.08f, 1.02f * inten, 1.0f,
                               born_t, ring_rgb);
                    add_blast(imp, std::clamp(s.radius * 2.1f, 12.0f, 22.0f), 0.58f * inten, born_t, 2.3f);
                    start_flash(imp_up, std::clamp(s.radius * 4.5f, 32.0f, 52.0f), 0.92f * inten, born_t,
                                ring_rgb[0], ring_rgb[1], ring_rgb[2]);
                    mk.seen = true; mk.last_onset = time; mk.last_drop = time;
                    for (int c = 0; c < 3; ++c) mk.pos[c] = imp[c];
                }
            } else if (s.kind == kTkBreathFire || s.kind == kTkBreathElec || s.kind == kTkBreathAcid) {
                // Elemental Breaths: 2-3 staggered volumetric puffs marching forward along heading (+3u, +7u, +11u)
                static constexpr float kBreathCol[3][3] = {
                    {1.00f, 0.48f, 0.12f}, // BreathFire
                    {0.36f, 0.84f, 1.00f}, // BreathElec
                    {0.36f, 1.00f, 0.22f}, // BreathAcid
                };
                static constexpr float kBreathDist[3] = {2.2f, 5.2f, 8.6f};
                static constexpr float kBreathRad[3]  = {1.45f, 2.10f, 2.75f};
                static constexpr float kBreathPush[3] = {5.2f, 4.4f, 3.4f};
                const float* bcol = kBreathCol[s.kind - kTkBreathFire];
                const auto emit_breath_puff = [&](uint32_t idx, double bt) {
                    const uint32_t k = idx % 3u;
                    const float d = kBreathDist[k];
                    const float pt[3] = {ft[0] + fx * d, ft[1] + 0.55f + 0.20f * static_cast<float>(k), ft[2] + fz * d};
                    push_turbo(ck, pt, kBreathRad[k], 0.55f + 0.12f * static_cast<float>(k),
                               (1.06f + 0.04f * static_cast<float>(k)) * inten, 0.48f * lift,
                               bt, bcol, fx * kBreathPush[k], fz * kBreathPush[k]);
                };
                if (first) {
                    emit_breath_puff(0u, born_t);
                    const bool show_stream = (init_age >= 0.08f) || (dt < 1e-4f);
                    if (show_stream) {
                        emit_breath_puff(1u, std::min(time, born_t + 0.04));
                        emit_breath_puff(2u, std::min(time, born_t + 0.08));
                    }
                    const float mid[3] = {ft[0] + fx * 5.0f, ft[1] + 2.2f, ft[2] + fz * 5.0f};
                    add_blast(mid, 9.0f, 0.34f * inten, born_t, 1.3f);
                    start_flash(mid, 26.0f, 0.72f * inten, born_t, bcol[0], bcol[1], bcol[2]);
                    mk.seen = true; mk.last_onset = time; mk.last_drop = time;
                    mk.step = show_stream ? 3u : 1u;
                    for (int c = 0; c < 3; ++c) mk.pos[c] = ft[c];
                } else if (allow_step && (time - mk.last_drop) >= 0.11) {
                    emit_breath_puff(mk.step++, time);
                    mk.last_drop = time;
                    for (int c = 0; c < 3; ++c) mk.pos[c] = ft[c];
                }
            } else if (s.kind == kTkRageAura) {
                // Rage 100 Aura: crisp swirling hollow collar orbiting hero + threshold-crossing pulse ring on onset
                if (s.tier >= 3u) {
                    push_aura(ft, std::clamp(s.radius * 0.86f, 2.4f, 4.4f), std::clamp(s.radius * 1.12f, 3.8f, 5.6f),
                              0.94f * inten, prim, tint, 2u);
                }
                if (onset_ok) {
                    const float tr = std::clamp(s.radius * (0.52f + 0.14f * static_cast<float>(s.tier)), 2.0f, 4.2f);
                    push_turbo(FogSourceKind::TurboRing, ft, tr, 0.65f, (0.58f + 0.16f * static_cast<float>(s.tier)) * inten, 1.0f,
                               born_t, prim);
                    start_flash(up, 20.0f, (0.34f + 0.12f * static_cast<float>(s.tier)) * inten, born_t, prim[0], prim[1], prim[2]);
                    mk.seen = true; mk.last_onset = time; mk.last_drop = time;
                }
            } else if (s.kind == kTkFireShield || s.kind == kTkLightShield) {
                // Fire Shield / Lightning Shield: swirling hollow elemental collar + burst on activation / hit flare
                static constexpr float kFireShRgb[3]  = {1.00f, 0.44f, 0.12f};
                static constexpr float kLightShRgb[3] = {0.34f, 0.82f, 1.00f};
                const bool fire_sh = (s.kind == kTkFireShield);
                const float* sh_rgb = fire_sh ? kFireShRgb : kLightShRgb;
                push_aura(ft, std::clamp(s.radius * 0.90f, 2.6f, 4.8f), std::clamp(s.radius * 1.14f, 4.0f, 5.8f),
                          0.98f * inten, sh_rgb, fire_sh ? gdl::rt::kTintFire : gdl::rt::kTintWarp, 2u);
                if (first) {
                    push_turbo(FogSourceKind::TurboRing, ft, std::clamp(s.radius * 0.72f, 2.5f, 4.5f), 0.72f, 0.96f * inten, 1.0f,
                               born_t, sh_rgb);
                    push_turbo(fire_sh ? FogSourceKind::TurboFlame : FogSourceKind::TurboFrost, ft, 2.0f, 0.55f, 0.82f * inten, 0.70f,
                               born_t, sh_rgb);
                    start_flash(up, 24.0f, 0.68f * inten, born_t, sh_rgb[0], sh_rgb[1], sh_rgb[2]);
                    mk.seen = true; mk.last_onset = time; mk.last_drop = time;
                    for (int c = 0; c < 3; ++c) mk.pos[c] = ft[c];
                }
            } else if (s.kind == kTkComboSetup) {
                // Team Combo Setup: crisp swirling hollow collar orbiting hero + harmonic onset pulse ring
                push_aura(ft, std::clamp(s.radius * 0.88f, 2.6f, 4.6f), 4.6f, 0.90f * inten, prim, tint, 2u);
                if (first) {
                    push_turbo(FogSourceKind::TurboRing, ft, std::clamp(s.radius * 0.68f, 2.4f, 4.0f), 0.72f, 0.84f * inten, 1.0f,
                               born_t, prim);
                    start_flash(up, 22.0f, 0.48f * inten, born_t, prim[0], prim[1], prim[2]);
                    mk.seen = true; mk.last_onset = time; mk.last_drop = time;
                    for (int c = 0; c < 3; ++c) mk.pos[c] = ft[c];
                }
            } else if (s.kind == kTkComboActive) {
                // Active Team Combo: orbiting collar + moving elemental cloud wake along partner motion
                push_aura(ft, std::clamp(s.radius * 0.86f, 2.5f, 4.5f), 4.5f, 0.84f * inten, prim, tint, 1u);
                bool drop = first;
                if (!drop && allow_step) {
                    const float dx = ft[0] - mk.pos[0], dz = ft[2] - mk.pos[2];
                    if (dx * dx + dz * dz >= 2.4f * 2.4f || (time - mk.last_drop) >= 0.36) drop = true;
                }
                if (drop) {
                    push_turbo(ck, ft, std::clamp(s.radius * 0.45f, 1.6f, 2.9f), 0.58f, 0.86f * inten, 0.72f * lift,
                               first ? born_t : time, cloud_rgb);
                    mk.seen = true; if (first) mk.last_onset = time; mk.last_drop = time;
                    for (int c = 0; c < 3; ++c) mk.pos[c] = ft[c];
                }
            } else if (s.kind == kTkReflectArmor || s.kind == kTkInvuln || s.kind == kTkInvulnGold) {
                // Reflective Armor & Silver/Gold Invulnerability: tasteful lower-priority swirling collar
                static constexpr float kReflRgb[3] = {0.62f, 0.88f, 1.00f};
                static constexpr float kSilvRgb[3] = {0.86f, 0.92f, 1.00f};
                static constexpr float kGoldRgb[3] = {1.00f, 0.88f, 0.36f};
                const float* col = (s.kind == kTkInvulnGold) ? kGoldRgb : (s.kind == kTkInvuln) ? kSilvRgb : kReflRgb;
                const uint32_t atint = (s.kind == kTkInvulnGold) ? gdl::rt::kTintFire : gdl::rt::kTintCold;
                push_aura(ft, std::clamp(s.radius * 0.86f, 2.4f, 4.2f), 4.4f,
                          (s.kind == kTkInvulnGold ? 0.72f : 0.58f) * inten, col, atint, 0u);
            } else if (s.kind == kTkSuperShot || s.kind == kTkGauntletElec || s.kind == kTkGauntletAcid) {
                // Super Shot & Boss Gauntlets: directional muzzle cloud + compact ring + flash
                if (first) {
                    const float mpt[3] = {ft[0] + fx * 2.4f, ft[1] + 0.6f, ft[2] + fz * 2.4f};
                    static constexpr float kElecRgb[3] = {0.36f, 0.84f, 1.00f};
                    static constexpr float kAcidRgb[3] = {0.36f, 1.00f, 0.22f};
                    const float* mcol = (s.kind == kTkGauntletElec) ? kElecRgb : (s.kind == kTkGauntletAcid) ? kAcidRgb : prim;
                    push_turbo(ck, mpt, std::clamp(s.radius * 0.54f, 1.7f, 3.2f), 0.65f, 1.00f * inten, 0.65f * lift,
                               born_t, mcol, fx * 4.5f, fz * 4.5f);
                    push_turbo(FogSourceKind::TurboRing, ft, std::clamp(s.radius * 0.58f, 2.0f, 3.6f), 0.68f, 0.85f * inten, 1.0f,
                               born_t, mcol);
                    start_flash(mpt, 24.0f, 0.64f * inten, born_t, mcol[0], mcol[1], mcol[2]);
                    mk.seen = true; mk.last_onset = time; mk.last_drop = time;
                    for (int c = 0; c < 3; ++c) mk.pos[c] = ft[c];
                }
            } else if (s.kind == kTkAntiDeathRevive) {
                // Anti-Death Revive: dramatic golden celestial pillar + wide golden ring + mist blast + room flash
                if (first) {
                    static constexpr float kRevRgb[3] = {1.00f, 0.90f, 0.44f};
                    push_turbo(FogSourceKind::TurboArcane, ft, 4.2f, 1.15f, 1.30f * inten, 1.45f, born_t, kRevRgb);
                    push_turbo(FogSourceKind::TurboRing, ft, 4.8f, 1.08f, 1.24f * inten, 1.0f, born_t, kRevRgb);
                    add_blast(ft, 16.0f, 0.55f * inten, born_t, 2.2f);
                    start_flash(up, 46.0f, 0.98f * inten, born_t, kRevRgb[0], kRevRgb[1], kRevRgb[2]);
                    mk.seen = true; mk.last_onset = time; mk.last_drop = time;
                    for (int c = 0; c < 3; ++c) mk.pos[c] = ft[c];
                }
            } else if (s.kind == kTkTransformBurst) {
                // Growth / Shrink / Pojo transform pop
                if (first) {
                    push_turbo(s.is_cartoon ? FogSourceKind::TurboComic : FogSourceKind::TurboArcane, ft, 2.8f,
                               0.75f, 1.02f * inten, 0.95f * lift, born_t, prim);
                    push_turbo(FogSourceKind::TurboRing, ft, 3.2f, 0.72f, 0.92f * inten, 1.0f, born_t, prim);
                    start_flash(up, 24.0f, 0.62f * inten, born_t, prim[0], prim[1], prim[2]);
                    mk.seen = true; mk.last_onset = time; mk.last_drop = time;
                    for (int c = 0; c < 3; ++c) mk.pos[c] = ft[c];
                }
            } else if (s.kind == kTkPhoenix || s.kind == kTkSpeedBoost) {
                // Light trailing wisp (only when turbo puff slots have free headroom so combat attacks always win)
                if (turbo_puff_count_ + 1u < kTurboSlots) {
                    bool drop = first;
                    if (!drop && allow_step) {
                        const float dx = ft[0] - mk.pos[0], dz = ft[2] - mk.pos[2];
                        if (dx * dx + dz * dz >= 2.8f * 2.8f || (time - mk.last_drop) >= 0.36) drop = true;
                    }
                    if (drop) {
                        push_turbo(ck, ft, 1.45f, 0.42f, 0.52f * inten, 0.45f * lift, first ? born_t : time, cloud_rgb);
                        mk.seen = true; if (first) mk.last_onset = time; mk.last_drop = time;
                        for (int c = 0; c < 3; ++c) mk.pos[c] = ft[c];
                    }
                }
            }
        }
    }
    void update_turbo(const FogTurboInput* sites, uint32_t count, float dt) {
        const double t = last_ >= 0.0 ? last_ + static_cast<double>(std::max(dt, 0.0f)) : 0.0;
        update_turbo(t, dt, false, 1.0f, sites, count);
    }
    // Feed active player Magic Potion attacks (Blast, Shot, Shield, Cast) to detonate volumetric elemental froxel clouds,
    // sweeping ground shockwave tori, radial ground-mist blasts, and vivid elemental room flashes.
    void update_magic(double time, float dt, bool cut, float wind_speed, const FogMagicInput* sites, uint32_t count) {
        const bool restart = cut || time < last_ || time - last_ > 0.5;
        if (restart) clear_for_restart();
        if (!sites || count == 0) return;
        const bool allow_step = (dt > 1e-4f) || restart;
        static constexpr float kFlashRgb[4][3] = {
            {1.00f, 0.54f, 0.16f}, // Fire
            {0.46f, 0.84f, 1.00f}, // Electric
            {1.00f, 0.92f, 0.54f}, // Light
            {0.38f, 1.00f, 0.24f}, // Acid
        };
        static constexpr FogSourceKind kCloudKind[4] = {
            FogSourceKind::MagicFire, FogSourceKind::MagicElec, FogSourceKind::MagicLight, FogSourceKind::MagicAcid
        };
        static constexpr FogSourceKind kRingKind[4] = {
            FogSourceKind::MagicFireRing, FogSourceKind::MagicElecRing, FogSourceKind::MagicLightRing, FogSourceKind::MagicAcidRing
        };
        auto push_magic = [&](FogSourceKind k, const float at[3], float r0, float life_mul, float amt_mul, float climb_mul, double born_t) {
            if (magic_puffs_.size() >= kMagicSlots) magic_puffs_.erase(magic_puffs_.begin());
            Puff p;
            p.r = recipe(k);
            p.r.life *= life_mul;
            p.r.amount *= amt_mul;
            p.r.climb *= climb_mul;
            p.kind = k;
            for (int c = 0; c < 3; ++c) p.pos[c] = at[c];
            p.r0 = std::clamp(r0, p.r.rmin, p.r.rmax);
            p.born = born_t;
            p.travel = fog_wind_travel(born_t, wind_speed);
            magic_puffs_.push_back(p);
        };
        for (uint32_t i = 0; i < count; ++i) {
            const FogMagicInput& m = sites[i];
            const uint8_t el = m.element & 3u;
            MagicMark& mk = magic_marks_[m.key];
            const bool first = !mk.seen || m.onset;
            const float up[3] = {m.feet[0], m.feet[1] + 3.2f, m.feet[2]};
            const float init_age = std::max(std::min(m.age, 1.2f), (dt < 1e-4f) ? 0.16f : 0.0f);
            const double born_t = first ? std::max(0.0, time - static_cast<double>(init_age)) : time;
            if (m.mode == 0u) { // Magic Area Blast
                if (first) {
                    const float cloud_r = std::clamp(m.area_radius * 0.22f, 3.6f, 5.8f);
                    const float ring_r  = std::clamp(m.area_radius * 0.26f, 4.0f, 6.2f);
                    push_magic(kCloudKind[el], m.feet, cloud_r, 1.0f, 1.18f, m.lift, born_t);
                    push_magic(kRingKind[el], m.feet, ring_r, 1.0f, 1.15f, 1.0f, born_t);
                    add_blast(m.feet, std::clamp(m.area_radius * 0.85f, 12.0f, 22.0f), 0.56f, born_t, 2.4f);
                    start_flash(up, std::clamp(m.area_radius * 1.9f, 32.0f, 52.0f),
                                el == 2u ? 1.02f : el == 1u ? 0.96f : 0.88f, born_t,
                                kFlashRgb[el][0], kFlashRgb[el][1], kFlashRgb[el][2]);
                    mk.seen = true;
                    mk.second_flash = false;
                    mk.last_drop = time;
                    for (int k = 0; k < 3; ++k) mk.pos[k] = m.feet[k];
                } else if (allow_step && el == 1u && !mk.second_flash && m.age >= 0.16f && m.age < 0.45f) {
                    // Electric storm crackle secondary flash
                    mk.second_flash = true;
                    start_flash(up, 38.0f, 0.72f, time, 0.62f, 0.88f, 1.00f);
                }
            } else if (m.mode == 1u) { // Thrown Magic Shot — volumetric smoke wake trail
                bool drop = first;
                if (!drop && allow_step) {
                    const float dx = m.pos[0] - mk.pos[0], dz = m.pos[2] - mk.pos[2];
                    if (dx * dx + dz * dz >= 1.8f * 1.8f || (time - mk.last_drop) >= 0.13) drop = true;
                }
                if (drop) {
                    push_magic(kCloudKind[el], m.pos, 2.0f, 0.48f, 0.82f, 0.45f, time);
                    if (first) start_flash(m.pos, 20.0f, 0.58f, born_t, kFlashRgb[el][0], kFlashRgb[el][1], kFlashRgb[el][2]);
                    mk.seen = true;
                    mk.last_drop = time;
                    for (int k = 0; k < 3; ++k) mk.pos[k] = m.pos[k];
                }
            } else if (m.mode == 2u) { // Turbo+Magic Shield Ring — onset shockwave torus + moving wake
                if (first) {
                    push_magic(kRingKind[el], m.feet, std::clamp(m.radius * 0.72f, 2.8f, 4.8f), 0.85f, 1.05f, 1.0f, born_t);
                    add_blast(m.feet, std::clamp(m.radius * 1.8f, 7.0f, 13.0f), 0.40f, born_t, 1.5f);
                    start_flash(up, 28.0f, 0.76f, born_t, kFlashRgb[el][0], kFlashRgb[el][1], kFlashRgb[el][2]);
                    mk.seen = true;
                    mk.last_drop = time;
                    for (int k = 0; k < 3; ++k) mk.pos[k] = m.feet[k];
                } else if (allow_step) {
                    const float dx = m.feet[0] - mk.pos[0], dz = m.feet[2] - mk.pos[2];
                    if (dx * dx + dz * dz >= 2.6f * 2.6f || (time - mk.last_drop) >= 0.52) {
                        push_magic(kCloudKind[el], m.feet, 2.2f, 0.45f, 0.65f, 0.55f, time);
                        mk.last_drop = time;
                        for (int k = 0; k < 3; ++k) mk.pos[k] = m.feet[k];
                    }
                }
            } else if (m.mode == 3u) { // Cast Flash / Wind-up
                if (first) {
                    push_magic(kCloudKind[el], m.feet, 2.5f, 0.42f, 0.72f, 0.65f, born_t);
                    start_flash(up, 24.0f, 0.66f, born_t, kFlashRgb[el][0], kFlashRgb[el][1], kFlashRgb[el][2]);
                    mk.seen = true;
                    mk.last_drop = time;
                    for (int k = 0; k < 3; ++k) mk.pos[k] = m.feet[k];
                }
            }
        }
        if (magic_marks_.size() > 32) {
            for (auto it = magic_marks_.begin(); it != magic_marks_.end();)
                it = (time - it->second.last_drop > 6.0) ? magic_marks_.erase(it) : std::next(it);
        }
    }
    // Feed fresh bloody enemy deaths and kamikaze detonations each frame before update() to detonate volumetric mist clouds & shockwaves.
    void update_blood_mist(double time, float dt, bool cut, float wind_speed, const std::vector<gdl::scene::GoreBurst>& bursts, unsigned gore_level = 5u) {
        const bool gore_on = gore_level != 0u;
        const bool restart = cut || time < last_ || time - last_ > 0.5;
        if (restart) clear_for_restart();
        if (!gore_on) blood_puffs_.clear();
        if (!(dt > 1e-4f) || bursts.empty()) return;
        const float mist_scale = gore_level >= 5u ? 0.60f : gore_level == 4u ? 0.55f : gore_level == 3u ? 0.50f : gore_level == 2u ? 0.42f : 0.35f;
        const Recipe base_r = recipe(FogSourceKind::BloodMist);
        const Recipe blast_r = recipe(FogSourceKind::BigBurst);
        for (const gdl::scene::GoreBurst& b : bursts) {
            const bool is_kami = b.kind == gdl::scene::kGoreKamikazeBlast;
            if (!is_kami && !gore_on) continue;
            if (!is_kami && !b.plume.dust && b.kind != gdl::scene::kGoreMistBurst) continue;
            if (!is_kami && !b.plume.dust &&
                b.material != gdl::scene::GoreMaterial::kFlesh &&
                b.material != gdl::scene::GoreMaterial::kIchor &&
                b.material != gdl::scene::GoreMaterial::kAcid &&
                b.material != gdl::scene::GoreMaterial::kEctoplasm &&
                b.material != gdl::scene::GoreMaterial::kWood &&
                b.material != gdl::scene::GoreMaterial::kIce &&
                b.material != gdl::scene::GoreMaterial::kCharred) continue;
            const double age = time - static_cast<double>(b.born);
            if (age < 0.0 || age > 0.35) continue;
            uint32_t bt = 0;
            std::memcpy(&bt, &b.born, 4);
            const uint32_t hx = static_cast<uint32_t>(std::lround(b.origin[0] * 16.0f)) * 2654435761u;
            const uint32_t hy = static_cast<uint32_t>(std::lround(b.origin[1] * 16.0f)) * 2246822519u;
            const uint32_t hz = static_cast<uint32_t>(std::lround(b.origin[2] * 16.0f)) * 3266489917u;
            const uint64_t key = (static_cast<uint64_t>(bt) << 32) ^ (hx ^ hy ^ hz ^ (static_cast<uint32_t>(b.kind) << 8) ^ static_cast<uint32_t>(b.material));
            if (!blood_seen_.emplace(key, time).second) continue;

            if (is_kami) {
                // Kamikaze barrel-carrier detonation: soft mist cushion push + lingering smoke & crimson mist
                add_blast(b.origin, 6.0f, 0.35f, time, 1.4f);
                if (puffs_.size() >= kSlots) puffs_.erase(puffs_.begin());
                Puff sp;
                sp.r = blast_r;
                sp.r.life *= 1.10f;
                sp.r.amount *= 1.05f;
                sp.kind = FogSourceKind::BigBurst;
                for (int k = 0; k < 3; ++k) sp.pos[k] = b.origin[k];
                sp.r0 = std::clamp(b.radius * 0.95f, 2.2f, 3.4f);
                sp.born = time; sp.travel = fog_wind_travel(time, wind_speed);
                puffs_.push_back(sp);
                if (gore_on && (b.material == gdl::scene::GoreMaterial::kFlesh ||
                                b.material == gdl::scene::GoreMaterial::kIchor ||
                                b.material == gdl::scene::GoreMaterial::kAcid ||
                                b.material == gdl::scene::GoreMaterial::kEctoplasm)) {
                    if (blood_puffs_.size() >= kBloodSlots) blood_puffs_.erase(blood_puffs_.begin());
                    Puff mp;
                    mp.r = base_r;
                    mp.r.life *= 1.10f;
                    mp.r.amount *= 0.95f;
                    mp.has_custom_rgb = true;
                    mp.custom_rgb[0] = b.material == gdl::scene::GoreMaterial::kIchor ? 0.18f : b.material == gdl::scene::GoreMaterial::kAcid ? 0.24f : b.material == gdl::scene::GoreMaterial::kEctoplasm ? 0.22f : 0.62f;
                    mp.custom_rgb[1] = b.material == gdl::scene::GoreMaterial::kIchor ? 0.42f : b.material == gdl::scene::GoreMaterial::kAcid ? 0.64f : b.material == gdl::scene::GoreMaterial::kEctoplasm ? 0.56f : 0.03f;
                    mp.custom_rgb[2] = b.material == gdl::scene::GoreMaterial::kEctoplasm ? 0.72f : 0.025f;
                    mp.kind = FogSourceKind::BloodMist;
                    for (int k = 0; k < 3; ++k) mp.pos[k] = b.origin[k];
                    mp.r0 = std::clamp(b.radius * 0.95f, 1.8f, 2.9f);
                    mp.born = time; mp.travel = fog_wind_travel(time, wind_speed);
                    blood_puffs_.push_back(mp);
                }
                continue;
            }

            const bool aimed = (b.dir[0] * b.dir[0] + b.dir[2] * b.dir[2]) > 0.01f;
            // Start near the mesh exit. The directional drift carries it away over time.
            const float lead = aimed ? std::min(b.radius * 0.09f, 0.35f) : 0.0f;
            if (b.plume.impulse > 0 && blasts_.size() < 4)
                add_blast(b.origin, std::clamp(b.radius * 1.65f, 2.0f, 7.0f), b.plume.impulse, b.born, 0.65f);
            const float pos[3] = {b.origin[0] + b.dir[0] * lead, b.origin[1], b.origin[2] + b.dir[2] * lead};
            if (blood_puffs_.size() >= kBloodSlots) blood_puffs_.erase(blood_puffs_.begin());
            Puff p;
            p.r = base_r;
            p.r.climb *= b.plume.lift;
            p.r.start *= std::min(1.0f, b.plume.lift);
            p.r.swell *= b.plume.spread;
            p.r.life *= b.plume.duration;
            p.r.amount *= b.plume.density * (b.plume.dust ? 1.0f : mist_scale);
            p.has_custom_rgb = true;
            for (int k = 0; k < 3; ++k) p.custom_rgb[k] = std::clamp(b.colour[k], 0.005f, 0.96f);
            if (aimed) {
                const float push_speed = std::clamp(b.radius * 1.1f, 0.9f, 2.2f);
                p.push_vel[0] = b.dir[0] * push_speed;
                p.push_vel[1] = b.dir[2] * push_speed;
            }
            p.kind = FogSourceKind::BloodMist;
            for (int k = 0; k < 3; ++k) p.pos[k] = pos[k];
            p.r0 = std::clamp(b.radius * p.r.size, p.r.rmin, p.r.rmax);
            p.born = b.born; p.travel = fog_wind_travel(p.born, wind_speed);
            blood_puffs_.push_back(p);
        }
        if (blood_seen_.size() > 64) {
            for (auto it = blood_seen_.begin(); it != blood_seen_.end();)
                it = (time - it->second > 4.0) ? blood_seen_.erase(it) : std::next(it);
        }
    }
    // Feed active Death actors each frame before update() to drop long-lingering volumetric black smoke trail clouds behind them.
    void update_death(double time, float dt, bool cut, float wind_speed, const FogDeathInput* actors, uint32_t count) {
        const bool restart = cut || time < last_ || time - last_ > 0.5;
        if (restart) clear_for_restart();
        if (!(dt > 1e-4f) || !actors || count == 0) return;
        const Recipe r = recipe(FogSourceKind::DeathTrail);
        for (uint32_t i = 0; i < count; ++i) {
            const FogDeathInput& a = actors[i];
            DeathMark& m = death_marks_[a.key];
            if (a.dying_onset) {
                if (death_puffs_.size() >= kDeathSlots) death_puffs_.erase(death_puffs_.begin());
                Puff p;
                p.r = r; p.r.amount *= 1.25f; p.r.climb *= 1.4f;
                p.kind = FogSourceKind::DeathTrail;
                for (int k = 0; k < 3; ++k) p.pos[k] = a.pos[k];
                p.r0 = std::clamp(a.radius * 1.35f, r.rmin, r.rmax);
                p.born = time; p.travel = fog_wind_travel(time, wind_speed);
                death_puffs_.push_back(p);
            }
            bool drop = false;
            if (!m.seen) {
                drop = true;
            } else {
                const float dx = a.pos[0] - m.pos[0], dz = a.pos[2] - m.pos[2];
                const float dist2 = dx * dx + dz * dz;
                if (dist2 >= 1.85f * 1.85f) drop = true;
                else if (a.speed > 1.0f && (time - m.last_drop) >= 0.42) drop = true;
            }
            if (drop) {
                if (death_puffs_.size() >= kDeathSlots) death_puffs_.erase(death_puffs_.begin());
                Puff p;
                p.r = r; p.r.amount *= std::clamp(a.intensity, 0.4f, 1.25f);
                p.kind = FogSourceKind::DeathTrail;
                for (int k = 0; k < 3; ++k) p.pos[k] = a.pos[k];
                p.r0 = std::clamp(a.radius * (0.95f + 0.04f * std::min(a.speed, 12.0f)), r.rmin, r.rmax);
                p.born = time; p.travel = fog_wind_travel(time, wind_speed);
                death_puffs_.push_back(p);
                for (int k = 0; k < 3; ++k) m.pos[k] = a.pos[k];
                m.last_drop = time;
                m.seen = true;
            }
        }
    }
    // events: what went off this frame (list.bursts(), the light tracker's flares); amount: the realm's scale (FogLook::plume)
    void update(double time, float dt, bool cut, const float wind[2], float wind_speed, float amount,
                const std::vector<FogEvent>& a, const std::vector<FogEvent>& b, gdl::rt::FogParams& out) {
        const bool restart = cut || time < last_ || time - last_ > 0.5;
        out.smoke_along = fog_effects() ? 2.5f : 1.0f;
        if (restart) clear_for_restart();
        restart_cleared_ = false;
        if (time < last_) {   // game time went back (a restart): the cooldown stamps below are times of the old run and would hold everything off
            nuke_time_ = flash_t0_ = -10.0;
            for (HeroState& h : hero_) h.step = h.landed = -10.0;
        }
        last_ = time;
        flash_k_ = out.look.flash;
        if (dt > 1e-4f && amount > 0.0f) {
            for (const auto* list : {&a, &b})
                for (const FogEvent& e : *list) {
                    const Mode mode = mode_of(e.kind);
                    // fog sources pass: a blue light flaring on a character is its own spell (a sorceress's magic), not blue fire
                    // going off: no cold puff over the hero (the clear zones of the characters are the first sources)
                    if (list == &b && e.kind == FogSourceKind::Cold) {
                        bool on_char = false;
                        for (uint32_t i = 0; i < out.source_count && out.sources[i].ground < 0.0f && !on_char; ++i) {
                            const float dx = out.sources[i].pos[0] - e.pos[0], dz = out.sources[i].pos[2] - e.pos[2], r = out.sources[i].radius + 1.5f;
                            on_char = dx * dx + dz * dz < r * r;
                        }
                        if (on_char) continue;
                    }
                    if (mode == Mode::Once) {
                        bool close_by = false;                             // one puff per place and moment (a fireball's sprite and its light)
                        for (const Puff& p : puffs_) {
                            const float dx = p.pos[0] - e.pos[0], dy = p.pos[1] - e.pos[1], dz = p.pos[2] - e.pos[2];
                            close_by = close_by || (time - p.born < 0.8 && dx * dx + dy * dy + dz * dz < 16.0f);
                        }
                        if (!close_by) spawn(e.kind, e.pos, e.radius, time, wind_speed);
                        continue;
                    }
                    Track* same = nullptr;                                 // the same thing as last frame (it may fly: 3 units a frame)
                    const float keep = recipe(e.kind).keep;                // ... or it blinked for a moment (a stun effect's flipbook)
                    for (Track& t : tracks_) {
                        const float dx = t.pos[0] - e.pos[0], dy = t.pos[1] - e.pos[1], dz = t.pos[2] - e.pos[2];
                        const float reach = std::max(3.0f, 0.6f * e.radius);
                        if (t.kind == e.kind && time - t.last < keep + 0.05 && dx * dx + dy * dy + dz * dz < reach * reach) { same = &t; break; }
                    }
                    if (same) {
                        for (int k = 0; k < 3; ++k) same->pos[k] = e.pos[k];
                        same->last = time; same->radius = std::max(same->radius, e.radius);
                        // a flame trap that keeps burning bursts again every few seconds
                        if (e.kind == FogSourceKind::Trap && !same->decor && time - same->fired >= 2.5) { spawn(e.kind, same->pos, same->radius, time, wind_speed); same->fired = time; }
                        // fog events pass: lightning that keeps crackling (a potion's bolts, a boss's storm) flashes again, less each time
                        if ((e.kind == FogSourceKind::Lightning || e.kind == FogSourceKind::MagicFlash) && !same->decor && time - same->fired >= 0.9) {
                            same->repeats = std::min(same->repeats + 1, 4);
                            flash(e.kind, same->pos, same->radius, time, std::pow(0.7f, static_cast<float>(same->repeats)));
                            same->fired = time;
                        }
                        continue;
                    }
                    if (tracks_.size() >= 64) continue;
                    Track t;
                    for (int k = 0; k < 3; ++k) t.pos[k] = t.from[k] = e.pos[k];
                    t.radius = e.radius; t.kind = e.kind; t.first = t.last = t.fired = time;
                    // on the first frame after a cut everything is new: what was already there is scenery and makes no puff
                    t.decor = restart; t.fresh = true;
                    tracks_.push_back(t);
                }
            // more than three of a kind appearing (or going) in one frame is scenery coming into view (or leaving it: a river's
            // splash cards, a field of stun effects), not something that went off
            std::array<int, 64> fresh{};
            for (const Track& t : tracks_) if (t.fresh) ++fresh[static_cast<size_t>(t.kind) & 63];
            for (Track& t : tracks_) {
                if (!t.fresh) continue;
                t.fresh = false;
                if (fresh[static_cast<size_t>(t.kind) & 63] > flood(t.kind)) t.decor = true;
                if (!t.decor && mode_of(t.kind) == Mode::Onset) spawn(t.kind, t.pos, t.radius, time, wind_speed);
            }
            std::array<int, 64> gone{};                                    // per kind: how many go this frame
            for (const Track& t : tracks_) if (time - t.last > recipe(t.kind).keep) ++gone[static_cast<size_t>(t.kind) & 63];
            for (size_t i = 0; i < tracks_.size();) {                      // gone
                Track& t = tracks_[i];
                const Recipe r = recipe(t.kind);
                if (time - t.last > r.keep) {
                    // a flying one ends here (it flew two units at least, and not upwards: a spit that blinks at the mouth or a
                    // ball that vanishes in the air is no landing); a short
                    // one (a splash) leaves its spray as it goes; never scenery, never a crowd leaving the view at once
                    const float fx = t.pos[0] - t.from[0], fy = t.pos[1] - t.from[1], fz = t.pos[2] - t.from[2];
                    const Mode m = mode_of(t.kind);
                    const bool go = !t.decor && ((m == Mode::End && t.last - t.first < 8.0 && fx * fx + fy * fy + fz * fz > 4.0f && fy < 0.5f) ||
                                                 (m == Mode::Short && t.last - t.first < 1.6));
                    if (go && gone[static_cast<size_t>(t.kind) & 63] <= 3) spawn(t.kind, t.pos, t.radius, time, wind_speed);
                    tracks_[i] = tracks_.back(); tracks_.pop_back();
                    continue;
                }
                ++i;
            }
        }
        if (dt > 1e-4f) heroes(time, dt, restart, wind_speed, out.look.footstep);
        if (fog_events_log() >= 4)
            for (uint32_t i = 0; i < out.actor_count; ++i)
                std::fprintf(stderr, "fog actor: t %.2f %u pos %.1f %.1f %.1f r %.2f v %.2f %.2f %.2f s %.2f\n", time, i, out.actors[i].pos[0], out.actors[i].pos[1], out.actors[i].pos[2],
                             out.actors[i].radius, out.actors[i].vel[0], out.actors[i].vel[1], out.actors[i].vel[2], out.actors[i].strength);
        for (size_t i = 0; i < puffs_.size();) {
            if ((time - puffs_[i].born) >= puffs_[i].r.life) { puffs_.erase(puffs_.begin() + i); continue; }
            ++i;
        }
        for (size_t i = 0; i < dust_.size();) {
            if ((time - dust_[i].born) >= dust_[i].r.life) { dust_.erase(dust_.begin() + i); continue; }
            ++i;
        }
        for (size_t i = 0; i < death_puffs_.size();) {
            if ((time - death_puffs_[i].born) >= death_puffs_[i].r.life) { death_puffs_.erase(death_puffs_.begin() + i); continue; }
            ++i;
        }
        for (size_t i = 0; i < blood_puffs_.size();) {
            if ((time - blood_puffs_[i].born) >= blood_puffs_[i].r.life) { blood_puffs_.erase(blood_puffs_.begin() + i); continue; }
            ++i;
        }
        for (size_t i = 0; i < magic_puffs_.size();) {
            if ((time - magic_puffs_[i].born) >= magic_puffs_[i].r.life) { magic_puffs_.erase(magic_puffs_.begin() + i); continue; }
            ++i;
        }
        for (uint32_t i = 0u; i < turbo_puff_count_;) {
            if ((time - turbo_puffs_[i].born) >= turbo_puffs_[i].r.life) {
                for (uint32_t j = i + 1u; j < turbo_puff_count_; ++j) turbo_puffs_[j - 1u] = turbo_puffs_[j];
                --turbo_puff_count_;
                continue;
            }
            ++i;
        }
        events_out(time, out);
        covered_.clear();
        if (!(amount > 0.0f)) return;
        {   // diagnostic (tools only): GDL_SCENE_FOG_TEST=1|2 lays four puffs, 0.9 s old, in a row 6 units apart beside the character
            // nearest the focus (the first clear zone), so a still (no time passes) shows each look: 1 acid, cold, splash, trap; 2 boss,
            // explosion, acid, splash
            static const int test = [] { const char* e = std::getenv("GDL_SCENE_FOG_TEST"); return e ? std::atoi(e) : 0; }();
            if (test && out.source_count > 0 && out.sources[0].ground < 0.0f) {
                // (fog events pass: 3 death puff, landing ring, dust, kicked snow; 4 = set 3 and a lightning flash over the row)
                static const FogSourceKind sets[3][4] = {{FogSourceKind::Acid, FogSourceKind::Cold, FogSourceKind::Splash, FogSourceKind::Trap},
                                                        {FogSourceKind::BossFire, FogSourceKind::Burst, FogSourceKind::Acid, FogSourceKind::Splash},
                                                        {FogSourceKind::Death, FogSourceKind::Spawn, FogSourceKind::Dust, FogSourceKind::Dust}};
                const char* off = std::getenv("GDL_SCENE_FOG_TEST_AT");          // offset of the row from the character: x,y,z
                float o[3] = {-9.0f, 0.0f, 0.0f};
                if (off) std::sscanf(off, "%f,%f,%f", &o[0], &o[1], &o[2]);
                puffs_.clear();
                for (int i = 0; i < 4; ++i) {
                    const FogSourceKind k = sets[test >= 3 ? 2 : test == 2 ? 1 : 0][i];
                    Recipe r = recipe(k);
                    if (k == FogSourceKind::Dust) r.style = i == 3 ? gdl::rt::kSmokeSnow : gdl::rt::kSmokeDust;
                    const float at[3] = {out.sources[0].pos[0] + o[0] + 6.0f * i, out.sources[0].pos[1] + o[1], out.sources[0].pos[2] + o[2]};
                    Puff p;
                    p.r = r; p.kind = k;
                    for (int c = 0; c < 3; ++c) p.pos[c] = at[c];
                    p.r0 = std::clamp(2.5f * r.size, r.rmin, r.rmax);
                    p.born = time - std::min(0.9, r.life * 0.5); p.travel = fog_wind_travel(p.born, wind_speed);
                    if (k == FogSourceKind::Dust) p.r0 = 2.0f * r.rmax;   // (a still: twice the size, to judge the look)
                    puffs_.push_back(p);
                }
                if (test == 4) {
                    flash_peak_ = 0.9f; flash_t0_ = time; flash_reach_ = 30.0f;
                    for (int c = 0; c < 3; ++c) flash_pos_[c] = out.sources[0].pos[c] + o[c] + 9.0f + (c == 1 ? 4.0f : 0.0f);
                    events_out(time, out);
                }
            }
        }
        // the youngest puffs (they are the thickest), in place of the farthest sources when the list is full (never clear zones or active collars)
        uint32_t kept_slots = 0;
        while (kept_slots < out.source_count &&
               (out.sources[kept_slots].ground < 0.0f ||
                out.sources[kept_slots].style == gdl::rt::kSmokeMagicShield ||
                out.sources[kept_slots].style == gdl::rt::kSmokeTurboAura ||
                out.sources[kept_slots].style == gdl::rt::kSmokeDeath)) ++kept_slots;
        const bool auras_fresh = turbo_aura_count_ > 0u && std::fabs(time - turbo_aura_time_) <= 0.25;
        const uint32_t nmagic = std::min<uint32_t>(kMagicSlots, static_cast<uint32_t>(magic_puffs_.size()));
        const uint32_t nturbo = std::min<uint32_t>(kTurboSlots, turbo_puff_count_);
        const uint32_t naura  = auras_fresh ? std::min<uint32_t>(kTurboAuraSlots, turbo_aura_count_) : 0u;
        const uint32_t ndeath = std::min<uint32_t>(kDeathSlots, static_cast<uint32_t>(death_puffs_.size()));
        const uint32_t nblood = std::min<uint32_t>(kBloodSlots, static_cast<uint32_t>(blood_puffs_.size()));
        const uint32_t n = std::min<uint32_t>(kSlots, static_cast<uint32_t>(puffs_.size()));
        const uint32_t nd = std::min<uint32_t>(kDustSlots, static_cast<uint32_t>(dust_.size()));   // fog events pass: footstep dust, its own slots
        const uint32_t total_puffs = std::min<uint32_t>(std::min<uint32_t>(12u, 16u - kept_slots), nmagic + nturbo + naura + n + nd + ndeath + nblood);
        out.source_count = std::min<uint32_t>(out.source_count, 16u - total_puffs);
        // fog sources pass: the smoke cards the fog draws this frame (scene_gpu_fx.inl hides those cards and their particles)
        for (uint32_t i = 0; i < out.source_count; ++i) {
            const gdl::rt::FogSource& s = out.sources[i];
            if (s.plume > 0.0f && (s.style == gdl::rt::kSmokeCard || s.style == gdl::rt::kSmokeBlack || s.style == gdl::rt::kSmokeGreen) && covered_.size() < 16)
                covered_.push_back({s.pos[0], s.pos[1], s.pos[2], s.radius});
        }
        covered_time_ = time;
        uint32_t used = 0;
        const auto draw = [&](const Puff& p) {
            if (out.source_count >= 16u) return;
            const Recipe& r = p.r;
            const float t = std::max(0.0f, static_cast<float>(time - p.born)), a01 = std::clamp(t / r.life, 0.0f, 1.0f);
            const float drift = static_cast<float>(fog_wind_travel(time, wind_speed) - p.travel) * r.drift;
            gdl::rt::FogSource s;
            s.radius = p.r0 * (1.0f + r.swell * a01);
            // it starts over the blast (explosions: two units, over the heads of whoever stands in it) and keeps rising: a puff at
            // head height veiled the heroes after their own fire shots (castle_torch_4p 6-7 s); low clouds (acid, spray) stay low
            const float rise = r.start + r.climb * (1.0f - std::exp(-t / 1.4f));
            const float push_d = (1.0f - std::exp(-t * 1.55f)) / 1.55f;
            s.pos[0] = p.pos[0] + wind[0] * drift + p.push_vel[0] * push_d;
            s.pos[2] = p.pos[2] + wind[1] * drift + p.push_vel[1] * push_d;
            s.pos[1] = p.pos[1] + rise - 0.7f * s.radius;               // the haze dome sits 0.7 radius over its source point
            const float in = std::clamp(t / r.fade_in, 0.0f, 1.0f);
            const float out01 = r.hold > 0.0f ? 1.0f - smooth01((a01 - r.hold) / (1.0f - r.hold)) : (1.0f - a01) * (1.0f - a01);
            s.plume = -r.amount * amount * in * in * (3.0f - 2.0f * in) * out01;   // negative: a puff (rt_fog.hlsl)
            if (s.plume > -1e-3f) s.plume = -1e-3f;
            s.style = r.style;
            s.has_custom_rgb = p.has_custom_rgb;
            if (p.has_custom_rgb) for (int k = 0; k < 3; ++k) s.custom_rgb[k] = p.custom_rgb[k];
            out.sources[out.source_count++] = s;
        };
        for (size_t i = magic_puffs_.size(); i-- > 0 && out.source_count < 16u;) draw(magic_puffs_[i]);
        for (uint32_t i = turbo_puff_count_; i-- > 0u && out.source_count < 16u;) draw(turbo_puffs_[i]);
        if (auras_fresh) {
            for (uint32_t i = 0u; i < turbo_aura_count_ && out.source_count < 16u; ++i) {
                const LiveAura& la = turbo_auras_[i];
                bool dup = false;
                for (uint32_t k = 0u; k < out.source_count; ++k) {
                    if (out.sources[k].style == gdl::rt::kSmokeTurboAura || out.sources[k].style == gdl::rt::kSmokeMagicShield) {
                        const float dx = out.sources[k].pos[0] - la.pos[0], dz = out.sources[k].pos[2] - la.pos[2];
                        if (dx * dx + dz * dz < 2.25f) { dup = true; break; }
                    }
                }
                if (dup) continue;
                gdl::rt::FogSource s;
                s.pos[0] = la.pos[0]; s.pos[1] = la.pos[1] - 0.20f; s.pos[2] = la.pos[2];
                s.radius = la.radius;
                s.ground = 0.26f * la.intensity;
                s.air = 0.34f * la.intensity;
                s.plume = 1.40f * la.intensity * amount;   // positive: upright hollow collar (rt_fog.hlsl)
                s.plume_height = la.height;
                s.style = gdl::rt::kSmokeTurboAura;
                s.tint = la.tint;
                s.has_custom_rgb = true;
                for (int c = 0; c < 3; ++c) s.custom_rgb[c] = la.rgb[c];
                out.sources[out.source_count++] = s;
            }
        }
        for (size_t i = death_puffs_.size(); i-- > 0 && out.source_count < 16u;) draw(death_puffs_[i]);
        for (size_t i = blood_puffs_.size(); i-- > 0 && out.source_count < 16u;) draw(blood_puffs_[i]);
        for (size_t i = puffs_.size(); i-- > 0 && used < n && out.source_count < 16u; ++used) draw(puffs_[i]);
        for (uint32_t i = 0; i < nd && out.source_count < 16u; ++i) draw(dust_[i]);
    }
    // fog sources pass: true when the fog drew a smoke card's plume at this world position in the last frame (scene_gpu_fx.inl)
    bool covers(const float w[3], double time) const {
        if (time - covered_time_ > 0.25 || time < covered_time_) return false;
        for (const auto& c : covered_) {
            const float dx = w[0] - c[0], dz = w[2] - c[2], reach = 0.6f * c[3] + 1.0f;
            if (dx * dx + dz * dz < reach * reach && std::fabs(w[1] - c[1]) < c[3] + 3.0f) return true;
        }
        return false;
    }

private:
    enum class Mode { Once, Onset, End, Short };
    static Mode mode_of(FogSourceKind k) {
        switch (k) {
        case FogSourceKind::Burst: case FogSourceKind::BigBurst: case FogSourceKind::Cold: return Mode::Once;
        case FogSourceKind::AcidShot: case FogSourceKind::ColdShot: return Mode::End;
        case FogSourceKind::Splash: return Mode::Short;
        default: return Mode::Onset;
        }
    }
    // more than this many of a kind appearing in one frame is scenery coming into view, not something that went off; a nuke
    // kills a crowd at once (its deaths: up to six puffs); lightning is one flash however many bolts it draws
    static int flood(FogSourceKind k) {
        switch (k) {
        case FogSourceKind::Death: return 6;
        case FogSourceKind::Nuke: case FogSourceKind::Lightning: case FogSourceKind::MagicFlash: return 1000;
        default: return 3;
        }
    }
    // life (s), size (x the event's radius, held to min..max), swell over the life, start height and climb over it (units),
    // amount, share of the wind's drift, fade in (s), hold (share of the life at full strength; 0 = fades from the start), look,
    // gap (s: no second puff of the kind nearby sooner), keep (s: a track survives a blink this long)
    struct Recipe { float life, size, rmin, rmax, swell, start, climb, amount, drift, fade_in, hold; uint32_t style; float gap = 1.0f, keep = 0.12f; };
    static Recipe recipe(FogSourceKind k) {
        switch (k) {
        case FogSourceKind::BigBurst:                                     // red barrel, generator, fire potion: pyroclastic fireball-into-smoke plume
            return {3.6f, 0.42f, 1.55f, 3.5f, 1.32f, 1.1f, 3.4f, 1.10f, 0.85f, 0.12f, 0.10f, gdl::rt::kSmokeFireBlast, 0.7f, 0.15f};
        case FogSourceKind::AcidBurst:                                    // green barrel & acid potion explosion: lingering toxic green cloud
            return {4.2f, 0.46f, 1.75f, 3.8f, 1.25f, 0.30f, 1.2f, 1.15f, 0.55f, 0.12f, 0.25f, gdl::rt::kSmokeAcidBlast, 1.2f, 0.50f};
        case FogSourceKind::BlastRing:                                    // soft expanding ground mist ring after big explosions
            return {1.50f, 0.52f, 1.25f, 2.4f, 1.20f, 0.35f, 0.20f, 0.48f, 0.15f, 0.12f, 0.0f, gdl::rt::kSmokeBlastRing, 0.8f, 0.1f};
        case FogSourceKind::AcidRing:                                     // soft expanding emerald mist ring for green barrels
            return {1.65f, 0.56f, 1.35f, 2.5f, 1.22f, 0.25f, 0.16f, 0.54f, 0.15f, 0.12f, 0.0f, gdl::rt::kSmokeAcidRing, 0.9f, 0.1f};
        case FogSourceKind::Acid: case FogSourceKind::AcidShot:            // low green poison cloud that lingers a few seconds
            return {5.2f, 0.55f, 1.6f, 3.6f, 1.0f, 0.0f, 0.7f, 1.9f, 0.40f, 0.18f, 0.45f, gdl::rt::kSmokeAcid, 1.4f, k == FogSourceKind::Acid ? 0.6f : 0.25f};
        case FogSourceKind::Cold: case FogSourceKind::ColdShot:            // cold blue-white / arcane blast puff
            return {2.6f, 0.36f, 1.1f, 2.4f, 1.25f, 1.1f, 2.1f, 1.15f, 0.8f, 0.15f, 0.08f, gdl::rt::kSmokeColdBlast, 0.8f, 0.25f};
        case FogSourceKind::Splash:                                       // brief spray of mist low over the water
            return {1.8f, 0.40f, 0.9f, 2.0f, 1.0f, 0.2f, 0.5f, 1.2f, 0.5f, 0.15f, 0.0f, gdl::rt::kSmokeMist, 1.5f, 0.2f};
        case FogSourceKind::Trap:                                         // a burst of soot as the trap fires
            return {3.0f, 0.30f, 1.2f, 2.4f, 1.4f, 1.6f, 2.6f, 1.0f, 0.8f, 0.4f, 0.0f, gdl::rt::kSmokeTrap, 2.0f, 0.12f};
        case FogSourceKind::BossFire:                                     // a boss's breath or ring: a short haze, never a source
            return {2.6f, 0.35f, 1.8f, 3.8f, 1.2f, 1.5f, 2.2f, 1.2f, 0.6f, 0.25f, 0.0f, gdl::rt::kSmokeFireBlast, 1.8f, 0.5f};
        // fog events pass
        case FogSourceKind::Death:                                        // a small puff of dust where a body goes
            return {2.2f, 0.30f, 0.9f, 1.7f, 1.1f, 0.5f, 1.1f, 1.0f, 0.6f, 0.15f, 0.0f, gdl::rt::kSmokeDust, 0.6f, 0.3f};
        case FogSourceKind::Spawn:                                        // a hero lands: a flat ring of dust spreading from the feet
            return {1.8f, 0.9f, 1.0f, 1.4f, 1.15f, 0.30f, 0.20f, 0.65f, 0.2f, 0.12f, 0.0f, gdl::rt::kSmokeRing, 2.5f, 0.1f};
        case FogSourceKind::Dust:                                         // a running foot kicks up a little sand, mud or snow
            return {0.55f, 1.0f, 0.30f, 0.55f, 1.4f, 0.10f, 0.30f, 1.0f, 0.3f, 0.06f, 0.0f, gdl::rt::kSmokeDust, 0.0f, 0.1f};
        case FogSourceKind::DeathTrail:                                   // Enemy Death character: pitch-black lingering trail cloud
            return {6.2f, 1.0f, 1.45f, 2.85f, 1.45f, 0.60f, 1.65f, 0.575f, 0.55f, 0.16f, 0.38f, gdl::rt::kSmokeDeathTrail, 0.0f, 0.1f};
        case FogSourceKind::BloodMist:                                    // Enemy death: billowing blood mist in enemy's blood colour
            return {1.65f, 0.52f, 0.85f, 2.15f, 1.35f, 0.45f, 0.65f, 0.42f, 0.50f, 0.06f, 0.12f, gdl::rt::kSmokeBloodMist, 0.45f, 0.1f};
        // Magic potion attacks: dramatic volumetric elemental froxel clouds & wide expanding ground shockwave tori
        case FogSourceKind::MagicFire:
            return {4.2f, 1.0f, 1.8f, 6.2f, 1.48f, 1.2f, 4.6f, 1.45f, 0.75f, 0.08f, 0.18f, gdl::rt::kSmokeMagicFire, 0.0f, 0.1f};
        case FogSourceKind::MagicFireRing:
            return {2.05f, 1.0f, 2.2f, 6.6f, 1.60f, 0.45f, 0.45f, 1.15f, 0.15f, 0.06f, 0.06f, gdl::rt::kSmokeMagicFireRing, 0.0f, 0.1f};
        case FogSourceKind::MagicElec:
            return {3.8f, 1.0f, 1.8f, 6.0f, 1.42f, 1.4f, 4.2f, 1.42f, 0.70f, 0.06f, 0.16f, gdl::rt::kSmokeMagicElec, 0.0f, 0.1f};
        case FogSourceKind::MagicElecRing:
            return {1.90f, 1.0f, 2.2f, 6.4f, 1.65f, 0.50f, 0.40f, 1.18f, 0.15f, 0.05f, 0.05f, gdl::rt::kSmokeMagicElecRing, 0.0f, 0.1f};
        case FogSourceKind::MagicLight:
            return {4.4f, 1.0f, 1.9f, 6.4f, 1.50f, 1.6f, 5.2f, 1.40f, 0.55f, 0.08f, 0.22f, gdl::rt::kSmokeMagicLight, 0.0f, 0.1f};
        case FogSourceKind::MagicLightRing:
            return {2.15f, 1.0f, 2.2f, 6.8f, 1.62f, 0.55f, 0.60f, 1.20f, 0.12f, 0.06f, 0.08f, gdl::rt::kSmokeMagicLightRing, 0.0f, 0.1f};
        case FogSourceKind::MagicAcid:
            return {5.4f, 1.0f, 2.0f, 6.5f, 1.38f, 0.35f, 1.6f, 1.55f, 0.48f, 0.10f, 0.34f, gdl::rt::kSmokeMagicAcid, 0.0f, 0.1f};
        case FogSourceKind::MagicAcidRing:
            return {2.30f, 1.0f, 2.3f, 6.6f, 1.55f, 0.32f, 0.25f, 1.22f, 0.14f, 0.08f, 0.10f, gdl::rt::kSmokeMagicAcidRing, 0.0f, 0.1f};
        // Turbo / Team Combo / Breath / Power-Up volumetric froxel clouds, ground shockwave tori & orbiting collars
        case FogSourceKind::TurboFlame:
            return {3.4f, 1.0f, 1.3f, 6.0f, 1.46f, 1.05f, 3.9f, 1.42f, 0.70f, 0.07f, 0.16f, gdl::rt::kSmokeTurboFlame, 0.0f, 0.1f};
        case FogSourceKind::TurboFrost:
            return {3.2f, 1.0f, 1.3f, 5.8f, 1.42f, 0.95f, 3.2f, 1.35f, 0.85f, 0.06f, 0.14f, gdl::rt::kSmokeTurboFrost, 0.0f, 0.1f};
        case FogSourceKind::TurboArcane:
            return {3.8f, 1.0f, 1.3f, 6.0f, 1.48f, 1.25f, 4.5f, 1.38f, 0.58f, 0.07f, 0.20f, gdl::rt::kSmokeTurboArcane, 0.0f, 0.1f};
        case FogSourceKind::TurboVenom:
            return {4.6f, 1.0f, 1.4f, 6.2f, 1.38f, 0.35f, 1.5f, 1.48f, 0.48f, 0.09f, 0.30f, gdl::rt::kSmokeTurboVenom, 0.0f, 0.1f};
        case FogSourceKind::TurboComic:
            return {3.0f, 1.0f, 1.3f, 5.6f, 1.44f, 0.90f, 3.1f, 1.36f, 0.65f, 0.05f, 0.18f, gdl::rt::kSmokeTurboComic, 0.0f, 0.1f};
        case FogSourceKind::TurboRing:
            return {1.85f, 1.0f, 1.8f, 6.6f, 1.62f, 0.42f, 0.36f, 1.18f, 0.14f, 0.05f, 0.06f, gdl::rt::kSmokeTurboRing, 0.0f, 0.1f};
        case FogSourceKind::TurboAura:
            return {1.20f, 1.0f, 1.6f, 5.2f, 0.35f, 0.40f, 0.45f, 1.15f, 0.05f, 0.08f, 0.25f, gdl::rt::kSmokeTurboAura, 0.0f, 0.1f};
        default:                                                          // standard explosions and burning impacts (fireballs, small blasts)
            return {3.0f, 0.36f, 1.15f, 2.5f, 1.28f, 1.1f, 2.5f, 1.20f, 0.8f, 0.14f, 0.08f, gdl::rt::kSmokeFireBlast};
        }
    }
    static float smooth01(float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3.0f - 2.0f * x); }
    void spawn(FogSourceKind kind, const float pos[3], float radius, double time, float wind_speed) {
        if (kind == FogSourceKind::Nuke) { nuke(pos, time); return; }                 // fog events pass: a blast and a flash, no puff
        if (kind == FogSourceKind::Lightning || kind == FogSourceKind::MagicFlash) { flash(kind, pos, radius, time, 1.0f); return; }
        const Recipe r = recipe(kind);
        for (const Puff& q : puffs_) {                                    // the parts of one effect (a potion's ring of splats) make one cloud
            const float dx = q.pos[0] - pos[0], dz = q.pos[2] - pos[2], reach = q.r0 + 4.0f;
            if (kind != FogSourceKind::Burst && kind != FogSourceKind::BigBurst &&
                q.kind == kind && time - q.born < r.gap && dx * dx + dz * dz < reach * reach) return;
        }
        const auto push_puff = [&](FogSourceKind pk, const Recipe& pr, float rad) {
            if (puffs_.size() >= 14) puffs_.erase(puffs_.begin());       // the oldest makes room
            Puff p;
            p.r = pr; p.kind = pk;
            for (int k = 0; k < 3; ++k) p.pos[k] = pos[k];
            p.r0 = std::clamp(rad * pr.size, pr.rmin, pr.rmax);
            p.born = time; p.travel = fog_wind_travel(time, wind_speed);
            puffs_.push_back(p);
            return p.r0;
        };
        const float r0 = push_puff(kind, r, radius);
        // Soft mist cushion push and flash on genuine heavy explosions only (never on routine hits or small shots)
        const float up[3] = {pos[0], pos[1] + 2.5f, pos[2]};
        if (kind == FogSourceKind::BigBurst) {
            push_puff(FogSourceKind::BlastRing, recipe(FogSourceKind::BlastRing), radius);
            add_blast(pos, std::clamp(radius * 1.35f, 4.5f, 9.0f), 0.42f, time, 1.8f);
            start_flash(up, std::clamp(radius * 3.8f, 16.0f, 34.0f), 0.72f, time, 1.00f, 0.56f, 0.18f);
        } else if (kind == FogSourceKind::AcidBurst) {
            push_puff(FogSourceKind::AcidRing, recipe(FogSourceKind::AcidRing), radius);
            add_blast(pos, std::clamp(radius * 1.35f, 4.5f, 9.0f), 0.40f, time, 1.9f);
            start_flash(up, std::clamp(radius * 3.8f, 16.0f, 32.0f), 0.68f, time, 0.34f, 1.00f, 0.22f);
        } else if (kind == FogSourceKind::Burst) {
            start_flash(up, std::clamp(radius * 3.2f, 12.0f, 24.0f), 0.55f, time, 1.00f, 0.54f, 0.18f);
        } else if (kind == FogSourceKind::Cold || kind == FogSourceKind::ColdShot) {
            start_flash(up, std::clamp(radius * 3.2f, 12.0f, 24.0f), 0.58f, time, 0.42f, 0.84f, 1.00f);
        } else if (kind == FogSourceKind::BossFire) {
            start_flash(up, std::clamp(radius * 3.0f, 14.0f, 26.0f), 0.55f, time, 1.00f, 0.48f, 0.15f);
        }
        static const bool log = [] { const char* e = std::getenv("GDL_SCENE_FOG_SOURCES_LOG"); return e && *e && *e != '0'; }();
        if (log || log_on()) std::fprintf(stderr, "fog puff: t %.2f kind %u style %u at %.1f %.1f %.1f r %.2f\n", time, static_cast<unsigned>(kind), r.style, pos[0], pos[1], pos[2], r0);
    }
    struct Puff { float pos[3] = {}; float r0 = 1.5f; double born = 0.0, travel = 0.0; Recipe r{}; FogSourceKind kind = FogSourceKind::Burst; float custom_rgb[3] = {}; bool has_custom_rgb = false; float push_vel[2] = {}; };
    struct Track { float pos[3] = {}, from[3] = {}; float radius = 1.0f; FogSourceKind kind = FogSourceKind::None; double first = 0.0, last = 0.0, fired = 0.0; bool decor = false, fresh = false; int repeats = 0; };
    std::vector<Puff> puffs_;

    // ---- fog events pass (agent fog-events, 2026-12-04)
    static constexpr uint32_t kDustSlots = 4;
    static bool log_on() { return fog_events_log() > 0; }
    // a magic potion's screen blast: one wide shockwave from the hero (the blast push of the flow field, 36 units, 1.6 s) that blows
    // the ground layer outwards and thins it; the flow field's own relaxation (2.6 s) rolls it back in. Plus a white flash
    void nuke(const float pos[3], double time) {
        if (time - nuke_time_ < 3.0) return;
        nuke_time_ = time;
        add_blast(pos, 18.0f, 0.38f, time, 2.6f);
        start_flash(pos, 45.0f, 0.6f, time, 0.92f, 0.95f, 1.0f);
        if (log_on()) std::fprintf(stderr, "fog event: t %.2f nuke at %.1f %.1f %.1f\n", time, pos[0], pos[1], pos[2]);
    }
    // lightning: a flash whose strength and reach follow the bolt's size (a death spark, a potion's bolts, a boss's storm)
    void flash(FogSourceKind kind, const float pos[3], float radius, double time, float scale) {
        const float peak = (kind == FogSourceKind::MagicFlash ? 0.5f : std::clamp(radius / 5.0f, 0.3f, 0.8f)) * scale;
        const float reach = kind == FogSourceKind::MagicFlash ? 16.0f : std::clamp(radius * 3.5f, 10.0f, 30.0f);
        const float up[3] = {pos[0], pos[1] + 3.0f, pos[2]};
        start_flash(up, reach, peak, time, 0.86f, 0.92f, 1.0f);
    }
    // one flash at a time: a weaker one while a stronger still shines is part of it; never a new one within 0.45 s of the last
    // (the bolts of one strike blink on and off: one flash, not a strobe)
    void start_flash(const float pos[3], float reach, float peak, double time, float r, float g, float b) {
        const float now = flash_env(time);
        // (a much stronger one, the potion's blast after its own light card, takes over at once)
        if (now >= peak || (time - flash_t0_ < 0.45 && time >= flash_t0_ && peak < 1.5f * flash_peak_)) return;
        // flashes in quick succession are dimmer (a storm of bolts must not strobe)
        const float tired = time - flash_t0_ < 3.0 ? 0.65f : 1.0f;
        flash_peak_ = peak * tired; flash_t0_ = time; flash_reach_ = reach;
        flash_rgb_[0] = r; flash_rgb_[1] = g; flash_rgb_[2] = b;
        for (int k = 0; k < 3; ++k) flash_pos_[k] = pos[k];
        if (log_on()) std::fprintf(stderr, "fog event: t %.2f flash %.2f reach %.0f at %.1f %.1f %.1f\n", time, flash_peak_, reach, pos[0], pos[1], pos[2]);
    }
    // the flash: a sharp peak (70 ms) and an after-flicker (a second, weaker blink 0.1 s later); gone after a third of a second
    float flash_env(double time) const {
        const float t = static_cast<float>(time - flash_t0_);
        if (!(flash_peak_ > 0.0f) || t < 0.0f || t > 0.4f) return 0.0f;
        return flash_peak_ * (std::exp(-t / 0.07f) + (t > 0.1f ? 0.45f * std::exp(-(t - 0.1f) / 0.06f) : 0.0f));
    }
    void add_blast(const float pos[3], float radius, float strength, double time, float life) {
        if (blasts_.size() >= 4) blasts_.erase(blasts_.begin());
        Blast b;
        for (int k = 0; k < 3; ++k) b.b.pos[k] = pos[k];
        b.b.radius = radius; b.b.strength = strength; b.born = time; b.life = life;
        blasts_.push_back(b);
    }
    // the heroes: one landing (a hero appearing in play, or coming down fast onto the floor) rings the dust and mist out from the
    // feet; running feet in sand, mud and snow kick up small puffs (footstep: the realm's style, 0 = none)
    void heroes(double time, float dt, bool restart, float wind_speed, uint32_t footstep) {
        const FogHeroFrame& hf = fog_hero_frame();
        if (std::fabs(hf.time - time) > 1e-3) return;
        const unsigned ev = fog_events();
        for (int p = 0; p < 4; ++p) {
            HeroState& h = hero_[p];
            const bool known = heroes_known_ && !restart;
            if (!hf.present[p]) { h.present = false; h.fall = 0.0f; h.speed = 0.0f; continue; }
            const float* ft = hf.feet[p];
            bool land = known && !h.present && (ev & 8u);        // appeared in play: dropped in, respawned
            if (known && h.present) {
                const float dx = ft[0] - h.feet[0], dz = ft[2] - h.feet[2], dy = hf.centre_y[p] - h.centre_y;
                const float hs = std::sqrt(dx * dx + dz * dz) / dt, vy = dy / dt;
                if (dx * dx + dz * dz > 16.0f || std::fabs(dy) > 6.0f) { h.speed = 0.0f; h.fall = 0.0f; }   // a teleport
                else {
                    if (vy < -5.0f) h.fall = std::max(h.fall, -vy);
                    else if (vy > -1.0f) {
                        if (h.fall > 9.0f && (ev & 8u)) land = true;     // came down fast and stopped: a landing
                        h.fall = 0.0f;
                    }
                    h.speed += (hs - h.speed) * std::min(1.0f, dt / 0.15f);
                    if (fog_events_log() >= 2) std::fprintf(stderr, "fog hero %d: t %.2f speed %.2f vy %.2f fall %.1f\n", p, time, h.speed, vy, h.fall);
                    // footstep dust: running (faster than 4.5 units / s, smoothed), on the floor; a puff every 0.3 s, by the
                    // left and right foot in turn, a little behind; never more than kDustSlots alive (no slot is taken from one
                    // that is still thick)
                    if ((ev & 32u) && footstep && h.speed > 4.5f && std::fabs(vy) < 2.0f && h.fall == 0.0f && time - h.step >= 0.30 &&
                        (dust_.size() < kDustSlots || time - dust_.front().born > 0.36)) {
                        const float inv = 1.0f / std::max(std::sqrt(dx * dx + dz * dz), 1e-4f), ux = dx * inv, uz = dz * inv;
                        h.side = -h.side;
                        const float at[3] = {ft[0] - ux * 0.25f - uz * 0.28f * h.side, ft[1], ft[2] - uz * 0.25f + ux * 0.28f * h.side};
                        if (dust_.size() >= kDustSlots) dust_.erase(dust_.begin());
                        Puff q;
                        q.r = recipe(FogSourceKind::Dust); q.r.style = footstep; q.kind = FogSourceKind::Dust;
                        for (int k = 0; k < 3; ++k) q.pos[k] = at[k];
                        // faster running kicks a little more
                        q.r0 = std::clamp(0.30f + 0.025f * (h.speed - 4.5f), q.r.rmin, q.r.rmax);
                        q.born = time; q.travel = fog_wind_travel(time, wind_speed);
                        dust_.push_back(q);
                        h.step = time;
                    }
                }
            }
            if (land && time - h.landed >= 2.0) {
                h.landed = time;
                spawn(FogSourceKind::Spawn, ft, 1.4f, time, wind_speed);
                if (log_on()) std::fprintf(stderr, "fog event: t %.2f hero %d lands at %.1f %.1f %.1f\n", time, p, ft[0], ft[1], ft[2]);
            }
            h.present = true;
            for (int k = 0; k < 3; ++k) h.feet[k] = ft[k];
            h.centre_y = hf.centre_y[p];
        }
        heroes_known_ = true;
    }
    // this frame's shockwaves (the flow field's blast list: the strongest kept when full) and the flash
    void events_out(double time, gdl::rt::FogParams& out) {
        for (size_t i = 0; i < blasts_.size();) {
            const float age = static_cast<float>((time - blasts_[i].born) / blasts_[i].life);
            if (age < 0.0f || age >= 1.0f) { blasts_.erase(blasts_.begin() + i); continue; }
            gdl::rt::FogBlast b = blasts_[i].b;
            b.age = age;
            const auto score = [](const gdl::rt::FogBlast& x) { return x.strength * (1.0f - x.age) * x.radius; };
            if (out.blast_count < 8) out.blasts[out.blast_count++] = b;
            else {
                uint32_t weak = 0;
                for (uint32_t k = 1; k < 8; ++k) if (score(out.blasts[k]) < score(out.blasts[weak])) weak = k;
                if (score(out.blasts[weak]) < score(b)) out.blasts[weak] = b;
            }
            ++i;
        }
        const float e = flash_env(time);
        if (e > 0.01f) {
            for (int k = 0; k < 3; ++k) { out.flash[k] = flash_pos_[k]; out.flash_rgb[k] = flash_rgb_[k]; }
            out.flash[3] = flash_reach_; out.flash_rgb[3] = e * flash_k_;
        } else out.flash_rgb[3] = 0.0f;
    }
    struct Blast { gdl::rt::FogBlast b; double born = 0.0; float life = 1.0f; };
    struct HeroState { bool present = false; float feet[3] = {}; float centre_y = 0.0f; float fall = 0.0f, speed = 0.0f, side = 1.0f; double step = -10.0, landed = -10.0; };
    struct DeathMark { bool seen = false; float pos[3] = {}; double last_drop = -10.0; };
    struct MagicMark { bool seen = false; bool second_flash = false; float pos[3] = {}; double last_drop = -10.0; };
    struct TurboMark { bool used = false, seen = false; uint64_t key = 0u; uint32_t step = 0u; float pos[3] = {}; double last_drop = -10.0, last_onset = -10.0; };
    struct LiveAura { float pos[3] = {}; float radius = 3.2f, height = 4.6f, intensity = 1.0f; float rgb[3] = {1.0f, 1.0f, 1.0f}; uint32_t tint = gdl::rt::kTintNone; uint8_t priority = 0u; };
    static constexpr uint32_t kMaxTurboMarks = 32u;
    std::vector<Puff> dust_;
    std::vector<Puff> death_puffs_;
    std::unordered_map<uint64_t, DeathMark> death_marks_;
    std::vector<Puff> blood_puffs_;
    std::unordered_map<uint64_t, double> blood_seen_;
    std::vector<Puff> magic_puffs_;
    std::unordered_map<uint64_t, MagicMark> magic_marks_;
    std::array<Puff, kTurboSlots> turbo_puffs_{};
    uint32_t turbo_puff_count_ = 0u;
    std::array<LiveAura, kTurboAuraSlots> turbo_auras_{};
    uint32_t turbo_aura_count_ = 0u;
    double turbo_aura_time_ = -10.0;
    std::array<TurboMark, kMaxTurboMarks> turbo_marks_{};
    std::vector<Blast> blasts_;
    // A cut/restart empties everything once per frame: update_death() and update_blood_mist() run before update() with
    // the same restart test, so what they add on that frame must survive update()'s own clear.
    bool restart_cleared_ = false;
    void clear_for_restart() {
        if (restart_cleared_) return;
        restart_cleared_ = true;
        puffs_.clear(); tracks_.clear(); dust_.clear(); death_puffs_.clear(); death_marks_.clear(); blood_puffs_.clear(); blood_seen_.clear(); magic_puffs_.clear(); magic_marks_.clear(); turbo_puff_count_ = 0u; turbo_aura_count_ = 0u; for (TurboMark& tm : turbo_marks_) tm = TurboMark{}; blasts_.clear(); flash_peak_ = 0.0f; heroes_known_ = false;
    }
    HeroState hero_[4];
    bool heroes_known_ = false;
    double nuke_time_ = -10.0, flash_t0_ = -10.0;
    float flash_peak_ = 0.0f, flash_reach_ = 20.0f, flash_pos_[3] = {}, flash_rgb_[3] = {1, 1, 1}, flash_k_ = 1.0f;
    std::vector<Track> tracks_;
    std::vector<std::array<float, 4>> covered_;
    double covered_time_ = -1.0;
    double last_ = -1.0;
};

} // namespace gdl::scene_render
