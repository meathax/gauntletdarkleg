#pragma once
// What an explosion knows about itself (docs/scene_render.md, "Explosions"): plain data and closed forms of the game clock, no
// device and no guest memory. A blast is found once, by the arcade card, the object or the gore burst that marks it. From then on
// all that is shown of it (film, sparks, dust, light, pressure wave, debris) follows from its record and the time, so a pause,
// slow motion, a second split-screen pane or a picture drawn twice show the same blast.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace gdl::scene_render {

// ---- the films (art_sources/explosion/make_flipbooks.py)
struct BlastFrame { float time = 0.0f, height = 0.0f, half = 1.0f, motion = 0.0f; };   // seconds; centre above the ground, half size of the card (fireball radii); scale of the motion sheet
struct BlastFilm {
    static constexpr unsigned kMaxFrames = 64;
    unsigned grid = 0;
    std::vector<std::string> names;
    std::vector<std::vector<BlastFrame>> books;

    bool parse(const std::string& text) {
        std::istringstream in(text);
        std::string magic;
        unsigned count = 0;
        names.clear(); books.clear(); grid = 0;
        if (!(in >> magic >> count >> grid) || magic != "GDLBLAST1" || !count || count > 16 || !grid || grid * grid > kMaxFrames) return false;
        for (unsigned b = 0; b < count; ++b) {
            std::string name;
            if (!(in >> name)) return false;
            std::vector<BlastFrame> f(grid * grid);
            for (size_t i = 0; i < f.size(); ++i) {
                if (!(in >> f[i].time >> f[i].height >> f[i].half >> f[i].motion) || !(f[i].half > 0.0f) || (i && !(f[i].time > f[i - 1].time))) return false;
            }
            names.push_back(name); books.push_back(std::move(f));
        }
        return true;
    }
    float length(unsigned book) const { return books[book].back().time; }
    struct At { unsigned a = 0, b = 0; float f = 0.0f; };
    At at(unsigned book, float t) const {                      // the two frames round t and how far between them it lies
        const auto& f = books[book];
        if (t <= f.front().time) return {0, 0, 0.0f};
        for (unsigned i = 1; i < f.size(); ++i)
            if (t < f[i].time) return {i - 1, i, (t - f[i - 1].time) / (f[i].time - f[i - 1].time)};
        const unsigned last = static_cast<unsigned>(f.size() - 1);
        return {last, last, 0.0f};
    }
};

// ---- kinds
enum class BlastKind : uint8_t { kBarrel, kSmall, kPotion, kToxic, kAcid, kCold, kKamikaze, kCount };
enum class BlastHue : uint8_t { kPetrol, kAcid, kCold };
struct BlastLook {
    float radius, lo, hi;              // fireball radius for an arcade effect of radius 1; bounds, world units
    BlastHue hue;
    float smoke[3];                    // colour of the smoke
    float cover;                       // how thick the smoke is, 1 = petrol
    float linger;                      // how slowly it thins, 1 = petrol
    unsigned sparks[2];                // GPU effects low, high
    float spark_speed, spark_life;
    float light, light_range, light_life;
    float light_rgb[3];
    float scorch;                      // radius of the mark, fireball radii
    unsigned debris[2];
};
inline const BlastLook& blast_look(BlastKind k) {
    static constexpr BlastLook looks[static_cast<size_t>(BlastKind::kCount)] = {
        // red barrel: petrol
        {0.40f, 2.6f, 3.4f, BlastHue::kPetrol, {0.250f, 0.220f, 0.195f}, 1.00f, 1.0f, {90, 280}, 1.00f, 1.00f, 3.4f, 7.5f, 0.75f, {1.0f, 0.56f, 0.20f}, 0.95f, {10, 22}},
        // bombs, fireballs that hit
        {0.36f, 0.8f, 2.2f, BlastHue::kPetrol, {0.295f, 0.265f, 0.230f}, 0.85f, 1.0f, {40, 120}, 0.80f, 0.75f, 2.2f, 7.0f, 0.50f, {1.0f, 0.58f, 0.22f}, 0.57f, {4, 8}},
        // fire potion: burning spirit, little soot. The flask bursts over the hero's hand (blast_make), small and thin, and throws
        // burning liquid about; the rings the game draws round it show how far it reaches
        {0.32f, 2.0f, 2.7f, BlastHue::kPetrol, {0.330f, 0.285f, 0.250f}, 0.42f, 1.0f, {90, 260}, 1.00f, 0.95f, 3.4f, 8.0f, 0.75f, {1.0f, 0.60f, 0.24f}, 0.55f, {12, 24}},
        // green barrel: the gas hangs in the air a little longer than smoke
        {0.40f, 2.4f, 3.4f, BlastHue::kAcid, {0.360f, 0.500f, 0.215f}, 0.80f, 1.9f, {60, 180}, 0.80f, 0.85f, 2.5f, 7.0f, 0.70f, {0.36f, 1.0f, 0.20f}, 0.90f, {10, 20}},
        // acid potion
        {0.21f, 2.0f, 2.7f, BlastHue::kAcid, {0.370f, 0.520f, 0.220f}, 0.42f, 1.3f, {90, 240}, 0.95f, 0.90f, 2.8f, 7.5f, 0.70f, {0.36f, 1.0f, 0.20f}, 0.85f, {12, 24}},
        // cold and arcane blue fire
        {0.38f, 0.9f, 2.8f, BlastHue::kCold, {0.285f, 0.330f, 0.405f}, 0.62f, 1.0f, {50, 150}, 0.85f, 0.75f, 2.5f, 7.0f, 0.60f, {0.36f, 0.66f, 1.0f}, 0.70f, {5, 10}},
        // the barrel carrier who blows himself up: more of all
        {0.75f, 3.6f, 4.2f, BlastHue::kPetrol, {0.240f, 0.200f, 0.175f}, 1.10f, 1.0f, {130, 400}, 1.15f, 1.10f, 4.6f, 7.5f, 0.85f, {1.0f, 0.53f, 0.17f}, 1.00f, {14, 30}},
    };
    return looks[static_cast<size_t>(k)];
}

struct Blast {
    uint64_t key = 0, also[3] = {};    // what the game shows it with: card, object, gore burst
    uint32_t seed = 0;
    BlastKind kind = BlastKind::kBarrel;
    uint8_t book = 0;
    bool mirror = false;
    float pos[3] = {};                 // where it went off
    float floor = 0.0f;                // height of the ground under it
    bool ground = false;               // ... is known
    float radius = 3.3f;               // of the fireball, world units
    float speed = 1.0f, roll = 0.0f;   // of the film: how fast it runs, how far it leans (radians)
    float born = 0.0f;                 // game time
    float seen = 0.0f;                 // game time its arcade card was last there
    bool spreads = false;              // a potion: the game swaps its mesh for a bigger one 13 times while the wave spreads
    float rate() const { return speed * std::clamp(std::sqrt(3.3f / std::max(radius, 0.1f)), 0.92f, 1.45f); }   // small fires burn faster
};

inline uint32_t blast_hash(uint32_t a, uint32_t b) {
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15; h *= 0x2C1B3C6Du; h ^= h >> 12; h *= 0x297A2D39u; h ^= h >> 15;
    return h;
}
inline float blast_unit(uint32_t seed, uint32_t salt) { return static_cast<float>(blast_hash(seed, salt) & 0xFFFFFFu) / 16777216.0f; }

// The blasts that still show something.
class BlastList {
public:
    static constexpr size_t kMax = 24;
    static constexpr float kKeep = 14.0f;      // seconds until the last debris has gone (explosion_debris.h)

    void clear() { list_.clear(); }
    const std::vector<Blast>& items() const { return list_; }

    // The blast that stands for this explosion of the game; it is marked as seen.
    const Blast* find(uint64_t key, float now) {
        for (Blast& x : list_)
            if (now - x.seen < 0.5f && (x.key == key || std::find(x.also, x.also + 3, key) != x.also + 3)) { x.seen = now; return &x; }
        return nullptr;
    }
    // An explosion of the game is there in this picture. `fresh`: it was not there before. Two records of one explosion (a card and
    // its object, two strips) become one blast. Returns the blast that stands for it.
    const Blast* see(const Blast& b, float now, bool* fresh = nullptr) {
        if (fresh) *fresh = false;
        if (const Blast* x = find(b.key, now)) return x;
        for (Blast& x : list_) {
            const float dx = x.pos[0] - b.pos[0], dy = x.pos[1] - b.pos[1], dz = x.pos[2] - b.pos[2], reach = 0.6f * std::max(x.radius, b.radius);
            const float apart = dx * dx + dy * dy + dz * dz;
            const bool grown = b.spreads && x.spreads && now - x.seen < 0.12f && apart < 1.0f;        // the next mesh of the same wave
            if ((grown || (now - x.born < 0.12f && apart < reach * reach)) && blast_look(x.kind).hue == blast_look(b.kind).hue) {
                x.seen = now;
                if (uint64_t* free = std::find(x.also, x.also + 3, 0ull); free != x.also + 3) *free = b.key;
                if (b.radius > x.radius * 1.15f) { x.radius = b.radius; x.kind = b.kind; }   // the bigger one tells what it is
                return &x;
            }
        }
        if (list_.size() >= kMax) list_.erase(std::min_element(list_.begin(), list_.end(), [](const Blast& p, const Blast& q) { return p.born < q.born; }));
        list_.push_back(b);
        list_.back().born = list_.back().seen = now;
        if (fresh) *fresh = true;
        return &list_.back();
    }
    // Something else the game shows belongs to the blast with this key: from now on find() returns it for that too.
    void join(uint64_t blast, uint64_t key, float now) {
        for (Blast& x : list_)
            if (x.key == blast) { if (uint64_t* free = std::find(x.also, x.also + 3, 0ull); free != x.also + 3) *free = key; x.seen = now; return; }
    }
    // Which film the newest blast shows, which way round, how fast and how far it leans. Barrels go off in chains and must not look
    // alike: never the film of the one before, and none the same way round as one of the last four.
    void cast(unsigned films) {
        Blast& b = list_.back();
        const unsigned ways = films * 2u, from = blast_hash(b.seed, 11u) % ways;
        unsigned best = from;
        int least = 1 << 20;
        for (unsigned i = 0; i < ways; ++i) {
            const unsigned way = (from + i) % ways;
            int cost = 0;
            for (int k = 0; k < static_cast<int>(last_.size()); ++k) {
                if (last_[k] == way) cost += 10 - k;
                if (last_[k] / 2u == way / 2u) cost += k == 0 ? 8 : k == 1 ? 3 : 0;
            }
            if (cost < least) { least = cost; best = way; }
        }
        for (size_t k = last_.size() - 1; k; --k) last_[k] = last_[k - 1];
        last_[0] = best;
        b.book = static_cast<uint8_t>(best / 2u); b.mirror = (best & 1u) != 0;
        b.speed = 0.85f + 0.30f * blast_unit(b.seed, 13u);
        b.roll = 0.26f * (blast_unit(b.seed, 17u) - 0.5f);
    }
    void expire(float now) { std::erase_if(list_, [&](const Blast& b) { return now - b.born > kKeep || now < b.born - 0.5f; }); }

private:
    std::vector<Blast> list_;
    std::array<unsigned, 4> last_{~0u, ~0u, ~0u, ~0u};      // film * 2 + mirrored of the last blasts, newest first
};

// `t` below: seconds into the film. The whole cloud thins into the air, so that nothing opaque is left in front of the players
// after 0.45 s; a faint rest drifts off above their heads.
inline float blast_thin(float t, float linger = 1.0f) {
    const float s = t - 0.24f;
    return s < 0.0f ? 1.0f : std::exp(-s / (0.11f * linger)) + 0.030f * std::min(1.0f, s / 0.2f);
}
// The gas cools: it turns from yellow through red to soot within a quarter of a second. Gain of the film's fire, and the brightness
// below which it no longer glows: the folds go dark first, the cracks between them burn on a little.
inline float blast_gain(float t) { return t < 0.10f ? 1.0f : std::exp(-(t - 0.10f) / 0.40f); }
inline float blast_cool(float t) {
    return 0.36f * std::clamp((t - 0.05f) / 0.16f, 0.0f, 1.0f) +
           0.45f * std::clamp((t - 0.26f) / 0.30f, 0.0f, 1.0f);
}
// How much the fire inside lights the soot round it.
inline float blast_glow(float t) { return 1.4f * std::exp(-t / 0.30f); }
// The cloud goes up as a whole besides what it does in the film, so that the ground is soon free again (fireball radii).
inline float blast_lift(float t) { const float s = std::max(0.0f, t - 0.22f); return 1.5f * s * s / (s + 0.25f); }

// ---- light of the fire. A blow of light at the first moment, then the burning cloud: it flickers as the folds open and close,
// climbs with the cloud and turns from yellow to red.
struct BlastLight { float energy = 0.0f, range = 0.0f, height = 0.0f, rgb[3] = {}; };
inline BlastLight blast_light(const Blast& b, float now, bool calm) {
    BlastLight l;
    const BlastLook& k = blast_look(b.kind);
    const float t = (now - b.born) * b.rate();
    if (t < 0.0f || t >= k.light_life) return l;
    const float u = t / k.light_life;
    const float burn = std::pow(1.0f - u, 2.6f);           // as fast as the fire one sees: half after a quarter, a sixth at the middle
    const float blow = calm ? 0.0f : 0.9f * std::exp(-t / 0.035f);
    const float p = 6.2831853f * blast_unit(b.seed, 71u), s = now - b.born;
    const float flicker = calm ? 0.0f : 0.20f * std::sin(s * 71.0f + p) + 0.14f * std::sin(s * 113.0f + 2.3f * p) + 0.10f * std::sin(s * 39.0f + 1.7f * p);
    l.energy = k.light * (burn * (1.0f + flicker * std::min(1.0f, t * 12.0f)) + blow);
    l.range = b.radius * 0.33f * k.light_range * (0.85f + 0.35f * std::sqrt(u));
    l.height = b.radius * (0.55f + 1.1f * u);
    for (int c = 0; c < 3; ++c) {
        const float cool = c == 0 ? 1.0f : c == 1 ? 1.0f - 0.38f * u : 1.0f - 0.70f * u;
        l.rgb[c] = k.hue == BlastHue::kPetrol ? k.light_rgb[c] * cool : k.light_rgb[c];
    }
    return l;
}

} // namespace gdl::scene_render
