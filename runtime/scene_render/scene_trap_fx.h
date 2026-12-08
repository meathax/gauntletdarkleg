#pragma once
// Floor / wall danger emitter trap tracking for the native scene renderer:
//   - Scans class-8 trap items in G_ITEMS (0x8021CDA8, stride 0xD8, count at 0x8021CDA0).
//   - Syncs strictly with the game's real damage window (item_effects.c: ItemTraceDist case 8):
//       damaging  = (flags & 1) != 0 && (state == 2 || state == 4)
//       telegraph = (flags & 1) != 0 && state == 1
//       cooldown  = (flags & 1) != 0 && state == 3
// Read-only over GuestRam + SceneFrame; feeds GPU FX (animated fire/toxic/frost/electric jets + mist spray),
// sprite billboard replacement (hides basic flat jet sprites while keeping the floor grate/nozzle mesh),
// Living Fog (timed volumetric haze/toxic mist), and dynamic lighting (scene_emitters.inl).

#include "scene/scene_capture.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gdl::scene_render {

enum class TrapElement : uint8_t {
    Mechanical = 0, // spikes, blades, darts, etc. (solid geometry, leave untouched)
    Fire = 1,       // floor/wall flame jets, fire vents
    Toxic = 2,      // poison gas, acid, plague mist emitters
    FrostSteam = 3, // cold/frost/steam jets
    Electric = 4,   // lightning/shock/arcane emitters
};

enum class TrapPhase : uint8_t {
    Dormant = 0,
    Telegraph = 1,  // state == 1: about to erupt
    Damaging = 2,   // state == 2 || 4: active damage window
    Cooldown = 3,   // state == 3: venting / dying down
};

struct TrapEmitter {
    uint64_t key = 0;
    uint32_t node = 0;
    TrapElement element = TrapElement::Fire;
    TrapPhase phase = TrapPhase::Dormant;
    bool onset = false;        // true on the exact frame Damaging begins
    bool horizontal = false;   // true for wall jets (FLAMEH, push-flag traps)
    float pos[3] = {};         // world nozzle/floor position
    float dir[3] = {0.f, 1.f, 0.f}; // world jet axis (unit vector)
    float radius = 2.0f;
    float intensity = 0.0f;    // 0..1.25
};

class TrapFxTracker {
public:
    void clear() {
        emitters_.clear();
        emitter_nodes_.clear();
        prev_damaging_.clear();
        last_time_ = -1.0e9f;
        frame_ = 0;
    }

    void update(const gdl::scene::GuestRam& ram, const gdl::scene::SceneFrame& f, float now, bool allow) {
        emitters_.clear();
        emitter_nodes_.clear();
        ++frame_;
        if (!allow || f.state.game_state != 0x400Fu) {
            if (!allow || f.state.game_state != 0x400Fu) prev_damaging_.clear();
            last_time_ = now;
            return;
        }
        if (last_time_ < -1.0e8f || now < last_time_ - 0.5f || now - last_time_ > 2.0f) {
            prev_damaging_.clear();
        }
        last_time_ = now;

        if (!ram.ok(0x8021CDA0u, 12u)) return;
        const uint32_t item_count = std::min<uint32_t>(ram.u32(0x8021CDA0u), 1024u);
        const uint32_t items_base = ram.u32(0x8021CDA8u);
        if (!items_base || item_count == 0) return;

        for (uint32_t i = 0; i < item_count && emitters_.size() < 48u; ++i) {
            const uint32_t it = items_base + i * 0xD8u;
            if (!ram.ok(it, 0xD8u)) break;
            const uint16_t flags = ram.u16(it + 0xACu);
            if (flags == 0xFFFFu) continue;
            const uint32_t def = ram.u32(it);
            if (!def || !ram.ok(def, 0x50u) || ram.i32(def) != 8) continue; // class 8: trap

            const uint32_t node = ram.u32(it + 0x04u);
            if (!node) continue;

            // Read item def name (+0x28, 16 bytes) and subtype (+0x04)
            char name_buf[17] = {};
            for (int k = 0; k < 16; ++k) {
                const uint8_t ch = ram.u8(def + 0x28u + static_cast<uint32_t>(k));
                if (!ch) break;
                name_buf[k] = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            }
            const int32_t subtype = ram.i32(def + 0x04u);
            const TrapElement elem = classify(std::string_view(name_buf), subtype);
            if (elem == TrapElement::Mechanical) continue;

            float pos[3] = {};
            ram.floats(it + 0x2Cu, pos, 3);
            if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) continue;

            const float dx = pos[0] - f.camera.target[0];
            const float dz = pos[2] - f.camera.target[2];
            if (dx * dx + dz * dz > 75.0f * 75.0f) continue;

            const int8_t st = static_cast<int8_t>(ram.u8(it + 0xB0u));
            const bool solid = (flags & 1u) != 0;
            TrapPhase phase = TrapPhase::Dormant;
            if (solid && (st == 2 || st == 4)) phase = TrapPhase::Damaging;
            else if (solid && st == 1) phase = TrapPhase::Telegraph;
            else if (solid && st == 3) phase = TrapPhase::Cooldown;

            const uint64_t key = 0x54524150ull | (static_cast<uint64_t>(i) << 16) | (node & 0xFFFFu);
            const bool is_dmg = (phase == TrapPhase::Damaging);
            auto& prev = prev_damaging_[key];
            const bool onset = is_dmg && !prev.damaging;
            prev.damaging = is_dmg;
            prev.last_frame = frame_;

            // Register node for basic-sprite replacement whenever this emitter is active
            if (phase != TrapPhase::Dormant) {
                emitter_nodes_.insert(node);
            }
            if (phase == TrapPhase::Dormant) continue;

            TrapEmitter te;
            te.key = key;
            te.node = node;
            te.element = elem;
            te.phase = phase;
            te.onset = onset;
            for (int k = 0; k < 3; ++k) te.pos[k] = pos[k];

            // Determine jet axis: wall/horizontal jets (push flags 0x30 or name ending in 'H') vs vertical floor jets
            const uint32_t def_val3c = ram.u32(def + 0x3Cu);
            const std::string_view sv(name_buf);
            const bool is_horiz = ((def_val3c & 0x30u) != 0) || (!sv.empty() && sv.back() == 'H' && sv.find("FLAME") != std::string_view::npos);
            te.horizontal = is_horiz;
            if (is_horiz) {
                float pvec[3] = {-ram.f32(it + 0x20u), -ram.f32(it + 0x24u), -ram.f32(it + 0x28u)};
                const float len = std::sqrt(pvec[0] * pvec[0] + pvec[1] * pvec[1] + pvec[2] * pvec[2]);
                if (std::isfinite(len) && len > 0.05f) {
                    te.dir[0] = pvec[0] / len;
                    te.dir[1] = pvec[1] / len;
                    te.dir[2] = pvec[2] / len;
                } else {
                    te.horizontal = false;
                }
            }

            const float r_raw = ram.f32(it + 0xBCu);
            te.radius = (std::isfinite(r_raw) && r_raw > 0.4f) ? std::clamp(r_raw, 1.2f, 4.5f) : 2.1f;
            te.intensity = (phase == TrapPhase::Damaging) ? 1.15f
                         : (phase == TrapPhase::Telegraph) ? 0.36f : 0.28f;
            emitters_.push_back(te);
        }

        if (prev_damaging_.size() > 128u) {
            for (auto it = prev_damaging_.begin(); it != prev_damaging_.end();)
                it = (frame_ - it->second.last_frame > 60u) ? prev_damaging_.erase(it) : std::next(it);
        }
    }

    const std::vector<TrapEmitter>& emitters() const { return emitters_; }
    bool any() const { return !emitters_.empty(); }
    bool is_emitter_node(uint32_t node) const { return !emitter_nodes_.empty() && emitter_nodes_.count(node) != 0; }

private:
    static TrapElement classify(std::string_view name, int32_t subtype) {
        auto has = [&](std::string_view w) { return name.find(w) != std::string_view::npos; };
        if (has("SPIKE") || has("BLADE") || has("SAW") || has("PEND") || has("CRUSH") ||
            has("ARROW") || has("DART") || has("SPEAR") || has("AXE") || has("HAMMER"))
            return TrapElement::Mechanical;
        if (has("TOXIC") || has("ACID") || has("POIS") || has("GAS") || has("SLIME") ||
            has("OOZE") || has("PLAG") || has("VENOM") || has("BIO") || has("SPORE") || has("GREEN"))
            return TrapElement::Toxic;
        if (has("ICE") || has("FROST") || has("COLD") || has("STEAM") || has("SNOW") || has("CHILL"))
            return TrapElement::FrostSteam;
        if (has("ELEC") || has("LIGHT") || has("SHOCK") || has("ZAP") || has("VOLT") || has("TESLA") || has("ARC"))
            return TrapElement::Electric;
        if (has("FLAME") || has("FIRE") || has("LAVA") || has("BURN") || has("MAGMA") || has("HEAT") || has("JET"))
            return TrapElement::Fire;
        switch (subtype) {
            case 1: return TrapElement::Fire;
            case 2: return TrapElement::Toxic;
            case 3: return TrapElement::Electric;
            case 4: return TrapElement::FrostSteam;
            default: return TrapElement::Mechanical;
        }
    }

    struct Prev {
        bool damaging = false;
        uint32_t last_frame = 0;
    };
    std::vector<TrapEmitter> emitters_;
    std::unordered_set<uint32_t> emitter_nodes_;
    std::unordered_map<uint64_t, Prev> prev_damaging_;
    float last_time_ = -1.0e9f;
    uint32_t frame_ = 0;
};

} // namespace gdl::scene_render
