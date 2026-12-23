#pragma once
// Enhanced Magic Potion Attack tracking for the native scene renderer:
//   - Tracks all 4 potion elements (Fire, Electric, Light, Acid) across all magic button modes:
//       * Magic Area Blast (Magic button, /weapons #103..#154)
//       * Thrown Magic Shot (Fight + Magic, POT_RED/BLU/YEL/GRE_TWL1ROO)
//       * Turbo + Magic Shield Ring (Turbo + Magic, MS_FIRENS/ELECNS/LIGHTNS/ACIDNS_SHIEL)
//       * Cast Flash / Wind-up (MAGICFXNODE & heroes in actions 0x5C..0x5F)
//       * Light Blast Orbiting Orbs (MP_LIGHTREVOLVE)
//   - Resolves exact caster hero_slot (0..3) and char_kind (0..15: all 8 base classes + all 8 alter-ego twins)
//     via G_EFFECTS (0x8022D610, stride 0xD8) and hero nodes/actions.
//   - Read-only over GuestRam + SceneFrame; never mutates guest RAM, timing, or gameplay.
//   - Feeds Froxel Living Fog (scene_volume.inl / scene_fog_flow.h), 3D SpfxMagicLayer (spfx_layer_magic.h),
//     GPU FX particles (scene_gpu_fx.inl), dynamic/RT lights (scene_emitters.inl), and Spfx layers.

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
#include <string_view>
#include <unordered_map>
#include <vector>

namespace gdl::scene_render {

enum class MagicElement : uint8_t {
    Fire = 0,
    Electric = 1,
    Light = 2,
    Acid = 3,
    Count = 4
};

enum class MagicMode : uint8_t {
    Blast = 0,
    Shot = 1,
    Shield = 2,
    Cast = 3,
    Orbit = 4
};

struct MagicElementStyle {
    float core_rgb[3];      // blinding hot center HDR tint
    float primary_rgb[3];   // signature elemental colour
    float rim_rgb[3];       // outer aura / smoke / spark tint
    float light_rgb[3];     // dynamic & RT light colour
};

inline constexpr MagicElementStyle kMagicElementStyle[4] = {
    // 0: Fire (Red Potion) — incandescent solar-gold core, blazing magma-orange, ember crimson
    {{1.00f, 0.94f, 0.72f}, {1.00f, 0.46f, 0.08f}, {1.00f, 0.22f, 0.04f}, {1.00f, 0.50f, 0.14f}},
    // 1: Electric (Blue Potion) — blinding cyan-white arc core, vivid plasma blue, storm violet
    {{0.86f, 0.98f, 1.00f}, {0.26f, 0.74f, 1.00f}, {0.48f, 0.34f, 1.00f}, {0.38f, 0.76f, 1.00f}},
    // 2: Light (Yellow Potion) — radiant ivory-white core, cathedral sunburst gold, warm amber halo
    {{1.00f, 0.99f, 0.88f}, {1.00f, 0.86f, 0.32f}, {1.00f, 0.68f, 0.18f}, {1.00f, 0.90f, 0.46f}},
    // 3: Acid (Green Potion) — incandescent lime-chartreuse core, virulent emerald, toxic jade
    {{0.88f, 1.00f, 0.58f}, {0.34f, 1.00f, 0.18f}, {0.10f, 0.78f, 0.26f}, {0.38f, 1.00f, 0.24f}},
};

// Per-character visual signatures for all 16 characters (0..7 base classes, 8..15 alter-ego twins).
// Base classes each carry their bespoke generated arcane crest (atlas cells 8..15 in assets/fx/magic_vfx.png);
// twins add distinct secondary accent colour, counter-rotating twin halo ring, and tuned motion/scale.
struct MagicCharStyle {
    const char* name;
    uint8_t crest_cell;     // cell index 8..15 in assets/fx/magic_vfx.png
    bool is_twin;
    float accent_rgb[3];    // character signature tint blended into crest & flourishes
    float twin_rgb[3];      // secondary harmonic tint for twin double-ring / flourishes
    float crest_scale;      // relative arcane crest size multiplier
    float spin_rate;        // crest rotation speed (rad/s)
    float blast_lift;       // vertical plume height scale
};

inline constexpr MagicCharStyle kMagicCharStyle[16] = {
    // Base classes (0..7)
    {"Warrior",   8,  false, {1.00f, 0.34f, 0.12f}, {1.00f, 0.68f, 0.22f}, 1.06f,  0.85f, 1.05f},
    {"Valkyrie",  9,  false, {0.68f, 0.88f, 1.00f}, {1.00f, 0.94f, 0.70f}, 1.08f, -0.75f, 1.18f},
    {"Wizard",    10, false, {0.74f, 0.52f, 1.00f}, {1.00f, 0.86f, 0.38f}, 1.16f,  1.05f, 1.12f},
    {"Archer",    11, false, {0.38f, 1.00f, 0.46f}, {0.92f, 1.00f, 0.54f}, 1.02f, -1.25f, 1.00f},
    {"Dwarf",     12, false, {1.00f, 0.58f, 0.18f}, {1.00f, 0.32f, 0.10f}, 1.10f,  0.60f, 0.88f},
    {"Knight",    13, false, {0.72f, 0.84f, 1.00f}, {1.00f, 0.90f, 0.56f}, 1.10f, -0.68f, 1.08f},
    {"Sorceress", 14, false, {0.82f, 0.36f, 1.00f}, {0.34f, 0.96f, 0.74f}, 1.14f,  1.15f, 1.10f},
    {"Jester",    15, false, {1.00f, 0.36f, 0.82f}, {1.00f, 0.92f, 0.24f}, 1.08f, -1.55f, 1.14f},
    // Alter-ego twins (8..15)
    {"Minotaur",  8,  true,  {1.00f, 0.48f, 0.14f}, {0.95f, 0.18f, 0.08f}, 1.16f, -0.95f, 1.10f},
    {"Falconess", 9,  true,  {1.00f, 0.84f, 0.34f}, {0.42f, 0.78f, 1.00f}, 1.12f,  1.00f, 1.24f},
    {"Jackal",    10, true,  {1.00f, 0.78f, 0.24f}, {0.24f, 0.92f, 0.88f}, 1.18f, -1.15f, 1.14f},
    {"Tigress",   11, true,  {1.00f, 0.62f, 0.18f}, {0.42f, 1.00f, 0.56f}, 1.06f,  1.40f, 1.04f},
    {"Ogre",      12, true,  {1.00f, 0.28f, 0.10f}, {0.96f, 0.72f, 0.22f}, 1.22f, -0.55f, 0.94f},
    {"Unicorn",   13, true,  {0.88f, 0.66f, 1.00f}, {0.62f, 0.96f, 1.00f}, 1.16f,  0.88f, 1.18f},
    {"Medusa",    14, true,  {0.28f, 1.00f, 0.44f}, {0.74f, 0.28f, 1.00f}, 1.16f, -1.20f, 1.06f},
    {"Hyena",     15, true,  {1.00f, 0.54f, 0.12f}, {0.68f, 0.26f, 1.00f}, 1.12f,  1.75f, 1.12f},
};

inline const MagicCharStyle& magic_char_style(int8_t char_kind) {
    const int idx = (char_kind >= 0 && char_kind < 16) ? static_cast<int>(char_kind) : 2; // fallback Wizard
    return kMagicCharStyle[idx];
}

struct MagicSite {
    uint64_t key = 0;               // stable across frames for rate accumulators, decals, puffs
    uint32_t node = 0;              // primary guest node (0 if synthetic / lingering afterglow)
    MagicElement element = MagicElement::Fire;
    MagicMode mode = MagicMode::Blast;
    int8_t hero_slot = -1;          // 0..3 player slot (-1 if unowned/world magic)
    int8_t char_kind = -1;          // 0..15 exact character kind (-1 unknown)
    bool onset = false;             // true on first active frame
    bool lingering = false;         // true during smooth post-flipbook afterglow tail
    float pos[3] = {};              // world impact / blast / projectile / ring centre
    float feet[3] = {};             // world floor position (ground decals & rings)
    float prev_pos[3] = {};         // previous frame pos (for seamless shot trails)
    float vel[3] = {};              // world velocity (units/s)
    float heading = 0.0f;           // caster facing or motion yaw (rad)
    float radius = 6.0f;            // world effect radius
    float area_radius = 20.0f;      // full gameplay magic area radius (for blast rings & lights)
    float age = 0.0f;               // seconds since onset
    float phase = 0.0f;             // normalised 0..1 life progress
    float intensity = 1.0f;         // 0..1.5 current visual energy envelope
};

class MagicFxTracker {
public:
    static constexpr uint32_t kEffectsAddr = 0x8022D610u;
    static constexpr uint32_t kEffectStride = 0xD8u;
    static constexpr uint32_t kMaxEffectSlots = 48u;
    static constexpr uint32_t kModelBaseTable = 0x80247F30u;

    // Master switch: GDL_SCENE_MAGIC_FX=0 disables the bespoke magic potion overhaul cleanly (for exact Before/After A/B).
    static bool enabled_env() {
        static const bool on = [] {
            const char* e = std::getenv("GDL_SCENE_MAGIC_FX");
            return !(e && (e[0] == '0' || e[0] == 'f' || e[0] == 'F'));
        }();
        return on;
    }

    // Diagnostic preview switch (offline tools only, default unset/empty = off):
    //   GDL_SCENE_MAGIC_FX_FORCE=<elem>:<mode>:<char_kind>[:<age>]
    //   elem: fire|electric|light|acid (or 0..3)
    //   mode: blast|shot|shield|cast (or 0..3)
    //   char_kind: 0..15 (0=War..7=Jes, 8=Min..15=Hye)
    //   age: optional fixed age in seconds (omit to animate across --warm frames)
    struct ForceSpec {
        bool active = false;
        MagicElement elem = MagicElement::Fire;
        MagicMode mode = MagicMode::Blast;
        int8_t char_kind = 0;
        float fixed_age = -1.0f;
    };

    static ForceSpec force_spec() {
        static const ForceSpec spec = [] {
            ForceSpec s;
            const char* e = std::getenv("GDL_SCENE_MAGIC_FX_FORCE");
            if (!e || !*e || (e[0] == '0' && e[1] == '\0')) return s;
            std::string str(e);
            for (char& c : str) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            std::vector<std::string> parts;
            size_t start = 0;
            while (start <= str.size()) {
                size_t col = str.find(':', start);
                if (col == std::string::npos) { parts.push_back(str.substr(start)); break; }
                parts.push_back(str.substr(start, col - start));
                start = col + 1;
            }
            if (parts.empty()) return s;
            s.active = true;
            const auto& p0 = parts[0];
            if (p0 == "fire" || p0 == "red" || p0 == "0") s.elem = MagicElement::Fire;
            else if (p0 == "electric" || p0 == "elec" || p0 == "blue" || p0 == "1") s.elem = MagicElement::Electric;
            else if (p0 == "light" || p0 == "yellow" || p0 == "2") s.elem = MagicElement::Light;
            else if (p0 == "acid" || p0 == "green" || p0 == "3") s.elem = MagicElement::Acid;
            if (parts.size() >= 2) {
                const auto& p1 = parts[1];
                if (p1 == "blast" || p1 == "area" || p1 == "0") s.mode = MagicMode::Blast;
                else if (p1 == "shot" || p1 == "throw" || p1 == "1") s.mode = MagicMode::Shot;
                else if (p1 == "shield" || p1 == "ring" || p1 == "2") s.mode = MagicMode::Shield;
                else if (p1 == "cast" || p1 == "3") s.mode = MagicMode::Cast;
            }
            if (parts.size() >= 3) {
                s.char_kind = static_cast<int8_t>(std::clamp(std::atoi(parts[2].c_str()), 0, 15));
            }
            if (parts.size() >= 4) {
                s.fixed_age = std::max(0.0f, static_cast<float>(std::atof(parts[3].c_str())));
            }
            return s;
        }();
        return spec;
    }

    void clear() {
        sites_.clear();
        tracks_.clear();
        weapons_cache_.clear();
        for (auto& h : hero_hist_) h = HeroHist{};
        for (auto& o : last_shot_owner_) o = ShotOwner{};
        last_time_ = -1.0e9f;
        frame_ = 0;
    }

    void update(const gdl::scene::GuestRam& ram, const gdl::scene::SceneFrame& f, float now, bool allow) {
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
                for (auto& o : last_shot_owner_) o = ShotOwner{};
            } else {
                dt = std::clamp(d, 0.0f, 0.1f);
            }
        }
        last_time_ = now;

        // 0. Diagnostic forced site for offline contact-sheet verification
        const ForceSpec fs = force_spec();
        if (fs.active) {
            emit_forced_site(f, now, dt, fs);
            return;
        }

        // 1. Track hero potion inventory & magic actions so we know exact potion element on cast
        update_hero_history(f, now);

        // 2. Read active G_EFFECTS slots to map effect MBNode -> exact owner + element + area_radius
        struct EffInfo {
            int8_t owner = -1;
            int8_t elem = -1;       // 0..3 or -1
            float area = 0.0f;
            float duration = 0.0f;
            uint32_t mode = 0;
            uint32_t slot = 0;
        };
        static thread_local std::unordered_map<uint32_t, EffInfo> eff_by_node;
        eff_by_node.clear();
        for (uint32_t slot = 0; slot < kMaxEffectSlots; ++slot) {
            const uint32_t ea = kEffectsAddr + slot * kEffectStride;
            if (!ram.ok(ea, kEffectStride)) break;
            const float end_t = ram.f32(ea + 0x54u);
            if (!(end_t > 0.0f)) continue;
            const uint32_t node = ram.u32(ea + 0x00u);
            if (!node) continue;
            EffInfo ei;
            const int16_t pa8 = static_cast<int16_t>(ram.u16(ea + 0xA8u));
            ei.owner = (pa8 >= 1 && pa8 <= 4) ? static_cast<int8_t>(pa8 - 1) : -1;
            ei.mode = ram.u32(ea + 0xA0u);
            const uint32_t col = ei.mode & 0xFu;
            if (col >= 1u && col <= 4u) ei.elem = static_cast<int8_t>(col - 1u);
            const float pa4 = ram.f32(ea + 0xA4u);
            ei.area = (std::isfinite(pa4) && pa4 > 1.0f && pa4 < 120.0f) ? pa4 : 0.0f;
            const float dur = ram.f32(ea + 0x58u);
            ei.duration = (std::isfinite(dur) && dur > 0.05f && dur < 30.0f) ? dur : 0.0f;
            ei.slot = slot;
            eff_by_node[node] = ei;
            const uint32_t root_child = ram.u32(ea + 0x04u); // Atree root node if present
            if (root_child && root_child != node) eff_by_node.emplace(root_child, ei);
        }

        // 3. Scan drawn objects for /weapons magic objects and merge multi-part bursts
        struct RawSite {
            uint64_t merge_key = 0;
            uint32_t node = 0;
            MagicElement elem = MagicElement::Fire;
            MagicMode mode = MagicMode::Blast;
            int8_t hero_slot = -1;
            int8_t char_kind = -1;
            float sum_pos[3] = {};
            float feet_y = 0.0f;
            bool has_feet = false;
            float max_rad = 0.0f;
            float area_rad = 0.0f;
            uint32_t count = 0;
        };
        static thread_local std::vector<RawSite> raw;
        raw.clear();

        auto resolve_owner = [&](const gdl::scene::SceneObject& o, MagicMode mode, MagicElement elem,
                                 float& area_out, int8_t& elem_override) -> int8_t {
            // Walk node ancestry looking for a G_EFFECTS root or hero root
            uint32_t cur = o.node;
            for (unsigned depth = 0; cur && depth < 10u; ++depth) {
                auto eit = eff_by_node.find(cur);
                if (eit != eff_by_node.end()) {
                    if (eit->second.area > 0.0f) area_out = eit->second.area;
                    if (eit->second.elem >= 0) elem_override = eit->second.elem;
                    if (eit->second.owner >= 0) return eit->second.owner;
                }
                if (f.heroes_valid) {
                    for (int p = 0; p < 4; ++p)
                        if (f.heroes[p].present && f.heroes[p].node == cur) return static_cast<int8_t>(p);
                }
                if (!ram.ok(cur, 0x1Cu)) break;
                cur = (depth == 0) ? o.parent : ram.u32(cur + 0x18u);
            }
            // Fallback 1: nearest hero actively in a magic action (0x5C..0x5F) or recently cast
            if (f.heroes_valid) {
                int8_t best_p = -1;
                float best_d2 = (mode == MagicMode::Shield || mode == MagicMode::Cast) ? 49.0f : 256.0f;
                for (int p = 0; p < 4; ++p) {
                    const auto& h = f.heroes[p];
                    if (!h.present) continue;
                    const float dx = o.world[9] - h.centre[0], dz = o.world[11] - h.centre[2];
                    const float d2 = dx * dx + dz * dz;
                    const bool in_magic = is_magic_action(h.action) || (now - hero_hist_[p].last_cast_time < 1.2f);
                    const float score_d2 = in_magic ? d2 * 0.20f : d2;
                    if (score_d2 < best_d2) { best_d2 = score_d2; best_p = static_cast<int8_t>(p); }
                }
                if (best_p >= 0) return best_p;
            }
            // Fallback 2: recent thrown shot of the same element (for distant explosions)
            if (mode == MagicMode::Blast) {
                const auto& so = last_shot_owner_[static_cast<uint8_t>(elem)];
                if (so.hero_slot >= 0 && now - so.time < 2.5f) return so.hero_slot;
            }
            return -1;
        };

        for (uint16_t oi : f.draw_order) {
            const gdl::scene::SceneObject& o = f.objects[oi];
            const uint32_t model = o.obj_id >> 16;
            const uint32_t idx = o.obj_id & 0xFFFFu;
            const ObjClass oc = classify_weapons_obj(ram, model, idx);
            if (!oc.hit) continue;
            const float wx = o.world[9], wy = o.world[10], wz = o.world[11];
            if (!std::isfinite(wx) || !std::isfinite(wy) || !std::isfinite(wz)) continue;

            float area_rad = 0.0f;
            int8_t elem_ovr = -1;
            const int8_t owner = resolve_owner(o, oc.mode, oc.elem, area_rad, elem_ovr);
            MagicElement elem = oc.elem;
            if (oc.mode == MagicMode::Cast) {
                if (elem_ovr >= 0 && elem_ovr < 4) elem = static_cast<MagicElement>(elem_ovr);
                else if (owner >= 0 && hero_hist_[owner].last_elem >= 0) elem = static_cast<MagicElement>(hero_hist_[owner].last_elem);
                else continue; // unresolved neutral cast flash before element known: wait until hero/blast tells us
            } else if (elem_ovr >= 0 && elem_ovr < 4) {
                elem = static_cast<MagicElement>(elem_ovr);
            }
            const int8_t char_kind = (owner >= 0 && f.heroes_valid && f.heroes[owner].present)
                                   ? resolve_char_kind(f.heroes[owner])
                                   : (owner >= 0 ? hero_hist_[owner].kind : -1);

            if (oc.mode == MagicMode::Shot && owner >= 0) {
                last_shot_owner_[static_cast<uint8_t>(elem)] = {owner, char_kind, now};
            }

            const float obj_r = std::max(o.radius * std::max({o.scale[0], o.scale[1], o.scale[2], 0.1f}), 0.8f);
            // Merge objects belonging to the same magic event (e.g. 13 pieces of one blast flipbook)
            const float merge_dist = (oc.mode == MagicMode::Blast) ? 14.0f
                                   : (oc.mode == MagicMode::Shield || oc.mode == MagicMode::Cast) ? 6.0f
                                   : (oc.mode == MagicMode::Orbit) ? 12.0f : 3.5f;
            RawSite* hit = nullptr;
            for (RawSite& r : raw) {
                if (r.mode != oc.mode || r.elem != elem) continue;
                if (r.hero_slot >= 0 && owner >= 0 && r.hero_slot != owner) continue;
                const float cx = r.sum_pos[0] / static_cast<float>(r.count);
                const float cz = r.sum_pos[2] / static_cast<float>(r.count);
                const float dx = wx - cx, dz = wz - cz;
                if (dx * dx + dz * dz <= merge_dist * merge_dist) { hit = &r; break; }
            }
            if (!hit) {
                RawSite r;
                r.node = o.node;
                r.elem = elem;
                r.mode = oc.mode;
                r.hero_slot = owner;
                r.char_kind = char_kind;
                r.area_rad = area_rad;
                raw.push_back(r);
                hit = &raw.back();
            }
            hit->sum_pos[0] += wx; hit->sum_pos[1] += wy; hit->sum_pos[2] += wz;
            hit->max_rad = std::max(hit->max_rad, obj_r);
            if (area_rad > hit->area_rad) hit->area_rad = area_rad;
            if (hit->hero_slot < 0 && owner >= 0) { hit->hero_slot = owner; hit->char_kind = char_kind; }
            if (hit->hero_slot >= 0 && f.heroes_valid && f.heroes[hit->hero_slot].present && std::isfinite(f.heroes[hit->hero_slot].feet[1])) {
                hit->feet_y = f.heroes[hit->hero_slot].feet[1];
                hit->has_feet = true;
            }
            ++hit->count;
        }

        // Also promote hero wind-up (entering ACT_MAGICS / ACT_THROWPOTIONS) to a Cast site if no MAGICFXNODE yet
        if (f.heroes_valid) {
            for (int p = 0; p < 4; ++p) {
                const auto& h = f.heroes[p];
                if (!h.present || !is_magic_action(h.action)) continue;
                const int8_t el = hero_hist_[p].last_elem;
                if (el < 0 || el >= 4) continue;
                bool have_cast = false;
                for (const RawSite& r : raw)
                    if (r.hero_slot == p && (r.mode == MagicMode::Cast || r.mode == MagicMode::Blast || r.mode == MagicMode::Shield)) { have_cast = true; break; }
                if (have_cast) continue;
                RawSite r;
                r.node = h.node;
                r.elem = static_cast<MagicElement>(el);
                r.mode = MagicMode::Cast;
                r.hero_slot = static_cast<int8_t>(p);
                r.char_kind = resolve_char_kind(h);
                r.sum_pos[0] = h.centre[0]; r.sum_pos[1] = h.centre[1]; r.sum_pos[2] = h.centre[2];
                r.feet_y = std::isfinite(h.feet[1]) ? h.feet[1] : (h.centre[1] - 3.6f);
                r.has_feet = true;
                r.max_rad = 3.2f;
                r.count = 1;
                raw.push_back(r);
            }
        }

        // 4. Match RawSites against persistent tracks (smooth age, onset, velocity, afterglow tail)
        for (const RawSite& r : raw) {
            const float px = r.sum_pos[0] / static_cast<float>(r.count);
            const float py = r.sum_pos[1] / static_cast<float>(r.count);
            const float pz = r.sum_pos[2] / static_cast<float>(r.count);
            float fy = r.has_feet ? r.feet_y : (py - (r.mode == MagicMode::Shot ? 2.2f : 1.5f));
            if (f.gore.has_floor && std::fabs(fy - f.gore.floor_y) > 8.0f && !r.has_feet) fy = f.gore.floor_y;

            Track* tr = find_or_create_track(r.mode, r.elem, r.hero_slot, r.char_kind, r.node, px, py, pz, fy, now);
            const bool fresh = (tr->seen_frame == 0);
            const float prev_p[3] = {tr->pos[0], tr->pos[1], tr->pos[2]};
            if (!fresh && dt > 1e-4f) {
                const float dx = px - tr->pos[0], dy = py - tr->pos[1], dz = pz - tr->pos[2];
                if (dx * dx + dy * dy + dz * dz < 400.0f) {
                    const float a = std::min(1.0f, dt / 0.06f);
                    tr->vel[0] += (dx / dt - tr->vel[0]) * a;
                    tr->vel[1] += (dy / dt - tr->vel[1]) * a;
                    tr->vel[2] += (dz / dt - tr->vel[2]) * a;
                }
            }
            tr->pos[0] = px; tr->pos[1] = py; tr->pos[2] = pz;
            tr->feet[0] = px; tr->feet[1] = fy; tr->feet[2] = pz;
            tr->prev_pos[0] = fresh ? px : prev_p[0];
            tr->prev_pos[1] = fresh ? py : prev_p[1];
            tr->prev_pos[2] = fresh ? pz : prev_p[2];
            tr->radius = std::max(tr->radius, r.max_rad);
            if (r.area_rad > tr->area_rad) tr->area_rad = r.area_rad;
            if (tr->hero_slot < 0 && r.hero_slot >= 0) tr->hero_slot = r.hero_slot;
            if (tr->char_kind < 0 && r.char_kind >= 0) tr->char_kind = r.char_kind;
            if (tr->hero_slot >= 0 && f.heroes_valid && f.heroes[tr->hero_slot].present) {
                tr->heading = f.heroes[tr->hero_slot].heading;
                if (r.mode == MagicMode::Shield || r.mode == MagicMode::Cast) {
                    tr->feet[0] = f.heroes[tr->hero_slot].feet[0];
                    tr->feet[1] = f.heroes[tr->hero_slot].feet[1];
                    tr->feet[2] = f.heroes[tr->hero_slot].feet[2];
                }
            }
            tr->node = r.node;
            tr->last_active = now;
            tr->seen_frame = frame_;
            tr->onset = fresh;
        }

        // 5. Emit active and gracefully lingering MagicSites
        for (size_t i = 0; i < tracks_.size();) {
            Track& tr = tracks_[i];
            const bool active_now = (tr.seen_frame == frame_);
            const float tail = (tr.mode == MagicMode::Blast) ? 1.10f
                             : (tr.mode == MagicMode::Cast) ? 0.45f
                             : (tr.mode == MagicMode::Shield) ? 0.35f : 0.10f;
            const float gone = now - tr.last_active;
            if (!active_now && gone > tail) {
                tracks_[i] = tracks_.back();
                tracks_.pop_back();
                continue;
            }
            const float age = std::max(0.0f, now - tr.born);
            const float nominal_life = (tr.mode == MagicMode::Blast) ? 1.85f
                                     : (tr.mode == MagicMode::Shield) ? 3.00f
                                     : (tr.mode == MagicMode::Cast) ? 0.70f
                                     : (tr.mode == MagicMode::Orbit) ? 1.75f : 1.20f;
            MagicSite ms;
            ms.key = tr.key;
            ms.node = tr.node;
            ms.element = tr.elem;
            ms.mode = tr.mode;
            ms.hero_slot = tr.hero_slot;
            ms.char_kind = tr.char_kind;
            ms.onset = active_now && tr.onset;
            ms.lingering = !active_now;
            for (int k = 0; k < 3; ++k) {
                ms.pos[k] = tr.pos[k];
                ms.feet[k] = tr.feet[k];
                ms.prev_pos[k] = tr.prev_pos[k];
                ms.vel[k] = tr.vel[k];
            }
            ms.heading = tr.heading;
            ms.radius = std::clamp(tr.radius, 1.5f, 32.0f);
            ms.area_radius = tr.area_rad > 1.0f ? std::clamp(tr.area_rad, 8.0f, 44.0f)
                           : (tr.mode == MagicMode::Blast ? 24.0f : tr.mode == MagicMode::Shield ? 10.0f : 6.0f);
            ms.age = age;
            ms.phase = std::clamp(age / nominal_life, 0.0f, 1.0f);
            float env = 1.0f;
            if (tr.mode == MagicMode::Blast) {
                const float rise = std::clamp((age + 0.03f) / 0.10f, 0.0f, 1.0f);
                const float decay = std::exp(-age * 1.15f);
                env = rise * (0.28f + 1.12f * decay);
            } else if (tr.mode == MagicMode::Shield) {
                const float rise = std::clamp((age + 0.03f) / 0.16f, 0.0f, 1.0f);
                const float end_fade = 1.0f - std::clamp((age - 2.45f) / 0.55f, 0.0f, 1.0f);
                env = rise * end_fade * (0.90f + 0.18f * std::sin(age * 9.5f));
            } else if (tr.mode == MagicMode::Cast) {
                env = std::clamp((age + 0.02f) / 0.08f, 0.0f, 1.0f) * std::exp(-age * 2.6f);
            }
            if (!active_now) {
                const float k = 1.0f - std::clamp(gone / std::max(tail, 0.05f), 0.0f, 1.0f);
                env *= k * k;
            }
            ms.intensity = std::clamp(env, 0.0f, 1.5f);
            if (ms.intensity > 0.02f && sites_.size() < 16u) sites_.push_back(ms);
            tr.onset = false;
            ++i;
        }
    }

    const std::vector<MagicSite>& sites() const { return sites_; }
    bool any() const { return !sites_.empty(); }

private:
    struct ObjClass {
        bool hit = false;
        MagicElement elem = MagicElement::Fire;
        MagicMode mode = MagicMode::Blast;
    };
    struct WeaponsModel {
        uint32_t base = 0;
        bool is_weapons = false;
        std::vector<ObjClass> classes;
    };
    struct HeroHist {
        bool valid = false;
        int8_t kind = -1;
        int8_t last_elem = -1;
        int32_t prev_potions = 0;
        uint32_t prev_kinds[4] = {};
        float last_cast_time = -10.0f;
    };
    struct ShotOwner {
        int8_t hero_slot = -1;
        int8_t char_kind = -1;
        float time = -10.0f;
    };
    struct Track {
        uint64_t key = 0;
        uint32_t node = 0;
        MagicElement elem = MagicElement::Fire;
        MagicMode mode = MagicMode::Blast;
        int8_t hero_slot = -1;
        int8_t char_kind = -1;
        float pos[3] = {}, feet[3] = {}, prev_pos[3] = {}, vel[3] = {};
        float heading = 0.0f, radius = 2.0f, area_rad = 0.0f;
        float born = 0.0f, last_active = 0.0f;
        uint32_t seen_frame = 0;
        bool onset = false;
    };

    static bool is_magic_action(int32_t action) {
        return action == 0x5C || action == 0x5D || action == 0x5E || action == 0x5F;
    }

    void update_hero_history(const gdl::scene::SceneFrame& f, float now) {
        if (!f.heroes_valid) return;
        for (int p = 0; p < 4; ++p) {
            const auto& h = f.heroes[p];
            HeroHist& hh = hero_hist_[p];
            if (!h.present) { hh.valid = false; continue; }
            hh.kind = resolve_char_kind(h);
            // Potion count dropped -> record the exact potion colour that was just consumed!
            if (hh.valid && h.potions < hh.prev_potions && hh.prev_potions > 0 && hh.prev_potions <= 4) {
                const uint32_t spent = hh.prev_kinds[hh.prev_potions - 1];
                if (spent >= 1u && spent <= 4u) {
                    hh.last_elem = static_cast<int8_t>(spent - 1u);
                    hh.last_cast_time = now;
                }
            }
            if (is_magic_action(h.action)) {
                hh.last_cast_time = now;
                if (hh.last_elem < 0 && h.potions > 0 && h.potions <= 4) {
                    const uint32_t top = h.potion_kinds[h.potions - 1];
                    if (top >= 1u && top <= 4u) hh.last_elem = static_cast<int8_t>(top - 1u);
                }
            }
            hh.prev_potions = h.potions;
            for (int k = 0; k < 4; ++k) hh.prev_kinds[k] = h.potion_kinds[k];
            hh.valid = true;
        }
    }

    ObjClass classify_weapons_obj(const gdl::scene::GuestRam& ram, uint32_t model, uint32_t idx) {
        if (model > 255u) return {};
        const uint32_t base = ram.ok(kModelBaseTable + 4u * model) ? ram.u32(kModelBaseTable + 4u * model) : 0u;
        if (!base) return {};
        auto it = weapons_cache_.find(model);
        if (it == weapons_cache_.end() || it->second.base != base) {
            WeaponsModel wm;
            wm.base = base;
            if (ram.ok(base, 0x68u)) {
                const uint32_t at = ram.u32(base + 0x58u), end = ram.u32(base + 0x5Cu), count = ram.u32(base + 0x60u);
                if (at && end > at && end - at <= 24u * 8192u && count <= 8192u && ram.ok(base + at, end - at)) {
                    bool saw_magic_node = false, saw_shield = false;
                    std::vector<ObjClass> cls(count);
                    for (uint32_t e = base + at; e + 24u <= base + end; e += 24u) {
                        const uint32_t oi = ram.u32(e + 20u);
                        if (oi >= count) continue;
                        char nb[16] = {};
                        const char* p = reinterpret_cast<const char*>(ram.ptr(e));
                        for (int k = 0; k < 15 && p[k]; ++k)
                            nb[k] = static_cast<char>(std::toupper(static_cast<unsigned char>(p[k])));
                        const std::string_view sv(nb);
                        if (sv == "MAGICFXNODE") { saw_magic_node = true; cls[oi] = {true, MagicElement::Fire, MagicMode::Cast}; }
                        else if (sv == "MP_LIGHTREVOLVE") { cls[oi] = {true, MagicElement::Light, MagicMode::Orbit}; }
                        else if (sv == "POT_RED_TWL1ROO") { cls[oi] = {true, MagicElement::Fire, MagicMode::Shot}; }
                        else if (sv == "POT_BLU_TWL1ROO") { cls[oi] = {true, MagicElement::Electric, MagicMode::Shot}; }
                        else if (sv == "POT_YEL_TWL1ROO") { cls[oi] = {true, MagicElement::Light, MagicMode::Shot}; }
                        else if (sv == "POT_GRE_TWL1ROO") { cls[oi] = {true, MagicElement::Acid, MagicMode::Shot}; }
                        else if (sv == "MS_FIRENS_SHIEL") { saw_shield = true; cls[oi] = {true, MagicElement::Fire, MagicMode::Shield}; }
                        else if (sv == "MS_ELECNS_SHIEL") { saw_shield = true; cls[oi] = {true, MagicElement::Electric, MagicMode::Shield}; }
                        else if (sv == "MS_LIGHTNS_SHIE") { saw_shield = true; cls[oi] = {true, MagicElement::Light, MagicMode::Shield}; }
                        else if (sv == "MS_ACIDNS_SHIEL") { saw_shield = true; cls[oi] = {true, MagicElement::Acid, MagicMode::Shield}; }
                    }
                    if (saw_magic_node || saw_shield) {
                        wm.is_weapons = true;
                        // Unnamed area blast flipbooks inside /weapons (verified in assets/fx/map/magic.json)
                        for (uint32_t k = 103u; k <= 115u && k < count; ++k) if (!cls[k].hit) cls[k] = {true, MagicElement::Acid, MagicMode::Blast};
                        for (uint32_t k = 116u; k <= 128u && k < count; ++k) if (!cls[k].hit) cls[k] = {true, MagicElement::Electric, MagicMode::Blast};
                        for (uint32_t k = 129u; k <= 141u && k < count; ++k) if (!cls[k].hit) cls[k] = {true, MagicElement::Fire, MagicMode::Blast};
                        for (uint32_t k = 142u; k <= 154u && k < count; ++k) if (!cls[k].hit) cls[k] = {true, MagicElement::Light, MagicMode::Blast};
                        wm.classes = std::move(cls);
                    }
                }
            }
            it = weapons_cache_.insert_or_assign(model, std::move(wm)).first;
        }
        if (!it->second.is_weapons || idx >= it->second.classes.size()) return {};
        return it->second.classes[idx];
    }

    // The character's own flourish: 0..15 with the alter-ego twins (kind alone is only the base class 0..7).
    static int8_t resolve_char_kind(const gdl::scene::SceneHero& h) {
        return h.character >= 0 && h.character < 16 ? h.character : h.kind;
    }

    Track* find_or_create_track(MagicMode mode, MagicElement elem, int8_t hero_slot, int8_t char_kind,
                                uint32_t node, float px, float py, float pz, float fy, float now) {
        const float max_d = (mode == MagicMode::Shot) ? 14.0f : (mode == MagicMode::Blast) ? 16.0f : 10.0f;
        Track* best = nullptr;
        float best_d2 = max_d * max_d;
        for (Track& t : tracks_) {
            if (t.mode != mode || t.elem != elem) continue;
            if (t.hero_slot >= 0 && hero_slot >= 0 && t.hero_slot != hero_slot) continue;
            // a new object after the old one ended (only its afterglow lingers) is a new spell with its own burst
            if (t.node != node && now - t.last_active > 0.12f) continue;
            const float dx = t.pos[0] - px, dz = t.pos[2] - pz;
            const float d2 = dx * dx + dz * dz;
            if (d2 < best_d2) { best_d2 = d2; best = &t; }
        }
        if (best) return best;
        Track t;
        t.key = 0x4D41474900000000ull ^ (static_cast<uint64_t>(++next_id_) << 8) ^
                (static_cast<uint64_t>(mode) << 4) ^ static_cast<uint64_t>(elem);
        t.node = node;
        t.elem = elem;
        t.mode = mode;
        t.hero_slot = hero_slot;
        t.char_kind = char_kind;
        t.pos[0] = px; t.pos[1] = py; t.pos[2] = pz;
        t.feet[0] = px; t.feet[1] = fy; t.feet[2] = pz;
        t.prev_pos[0] = px; t.prev_pos[1] = py; t.prev_pos[2] = pz;
        t.born = now;
        t.last_active = now;
        tracks_.push_back(t);
        return &tracks_.back();
    }

    void emit_forced_site(const gdl::scene::SceneFrame& f, float now, float dt, const ForceSpec& fs) {
        (void)now; (void)dt;
        float anchor[3] = {f.camera.target[0], f.camera.target[1], f.camera.target[2]};
        float feet[3] = {anchor[0], f.gore.has_floor ? f.gore.floor_y : anchor[1], anchor[2]};
        float heading = 0.0f;
        uint32_t node = 0;
        if (f.heroes_valid && f.heroes[0].present && std::isfinite(f.heroes[0].feet[0])) {
            for (int k = 0; k < 3; ++k) {
                anchor[k] = f.heroes[0].centre[k];
                feet[k] = f.heroes[0].feet[k];
            }
            heading = f.heroes[0].heading;
            node = f.heroes[0].node;
        }
        const float age = fs.fixed_age >= 0.0f ? fs.fixed_age : std::max(0.0f, static_cast<float>(frame_ - 1u) * 0.033f);
        MagicSite ms;
        ms.key = 0x4D464F5243450000ull ^ (static_cast<uint64_t>(fs.elem) << 8) ^
                 (static_cast<uint64_t>(fs.mode) << 4) ^ static_cast<uint64_t>(fs.char_kind & 15);
        ms.node = node;
        ms.element = fs.elem;
        ms.mode = fs.mode;
        ms.hero_slot = 0;
        ms.char_kind = fs.char_kind;
        ms.onset = (frame_ == 1u);
        ms.heading = heading;
        ms.age = age;
        if (fs.mode == MagicMode::Shot) {
            const float travel = age * 22.0f;
            const float dx = std::sin(heading), dz = std::cos(heading);
            ms.pos[0] = feet[0] + dx * (2.5f + travel);
            ms.pos[1] = feet[1] + 2.8f;
            ms.pos[2] = feet[2] + dz * (2.5f + travel);
            ms.prev_pos[0] = ms.pos[0] - dx * 0.8f;
            ms.prev_pos[1] = ms.pos[1];
            ms.prev_pos[2] = ms.pos[2] - dz * 0.8f;
            ms.feet[0] = ms.pos[0]; ms.feet[1] = feet[1]; ms.feet[2] = ms.pos[2];
            ms.vel[0] = dx * 22.0f; ms.vel[1] = 0.0f; ms.vel[2] = dz * 22.0f;
            ms.radius = 2.2f;
            ms.area_radius = 8.0f;
            ms.phase = std::clamp(age / 1.2f, 0.0f, 1.0f);
            ms.intensity = 1.2f;
        } else {
            for (int k = 0; k < 3; ++k) {
                ms.pos[k] = (k == 1) ? (feet[1] + 2.4f) : feet[k];
                ms.feet[k] = feet[k];
                ms.prev_pos[k] = ms.pos[k];
            }
            ms.radius = fs.mode == MagicMode::Blast ? 14.0f : fs.mode == MagicMode::Shield ? 6.5f : 3.5f;
            ms.area_radius = fs.mode == MagicMode::Blast ? 24.0f : fs.mode == MagicMode::Shield ? 10.5f : 6.0f;
            ms.phase = std::clamp(age / (fs.mode == MagicMode::Shield ? 3.0f : 1.6f), 0.0f, 1.0f);
            ms.intensity = fs.mode == MagicMode::Blast ? (0.42f + 1.08f * std::exp(-age * 0.9f)) : 1.15f;
        }
        sites_.push_back(ms);
    }

    std::vector<MagicSite> sites_;
    std::vector<Track> tracks_;
    std::unordered_map<uint32_t, WeaponsModel> weapons_cache_;
    HeroHist hero_hist_[4];
    ShotOwner last_shot_owner_[4];
    float last_time_ = -1.0e9f;
    uint32_t frame_ = 0;
    uint32_t next_id_ = 0;
};

} // namespace gdl::scene_render
