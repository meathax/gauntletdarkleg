#pragma once
// Enhanced Turbo, Team Combo, Rage Aura & Power-Up Special Attack tracking for the native scene renderer:
//   - Tracks all 16 characters (0..7 base classes + 8..15 alter-ego twins) across:
//       * Rage Auras (30 / 60 / 100 + threshold-crossing pulses)
//       * Turbo A (0x3D..0x44 including standing & running A-throw), Turbo B (0x45), Turbo C (0x46)
//       * Team Combos: Setup (0x47..0x49), Active (0x6F..0x7A), Finishers (0x71 COMBOWAR3, 0x77 COMBODWF3, partner landing)
//       * Weapon & Power-Up Specials: Fire/Electric/Acid Breaths (0x53..0x54), Hammer Chop (0x55..0x56),
//         Super Shot (0x50..0x52), Boss Gauntlets Electric (0x57..0x58) & Acid (0x59..0x5A)
//       * Active Power-Up Defences & Transformations: Fire Shield, Lightning Shield, Reflective Armor,
//         Silver & Gold Invulnerability, Anti-Death Revive, Phoenix Familiar, Extra Speed, Growth / Shrink / Pojo
//   - Read-only over GuestRam + SceneFrame; never mutates guest RAM, timing, or gameplay.
//   - Feeds 3D SpfxTurboLayer (spfx_layer_turbo.h), Froxel Living Fog (scene_fog_flow.h / scene_volume.inl),
//     GPU FX particles (scene_gpu_fx.inl), and dynamic/RT lights (scene_emitters.inl).

#include "scene/scene_capture.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace gdl::scene_render {

enum class TurboKind : uint8_t {
    RageAura        = 0,
    TurboA          = 1,
    TurboB          = 2,
    TurboC          = 3,
    ComboSetup      = 4,
    ComboActive     = 5,
    ComboFinisher   = 6,
    BreathFire      = 7,
    BreathElec      = 8,
    BreathAcid      = 9,
    HammerChop      = 10,
    SuperShot       = 11,
    GauntletElec    = 12,
    GauntletAcid    = 13,
    FireShield      = 14,
    LightShield     = 15,
    ReflectArmor    = 16,
    Invuln          = 17,
    InvulnGold      = 18,
    AntiDeathRevive = 19,
    Phoenix         = 20,
    SpeedBoost      = 21,
    TransformBurst  = 22,
    Count           = 23
};

// Per-character visual signatures for all 16 playable heroes (0..7 base classes, 8..15 alter-ego twins).
// Atlas mappings:
//   - decal_cell (0..7) in assets/fx/turbo_decals.png (4x2)
//   - slash_cell (0..3 painted, 12 monochrome), ring_cell (4..8), nova_cell (9..11) in assets/fx/turbo_vfx.png (4x4)
// Jester (7) and Hyena (15) set is_cartoon=true (stylised arcade cel-pop graphics; NO realistic fire or blood).
struct TurboCharStyle {
    const char* name;
    uint8_t base_class;     // 0..7
    bool is_twin;
    bool is_cartoon;        // true for Jester (7) & Hyena (15)
    uint8_t decal_cell;     // 0..7 in turbo_decals.png
    uint8_t slash_cell;     // 0..3 or 12 (mono) in turbo_vfx.png
    uint8_t ring_cell;      // 4..8 in turbo_vfx.png
    uint8_t nova_cell;      // 9..11 in turbo_vfx.png
    float core_rgb[3];      // incandescent centre HDR tint
    float primary_rgb[3];   // signature class / twin hue
    float accent_rgb[3];    // secondary highlight & counter-ring hue
    float twin_rgb[3];      // twin harmonic outer seal / counter-slash tint
    float smoke_rgb[3];     // volumetric froxel smoke / mist tint
    float scale;            // relative effect size multiplier
    float spin_rate;        // ring / seal rotation speed (rad/s)
    float plume_lift;       // vertical plume height multiplier
};

inline constexpr TurboCharStyle kTurboCharStyle[16] = {
    // ---- Base classes (0..7)
    // 0: Warrior — blazing magma orange-crimson
    {"Warrior",   0, false, false, 0,  0, 4,  9,
     {1.00f, 0.92f, 0.64f}, {1.00f, 0.42f, 0.08f}, {0.96f, 0.16f, 0.06f}, {1.00f, 0.68f, 0.18f}, {0.88f, 0.30f, 0.10f},
     1.06f,  1.15f, 1.05f},
    // 1: Valkyrie — glacial cyan-ice & pale gold
    {"Valkyrie",  1, false, false, 1,  1, 5, 10,
     {0.90f, 0.98f, 1.00f}, {0.36f, 0.86f, 1.00f}, {1.00f, 0.90f, 0.56f}, {0.68f, 0.94f, 1.00f}, {0.58f, 0.86f, 0.98f},
     1.08f, -1.05f, 1.22f},
    // 2: Wizard — arcane sunburst gold & royal violet (mono slash 12 tinted arcane gold/violet)
    {"Wizard",    2, false, false, 2, 12, 6, 10,
     {1.00f, 0.96f, 0.78f}, {1.00f, 0.82f, 0.24f}, {0.62f, 0.28f, 1.00f}, {0.84f, 0.56f, 1.00f}, {0.64f, 0.42f, 0.92f},
     1.12f,  1.28f, 1.15f},
    // 3: Archer — sylvan emerald & spring gold
    {"Archer",    3, false, false, 3,  3, 6, 10,
     {0.92f, 1.00f, 0.72f}, {0.24f, 0.96f, 0.44f}, {0.96f, 0.88f, 0.28f}, {0.52f, 1.00f, 0.64f}, {0.30f, 0.80f, 0.42f},
     1.04f, -1.45f, 1.08f},
    // 4: Dwarf — tectonic deep molten orange & lava amber
    {"Dwarf",     4, false, false, 4,  0, 4,  9,
     {1.00f, 0.88f, 0.52f}, {1.00f, 0.36f, 0.05f}, {0.96f, 0.62f, 0.10f}, {0.88f, 0.22f, 0.04f}, {0.76f, 0.36f, 0.14f},
     1.14f,  0.78f, 0.88f},
    // 5: Knight — chrome steel-blue & radiant silver-white
    {"Knight",    5, false, false, 5,  2, 5, 10,
     {0.94f, 0.98f, 1.00f}, {0.44f, 0.76f, 1.00f}, {0.84f, 0.92f, 1.00f}, {0.96f, 0.88f, 0.56f}, {0.62f, 0.78f, 0.94f},
     1.10f, -0.92f, 1.08f},
    // 6: Sorceress — virulent venom emerald & mystic violet
    {"Sorceress", 6, false, false, 6,  3, 8,  9,
     {0.84f, 1.00f, 0.52f}, {0.28f, 0.96f, 0.24f}, {0.74f, 0.24f, 1.00f}, {0.46f, 1.00f, 0.58f}, {0.36f, 0.82f, 0.26f},
     1.12f,  1.32f, 1.12f},
    // 7: Jester — stylised dark-carnival comic gold, velvet magenta & theatrical cyan (NO realistic fire!)
    {"Jester",    7, false, true,  7, 12, 7, 11,
     {1.00f, 0.94f, 0.42f}, {1.00f, 0.80f, 0.16f}, {0.92f, 0.16f, 0.68f}, {0.14f, 0.82f, 0.94f}, {0.96f, 0.84f, 0.92f},
     1.08f, -1.75f, 1.16f},

    // ---- Alter-ego twins (8..15)
    // 8: Minotaur — deeper crimson-gold, wider scale, reversed spin, twin double ring
    {"Minotaur",  0, true,  false, 0,  0, 4,  9,
     {1.00f, 0.86f, 0.44f}, {0.96f, 0.16f, 0.06f}, {1.00f, 0.72f, 0.14f}, {1.00f, 0.54f, 0.10f}, {0.80f, 0.18f, 0.08f},
     1.20f, -1.28f, 1.12f},
    // 9: Falconess — radiant sky-azure & sun-gold, high lift, twin seal
    {"Falconess", 1, true,  false, 1,  1, 5, 10,
     {1.00f, 0.98f, 0.80f}, {0.22f, 0.74f, 1.00f}, {1.00f, 0.80f, 0.18f}, {1.00f, 0.88f, 0.34f}, {0.54f, 0.84f, 1.00f},
     1.12f,  1.24f, 1.34f},
    // 10: Jackal — pharaoh gold & mystic teal, counter-spin twin seal
    {"Jackal",    2, true,  false, 2, 12, 6, 10,
     {1.00f, 0.94f, 0.64f}, {1.00f, 0.74f, 0.14f}, {0.14f, 0.92f, 0.86f}, {0.18f, 0.96f, 0.88f}, {0.28f, 0.78f, 0.74f},
     1.16f, -1.38f, 1.18f},
    // 11: Tigress — wild amber-orange & jungle emerald, fast twin spin
    {"Tigress",   3, true,  false, 3,  3, 6, 10,
     {1.00f, 0.94f, 0.60f}, {1.00f, 0.56f, 0.10f}, {0.22f, 0.96f, 0.48f}, {0.30f, 1.00f, 0.54f}, {0.88f, 0.54f, 0.18f},
     1.08f,  1.72f, 1.10f},
    // 12: Ogre — colossal volcanic red-orange & antique gold, giant scale 1.24
    {"Ogre",      4, true,  false, 4,  0, 4,  9,
     {1.00f, 0.84f, 0.44f}, {0.98f, 0.24f, 0.06f}, {0.96f, 0.74f, 0.24f}, {1.00f, 0.68f, 0.18f}, {0.74f, 0.26f, 0.10f},
     1.24f, -0.68f, 0.96f},
    // 13: Unicorn — prismatic lavender-violet & bright cyan-silver, radiant twin halo
    {"Unicorn",   5, true,  false, 5,  2, 5, 10,
     {0.96f, 0.94f, 1.00f}, {0.76f, 0.46f, 1.00f}, {0.46f, 0.94f, 1.00f}, {0.54f, 0.96f, 1.00f}, {0.74f, 0.62f, 1.00f},
     1.15f,  1.08f, 1.22f},
    // 14: Medusa — acid chartreuse & dark amethyst, twin venom spiral
    {"Medusa",    6, true,  false, 6,  3, 8,  9,
     {0.92f, 1.00f, 0.42f}, {0.66f, 1.00f, 0.12f}, {0.56f, 0.16f, 0.94f}, {0.68f, 0.24f, 1.00f}, {0.54f, 0.88f, 0.16f},
     1.16f, -1.42f, 1.08f},
    // 15: Hyena — chaotic dark-carnival tangerine, crimson-magenta & turquoise-cyan twin cartoon pop!
    {"Hyena",     7, true,  true,  7, 12, 7, 11,
     {1.00f, 0.90f, 0.38f}, {0.98f, 0.44f, 0.08f}, {0.90f, 0.12f, 0.72f}, {0.12f, 0.86f, 0.94f}, {0.96f, 0.76f, 0.58f},
     1.12f,  1.95f, 1.14f},
};

inline const TurboCharStyle& turbo_char_style(int8_t char_kind) {
    const int idx = (char_kind >= 0 && char_kind < 16) ? static_cast<int>(char_kind) : 0;
    return kTurboCharStyle[idx];
}

struct TurboSite {
    uint64_t key = 0;               // stable across frames for decals, pulses, rate accumulators
    uint32_t node = 0;              // hero MBNode (0 if synthetic)
    TurboKind kind = TurboKind::RageAura;
    uint8_t tier = 0;               // 0..3 (rage 1=30/2=60/3=100; turbo 1=A/2=B/3=C; transform 1=grow/2=shrink/3=pojo)
    int8_t hero_slot = -1;          // 0..3 player index
    int8_t char_kind = -1;          // 0..15 exact character kind (0..7 base, 8..15 alter-ego twin)
    int8_t partner_slot = -1;       // -1 or 0..3 for Team Combos
    bool onset = false;             // true on first frame or threshold/hit flare
    bool lingering = false;         // true during smooth post-action afterglow tail
    float pos[3] = {};              // world centre (torso / impact)
    float feet[3] = {};             // world floor position
    float partner_pos[3] = {};      // world centre of combo partner (when partner_slot >= 0)
    float vel[3] = {};              // world velocity / attack travel vector (units/s)
    float heading = 0.0f;           // hero facing yaw (rad; fwd = (sin, 0, cos))
    float radius = 4.0f;            // world effect radius
    float age = 0.0f;               // seconds since onset
    float phase = 0.0f;             // normalised 0..1 life progress
    float intensity = 1.0f;         // 0..1.5 current visual energy envelope
};

class TurboFxTracker {
public:
    static constexpr uint32_t kPlayersAddr = 0x8021E3F0u;
    static constexpr uint32_t kPlayerStride = 0x964u;
    static constexpr size_t kMaxSites = 24u;

    TurboFxTracker() {
        sites_.reserve(kMaxSites + 8u);
        tracks_.reserve(32u);
    }

    // Master switch: GDL_SCENE_TURBO_FX=0 disables cleanly (default ON).
    static bool enabled_env() {
        static const bool on = [] {
            const char* e = std::getenv("GDL_SCENE_TURBO_FX");
            return !(e && (e[0] == '0' || e[0] == 'f' || e[0] == 'F'));
        }();
        return on;
    }

    // Offline preview switch (default unset/empty = off):
    //   GDL_SCENE_TURBO_FX_FORCE=<kind>:<char_kind>[:<age>]
    //   kind: aura30|aura60|aura100|turboa(a)|turbob(b)|turboc(c)|combo_setup|combo|combo_finisher|
    //         breath_fire|breath_elec|breath_acid|hammer|supershot|gauntlet_elec|gauntlet_acid|
    //         fshield|lshield|reflect|invuln|invuln_gold|revive|phoenix|speed|growth|shrink|pojo
    //   char_kind: 0..15 (0=Warrior..7=Jester, 8=Minotaur..15=Hyena)
    //   age: optional fixed age in seconds (omit to animate across warm-up frames at 0.033s/frame)
    struct ForceSpec {
        bool active = false;
        TurboKind kind = TurboKind::TurboC;
        uint8_t tier = 3;
        int8_t char_kind = 0;
        float fixed_age = -1.0f;
    };

    static ForceSpec force_spec() {
        static const ForceSpec spec = [] {
            ForceSpec s;
            const char* e = std::getenv("GDL_SCENE_TURBO_FX_FORCE");
            if (!e || !*e || (e[0] == '0' && e[1] == '\0')) return s;
            std::string str(e);
            for (char& c : str) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            std::vector<std::string> parts;
            size_t start = 0;
            while (start <= str.size()) {
                const size_t col = str.find(':', start);
                if (col == std::string::npos) { parts.push_back(str.substr(start)); break; }
                parts.push_back(str.substr(start, col - start));
                start = col + 1;
            }
            if (parts.empty()) return s;
            const auto& p0 = parts[0];
            bool matched = true;
            if      (p0 == "aura30")                      { s.kind = TurboKind::RageAura;        s.tier = 1; }
            else if (p0 == "aura60")                      { s.kind = TurboKind::RageAura;        s.tier = 2; }
            else if (p0 == "aura100")                     { s.kind = TurboKind::RageAura;        s.tier = 3; }
            else if (p0 == "turboa" || p0 == "a")         { s.kind = TurboKind::TurboA;          s.tier = 1; }
            else if (p0 == "turbob" || p0 == "b")         { s.kind = TurboKind::TurboB;          s.tier = 2; }
            else if (p0 == "turboc" || p0 == "c")         { s.kind = TurboKind::TurboC;          s.tier = 3; }
            else if (p0 == "combo_setup")                 { s.kind = TurboKind::ComboSetup;      s.tier = 2; }
            else if (p0 == "combo")                       { s.kind = TurboKind::ComboActive;     s.tier = 2; }
            else if (p0 == "combo_finisher")              { s.kind = TurboKind::ComboFinisher;   s.tier = 3; }
            else if (p0 == "breath_fire")                 { s.kind = TurboKind::BreathFire;      s.tier = 2; }
            else if (p0 == "breath_elec")                 { s.kind = TurboKind::BreathElec;      s.tier = 2; }
            else if (p0 == "breath_acid")                 { s.kind = TurboKind::BreathAcid;      s.tier = 2; }
            else if (p0 == "hammer")                      { s.kind = TurboKind::HammerChop;      s.tier = 2; }
            else if (p0 == "supershot")                   { s.kind = TurboKind::SuperShot;       s.tier = 2; }
            else if (p0 == "gauntlet_elec")               { s.kind = TurboKind::GauntletElec;    s.tier = 2; }
            else if (p0 == "gauntlet_acid")               { s.kind = TurboKind::GauntletAcid;    s.tier = 2; }
            else if (p0 == "fshield")                     { s.kind = TurboKind::FireShield;      s.tier = 2; }
            else if (p0 == "lshield")                     { s.kind = TurboKind::LightShield;     s.tier = 2; }
            else if (p0 == "reflect")                     { s.kind = TurboKind::ReflectArmor;    s.tier = 2; }
            else if (p0 == "invuln")                      { s.kind = TurboKind::Invuln;          s.tier = 1; }
            else if (p0 == "invuln_gold")                 { s.kind = TurboKind::InvulnGold;      s.tier = 2; }
            else if (p0 == "revive")                      { s.kind = TurboKind::AntiDeathRevive; s.tier = 3; }
            else if (p0 == "phoenix")                     { s.kind = TurboKind::Phoenix;         s.tier = 1; }
            else if (p0 == "speed")                       { s.kind = TurboKind::SpeedBoost;      s.tier = 1; }
            else if (p0 == "growth")                      { s.kind = TurboKind::TransformBurst;  s.tier = 1; }
            else if (p0 == "shrink")                      { s.kind = TurboKind::TransformBurst;  s.tier = 2; }
            else if (p0 == "pojo")                        { s.kind = TurboKind::TransformBurst;  s.tier = 3; }
            else                                          { matched = false; }
            if (!matched) return s;
            s.active = true;
            if (parts.size() >= 2 && !parts[1].empty()) {
                s.char_kind = static_cast<int8_t>(std::clamp(std::atoi(parts[1].c_str()), 0, 15));
            }
            if (parts.size() >= 3 && !parts[2].empty()) {
                s.fixed_age = std::max(0.0f, static_cast<float>(std::atof(parts[2].c_str())));
            }
            return s;
        }();
        return spec;
    }

    void clear() {
        sites_.clear();
        tracks_.clear();
        for (auto& h : hero_hist_) h = HeroHist{};
        last_time_ = -1.0e9f;
        frame_ = 0;
    }

    void update(const gdl::scene::GuestRam& ram, const gdl::scene::SceneFrame& f, float now, bool allow) {
        (void)ram;
        sites_.clear();
        ++frame_;
        if (!allow || !enabled_env() || (f.state.game_state != 0x400Fu && f.state.game_state != 0x400Bu)) {
            if (!allow || now < last_time_ - 1.0f || now > last_time_ + 2.0f) {
                tracks_.clear();
                for (auto& h : hero_hist_) h = HeroHist{};
            }
            last_time_ = now;
            return;
        }

        float dt = 0.0f;
        if (last_time_ > -1.0e8f) {
            const float d = now - last_time_;
            if (d < -0.5f || d > 2.0f) {
                tracks_.clear();
                for (auto& h : hero_hist_) h = HeroHist{};
            } else {
                dt = std::clamp(d, 0.0f, 0.1f);
            }
        }
        last_time_ = now;

        // 0. Diagnostic forced preview site for offline contact-sheet verification
        const ForceSpec fs = force_spec();
        if (fs.active) {
            emit_forced_site(f, fs);
            return;
        }

        // 1. Inspect all 4 heroes directly from SceneFrame::heroes[0..3] (zero-overhead, catches drawless moves too)
        if (f.heroes_valid) {
            for (int p = 0; p < 4; ++p) {
                const gdl::scene::SceneHero& h = f.heroes[p];
                HeroHist& hh = hero_hist_[p];
                if (!h.present) {
                    hh.valid = false;
                    continue;
                }

                float feet[3] = {h.feet[0], h.feet[1], h.feet[2]};
                float centre[3] = {h.centre[0], h.centre[1], h.centre[2]};
                const bool feet_ok = std::isfinite(feet[0]) && std::isfinite(feet[1]) && std::isfinite(feet[2]);
                const bool centre_ok = std::isfinite(centre[0]) && std::isfinite(centre[1]) && std::isfinite(centre[2]);
                if (!feet_ok && !centre_ok) {
                    hh.valid = false;
                    continue;
                }
                if (!feet_ok) { feet[0] = centre[0]; feet[1] = centre[1] - 3.6f; feet[2] = centre[2]; }
                if (!centre_ok) { centre[0] = feet[0]; centre[1] = feet[1] + 2.8f; centre[2] = feet[2]; }
                const float heading = std::isfinite(h.heading) ? h.heading : 0.0f;
                const float fx = std::sin(heading);
                const float fz = std::cos(heading);

                // Track hero movement velocity for SpeedBoost & directional sweeps
                if (hh.valid && dt > 1e-4f) {
                    const float dx = feet[0] - hh.prev_feet[0];
                    const float dy = feet[1] - hh.prev_feet[1];
                    const float dz = feet[2] - hh.prev_feet[2];
                    if (dx * dx + dy * dy + dz * dz < 400.0f) {
                        const float a = std::min(1.0f, dt / 0.06f);
                        hh.vel[0] += (dx / dt - hh.vel[0]) * a;
                        hh.vel[1] += (dy / dt - hh.vel[1]) * a;
                        hh.vel[2] += (dz / dt - hh.vel[2]) * a;
                    } else {
                        hh.vel[0] = hh.vel[1] = hh.vel[2] = 0.0f;
                    }
                } else if (!hh.valid) {
                    hh.vel[0] = hh.vel[1] = hh.vel[2] = 0.0f;
                }
                const float speed_xz = std::sqrt(hh.vel[0] * hh.vel[0] + hh.vel[2] * hh.vel[2]);

                const int8_t slot = static_cast<int8_t>(p);
                const int8_t ckind = resolve_char_kind(h);
                const int8_t partner = resolve_partner_slot(f, h, p);
                float ppos[3] = {centre[0] + fx * 4.5f, centre[1], centre[2] + fz * 4.5f};
                if (partner >= 0 && partner < 4 && f.heroes[partner].present &&
                    std::isfinite(f.heroes[partner].centre[0]) && std::isfinite(f.heroes[partner].centre[1]) &&
                    std::isfinite(f.heroes[partner].centre[2])) {
                    ppos[0] = f.heroes[partner].centre[0];
                    ppos[1] = f.heroes[partner].centre[1];
                    ppos[2] = f.heroes[partner].centre[2];
                }

                const bool took_hit = hh.valid &&
                    ((hh.prev_health - h.health > 1.0f) ||
                     (h.hit_damage > 1.0f && h.hit_damage > hh.prev_hit_damage));

                // ---- A. Combat actions (Turbo A/B/C, Team Combos, Breaths, Hammer, Super Shot, Boss Gauntlets)
                const int32_t act = h.action;
                const int32_t prev_act = hh.valid ? hh.prev_action : -1;

                if (is_turbo_a_action(act)) {
                    const bool is_athrow = (act == 0x43 || act == 0x44);
                    const bool prev_is_athrow = (prev_act == 0x43 || prev_act == 0x44);
                    const bool fresh_swing = !is_turbo_a_action(prev_act) || (is_athrow != prev_is_athrow);
                    const float vel[3] = {fx * (is_athrow ? 24.0f : 10.0f), 0.0f, fz * (is_athrow ? 24.0f : 10.0f)};
                    const float rad = is_athrow ? 8.5f : 5.6f;
                    touch_track(TurboKind::TurboA, 1u, slot, ckind, -1, h.node, centre, feet, ppos, vel,
                                heading, rad, now, fresh_swing, /*flare_onset=*/false, 0.0f, true);
                } else if (act == 0x45) {
                    const bool fresh_swing = (prev_act != 0x45);
                    const float vel[3] = {fx * 12.0f, 0.0f, fz * 12.0f};
                    touch_track(TurboKind::TurboB, 2u, slot, ckind, -1, h.node, centre, feet, ppos, vel,
                                heading, 9.5f, now, fresh_swing, false, 0.0f, true);
                } else if (act == 0x46) {
                    const bool fresh_swing = (prev_act != 0x46);
                    const float vel[3] = {fx * 8.0f, 0.0f, fz * 8.0f};
                    touch_track(TurboKind::TurboC, 3u, slot, ckind, -1, h.node, centre, feet, ppos, vel,
                                heading, 15.5f, now, fresh_swing, false, 0.0f, true);
                } else if (act >= 0x47 && act <= 0x49) {
                    const bool fresh = !(prev_act >= 0x47 && prev_act <= 0x49);
                    touch_track(TurboKind::ComboSetup, 2u, slot, ckind, partner, h.node, centre, feet, ppos, hh.vel,
                                heading, 6.5f, now, fresh, false, 0.0f, true);
                } else if (act == 0x71 || act == 0x77) {
                    const bool fresh = (prev_act != act);
                    touch_track(TurboKind::ComboFinisher, 3u, slot, ckind, partner, h.node, centre, feet, ppos, hh.vel,
                                heading, 16.0f, now, fresh, false, 0.0f, true);
                } else if (is_combo_active_action(act)) {
                    const bool fresh = !is_combo_active_action(prev_act);
                    touch_track(TurboKind::ComboActive, 2u, slot, ckind, partner, h.node, centre, feet, ppos, hh.vel,
                                heading, 9.0f, now, fresh, false, 0.0f, true);
                } else if (act >= 0x50 && act <= 0x52) {
                    const bool fresh = !(prev_act >= 0x50 && prev_act <= 0x52);
                    const float vel[3] = {fx * 28.0f, 0.0f, fz * 28.0f};
                    touch_track(TurboKind::SuperShot, 2u, slot, ckind, -1, h.node, centre, feet, ppos, vel,
                                heading, 7.2f, now, fresh, false, 0.0f, true);
                } else if (act == 0x53 || act == 0x54) {
                    TurboKind bk = TurboKind::BreathFire;
                    if (h.weapon_flags & (0x40u | 0x2000u)) bk = TurboKind::BreathElec;
                    else if (h.weapon_flags & 0x20u) bk = TurboKind::BreathAcid;
                    else if (h.weapon_flags & (0x10u | 0x1000u | 0x400u)) bk = TurboKind::BreathFire;
                    const bool fresh = !(prev_act == 0x53 || prev_act == 0x54);
                    const float vel[3] = {fx * 18.0f, 0.0f, fz * 18.0f};
                    touch_track(bk, 2u, slot, ckind, -1, h.node, centre, feet, ppos, vel,
                                heading, 10.5f, now, fresh, false, 0.0f, true);
                } else if (act == 0x55 || act == 0x56) {
                    const bool fresh = !(prev_act == 0x55 || prev_act == 0x56);
                    const float vel[3] = {fx * 6.0f, 0.0f, fz * 6.0f};
                    touch_track(TurboKind::HammerChop, 2u, slot, ckind, -1, h.node, centre, feet, ppos, vel,
                                heading, 11.5f, now, fresh, false, 0.0f, true);
                } else if (act == 0x57 || act == 0x58) {
                    const bool fresh = !(prev_act == 0x57 || prev_act == 0x58);
                    const float vel[3] = {fx * 24.0f, 0.0f, fz * 24.0f};
                    touch_track(TurboKind::GauntletElec, 2u, slot, ckind, -1, h.node, centre, feet, ppos, vel,
                                heading, 8.0f, now, fresh, false, 0.0f, true);
                } else if (act == 0x59 || act == 0x5A) {
                    const bool fresh = !(prev_act == 0x59 || prev_act == 0x5A);
                    const float vel[3] = {fx * 24.0f, 0.0f, fz * 24.0f};
                    touch_track(TurboKind::GauntletAcid, 2u, slot, ckind, -1, h.node, centre, feet, ppos, vel,
                                heading, 8.0f, now, fresh, false, 0.0f, true);
                }

                // Partner combo landing shockwave: hero was in active combo flight (0x6F..0x7A) and just landed/exited
                if (hh.valid && is_combo_active_action(hh.prev_action) && !is_combo_any_flight(act)) {
                    const float zero_v[3] = {0.0f, 0.0f, 0.0f};
                    touch_track(TurboKind::ComboFinisher, 3u, slot, ckind, hh.prev_partner, h.node,
                                centre, feet, ppos, zero_v, heading, 13.5f, now,
                                /*force_new=*/true, /*flare_onset=*/true, /*oneshot_life=*/1.10f, /*follow_hero=*/false);
                }

                // ---- B. Rage Aura (always active at rage >= 29.5 while not mid-TurboC; onset pulses on 30/60/100 crossings)
                const uint8_t rage_tier = (h.rage >= 99.5f) ? 3u : (h.rage >= 59.5f) ? 2u : (h.rage >= 29.5f) ? 1u : 0u;
                if (rage_tier > 0u && act != 0x46) {
                    const bool crossed_up = hh.valid && (rage_tier > hh.prev_rage_tier);
                    const float aura_rad = (rage_tier == 3u) ? 5.2f : (rage_tier == 2u) ? 4.4f : 3.7f;
                    touch_track(TurboKind::RageAura, rage_tier, slot, ckind, -1, h.node, centre, feet, ppos, hh.vel,
                                heading, aura_rad, now, /*force_new=*/false, /*flare_onset=*/crossed_up, 0.0f, true);
                }

                // ---- C. Active Power-Ups (flags_f8, weapon_flags, power_kind)
                if (h.flags_f8 & 0x200000u) {
                    const bool activated = hh.valid && !(hh.prev_flags_f8 & 0x200000u);
                    touch_track(TurboKind::FireShield, 2u, slot, ckind, -1, h.node, centre, feet, ppos, hh.vel,
                                heading, 5.2f, now, false, activated || took_hit, 0.0f, true);
                }
                if (h.flags_f8 & 0x400000u) {
                    const bool activated = hh.valid && !(hh.prev_flags_f8 & 0x400000u);
                    touch_track(TurboKind::LightShield, 2u, slot, ckind, -1, h.node, centre, feet, ppos, hh.vel,
                                heading, 5.2f, now, false, activated || took_hit, 0.0f, true);
                }
                if (h.flags_f8 & 0x20000u) {
                    const bool activated = hh.valid && !(hh.prev_flags_f8 & 0x20000u);
                    touch_track(TurboKind::ReflectArmor, 2u, slot, ckind, -1, h.node, centre, feet, ppos, hh.vel,
                                heading, 4.6f, now, false, activated || took_hit, 0.0f, true);
                }
                if ((h.flags_f8 & 0x110000u) == 0x110000u) {
                    const bool activated = hh.valid && ((hh.prev_flags_f8 & 0x110000u) != 0x110000u);
                    touch_track(TurboKind::InvulnGold, 2u, slot, ckind, -1, h.node, centre, feet, ppos, hh.vel,
                                heading, 4.8f, now, false, activated, 0.0f, true);
                } else if (h.flags_f8 & 0x10000u) {
                    const bool activated = hh.valid && !(hh.prev_flags_f8 & 0x10000u);
                    touch_track(TurboKind::Invuln, 1u, slot, ckind, -1, h.node, centre, feet, ppos, hh.vel,
                                heading, 4.4f, now, false, activated, 0.0f, true);
                }

                // Anti-Death Revive: falling edge of flags_f8 & 0x80000 while hero is alive
                if (hh.valid && (hh.prev_flags_f8 & 0x80000u) && !(h.flags_f8 & 0x80000u) &&
                    h.health > 0.5f && h.state != 0) {
                    const float zero_v[3] = {0.0f, 0.0f, 0.0f};
                    touch_track(TurboKind::AntiDeathRevive, 3u, slot, ckind, -1, h.node, centre, feet, ppos, zero_v,
                                heading, 12.0f, now, /*force_new=*/true, /*flare_onset=*/true, /*oneshot_life=*/1.20f, true);
                }

                // Phoenix / Class Familiar
                if (h.weapon_flags & 0x80u) {
                    const bool activated = hh.valid && !(hh.prev_weapon_flags & 0x80u);
                    touch_track(TurboKind::Phoenix, 1u, slot, ckind, -1, h.node, centre, feet, ppos, hh.vel,
                                heading, 4.6f, now, false, activated, 0.0f, true);
                }

                // Extra Speed (weapon_flags & 0x10000 or timed power_kind == 7) while moving
                if (((h.weapon_flags & 0x10000u) || has_power_kind(h, 7)) && speed_xz > 3.5f) {
                    touch_track(TurboKind::SpeedBoost, 1u, slot, ckind, -1, h.node, centre, feet, ppos, hh.vel,
                                heading, 4.2f, now, false, false, 0.0f, true);
                }

                // Growth (0x100) / Shrink (0x200) / Pojo (0x400) rising edge transformation burst
                if (hh.valid) {
                    const uint32_t tf_rise = (h.weapon_flags & ~hh.prev_weapon_flags) & (0x100u | 0x200u | 0x400u);
                    if (tf_rise) {
                        const uint8_t tf_tier = (tf_rise & 0x400u) ? 3u : (tf_rise & 0x200u) ? 2u : 1u;
                        const float zero_v[3] = {0.0f, 0.0f, 0.0f};
                        touch_track(TurboKind::TransformBurst, tf_tier, slot, ckind, -1, h.node, centre, feet, ppos,
                                    zero_v, heading, 6.5f, now, /*force_new=*/true, /*flare_onset=*/true,
                                    /*oneshot_life=*/0.95f, true);
                    }
                }

                // Update per-hero history
                hh.prev_action = act;
                hh.prev_rage = h.rage;
                hh.prev_rage_tier = rage_tier;
                hh.prev_flags_f8 = h.flags_f8;
                hh.prev_weapon_flags = h.weapon_flags;
                hh.prev_health = h.health;
                hh.prev_hit_damage = h.hit_damage;
                hh.prev_feet[0] = feet[0];
                hh.prev_feet[1] = feet[1];
                hh.prev_feet[2] = feet[2];
                hh.prev_partner = partner;
                hh.valid = true;
            }
        }

        // 2. Advance one-shot tracks (following hero if requested) & emit active/lingering TurboSites
        for (size_t i = 0; i < tracks_.size();) {
            Track& tr = tracks_[i];
            if (tr.oneshot_life > 0.0f) {
                const float age = now - tr.born;
                if (age <= tr.oneshot_life) {
                    if (tr.follow_hero && tr.hero_slot >= 0 && tr.hero_slot < 4 && f.heroes_valid &&
                        f.heroes[tr.hero_slot].present) {
                        const auto& h = f.heroes[tr.hero_slot];
                        if (std::isfinite(h.centre[0]) && std::isfinite(h.centre[1]) && std::isfinite(h.centre[2])) {
                            tr.pos[0] = h.centre[0]; tr.pos[1] = h.centre[1]; tr.pos[2] = h.centre[2];
                        }
                        if (std::isfinite(h.feet[0]) && std::isfinite(h.feet[1]) && std::isfinite(h.feet[2])) {
                            tr.feet[0] = h.feet[0]; tr.feet[1] = h.feet[1]; tr.feet[2] = h.feet[2];
                        }
                        if (std::isfinite(h.heading)) tr.heading = h.heading;
                    }
                    tr.last_active = now;
                    tr.seen_frame = frame_;
                }
            }

            const bool active_now = (tr.seen_frame == frame_);
            const float tail = tail_duration(tr.kind);
            const float gone = std::max(0.0f, now - tr.last_active);
            if (!active_now && gone > tail) {
                tracks_[i] = tracks_.back();
                tracks_.pop_back();
                continue;
            }

            const float age = std::max(0.0f, now - tr.born);
            const float nom_life = tr.oneshot_life > 0.0f ? tr.oneshot_life : nominal_life(tr.kind);

            TurboSite ts;
            ts.key = tr.key;
            ts.node = tr.node;
            ts.kind = tr.kind;
            ts.tier = tr.tier;
            ts.hero_slot = tr.hero_slot;
            ts.char_kind = tr.char_kind;
            ts.partner_slot = tr.partner_slot;
            ts.onset = active_now && tr.onset;
            ts.lingering = !active_now;
            for (int k = 0; k < 3; ++k) {
                ts.pos[k] = tr.pos[k];
                ts.feet[k] = tr.feet[k];
                ts.partner_pos[k] = tr.partner_pos[k];
                ts.vel[k] = tr.vel[k];
            }
            ts.heading = tr.heading;
            ts.radius = tr.radius;
            ts.age = age;
            ts.phase = std::clamp(age / std::max(nom_life, 0.05f), 0.0f, 1.0f);

            float env = compute_envelope(tr.kind, tr.tier, age, nom_life);
            if (!active_now) {
                const float k = 1.0f - std::clamp(gone / std::max(tail, 0.05f), 0.0f, 1.0f);
                env *= k * k;
            }
            ts.intensity = std::clamp(env, 0.0f, 1.5f);
            if (ts.intensity > 0.02f) sites_.push_back(ts);

            tr.onset = false;
            ++i;
        }

        // 3. Cap cleanly to kMaxSites (24), prioritising combat attacks over ambient auras
        if (sites_.size() > kMaxSites) {
            std::stable_sort(sites_.begin(), sites_.end(), [](const TurboSite& a, const TurboSite& b) {
                const int pa = site_priority(a.kind);
                const int pb = site_priority(b.kind);
                if (pa != pb) return pa > pb;
                if (a.lingering != b.lingering) return !a.lingering;
                return a.intensity > b.intensity;
            });
            sites_.resize(kMaxSites);
        }
    }

    const std::vector<TurboSite>& sites() const { return sites_; }
    bool any() const { return !sites_.empty(); }

private:
    struct HeroHist {
        bool valid = false;
        int32_t prev_action = 0;
        float prev_rage = 0.0f;
        uint8_t prev_rage_tier = 0;
        uint32_t prev_flags_f8 = 0;
        uint32_t prev_weapon_flags = 0;
        float prev_health = 0.0f;
        float prev_hit_damage = 0.0f;
        float prev_feet[3] = {};
        float vel[3] = {};
        int8_t prev_partner = -1;
    };

    struct Track {
        uint64_t key = 0;
        uint32_t node = 0;
        TurboKind kind = TurboKind::RageAura;
        uint8_t tier = 0;
        int8_t hero_slot = -1;
        int8_t char_kind = 0;
        int8_t partner_slot = -1;
        float pos[3] = {}, feet[3] = {}, partner_pos[3] = {}, vel[3] = {};
        float heading = 0.0f;
        float radius = 4.0f;
        float born = 0.0f;
        float last_active = 0.0f;
        float oneshot_life = 0.0f;
        uint32_t seen_frame = 0;
        bool onset = false;
        bool follow_hero = true;
    };

    static bool is_turbo_a_action(int32_t a) {
        return a >= 0x3D && a <= 0x44;
    }

    static bool is_combo_active_action(int32_t a) {
        return a >= 0x6F && a <= 0x7A && a != 0x71 && a != 0x77;
    }

    static bool is_combo_any_flight(int32_t a) {
        return a >= 0x6F && a <= 0x7A;
    }

    static int8_t resolve_char_kind(const gdl::scene::SceneHero& h) {
        if (h.character >= 0 && h.character < 16) return h.character;
        if (h.kind >= 0 && h.kind < 16) return h.kind;
        return 0;
    }

    static bool has_power_kind(const gdl::scene::SceneHero& h, int32_t pk) {
        for (int k = 0; k < 10; ++k) {
            if (h.power_kind[k] == pk) return true;
        }
        return false;
    }

    static int8_t resolve_partner_slot(const gdl::scene::SceneFrame& f, const gdl::scene::SceneHero& h, int self_slot) {
        for (const uint32_t link : {h.partner, h.partner_new}) {
            if (link < kPlayersAddr || link >= kPlayersAddr + 4u * kPlayerStride) continue;
            if ((link - kPlayersAddr) % kPlayerStride != 0u) continue;
            const int idx = static_cast<int>((link - kPlayersAddr) / kPlayerStride);
            if (idx != self_slot && idx >= 0 && idx < 4 && f.heroes[idx].present) return static_cast<int8_t>(idx);
        }
        // Fallback during active team combo if partner link already cleared mid-throw: pick nearest partner in combo
        if ((h.action >= 0x47 && h.action <= 0x49) || (h.action >= 0x6F && h.action <= 0x7A)) {
            int8_t best = -1;
            float best_d2 = 576.0f; // 24u max search radius
            for (int pass = 0; pass < 2 && best < 0; ++pass) {
                for (int q = 0; q < 4; ++q) {
                    if (q == self_slot || !f.heroes[q].present) continue;
                    const auto& b = f.heroes[q];
                    if (pass == 0 && !((b.action >= 0x47 && b.action <= 0x49) || (b.action >= 0x6F && b.action <= 0x7A))) continue;
                    const float dx = b.centre[0] - h.centre[0];
                    const float dz = b.centre[2] - h.centre[2];
                    const float d2 = dx * dx + dz * dz;
                    if (d2 < best_d2) { best_d2 = d2; best = static_cast<int8_t>(q); }
                }
            }
            return best;
        }
        return -1;
    }

    static float tail_duration(TurboKind k) {
        switch (k) {
            case TurboKind::TurboA:          return 0.35f;
            case TurboKind::TurboB:          return 0.65f;
            case TurboKind::TurboC:          return 1.15f;
            case TurboKind::ComboFinisher:   return 1.10f;
            case TurboKind::HammerChop:      return 0.70f;
            case TurboKind::ComboSetup:      return 0.25f;
            case TurboKind::ComboActive:     return 0.35f;
            case TurboKind::BreathFire:
            case TurboKind::BreathElec:
            case TurboKind::BreathAcid:      return 0.45f;
            case TurboKind::SuperShot:
            case TurboKind::GauntletElec:
            case TurboKind::GauntletAcid:    return 0.40f;
            case TurboKind::AntiDeathRevive: return 0.15f;
            case TurboKind::TransformBurst:  return 0.15f;
            default:                         return 0.22f; // ambient auras & shields fade cleanly
        }
    }

    static float nominal_life(TurboKind k) {
        switch (k) {
            case TurboKind::TurboA:          return 0.52f;
            case TurboKind::TurboB:          return 0.95f;
            case TurboKind::TurboC:          return 1.65f;
            case TurboKind::ComboSetup:      return 1.20f;
            case TurboKind::ComboActive:     return 1.40f;
            case TurboKind::ComboFinisher:   return 1.50f;
            case TurboKind::BreathFire:
            case TurboKind::BreathElec:
            case TurboKind::BreathAcid:      return 1.10f;
            case TurboKind::HammerChop:      return 1.05f;
            case TurboKind::SuperShot:
            case TurboKind::GauntletElec:
            case TurboKind::GauntletAcid:    return 0.75f;
            case TurboKind::AntiDeathRevive: return 1.20f;
            case TurboKind::TransformBurst:  return 0.95f;
            default:                         return 2.00f;
        }
    }

    static float compute_envelope(TurboKind k, uint8_t tier, float age, float nom_life) {
        switch (k) {
            case TurboKind::TurboA: {
                const float rise = std::clamp((age + 0.02f) / 0.05f, 0.0f, 1.0f);
                return rise * (0.35f + 0.95f * std::exp(-age * 2.2f));
            }
            case TurboKind::TurboB: {
                const float rise = std::clamp((age + 0.02f) / 0.07f, 0.0f, 1.0f);
                return rise * (0.38f + 1.02f * std::exp(-age * 1.45f));
            }
            case TurboKind::TurboC:
            case TurboKind::ComboFinisher: {
                const float rise = std::clamp((age + 0.03f) / 0.09f, 0.0f, 1.0f);
                return rise * (0.32f + 1.15f * std::exp(-age * 1.05f));
            }
            case TurboKind::HammerChop: {
                const float rise = std::clamp((age + 0.02f) / 0.06f, 0.0f, 1.0f);
                return rise * (0.34f + 1.08f * std::exp(-age * 1.40f));
            }
            case TurboKind::BreathFire:
            case TurboKind::BreathElec:
            case TurboKind::BreathAcid:
            case TurboKind::SuperShot:
            case TurboKind::GauntletElec:
            case TurboKind::GauntletAcid: {
                const float rise = std::clamp((age + 0.02f) / 0.06f, 0.0f, 1.0f);
                return rise * (0.86f + 0.24f * std::sin(age * 14.0f));
            }
            case TurboKind::AntiDeathRevive: {
                const float t = std::clamp(age / std::max(nom_life, 0.1f), 0.0f, 1.0f);
                const float rise = std::clamp((age + 0.02f) / 0.07f, 0.0f, 1.0f);
                return rise * (1.0f - t) * (0.55f + 0.90f * std::exp(-age * 1.8f));
            }
            case TurboKind::TransformBurst: {
                const float t = std::clamp(age / std::max(nom_life, 0.1f), 0.0f, 1.0f);
                const float rise = std::clamp((age + 0.02f) / 0.06f, 0.0f, 1.0f);
                return rise * (1.0f - t * t) * 1.18f;
            }
            case TurboKind::RageAura: {
                const float base = (tier >= 3u) ? 1.08f : (tier == 2u) ? 0.86f : 0.66f;
                return base * (0.90f + 0.12f * std::sin(age * (5.0f + 1.8f * static_cast<float>(tier))));
            }
            default: {
                const float rise = std::clamp((age + 0.03f) / 0.14f, 0.0f, 1.0f);
                return rise * (0.92f + 0.10f * std::sin(age * 7.0f));
            }
        }
    }

    static int site_priority(TurboKind k) {
        switch (k) {
            case TurboKind::TurboC:
            case TurboKind::ComboFinisher:
            case TurboKind::AntiDeathRevive: return 4;
            case TurboKind::TurboB:
            case TurboKind::HammerChop:
            case TurboKind::ComboActive:
            case TurboKind::BreathFire:
            case TurboKind::BreathElec:
            case TurboKind::BreathAcid:      return 3;
            case TurboKind::TurboA:
            case TurboKind::ComboSetup:
            case TurboKind::SuperShot:
            case TurboKind::GauntletElec:
            case TurboKind::GauntletAcid:
            case TurboKind::TransformBurst:  return 2;
            case TurboKind::FireShield:
            case TurboKind::LightShield:
            case TurboKind::ReflectArmor:
            case TurboKind::InvulnGold:
            case TurboKind::Invuln:
            case TurboKind::Phoenix:
            case TurboKind::SpeedBoost:      return 1;
            case TurboKind::RageAura:
            default:                         return 0;
        }
    }

    Track* touch_track(TurboKind kind, uint8_t tier, int8_t hero_slot, int8_t char_kind, int8_t partner_slot,
                       uint32_t node, const float pos[3], const float feet[3], const float partner_pos[3],
                       const float vel[3], float heading, float radius, float now, bool force_new,
                       bool flare_onset, float oneshot_life, bool follow_hero) {
        Track* hit = nullptr;
        if (!force_new) {
            for (Track& t : tracks_) {
                if (t.hero_slot == hero_slot && t.kind == kind && t.oneshot_life <= 0.0f &&
                    (t.seen_frame + 1u >= frame_ || now - t.last_active < 0.08f)) {
                    hit = &t;
                    break;
                }
            }
        } else {
            // Keep at most 1 lingering sibling for the same (hero_slot, kind) so rapid swings never flood the pool
            int sibling_count = 0;
            size_t oldest_idx = tracks_.size();
            float oldest_born = 1e30f;
            for (size_t i = 0; i < tracks_.size(); ++i) {
                if (tracks_[i].hero_slot == hero_slot && tracks_[i].kind == kind) {
                    ++sibling_count;
                    if (tracks_[i].born < oldest_born) { oldest_born = tracks_[i].born; oldest_idx = i; }
                }
            }
            if (sibling_count >= 2 && oldest_idx < tracks_.size()) {
                tracks_[oldest_idx] = tracks_.back();
                tracks_.pop_back();
            }
        }

        const bool fresh = (hit == nullptr);
        if (!hit) {
            Track t;
            t.key = 0x5455524200000000ull ^ (static_cast<uint64_t>(++next_id_) << 10) ^
                    (static_cast<uint64_t>(kind) << 4) ^ static_cast<uint64_t>(hero_slot & 7);
            t.born = now;
            t.oneshot_life = oneshot_life;
            t.follow_hero = follow_hero;
            tracks_.push_back(t);
            hit = &tracks_.back();
        }
        hit->node = node;
        hit->kind = kind;
        hit->tier = tier;
        hit->hero_slot = hero_slot;
        hit->char_kind = char_kind;
        hit->partner_slot = partner_slot;
        for (int k = 0; k < 3; ++k) {
            hit->pos[k] = pos[k];
            hit->feet[k] = feet[k];
            hit->partner_pos[k] = partner_pos[k];
            hit->vel[k] = vel[k];
        }
        hit->heading = heading;
        hit->radius = radius;
        hit->last_active = now;
        hit->seen_frame = frame_;
        hit->onset = fresh || flare_onset;
        return hit;
    }

    void emit_forced_site(const gdl::scene::SceneFrame& f, const ForceSpec& fs) {
        float anchor[3] = {f.camera.target[0], f.camera.target[1], f.camera.target[2]};
        float feet[3] = {anchor[0], f.gore.has_floor ? f.gore.floor_y : anchor[1], anchor[2]};
        float heading = 0.0f;
        uint32_t node = 0;
        if (f.heroes_valid && f.heroes[0].present && std::isfinite(f.heroes[0].feet[0])) {
            for (int k = 0; k < 3; ++k) {
                anchor[k] = f.heroes[0].centre[k];
                feet[k] = f.heroes[0].feet[k];
            }
            heading = std::isfinite(f.heroes[0].heading) ? f.heroes[0].heading : 0.0f;
            node = f.heroes[0].node;
        }
        const float fx = std::sin(heading), fz = std::cos(heading);
        const float rx = std::cos(heading), rz = -std::sin(heading);
        const float age = fs.fixed_age >= 0.0f ? fs.fixed_age : std::max(0.0f, static_cast<float>(frame_ - 1u) * 0.033f);

        TurboSite ts;
        ts.key = 0x54464F5243450000ull ^ (static_cast<uint64_t>(fs.kind) << 8) ^
                 (static_cast<uint64_t>(fs.tier & 7u) << 4) ^ static_cast<uint64_t>(fs.char_kind & 15);
        ts.node = node;
        ts.kind = fs.kind;
        ts.tier = fs.tier;
        ts.hero_slot = 0;
        ts.char_kind = fs.char_kind;
        ts.onset = (frame_ == 1u);
        ts.heading = heading;
        ts.age = age;

        for (int k = 0; k < 3; ++k) {
            ts.feet[k] = feet[k];
            ts.pos[k] = (k == 1) ? (feet[1] + 2.6f) : feet[k];
        }

        // Synthesize realistic partner position for Team Combo offline previews
        if (fs.kind == TurboKind::ComboSetup || fs.kind == TurboKind::ComboActive || fs.kind == TurboKind::ComboFinisher) {
            ts.partner_slot = 1;
            if (f.heroes_valid && f.heroes[1].present && std::isfinite(f.heroes[1].centre[0])) {
                for (int k = 0; k < 3; ++k) ts.partner_pos[k] = f.heroes[1].centre[k];
            } else {
                ts.partner_pos[0] = ts.pos[0] + fx * 5.2f + rx * 2.4f;
                ts.partner_pos[1] = ts.pos[1];
                ts.partner_pos[2] = ts.pos[2] + fz * 5.2f + rz * 2.4f;
            }
        }

        // Set realistic radius & directional velocity per forced kind
        switch (fs.kind) {
            case TurboKind::RageAura:
                ts.radius = (fs.tier >= 3u) ? 5.2f : (fs.tier == 2u) ? 4.4f : 3.7f;
                break;
            case TurboKind::TurboA:
                ts.radius = 6.2f;
                ts.vel[0] = fx * 12.0f; ts.vel[2] = fz * 12.0f;
                break;
            case TurboKind::TurboB:
                ts.radius = 9.5f;
                ts.vel[0] = fx * 12.0f; ts.vel[2] = fz * 12.0f;
                break;
            case TurboKind::TurboC:
                ts.radius = 15.5f;
                ts.vel[0] = fx * 8.0f; ts.vel[2] = fz * 8.0f;
                break;
            case TurboKind::ComboSetup:
                ts.radius = 6.5f;
                break;
            case TurboKind::ComboActive:
                ts.radius = 9.0f;
                ts.vel[0] = fx * 14.0f; ts.vel[2] = fz * 14.0f;
                break;
            case TurboKind::ComboFinisher:
                ts.radius = 16.0f;
                break;
            case TurboKind::BreathFire:
            case TurboKind::BreathElec:
            case TurboKind::BreathAcid:
                ts.radius = 10.5f;
                ts.vel[0] = fx * 18.0f; ts.vel[2] = fz * 18.0f;
                break;
            case TurboKind::HammerChop:
                ts.radius = 11.5f;
                ts.vel[0] = fx * 6.0f; ts.vel[2] = fz * 6.0f;
                break;
            case TurboKind::SuperShot:
            case TurboKind::GauntletElec:
            case TurboKind::GauntletAcid:
                ts.radius = 8.0f;
                ts.vel[0] = fx * 24.0f; ts.vel[2] = fz * 24.0f;
                break;
            case TurboKind::AntiDeathRevive:
                ts.radius = 12.0f;
                break;
            case TurboKind::SpeedBoost:
                ts.radius = 4.2f;
                ts.vel[0] = fx * 18.0f; ts.vel[2] = fz * 18.0f;
                break;
            case TurboKind::TransformBurst:
                ts.radius = 6.5f;
                break;
            default:
                ts.radius = 5.0f;
                break;
        }

        const float nom = nominal_life(fs.kind);
        ts.phase = std::clamp(age / std::max(nom, 0.05f), 0.0f, 1.0f);
        ts.intensity = std::clamp(compute_envelope(fs.kind, fs.tier, age, nom), 0.25f, 1.45f);
        sites_.push_back(ts);
    }

    std::vector<TurboSite> sites_;
    std::vector<Track> tracks_;
    HeroHist hero_hist_[4];
    float last_time_ = -1.0e9f;
    uint32_t frame_ = 0;
    uint32_t next_id_ = 0;
};

} // namespace gdl::scene_render
