#include "scene_gore.h"
#include "../combat_audio.h"
#include "scene_capture.h"
#include "scene_geometry.h"
#include "gore_motion.h"
#include "gore_ground.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

namespace gdl::scene {
namespace {

constexpr uint32_t G_GAME_STATE = 0x8021CC00u;
constexpr uint32_t G_REALM = 0x8021CE90u;
constexpr uint32_t G_LEVEL_HEADER = 0x8022BFF0u;
constexpr uint32_t G_LEVEL_WORLD = G_LEVEL_HEADER + 0x80u;
constexpr uint32_t G_CREATURES = 0x80220BB0u;
constexpr uint32_t G_CREATURE_COUNT = 0x8021CD28u;
constexpr uint32_t G_MODEL_BASE = 0x80247F30u;
constexpr uint32_t G_FLASH_ELEMENTS = 0x8022FE90u;
constexpr uint32_t kCreatureSize = 0x368u;

constexpr float kPi = 3.14159265358979323846f;

uint32_t random_next(uint32_t& value) {
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    return value;
}

float random_unit(uint32_t& value) { return static_cast<float>(random_next(value)) / 4294967295.0f; }

// Seed bits from a game time; a float to integer conversion that does not fit is undefined, so a negative or
// non-finite clock (corrupt guest memory) gives 0. Identical to the plain cast for every value that fit before.
uint32_t time_bits(float time, float scale) {
    const float x = time * scale;
    return std::isfinite(x) && std::fabs(x) < 4.0e18f ? static_cast<uint32_t>(static_cast<int64_t>(x)) : 0u;
}

// The retained-remains pool caps (bounded inside kDynVb 32 MiB); oldest entries go first.
void cap_remains(GoreState& s, GoreLevel level) {
    auto cap = [](auto& entries, size_t maximum) {
        if (entries.size() > maximum) entries.erase(entries.begin(), entries.end() - maximum);
    };
    const bool extreme = level == GoreLevel::kExtreme, high = level == GoreLevel::kHigh;
    cap(s.pools, extreme ? 1536 : high ? 768 : 448); cap(s.marks, 96);
    cap(s.fragments, extreme ? 1536 : high ? 768 : 512);
    cap(s.drops, extreme ? 7168 : high ? 3584 : 2048); cap(s.splashes, 160);
    cap(s.ribbons, extreme ? 384 : high ? 256 : 160);
    cap(s.bursts, 128); cap(s.impacts, 40);
}

float clamp_scale(float height) { return std::clamp(height * 0.5f, 0.85f, 4.0f); }


using Point = std::array<float, 3>;

// Attached node translations are local. EffectsUpdate integrates velocity
// against the world-space position, even when the parent is rotated.
bool place_combat_cue(const GuestRam& ram, uint32_t node, uint32_t effects_root,
                      uint32_t layer, uint32_t scene_root, CombatAccent& cue) {
    if (ram.u32(node + 4) & 2u) return false;
    ram.floats(node + 0x60, cue.position, 3);
    uint32_t parent = ram.u32(node + 0x18);
    for (unsigned depth = 0; depth < 64 && parent; ++depth) {
        if (!ram.ok(parent, 0x6C) || (ram.u32(parent + 4) & 2u)) return false;
        if (parent == effects_root || parent == layer) return true;
        Mat34 local;
        ram.floats(parent + 0x3C, local.data(), 12);
        if (ram.u32(parent + 4) & 8u) {
            for (unsigned axis = 0; axis < 3; ++axis) {
                const float scale = ram.f32(parent + 0x30 + axis * 4);
                for (unsigned k = 0; k < 3; ++k) local[axis * 3 + k] *= scale;
            }
        }
        float position[3];
        mat_xform(local, cue.position, position);
        std::copy_n(position, 3, cue.position);
        if (parent == scene_root) return true;
        parent = ram.u32(parent + 0x18);
    }
    return false;
}

void aim_from_surface(const Point& center, const float origin[3], float speed, float velocity[3]) {
    const float dx = origin[0] - center[0], dz = origin[2] - center[2];
    const float length = std::hypot(dx, dz);
    if (length <= 0.001f) return;
    velocity[0] = velocity[0] * 0.45f + dx / length * speed * 0.55f;
    velocity[2] = velocity[2] * 0.45f + dz / length * speed * 0.55f;
}

uint8_t shape_for(GoreMaterial material) {
    switch (material) {
        case GoreMaterial::kBone: return 1;
        case GoreMaterial::kWood: return 2;
        case GoreMaterial::kStone:
        case GoreMaterial::kIce: return 3;
        case GoreMaterial::kEctoplasm:
        case GoreMaterial::kAcid: return 4;
        default: return 0;
    }
}

uint8_t shape_for_enemy(uint32_t kind, GoreMaterial material) {
    if (material != GoreMaterial::kFlesh && material != GoreMaterial::kIchor)
        return shape_for(material);
    switch (kind) {
        case 0:
        case 9: return 5; // segmented creature armour
        case 1:
        case 2:
        case 24: return 6; // heavy humanoid flesh
        case 6:
        case 10: return 7; // long reptiles
        default: return 0;
    }
}

unsigned amount_for(unsigned base, GoreLevel level) {
    switch (level) {
        // 1.25x / 2x / 3.5x / 7.5x the profile base (Extreme is +50% over the former 5x; the lower levels rise
        // in step: +25% / +33% / +40%).
        case GoreLevel::kLow: return (base * 5u + 2u) / 4u;
        case GoreLevel::kMedium: return base * 2u;
        case GoreLevel::kHigh: return (base * 7u + 1u) / 2u;
        case GoreLevel::kExtreme: return (base * 15u + 1u) / 2u;
        case GoreLevel::kOff: return 0;
    }
    return 0;
}

// Restitution: bones and wood clatter, stone/ice skitter, meat thuds and slime splats.
float material_bounce(GoreMaterial material) {
    switch (material) {
        case GoreMaterial::kBone: return 0.44f;
        case GoreMaterial::kWood: return 0.40f;
        case GoreMaterial::kIce: return 0.38f;
        case GoreMaterial::kStone: return 0.30f;
        case GoreMaterial::kCharred: return 0.28f;
        case GoreMaterial::kEctoplasm:
        case GoreMaterial::kAcid: return 0.10f;
        default: return 0.20f;
    }
}

GoreProfile profile(const char* name, GoreMaterial material, std::array<float, 3> fluid,
                    std::array<float, 3> debris, uint8_t drops, uint8_t fragments,
                    float scale = 1.0f, bool explosive = false) {
    GoreProfile out;
    out.name = name;
    out.material = material;
    out.fluid = fluid;
    out.debris = debris;
    out.drops = drops;
    out.fragments = fragments;
    out.scale = scale;
    out.explosive = explosive;
    return out;
}

} // namespace

void GoreState::clear() {
    departing_parts.clear();
    hits = {};
    splashes.clear();
    actor_nodes = {};
    realm = -1;
    floor_y = 0;
    has_floor = false;
    impacts.clear();
    elemental.clear();
    combat.clear();
    combat_sounds = 0;
    generators.clear();
    summons.clear();
    marks.clear();
    pools.clear();
    fragments.clear();
    drops.clear();
    ribbons.clear();
    bursts.clear();
}

void GoreState::reserve_default() {
    pools.reserve(1536);
    fragments.reserve(2048);
    drops.reserve(16384);
    ribbons.reserve(384);
    bursts.reserve(128);
}

void GoreTracker::add_limb_bleed(std::span<const LimbBleed> bleed, GoreState& out, const GuestRam& ram) {
    if (bleed.empty()) return;
    // Record landing audio even when gore_level is Off if dismemberment is on.
    for (const LimbBleed& b : bleed) {
        if (b.falls) continue;
        const GoreMaterial mat = b.element == 3 ? GoreMaterial::kIce : gore_profile(b.kind).material;
        if (limb_lands_.size() < 256) {
            limb_lands_.push_back({b.born + b.flight, mat, true, {b.land[0], b.floor_y, b.land[2]}});
            if (b.bounce_t > 0.0f) limb_lands_.push_back({b.born + b.bounce_t, mat, false, {b.rest[0], b.floor_y, b.rest[2]}});
        }
    }
    if (level_ == GoreLevel::kOff) return;
    const size_t pools_start = state_.pools.size(), fragments_start = state_.fragments.size(),
                 drops_start = state_.drops.size(), splashes_start = state_.splashes.size(),
                 ribbons_start = state_.ribbons.size();
    for (const LimbBleed& b : bleed) {
        const GoreProfile& base = gore_profile(b.kind);
        GoreProfile p = base;
        // Dry bodies (bone, stone, armour, ice) and frozen kills never bleed: their pieces chip and leave dust.
        const bool dry = base.material == GoreMaterial::kBone || base.material == GoreMaterial::kStone ||
                         base.material == GoreMaterial::kIce || b.element == 3;
        if (b.element == 3) {
            p.material = GoreMaterial::kIce;
            p.fluid = {0.62f, 0.78f, 0.90f};
            p.debris = {0.56f, 0.64f, 0.80f};
        } else if (!dry && (b.element == 1 || b.element == 2)) {
            p.material = GoreMaterial::kCharred;   // scorched: its own blood, cooked dark
            for (int k = 0; k < 3; ++k) p.fluid[k] = base.fluid[k] * (b.element == 1 ? 0.45f : 0.40f);
        }
        const bool cauterised = p.material == GoreMaterial::kCharred;
        uint32_t random = b.seed ? b.seed : 1u;
        const float scale = std::min(clamp_scale(b.height) * p.scale, 5.0f);
        const float lift = std::min(std::sqrt(scale), 1.38f);
        auto rest_pool = [&](const float at_pos[3], float angle, float stretch, float alpha, float size, float grow, float delay) {
            if (b.falls) return;
            GorePool pool;
            pool.center[0] = at_pos[0]; pool.center[1] = b.floor_y + 0.018f; pool.center[2] = at_pos[2];
            const float r = std::clamp(b.radius, 0.16f * scale, 1.05f * scale) * size;
            pool.radius_x = r * (1.08f + random_unit(random) * 0.60f) * stretch;
            pool.radius_z = r * (0.72f + random_unit(random) * 0.36f);
            pool.angle = angle;
            std::copy(p.fluid.begin(), p.fluid.end(), pool.colour);
            pool.alpha = alpha;
            pool.born = b.born + b.settle + delay;
            pool.grow = grow;
            pool.seed = random_next(random);
            pool.material = p.material;
            state_.pools.push_back(pool);
        };
        if (dry) {
            if (b.falls) continue;
            // splinters, grit or ice shards knocked off where the piece slams the floor, and a dust patch
            const bool is_ice_chip = (p.material == GoreMaterial::kIce);
            const unsigned chips = is_ice_chip
                ? std::clamp(amount_for(b.overkill ? 5u : 4u, level_) / 2u, 2u, 16u)
                : std::clamp(amount_for(b.overkill ? 3u : 2u, level_) / 2u, 1u, 10u);
            const float land[3] = {b.land[0], b.floor_y + 0.05f, b.land[2]};
            for (unsigned i = 0; i < chips; ++i) {
                const float a = random_unit(random) * 2.0f * kPi;
                const float outward = (0.9f + random_unit(random) * 2.4f) * scale;
                GoreFragment chip;
                std::copy_n(land, 3, chip.origin);
                chip.floor_y = b.floor_y + 0.012f;
                chip.velocity[0] = std::cos(a) * outward + b.velocity[0] * 0.25f;
                chip.velocity[1] = (1.8f + random_unit(random) * 3.0f) * lift;
                chip.velocity[2] = std::sin(a) * outward + b.velocity[2] * 0.25f;
                chip.radius = is_ice_chip
                    ? std::clamp((0.060f + random_unit(random) * 0.088f) * scale, 0.048f, 0.24f)
                    : std::clamp((0.045f + random_unit(random) * 0.065f) * scale, 0.035f, 0.18f);
                chip.born = b.born + b.flight;
                chip.bounce = material_bounce(p.material);
                for (int axis = 0; axis < 3; ++axis) {
                    chip.rotation[axis] = random_unit(random) * 2.0f * kPi;
                    chip.spin[axis] = (random_unit(random) * 2.0f - 1.0f) * 14.0f;
                }
                std::copy(p.debris.begin(), p.debris.end(), chip.colour);
                chip.seed = random_next(random);
                chip.shape = shape_for(p.material);
                chip.element = static_cast<uint8_t>(b.element == 3 ? 3 : 0);
                chip.material = p.material;
                chip.flight = gore_fragment_path(chip).total;
                state_.fragments.push_back(chip);
            }
            rest_pool(b.rest, random_unit(random) * 2.0f * kPi, 1.0f, 0.38f, 0.80f, 0.45f, 0.04f);
            continue;
        }
        auto at = [&](float t, float pos[3], float vel[3]) {
            for (int k = 0; k < 3; ++k) { pos[k] = b.origin[k] + b.velocity[k] * t; vel[k] = b.velocity[k]; }
            pos[1] -= 0.5f * b.gravity * t * t;
            vel[1] -= b.gravity * t;
        };
        // Exact rotating severed-stump world position, outward normal, and tangential centrifugal velocity at time t!
        auto stump_at = [&](float t, float pos[3], float vel[3], float out_dir[3]) {
            float p_ctr[3], p_vel[3];
            at(t, p_ctr, p_vel);
            const float ang = b.spin * t;
            const float c = std::cos(ang), s = std::sin(ang), C = 1.0f - c;
            const float x = b.axis[0], y = b.axis[1], z = b.axis[2];
            const float R[9] = {c + x * x * C, x * y * C - z * s, x * z * C + y * s,
                                y * x * C + z * s, c + y * y * C, y * z * C - x * s,
                                z * x * C - y * s, z * y * C + x * s, c + z * z * C};
            float roff[3], rdir[3];
            for (int row = 0; row < 3; ++row) {
                roff[row] = R[row * 3] * b.stump_offset[0] + R[row * 3 + 1] * b.stump_offset[1] + R[row * 3 + 2] * b.stump_offset[2];
                rdir[row] = R[row * 3] * b.stump_dir[0] + R[row * 3 + 1] * b.stump_dir[1] + R[row * 3 + 2] * b.stump_dir[2];
            }
            // omega x r_off: real centrifugal whip velocity flinging blood off the spinning severed end
            const float wx = x * b.spin, wy = y * b.spin, wz = z * b.spin;
            const float tang[3] = {wy * roff[2] - wz * roff[1], wz * roff[0] - wx * roff[2], wx * roff[1] - wy * roff[0]};
            for (int k = 0; k < 3; ++k) {
                pos[k] = p_ctr[k] + roff[k];
                vel[k] = p_vel[k] + tang[k] * 0.65f;
                out_dir[k] = rdir[k];
            }
            pos[1] = std::max(pos[1], b.floor_y + 0.04f);
        };
        auto push_drop = [&](GoreDrop drop) {
            drop.floor_y = b.floor_y + 0.024f;
            drop.flight = gore_drop_flight(drop);
            std::copy(p.fluid.begin(), p.fluid.end(), drop.colour);
            drop.seed = random_next(random);
            drop.material = p.material;
            state_.drops.push_back(drop);
        };
        // 1. High-pressure arterial blood burst erupting directly out of this piece's severed stump at split time!
        float s0_pos[3], s0_vel[3], s0_dir[3];
        stump_at(0.0f, s0_pos, s0_vel, s0_dir);
        const unsigned sever_base = std::clamp(amount_for(b.overkill ? 4u : 3u, level_) / 2u + 3u, 3u, 14u);
        const unsigned sever_count = cauterised ? std::max(2u, sever_base / 2u) : sever_base;
        for (unsigned i = 0; i < sever_count; ++i) {
            const float a = random_unit(random) * 2.0f * kPi;
            const float fan = (0.9f + random_unit(random) * 2.6f) * scale;
            const float jet = (1.6f + random_unit(random) * 2.8f) * scale;
            GoreDrop drop;
            std::copy_n(s0_pos, 3, drop.origin);
            drop.velocity[0] = s0_vel[0] * 0.55f + s0_dir[0] * jet + std::cos(a) * fan;
            drop.velocity[1] = std::max(1.4f, s0_vel[1] * 0.48f + s0_dir[1] * jet * 0.7f) +
                               (1.1f + random_unit(random) * 2.8f) * lift;
            drop.velocity[2] = s0_vel[2] * 0.55f + s0_dir[2] * jet + std::sin(a) * fan;
            const float glob = (i % 5u == 0u) ? 1.35f : 1.0f;
            drop.radius = std::clamp((0.040f + random_unit(random) * 0.066f) * scale * glob, 0.034f, 0.27f);
            drop.born = b.born + random_unit(random) * 0.04f;
            push_drop(drop);
        }
        // Small torn flesh, viscera and sinew scraps pulled out from each severed body part's cut
        auto push_limb_scrap = [&](const float src[3], const float base_vel[3], float born_at, float max_r, unsigned idx) {
            const float a = random_unit(random) * 2.0f * kPi;
            const float outward = (0.9f + random_unit(random) * 2.1f) * scale;
            GoreFragment scrap;
            std::copy_n(src, 3, scrap.origin);
            scrap.floor_y = b.floor_y + 0.012f;
            scrap.velocity[0] = base_vel[0] * 0.58f + std::cos(a) * outward;
            scrap.velocity[1] = std::max(1.4f, base_vel[1] * 0.45f) +
                                (1.4f + random_unit(random) * 2.6f) * lift;
            scrap.velocity[2] = base_vel[2] * 0.58f + std::sin(a) * outward;
            scrap.radius = std::clamp((0.030f + random_unit(random) * 0.044f) * scale, 0.026f, max_r);
            scrap.born = born_at;
            scrap.gravity = 24.0f;
            GoreMaterial smat = p.material;
            uint8_t sshape = shape_for_enemy(b.kind, base.material);
            std::array<float, 3> scol = p.debris;
            if (base.material == GoreMaterial::kFlesh && !cauterised && b.element != 4 && idx % 3u == 2u) {
                smat = GoreMaterial::kBone;
                sshape = 1;
                scrap.radius *= 0.72f;
                scol = {0.42f + p.fluid[0] * 0.42f, 0.34f + p.fluid[1] * 0.42f, 0.26f + p.fluid[2] * 0.42f};
            } else if (p.material == GoreMaterial::kFlesh && idx % 2u == 0u) {
                sshape = 6; // deep glossy arterial viscera bit
                scol = {std::min(1.0f, p.fluid[0] * 0.92f), std::min(1.0f, p.fluid[1] * 0.72f), std::min(1.0f, p.fluid[2] * 0.72f)};
            } else if (p.material == GoreMaterial::kFlesh) {
                sshape = 7; // shredded sinew strip
                scol = {p.debris[0] * 0.76f, p.debris[1] * 0.66f, p.debris[2] * 0.66f};
            }
            const float tint = 0.85f + random_unit(random) * 0.30f;
            for (int c = 0; c < 3; ++c) scrap.colour[c] = std::clamp(scol[c] * tint, 0.02f, 1.0f);
            scrap.bounce = material_bounce(smat) * (0.82f + random_unit(random) * 0.36f);
            const float spin = smat == GoreMaterial::kBone ? 15.0f : 10.5f;
            for (int axis = 0; axis < 3; ++axis) {
                scrap.rotation[axis] = random_unit(random) * 2.0f * kPi;
                scrap.spin[axis] = (random_unit(random) * 2.0f - 1.0f) * spin;
            }
            scrap.seed = random_next(random);
            scrap.shape = sshape;
            scrap.element = static_cast<uint8_t>(b.element);
            scrap.material = smat;
            scrap.flight = gore_fragment_path(scrap).total;
            state_.fragments.push_back(scrap);
        };
        const float scrap_cap = std::clamp(b.radius * 0.40f, 0.042f, 0.105f);
        const unsigned sever_scraps = cauterised ? 1u : std::clamp(amount_for(b.overkill ? 2u : 1u, level_) / 2u, 1u, 3u);
        for (unsigned i = 0; i < sever_scraps; ++i)
            push_limb_scrap(s0_pos, s0_vel, b.born + random_unit(random) * 0.025f, scrap_cap, i);

        // 2. Whipping 3D arterial blood ribbons streaming out of the spinning severed stump during flight!
        if (!cauterised && b.flight > 0.07f) {
            auto push_stump_ribbon = [&](float t_emit, float width_scale, float jet_mult) {
                float rpos[3], rvel[3], rdir[3];
                stump_at(t_emit, rpos, rvel, rdir);
                const float jet = (1.1f + random_unit(random) * 1.6f) * scale * jet_mult;
                GoreRibbon r;
                std::copy_n(rpos, 3, r.origin);
                r.velocity[0] = rvel[0] * 0.85f + rdir[0] * jet;
                r.velocity[1] = rvel[1] * 0.85f + rdir[1] * jet * 0.65f + (0.7f + random_unit(random) * 1.1f) * lift;
                r.velocity[2] = rvel[2] * 0.85f + rdir[2] * jet;
                r.floor_y = b.floor_y + 0.03f;
                r.gravity = b.gravity;
                r.born = b.born + t_emit;
                r.flight = gore_contact_time(r.origin[1], r.velocity[1], r.gravity, r.floor_y);
                r.duration = std::clamp(r.flight * 0.46f, 0.13f, 0.28f);
                r.width = std::clamp(b.radius * width_scale, 0.065f, 0.28f);
                std::copy(p.fluid.begin(), p.fluid.end(), r.colour);
                r.seed = random_next(random);
                r.material = p.material;
                state_.ribbons.push_back(r);
            };
            push_stump_ribbon(0.0f, 0.46f, 1.0f);
            if (b.flight > 0.15f && (b.torso || b.radius > 0.12f * scale))
                push_stump_ribbon(b.flight * 0.24f, 0.38f, 0.85f);
            if (b.flight > 0.24f && level_ >= GoreLevel::kHigh && (b.torso || b.radius > 0.16f * scale))
                push_stump_ribbon(b.flight * 0.54f, 0.30f, 0.70f);
        }

        // 3. Continuous spiraling arterial spray spluttering out of the tumbling limb's severed stump through mid-air!
        unsigned trail = std::clamp(amount_for(b.overkill ? 7u : 6u, level_), 5u, 24u);
        if (cauterised) trail = std::max(2u, (trail + 1u) / 2u);
        for (unsigned i = 0; i < trail && b.flight > 0.0f; ++i) {
            const float u = (i + 0.3f + 0.55f * random_unit(random)) / static_cast<float>(trail);
            const float t = b.flight * std::clamp(u, 0.02f, 0.98f);
            float pos[3], vel[3], dir[3];
            stump_at(t, pos, vel, dir);
            const float jet = (1.10f + random_unit(random) * 1.85f) * scale * (1.0f - 0.22f * u);
            const float scatter_a = random_unit(random) * 2.0f * kPi;
            const float scatter = (0.35f + random_unit(random) * 0.85f) * scale;
            GoreDrop drop;
            std::copy_n(pos, 3, drop.origin);
            drop.velocity[0] = vel[0] * 0.45f + dir[0] * jet + std::cos(scatter_a) * scatter;
            drop.velocity[1] = vel[1] * 0.40f + dir[1] * jet * 0.65f + (0.70f + random_unit(random) * 1.55f) * lift;
            drop.velocity[2] = vel[2] * 0.45f + dir[2] * jet + std::sin(scatter_a) * scatter;
            const float glob = (i % 4u == 0u) ? 1.32f : 1.0f;
            drop.radius = std::clamp((0.040f + random_unit(random) * 0.060f) * scale * glob, 0.034f, 0.25f);
            drop.born = b.born + t;
            push_drop(drop);
        }
        if (b.falls) continue;

        // 4. Directional splash where the severed body part slams into the floor
        const unsigned splash = std::clamp(amount_for(b.overkill ? 7u : 5u, level_) / 2u + 3u, 3u, 18u);
        float land_v[3];
        float dummy[3];
        at(b.flight, dummy, land_v);
        const float land[3] = {b.land[0], b.floor_y + 0.05f, b.land[2]};
        for (unsigned i = 0; i < splash; ++i) {
            const float a = random_unit(random) * 2.0f * kPi;
            const float outward = (0.9f + random_unit(random) * 2.4f) * scale;
            GoreDrop drop;
            std::copy_n(land, 3, drop.origin);
            drop.velocity[0] = std::cos(a) * outward + land_v[0] * 0.34f;
            drop.velocity[2] = std::sin(a) * outward + land_v[2] * 0.34f;
            drop.velocity[1] = (1.5f + random_unit(random) * 3.0f) * lift;
            drop.radius = std::clamp((0.044f + random_unit(random) * 0.062f) * scale, 0.035f, 0.27f);
            drop.born = b.born + b.flight;
            push_drop(drop);
        }
        // Immediate impact splat where the body part hits the floor
        if (!cauterised) {
            GorePool splat;
            splat.center[0] = b.land[0]; splat.center[1] = b.floor_y + 0.019f; splat.center[2] = b.land[2];
            const float sr = std::clamp(b.radius, 0.14f * scale, 0.88f * scale) * (b.overkill ? 1.12f : 0.94f);
            splat.radius_x = sr * (1.12f + random_unit(random) * 0.45f);
            splat.radius_z = splat.radius_x * (0.65f + random_unit(random) * 0.30f);
            splat.angle = std::hypot(land_v[0], land_v[2]) > 1e-3f ? std::atan2(land_v[2], land_v[0])
                                                                    : random_unit(random) * 2.0f * kPi;
            std::copy(p.fluid.begin(), p.fluid.end(), splat.colour);
            splat.alpha = 0.80f;
            splat.born = b.born + b.flight;
            splat.grow = 0.14f;
            splat.seed = random_next(random);
            splat.material = p.material;
            state_.pools.push_back(splat);
            // Knock a small wet meat/viscera bit loose where a sizeable limb slams into the floor
            if (b.radius > 0.12f * scale) {
                const float impact_vel[3] = {land_v[0] * 0.45f, 0.5f, land_v[2] * 0.45f};
                push_limb_scrap(land, impact_vel, b.born + b.flight, std::min(scrap_cap, 0.085f), 0u);
            }
        }
        // Secondary splatter on the limb's bounce impact
        if (b.bounce_t > 0.0f && !cauterised) {
            const unsigned bsplash = std::max(3u, splash / 3u);
            const float bx = (b.land[0] + b.rest[0]) * 0.5f, bz = (b.land[2] + b.rest[2]) * 0.5f;
            for (unsigned i = 0; i < bsplash; ++i) {
                const float a = random_unit(random) * 2.0f * kPi;
                const float outward = (0.55f + random_unit(random) * 1.4f) * scale;
                GoreDrop drop;
                drop.origin[0] = bx; drop.origin[1] = b.floor_y + 0.04f; drop.origin[2] = bz;
                drop.velocity[0] = std::cos(a) * outward + land_v[0] * 0.18f;
                drop.velocity[2] = std::sin(a) * outward + land_v[2] * 0.18f;
                drop.velocity[1] = (0.9f + random_unit(random) * 1.8f) * lift;
                drop.radius = std::clamp((0.036f + random_unit(random) * 0.048f) * scale, 0.03f, 0.22f);
                drop.born = b.born + b.bounce_t;
                push_drop(drop);
            }
        }
        // Bloody skid smear stretched between first impact and final rest
        const float skid = std::hypot(b.rest[0] - b.land[0], b.rest[2] - b.land[2]);
        if (!cauterised && skid > b.radius * 0.40f) {
            GorePool smear;
            smear.center[0] = (b.land[0] + b.rest[0]) * 0.5f;
            smear.center[1] = b.floor_y + 0.019f;
            smear.center[2] = (b.land[2] + b.rest[2]) * 0.5f;
            smear.radius_x = skid * 0.54f + std::clamp(b.radius * 0.92f, 0.14f, 0.68f);
            smear.radius_z = std::clamp(b.radius * 0.72f, 0.12f, 0.58f);
            smear.angle = std::atan2(b.rest[2] - b.land[2], b.rest[0] - b.land[0]);
            std::copy(p.fluid.begin(), p.fluid.end(), smear.colour);
            smear.alpha = 0.76f;
            smear.born = b.born + b.flight;
            smear.grow = std::max(0.18f, b.settle - b.flight);
            smear.seed = random_next(random);
            smear.material = p.material;
            state_.pools.push_back(smear);
        }
        // Stain nearby walls, pillars and floor where a bloody limb slams down
        if (!cauterised && b.radius > 0.10f * scale && state_.splashes.size() < 160) {
            GoreSplash sp;
            sp.center[0] = b.land[0]; sp.center[1] = b.floor_y + 0.35f; sp.center[2] = b.land[2];
            std::copy(p.fluid.begin(), p.fluid.end(), sp.colour);
            sp.radius = std::clamp(b.radius * 3.4f, 0.80f, 3.4f);
            sp.born = b.born + b.flight;
            sp.id = ++deaths_;
            state_.splashes.push_back(sp);
        }

        // 5. Blood actively spluttering & pumping out of the resting body part's severed stump in its own blood colour!
        const float spill_ang = std::atan2(b.rest_stump_dir[2], b.rest_stump_dir[0]);
        if (!cauterised) {
            const unsigned spill_pulses = b.torso ? 6u : 4u;
            const unsigned per_pulse = std::clamp(amount_for(b.torso ? 2u : 1u, level_) / 2u + 2u, 2u, 6u);
            for (unsigned pulse = 0; pulse < spill_pulses; ++pulse) {
                const float strength = std::max(0.28f, 1.0f - 0.14f * static_cast<float>(pulse));
                const float delay = 0.03f + 0.19f * static_cast<float>(pulse) + random_unit(random) * 0.05f;
                for (unsigned i = 0; i < per_pulse; ++i) {
                    const float a = spill_ang + (random_unit(random) - 0.5f) * 1.10f;
                    const float outward = (0.75f + random_unit(random) * 1.65f) * scale * strength;
                    GoreDrop drop;
                    drop.origin[0] = b.rest_stump[0];
                    drop.origin[1] = std::max(b.floor_y + 0.05f, b.rest_stump[1]);
                    drop.origin[2] = b.rest_stump[2];
                    drop.velocity[0] = std::cos(a) * outward;
                    drop.velocity[1] = (0.95f + random_unit(random) * 1.60f) * lift * strength;
                    drop.velocity[2] = std::sin(a) * outward;
                    drop.radius = std::clamp((0.038f + random_unit(random) * 0.054f) * scale, 0.034f, 0.23f);
                    drop.born = b.born + b.settle + delay + random_unit(random) * 0.04f;
                    push_drop(drop);
                }
            }
            // Short low arterial spurt ribbons out of the severed stump as body parts hit rest
            if (level_ >= GoreLevel::kMedium && (b.torso || b.radius > 0.14f * scale)) {
                const unsigned spurt_n = (b.torso && level_ >= GoreLevel::kHigh) ? 2u : 1u;
                for (unsigned sp_i = 0; sp_i < spurt_n; ++sp_i) {
                    const float decay = sp_i == 0u ? 1.0f : 0.72f;
                    GoreRibbon spurt;
                    spurt.origin[0] = b.rest_stump[0];
                    spurt.origin[1] = std::max(b.floor_y + 0.06f, b.rest_stump[1]);
                    spurt.origin[2] = b.rest_stump[2];
                    const float jet = (1.35f + random_unit(random) * 1.25f) * scale * decay;
                    spurt.velocity[0] = b.rest_stump_dir[0] * jet;
                    spurt.velocity[1] = (1.45f + random_unit(random) * 1.20f) * lift * decay;
                    spurt.velocity[2] = b.rest_stump_dir[2] * jet;
                    spurt.floor_y = b.floor_y + 0.03f;
                    spurt.gravity = 20.0f;
                    spurt.born = b.born + b.settle + 0.03f + 0.24f * static_cast<float>(sp_i);
                    spurt.flight = gore_contact_time(spurt.origin[1], spurt.velocity[1], spurt.gravity, spurt.floor_y);
                    spurt.duration = 0.18f;
                    spurt.width = std::clamp(b.radius * 0.30f * decay, 0.06f, 0.19f);
                    std::copy(p.fluid.begin(), p.fluid.end(), spurt.colour);
                    spurt.seed = random_next(random);
                    spurt.material = p.material;
                    state_.ribbons.push_back(spurt);
                }
            }
            // Directional blood pool oozing directly out of the severed stump onto the floor
            const float pool_lead = std::clamp(b.radius * 0.45f, 0.10f * scale, 0.55f * scale);
            const float stump_pool_pos[3] = {
                b.rest_stump[0] + b.rest_stump_dir[0] * pool_lead,
                b.floor_y,
                b.rest_stump[2] + b.rest_stump_dir[2] * pool_lead
            };
            rest_pool(stump_pool_pos, spill_ang, 1.32f, 0.84f, b.torso ? 1.35f : 1.15f, 2.15f, 0.02f);
        }
        // Plus seepage under the resting limb itself (small dark crust for cauterised wounds)
        rest_pool(b.rest, random_unit(random) * 2.0f * kPi, 1.0f, cauterised ? 0.58f : 0.78f,
                  cauterised ? 0.68f : 1.05f, 1.65f, 0.06f);
    }
    // the pieces' blood lands on the real floor too; the capture's copy gets the grounded remains
    ground_new(ram, pools_start, state_.marks.size(), fragments_start, drops_start);
    out.pools.insert(out.pools.end(), state_.pools.begin() + pools_start, state_.pools.end());
    out.fragments.insert(out.fragments.end(), state_.fragments.begin() + fragments_start, state_.fragments.end());
    out.drops.insert(out.drops.end(), state_.drops.begin() + drops_start, state_.drops.end());
    out.splashes.insert(out.splashes.end(), state_.splashes.begin() + splashes_start, state_.splashes.end());
    out.ribbons.insert(out.ribbons.end(), state_.ribbons.begin() + ribbons_start, state_.ribbons.end());
    // observe() capped the pools before these pieces bled: keep the retained state and the capture inside the caps
    cap_remains(state_, level_);
    cap_remains(out, level_);
}

bool gore_dismembers(uint32_t enemy_kind) {
    // Every non-boss creature type 0..29 (including Golem, Death, Gargoyle, Statue). Bosses (30..40) never break apart.
    return enemy_kind < 30;
}

const GoreProfile& gore_profile(uint32_t enemy_kind) {
    static const GoreProfile profiles[] = {
        profile("SCORPION", GoreMaterial::kIchor, {0.08f, 0.30f, 0.035f}, {0.13f, 0.20f, 0.055f}, 20, 7),
        profile("TROLL", GoreMaterial::kFlesh, {0.60f, 0.018f, 0.014f}, {0.40f, 0.045f, 0.025f}, 24, 8, 1.18f),
        profile("DEMON", GoreMaterial::kFlesh, {0.34f, 0.008f, 0.016f}, {0.26f, 0.018f, 0.018f}, 26, 9, 1.05f, true),
        profile("RAT", GoreMaterial::kFlesh, {0.44f, 0.012f, 0.012f}, {0.28f, 0.026f, 0.018f}, 14, 5, 0.72f),
        profile("GRUNT", GoreMaterial::kFlesh, {0.52f, 0.015f, 0.012f}, {0.34f, 0.04f, 0.025f}, 18, 6),
        profile("KNIGHT", GoreMaterial::kStone, {0.22f, 0.23f, 0.25f}, {0.24f, 0.27f, 0.30f}, 9, 7, 1.0f),
        profile("SNAKE", GoreMaterial::kFlesh, {0.40f, 0.026f, 0.016f}, {0.14f, 0.22f, 0.025f}, 16, 4, 0.78f),
        profile("SORCERER", GoreMaterial::kFlesh, {0.42f, 0.016f, 0.05f}, {0.27f, 0.035f, 0.18f}, 22, 7, 1.05f, true),
        profile("MUMMY", GoreMaterial::kBone, {0.50f, 0.42f, 0.28f}, {0.43f, 0.31f, 0.14f}, 10, 7, 0.95f),
        profile("SPIDER", GoreMaterial::kIchor, {0.10f, 0.36f, 0.025f}, {0.10f, 0.22f, 0.035f}, 22, 9, 0.9f),
        profile("LIZARDMAN", GoreMaterial::kFlesh, {0.42f, 0.028f, 0.012f}, {0.24f, 0.065f, 0.035f}, 20, 7),
        profile("TREEFOLK", GoreMaterial::kWood, {0.46f, 0.27f, 0.05f}, {0.26f, 0.13f, 0.045f}, 12, 10, 1.15f),
        profile("MAGGOT", GoreMaterial::kAcid, {0.40f, 0.50f, 0.035f}, {0.22f, 0.32f, 0.025f}, 25, 9, 0.9f),
        profile("ZOMBIE", GoreMaterial::kFlesh, {0.22f, 0.07f, 0.03f}, {0.17f, 0.20f, 0.065f}, 22, 8, 1.0f),
        profile("PLAGUE", GoreMaterial::kAcid, {0.26f, 0.40f, 0.025f}, {0.16f, 0.28f, 0.025f}, 28, 8, 1.0f, true),
        profile("WOLF", GoreMaterial::kFlesh, {0.50f, 0.014f, 0.012f}, {0.30f, 0.03f, 0.02f}, 17, 6, 0.9f),
        profile("ICE GRUNT", GoreMaterial::kIce, {0.62f, 0.78f, 0.90f}, {0.35f, 0.60f, 0.78f}, 15, 9, 1.05f),
        profile("ICE DEMON", GoreMaterial::kIce, {0.55f, 0.72f, 0.88f}, {0.26f, 0.52f, 0.70f}, 22, 11, 1.2f, true),
        profile("DOG", GoreMaterial::kFlesh, {0.50f, 0.012f, 0.012f}, {0.31f, 0.025f, 0.018f}, 16, 6, 0.78f),
        profile("SKELETON", GoreMaterial::kBone, {0.62f, 0.57f, 0.46f}, {0.70f, 0.61f, 0.42f}, 5, 11, 0.95f),
        profile("GHOST", GoreMaterial::kEctoplasm, {0.12f, 0.55f, 0.62f}, {0.23f, 0.70f, 0.78f}, 24, 7, 1.05f, true),
        profile("ACID", GoreMaterial::kAcid, {0.36f, 0.55f, 0.025f}, {0.16f, 0.36f, 0.025f}, 30, 10, 1.05f, true),
        profile("HAND", GoreMaterial::kFlesh, {0.47f, 0.016f, 0.012f}, {0.30f, 0.035f, 0.025f}, 15, 5, 0.72f),
        profile("IMP", GoreMaterial::kFlesh, {0.44f, 0.018f, 0.014f}, {0.29f, 0.04f, 0.025f}, 19, 6, 0.82f),
        profile("GARM2", GoreMaterial::kFlesh, {0.58f, 0.012f, 0.012f}, {0.38f, 0.03f, 0.02f}, 42, 16, 1.7f, true),
        // Type 25 is absent from the arcade type table; it keeps the statue fallback below.
        profile("STATUE", GoreMaterial::kStone, {0.36f, 0.33f, 0.28f}, {0.35f, 0.29f, 0.20f}, 10, 12, 1.35f, true),
        // Elite and boss types 26..40 (rodata 0x801278D0 / names 0x8015336C). Their body height
        // already scales the effect, so the profile scale stays near 1.
        profile("GOLEM", GoreMaterial::kStone, {0.38f, 0.35f, 0.30f}, {0.42f, 0.38f, 0.31f}, 10, 16, 1.3f, true),
        profile("DEATH", GoreMaterial::kEctoplasm, {0.10f, 0.06f, 0.16f}, {0.20f, 0.14f, 0.30f}, 26, 8, 1.1f, true),
        profile("IT", GoreMaterial::kEctoplasm, {0.38f, 0.10f, 0.55f}, {0.52f, 0.24f, 0.70f}, 22, 7, 1.0f, true),
        profile("GARGOYLE", GoreMaterial::kStone, {0.32f, 0.31f, 0.30f}, {0.33f, 0.32f, 0.30f}, 8, 14, 1.15f, true),
        profile("DRAGON", GoreMaterial::kFlesh, {0.50f, 0.020f, 0.010f}, {0.30f, 0.11f, 0.035f}, 48, 20, 1.6f, true),
        profile("CHIMERA", GoreMaterial::kFlesh, {0.56f, 0.016f, 0.012f}, {0.42f, 0.24f, 0.10f}, 44, 18, 1.45f, true),
        profile("GENIE", GoreMaterial::kEctoplasm, {0.18f, 0.40f, 0.85f}, {0.40f, 0.62f, 1.00f}, 30, 9, 1.3f, true),
        profile("DRIDER", GoreMaterial::kIchor, {0.12f, 0.38f, 0.040f}, {0.16f, 0.18f, 0.10f}, 40, 18, 1.4f, true),
        profile("PBOSS", GoreMaterial::kAcid, {0.30f, 0.46f, 0.030f}, {0.20f, 0.30f, 0.040f}, 46, 16, 1.5f, true),
        // The arcade Yeti death is an ice shatter (SEETHROUGH_03, S_YETISHATTER): ice shards and frost, not blood.
        profile("YETI", GoreMaterial::kIce, {0.66f, 0.80f, 0.92f}, {0.80f, 0.86f, 0.92f}, 30, 18, 1.4f, true),
        profile("WRAITH", GoreMaterial::kEctoplasm, {0.08f, 0.32f, 0.30f}, {0.20f, 0.50f, 0.46f}, 26, 8, 1.1f, true),
        profile("LICH", GoreMaterial::kBone, {0.40f, 0.36f, 0.42f}, {0.72f, 0.66f, 0.52f}, 6, 18, 1.2f, true),
        profile("SKORNE", GoreMaterial::kFlesh, {0.46f, 0.008f, 0.010f}, {0.24f, 0.05f, 0.06f}, 50, 20, 1.6f, true),
        profile("SKORNE", GoreMaterial::kFlesh, {0.46f, 0.008f, 0.010f}, {0.24f, 0.05f, 0.06f}, 50, 20, 1.6f, true),
        // Garm (H4) is a granite gargoyle statue that collapses to rubble: stone dust and chips.
        profile("GARM1", GoreMaterial::kStone, {0.34f, 0.33f, 0.31f}, {0.40f, 0.38f, 0.35f}, 10, 18, 1.7f, true),
    };
    static_assert(sizeof(profiles) / sizeof(profiles[0]) == 41, "one profile per arcade enemy type 0..40");
    return profiles[enemy_kind < 41 ? enemy_kind : 25];
}

void GoreTracker::clear_level() {
    state_.clear();
    dismembered_nodes_.clear();
    weapons_ = {};
    last_sounds_ = {};
    projectiles_ = {};
    generators_.clear();
    carriers_.clear();
    state_.epoch = ++epoch_;
    for (Creature& creature : creatures_) creature = Creature{};
    bosses_ = {};
    deaths_ = 0;
    sound_time_ = -1.0f;
    limb_lands_.clear();
    have_level_ = false;
}

void GoreTracker::set_enabled(bool enabled) {
    set_level(enabled ? GoreLevel::kHigh : GoreLevel::kOff);
}

void GoreTracker::set_level(GoreLevel level) {
    if (level_ == level) return;
    level_ = level;
    clear_level();
}

void GoreTracker::set_enhancements(unsigned features) {
    const unsigned disabled = enhancements_ & ~features;
    if (disabled & kProjectileFeedback) {
        weapons_ = {};
        last_sounds_ = {};
        state_.combat.clear();
        state_.combat_sounds = 0;
    }
    if (disabled & kDamageReactions) {
        state_.hits = {};
        for (auto& creature : creatures_) creature.hit = {};
    }
    if (disabled & (kDamageReactions | kDeathSpectacle)) state_.impacts.clear();
    if (disabled & kBattleMarks) state_.marks.clear();
    if (disabled & kSummoningEffects) {
        generators_.clear();
        state_.generators.clear();
        state_.summons.clear();
    }
    enhancements_ = features;
}

void GoreTracker::reset() { clear_level(); }

void GoreTracker::observe(const GuestRam& ram, const FrameState& frame, GoreState& out,
                          std::span<const SceneObject> objects) {
    dismember_.clear();
    dismembered_nodes_.clear();
    const uint32_t game_state = ram.u32(G_GAME_STATE);
    if ((level_ == GoreLevel::kOff && !enhancements_) || game_state != 0x400Fu) {
        if ((level_ == GoreLevel::kOff && !enhancements_) || (game_state & 0x4000u) == 0) clear_level();
        out.clear();
        return;
    }
    // A corrupt clock or step would poison every age and blend (NaN never expires): keep what is retained as it is.
    if (!std::isfinite(frame.game_time) || !std::isfinite(frame.dt)) { out = state_; out.combat_sounds = 0; return; }
    // The arcade clock only runs forward inside a level: a save-state load or a restart that goes back leaves
    // remains born in the future that would never expire (and sounds that would replay), so start afresh.
    if (have_level_ && sound_time_ >= 0.0f && frame.game_time < sound_time_ - 0.5f) clear_level();
    const uint32_t realm = ram.u32(G_REALM);
    const uint32_t level_data = ram.u32(G_LEVEL_HEADER);
    const uint32_t world = ram.u32(G_LEVEL_WORLD);
    if (!have_level_ || realm != realm_ || level_data != level_data_ || world != world_) {
        clear_level();
        realm_ = realm;
        level_data_ = level_data;
        world_ = world;
        have_level_ = true;
    }
    move_carried(ram);
    const GroundProbe ground(ram);
    ground_ = &ground;
    struct Release { const GroundProbe*& p; ~Release() { p = nullptr; } } release{ground_};
    const size_t pools_start = state_.pools.size(), marks_start = state_.marks.size(),
                 fragments_start = state_.fragments.size(), drops_start = state_.drops.size();

    state_.actor_nodes = {};
    state_.departing_parts.clear();
    state_.realm = realm <= 255 ? static_cast<int>(realm) : -1;
    float floor = 0.0f;
    unsigned players = 0;
    for (unsigned p = 0; p < 4; ++p) {
        const uint32_t player = 0x8021E3F0u + p * 0x964u;
        const float y = ram.f32(player + 0x38u);
        if (ram.u32(player + 0xC8u) == 1 && std::isfinite(y)) {
            state_.actor_nodes[25 + p] = ram.u32(player + 0x0Cu);
            floor += y;
            ++players;
        }
    }
    if (players) {
        floor /= players;
        const float blend = std::clamp(frame.dt * 5.0f, 0.03f, 1.0f);
        state_.floor_y = state_.has_floor ? state_.floor_y + (floor - state_.floor_y) * blend : floor;
        state_.has_floor = true;
    }
    state_.combat.clear();
    state_.combat_sounds = 0;
    if (enhancements_ & kProjectileFeedback) observe_combat(ram, frame);
    track_projectiles(ram, frame);

    const uint32_t count = std::min<uint32_t>(ram.u32(G_CREATURE_COUNT), creatures_.size());
    std::array<DeathPose, 25> poses;
    std::array<uint64_t, 25> shadow_ids{}, extra_ids{};
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t cr = G_CREATURES + i * kCreatureSize;
        if (ram.u32(cr + 0x9C)) state_.actor_nodes[i] = ram.u32(cr + 4);
    }
    // before the creature loop below updates creatures_: a spawn is matched to a creature that is new this frame
    if (enhancements_ & kSummoningEffects) observe_generators(ram, frame, count);
    if ((level_ != GoreLevel::kOff || (enhancements_ & kDismemberment)) && count && !objects.empty()) {
        // The creature node can be an invisible parent of several independent draw meshes.
        std::array<std::pair<uint32_t, unsigned>, 25> roots;
        std::array<std::pair<uint32_t, unsigned>, 50> aux_nodes;
        unsigned root_count = 0, aux_count = 0;
        for (unsigned i = 0; i < count; ++i) {
            if (!state_.actor_nodes[i]) continue;
            roots[root_count++] = {state_.actor_nodes[i], i};
            const uint32_t cr = G_CREATURES + i * kCreatureSize;
            const uint32_t sh = ram.u32(cr + 0x1BCu);
            const uint32_t ex = ram.u32(cr + 0x1C0u);
            if (sh) aux_nodes[aux_count++] = {sh, i * 2u};
            if (ex) aux_nodes[aux_count++] = {ex, i * 2u + 1u};
        }
        const auto end = roots.begin() + root_count;
        std::sort(roots.begin(), end);
        const auto aux_end = aux_nodes.begin() + aux_count;
        std::sort(aux_nodes.begin(), aux_end);
        if (root_count) for (const SceneObject& object : objects) {
            if (!object.lodrec) continue;
            const uint64_t identity = (uint64_t(object.generation) << 32) | object.node;
            if (aux_count) {
                const auto aux = std::lower_bound(aux_nodes.begin(), aux_end, object.node,
                    [](const auto& entry, uint32_t address) { return entry.first < address; });
                if (aux != aux_end && aux->first == object.node) {
                    if ((aux->second & 1u) == 0u) shadow_ids[aux->second >> 1] = identity;
                    else extra_ids[aux->second >> 1] = identity;
                }
            }
            uint32_t node = object.node;
            for (unsigned depth = 0; node && depth < 24; ++depth) {
                const auto root = std::lower_bound(roots.begin(), end, node,
                    [](const auto& entry, uint32_t address) { return entry.first < address; });
                if (root != end && root->first == node) {
                    DeathPose& pose = poses[root->second];
                    const uint32_t model = object.obj_id >> 16;
                    const uint32_t base = ram.u32(G_MODEL_BASE + 4 * model);
                    if (pose.count < pose.parts.size() && ram.ok(base)) {
                        const bool bb_card = object.mesh_type == 9 &&
                                             (object.billboard != 0 || object.billboard_applied != 0 ||
                                              (object.flags & 0x0F000000u) != 0);
                        pose.parts[pose.count++] = {model, object.lodrec, base, identity, object.world, bb_card};
                    }
                    break;
                }
                if (!ram.ok(node, 0x1Cu)) break;
                node = depth == 0 ? object.parent : ram.u32(node + 0x18u);
            }
        }
    }
    std::vector<uint32_t> hidden_roots;
    for (unsigned i = 0; i < creatures_.size(); ++i) {
        const uint32_t cr = G_CREATURES + i * kCreatureSize;
        Creature& previous = creatures_[i];
        const uint32_t state = ram.u32(cr + 0x9C);
        const uint32_t node = ram.u32(cr + 0x04);
        const uint32_t kind = ram.u32(cr);
        const bool current = i < count && state != 0;
        const uint32_t shadow_node = current ? ram.u32(cr + 0x1BCu) : 0u;
        const uint32_t extra_node = current ? ram.u32(cr + 0x1C0u) : 0u;
        if (current && ram.ok(node, 0x1Cu)) previous.carrier = ram.u32(node + 0x18u);
        const size_t pools_before = state_.pools.size(), marks_before = state_.marks.size(),
                     fragments_before = state_.fragments.size(), drops_before = state_.drops.size();
        const bool began_death = current && previous.state != 10 && state == 10 &&
                                 previous.node == node && previous.kind == kind;
        const bool vanished_in_death = !current && previous.state != 0 && previous.state != 10;
        const float health = ram.f32(cr + 0x1E4u);
        const bool same = previous.seen && current && node != 0 && previous.node == node && previous.kind == kind &&
                          !(previous.state == 10 && state != 10);
        const bool damaged = same && previous.state != 10 && std::isfinite(health) && health < previous.health;
        if (!same) { previous.hit = {}; previous.blow = {}; previous.blow_time = -1.0e9f; previous.dismembered = false; }
        if (damaged || began_death) {
            // Where the blow came from, once per hit; a death detected on a later frame reuses the lethal blow.
            const float raw_h = ram.f32(cr + 0x220u);
            const float h = std::isfinite(raw_h) ? std::clamp(raw_h, 0.4f, 10.0f) : 2.0f;
            float at[3];
            for (unsigned k = 0; k < 3; ++k) at[k] = ram.f32(cr + 0x2Cu + k * 4u);
            at[1] += h * 0.5f;
            if (damaged || !(frame.game_time - previous.blow_time < 0.3f)) {
                GoreBlow blow;
                if (std::isfinite(at[0]) && std::isfinite(at[1]) && std::isfinite(at[2])) blow = blow_at(ram, frame, at, h);
                const float dealt = damaged ? (previous.health - health) / std::max(previous.health, 1.0f) : 1.0f;
                blow.strength = std::clamp(std::isfinite(dealt) ? dealt : 1.0f, 0.0f, 2.0f);
                previous.blow = blow;
                previous.blow_time = frame.game_time;
            }
        }
        if (damaged && health > 0.0f && (enhancements_ & (kDamageReactions | kBattleMarks)) && !began_death)
            spawn_impact(ram, frame, i, false, previous.blow);
        if (damaged && health > 0.0f && !began_death && level_ != GoreLevel::kOff &&
            !(frame.game_time >= previous.spray_at && frame.game_time - previous.spray_at < 0.05f)) {
            float wound[3];
            const float floor_y = ram.f32(cr + 0x30u);
            const float raw_height = ram.f32(cr + 0x220u);
            const float h = std::isfinite(raw_height) ? std::clamp(raw_height, 0.4f, 10.0f) : 2.0f;
            for (unsigned k = 0; k < 3; ++k) wound[k] = ram.f32(cr + 0x2Cu + k * 4u);
            wound[1] = floor_y + h * 0.6f;
            if (const DeathPose& body = poses[i]; body.count) {
                // Bleed from the body's articulated parts rather than its record column.
                float c[3] = {};
                for (unsigned k = 0; k < body.count; ++k)
                    for (unsigned a = 0; a < 3; ++a) c[a] += body.parts[k].world[9 + a];
                for (unsigned a = 0; a < 3; ++a) c[a] /= static_cast<float>(body.count);
                if (std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2])) {
                    wound[0] = c[0]; wound[2] = c[2];
                    wound[1] = std::clamp(c[1], floor_y + h * 0.25f, floor_y + h * 0.9f);
                }
            }
            if (std::isfinite(wound[0]) && std::isfinite(wound[1]) && std::isfinite(wound[2])) {
                const float severity = (previous.health - health) / std::max(previous.health, 1.0f);
                spawn_hit_spray(ram, frame, i, std::clamp(severity, 0.0f, 1.0f), wound, previous.blow);
                previous.spray_at = frame.game_time;
            }
        }

        const bool killed = same && previous.state != 10 &&
            (previous.health > 0.0f ? (began_death || (damaged && health <= 0.0f))
                                     : began_death && !previous.death_seen);
        // Also catch enemies first seen already entering state 10 (e.g. one-shot on spawn frame, or scrolled into
        // view mid-death) so no qualifying enemy can ever play its death animation instead of breaking apart!
        const bool newly_dying_unseen = current && state == 10 && !previous.dismembered && !previous.death_seen &&
                                        gore_dismembers(kind) && (enhancements_ & kDismemberment);
        const bool late_dismember = current && state == 10 && !previous.dismembered &&
                                    gore_dismembers(kind) && (enhancements_ & kDismemberment) &&
                                    (poses[i].count >= 1 || previous.pose.count >= 1);
        const bool trigger_death = (previous.seen && !previous.death_seen && (killed || vanished_in_death)) ||
                                   newly_dying_unseen;
        if ((enhancements_ & kProjectileFeedback) && (damaged || killed))
            state_.combat_sounds |= CreatureThud;
        if (trigger_death) {
            static const bool death_log = std::getenv("GDL_GORE_DEATH_LOG") != nullptr;   // diagnostic: one stderr line per death
            if (death_log)
                std::fprintf(stderr, "GORE DEATH slot %u kind %u node %08X state %u->%u health %.1f->%.1f %s parts %u t %.2f\n", i, kind, node,
                             previous.state, state, previous.health, health, killed ? "killed" : vanished_in_death ? "vanished" : "dying", poses[i].count, frame.game_time);
        }
        DeathStyle death_style = DeathStyle::kRupture;
        float death_energy = 1.0f;
        uint32_t style_rng = 0x517CC1B7u ^ (kind * 0x9E3779B9u) ^ (i * 0x85EBCA6Bu) ^
                             time_bits(frame.game_time, 1000.0f) ^ ((deaths_ + 1u) * 0x27D4EB2Du);
        if (!style_rng) style_rng = 0xA511E9B3u;
        if (trigger_death || late_dismember) {
            const GoreBlow& b = frame.game_time - previous.blow_time < 0.5f ? previous.blow : GoreBlow{};
            const bool violent = gore_profile(kind).explosive || b.strength > 1.15f;
            const float pick = random_unit(style_rng);
            if (violent) {
                death_style = pick < 0.35f ? DeathStyle::kBlast :
                              pick < 0.55f ? DeathStyle::kFountain :
                              pick < 0.75f ? DeathStyle::kRupture :
                              pick < 0.90f ? DeathStyle::kCleave : DeathStyle::kSkid;
            } else {
                death_style = pick < 0.28f ? DeathStyle::kRupture :
                              pick < 0.48f ? DeathStyle::kCleave :
                              pick < 0.68f ? DeathStyle::kBlast :
                              pick < 0.84f ? DeathStyle::kFountain : DeathStyle::kSkid;
            }
            death_energy = 0.86f + random_unit(style_rng) * 0.42f;
        }
        const bool dismember_vanished = vanished_in_death &&
            (previous.health <= 0.0f || frame.game_time - previous.blow_time < 0.50f);
        const bool want_dismember = (enhancements_ & kDismemberment) && !previous.dismembered &&
            ((previous.seen && !previous.death_seen && (killed || dismember_vanished)) ||
             newly_dying_unseen || late_dismember);
        if ((trigger_death || want_dismember) && (level_ != GoreLevel::kOff || (enhancements_ & kDismemberment))) {
            for (unsigned j = 0; j < previous.pose.count; ++j)
                state_.departing_parts.push_back(previous.pose.parts[j].identity);
            if (previous.shadow_identity) state_.departing_parts.push_back(previous.shadow_identity);
            if (previous.extra_identity) state_.departing_parts.push_back(previous.extra_identity);
        }
        if (trigger_death && level_ != GoreLevel::kOff) {
            spawn_death(ram, frame, i, poses[i].count ? poses[i] : previous.pose,
                        frame.game_time - previous.blow_time < 0.5f ? previous.blow : GoreBlow{},
                        death_style, death_energy);
        } else if (trigger_death) {
            // Even when gore is Off, emit the kamikaze barrel-carrier detonation event (AI 0x12, negated to -0x12 by EnemyUnlink)
            auto rec_word = [&](unsigned offset) {
                uint32_t v;
                std::memcpy(&v, current ? ram.ptr(cr + offset) : previous.record.data() + offset, 4);
                return v;
            };
            const int16_t ai = static_cast<int16_t>(rec_word(0x2ECu) & 0xFFFFu);
            if (ai == 0x12 || ai == -0x12) {
                auto rec_scalar = [&](unsigned offset) { const uint32_t v = rec_word(offset); float f; std::memcpy(&f, &v, 4); return f; };
                const float h = std::clamp(std::isfinite(rec_scalar(0x220u)) ? rec_scalar(0x220u) : 2.0f, 0.4f, 10.0f);
                GoreBurst kb;
                for (int a = 0; a < 3; ++a) {
                    const float p = rec_scalar(0x2Cu + a * 4u);
                    kb.origin[a] = std::isfinite(p) ? p : 0.0f;
                }
                kb.origin[1] += h * 0.55f;
                kb.radius = std::max(h * 1.15f, 2.8f);
                kb.born = frame.game_time;
                kb.life = 1.25f;
                kb.kind = kGoreKamikazeBlast;
                kb.colour[0] = 1.0f; kb.colour[1] = 0.42f; kb.colour[2] = 0.08f;
                kb.material = gore_profile(current ? kind : previous.kind).material;
                state_.bursts.push_back(kb);
            }
        }
        if (want_dismember) {
            // Prefer the enemy's clean living pose right before death (previous.pose) so its body splits directly
            // from its combat stance with zero death-animation pose or white death flash; fall back to poses[i].
            auto count_real_parts = [](const DeathPose& dp) {
                unsigned n = 0;
                for (unsigned j = 0; j < dp.count; ++j) if (!dp.parts[j].billboard_card) ++n;
                return n;
            };
            const bool use_prev = (same || vanished_in_death) && count_real_parts(previous.pose) >= 1;
            const DeathPose& dpose = use_prev ? previous.pose : poses[i];
            const uint32_t dkind = current ? kind : previous.kind;
            const unsigned real_parts = count_real_parts(dpose);
            if (real_parts >= 1 && gore_dismembers(dkind)) {
                auto rec_u32 = [&](unsigned offset) {
                    uint32_t v;
                    std::memcpy(&v, current ? ram.ptr(cr + offset) : previous.record.data() + offset, 4);
                    return v;
                };
                auto rec_f32 = [&](unsigned offset) {
                    const uint32_t v = rec_u32(offset);
                    float f;
                    std::memcpy(&f, &v, 4);
                    return f;
                };
                DismemberEvent ev;
                ev.kind = dkind;
                ev.slot = i;
                ev.use_prev_pose = use_prev;
                ev.blow = frame.game_time - previous.blow_time < 0.5f ? previous.blow : GoreBlow{};
                if (ev.blow.source == BlowSource::kNone && current) {
                    const float raw_h = rec_f32(0x220u);
                    const float h = std::isfinite(raw_h) ? std::clamp(raw_h, 0.4f, 10.0f) : 2.0f;
                    float at[3] = {rec_f32(0x2Cu), rec_f32(0x30u) + h * 0.5f, rec_f32(0x34u)};
                    if (std::isfinite(at[0]) && std::isfinite(at[1]) && std::isfinite(at[2])) {
                        ev.blow = blow_at(ram, frame, at, h);
                        ev.blow.strength = 1.0f;
                    }
                }
                const float raw_h = rec_f32(0x220u), floor_y = rec_f32(0x30u);
                ev.height = std::isfinite(raw_h) ? std::clamp(raw_h, 0.4f, 10.0f) : 2.0f;
                ev.floor_y = std::isfinite(floor_y) ? floor_y : state_.floor_y;
                // Small seamless world offset between living pose and death frame (if the creature stepped slightly)
                if (use_prev && current && poses[i].count >= 1) {
                    float prev_p[3] = {}, curr_p[3] = {};
                    unsigned pn = 0, cn = 0;
                    for (unsigned j = 0; j < previous.pose.count; ++j)
                        if (!previous.pose.parts[j].billboard_card) {
                            for (int a = 0; a < 3; ++a) prev_p[a] += previous.pose.parts[j].world[9 + a];
                            ++pn;
                        }
                    for (unsigned j = 0; j < poses[i].count; ++j)
                        if (!poses[i].parts[j].billboard_card) {
                            for (int a = 0; a < 3; ++a) curr_p[a] += poses[i].parts[j].world[9 + a];
                            ++cn;
                        }
                    if (pn && cn) {
                        const float dx = curr_p[0] / cn - prev_p[0] / pn;
                        const float dy = curr_p[1] / cn - prev_p[1] / pn;
                        const float dz = curr_p[2] / cn - prev_p[2] / pn;
                        if (std::isfinite(dx) && std::isfinite(dy) && std::isfinite(dz) &&
                            dx * dx + dy * dy + dz * dz < 6.25f) {
                            ev.shift[0] = dx * 0.5f; ev.shift[1] = dy * 0.5f; ev.shift[2] = dz * 0.5f;
                        }
                    }
                }
                const int32_t flash_base = static_cast<int32_t>(rec_u32(0x1D0u));
                for (unsigned e = 0; e < 5; ++e)
                    if (flash_base == ram.i32(G_FLASH_ELEMENTS + e * 4u)) { ev.element = e; break; }
                // EnemyUnlink negates I16(cr + 0x2EC) from 0x12 to -0x12 immediately inside EnemyKill
                const int16_t ai = static_cast<int16_t>(rec_u32(0x2ECu) & 0xFFFFu);
                const bool kamikaze = (ai == 0x12 || ai == -0x12);
                ev.explosive = gore_profile(dkind).explosive || kamikaze || ev.element == 1 || ev.element == 2 || ev.element == 3;
                ev.overkill = ev.blow.strength > 1.15f || kamikaze;
                ev.style = kamikaze ? DeathStyle::kBlast : death_style;
                ev.energy = kamikaze ? std::max(death_energy, 1.45f) : death_energy;
                const bool articulated_rig = real_parts >= 4; // Golem (14-18 parts), Garm2 (13 parts): already individual real limbs!
                unsigned split_parts = 0;
                Mesh mesh;
                for (unsigned j = 0; j < dpose.count; ++j) {
                    const PosePart& part = dpose.parts[j];
                    if (part.billboard_card) continue; // hide flat 2D glow/sparkle cards; never throw them as solid limbs
                    const unsigned slot = ev.count++;
                    ev.parts[slot] = part.identity;
                    // body centre: the world position of each part's mesh centre (the object origin is the feet)
                    float local[3] = {};
                    if (ram.u32(G_MODEL_BASE + 4 * part.model) == part.model_base &&
                        decode_lod(ram, part.model, part.lodrec, mesh) && !mesh.tris.empty()) {
                        // A bomber's bomb (the red barrel it carries, part of its body mesh) bursts when it dies
                        // (EnemyKill 0x80026F84): it must not be thrown and left lying on the floor as a severed piece.
                        if (kamikaze && limb_strip_bomb(mesh)) ev.bomb_stripped = true;
                        unsigned pieces = 0;
                        if (articulated_rig) {
                            // Articulated rigs already have real separate limb nodes: keep each limb intact,
                            // only splitting an unusually large monolithic trunk on violent/explosive kills.
                            if (mesh.tris.size() >= 72 && (ev.explosive || ev.overkill || ev.style == DeathStyle::kBlast))
                                pieces = 2u;
                        } else {
                            unsigned base_pieces = limb_piece_count(mesh.tris.size(), ev.explosive || ev.overkill,
                                                                    level_ == GoreLevel::kExtreme);
                            if (real_parts >= 2 && base_pieces > 5u) base_pieces = 5u;
                            pieces = base_pieces;
                            if (base_pieces >= 2) {
                                const unsigned max_p = std::min<unsigned>(kLimbMaxPieces, base_pieces + 2u);
                                if (ev.style == DeathStyle::kCleave) {
                                    const unsigned cleave_n = random_unit(style_rng) < 0.50f ? 3u : 4u;
                                    pieces = std::min(base_pieces, cleave_n);
                                } else if (ev.style == DeathStyle::kBlast) {
                                    pieces = std::min(max_p, base_pieces + 1u + (random_unit(style_rng) < 0.55f ? 1u : 0u));
                                } else {
                                    const int delta = static_cast<int>(random_next(style_rng) % 3u) - 1;
                                    pieces = static_cast<unsigned>(std::clamp(static_cast<int>(base_pieces) + delta,
                                                                              base_pieces >= 3u ? 3 : 2,
                                                                              static_cast<int>(max_p)));
                                }
                            }
                        }
                        limb_split(mesh, pieces >= 2 ? pieces : 1u, nullptr, ev.piece[slot], ev.wound[slot]);
                        std::copy_n(ev.piece[slot][0], 3, local);
                        if (pieces >= 2) { ev.splits[slot] = static_cast<uint8_t>(pieces); ++split_parts; }
                    }
                    for (unsigned a = 0; a < 3; ++a)
                        ev.center[a] += part.world[9 + a] + (use_prev ? ev.shift[a] : 0.0f) +
                                        part.world[a] * local[0] + part.world[3 + a] * local[1] +
                                        part.world[6 + a] * local[2];
                }
                if (ev.count) for (unsigned a = 0; a < 3; ++a) ev.center[a] /= static_cast<float>(ev.count);
                if (ev.count >= 2 || split_parts) {
                    dismember_.push_back(ev);
                    state_.combat_sounds |= GoreBurstSplat;
                    gdl::push_gore_cue("BLOOD_BURST", ev.center, frame.game_time);
                    if (current) previous.dismembered = true;
                }
            }
        }
        // NEVER show the enemy's death animation when dismemberment is enabled: hide the entire creature node
        // subtree (and shadow/extra nodes) immediately as soon as it dies or enters state 10, for every frame
        // until EnemyDelete clears the slot. (Pure 2D billboard slimes kind 21 with no 3D mesh keep living-slime splats.)
        const bool slime_card_only = kind == 21u && !previous.dismembered &&
            std::all_of(poses[i].parts.begin(), poses[i].parts.begin() + poses[i].count,
                        [](const PosePart& pp) { return pp.billboard_card; });
        const bool hide_dying_body = current && (enhancements_ & kDismemberment) && gore_dismembers(kind) &&
                                     !slime_card_only && (previous.dismembered || state == 10 || killed);
        if (hide_dying_body) {
            if (node) hidden_roots.push_back(node);
            if (shadow_node) hidden_roots.push_back(shadow_node);
            if (extra_node) hidden_roots.push_back(extra_node);
            if (same && previous.shadow_node) hidden_roots.push_back(previous.shadow_node);
            if (same && previous.extra_node) hidden_roots.push_back(previous.extra_node);
            for (unsigned j = 0; j < poses[i].count; ++j)
                dismembered_nodes_.push_back(static_cast<uint32_t>(poses[i].parts[j].identity & 0xFFFFFFFFu));
        }
        if (killed && (enhancements_ & (kDeathSpectacle | kBattleMarks))) {
            spawn_impact(ram, frame, i, true, previous.blow);
            if ((enhancements_ & kDeathSpectacle) && level_ == GoreLevel::kOff)
                spawn_death(ram, frame, i, poses[i], previous.blow);
        }
        previous.death_seen = killed || newly_dying_unseen || (same && previous.death_seen);
        state_.hits[i] = previous.hit;
        previous.health = std::isfinite(health) ? health : 0.0f;
        tag_carried(ram, previous.carrier, pools_before, marks_before, fragments_before, drops_before);
        previous.node = node;
        previous.kind = kind;
        previous.state = state;
        previous.shadow_node = shadow_node;
        previous.extra_node = extra_node;
        previous.shadow_identity = current ? shadow_ids[i] : 0u;
        previous.extra_identity = current ? extra_ids[i] : 0u;
        previous.seen = current;
        if (current) std::memcpy(previous.record.data(), ram.ptr(cr), kCreatureSize);
        previous.pose.count = poses[i].count;
        std::copy_n(poses[i].parts.begin(), poses[i].count, previous.pose.parts.begin());
    }
    if (!hidden_roots.empty()) {
        std::sort(hidden_roots.begin(), hidden_roots.end());
        hidden_roots.erase(std::unique(hidden_roots.begin(), hidden_roots.end()), hidden_roots.end());
        for (uint32_t r : hidden_roots) dismembered_nodes_.push_back(r);
        // Hide EVERY descendant SceneObject under any dying creature's root, shadow, or extra node (even beyond 24 parts).
        for (const SceneObject& object : objects) {
            uint32_t n = object.node;
            for (unsigned depth = 0; n && depth < 24; ++depth) {
                if (std::binary_search(hidden_roots.begin(), hidden_roots.end(), n)) {
                    dismembered_nodes_.push_back(object.node);
                    break;
                }
                if (!ram.ok(n, 0x1Cu)) break;
                n = depth == 0 ? object.parent : ram.u32(n + 0x18u);
            }
        }
    }
    observe_bosses(ram, frame);
    ground_new(ram, pools_start, marks_start, fragments_start, drops_start);
    // Remains that fell out of the world are gone once they are far below it.
    std::erase_if(state_.fragments, [&](const GoreFragment& f) {
        return f.fall && frame.game_time - f.born > gore_fragment_path(f).contact;
    });
    std::erase_if(state_.drops, [&](const GoreDrop& d) { return d.fall && frame.game_time - d.born > d.flight; });
    // Timed remains: chunks after kGoreChunkLife, floor blood after kGoreBloodLife (both faded out by then).
    std::erase_if(state_.fragments, [&](const GoreFragment& f) { return frame.game_time - f.born > kGoreChunkLife; });
    std::erase_if(state_.drops, [&](const GoreDrop& d) { return frame.game_time - d.born - d.flight > kGoreBloodLife; });
    std::erase_if(state_.pools, [&](const GorePool& p) { return frame.game_time - p.born > kGoreBloodLife; });
    std::erase_if(state_.marks, [&](const GorePool& p) { return frame.game_time - p.born > kGoreBloodLife; });
    observe_landings(frame);
    std::sort(dismembered_nodes_.begin(), dismembered_nodes_.end());
    dismembered_nodes_.erase(std::unique(dismembered_nodes_.begin(), dismembered_nodes_.end()), dismembered_nodes_.end());
    std::sort(state_.departing_parts.begin(), state_.departing_parts.end());
    state_.departing_parts.erase(std::unique(state_.departing_parts.begin(), state_.departing_parts.end()), state_.departing_parts.end());
    std::erase_if(state_.impacts, [&](const GoreBurst& b) {
        return frame.game_time - b.born > 0.85f;
    });
    std::erase_if(state_.bursts, [&](const GoreBurst& b) {
        return frame.game_time - b.born > std::max(0.85f, b.life + 0.05f);
    });
    std::erase_if(state_.elemental, [&](const ElementalDeath& e) { return frame.game_time - e.born > kElementalDeathLife; });
    std::erase_if(state_.splashes, [&](const GoreSplash& s) { return frame.game_time - s.born > 0.35f; });
    std::erase_if(state_.ribbons, [&](const GoreRibbon& r) { return frame.game_time > r.born + r.flight + r.duration + 0.05f; });
    // retained remains grow with the per-death amounts for sustained carnage
    cap_remains(state_, level_);
    out = state_;
}

// Gore lifts above the floor (keep them clear of the surface without visibly hovering).
constexpr float kFragmentLift = 0.012f, kDropLift = 0.024f, kPoolLift = 0.018f, kMarkLift = 0.025f;

// A gib lands on the floor under where its arc comes down; hops and a slide that would take it over an edge or
// onto another level stop where it lands. Over a pit it falls out of the world.
static void ground_fragment(const GroundProbe& ground, GoreFragment& f) {
    if (f.fall) return;
    GroundHit hit;
    const Ground g = ground_arc(ground, f.origin, f.velocity, f.origin[1] + 0.5f, [&](float floor) {
        GoreFragment probe = f;
        probe.floor_y = floor + kFragmentLift;
        return gore_fragment_path(probe).contact;
    }, hit);
    if (g == Ground::kUnknown) return;
    if (g == Ground::kVoid) {
        f.fall = true;
        f.carrier = 0;
        f.floor_y = f.origin[1] - kGroundFallDepth;
        f.flight = gore_fragment_path(f).total;
        return;
    }
    f.floor_y = hit.y + kFragmentLift;
    if (hit.carrier) f.carrier = hit.carrier;
    GoreFragmentPath path = gore_fragment_path(f);
    const auto stop = gore_fragment_pose(f, path, path.total).position;
    GroundHit rest;
    if (ground.probe(stop[0], stop[2], hit.y + 0.6f, rest) != Ground::kHit || std::fabs(rest.y - hit.y) > 0.35f) {
        f.bounce = 0.0f;
        path = gore_fragment_path(f);
    }
    f.flight = path.total;
}

static void ground_drop(const GroundProbe& ground, GoreDrop& d) {
    if (d.fall) return;
    GroundHit hit;
    const Ground g = ground_arc(ground, d.origin, d.velocity, d.origin[1] + 0.5f, [&](float floor) {
        GoreDrop probe = d;
        probe.floor_y = floor + kDropLift;
        return gore_drop_flight(probe);
    }, hit);
    if (g == Ground::kUnknown) return;
    if (g == Ground::kVoid) {
        d.fall = true;
        d.carrier = 0;
        d.floor_y = d.origin[1] - kGroundFallDepth;
    } else {
        d.floor_y = hit.y + kDropLift;
        if (hit.carrier) d.carrier = hit.carrier;
    }
    d.flight = gore_drop_flight(d);
}

// A pool lies on the floor under its centre (none over a pit); one hanging over an edge or a step shrinks until its
// rim lies on the same floor. False: nothing under it.
static bool ground_pool(const GroundProbe& ground, GorePool& p, float lift) {
    GroundHit hit;
    const Ground g = ground.probe(p.center[0], p.center[2], p.center[1] + 1.5f, hit);
    if (g == Ground::kUnknown) return true;
    if (g == Ground::kVoid) return false;
    p.center[1] = hit.y + lift;
    if (hit.carrier) p.carrier = hit.carrier;
    // the rim as the renderer draws it (scene_renderer draw_pool: z axis squeezed by 0.86, wobble up to 1.08)
    const float ca = std::cos(p.angle), sa = std::sin(p.angle);
    for (unsigned tries = 0; tries < 4; ++tries) {
        const float rx = p.radius_x * 0.9f, rz = p.radius_z * 0.9f * 0.86f;
        const float rim[4][2] = {{ca * rx, sa * rx}, {-ca * rx, -sa * rx}, {-sa * rz, ca * rz}, {sa * rz, -ca * rz}};
        bool flat = true;
        for (const auto& q : rim) {
            GroundHit edge;
            if (ground.probe(p.center[0] + q[0], p.center[2] + q[1], hit.y + 0.6f, edge) != Ground::kHit ||
                std::fabs(edge.y - hit.y) > 0.3f) { flat = false; break; }
        }
        if (flat) break;
        p.radius_x *= 0.65f;
        p.radius_z *= 0.65f;
    }
    return true;
}

void GoreTracker::add_carrier(const GuestRam& ram, uint32_t node) {
    if (!node || std::any_of(carriers_.begin(), carriers_.end(), [&](const Carrier& c) { return c.node == node; })) return;
    Carrier c{node, {}};
    if (node_world(ram, node, c.world)) carriers_.push_back(c);
}

void GoreTracker::ground_new(const GuestRam& ram, size_t pools, size_t marks, size_t fragments, size_t drops) {
    const GroundProbe local(ram);
    const GroundProbe& ground = ground_ ? *ground_ : local;
    if (!ground.valid()) return;
    auto settle = [&](std::vector<GorePool>& list, size_t from, float lift) {
        if (from > list.size()) return;
        size_t keep = from;
        for (size_t i = from; i < list.size(); ++i)
            if (ground_pool(ground, list[i], lift)) {
                if (keep != i) list[keep] = list[i];
                add_carrier(ram, list[keep++].carrier);
            }
        list.resize(keep);
    };
    settle(state_.pools, pools, kPoolLift);
    settle(state_.marks, marks, kMarkLift);
    for (size_t i = fragments; i < state_.fragments.size(); ++i) {
        ground_fragment(ground, state_.fragments[i]);
        add_carrier(ram, state_.fragments[i].carrier);
    }
    for (size_t i = drops; i < state_.drops.size(); ++i) {
        ground_drop(ground, state_.drops[i]);
        add_carrier(ram, state_.drops[i].carrier);
    }
}

// Remains left on a moving carrier (the Sky boat deck) ride with it: each carrier's motion since the previous
// capture is applied rigidly to the gibs, drops, pools and marks spawned from creatures that stood on it.
void GoreTracker::move_carried(const GuestRam& ram) {
    if (carriers_.empty()) return;
    std::vector<uint32_t> used;
    auto note = [&](uint32_t c) { if (c && std::find(used.begin(), used.end(), c) == used.end()) used.push_back(c); };
    for (const GorePool& p : state_.pools) note(p.carrier);
    for (const GorePool& p : state_.marks) note(p.carrier);
    for (const GoreFragment& f : state_.fragments) note(f.carrier);
    for (const GoreDrop& d : state_.drops) note(d.carrier);
    std::erase_if(carriers_, [&](const Carrier& c) { return std::find(used.begin(), used.end(), c.node) == used.end(); });
    for (Carrier& carrier : carriers_) {
        Mat34 now, inv;
        if (!node_world(ram, carrier.node, now) || !affine_inverse(carrier.world, inv)) continue;
        const Mat34 d = mat_concat(now, inv);
        const float jump = std::fabs(now[9] - carrier.world[9]) + std::fabs(now[10] - carrier.world[10]) +
                           std::fabs(now[11] - carrier.world[11]);
        carrier.world = now;
        if (jump > 8.0f) continue;    // a teleport or a reused node, not carried motion
        float change = 0.0f;
        for (unsigned k = 0; k < 9; ++k) change = std::max(change, std::fabs(d[k] - ((k % 4) == 0 ? 1.0f : 0.0f)));
        for (unsigned k = 9; k < 12; ++k) change = std::max(change, std::fabs(d[k]));
        if (change < 1.0e-6f) continue;
        const float pool_turn = std::atan2(d[2], d[0]);
        auto point = [&](float p[3]) { float o[3]; mat_xform(d, p, o); std::memcpy(p, o, sizeof o); };
        auto vector = [&](float v[3]) { float o[3]; mat_rotate(d, v, o); std::memcpy(v, o, sizeof o); };
        // The surface under a chunk moves with the carrier: carry its floor point too.
        auto floor = [&](const float origin[3], float& y) {
            const float at[3] = {origin[0], y, origin[2]};
            float o[3];
            mat_xform(d, at, o);
            y = o[1];
        };
        auto pool = [&](GorePool& p) {
            if (p.carrier != carrier.node) return;
            point(p.center);
            p.angle += pool_turn;
        };
        for (GorePool& p : state_.pools) pool(p);
        for (GorePool& p : state_.marks) pool(p);
        for (GoreFragment& f : state_.fragments) {
            if (f.carrier != carrier.node) continue;
            floor(f.origin, f.floor_y);
            point(f.origin);
            vector(f.velocity);
        }
        for (GoreDrop& g : state_.drops) {
            if (g.carrier != carrier.node) continue;
            floor(g.origin, g.floor_y);
            point(g.origin);
            vector(g.velocity);
        }
    }
}

void GoreTracker::tag_carried(const GuestRam& ram, uint32_t carrier, size_t pools, size_t marks, size_t fragments, size_t drops) {
    if (!carrier || (pools == state_.pools.size() && marks == state_.marks.size() &&
                     fragments == state_.fragments.size() && drops == state_.drops.size())) return;
    add_carrier(ram, carrier);
    if (std::none_of(carriers_.begin(), carriers_.end(), [&](const Carrier& c) { return c.node == carrier; })) return;
    for (size_t i = pools; i < state_.pools.size(); ++i) state_.pools[i].carrier = carrier;
    for (size_t i = marks; i < state_.marks.size(); ++i) state_.marks[i].carrier = carrier;
    for (size_t i = fragments; i < state_.fragments.size(); ++i) state_.fragments[i].carrier = carrier;
    for (size_t i = drops; i < state_.drops.size(); ++i) state_.drops[i].carrier = carrier;
}

// Summoning colour of a creature kind: the energy a generator gathers matches what it makes. Saturated so the
// emissive bloom and the ray-traced effect lights pick it up.
static std::array<float, 3> summon_colour(uint32_t kind) {
    const GoreProfile& p = gore_profile(kind);
    const std::string_view name = p.name;
    if (name == "SORCERER" || name == "DEATH" || name == "IT") return {0.78f, 0.30f, 1.00f};
    switch (p.material) {
    case GoreMaterial::kIchor: return {0.42f, 1.00f, 0.18f};
    case GoreMaterial::kAcid: return {0.72f, 1.00f, 0.10f};
    case GoreMaterial::kBone: return {0.52f, 0.78f, 1.00f};
    case GoreMaterial::kIce: return {0.26f, 0.84f, 1.00f};
    case GoreMaterial::kEctoplasm: return {0.26f, 1.00f, 0.80f};
    case GoreMaterial::kStone: return {1.00f, 0.60f, 0.16f};
    case GoreMaterial::kWood: return {0.74f, 1.00f, 0.26f};
    case GoreMaterial::kGlow: return {0.80f, 0.50f, 1.00f};
    default: return {1.00f, 0.34f, 0.08f};          // flesh, charred: infernal embers
    }
}

void GoreTracker::observe_generators(const GuestRam& ram, const FrameState& frame, uint32_t creature_count) {
    constexpr uint32_t G_ITEMS = 0x8021CDA8u, G_ITEM_COUNT = 0x8021CDA0u, kItemSize = 0xD8u;
    const float now = frame.game_time;
    state_.generators.clear();
    std::erase_if(state_.summons, [&](const SummonEvent& s) { return now - s.born > kSummonLife || now < s.born - 0.5f; });

    // creatures that appeared this frame (creatures_ still holds the previous frame)
    std::array<bool, 25> fresh{};
    for (unsigned i = 0; i < creature_count && i < creatures_.size(); ++i) {
        const uint32_t cr = G_CREATURES + i * kCreatureSize;
        const uint32_t node = ram.u32(cr + 4), kind = ram.u32(cr);
        const Creature& was = creatures_[i];
        fresh[i] = ram.u32(cr + 0x9C) != 0 && node && !(was.seen && was.node == node && was.kind == kind);
        for (const SummonEvent& s : state_.summons) if (s.creature == node) fresh[i] = false;
    }
    auto claim = [&](SummonEvent& s, float reach) {
        float best = reach * reach;
        int found = -1;
        for (unsigned i = 0; i < creature_count && i < creatures_.size(); ++i) {
            if (!fresh[i]) continue;
            const uint32_t cr = G_CREATURES + i * kCreatureSize;
            float d2 = 0.0f;
            for (unsigned k = 0; k < 3; ++k) { const float d = ram.f32(cr + 0x2Cu + 4u * k) - s.source[k]; d2 += d * d; }
            if (std::isfinite(d2) && d2 < best) { best = d2; found = static_cast<int>(i); }
        }
        if (found < 0) return;
        const uint32_t cr = G_CREATURES + static_cast<uint32_t>(found) * kCreatureSize;
        fresh[found] = false;
        s.creature = ram.u32(cr + 4);
        for (unsigned k = 0; k < 3; ++k) s.origin[k] = ram.f32(cr + 0x2Cu + 4u * k);
        const float floor_y = ram.f32(cr + 0x30u), h = ram.f32(cr + 0x220u);
        if (std::isfinite(floor_y)) s.origin[1] = floor_y;
        s.height = std::isfinite(h) ? std::clamp(h, 0.6f, 10.0f) : 2.0f;
        s.colour = summon_colour(ram.u32(cr));
    };
    // a spawn seen before its creature record (or the other way round) is matched for a few frames
    for (SummonEvent& s : state_.summons)
        if (!s.creature && now - s.born < 0.12f) claim(s, s.radius * 4.0f + 10.0f);

    for (GeneratorTrack& t : generators_) t.seen = false;
    const uint32_t base = ram.u32(G_ITEMS), n = ram.u32(G_ITEM_COUNT);
    if (ram.ok(base, kItemSize) && n > 0 && n <= 4096) {
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t it = base + i * kItemSize;
            if (!ram.ok(it, kItemSize)) break;
            if (ram.u16(it + 0xACu) == 0xFFFFu) continue;                  // free slot
            const uint32_t def = ram.u32(it);
            if (!ram.ok(def, 0x50u) || ram.i32(def) != 3) continue;        // class 3: creature generator
            const int16_t kind = ram.s16(it + 0xC4u);
            const int8_t level = ram.s8(it + 0xCAu);
            if (level <= 0 || kind < 0 || ram.u8(it + 0xB7u) == 0xFFu || ram.u8(it + 0xB5u) != 0) continue;
            const uint32_t node = ram.u32(it + 4u);
            float pos[3];
            ram.floats(it + 0x2Cu, pos, 3);
            if (!node || !std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) continue;
            const int16_t timer = ram.s16(it + 0xCCu);
            const int8_t spawned = ram.s8(it + 0xC6u);
            auto track = std::find_if(generators_.begin(), generators_.end(),
                                      [&](const GeneratorTrack& g) { return g.item == it && g.node == node; });
            bool spawn = false;
            if (track == generators_.end()) {
                if (generators_.size() >= 96) continue;
                generators_.push_back({it, node, timer, std::max<int16_t>(timer, 1), spawned});
                track = generators_.end() - 1;
            } else {
                // GeneratorTimerDue counts the timer down only while a creature may spawn (players near, room,
                // not paused); GeneratorNextDelay restarts it after every spawn and the spawn count rises.
                if (timer < track->timer) track->counting_at = now;
                spawn = spawned > track->spawned || (timer > track->timer + 1 && track->timer <= 1);
                if (timer > track->timer) track->peak = std::max<int16_t>(timer, 1);
                else track->peak = std::max(track->peak, timer);
            }
            track->timer = timer;
            track->spawned = spawned;
            track->seen = true;
            const float target = now - track->counting_at < 0.30f ? 1.0f : 0.0f;
            track->active += (target - track->active) * std::clamp(frame.dt * (target > track->active ? 5.0f : 2.5f), 0.0f, 1.0f);
            // definition size_x: the footprint the spawn uses as the creature radius (size_z is the taller extent;
            // the doubled larger one is the collision radius, far wider than the model)
            const float radius = std::clamp(std::abs(ram.f32(def + 0x0Cu)), 0.6f, 4.0f);
            const auto colour = summon_colour(static_cast<uint32_t>(kind));
            if (spawn) {
                track->spawned_at = now;
                SummonEvent s;
                s.generator = node;
                std::copy_n(pos, 3, s.source);
                std::copy_n(pos, 3, s.origin);
                s.radius = radius;
                s.born = now;
                s.colour = colour;
                s.seed = node * 2654435761u ^ time_bits(now, 997.0f);
                claim(s, radius * 4.0f + 10.0f);
                if (state_.summons.size() >= 24) state_.summons.erase(state_.summons.begin());
                state_.summons.push_back(s);
            }
            GeneratorGlow g;
            g.node = node;
            std::copy_n(pos, 3, g.position);
            g.radius = radius;
            g.charge = std::clamp(1.0f - static_cast<float>(timer) / static_cast<float>(std::max<int16_t>(track->peak, 1)), 0.0f, 1.0f);
            g.active = track->active;
            g.flare = std::max(0.0f, 1.0f - (now - track->spawned_at) / 0.6f);
            g.colour = colour;
            g.seed = node * 0x9E3779B9u;
            state_.generators.push_back(g);
        }
    }
    std::erase_if(generators_, [](const GeneratorTrack& t) { return !t.seen; });
}

void GoreTracker::observe_combat(const GuestRam& ram, const FrameState& frame) {
    // Guest layouts and element order from effects.h, missiles.c and item_effects.c.
    constexpr std::array<float, 3> colours[] = {
        {1.f, .84f, .56f}, {1.f, .30f, .06f}, {.65f, .4f, 1.f},
        {.48f, .88f, 1.f}, {.55f, 1.f, .20f}
    };
    for (unsigned i = 0; i < weapons_.size(); ++i) {
        const auto player = 0x8021E3F0u + i * 0x964u;
        auto& weapon = weapons_[i];
        const auto node = state_.actor_nodes[25 + i];
        const auto flags = ram.u32(player + 0xFC) & 0xF000u;
        if (!node || node != weapon.node) weapon = {};
        else if (flags != weapon.flags) weapon.acquired = flags ? frame.game_time : -1.f;
        weapon.flags = node ? flags : 0;
        weapon.node = node;
        const float age = frame.game_time - weapon.acquired;
        if (!flags || !node || weapon.acquired < 0 || age < 0 || age >= .32f) continue;
        CombatAccent cue{CombatCue::WeaponPulse};
        cue.age = age;
        cue.colour = colours[flags & 0x8000 ? 2 : flags & 0x4000 ? 4 : 0];
        for (unsigned k = 0; k < 3; ++k)
            cue.position[k] = ram.f32(player + 0x34 + k * 4);
        cue.position[1] += 2.f * age / .32f;
        state_.combat.push_back(cue);
    }
    const float now = ram.f32(0x8021CF4Cu);
    const auto count = std::min(48u, ram.u32(0x8021CF88u));
    const auto effects_root = ram.u32(0x8021CF80u), layer = ram.u32(0x8021D198u);
    const auto scene_root = ram.u32(0x80157298u);
    const auto previous = last_sounds_;
    last_sounds_ = {};
    for (unsigned i = 0; i < count; ++i) {
        const auto effect = 0x8022D610u + i * 0xD8u;
        const auto node = ram.u32(effect);
        const float end = ram.f32(effect + 0x54);
        if (!node || !ram.ok(node, 0x6C) || !(end > now)) continue;
        CombatAccent cue{};
        cue.age = now - (end - ram.f32(effect + 0x58));
        if (!(cue.age >= -.001f)) continue;
        cue.age = std::max(0.f, cue.age);
        const auto type = ram.i32(effect + 0x4C);
        unsigned element = 0;
        const int owner = ram.s16(effect + 0xA8);
        const auto flags = ram.u32(effect + 0x50);
        ram.floats(effect + 0x6C, cue.velocity, 3);
        const bool moving = cue.velocity[0] != 0 || cue.velocity[1] != 0 || cue.velocity[2] != 0;
        const bool missile = type == 0 && (flags & 0x1000000u);
        // Thrown weapons, DAMG entries and critter/boss attacks can use a
        // numbered effect instead of MissileLaunch. Target tests against
        // creatures/players imply combat even for zero-damage status shots.
        // Geometry and object probes alone also occur on decorative effects.
        const bool attack = (flags & 8u) || ((flags & 1u) && (flags & 0x800u)) ||
                            ((flags & 15u) && ram.f32(effect + 0x98) > 0.f);
        const bool potion = type >= 0x19 && type <= 0x1C;
        const auto end_bits = ram.u32(effect + 0x54);
        const auto& last = previous[i];
        const bool same_slot = last.node == node && last.type == type && last.owner == owner;
        const bool converted = same_slot && last.projectile && !moving && cue.age < .16f &&
            ((last.cue == CombatCue::Shot && last.end != end_bits) ||
             ((last.cue == CombatCue::Chips || last.cue == CombatCue::SpellImpact) && last.end == end_bits));
        const bool projectile = !potion && (missile || converted || (attack && moving));
        if (projectile) {
            cue.cue = CombatCue::Shot;
            const auto mode = ram.u32(effect + 0xA0);
            element = mode & 15u;
            const bool empowered = (mode & 0x100000u) || (owner >= 1 && owner <= 4 && weapons_[owner - 1].flags);
            cue.luminous = empowered || element != 0;
            // Keep small arrows narrow. A large bomb or powered bolt gets a
            // broader core, capped so overlapping volleys retain silhouettes.
            const float radius = ram.f32(effect + 0x84);
            cue.scale = std::clamp(1.f + .12f * std::max(0.f, radius - 1.f), 1.f, 1.35f)
                      * (empowered ? 1.45f : 1.f);
            // EffectsUpdate swaps the tree in place on contact. EffectReset clears
            // motion, while the slot can retain the missile flag and owner.
            if (!moving) {
                if (cue.age >= .16f) continue;
                cue.cue = element ? CombatCue::SpellImpact : CombatCue::Chips;
            }
        } else if ((potion || (attack && (flags & 0x20u) && ram.f32(effect + 0xA4) > 0)) && cue.age < .36f) {
            cue.cue = CombatCue::Ring;
            element = potion ? type - 0x19 + 1 : ram.u32(effect + 0xA0) & 15u;
            cue.scale = std::clamp(ram.f32(effect + 0xA4), 2.f, 12.f);
        } else {
            if (type <= 0 || cue.age >= .16f) continue;
            while (element < 5 && ram.i32(0x8012E118u + 4 * element) != type) ++element;
            if (element == 5) continue;
            cue.cue = element ? CombatCue::SpellImpact : CombatCue::Chips;
        }
        cue.colour = colours[element < 5 ? element : 0];
        if (!place_combat_cue(ram, node, effects_root, layer, scene_root, cue)) continue;
        last_sounds_[i] = {node, end_bits, cue.cue, type, owner, projectile};
        if (cue.age < .075f && (previous[i].node != node || previous[i].end != last_sounds_[i].end ||
                               previous[i].cue != cue.cue)) {
            if (cue.cue == CombatCue::Chips) state_.combat_sounds |= SurfaceTick;
            if (cue.cue == CombatCue::Shot && !element) state_.combat_sounds |= BowSnap;
        }
        state_.combat.push_back(cue);
    }
}

static_assert(static_cast<unsigned>(GoreMaterial::kFlesh) == 0 && static_cast<unsigned>(GoreMaterial::kBone) == 2 &&
              static_cast<unsigned>(GoreMaterial::kIce) == 5 && static_cast<unsigned>(GoreMaterial::kCharred) == 8,
              "landing_sound() in combat_audio.h follows the GoreMaterial order");

// Landing sounds: every contact (first touch, then each hop) of a chunk whose time fell in the last capture interval.
// The display runs about one capture behind the guest, so the window is the previous interval, not the current one:
// the sound lands with the picture instead of a frame early.
void GoreTracker::observe_landings(const FrameState& frame) {
    const float now = frame.game_time;
    const float previous = sound_time_;
    sound_time_ = now;
    if (!(previous >= 0.0f) || !(now > previous) || now - previous > 0.5f) return;
    const float lag = now - previous;
    const float from = previous - lag, to = previous;
    for (const GoreFragment& f : state_.fragments) {
        if (f.fall || f.born > to || f.born + f.flight + 0.01f < from) continue;
        const GoreFragmentPath path = gore_fragment_path(f);
        float contact = f.born + path.contact;
        for (unsigned hop = 0; hop <= kGoreMaxHops; ++hop) {
            if (contact > to) break;
            if (contact > from) {
                const unsigned m = static_cast<unsigned>(f.material);
                state_.combat_sounds |= landing_sound(m, hop == 0);
                if (const char* cue = gdl::gore_landing_cue_name(m, hop == 0)) {
                    const float dt = contact - f.born;
                    const float land_pos[3] = {f.origin[0] + f.velocity[0] * dt, f.floor_y, f.origin[2] + f.velocity[2] * dt};
                    gdl::push_gore_cue(cue, land_pos, contact);
                }
            }
            if (hop == kGoreMaxHops || path.bounce[hop] <= 0.0f) break;
            contact += path.bounce[hop];
        }
    }
    for (const LimbLand& l : limb_lands_) {
        if (l.at > from && l.at <= to) {
            const unsigned m = static_cast<unsigned>(l.material);
            state_.combat_sounds |= landing_sound(m, l.first);
            if (const char* cue = gdl::gore_landing_cue_name(m, l.first))
                gdl::push_gore_cue(cue, l.pos, l.at);
        }
    }
    std::erase_if(limb_lands_, [&](const LimbLand& l) { return l.at < from - 0.5f; });
}

void GoreTracker::track_projectiles(const GuestRam& ram, const FrameState& frame) {
    // Same slot table and attack tests as observe_combat; positions resolved the same way (place_combat_cue).
    const auto count = std::min<uint32_t>(projectiles_.size(), ram.u32(0x8021CF88u));
    const auto effects_root = ram.u32(0x8021CF80u), layer = ram.u32(0x8021D198u);
    const auto scene_root = ram.u32(0x80157298u);
    for (unsigned i = 0; i < count; ++i) {
        const auto effect = 0x8022D610u + i * 0xD8u;
        const auto node = ram.u32(effect);
        if (!node || !ram.ok(node, 0x6C)) continue;
        float velocity[3];
        ram.floats(effect + 0x6C, velocity, 3);
        if (!std::isfinite(velocity[0]) || !std::isfinite(velocity[2]) || std::hypot(velocity[0], velocity[2]) < 1.0e-3f)
            continue;                      // landed (contact clears motion): keep the last flight record
        const auto flags = ram.u32(effect + 0x50);
        const auto type = ram.i32(effect + 0x4C);
        const bool attack = (flags & 8u) || ((flags & 1u) && (flags & 0x800u)) ||
                            ((flags & 15u) && ram.f32(effect + 0x98) > 0.f) || (type == 0 && (flags & 0x1000000u));
        if (!attack) continue;
        CombatAccent at{};
        if (!place_combat_cue(ram, node, effects_root, layer, scene_root, at)) continue;
        auto& track = projectiles_[i];
        track.node = node;
        std::copy_n(at.position, 3, track.pos);
        std::copy_n(velocity, 3, track.vel);
        track.seen = frame.game_time;
    }
}

GoreBlow GoreTracker::blow_at(const GuestRam& ram, const FrameState& frame, const float point[3], float height) const {
    GoreBlow blow;
    // A projectile that was still flying a moment ago and whose path passes the body.
    float best = 1.5f + height * 0.5f;
    for (const auto& track : projectiles_) {
        const float age = frame.game_time - track.seen;
        if (!(age >= 0.0f && age < 0.25f)) continue;
        const float speed = std::hypot(track.vel[0], track.vel[2]);
        if (speed < 1.0e-3f) continue;
        // closest approach of the body to the path from the last seen position to where it would be now (+ a frame)
        const float reach = age + 0.05f;
        const float ex = track.vel[0] * reach, ez = track.vel[2] * reach;
        const float px = point[0] - track.pos[0], pz = point[2] - track.pos[2];
        const float t = std::clamp((px * ex + pz * ez) / std::max(ex * ex + ez * ez, 1.0e-6f), 0.0f, 1.0f);
        const float d = std::hypot(px - ex * t, pz - ez * t);
        if (d < best) {
            best = d;
            blow.dir[0] = track.vel[0] / speed; blow.dir[1] = track.vel[2] / speed;
            blow.source = BlowSource::kProjectile;
        }
    }
    if (blow.source != BlowSource::kNone) return blow;
    // Otherwise a player: in melee reach if one is, else the nearest (the attacker in nearly every case).
    const float melee = 3.0f + height * 0.45f;
    float nearest = 1.0e30f, away[2] = {};
    for (unsigned i = 0; i < 4; ++i) {
        const uint32_t player = 0x8021E3F0u + i * 0x964u;
        if (ram.u32(player + 0xC8u) != 1) continue;
        const float dx = point[0] - ram.f32(player + 0x34u), dz = point[2] - ram.f32(player + 0x3Cu);
        const float d = dx * dx + dz * dz;
        if (std::isfinite(d) && d < nearest && d > 1.0e-4f) { nearest = d; away[0] = dx; away[1] = dz; }
    }
    if (!(nearest < 1.0e30f)) return blow;
    const float length = std::sqrt(nearest);
    blow.dir[0] = away[0] / length; blow.dir[1] = away[1] / length;
    blow.source = length <= melee ? BlowSource::kMelee : BlowSource::kNearestPlayer;
    return blow;
}

void GoreTracker::spawn_impact(const GuestRam& ram, const FrameState& frame, unsigned slot, bool death, const GoreBlow& blow) {
    const uint32_t cr = G_CREATURES + slot * kCreatureSize;
    const auto& profile = gore_profile(body_u32(ram, cr, 0));
    GoreBurst impact;
    const int32_t base = static_cast<int32_t>(body_u32(ram, cr, 0x1D0u));
    unsigned element = 0;
    if (base != 0) for (unsigned i = 1; i < 5; ++i) {
        if (base == ram.i32(G_FLASH_ELEMENTS + i * 4u)) { element = i; break; }
    }
    constexpr float colours[][3] = {
        {1.0f, 0.64f, 0.26f}, {1.0f, 0.24f, 0.035f}, {0.64f, 0.33f, 1.0f},
        {0.37f, 0.82f, 1.0f}, {0.54f, 1.0f, 0.14f}
    };
    for (unsigned i = 0; i < 3; ++i) {
        impact.origin[i] = body_f32(ram, cr, 0x2Cu + i * 4u);
        if (!std::isfinite(impact.origin[i])) return;
        impact.colour[i] = colours[element][i];
    }
    const float raw_height = body_f32(ram, cr, 0x220u);
    const float height = std::isfinite(raw_height) ? std::clamp(raw_height, 0.5f, 10.0f) : 2.0f;
    if (!element && profile.material == GoreMaterial::kEctoplasm) {
        impact.colour[0] = 0.25f; impact.colour[1] = 0.92f; impact.colour[2] = 1.0f;
    }
    impact.material = profile.material;
    impact.radius = height * (death ? 2.1f : 0.9f);
    impact.kind = death ? 7 : 6;
    impact.born = frame.game_time;
    if (enhancements_ & kBattleMarks) {
        GorePool mark;
        std::copy_n(impact.origin, 3, mark.center);
        mark.center[1] += 0.025f;
        mark.born = frame.game_time;   // without it the timed fade-out removes the mark on the frame it is made
        mark.radius_x = height * (death ? 0.70f : 0.22f);
        mark.radius_z = mark.radius_x * 0.73f;
        mark.seed = slot * 673u ^ frame.vbl_count * 17299u;
        mark.angle = float(mark.seed & 255u) * 0.02454f;
        for (unsigned c = 0; c < 3; ++c) mark.colour[c] = impact.colour[c] * (death ? 0.27f : 0.19f);
        mark.alpha = death ? 0.65f : 0.50f;
        mark.material = element == 1 ? GoreMaterial::kCharred : profile.material;
        state_.marks.push_back(mark);
    }
    const float floor_y = impact.origin[1];
    impact.origin[1] += height * 0.52f;
    const bool aimed = blow.source != BlowSource::kNone;
    const float dir[2] = {aimed ? blow.dir[0] : 0.0f, aimed ? blow.dir[1] : 0.0f};
    const float severity = std::clamp(blow.strength, 0.0f, 1.0f);
    if (death ? (enhancements_ & kDeathSpectacle) : (enhancements_ & kDamageReactions)) {
        // No glowing starburst: a puff of the body's own material leaves the far side of the body along the blow,
        // and on a hit the body flashes and recoils (SceneHit). Blood stays off with gore off; hard bodies still give
        // dust. A bleeding death already throws its directed blood mist (spawn_death), so it gets no second puff.
        const GoreMaterial m = profile.material;
        const bool liquid = m == GoreMaterial::kFlesh || m == GoreMaterial::kIchor || m == GoreMaterial::kAcid;
        bool puff = !(death && liquid && level_ != GoreLevel::kOff && !element);
        float colour[3];
        for (unsigned k = 0; k < 3; ++k) {
            if (liquid) colour[k] = profile.fluid[k] * 1.25f;
            else if (m == GoreMaterial::kEctoplasm) colour[k] = impact.colour[k];
            else colour[k] = profile.debris[k] * 0.6f + 0.42f * 0.4f;   // dust: the material, greyed and lighter
            if (element) colour[k] = colour[k] * 0.45f + impact.colour[k] * 0.55f;
        }
        if (liquid && level_ == GoreLevel::kOff && !element) puff = false;
        if (puff) {                                   // no attacker found: a round puff on the body
            GoreBurst p = impact;
            p.kind = kGoreHitPuff;
            p.material = element == 1 ? GoreMaterial::kCharred : m;
            std::copy_n(colour, 3, p.colour);
            p.dir[0] = dir[0]; p.dir[1] = 0.0f; p.dir[2] = dir[1];
            const float body = std::clamp(height * 0.16f, 0.12f, 1.2f);
            p.origin[0] += dir[0] * body;
            p.origin[2] += dir[1] * body;
            if (liquid && !death) gdl::push_gore_cue("BLOOD_SPRAY_HIT", p.origin, frame.game_time);
            p.radius = std::clamp(height * (0.30f + 0.25f * severity), 0.25f, 2.6f);
            if (death) {
                p.radius = std::clamp(height * (0.75f + 0.20f * std::min(blow.strength, 2.0f)), 0.6f, 6.0f);
                p.life = 0.62f;
            }
            state_.impacts.push_back(p);
        }
    }
    if (!death && (enhancements_ & kDamageReactions) && !body_ && slot < creatures_.size()) {
        auto& hit = creatures_[slot].hit;
        hit.node = ram.u32(cr + 4u);
        hit.born = frame.game_time;
        std::copy_n(impact.colour, 3, hit.colour);
        hit.dir[0] = dir[0]; hit.dir[1] = dir[1];
        hit.pivot[0] = impact.origin[0]; hit.pivot[1] = floor_y; hit.pivot[2] = impact.origin[2];
        hit.height = height;
        hit.strength = aimed ? std::max(0.25f, severity) : 0.0f;   // no attacker found: flash and freeze, no lean
    }
}

void GoreTracker::spawn_death(const GuestRam& ram, const FrameState& frame, unsigned slot,
                             const DeathPose& pose, const GoreBlow& blow,
                             DeathStyle style, float energy) {
    const uint32_t cr = G_CREATURES + slot * kCreatureSize;
    // Retirement can erase the guest record before capture. Keep the last living identity.
    const bool retired = ram.u32(cr + 0x9Cu) == 0 || slot >= ram.u32(G_CREATURE_COUNT);
    auto word = [&](unsigned offset) {
        uint32_t v;
        std::memcpy(&v, body_ ? body_ + offset : retired ? creatures_[slot].record.data() + offset : ram.ptr(cr + offset), 4);
        return v;
    };
    auto scalar = [&](unsigned offset) { const uint32_t v = word(offset); float f; std::memcpy(&f, &v, 4); return f; };
    const uint32_t kind = word(0);
    const GoreProfile& base = gore_profile(kind);
    GoreProfile p = base;
    const float height = std::clamp(std::isfinite(scalar(0x220u)) ? scalar(0x220u) : 2.0f, 0.4f, 10.0f);
    // EnemyUnlink negates I16(cr + 0x2EC) from 0x12 to -0x12 immediately inside EnemyKill
    const int16_t ai = static_cast<int16_t>(word(0x2ECu) & 0xFFFFu);
    const bool kamikaze = (ai == 0x12 || ai == -0x12);
    const int32_t flash_base = static_cast<int32_t>(word(0x1D0u));
    unsigned element = 0;
    for (unsigned i = 0; i < 5; ++i) {
        if (flash_base == ram.i32(G_FLASH_ELEMENTS + i * 4u)) { element = i; break; }
    }
    const bool explosive = p.explosive || kamikaze || element == 1 || element == 3;
    const bool overkill = blow.strength > 1.15f || kamikaze;
    const bool boss_kill = body_ != nullptr;
    if (element == 1) {
        p.material = GoreMaterial::kCharred;
        // scorched: the creature's own blood, cooked dark (red stays red, ichor green, ectoplasm blue)
        for (int k = 0; k < 3; ++k) p.fluid[k] = base.fluid[k] * 0.45f;
        p.debris = {0.14f, 0.035f, 0.02f};
    } else if (element == 2) {
        // lightning: blackened, smoking chunks that crackle for a moment (fragment element), little blood
        p.material = GoreMaterial::kCharred;
        for (int k = 0; k < 3; ++k) p.fluid[k] = base.fluid[k] * 0.40f;
        p.debris = {0.10f, 0.10f, 0.12f};
    } else if (element == 3) {
        p.material = GoreMaterial::kIce;
        p.fluid = {0.20f, 0.28f, 0.48f};
        p.debris = {0.56f, 0.64f, 0.80f};
    } else if (element == 4) {
        p.material = GoreMaterial::kAcid;
        p.fluid = {0.23f, 0.48f, 0.025f};
        p.debris = {0.18f, 0.32f, 0.025f};
    }
    // a burnt or blasted skeleton, statue or ice body leaves soot, never a blood-dark stain
    if ((element == 1 || element == 2) && (base.material == GoreMaterial::kBone || base.material == GoreMaterial::kStone ||
                                           base.material == GoreMaterial::kIce))
        p.fluid = {0.10f, 0.09f, 0.08f};
    const bool is_ice = (p.material == GoreMaterial::kIce);
    if (is_ice) p.fragments = static_cast<uint8_t>(std::min(48, static_cast<int>(p.fragments) * 2 + 6));   // shatters into abundant chunky ice shards
    if (element == 4) {                                                                   // dissolves: slumps
        p.fragments = static_cast<uint8_t>(std::max(3, p.fragments * 3 / 5));
        p.drops = static_cast<uint8_t>(p.drops / 2);
    }
    if (explosive || overkill) {
        p.fragments = static_cast<uint8_t>(std::min(is_ice ? 48 : 36, static_cast<int>(p.fragments) + (kamikaze ? 14 : explosive ? 6 : 4) + (overkill ? 4 : 0)));
        p.drops = static_cast<uint8_t>(std::min(72, static_cast<int>(p.drops) + (kamikaze ? 28 : explosive ? 16 : 8) + (overkill ? 10 : 0)));
        p.scale *= kamikaze ? 1.48f : (explosive && overkill) ? 1.38f : explosive ? 1.26f : 1.18f;
    }
    if (element == 1 || element == 2) p.drops = static_cast<uint8_t>(p.drops / 3);   // cooked: little runs
    uint32_t random = 0x9E3779B9u ^ (kind * 0x85EBCA6Bu) ^ (slot * 0xC2B2AE35u) ^
                      time_bits(frame.game_time, 1000.0f) ^ ++deaths_;
    if (!random) random = 0xA511E9B3u;

    float pos[3];
    for (int i = 0; i < 3; ++i) {
        pos[i] = scalar(0x2Cu + i * 4u);
        if (!std::isfinite(pos[i])) pos[i] = 0.0f;
    }
    // Decode only on a death. Sample the captured LOD at its articulated world transform.
    // Keep the particle RNG independent so a missing mesh doesn't change the effect's density.
    std::array<Point, kMaxPoseParts * 4> surface;
    unsigned surface_count = 0;
    Point center{};
    uint32_t sample_rng = random;
    Mesh mesh;
    for (unsigned i = 0; i < pose.count; ++i) {
        const PosePart& part = pose.parts[i];
        if (part.billboard_card) continue;
        if (ram.u32(G_MODEL_BASE + 4 * part.model) != part.model_base ||
            !decode_lod(ram, part.model, part.lodrec, mesh) || mesh.tris.empty()) continue;
        const size_t samples = std::min<size_t>(4, mesh.tris.size());
        for (size_t j = 0; j < samples && surface_count < surface.size(); ++j) {
            const size_t first = j * mesh.tris.size() / samples;
            const size_t last = (j + 1) * mesh.tris.size() / samples;
            const MeshTri& tri = mesh.tris[first + random_next(sample_rng) % (last - first)];
            if (std::max({tri.i0, tri.i1, tri.i2}) >= mesh.pos.size() / 3) continue;
            float u = random_unit(sample_rng), v = random_unit(sample_rng);
            if (u + v > 1.0f) { u = 1.0f - u; v = 1.0f - v; }
            Point local{}, world{};
            for (unsigned axis = 0; axis < 3; ++axis)
                local[axis] = (1.0f - u - v) * mesh.pos[3 * tri.i0 + axis] +
                              u * mesh.pos[3 * tri.i1 + axis] + v * mesh.pos[3 * tri.i2 + axis];
            mat_xform(part.world, local.data(), world.data());
            if (!std::all_of(world.begin(), world.end(), [](float x) { return std::isfinite(x); })) continue;
            surface[surface_count++] = world;
            for (unsigned axis = 0; axis < 3; ++axis) center[axis] += world[axis];
        }
    }
    if (surface_count) for (float& x : center) x /= static_cast<float>(surface_count);

    auto fit_to_pose = [&](float origin[3], float velocity[3], float speed, unsigned sample) {
        if (!surface_count) return;
        std::copy_n(surface[sample % surface_count].begin(), 3, origin);
        aim_from_surface(center, origin, speed, velocity);
    };
    // The killing blow carries the remains: most of them fly in a cone along it, faster for an overkill; the rest
    // keep their radial burst but never fly back at the attacker. Chunks tumble forward, over the blow axis.
    const float conf = blow.confidence();
    const float bx = blow.dir[0], bz = blow.dir[1];
    const float heading = std::atan2(bz, bx);
    const float push = std::clamp(blow.strength, 0.0f, 2.0f);
    auto along_blow = [&](float velocity[3], float outward) {
        if (conf <= 0.0f) return;
        if (random_unit(random) < 0.72f * conf) {
            const float a = heading + (random_unit(random) - 0.5f) * (1.5f - 0.35f * std::min(push, 1.0f));
            const float speed = outward * (1.15f + 0.30f * push);
            velocity[0] = std::cos(a) * speed;
            velocity[2] = std::sin(a) * speed;
        } else {
            const float back = velocity[0] * bx + velocity[2] * bz;
            if (back < 0.0f) { velocity[0] -= bx * back * 1.3f; velocity[2] -= bz * back * 1.3f; }
            velocity[0] *= 0.8f; velocity[2] *= 0.8f;
        }
    };
    // Very tall bosses already scale with their height; keep their remains inside the arena.
    const float scale = std::min(clamp_scale(height) * p.scale, 5.0f);
    // Bigger bodies throw remains wider, but not up into the overhead camera.
    const float lift = std::min(std::sqrt(scale), 1.35f);
    // Anchor at the interpolation midpoint (game_time - 0.5 * dt) so blood erupts on the exact half-frame the
    // living body splits apart instead of waiting until the next logic capture (zero shift when dt == 0).
    const float now = frame.game_time - std::clamp(frame.dt, 0.0f, 0.05f) * 0.5f;
    // frozen bodies shatter dry; acid and fire keep their runs (fire cauterised)
    const bool liquid = base.material != GoreMaterial::kBone && base.material != GoreMaterial::kStone &&
                        base.material != GoreMaterial::kIce && element != 3;
    const bool cauterised = p.material == GoreMaterial::kCharred;
    if (level_ != GoreLevel::kOff && (explosive || overkill || boss_kill || liquid)) {
        state_.combat_sounds |= GoreBurstSplat;
        // no decoded body (a boss, or a pose that did not decode): the body centre, not the world origin
        const float burst_pos[3] = {surface_count ? center[0] : pos[0], surface_count ? center[1] : pos[1] + height * 0.5f,
                                    surface_count ? center[2] : pos[2]};
        gdl::push_gore_cue(explosive ? "KAMIKAZE_GORE" : "BLOOD_BURST", burst_pos, now);
    }
    // kill-type motion: ice shards burst fast and chunky, an acid body slumps instead of bursting
    const float kill_speed = (is_ice ? 1.28f : element == 4 ? 0.45f : 1.0f) * (overkill ? 1.22f : 1.0f);
    const float kill_size = is_ice ? 1.24f : element == 4 ? 0.85f : 1.0f;
    // Boss kills detonate across 3 staggered shockwaves (0.0s, 0.22s, 0.48s) for a cataclysmic eruption.
    auto wave_delay = [&](unsigned idx) -> float {
        if (!boss_kill) return 0.0f;
        const unsigned w = idx % 3u;
        return w == 0u ? 0.0f : w == 1u ? 0.22f : 0.48f;
    };
    // Per-death style shaping so blood spray, geysers, ribbons and gibs match how the body breaks apart.
    const float death_e = std::clamp(energy, 0.75f, 1.40f);
    float style_out = 1.0f, style_up = 1.0f, style_rib_w = 1.0f;
    unsigned extra_ribbons = 0u, pulse_count = 4u;
    switch (style) {
        case DeathStyle::kCleave:
            style_out = 1.12f; style_up = 0.90f; style_rib_w = 1.22f; extra_ribbons = 1u; pulse_count = 3u;
            break;
        case DeathStyle::kBlast:
            style_out = 1.28f; style_up = 1.14f; extra_ribbons = 2u; pulse_count = 4u;
            break;
        case DeathStyle::kFountain:
            style_out = 0.78f; style_up = 1.34f; extra_ribbons = 1u; pulse_count = 5u;
            break;
        case DeathStyle::kSkid:
            style_out = 1.32f; style_up = 0.72f; pulse_count = 3u;
            break;
        case DeathStyle::kRupture:
        default:
            pulse_count = random_unit(random) < 0.5f ? 3u : 4u;
            break;
    }
    GorePool pool;
    std::memcpy(pool.center, pos, sizeof(pos));
    pool.center[1] += 0.018f;
    const float pool_var = 0.86f + random_unit(random) * 0.30f;
    pool.radius_x = scale * (0.72f + random_unit(random) * 0.55f) * pool_var * (style == DeathStyle::kSkid ? 1.22f : 1.0f);
    pool.radius_z = scale * (0.54f + random_unit(random) * 0.42f) * pool_var;
    pool.angle = random_unit(random) * 2.0f * kPi;
    if (conf > 0.0f) {
        // the pool runs out on the far side, stretched along the blow
        pool.angle = heading;
        pool.radius_x *= 1.0f + 0.25f * conf;
        pool.radius_z *= 1.0f - 0.15f * conf;
        pool.center[0] += bx * pool.radius_x * 0.55f * conf;   // its near end stays under the body
        pool.center[2] += bz * pool.radius_x * 0.55f * conf;
    }
    std::copy(p.fluid.begin(), p.fluid.end(), pool.colour);
    pool.alpha = liquid ? 0.80f : 0.44f;
    pool.seed = random_next(random);
    pool.material = p.material;
    // The main pool bleeds out from under the body after the spray lands.
    pool.born = now + (liquid ? 0.10f : 0.05f);
    pool.grow = liquid ? 1.7f : 0.45f;
    if (element == 4) {                    // the body melts into one wide puddle
        pool.radius_x *= 1.5f; pool.radius_z *= 1.5f;
        pool.alpha = 0.86f; pool.grow = 2.6f;
    }
    const unsigned pool_count = (level_ == GoreLevel::kExtreme ? 7u : level_ == GoreLevel::kHigh ? 5u : level_ == GoreLevel::kMedium ? 3u : 1u) +
                                (boss_kill ? 3u : overkill ? 1u : 0u);
    for (unsigned i = 0; i < pool_count; ++i) {
        GorePool extra = pool;
        if (i > 0) {
            const float angle = conf > 0.0f ? heading + (random_unit(random) - 0.5f) * 1.6f : pool.angle + i * 2.3999632f;
            const float spread = (0.22f + random_unit(random) * 0.45f) * scale;
            extra.center[0] += std::cos(angle) * spread;
            extra.center[2] += std::sin(angle) * spread;
            extra.radius_x *= 0.30f + random_unit(random) * 0.25f;
            extra.radius_z *= 0.35f + random_unit(random) * 0.25f;
            extra.born = pool.born + 0.15f + random_unit(random) * 0.45f;
            extra.grow = pool.grow * 0.55f;
        }
        extra.seed += i;
        state_.pools.push_back(extra);
    }

    const auto detail = level_ == GoreLevel::kOff ? GoreLevel::kMedium : level_;
    // Dry enemies scatter fragments/dust, never liquid blood on other actors.
    if (liquid && level_ != GoreLevel::kOff) {
        GoreSplash splash;
        std::copy_n(pos, 3, splash.center); splash.center[1] += height * 0.55f;
        if (surface_count) std::copy_n(center.begin(), 3, splash.center);
        std::copy(p.fluid.begin(), p.fluid.end(), splash.colour);
        splash.radius = std::clamp(scale * (1.5f + 0.5f * static_cast<unsigned>(detail)), 1.0f, 9.0f);
        splash.born = now; splash.id = deaths_;
        state_.splashes.push_back(splash);
    }
    auto push_drop = [&](GoreDrop drop) {
        drop.flight = gore_drop_flight(drop);
        std::copy(p.fluid.begin(), p.fluid.end(), drop.colour);
        drop.seed = random_next(random);
        drop.material = p.material;
        state_.drops.push_back(drop);
    };
    const unsigned drops = liquid ? (amount_for(p.drops, detail) * 4u + 1u) / 3u : 0u;
    // Half the liquid bursts out at once; the rest spurts in weakening arterial geyser pulses.
    const unsigned burst_drops = cauterised ? drops : (drops + 1u) / 2u;
    for (unsigned i = 0; i < burst_drops; ++i) {
        const float a = random_unit(random) * 2.0f * kPi;
        const float outward = (1.0f + random_unit(random) * 4.0f) * scale * (overkill ? 1.20f : 1.0f) * style_out * death_e;
        GoreDrop drop;
        drop.origin[0] = pos[0]; drop.origin[1] = pos[1] + height * (0.15f + random_unit(random) * 0.72f); drop.origin[2] = pos[2];
        drop.floor_y = pos[1] + 0.024f;
        drop.velocity[0] = std::cos(a) * outward;
        drop.velocity[1] = (2.6f + random_unit(random) * 6.8f) * lift * (explosive || overkill ? 1.18f : 1.0f) * style_up * death_e;
        drop.velocity[2] = std::sin(a) * outward;
        fit_to_pose(drop.origin, drop.velocity, outward, i);
        along_blow(drop.velocity, outward);
        // Mix fine high-speed droplets with fat arterial globs for organic splatter scale.
        const float glob = (i % 6 == 0) ? 1.45f : 1.0f;
        drop.radius = std::clamp((0.045f + random_unit(random) * 0.085f) * scale * glob, 0.04f, 0.36f);
        drop.born = now + wave_delay(i);
        push_drop(drop);
    }
    const unsigned pulse_drops = drops - burst_drops;
    const unsigned pulse_weight_sum = pulse_count * (pulse_count + 1u) / 2u;
    for (unsigned pulse = 0, emitted = 0; pulse < pulse_count && emitted < pulse_drops; ++pulse) {
        // Weakening arterial geyser pulses (3-5 pulses depending on death style).
        const unsigned share = pulse + 1u == pulse_count ? pulse_drops - emitted : pulse_drops * (pulse_count - pulse) / pulse_weight_sum;
        const float strength = (1.0f - 0.17f * static_cast<float>(pulse)) * death_e;
        const float delay = 0.08f + 0.13f * static_cast<float>(pulse) + random_unit(random) * 0.045f;
        const float jet = conf > 0.0f ? heading + (random_unit(random) - 0.5f) * (style == DeathStyle::kCleave ? 0.75f : 1.25f) : random_unit(random) * 2.0f * kPi;
        float source[3] = {pos[0], pos[1] + height * 0.72f, pos[2]};
        if (surface_count) {
            // Spurt from the highest of a few sampled wounds.
            unsigned best = random_next(random) % surface_count;
            for (unsigned k = 0; k < 3; ++k) {
                const unsigned candidate = random_next(random) % surface_count;
                if (surface[candidate][1] > surface[best][1]) best = candidate;
            }
            std::copy_n(surface[best].begin(), 3, source);
        }
        for (unsigned i = 0; i < share; ++i, ++emitted) {
            const float a = jet + (random_unit(random) - 0.5f) * 0.70f;
            const float outward = (2.3f + random_unit(random) * 3.1f) * scale * strength * style_out;
            GoreDrop drop;
            std::copy_n(source, 3, drop.origin);
            drop.floor_y = pos[1] + 0.024f;
            drop.velocity[0] = std::cos(a) * outward;
            drop.velocity[1] = (4.2f + random_unit(random) * 4.4f) * lift * strength * style_up;
            drop.velocity[2] = std::sin(a) * outward;
            drop.radius = std::clamp((0.042f + random_unit(random) * 0.068f) * scale, 0.035f, 0.28f);
            drop.born = now + delay + static_cast<float>(i) / static_cast<float>(std::max(1u, share)) * 0.055f;
            push_drop(drop);
        }
    }

    // When the enemy's real model dismembers into body parts, keep procedural chunks balanced with a few extra
    // meat/viscera gibs around the body centre alongside the severed limbs.
    const bool dismembering = dismembers() && gore_dismembers(kind) && !boss_kill;
    const unsigned base_fragments = amount_for(p.fragments, detail);
    const unsigned fragments = is_ice
        ? (base_fragments + 4u)
        : (dismembering ? std::max(4u, (base_fragments * 7u + 4u) / 10u + 2u) : base_fragments + 2u);
    const float gib_scale = dismembering ? 0.62f : 0.78f;
    const float gib_max = is_ice ? (dismembering ? 0.34f : 0.46f) : (dismembering ? 0.24f : 0.36f);
    const float bounce = material_bounce(p.material);
    const bool drip = liquid && !cauterised;
    const bool has_bones = base.material == GoreMaterial::kFlesh && element != 3 && element != 4 && p.scale >= 0.75f;
    unsigned smears = 0, splats = 0, dust = 0;
    for (unsigned i = 0; i < fragments; ++i) {
        const float a = random_unit(random) * 2.0f * kPi;
        const float outward = (1.6f + random_unit(random) * 3.8f) * scale * style_out * death_e;
        GoreFragment fragment;
        fragment.origin[0] = pos[0]; fragment.origin[1] = pos[1] + height * (0.18f + random_unit(random) * 0.68f); fragment.origin[2] = pos[2];
        fragment.floor_y = pos[1] + 0.012f;
        fragment.velocity[0] = std::cos(a) * outward;
        fragment.velocity[1] = (4.6f + random_unit(random) * 6.8f) * lift * (explosive || overkill ? 1.24f : 1.04f) * style_up * death_e;
        fragment.velocity[2] = std::sin(a) * outward;
        fit_to_pose(fragment.origin, fragment.velocity, outward, i + surface_count / 2);
        along_blow(fragment.velocity, outward);
        fragment.velocity[0] *= kill_speed; fragment.velocity[2] *= kill_speed;
        fragment.velocity[1] *= element == 4 ? 0.5f : 1.0f;
        fragment.element = static_cast<uint8_t>(element);
        fragment.radius = std::clamp((i % 6 == 0 ? 0.20f + random_unit(random) * 0.11f : 0.06f + random_unit(random) * 0.14f) * scale * gib_scale, 0.036f, gib_max) * kill_size;
        fragment.born = now + wave_delay(i);
        fragment.gravity = 24.0f;
        // Visceral anatomical variety: fleshy bodies burst into raw meat, arterial viscera, sinew strips AND exposed bloody bones/ribs!
        GoreMaterial chunk_mat = p.material;
        uint8_t chunk_shape = shape_for_enemy(kind, base.material);
        std::array<float, 3> chunk_col = p.debris;
        const float tint = 0.84f + random_unit(random) * 0.34f;
        if (has_bones && i % 5 == 1) {
            // Exposed slender blood-stained ivory rib or bone shaft that clatters across the dungeon floor
            chunk_mat = GoreMaterial::kBone;
            chunk_shape = 1;
            fragment.radius *= 0.62f;
            const float blood_coat = 0.32f + random_unit(random) * 0.35f;
            chunk_col = {0.66f * (1.0f - blood_coat) + p.fluid[0] * blood_coat,
                         0.56f * (1.0f - blood_coat) + p.fluid[1] * blood_coat,
                         0.44f * (1.0f - blood_coat) + p.fluid[2] * blood_coat};
        } else if (p.material == GoreMaterial::kFlesh && i % 4 == 2) {
            // Deep glossy arterial viscera / organ glob
            chunk_shape = 6;
            chunk_col = {std::min(1.0f, p.fluid[0] * 0.92f), std::min(1.0f, p.fluid[1] * 0.75f), std::min(1.0f, p.fluid[2] * 0.75f)};
        } else if (p.material == GoreMaterial::kFlesh && i % 6 == 3) {
            // Shredded dark sinew / flesh ribbon
            chunk_shape = 7;
            chunk_col = {p.debris[0] * 0.74f, p.debris[1] * 0.65f, p.debris[2] * 0.65f};
        } else if (p.material == GoreMaterial::kIce && i % 3 == 0) {
            // Bright frost-white crystalline ice dagger
            chunk_col = {0.78f, 0.90f, 1.0f};
        }
        for (int c = 0; c < 3; ++c) fragment.colour[c] = std::clamp(chunk_col[c] * tint, 0.02f, 1.0f);
        const float chunk_bounce = chunk_mat == p.material ? bounce : material_bounce(chunk_mat);
        fragment.bounce = chunk_bounce * (0.82f + random_unit(random) * 0.40f);
        const float spin = chunk_mat == GoreMaterial::kBone || chunk_mat == GoreMaterial::kWood ? 14.5f : 9.5f;
        for (int axis = 0; axis < 3; ++axis) {
            fragment.rotation[axis] = random_unit(random) * 2.0f * kPi;
            fragment.spin[axis] = (random_unit(random) * 2.0f - 1.0f) * spin;
        }
        if (conf > 0.0f) {
            // tumble forward: spin about up x blow = (bz, 0, -bx), with a little wobble left
            const float roll = spin * (0.85f + 0.55f * random_unit(random)) * (1.0f + 0.35f * push);
            const float share = 0.75f * conf;
            fragment.spin[0] = fragment.spin[0] * (1.0f - share) + bz * roll * share;
            fragment.spin[1] *= 1.0f - share;
            fragment.spin[2] = fragment.spin[2] * (1.0f - share) - bx * roll * share;
        }
        fragment.seed = random_next(random);
        fragment.shape = chunk_shape;
        fragment.material = chunk_mat;
        if (ground_) ground_fragment(*ground_, fragment);
        const GoreFragmentPath path = gore_fragment_path(fragment);
        fragment.flight = path.total;
        state_.fragments.push_back(fragment);
        const float landing_floor = fragment.floor_y - kFragmentLift;

        if (drip && chunk_mat != GoreMaterial::kBone) {
            // Every meaty chunk trails arterial blood drops through the air.
            const float phases[3] = {0.22f, 0.52f, 0.78f};
            const unsigned trail_n = fragment.radius > 0.085f * scale ? 3u : 2u;
            for (unsigned k = 0; k < trail_n; ++k) {
                const float t = path.contact * phases[k];
                const auto at = gore_fragment_pose(fragment, path, t).position;
                GoreDrop drop;
                std::copy(at.begin(), at.end(), drop.origin);
                drop.floor_y = pos[1] + 0.024f;
                drop.velocity[0] = fragment.velocity[0] * 0.35f;
                drop.velocity[1] = (fragment.velocity[1] - fragment.gravity * t) * 0.3f;
                drop.velocity[2] = fragment.velocity[2] * 0.35f;
                drop.radius = std::clamp(fragment.radius * 0.32f, 0.035f, 0.16f);
                drop.born = fragment.born + t;
                push_drop(drop);
            }
        }
        // Landing, by material (gore_landing gives the motion): meat leaves a smear along its slide + impact spray,
        // slime and ichor splat where they hit, hard chunks kick up a puff of dust (frost for ice) at first contact.
        const auto land = gore_fragment_pose(fragment, path, path.contact).position;
        const auto stop = gore_fragment_pose(fragment, path, path.total).position;
        const float slid = std::hypot(stop[0] - land[0], stop[2] - land[2]);
        const GoreMaterial m = chunk_mat;
        const bool slime = m == GoreMaterial::kIchor || m == GoreMaterial::kAcid;
        if (fragment.fall) continue;   // gone over the edge: no landing marks
        if (drip && chunk_mat != GoreMaterial::kBone && fragment.radius > 0.045f * scale && splats < 28u) {
            // Every wet chunk splats satellite blood droplets where it slams into the floor.
            const unsigned impact_drops = overkill ? 4u : (fragment.radius > 0.09f * scale ? 3u : 2u);
            for (unsigned d = 0; d < impact_drops; ++d) {
                const float da = random_unit(random) * 2.0f * kPi;
                const float dsp = (0.7f + random_unit(random) * 1.6f) * scale;
                GoreDrop imp;
                imp.origin[0] = land[0]; imp.origin[1] = landing_floor + 0.04f; imp.origin[2] = land[2];
                imp.floor_y = landing_floor + 0.024f;
                imp.velocity[0] = std::cos(da) * dsp + fragment.velocity[0] * 0.22f;
                imp.velocity[1] = (1.1f + random_unit(random) * 2.0f) * lift;
                imp.velocity[2] = std::sin(da) * dsp + fragment.velocity[2] * 0.22f;
                imp.radius = std::clamp(fragment.radius * 0.36f, 0.032f, 0.18f);
                imp.born = fragment.born + path.contact;
                push_drop(imp);
            }
            ++splats;
        }
        if (drip && !slime && chunk_mat != GoreMaterial::kBone && smears < 20u && (i % 3 == 0 || slid > fragment.radius * 0.95f)) {
            // a wet smear that grows as the chunk slides, from where it landed to where it stops
            GorePool smear;
            smear.center[0] = (land[0] + stop[0]) * 0.5f; smear.center[1] = landing_floor + 0.02f; smear.center[2] = (land[2] + stop[2]) * 0.5f;
            smear.radius_x = slid * 0.5f + fragment.radius * 1.7f;
            smear.radius_z = fragment.radius * 1.2f;
            smear.angle = slid > 1e-3f ? std::atan2(stop[2] - land[2], stop[0] - land[0])
                                       : std::atan2(fragment.velocity[2], fragment.velocity[0]);
            std::copy(p.fluid.begin(), p.fluid.end(), smear.colour);
            smear.alpha = 0.76f;
            smear.seed = random_next(random);
            smear.material = m;
            smear.born = fragment.born + path.contact;
            smear.grow = std::max(0.2f, path.total - path.contact);
            state_.pools.push_back(smear);
            ++smears;
        } else if (drip && slime && splats < 16u) {
            GorePool splat;
            splat.center[0] = land[0]; splat.center[1] = landing_floor + 0.02f; splat.center[2] = land[2];
            splat.radius_x = fragment.radius * (2.3f + random_unit(random) * 0.9f);
            splat.radius_z = splat.radius_x * (0.75f + random_unit(random) * 0.2f);
            splat.angle = random_unit(random) * 2.0f * kPi;
            std::copy(p.fluid.begin(), p.fluid.end(), splat.colour);
            splat.alpha = 0.82f;
            splat.seed = random_next(random);
            splat.material = m;
            splat.born = fragment.born + path.contact;
            splat.grow = 0.12f;
            state_.pools.push_back(splat);
            ++splats;
        }
        const bool hard = m == GoreMaterial::kBone || m == GoreMaterial::kStone || m == GoreMaterial::kWood ||
                          m == GoreMaterial::kIce || m == GoreMaterial::kCharred;
        if (hard && dust < 6u && (i % 2 == 0 || fragment.radius > 0.25f * scale)) {
            GoreBurst puff;
            puff.kind = kGoreHitPuff;
            puff.origin[0] = land[0]; puff.origin[1] = landing_floor + fragment.radius * 0.8f; puff.origin[2] = land[2];
            const float h = std::hypot(fragment.velocity[0], fragment.velocity[2]);
            if (h > 1e-3f) { puff.dir[0] = fragment.velocity[0] / h; puff.dir[2] = fragment.velocity[2] / h; }
            puff.radius = std::clamp(fragment.radius * 4.0f, 0.35f, 2.0f);
            puff.born = now + path.contact;
            puff.life = 0.50f;
            for (unsigned c = 0; c < 3; ++c)
                puff.colour[c] = m == GoreMaterial::kIce ? 0.78f + 0.08f * c : p.debris[c] * 0.6f + 0.42f * 0.4f;
            puff.material = m;
            state_.bursts.push_back(puff);
            ++dust;
        }
    }

    if (drip) {
        // High-pressure whipping arterial blood ribbons arcing out of the ruptured body!
        const unsigned ribbon_count = (boss_kill ? 9u : (explosive || overkill) ? 6u : (level_ >= GoreLevel::kHigh ? 5u : 3u)) + extra_ribbons;
        for (unsigned i = 0; i < ribbon_count; ++i) {
            const float a = conf > 0.0f
                ? heading + (random_unit(random) - 0.5f) * (i < 2u ? 0.9f : 2.8f)
                : (i * 2.0f * kPi / ribbon_count) + random_unit(random) * 0.7f;
            const float outward = (2.2f + random_unit(random) * 3.6f) * scale * (overkill ? 1.25f : 1.0f) * style_out * death_e;
            GoreRibbon r;
            r.origin[0] = pos[0]; r.origin[1] = pos[1] + height * (0.45f + random_unit(random) * 0.35f); r.origin[2] = pos[2];
            if (surface_count) std::copy_n(surface[(i * 3u) % surface_count].begin(), 3, r.origin);
            r.floor_y = pos[1] + 0.03f;
            r.velocity[0] = std::cos(a) * outward;
            r.velocity[1] = (4.2f + random_unit(random) * 5.2f) * lift * style_up * death_e;
            r.velocity[2] = std::sin(a) * outward;
            r.gravity = 21.0f;
            r.born = now + wave_delay(i) + (i >= 2u ? 0.05f * (i - 1u) : 0.0f);
            r.flight = gore_contact_time(r.origin[1], r.velocity[1], r.gravity, r.floor_y);
            r.duration = 0.22f + random_unit(random) * 0.12f;
            r.width = std::clamp((0.11f + random_unit(random) * 0.10f) * scale * style_rib_w, 0.08f, 0.42f);
            std::copy(p.fluid.begin(), p.fluid.end(), r.colour);
            r.seed = random_next(random);
            r.material = p.material;
            state_.ribbons.push_back(r);
        }
    }
    const bool elemental_mist = (element >= 1 && element <= 4) || is_ice;
    if (drip || elemental_mist) {
        // Billowing volumetric death mist spray: blood/ichor/ectoplasm aerosol for normal kills,
        // and elemental mist blasts (icy frost, fiery cinder, electric ozone, corrosive acid) for elemental kills.
        GoreBurst mist;
        std::memcpy(mist.origin, pos, sizeof(pos));
        mist.origin[1] += height * 0.55f;
        if (surface_count) std::copy_n(center.begin(), 3, mist.origin);
        const bool ice_blast = (element == 3 || is_ice);
        mist.radius = kamikaze ? std::max(scale * 2.55f, 2.75f) : scale * (ice_blast ? 1.65f : 1.45f);
        mist.born = now;
        mist.kind = kGoreMistBurst;
        if (kamikaze) {
            mist.life = 1.15f;
        } else if (conf > 0.0f) {
            // the spray cloud is thrown out of the far side along the blow (drawn like the hit puff)
            mist.dir[0] = bx; mist.dir[2] = bz;
            mist.origin[0] += bx * scale * 0.25f; mist.origin[2] += bz * scale * 0.25f;
            mist.radius = scale * ((ice_blast ? 1.75f : 1.6f) + 0.35f * push);
            mist.life = ice_blast ? 0.72f : 0.60f;
        }
        if (element == 1) {
            mist.colour[0] = 0.92f; mist.colour[1] = 0.30f; mist.colour[2] = 0.04f; // fiery cinder mist blast
        } else if (element == 2) {
            mist.colour[0] = 0.28f; mist.colour[1] = 0.56f; mist.colour[2] = 0.95f; // electric ozone mist blast
        } else if (ice_blast) {
            mist.colour[0] = 0.42f; mist.colour[1] = 0.78f; mist.colour[2] = 0.96f; // glacial icy frost blast
        } else if (element == 4) {
            mist.colour[0] = 0.28f; mist.colour[1] = 0.72f; mist.colour[2] = 0.06f; // corrosive acid mist blast
        } else {
            for (unsigned c = 0; c < 3; ++c) mist.colour[c] = std::min(1.0f, p.fluid[c] * (kamikaze ? 1.35f : 1.25f));
        }
        mist.material = p.material;
        state_.bursts.push_back(mist);
    }

    if (kamikaze) {
        // Kamikaze barrel-carrier detonation: emit a dedicated over-the-top blast event for GPU FX, living fog & dynamic lights
        GoreBurst kb;
        std::memcpy(kb.origin, pos, sizeof(pos));
        kb.origin[1] += height * 0.55f;
        if (surface_count) std::copy_n(center.begin(), 3, kb.origin);
        kb.radius = std::max(scale * 2.65f, 2.85f);
        kb.born = now;
        kb.life = 1.25f;
        kb.kind = kGoreKamikazeBlast;
        kb.colour[0] = 1.0f; kb.colour[1] = 0.42f; kb.colour[2] = 0.08f;
        kb.material = base.material;
        state_.bursts.push_back(kb);
    }

    if (explosive) {
        GoreBurst burst;
        std::memcpy(burst.origin, pos, sizeof(pos));
        burst.origin[1] += height * 0.45f;
        if (surface_count) std::copy_n(center.begin(), 3, burst.origin);
        burst.radius = scale * (element == 3 ? 2.2f : 1.65f);
        burst.born = now;
        burst.kind = static_cast<uint8_t>(element);
        const auto& colour = p.material == GoreMaterial::kEctoplasm ? p.fluid : (element == 1 ? std::array<float, 3>{1.0f, 0.28f, 0.025f} :
                              element == 2 ? std::array<float, 3>{0.60f, 0.72f, 1.0f} :
                              element == 3 ? std::array<float, 3>{0.72f, 0.84f, 1.0f} :
                              element == 4 ? std::array<float, 3>{0.38f, 0.82f, 0.12f} :
                              p.material == GoreMaterial::kIce ? std::array<float, 3>{0.72f, 0.84f, 1.0f} :       // frost, not blood
                              p.material == GoreMaterial::kStone ? std::array<float, 3>{0.52f, 0.48f, 0.42f} :     // rubble dust
                              p.material == GoreMaterial::kBone ? std::array<float, 3>{0.62f, 0.58f, 0.48f} :      // bone dust
                                               std::array<float, 3>{0.95f, 0.08f, 0.03f});
        std::copy(colour.begin(), colour.end(), burst.colour);
        burst.material = p.material;
        state_.bursts.push_back(burst);
    }

    if (element >= 1 && element <= 4) {
        float body[3] = {pos[0], pos[1] + height * 0.5f, pos[2]};
        if (surface_count) std::copy_n(center.begin(), 3, body);
        ElementalDeath e;
        std::copy_n(body, 3, e.position);
        e.height = height; e.born = now; e.element = static_cast<uint8_t>(element); e.seed = random_next(random);
        state_.elemental.push_back(e);
        // Puffs that rise from the remains (drawn without the GPU effects too): fire and lightning smoke,
        // acid vapour; ice gives one low cold breath.
        const unsigned puffs = element == 3 ? 1u : 3u;
        for (unsigned k = 0; k < puffs; ++k) {
            GoreBurst s;
            s.kind = kGoreHitPuff;
            std::copy_n(body, 3, s.origin);
            s.origin[0] += (random_unit(random) - 0.5f) * scale * 0.65f;
            s.origin[2] += (random_unit(random) - 0.5f) * scale * 0.65f;
            s.origin[1] = pos[1] + height * (element == 3 ? 0.2f : 0.35f);
            s.born = now + 0.08f + k * (element == 4 ? 0.30f : 0.18f);
            s.life = element == 3 ? 0.75f : 1.15f;
            s.rise = element == 3 ? 0.35f : height * 0.85f;
            s.radius = scale * (element == 3 ? 1.0f : 0.55f + 0.08f * k);
            const float smoke[3] = {0.17f, 0.16f, 0.15f}, vapour[3] = {0.42f, 0.80f, 0.22f}, frost[3] = {0.80f, 0.88f, 0.96f};
            const float* c = element == 4 ? vapour : element == 3 ? frost : smoke;
            std::copy_n(c, 3, s.colour);
            s.material = element == 4 ? GoreMaterial::kAcid : element == 3 ? GoreMaterial::kIce : GoreMaterial::kCharred;
            state_.bursts.push_back(s);
        }
    }
}

void GoreTracker::spawn_hit_spray(const GuestRam& ram, const FrameState& frame, unsigned slot,
                                  float severity, const float wound[3], const GoreBlow& blow) {
    const uint32_t cr = G_CREATURES + slot * kCreatureSize;
    const GoreProfile& p = gore_profile(body_u32(ram, cr, 0));
    const float raw_height = body_f32(ram, cr, 0x220u);
    const float height = std::isfinite(raw_height) ? std::clamp(raw_height, 0.4f, 10.0f) : 2.0f;
    const float scale = std::min(clamp_scale(height) * p.scale, 5.0f);
    // Bigger bodies throw remains wider, but not up into the overhead camera.
    const float lift = std::min(std::sqrt(scale), 1.35f);
    const float floor = body_f32(ram, cr, 0x30u);
    if (!std::isfinite(floor)) return;
    uint32_t random = 0x7F4A7C15u ^ (slot * 0x9E3779B9u) ^
                      time_bits(frame.game_time, 4096.0f) ^ (++sprays_ * 0x85EBCA6Bu);
    if (!random) random = 0x2545F491u;

    // Blood leaves the far side of the body along the blow.
    const float heading = blow.source != BlowSource::kNone ? std::atan2(blow.dir[1], blow.dir[0])
                                                           : random_unit(random) * 2.0f * kPi;
    const bool liquid = p.material != GoreMaterial::kBone && p.material != GoreMaterial::kStone &&
                        p.material != GoreMaterial::kIce;
    const float weight = std::clamp(0.35f + severity, 0.35f, 1.35f);
    if (liquid) {
        const unsigned base = std::clamp(static_cast<unsigned>(p.drops * 0.42f * weight + 0.5f), 4u, 20u);
        const unsigned count = std::max(3u, static_cast<unsigned>(static_cast<float>(amount_for(base, level_) / 2u) * (1.0f + 0.35f * (spray_boost_ - 1.0f))));
        for (unsigned i = 0; i < count; ++i) {
            // Tight high-velocity arterial exit-wound jet mixed with wider spray
            const bool jet = i < count / 2u;
            const float a = heading + (random_unit(random) - 0.5f) * (jet ? 0.65f : 1.45f);
            const float outward = (jet ? 2.2f + random_unit(random) * 3.6f : 1.3f + random_unit(random) * 2.8f) * scale * (0.75f + 0.32f * weight);
            GoreDrop drop;
            std::copy_n(wound, 3, drop.origin);
            drop.origin[0] += (random_unit(random) - 0.5f) * 0.2f * scale;
            drop.origin[2] += (random_unit(random) - 0.5f) * 0.2f * scale;
            drop.floor_y = floor + 0.024f;
            drop.velocity[0] = std::cos(a) * outward;
            drop.velocity[1] = (1.5f + random_unit(random) * 4.6f) * lift;
            drop.velocity[2] = std::sin(a) * outward;
            drop.radius = std::clamp((0.038f + random_unit(random) * 0.062f) * scale, 0.032f, 0.25f) * spray_boost_;
            drop.born = frame.game_time + random_unit(random) * 0.045f;
            drop.flight = gore_drop_flight(drop);
            std::copy(p.fluid.begin(), p.fluid.end(), drop.colour);
            drop.seed = random_next(random);
            drop.material = p.material;
            state_.drops.push_back(drop);
        }
        // Heavy non-lethal blows knock off small flesh/viscera bits and stain nearby heroes & walls!
        if (severity > 0.30f && level_ >= GoreLevel::kMedium) {
            const unsigned bits = std::clamp(static_cast<unsigned>(1u + severity * 2.5f), 1u, level_ == GoreLevel::kExtreme ? 4u : 2u);
            for (unsigned i = 0; i < bits; ++i) {
                const float a = heading + (random_unit(random) - 0.5f) * 1.2f;
                const float outward = (1.6f + random_unit(random) * 2.8f) * scale;
                GoreFragment bit;
                std::copy_n(wound, 3, bit.origin);
                bit.floor_y = floor + 0.012f;
                bit.velocity[0] = std::cos(a) * outward;
                bit.velocity[1] = (2.4f + random_unit(random) * 3.8f) * lift;
                bit.velocity[2] = std::sin(a) * outward;
                bit.radius = std::clamp((0.045f + random_unit(random) * 0.06f) * scale, 0.038f, 0.16f) * spray_boost_;
                bit.born = frame.game_time;
                bit.bounce = material_bounce(p.material);
                for (int axis = 0; axis < 3; ++axis) {
                    bit.rotation[axis] = random_unit(random) * 2.0f * kPi;
                    bit.spin[axis] = (random_unit(random) * 2.0f - 1.0f) * 11.0f;
                }
                std::copy(p.debris.begin(), p.debris.end(), bit.colour);
                bit.seed = random_next(random);
                bit.shape = shape_for_enemy(body_u32(ram, cr, 0), p.material);
                bit.material = p.material;
                bit.flight = gore_fragment_path(bit).total;
                state_.fragments.push_back(bit);
            }
        }
        if (severity > 0.42f && state_.splashes.size() < 96) {
            GoreSplash sp;
            std::copy_n(wound, 3, sp.center);
            std::copy(p.fluid.begin(), p.fluid.end(), sp.colour);
            sp.radius = std::clamp(scale * (0.9f + 0.6f * severity) * spray_boost_, 0.6f, 4.5f);
            sp.born = frame.game_time;
            sp.id = ++deaths_;
            state_.splashes.push_back(sp);
        }
        if (severity > 0.35f) {
            GoreRibbon r;
            std::copy_n(wound, 3, r.origin);
            const float outward = (2.6f + random_unit(random) * 2.4f) * scale * spray_boost_;
            r.floor_y = floor + 0.03f;
            r.velocity[0] = std::cos(heading) * outward;
            r.velocity[1] = (2.4f + random_unit(random) * 2.8f) * lift;
            r.velocity[2] = std::sin(heading) * outward;
            r.gravity = 21.0f;
            r.born = frame.game_time;
            r.flight = gore_contact_time(r.origin[1], r.velocity[1], r.gravity, r.floor_y);
            r.duration = 0.16f;
            r.width = std::clamp(0.09f * scale * spray_boost_, 0.06f, 0.26f);
            std::copy(p.fluid.begin(), p.fluid.end(), r.colour);
            r.seed = random_next(random);
            r.material = p.material;
            state_.ribbons.push_back(r);
        }
        if (severity > 0.45f) {
            GorePool drip_pool;
            drip_pool.center[0] = wound[0] + std::cos(heading) * 0.35f * scale;
            drip_pool.center[1] = floor + 0.018f;
            drip_pool.center[2] = wound[2] + std::sin(heading) * 0.35f * scale;
            drip_pool.radius_x = scale * (0.28f + 0.24f * severity);
            drip_pool.radius_z = drip_pool.radius_x * 0.72f;
            drip_pool.angle = heading;
            std::copy(p.fluid.begin(), p.fluid.end(), drip_pool.colour);
            drip_pool.alpha = 0.70f;
            drip_pool.born = frame.game_time + 0.08f;
            drip_pool.grow = 0.65f;
            drip_pool.seed = random_next(random);
            drip_pool.material = p.material;
            state_.pools.push_back(drip_pool);
        }
        return;
    }
    // Bone, stone and ice chip instead of bleeding.
    const unsigned chips = std::clamp(static_cast<unsigned>(static_cast<float>(amount_for(1u + static_cast<unsigned>(severity * 2.0f), level_) / 2u) * spray_boost_ * 0.75f + 0.5f), 1u, 9u);
    for (unsigned i = 0; i < chips; ++i) {
        const float a = heading + (random_unit(random) - 0.5f) * 1.6f;
        const float outward = (1.0f + random_unit(random) * 2.4f) * scale;
        GoreFragment chip;
        std::copy_n(wound, 3, chip.origin);
        chip.floor_y = floor + 0.012f;
        chip.velocity[0] = std::cos(a) * outward;
        chip.velocity[1] = (2.5f + random_unit(random) * 3.5f) * lift;
        chip.velocity[2] = std::sin(a) * outward;
        chip.radius = std::clamp((0.05f + random_unit(random) * 0.07f) * scale, 0.04f, 0.18f) * spray_boost_;
        chip.born = frame.game_time;
        chip.bounce = material_bounce(p.material);
        for (int axis = 0; axis < 3; ++axis) {
            chip.rotation[axis] = random_unit(random) * 2.0f * kPi;
            chip.spin[axis] = (random_unit(random) * 2.0f - 1.0f) * 12.0f;
        }
        std::copy(p.debris.begin(), p.debris.end(), chip.colour);
        chip.seed = random_next(random);
        chip.shape = shape_for(p.material);
        chip.material = p.material;
        chip.flight = gore_fragment_path(chip).total;
        state_.fragments.push_back(chip);
    }
}


uint32_t GoreTracker::body_u32(const GuestRam& ram, uint32_t cr, unsigned offset) const {
    if (!body_) return ram.u32(cr + offset);
    uint32_t v;
    std::memcpy(&v, body_ + offset, 4);
    return v;
}

float GoreTracker::body_f32(const GuestRam& ram, uint32_t cr, unsigned offset) const {
    const uint32_t v = body_u32(ram, cr, offset);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

// Boss critters (src/game/critter.h): +0 type record, +8 node, +0x30 position, +0x4C hit centre, +0x228 main
// record of a part, +0x23C health; type +0x8C body height, +0xFC file (+0x18 int16 behaviour kind, 4 = boss).
// The level type (0x8021D16C) of a boss level is the enemy type of its boss (0x1E Dragon .. 0x28 Garm), which
// picks the gore profile; parts (the Chimera heads) bleed as their boss. Read-only, like the creature path.
void GoreTracker::observe_bosses(const GuestRam& ram, const FrameState& frame) {
    static const bool log = std::getenv("GDL_GORE_BOSS_LOG") != nullptr;   // diagnostic: one stderr line per boss event
    constexpr uint32_t G_CRITTERS = 0x80236990u, kCritterSize = 0x288u;
    constexpr uint32_t G_CRITTERS_ON = 0x8021D15Cu, G_LEVEL_TYPE = 0x8021D16Cu;
    const int32_t level_type = ram.i32(G_LEVEL_TYPE);
    const bool boss_level = level_type >= 0x1E && level_type <= 0x28;
    const uint32_t count = boss_level ? std::min<uint32_t>(ram.u32(G_CRITTERS_ON), bosses_.size()) : 0u;
    auto boss_type = [&](uint32_t type) {
        if (!ram.ok(type + 0xFCu)) return false;
        const uint32_t file = ram.u32(type + 0xFCu);
        return ram.ok(file + 0x18u, 2) && ram.s16(file + 0x18u) == 4;
    };
    if (log) {
        static unsigned n = 0;
        if (++n % 240u == 1u) {
            const uint32_t t0 = ram.u32(G_CRITTERS), f0 = ram.ok(t0 + 0xFCu) ? ram.u32(t0 + 0xFCu) : 0u;
            std::fprintf(stderr, "GORE BOSS diag level_type 0x%X count %u rec0 type 0x%X file 0x%X kind %d" "%s", level_type, ram.u32(G_CRITTERS_ON), t0, f0, ram.ok(f0 + 0x18u, 2) ? int(ram.s16(f0 + 0x18u)) : -99, "\n");
        }
    }
    for (unsigned i = 0; i < bosses_.size(); ++i) {
        BossTrack& track = bosses_[i];
        const uint32_t rec = G_CRITTERS + i * kCritterSize;
        const uint32_t type = i < count ? ram.u32(rec) : 0u;
        bool boss = type != 0 && boss_type(type);
        if (type != 0 && !boss) {
            const uint32_t parent = ram.u32(rec + 0x228u);
            boss = parent != 0 && ram.ok(parent) && boss_type(ram.u32(parent));
        }
        if (!boss) { track = BossTrack{}; continue; }
        const uint32_t node = ram.u32(rec + 0x08u);
        const float health = ram.f32(rec + 0x23Cu);
        if (!(track.seen && track.record == rec && track.type == type && track.node == node)) {
            track = BossTrack{};
            track.record = rec; track.type = type; track.node = node;
            track.seen = true;
            track.health = std::isfinite(health) ? health : 0.0f;
            track.dead = !(track.health > 0.0f);
            if (log) std::fprintf(stderr, "GORE BOSS seen slot %u type 0x%X level_type 0x%X health %.0f t %.2f host %.3f\n", i, type, unsigned(level_type), track.health, frame.game_time, std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
            continue;
        }
        // The death move (0x11, CritterDrive) starts when the health drops to zero and plays until the record is freed; it is
        // read as well as the health so a kill is seen even when a test harness rewrites the health every frame.
        bool dying = false;
        {
            // `type` is only validated by boss_type() on the direct path; the part-of-a-boss path accepts any pointer
            const uint32_t moves = ram.ok(type, 0x104u) ? ram.u32(type + 0x100u) : 0u;
            const int index = ram.ok(rec + 0x100u, 2) ? ram.s16(rec + 0x100u) : -1;
            const uint32_t move = moves + static_cast<uint32_t>(index) * 0x80u;
            dying = index >= 0 && index < 256 && moves != 0 && ram.ok(move, 4) && ram.u32(move) == 0x11u;
        }
        const bool damaged = !track.dead && ((std::isfinite(health) && health < track.health) || dying);
        const bool killed = damaged && (!(health > 0.0f) || dying);
        if (damaged) {
            float h = ram.ok(type, 0x90u) ? ram.f32(type + 0x8Cu) : 4.0f;
            h = std::isfinite(h) ? std::clamp(h, 0.4f, 10.0f) : 4.0f;
            body_buf_ = {};
            auto put = [&](unsigned offset, uint32_t v) { std::memcpy(body_buf_.data() + offset, &v, 4); };
            auto putf = [&](unsigned offset, float f) { uint32_t v; std::memcpy(&v, &f, 4); put(offset, v); };
            put(0x00u, static_cast<uint32_t>(level_type));
            put(0x04u, node);
            put(0x9Cu, 1u);
            putf(0x1E4u, health);
            putf(0x220u, h);
            put(0x1D0u, ram.u32(G_FLASH_ELEMENTS));   // element 0: no elemental tint
            float centre[3];
            for (unsigned k = 0; k < 3; ++k) centre[k] = ram.f32(rec + 0x4Cu + k * 4u);
            const bool centred = std::isfinite(centre[0]) && std::isfinite(centre[1]) && std::isfinite(centre[2]);
            // The critter origin (+0x30) is not on the ground (the Dragon's sits 14 units above its hit centre, which put its
            // sprays under a ceiling floor and its death burst high above the head). The body stands under the hit centre on the
            // heroes' floor, kept within one body height of the centre.
            for (unsigned k = 0; k < 3; ++k) putf(0x2Cu + k * 4u, centred ? centre[k] : ram.f32(rec + 0x30u + k * 4u));
            if (centred) {
                const float low = centre[1] - 1.2f * h, high = centre[1] - 0.15f * h;
                putf(0x30u, std::clamp(state_.has_floor && std::isfinite(state_.floor_y) ? state_.floor_y : centre[1] - 0.55f * h, low, high));
            }
            GoreBlow blow;
            if (centred) blow = blow_at(ram, frame, centre, h);
            float dealt = (track.health - health) / std::max(track.health, 1.0f);
            if (killed && !(dealt >= 1.0f)) dealt = 1.0f;       // the finishing blow reads as a whole health bar at least
            blow.strength = std::clamp(std::isfinite(dealt) ? dealt : 1.0f, 0.0f, 2.0f);
            track.blow = blow;
            track.blow_time = frame.game_time;
            const unsigned slot = 25u + i;      // seeds only: no creature slot is read or written
            body_ = body_buf_.data();
            if (log) std::fprintf(stderr, "GORE BOSS %s slot %u health %.0f -> %.0f dealt %.3f blow (%.2f %.2f %.2f) t %.2f host %.3f\n", killed ? "KILL" : "hit", i, track.health, health, dealt, centre[0], centre[1], centre[2], frame.game_time, std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
            if (killed) {
                if (level_ != GoreLevel::kOff) spawn_death(ram, frame, slot, DeathPose{}, blow);
                if (enhancements_ & (kDeathSpectacle | kBattleMarks)) {
                    spawn_impact(ram, frame, slot, true, blow);
                    if ((enhancements_ & kDeathSpectacle) && level_ == GoreLevel::kOff)
                        spawn_death(ram, frame, slot, DeathPose{}, blow);
                }
                if (enhancements_ & kProjectileFeedback) state_.combat_sounds |= CreatureThud;
            } else {
                if (enhancements_ & (kDamageReactions | kBattleMarks)) spawn_impact(ram, frame, slot, false, blow);
                // A boss takes many small hits (flame, rapid fire): one spray at most every 0.15 s.
                if (level_ != GoreLevel::kOff && centred &&
                    !(frame.game_time >= track.spray_at && frame.game_time - track.spray_at < 0.15f)) {
                    // A boss is several times a creature's size and takes many small hits, so the spray is scaled up to read at the
                    // camera distance of a boss arena.
                    const size_t drops_before = state_.drops.size(), chips_before = state_.fragments.size();
                    spray_boost_ = 2.2f;
                    spawn_hit_spray(ram, frame, slot, std::clamp(dealt * 20.0f, 0.0f, 1.0f), centre, blow);
                    if (log) std::fprintf(stderr, "GORE BOSS spray +%zu drops +%zu chips wound (%.2f %.2f %.2f) floor %.2f pos (%.2f %.2f %.2f)\n", state_.drops.size() - drops_before, state_.fragments.size() - chips_before, centre[0], centre[1], centre[2], body_f32(ram, 0, 0x30u), body_f32(ram, 0, 0x2Cu), body_f32(ram, 0, 0x30u), body_f32(ram, 0, 0x34u));
                    spray_boost_ = 1.0f;
                    track.spray_at = frame.game_time;
                }
            }
            body_ = nullptr;
        }
        if (killed) track.dead = true;
        track.health = std::isfinite(health) ? health : 0.0f;
    }
}

} // namespace gdl::scene
