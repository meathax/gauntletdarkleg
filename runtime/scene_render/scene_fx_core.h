#pragma once
// CPU bookkeeping of the GPU effects (no Direct3D here, so tests/scene_fx_tests.cpp can exercise it):
//   DecalPool       bounded, expiring set of projected decals with de-duplication and distance fade
//   FxSpawnBook     fractional spawn accumulators for continuous sources and "newborn" detection of the game's
//                   own particles, stable across interpolated display frames
//   FootprintTracker  wet footprints: an actor that stood in liquid leaves a few fading prints
// Nothing here reads or writes guest state; every input is a SceneFrame value the renderer already has.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace gdl::scene_render {

enum class DecalKind : uint8_t { kScorch = 0, kBlood, kAcid, kCrack, kFootprint, kRune, kFrost, kWet };

inline bool decal_is_liquid(DecalKind k) {
    return k == DecalKind::kBlood || k == DecalKind::kAcid || k == DecalKind::kWet;
}

struct DecalDesc {
    float pos[3] = {};             // world, on or just above the surface it lands on
    float radius = 1.0f;           // half extent across the surface
    float yaw = 0.0f;
    float below = 2.2f, above = 0.6f;   // projection volume along world up, relative to pos.y
    float born = 0.0f, life = 60.0f, fade_out = 10.0f, fade_in = 0.12f;   // game seconds
    float rgb[3] = {0.2f, 0.2f, 0.2f}; // multiplicative tint (stains) or glow colour (rune, frost)
    float opacity = 0.8f;
    float glow = 0.0f;
    float wet = 0.0f;
    float flip = 1.0f;             // footprints: +1 / -1 (left / right)
    uint32_t seed = 1;
    DecalKind kind = DecalKind::kScorch;
};

// Opacity over the life of a decal: fade in, hold, fade out. 0 outside [born, born + life].
inline float decal_envelope(const DecalDesc& d, float now) {
    const float age = now - d.born;
    if (age < 0.0f || age >= d.life) return 0.0f;
    const float in = d.fade_in > 0.0f ? std::clamp(age / d.fade_in, 0.0f, 1.0f) : 1.0f;
    const float left = d.life - age;
    const float out = d.fade_out > 0.0f ? std::clamp(left / d.fade_out, 0.0f, 1.0f) : 1.0f;
    return in * out;
}

// Distance fade towards the camera: 1 up to `start`, 0 from `end`.
inline float decal_distance_fade(float distance, float start, float end) {
    if (distance <= start) return 1.0f;
    if (distance >= end) return 0.0f;
    const float t = (distance - start) / (end - start);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

class DecalPool {
public:
    explicit DecalPool(size_t capacity = 64) : capacity_(std::max<size_t>(capacity, 1)) { items_.reserve(capacity_); }
    void set_capacity(size_t capacity) {
        capacity_ = std::max<size_t>(capacity, 1);
        while (items_.size() > capacity_) evict_one();
    }
    size_t capacity() const { return capacity_; }
    size_t size() const { return items_.size(); }
    const std::vector<DecalDesc>& items() const { return items_; }
    void clear() { items_.clear(); }

    // Adds a decal. A decal of the same kind that lies within 0.6 radius, was born within 0.8 s and is as
    // large is refreshed instead of stacking a second one (bursts of particle events on one spot). At
    // capacity the decal that expires first is replaced, unless the newcomer would expire sooner than all.
    bool add(const DecalDesc& d, float now) {
        if (!(d.life > 0.0f) || !(d.radius > 0.0f)) return false;
        for (DecalDesc& e : items_) {
            if (e.kind != d.kind || now - e.born > 0.8f || e.radius < d.radius * 0.6f) continue;
            const float dx = e.pos[0] - d.pos[0], dz = e.pos[2] - d.pos[2];
            if (dx * dx + dz * dz < 0.36f * std::max(e.radius, d.radius) * std::max(e.radius, d.radius) &&
                std::fabs(e.pos[1] - d.pos[1]) < 1.5f) {
                e.opacity = std::min(1.0f, std::max(e.opacity, d.opacity) + 0.05f);
                e.glow = std::max(e.glow, d.glow);
                return true;
            }
        }
        if (items_.size() >= capacity_) {
            size_t victim = 0;
            float soonest = items_[0].born + items_[0].life;
            for (size_t i = 1; i < items_.size(); ++i) {
                const float end = items_[i].born + items_[i].life;
                if (end < soonest) { soonest = end; victim = i; }
            }
            if (d.born + d.life < soonest) return false;
            items_[victim] = d;
            return true;
        }
        items_.push_back(d);
        return true;
    }
    // Drops expired decals. `now` going backwards by more than a second (a new level, a seek) clears the pool.
    void expire(float now) {
        if (now + 1.0f < last_now_) items_.clear();
        last_now_ = now;
        items_.erase(std::remove_if(items_.begin(), items_.end(),
                                    [&](const DecalDesc& d) { return now >= d.born + d.life || now + 1.0f < d.born; }),
                     items_.end());
    }
    // Liquid on the ground at (x, z): the strongest wet decal covering that point, 0 when dry.
    float wetness_at(float x, float y, float z, float now) const {
        float best = 0.0f;
        for (const DecalDesc& d : items_) {
            if (!decal_is_liquid(d.kind) || std::fabs(y - d.pos[1]) > 1.5f) continue;
            const float dx = x - d.pos[0], dz = z - d.pos[2];
            const float r = d.radius * 0.7f;
            if (dx * dx + dz * dz > r * r) continue;
            best = std::max(best, decal_envelope(d, now) * d.opacity);
        }
        return best;
    }
private:
    void evict_one() {
        size_t victim = 0;
        for (size_t i = 1; i < items_.size(); ++i)
            if (items_[i].born + items_[i].life < items_[victim].born + items_[victim].life) victim = i;
        items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(victim));
    }
    std::vector<DecalDesc> items_;
    size_t capacity_;
    float last_now_ = -1.0e9f;
};

// Deterministic 32-bit hash for seeds and thinning.
inline uint32_t fx_hash(uint32_t a, uint32_t b = 0, uint32_t c = 0) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
inline float fx_unit(uint32_t h) { return static_cast<float>(h >> 8) * (1.0f / 16777216.0f); }

class FxSpawnBook {
public:
    // Split screen renders one picture as several panes. `first_frame` is the frame of the picture's first pane: a
    // continuous source emits once per picture, in the first pane that shows it. Not called: every frame is a picture.
    void begin_picture(uint32_t first_frame) { picture_ = first_frame; }
    // Continuous source: whole particles to emit this frame for `rate` per second, carrying the fraction.
    uint32_t accumulate(uint64_t key, float rate, float dt, uint32_t frame) {
        Slot& s = slots_[key];
        if (picture_ && s.frame != frame && s.frame >= picture_) return 0;   // an earlier pane served it
        s.frame = frame;
        s.fraction += std::max(0.0f, rate) * std::max(0.0f, dt);
        const uint32_t whole = static_cast<uint32_t>(std::min(s.fraction, 64.0f));
        s.fraction -= static_cast<float>(whole);
        if (s.fraction > 4.0f) s.fraction = 0.0f;
        return whole;
    }
    // An effect object (explosion, splat, torch): true the first frame its identity key is seen.
    bool first_sight(uint64_t key, uint32_t frame) {
        auto [it, inserted] = seen_.try_emplace(key, frame);
        it->second = frame;
        return inserted;
    }
    // A particle of the game's own ring: true the first time it is seen young, or when its slot was reused
    // (its age dropped). Ages are in game ticks; interpolated frames only move ages forward.
    bool newborn(uint32_t psys, uint16_t slot, float age, uint32_t frame) {
        const uint64_t key = (static_cast<uint64_t>(psys) << 16) | slot;
        auto [it, inserted] = ages_.try_emplace(key, Age{age, frame});
        Age& a = it->second;
        bool born = false;
        if (inserted) born = age < 1.6f;
        else born = age + 0.4f < a.last;
        a.last = age; a.frame = frame;
        return born;
    }
    // Forget sources and particles not seen for `keep` frames; call once per frame.
    void prune(uint32_t frame, uint32_t keep = 240) {
        if ((frame & 63u) != 0) return;
        for (auto it = slots_.begin(); it != slots_.end();) it = frame - it->second.frame > keep ? slots_.erase(it) : std::next(it);
        for (auto it = ages_.begin(); it != ages_.end();) it = frame - it->second.frame > keep ? ages_.erase(it) : std::next(it);
        for (auto it = seen_.begin(); it != seen_.end();) it = frame - it->second > keep ? seen_.erase(it) : std::next(it);
    }
    void clear() { slots_.clear(); ages_.clear(); seen_.clear(); }
    size_t sources() const { return slots_.size(); }
    size_t particles() const { return ages_.size(); }
private:
    struct Slot { float fraction = 0.0f; uint32_t frame = 0; };
    struct Age { float last = 0.0f; uint32_t frame = 0; };
    std::unordered_map<uint64_t, Slot> slots_;
    std::unordered_map<uint64_t, Age> ages_;
    std::unordered_map<uint64_t, uint32_t> seen_;
    uint32_t picture_ = 0;
};

// Share of an area emitter (weather, living air: a disc of radius r around the pane's focus) a later split-screen pane
// adds, by the distance to the nearest pane that emitted already. Heroes standing together share one storm.
inline float fx_pane_share(float distance, float r) {
    return std::isfinite(distance) ? std::clamp(distance / std::max(r, 1.0f), 0.0f, 1.0f) : 1.0f;
}

// Wet footprints. An actor that stood in liquid carries `wet` with it; every `stride` of ground travelled
// leaves one print and uses up part of the wetness, so a puddle gives a handful of prints, not a trail
// across the level. Prints alternate left and right and point along the direction of travel.
struct FootprintOut { bool emit = false; float x = 0, y = 0, z = 0, yaw = 0, flip = 1, wet = 0; float rgb[3] = {0.34f, 0.06f, 0.05f}; };
class FootprintTracker {
public:
    FootprintOut update(uint32_t id, float x, float y, float z, float liquid_below, float now, const float* tint = nullptr) {
        Actor& a = actors_[id];
        FootprintOut out;
        if (!a.valid || now - a.last_time > 0.5f || now < a.last_time) {
            a = Actor{}; a.valid = true; a.x = x; a.y = y; a.z = z; a.last_time = now;
            a.wet = liquid_below;
            if (tint && liquid_below > 0.0f) for (int k = 0; k < 3; ++k) a.rgb[k] = tint[k];
            return out;
        }
        a.last_time = now;
        if (liquid_below > a.wet) {
            a.wet = liquid_below;
            if (tint) for (int k = 0; k < 3; ++k) a.rgb[k] = tint[k];
        }
        const float dx = x - a.x, dz = z - a.z;
        a.travel += std::sqrt(dx * dx + dz * dz);
        const float len = std::sqrt(dx * dx + dz * dz);
        if (len > 1e-4f) { a.dir_x = dx / len; a.dir_z = dz / len; }
        a.x = x; a.y = y; a.z = z;
        if (a.travel >= stride && a.wet > 0.06f && (a.dir_x != 0.0f || a.dir_z != 0.0f)) {
            a.travel = 0.0f;
            a.side = -a.side;
            out.emit = true;
            out.x = x + a.dir_z * 0.18f * a.side; out.z = z - a.dir_x * 0.18f * a.side; out.y = y;
            out.yaw = std::atan2(a.dir_x, a.dir_z);
            out.flip = a.side;
            out.wet = a.wet;
            for (int k = 0; k < 3; ++k) out.rgb[k] = a.rgb[k];
            a.wet = std::max(0.0f, a.wet - 0.085f);
        }
        return out;
    }
    void clear() { actors_.clear(); }
    float stride = 0.85f;
private:
    struct Actor { bool valid = false; float x = 0, y = 0, z = 0, dir_x = 0, dir_z = 0, travel = 0, wet = 0, last_time = 0, side = 1; float rgb[3] = {0.34f, 0.06f, 0.05f}; };
    std::unordered_map<uint32_t, Actor> actors_;
};

} // namespace gdl::scene_render
