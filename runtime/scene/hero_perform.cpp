// SPDX-License-Identifier: BSD-3-Clause
#include "hero_perform.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <vector>

namespace gdl::scene {
namespace {

constexpr uint32_t kPlayers = 0x8021E3F0u, kStride = 0x964u, kModelNames = 0x80244F40u;
constexpr int kParts = 16, kMarks = 10, kFrameBytes = 148;
constexpr float kLonger = 1.24f, kQuicker = 1.4f;  // how far a stride may be stretched and hurried past the performer's own
constexpr const char* kCodes[16] = {"war", "val", "wiz", "arc", "dwf", "kni", "sor", "jes", "min", "fal", "jac", "tig", "ogr", "uni", "med", "hye"};
constexpr const char* kColours[4] = {"yel", "blu", "red", "gre"};
enum Part { kPelvis, kChest, kNeck, kHead, kArmL, kForeL, kHandL, kArmR, kForeR, kHandR, kThighL, kShinL, kFootL, kThighR, kShinR, kFootR };
constexpr int kUpper[kParts] = {-1, kPelvis, kChest, kChest, kChest, kArmL, kForeL, kChest, kArmR, kForeR, kPelvis, kThighL, kShinL, kPelvis, kThighR, kShinR};
// What a part's blending is measured against: arms go with the chest, forearms with the arms, hands with the forearms, or a change of
// stance would bend wrists and elbows the wrong way on its road. Everything else is blended as it stands in the world.
constexpr int kAgainst[kParts] = {-1, -1, -1, -1, kChest, kArmL, kForeL, kChest, kArmR, kForeR, -1, -1, -1, -1, -1, -1};
enum Mode : int { kArcade, kIdle, kGait, kStrike, kAfter, kHold, kSpan, kOwn, kFree };
enum Flag : uint16_t { kLoop = 1, kCycle = 2 };
enum Mark { kZero, kGo, kHit, kHit2, kHit3, kHoldMark, kAfterMark, kEnd, kLoopA, kLoopB };

struct V { float x = 0, y = 0, z = 0; };
V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
float length(V a) { return std::sqrt(dot(a, a)); }
V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V unit(V a, V other = {0, 1, 0}) { const float n = length(a); return n > 1e-6f ? a * (1 / n) : other; }

struct Q { float w = 1, x = 0, y = 0, z = 0; };
Q operator*(Q a, Q b) {
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
Q conj(Q a) { return {a.w, -a.x, -a.y, -a.z}; }
float dot(Q a, Q b) { return a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z; }
Q unit(Q a) { const float n = std::sqrt(dot(a, a)); return n > 1e-9f ? Q{a.w / n, a.x / n, a.y / n, a.z / n} : Q{}; }
V turn(Q q, V v) {
    const V u{q.x, q.y, q.z}, t = cross(u, v) * 2.f;
    return v + t * q.w + cross(u, t);
}
V rotation(Q q) {                               // quaternion to rotation vector, the short way round
    if (q.w < 0) q = {-q.w, -q.x, -q.y, -q.z};
    const V u{q.x, q.y, q.z};
    const float s = length(u);
    return s < 1e-7f ? u * 2.f : u * (2 * std::atan2(s, q.w) / s);
}
Q rotation(V r) {
    const float a = length(r);
    if (a < 1e-7f) return unit(Q{1, r.x * .5f, r.y * .5f, r.z * .5f});
    const V u = r * (std::sin(a * .5f) / a);
    return {std::cos(a * .5f), u.x, u.y, u.z};
}
Q between(V a, V b) {                           // the least turn that takes direction a to b
    a = unit(a); b = unit(b);
    const float c = dot(a, b);
    if (c < -.9999f) { const V s = unit(std::fabs(a.x) < .8f ? cross(a, V{1, 0, 0}) : cross(a, V{0, 1, 0})); return {0, s.x, s.y, s.z}; }
    const V s = cross(a, b);
    return unit(Q{1 + c, s.x, s.y, s.z});
}
Mat34 matrix(Q q, V t) {
    const V x = turn(q, {1, 0, 0}), y = turn(q, {0, 1, 0}), z = turn(q, {0, 0, 1});
    return {x.x, x.y, x.z, y.x, y.y, y.z, z.x, z.y, z.z, t.x, t.y, t.z};
}
Q quaternion(const Mat34& m) {                  // of the axes, whatever their length
    const V x = unit(V{m[0], m[1], m[2]}, {1, 0, 0}), y0{m[3], m[4], m[5]};
    const V y = unit(y0 - x * dot(x, y0), {0, 1, 0}), z = cross(x, y);
    const float t[4] = {1 + x.x + y.y + z.z, 1 + x.x - y.y - z.z, 1 - x.x + y.y - z.z, 1 - x.x - y.y + z.z};
    const int k = int(std::max_element(t, t + 4) - t);
    const float a = y.z - z.y, b = z.x - x.z, c = x.y - y.x, d = y.x + x.y, e = z.x + x.z, f = z.y + y.z;
    switch (k) {
        case 0: return unit(Q{t[0], a, b, c});
        case 1: return unit(Q{a, t[1], d, e});
        case 2: return unit(Q{b, d, t[2], f});
        default: return unit(Q{c, e, f, t[3]});
    }
}
V at(const Mat34& m, V p) {
    return {m[0] * p.x + m[3] * p.y + m[6] * p.z + m[9], m[1] * p.x + m[4] * p.y + m[7] * p.z + m[10], m[2] * p.x + m[5] * p.y + m[8] * p.z + m[11]};
}
Mat34 inverse(const Mat34& m) {                 // any invertible 3x3 with a translation
    const V a{m[0], m[1], m[2]}, b{m[3], m[4], m[5]}, c{m[6], m[7], m[8]};
    const V r0 = cross(b, c), r1 = cross(c, a), r2 = cross(a, b);
    const float d = dot(a, r0), k = std::fabs(d) > 1e-12f ? 1 / d : 0;
    Mat34 o{r0.x * k, r1.x * k, r2.x * k, r0.y * k, r1.y * k, r2.y * k, r0.z * k, r1.z * k, r2.z * k, 0, 0, 0};
    const V t = at(o, {m[9], m[10], m[11]});
    o[9] = -t.x; o[10] = -t.y; o[11] = -t.z;
    return o;
}
void fade(V& x, V& v, float half, float dt) {   // critically damped, exact for any dt
    const float y = 1.3862944f / std::max(half, 1e-3f), e = std::exp(-y * dt);
    const V j = v + x * y;
    x = (x + j * dt) * e;
    v = (v - j * (y * dt)) * e;
}
float approach(float dt, float tau) { return 1 - std::exp(-dt / tau); }

#include "hero_wrist.inl"

struct Pose {                                   // turns from the T-pose; middle of the hips and both ankles, metres over the ground
    Q q[kParts];
    V p[3];
    float c[2] = {1, 1};
};

struct Act { char name[16]; uint32_t first; uint16_t frames, flags; float pace, cycle, mark[kMarks]; };
struct Option { uint16_t act; uint8_t from, to; };
struct Clip { char name[16]; uint8_t mode, count; uint16_t pad; float number; Option option[4]; };
static_assert(sizeof(Act) == 72 && sizeof(Clip) == 40);

struct Body {
    struct Node { int16_t part, parent; Mat34 ready; };
    float scale = 0, lift = 0;                  // metres per unit; what the ankles' ground offset adds, units
    V pivot[kParts];
    Q base[kParts];
    int16_t node_of[kParts] = {};
    std::vector<Node> nodes;
};

struct Perf {
    std::vector<Act> acts;
    std::vector<Clip> clips;
    std::vector<uint8_t> frames;
    Body body[4];
    float walk_phase = 0, run_phase = 0;

    const Clip* find(const char* name) const {
        for (const Clip& c : clips) if (!std::strncmp(c.name, name, sizeof c.name)) return &c;
        return nullptr;
    }
    int act_of(const char* name) const {
        for (size_t i = 0; i < acts.size(); ++i) if (!std::strncmp(acts[i].name, name, sizeof acts[i].name)) return int(i);
        return -1;
    }
    Pose key(const Act& a, int k) const {
        const uint8_t* p = frames.data() + size_t(a.first + uint32_t(k)) * kFrameBytes;
        int16_t v[73];
        std::memcpy(v, p, 146);
        Pose o;
        for (int i = 0; i < kParts; ++i) o.q[i] = {v[4 * i] / 32767.f, v[4 * i + 1] / 32767.f, v[4 * i + 2] / 32767.f, v[4 * i + 3] / 32767.f};
        for (int i = 0; i < 3; ++i) o.p[i] = {v[64 + 3 * i] / 5000.f, v[65 + 3 * i] / 5000.f, v[66 + 3 * i] / 5000.f};
        o.c[0] = p[146] / 255.f; o.c[1] = p[147] / 255.f;
        return o;
    }
    Pose sample(int act, float f) const {
        const Act& a = acts[size_t(act)];
        const int n = a.frames;
        int i, j;
        if (a.flags & kCycle) {
            f -= std::floor(f / n) * n;
            i = std::min(int(f), n - 1); j = (i + 1) % n;
        } else {
            f = std::clamp(f, 0.f, float(n - 1));
            i = std::min(int(f), n - 1); j = std::min(i + 1, n - 1);
        }
        const float t = f - float(i);
        Pose x = key(a, i);
        if (t < 1e-4f || i == j) return x;
        // A smooth curve through the keys: straight lines between them would change speed thirty times a second.
        const bool round = a.flags & kCycle;
        const Pose y = key(a, j), o = key(a, round ? (i + n - 1) % n : std::max(i - 1, 0)), z = key(a, round ? (j + 1) % n : std::min(j + 1, n - 1));
        const float t2 = t * t, t3 = t2 * t;
        const float w[4] = {-.5f * t3 + t2 - .5f * t, 1.5f * t3 - 2.5f * t2 + 1, -1.5f * t3 + 2 * t2 + .5f * t, .5f * t3 - .5f * t2};
        for (int k = 0; k < kParts; ++k) {
            const Q q = x.q[k];
            Q sum{q.w * w[1], q.x * w[1], q.y * w[1], q.z * w[1]};
            const auto add = [&](const Q& other, float by) {
                if (dot(q, other) < 0) by = -by;
                sum = {sum.w + other.w * by, sum.x + other.x * by, sum.y + other.y * by, sum.z + other.z * by};
            };
            add(o.q[k], w[0]); add(y.q[k], w[2]); add(z.q[k], w[3]);
            x.q[k] = unit(sum);
        }
        for (int k = 0; k < 3; ++k) x.p[k] = o.p[k] * w[0] + x.p[k] * w[1] + y.p[k] * w[2] + z.p[k] * w[3];
        for (int k = 0; k < 2; ++k) x.c[k] += (y.c[k] - x.c[k]) * t;
        return x;
    }
    // How many frames either side belong to one picture when an act is hurried: three times as fast, single frames would flash by as jerks.
    static float spread(float rate) { return std::clamp((rate - 1.25f) * 1.05f, 0.f, 2.4f); }
    Pose sample(int act, float f, float wide) const {
        Pose x = sample(act, f);
        if (wide < .05f) return x;
        static constexpr float at[4] = {-1, -.5f, .5f, 1}, w[4] = {.0625f, .25f, .25f, .0625f};
        const Pose base = x;
        Q sum[kParts];
        for (int k = 0; k < kParts; ++k) sum[k] = {base.q[k].w * .375f, base.q[k].x * .375f, base.q[k].y * .375f, base.q[k].z * .375f};
        for (int k = 0; k < 3; ++k) x.p[k] = base.p[k] * .375f;
        for (int i = 0; i < 4; ++i) {
            const Pose y = sample(act, f + at[i] * wide);
            for (int k = 0; k < kParts; ++k) {
                const float by = dot(base.q[k], y.q[k]) < 0 ? -w[i] : w[i];
                sum[k] = {sum[k].w + y.q[k].w * by, sum[k].x + y.q[k].x * by, sum[k].y + y.q[k].y * by, sum[k].z + y.q[k].z * by};
            }
            for (int k = 0; k < 3; ++k) x.p[k] = x.p[k] + y.p[k] * w[i];
        }
        for (int k = 0; k < kParts; ++k) x.q[k] = unit(sum[k]);
        return x;
    }
};

template <class T> bool take(const std::vector<uint8_t>& b, size_t& at, T* out, size_t n) {
    if (at > b.size() || b.size() - at < n * sizeof(T)) return false;
    std::memcpy(out, b.data() + at, n * sizeof(T));
    at += n * sizeof(T);
    return true;
}

std::shared_ptr<const Perf> read(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return nullptr;
    const std::vector<uint8_t> b((std::istreambuf_iterator<char>(in)), {});
    auto p = std::make_shared<Perf>();
    size_t at = 0;
    char magic[8];
    uint32_t head[4], size[4];
    if (!take(b, at, magic, 8) || std::memcmp(magic, "GDLPERF1", 8) || !take(b, at, head, 4) || head[0] != 1) return nullptr;
    if (head[1] > 512 || head[2] > 512 || head[3] > 1u << 20) return nullptr;
    if (!take(b, at, &p->walk_phase, 1) || !take(b, at, &p->run_phase, 1)) return nullptr;
    p->acts.resize(head[1]); p->clips.resize(head[2]);
    if (!take(b, at, p->acts.data(), head[1]) || !take(b, at, p->clips.data(), head[2]) || !take(b, at, size, 4)) return nullptr;
    for (int c = 0; c < 4; ++c) {
        if (!size[c]) continue;
        const size_t begin = at;
        Body& o = p->body[c];
        uint32_t n = 0;
        if (!take(b, at, &o.scale, 1) || !take(b, at, &o.lift, 1) || !take(b, at, o.pivot, kParts) || !take(b, at, o.base, kParts) ||
            !take(b, at, o.node_of, kParts) || !take(b, at, &n, 1) || n > 256) return nullptr;
        o.nodes.resize(n);
        for (auto& node : o.nodes) {
            int16_t v[2];
            if (!take(b, at, v, 2) || !take(b, at, node.ready.data(), 12)) return nullptr;
            node.part = v[0]; node.parent = v[1];
            if (node.part < 0 || node.part >= kParts || node.parent >= int(&node - o.nodes.data())) return nullptr;
        }
        for (int16_t k : o.node_of) if (k < 0 || uint32_t(k) >= n) return nullptr;
        if (at - begin != size[c] || !(o.scale > .01f && o.scale < 10.f)) return nullptr;
    }
    p->frames.resize(size_t(head[3]) * kFrameBytes);
    if (!take(b, at, p->frames.data(), p->frames.size())) return nullptr;
    for (const Act& a : p->acts) if (!a.frames || size_t(a.first) + a.frames > head[3]) return nullptr;
    for (const Clip& c : p->clips) {
        if (!c.count || c.count > 4) return nullptr;
        for (int i = 0; i < c.count; ++i) if (c.option[i].act >= p->acts.size() || c.option[i].from >= kMarks || c.option[i].to >= kMarks) return nullptr;
    }
    return p;
}

struct Foot {
    bool held = false;
    float step = 0, time = .25f, wait = 0;      // 0..1 through a step of its own; how long it takes; how long the foot has stood wrong
    V lock, slip, slip_v;                       // world: where it stands or was lifted; away from the pose
};

struct Slot {
    uint32_t root = 0;
    int cls = -1, colour = -1;
    std::shared_ptr<const Perf> perf;
    std::map<int, const Clip*> clip_of;
    int seq = -2;
    float frame = 0, now = -1, clip_len = 0;
    bool blending = false;
    int mode = kArcade, act = -1, option = 0;
    float at = 0, rate = 1, phase = 0, breath = 0;
    float wide = 0;                             // frames that melt into one picture (Perf::spread)
    float idle_for = 0, fidget = 11;
    uint32_t dice = 0x9E3779B9u;
    Pose shown, before;
    float shown_dt = 0;
    int have = 0;                               // poses in shown / before
    V turn_x[kParts], turn_v[kParts], move_x[3], move_v[3];
    float half = .08f, turn_half[kParts] = {};  // how fast the differences fade; a large one takes longer
    float land = 1.5f;                          // the rate at which the blow under way arrives
    bool easing = false;
    Foot foot[2];
    V knee[2];                                  // which way they point, in the hero's own frame
    Mat34 place{};
    bool placed = false;
    float speed = 0;                            // over the ground, units a second
    float stride = 1;                           // how much longer the steps are than those of the performance
    V way{0, 0, 1};                             // in the hero's own frame
    V going, push, lean;                        // world: way over the ground a second and its change; the lean that answers it
    bool on = false;
    Wrist wrist[2];                             // of the arcade's own animation: the right hand, the left
};

} // namespace

struct HeroPerformer::Impl {
    std::mutex wish_lock;
    std::filesystem::path wish, folder;
    bool wished = false;
    void take_wish();
    std::map<int, std::shared_ptr<const Perf>> files;
    Slot slots[4];
    std::vector<std::pair<uint32_t, Mat34>> locals;
    std::vector<uint16_t> table = std::vector<uint16_t>(1024);
    uint32_t used = 0;

    static uint32_t slot_of(uint32_t node) { return (node >> 4) * 2654435761u >> 22; }
    void put(uint32_t node, const Mat34& m) {
        if (locals.size() >= 700) return;
        uint32_t k = slot_of(node);
        while (table[k]) k = (k + 1) & 1023;
        locals.emplace_back(node, m);
        table[k] = uint16_t(locals.size());
    }
    const Mat34* get(uint32_t node) const {
        if (locals.empty()) return nullptr;
        for (uint32_t k = slot_of(node); table[k]; k = (k + 1) & 1023) if (locals[table[k] - 1u].first == node) return &locals[table[k] - 1u].second;
        return nullptr;
    }
    void clear() {
        if (!locals.empty()) std::fill(table.begin(), table.end(), uint16_t(0));
        locals.clear();
    }

    std::shared_ptr<const Perf> file(int cls) {
        const auto it = files.find(cls);
        if (it != files.end()) return it->second;
        return files[cls] = read(folder / (std::string(kCodes[cls]) + ".gdp"));
    }

    static uint32_t roll(Slot& h) { h.dice ^= h.dice << 13; h.dice ^= h.dice >> 17; return h.dice ^= h.dice << 5; }

    // ---- how alike two poses are: turns of the parts and the places of hips and feet
    static float gap(const Pose& a, const Pose& b) {
        static constexpr float w[kParts] = {1.2f, 1.6f, .1f, .5f, 1, .8f, .3f, 1.3f, 1.2f, .7f, 1, .7f, .2f, 1, .7f, .2f};
        float d = 0;
        for (int k = 0; k < kParts; ++k) d += w[k] * 2 * (1 - std::fabs(dot(a.q[k], b.q[k])));
        for (int k = 0; k < 3; ++k) d += .8f * length(a.p[k] - b.p[k]);
        return d;
    }

    static Q own(const Pose& p, int k) { return kAgainst[k] < 0 ? p.q[k] : conj(p.q[kAgainst[k]]) * p.q[k]; }

    // No hand bends farther against its forearm than a wrist can.
    static void wrists(Pose& p) {
        for (int s = 0; s < 2; ++s) {
            const int fore = s ? kForeR : kForeL, hand = fore + 1;
            const V along{s ? 1.f : -1.f, 0, 0};                            // the game's space is mirrored: the left hand points to -X
            const Q rel = conj(p.q[fore]) * p.q[hand];
            const V is = turn(rel, along);
            const float bend = std::acos(std::clamp(dot(is, along), -1.f, 1.f));
            constexpr float free = 1.05f, more = .3f;
            if (bend <= free) continue;
            const V axis = unit(cross(is, along), {0, 0, 1});
            p.q[hand] = unit(p.q[fore] * (rotation(axis * (bend - free - more * std::tanh((bend - free) / more))) * rel));
        }
    }

    // Nor does a hand flip over or a head whip round from one picture to the next.
    static void joints(const Slot& h, Pose& p, float dt) {
        if (!h.have || dt < 1e-4f || dt > .1f) return;
        static constexpr struct { int part, on; float most; } list[] = {{kNeck, kChest, 9}, {kHead, kNeck, 9}, {kHandL, kForeL, 22}, {kHandR, kForeR, 22}};
        for (const auto& j : list) {
            const Q was = conj(h.shown.q[j.on]) * h.shown.q[j.part], is = conj(p.q[j.on]) * p.q[j.part];
            const V turned = rotation(is * conj(was));
            const float n = length(turned), most = j.most * dt;
            if (n > most) p.q[j.part] = unit(p.q[j.on] * (rotation(turned * (most / n)) * was));
        }
    }

    // Start something else: keep the picture and its movement, and let the difference fade out.
    static void ease(Slot& h, const Pose& to, const Pose& next, float step, float half) {
        h.half = std::max(half, .06f);
        if (!h.have) { h.easing = false; return; }
        h.easing = true;
        const float was = h.have > 1 && h.shown_dt > 1e-4f ? 1 / h.shown_dt : 0, will = step > 1e-4f ? 1 / step : 0;
        for (int k = 0; k < kParts; ++k) {
            const Q now = own(h.shown, k), goal = own(to, k);
            h.turn_x[k] = rotation(now * conj(goal));
            V v = rotation(now * conj(own(h.before, k))) * was - rotation(own(next, k) * conj(goal)) * will;
            const float n = length(v);
            if (n > 34) v = v * (34 / n);
            h.turn_v[k] = v;
            const bool leg = k == kPelvis || k >= kThighL;                  // hips and legs are heavier than arms
            h.turn_half[k] = std::max(half, leg ? .06f : 0.f) * (1 + .55f * std::min(length(h.turn_x[k]), 1.8f));
        }
        for (int k = 0; k < 3; ++k) {
            h.move_x[k] = h.shown.p[k] - to.p[k];
            V v = (h.shown.p[k] - h.before.p[k]) * was - (next.p[k] - to.p[k]) * will;
            const float n = length(v);
            if (n > 16) v = v * (16 / n);
            h.move_v[k] = v;
        }
    }
    static void jump(Slot& h, int act, float at, float rate, float half) {
        const Perf& p = *h.perf;
        h.wide = Perf::spread(rate);
        const Pose to = p.sample(act, at, h.wide), next = p.sample(act, at + std::max(rate, .1f), h.wide);
        ease(h, to, next, 1 / 30.f, half);
        h.act = act; h.at = at; h.rate = rate;
    }
    // The frame between a and b that looks most like the picture on screen.
    static float closest(const Slot& h, int act, float a, float b, float* cost = nullptr) {
        const Perf& p = *h.perf;
        const int n = p.acts[size_t(act)].frames;
        float best = 1e9f, at = a;
        for (int k = std::max(0, int(std::ceil(a))); k <= std::min(n - 1, int(b)); ++k) {
            const float d = gap(h.shown, p.sample(act, float(k)));
            if (d < best) { best = d; at = float(k); }
        }
        if (cost) *cost = best;
        return at;
    }

    float mark(const Slot& h, int act, int m) const {
        const Act& a = h.perf->acts[size_t(act)];
        const float v = a.mark[m];
        return v >= 0 ? std::min(v, float(a.frames - 1)) : (m == kEnd || m == kAfterMark ? float(a.frames - 1) : 0.f);
    }

    void direct(Slot& h, const Clip& clip, const HeroClock& t, bool fresh, float dt) {
        const Perf& p = *h.perf;
        // The clip ends when its clock passes half a frame before the last one; while it blends in, that clock waits.
        const float left = t.now < t.blend_end ? t.blend_end - t.now + (t.frames - .5f) * t.tick : std::max(0.f, (t.frames - .5f) * t.tick - (t.now - t.start));
        if (fresh) h.clip_len = std::max(left, 1 / 60.f);
        const float done = std::clamp(1 - left / h.clip_len, 0.f, 1.f);
        const float frames = dt * 30;
        const int came = h.mode;
        const auto has = [&](int act) { for (int i = 0; i < clip.count; ++i) if (clip.option[i].act == act) return i; return -1; };
        const auto end = [&] { return mark(h, h.act, kEnd); };
        h.mode = clip.mode;
        switch (clip.mode) {
        case kIdle: {
            const bool idling = has(h.act) >= 0;
            const bool act = h.act >= 0 && !idling && !(p.acts[size_t(h.act)].flags & kCycle) && came != kOwn && came != kArcade && came != kSpan;
            // the rest of what was begun, as long as something moves
            const bool still = act && gap(p.sample(h.act, h.at), p.sample(h.act, std::min(h.at + 7, end()))) < .05f && gap(p.sample(h.act, h.at), p.sample(h.act, end())) < .25f;
            if (act && h.at < end() - .5f && !still) {
                h.rate += (1.15f - h.rate) * approach(dt, .22f);
                h.at = std::min(h.at + h.rate * frames, end());
                h.idle_for = 0;
                return;
            }
            const bool ran = h.act >= 0 && p.acts[size_t(h.act)].pace > 3.4f;
            const int halt = came == kGait && h.have ? h.perf->act_of(ran ? "runstop" : "stop") : -1;
            if (halt >= 0) {                                                // the last step into the stance: the hero stands already, so not a long one
                const float last = float(p.acts[size_t(halt)].frames - 1), a = last * (ran ? .58f : .4f);
                jump(h, halt, closest(h, halt, a, last - 9), 1.25f, ran ? .11f : .085f);
                h.idle_for = 0;
                return;
            }
            if (!idling) {
                const int to = clip.option[0].act;
                const float last = float(p.acts[size_t(to)].frames - 1);
                jump(h, to, act || !h.have ? 0.f : closest(h, to, 0, last), 1, act ? .1f : .12f);
                h.idle_for = 0;
            }
            h.idle_for += dt;
            h.rate = 1;
            h.at += frames;
            const float last = float(p.acts[size_t(h.act)].frames - 1);
            if (h.at >= last) {                                             // first and last frame are the same stance
                h.at = std::min(h.at - last, last);
                h.act = clip.option[0].act;
                if (clip.count > 1 && h.idle_for > h.fidget) {
                    h.act = clip.option[1 + roll(h) % unsigned(clip.count - 1)].act;
                    h.idle_for = 0;
                    h.fidget = 9 + float(roll(h) % 900) * .01f;
                }
            }
            return;
        }
        case kGait: {
            const float pace = h.speed * p.body[h.colour].scale;
            int pick = clip.option[0].act;
            if (clip.count > 1) {
                const bool fast = h.act == clip.option[1].act && came == kGait;
                if (pace > (fast ? 1.9f : 2.25f)) pick = clip.option[1].act;
            }
            const Act& a = p.acts[size_t(pick)];
            const bool halves = clip.number >= 0;
            const float cycle = halves ? 2 * h.clip_len : h.clip_len;
            const float zero = !std::strncmp(clip.name, "WALK", 4) ? p.walk_phase : !std::strncmp(clip.name, "RUN", 3) ? p.run_phase : 0;
            float want = (halves ? clip.number + .5f * done : done) - zero;  // the act's cycle begins with the left foot ahead
            // In step with the arcade's sounds while its strides suit these legs, else the pace is shared between longer and
            // quicker steps. A slow walk takes its time.
            const float natural = std::max(pace, .35f * a.pace) / std::max(a.pace, .1f), longer = natural * cycle / a.cycle;
            const bool own = (clip.count > 1 && pick == clip.option[0].act) || longer < .8f || longer > kLonger;
            const float stretch = clip.count > 1 && pick == clip.option[0].act ? std::clamp(std::sqrt(natural), .6f, 1.2f) : std::clamp(longer, .8f, kLonger);
            const float due = own ? std::min(natural / stretch, kQuicker) / a.cycle : 1 / cycle;
            // The two halves of the arcade's cycle are not equally long; the legs turn over evenly.
            const float step = came == kGait && pick == h.act && h.rate > 0 ? h.rate * 30 / a.frames + (due - h.rate * 30 / a.frames) * approach(dt, .15f) : due;
            if (came != kGait || h.act < 0 || !(p.acts[size_t(h.act)].flags & kCycle)) h.phase = want - step * dt;
            if (pick != h.act || came != kGait) jump(h, pick, (h.phase - std::floor(h.phase)) * a.frames, step * a.frames / 30, came == kGait ? .1f : .085f);
            h.phase += step * dt;
            if (!own) {
                float off = want - h.phase;
                off -= std::round(off);
                h.phase += off * approach(dt, .12f);
            }
            h.phase -= std::floor(h.phase);
            h.at = h.phase * a.frames;
            h.rate = step * a.frames / 30;
            return;
        }
        case kStrike: {
            const float share = std::min(clip.number, 1.f), extra = std::max(clip.number - 1, 0.f);
            const float time = std::max(0.f, left - (1 - share) * h.clip_len) + extra;
            bool began = fresh;
            int in = !fresh && came == kStrike && h.option < clip.count && clip.option[h.option].act == h.act ? h.option : -1;
            if (in < 0 && h.act >= 0) for (int i = 0; i < clip.count; ++i) {
                const Option& o = clip.option[i];
                if (o.act == h.act && h.at >= mark(h, o.act, o.from) - 9 && h.at < mark(h, o.act, o.to) - (fresh ? 1 : -9)) { in = i; break; }
            }
            if (in < 0) {
                float best = 1e9f, at = 0;
                for (int i = 0; i < clip.count; ++i) {
                    const Option& o = clip.option[i];
                    const float to = mark(h, o.act, o.to), from = std::max(0.f, mark(h, o.act, o.from) - (o.from == kGo ? 3.f : 1.f));
                    for (float s = from; s <= to - 2; s += 1) {
                        const float need = (to - s) / std::max((time + dt) * 30, 1.f);
                        const float hurry = std::max(0.f, need - 1.9f), slack = std::max(0.f, .8f - need);
                        const float d = (h.have ? gap(h.shown, p.sample(o.act, s)) : 0) + hurry * hurry * .8f + slack * slack * 3 + (o.act == h.act ? 0 : .02f * i);
                        if (d < best) { best = d; in = i; at = s; }
                    }
                }
                if (in < 0) { in = 0; at = mark(h, clip.option[0].act, clip.option[0].from); }
                const float to = mark(h, clip.option[in].act, clip.option[in].to);
                jump(h, clip.option[in].act, at, .75f * (to - at) / std::max((time + dt) * 30, 1.f), std::clamp(time * .22f, .045f, .09f));
                began = true;
            }
            const float to = mark(h, h.act, clip.option[in].to), togo = time + dt, last = float(p.acts[size_t(h.act)].frames - 1);
            if (began || in != h.option) {                                  // how fast the blow should be when it lands
                h.land = std::clamp(1.35f * (to - h.at) / std::max(togo * 30, 1.f), 1.f, 2.9f);
                h.option = in;
            }
            if (h.at < to && togo > 1.5f * dt && dt > 0) {
                // One smooth curve from the present speed to the landing, there exactly on time. Planned anew at every step it stays the same.
                // More than the body can do in the time: the blow lands a little late and swings on.
                const float way = std::min(to - h.at, 3.6f * togo * 30), span = togo * 30, u = dt / togo, u2 = u * u, u3 = u2 * u, mean = way / span;
                const float r0 = std::min(h.rate, 2.8f * mean), r1 = std::min(h.land, 2.8f * mean);
                h.at = std::min(h.at + way * (3 * u2 - 2 * u3) + span * (r0 * (u - 2 * u2 + u3) + r1 * (u3 - u2)), to);
                h.rate = std::max(mean * 6 * (u - u2) + r0 * (1 - 4 * u + 3 * u2) + r1 * (3 * u2 - 2 * u), .1f);
            } else if (share < 1) {                                         // the same clip shows the rest of the move
                h.rate += (std::clamp((end() - h.at) / std::max(left * 30, 5.f), .9f, 2.4f) - h.rate) * approach(dt, .1f);
                h.at = std::min(h.at + h.rate * frames, std::max(end(), h.at));
            } else h.at = std::min(h.at + h.rate * frames, std::max(h.at, std::min(to + 4, last)));     // it swings through until the next clip
            return;
        }
        case kAfter: {
            const int i = has(h.act);
            if (i < 0 || h.at < mark(h, h.act, clip.option[i].from) - 9) {
                float best = 1e9f, at = 0;
                int in = 0;
                for (int k = 0; k < clip.count; ++k) {
                    const Option& o = clip.option[k];
                    const float m = mark(h, o.act, o.from);
                    float cost;
                    const float s = closest(h, o.act, m - 1, m + 8, &cost);
                    if (cost < best) { best = cost; at = s; in = k; }
                }
                jump(h, clip.option[in].act, at, std::max(h.rate, 1.f), .07f);
            }
            h.rate += (clip.number - h.rate) * approach(dt, .11f);
            h.at = std::min(h.at + h.rate * frames, std::max(end(), h.at));
            return;
        }
        case kHold: {
            const Option& o = clip.option[0];
            const float m = mark(h, o.act, o.from);
            if (h.act != o.act) jump(h, o.act, m, .1f, .1f);
            else if (std::fabs(h.at - m) > 1.5f) jump(h, o.act, m, .1f, .08f);
            h.at = m; h.rate = 0;
            h.breath += dt;
            return;
        }
        case kSpan: {
            const Option& o = clip.option[0];
            const float a = mark(h, o.act, o.from), b = mark(h, o.act, o.to);
            if (h.act != o.act || came != kSpan || (fresh && done < .3f)) jump(h, o.act, a, (b - a) / std::max(h.clip_len * 30, 1.f), .1f);
            h.at = a + (b - a) * done;
            return;
        }
        case kOwn: {
            const int act = clip.option[0].act;
            const float a = mark(h, act, kLoopA), b = std::max(mark(h, act, kLoopB), a + 2);
            if (h.act != act) jump(h, act, h.have ? closest(h, act, 0, b - 6) : 0, clip.number, .1f);
            h.rate = clip.number;
            h.at += h.rate * frames;
            if (h.at >= b) jump(h, act, a + std::fmod(h.at - b, b - a), h.rate, .14f);
            return;
        }
        default: {                                                          // kFree: from its beginning at its own pace
            const Option& o = clip.option[0];
            const float a = mark(h, o.act, o.from);
            if (h.act != o.act || came != kFree || (fresh && h.at > a + 8)) jump(h, o.act, h.have ? closest(h, o.act, a, a + 5) : a, clip.number, .07f);
            h.rate += (std::max(1.1f, clip.number * .75f) - h.rate) * approach(dt, .8f);
            h.at = std::min(h.at + h.rate * frames, end());
            return;
        }
        }
    }

    // The arcade's own pose in the terms of a performance.
    static Pose arcade(const Body& b, const std::vector<Mat34>& world) {
        Pose o;
        Mat34 m[kParts];
        for (int k = 0; k < kParts; ++k) {
            const int n = b.node_of[k];
            m[k] = mat_concat(world[size_t(n)], inverse(b.nodes[size_t(n)].ready));
            o.q[k] = unit(quaternion(m[k]) * b.base[k]);
        }
        const auto metres = [&](V p) { return V{p.x, p.y - b.lift, p.z} * b.scale; };
        o.p[0] = metres(at(m[kPelvis], b.pivot[kPelvis]));
        o.p[1] = metres(at(m[kShinL], b.pivot[kFootL]));
        o.p[2] = metres(at(m[kShinR], b.pivot[kFootR]));
        return o;
    }

    bool play(const GuestRam& s, unsigned index, const HeroTree& tree, const HeroClock& t, const char* name, const Mat34& place) {
        Slot& h = slots[index];
        h.on = false;
        if (tree.cls < 0 || tree.cls >= 16 || tree.colour < 0 || tree.colour >= 4 || !std::isfinite(t.now) || !std::isfinite(t.frame)) { h = Slot{}; return false; }
        if (h.root != tree.root || h.cls != tree.cls || h.colour != tree.colour) {
            h = Slot{};
            h.root = tree.root; h.cls = tree.cls; h.colour = tree.colour;
            h.perf = file(tree.cls);
            h.dice += tree.root * 7 + index;
        }
        if (!h.perf) {                                                      // the arcade's clip, with hands as hands are
            const float dt = h.now >= 0 ? t.now - h.now : 0;
            h.now = t.now;
            natural_hands(s, tree, h.wrist, dt < 0 && dt > -.2f ? 0 : dt, [&](uint32_t node, const Mat34& m) { put(node, m); });
            return false;
        }
        const Body& b = h.perf->body[tree.colour];
        if (b.nodes.empty() || b.nodes.size() != tree.count) return false;
        for (float v : place) if (!std::isfinite(v)) { h.have = 0; return false; }

        // time and the way over the ground
        float dt = h.now >= 0 ? t.now - h.now : 0;
        if (dt < 0 && dt > -.2f) dt = 0;                                    // a replayed step of an online game
        const V from{h.place[9], h.place[10], h.place[11]}, to{place[9], place[10], place[11]};
        const float size = std::max(length(V{place[6], place[7], place[8]}), 1e-3f);
        if (dt < -1e-4f || dt > .4f || (h.placed && length(to - from) > 60.f * std::max(dt, 1 / 60.f) + 1.5f)) {
            h.have = 0; h.easing = false; h.foot[0] = h.foot[1] = Foot{}; h.placed = false; h.speed = 0; dt = 0;
            h.going = h.push = h.lean = {};
            h.mode = kArcade; h.act = -1;
        }
        dt = std::max(dt, 0.f);
        if (h.placed && dt > 1e-4f) {
            const V d = to - from;
            const V fwd = unit(V{place[6], 0, place[8]}, {0, 0, 1}), side = unit(V{place[0], 0, place[2]}, {1, 0, 0});
            const V own{dot(d, side), 0, dot(d, fwd)};
            const float v = length(own) / (dt * size);
            const bool begins = h.mode != kGait;
            h.speed += (v - h.speed) * (begins ? 1 : approach(dt, .09f));
            if (v > 1) h.way = unit(h.way + (unit(own, {0, 0, 1}) - h.way) * (begins ? 1 : approach(dt, .07f)), {0, 0, 1});
            // the body answers when the way over the ground changes: into a start or a bend, back from a stop
            const V going = V{d.x, 0, d.z} * (1 / (dt * size)), change = (going - h.going) * (approach(dt, .07f) / dt);
            h.going = h.going + (going - h.going) * approach(dt, .07f);
            h.push = h.push + (change - h.push) * approach(dt, .05f);
            V lean = h.push * (b.scale / 9.81f * .5f);
            const float n = length(lean);
            if (n > .19f) lean = lean * (.19f / n);
            h.lean = h.lean + (lean - h.lean) * approach(dt, .06f);
        }
        h.now = t.now;

        auto it = h.clip_of.find(t.seq);
        if (it == h.clip_of.end()) it = h.clip_of.emplace(t.seq, h.perf->find(name)).first;
        const Clip* clip = it->second;
        const bool blending = t.now < t.blend_end;
        const bool fresh = t.seq != h.seq || t.frame < h.frame - .5f || (blending && !h.blending) || h.act < 0;
        h.seq = t.seq; h.frame = t.frame; h.blending = blending;

        Pose p;
        if (clip) {
            direct(h, *clip, t, fresh, dt);
            h.wide += (Perf::spread(h.rate) - h.wide) * approach(dt, .04f);
            p = h.perf->sample(h.act, h.at, h.wide);
            if (h.mode == kHold) {                                          // a held pose breathes like the stance
                for (const Clip& c : h.perf->clips) if (c.mode == kIdle) {
                    const int idle = c.option[0].act;
                    const float n = float(h.perf->acts[size_t(idle)].frames - 1);
                    const Pose a = h.perf->sample(idle, 0), k = h.perf->sample(idle, std::fmod(h.breath * 30, n));
                    for (int i = 0; i < kParts; ++i) p.q[i] = unit(rotation(rotation(k.q[i] * conj(a.q[i])) * .6f) * p.q[i]);
                    p.p[0] = p.p[0] + (k.p[0] - a.p[0]) * .6f;
                    break;
                }
            }
        } else {
            std::vector<Mat34> world(b.nodes.size());
            for (size_t i = 0; i < b.nodes.size(); ++i) {
                const uint32_t n = tree.nodes[i];
                Mat34 l;
                if (!s.ok(n, 0x6C)) return false;
                s.floats(n + 0x3C, l.data(), 12);
                const int up = b.nodes[i].parent;
                world[i] = up < 0 ? l : mat_concat(world[size_t(up)], l);
            }
            p = arcade(b, world);
            for (const V& v : p.p) if (!std::isfinite(v.x + v.y + v.z)) { h.have = 0; return false; }
            if (h.mode != kArcade && h.have) ease(h, p, p, 0, .09f);
            h.mode = kArcade; h.act = -1;
            if (!h.easing) { h.before = h.shown = p; h.have = 1; h.foot[0] = h.foot[1] = Foot{}; h.place = place; h.placed = true; return false; }
        }

        // the difference to what was shown before, fading
        if (h.easing) {
            float rest = 0;
            const Pose goal = p;
            for (int k = 0; k < kParts; ++k) {                              // a part comes after the one it is measured against
                fade(h.turn_x[k], h.turn_v[k], h.turn_half[k], dt);
                p.q[k] = unit((kAgainst[k] < 0 ? Q{} : p.q[kAgainst[k]]) * (rotation(h.turn_x[k]) * own(goal, k)));
                rest = std::max(rest, length(h.turn_x[k]));
            }
            for (int k = 0; k < 3; ++k) {
                fade(h.move_x[k], h.move_v[k], h.half, dt);
                p.p[k] = p.p[k] + h.move_x[k];
                rest = std::max(rest, length(h.move_x[k]) * 4);
            }
            if (rest < .004f) h.easing = false;
        }
        if (clip) { wrists(p); joints(h, p, dt); wrists(p); }
        if (dt > 1e-4f || !h.have) { h.before = h.shown; h.shown_dt = dt; h.have = std::min(h.have + 1, 2); }
        h.shown = p;
        if (clip) weigh(h, p, place);
        stand(h, b, p, place, dt);
        h.place = place; h.placed = true;
        h.on = clip != nullptr;
        build(s, tree, b, p, h, dt);
        return true;
    }

    static void weigh(const Slot& h, Pose& p, const Mat34& place) {
        const V fwd = unit(V{place[6], 0, place[8]}, {0, 0, 1}), side = unit(V{place[0], 0, place[2]}, {1, 0, 0});
        const V to{dot(h.lean, side), 0, dot(h.lean, fwd)};
        const float n = length(to);
        if (n < .002f) return;
        const V axis = cross({0, 1, 0}, to);                                // turns "up" towards `to`
        static constexpr float w[kParts] = {.6f, 1, .7f, .35f, .9f, .9f, .9f, .9f, .9f, .9f, 0, 0, 0, 0, 0, 0};
        for (int k = 0; k < kThighL; ++k) p.q[k] = unit(rotation(axis * w[k]) * p.q[k]);
        p.p[0] = p.p[0] + to * (p.p[0].y * .75f) - V{0, p.p[0].y * n * n * .5f, 0};
    }

    // Steps as long as the ground covered, and planted feet that stay where they are.
    static void stand(Slot& h, const Body& b, Pose& p, const Mat34& place, float dt) {
        const Mat34 home = inverse(place);
        const float metre = 1 / b.scale;
        bool slides = false;
        if (h.mode == kGait && h.act >= 0) {
            const Act& a = h.perf->acts[size_t(h.act)];
            const float cycle = float(a.frames) / std::max(h.rate * 30, .1f);
            const float need = h.speed * b.scale * cycle / std::max(a.pace * a.cycle, .1f), goal = std::clamp(need, .25f, 1.4f);
            h.stride += (goal - h.stride) * approach(dt, .06f);             // another gait has other steps
            const float k = h.stride;
            slides = need > goal * 1.12f;                                      // short legs cannot cover the ground: nothing to hold on to
            p.p[0].y -= .07f * std::max(0.f, k - 1);                        // long strides sit lower
            for (int i = 1; i < 3; ++i) {
                const float along = (p.p[i].z - p.p[0].z) * k;
                p.p[i] = {p.p[i].x + h.way.x * along, p.p[i].y, p.p[0].z + h.way.z * along};
            }
        }
        const float size = std::max(length(V{place[6], place[7], place[8]}), 1e-3f), m = metre * size;
        const bool gait = h.mode == kGait;
        for (int i = 0; i < 2; ++i) {
            Foot& f = h.foot[i];
            const V own = p.p[i + 1] * metre + V{0, b.lift, 0};
            const V now = at(place, own);
            if (f.step > 0 && gait) f.step = 0;
            if (f.step > 0) {                                               // on its way to where the pose has it by then
                f.step = std::min(1.f, f.step + dt / f.time);
                const float t = f.step, e = t * t * (3 - 2 * t);
                const V to = now + h.going * (size * ((1 - t) * f.time + .06f));
                f.slip = f.lock + (to - f.lock) * e - now;
                f.slip.y = .07f * m * 4 * t * (1 - t);
                if (t >= 1) { f.step = 0; f.slip.y = 0; f.held = p.c[i] > .5f; f.lock = now + f.slip; }
                f.slip_v = {};
            } else if (p.c[i] > (gait ? (f.held ? .4f : .3f) : .5f) && !slides) {
                if (!f.held) { f.held = true; f.lock = now + V{f.slip.x, 0, f.slip.z}; f.slip_v = {}; f.wait = 0; }
                f.slip = {f.lock.x - now.x, 0, f.lock.z - now.z};
                const float off = length(f.slip) / m;
                if (gait) { if (off > .2f) f.held = false; }
                else {
                    // One foot after the other; at once when the leg would be stretched.
                    f.wait = off > .05f ? f.wait + dt : 0;
                    if (off > .34f || (f.wait > .1f && h.foot[1 - i].step <= 0 && p.c[1 - i] > .5f)) {
                        f.held = false; f.wait = 0; f.step = 1e-3f;
                        f.time = std::clamp(.17f + off * .3f, .18f, .32f);
                    }
                }
            } else { f.held = false; f.wait = 0; }
            if (!f.held && f.step <= 0) fade(f.slip, f.slip_v, .06f, dt);
            const V shown = at(home, now + f.slip);
            p.p[i + 1] = (shown - V{0, b.lift, 0}) * b.scale;
        }
    }

    void build(const GuestRam& s, const HeroTree& tree, const Body& b, const Pose& p, Slot& h, float dt) {
        const float metre = 1 / b.scale;
        const auto units = [&](V v) { return v * metre + V{0, b.lift, 0}; };
        Q r[kParts];
        V t[kParts], joint[kParts];
        for (int k = 0; k < kParts; ++k) r[k] = unit(p.q[k] * conj(b.base[k]));
        const auto put_part = [&](int k) {
            const int up = kUpper[k];
            joint[k] = up < 0 ? units(p.p[0]) : turn(r[up], b.pivot[k]) + t[up];
            t[k] = joint[k] - turn(r[k], b.pivot[k]);
        };
        for (int k = 0; k < kParts; ++k) put_part(k);
        // Legs reach the ankles of the performance on this body's own bones.
        for (int side = 0; side < 2; ++side) {
            const int thigh = side ? kThighR : kThighL, shin = thigh + 1, foot = thigh + 2;
            const V hip = joint[thigh], knee = joint[shin], ankle = joint[foot];
            const float l1 = length(knee - hip), l2 = length(ankle - knee), far = (l1 + l2) * .998f;
            V to = units(p.p[side + 1]) - hip;
            // A knee folds so far and no farther, and towards its full length a leg stretches softly.
            const float least = .3f * (l1 + l2);
            float want = length(to);
            const float soft = .955f * (l1 + l2);
            if (want > soft) want = soft + (far - soft) * (1 - std::exp(-(want - soft) / (far - soft)));
            want = std::max(want, least);
            to = unit(to, {0, -1, 0});
            // The knee goes where the front of the thigh looks. Its own small bend says nothing when the leg is nearly straight: it could
            // point backwards.
            const V u = unit(ankle - hip, {0, -1, 0});
            V out = turn(p.q[thigh], {0, 0, 1});
            out = out - u * dot(out, u);
            V ahead = turn(r[kPelvis], {0, 0, 1});
            ahead = unit(ahead - u * dot(ahead, u), {0, 0, 1});
            out = unit(out + ahead * .12f, ahead);
            const Q swing = between(u, to);
            out = turn(swing, out);
            out = unit(out - to * dot(out, to), ahead);
            // A folded leg may spin about the line from hip to foot from one frame to the next; a real one takes its time.
            V& was = h.knee[side];
            const V old = was - to * dot(was, to);
            if (h.have > 1 && length(old) > .2f) {
                const V side_ = cross(to, unit(old));
                const float a = std::atan2(dot(out, side_), dot(out, unit(old))), most = 11 * dt, go = std::clamp(a * approach(dt, .025f), -most, most);
                out = unit(unit(old) * std::cos(go) + side_ * std::sin(go));
            }
            was = out;
            const float c = std::clamp((l1 * l1 + want * want - l2 * l2) / (2 * l1 * want), -1.f, 1.f);
            const V k = hip + to * (l1 * c) + out * (l1 * std::sqrt(std::max(0.f, 1 - c * c)));
            const V a = hip + to * want;
            // Both bones turn about the knee's own axis. The shortest way from where they were would flip a shin over when it is folded.
            const V axis = cross(to, out);
            const auto lay = [&](int part, V from, V along, float twist) {
                const V d = unit(from, {0, -1, 0}), e = unit(along, {0, -1, 0});
                const V x = unit(cross(d, turn(p.q[part], {0, 0, 1})), {1, 0, 0});
                const Q goal = between(d, e);
                const V x1 = turn(goal, x);
                const float a = std::atan2(dot(cross(x1, axis), e), dot(x1, axis));
                r[part] = unit(rotation(e * (a + twist)) * goal * r[part]);
            };
            const V d = unit(ankle - knee, {0, -1, 0}), x0 = unit(cross(unit(knee - hip, {0, -1, 0}), turn(p.q[thigh], {0, 0, 1})), {1, 0, 0});
            const V x1 = unit(x0 - d * dot(x0, d), {1, 0, 0}), x2 = unit(cross(d, turn(p.q[shin], {0, 0, 1})), {1, 0, 0});
            const float twist = .3f * std::tanh(std::atan2(dot(cross(x1, x2), d), dot(x1, x2)) / .3f);    // the little a shin turns in the knee
            lay(thigh, knee - hip, k - hip, 0);
            lay(shin, ankle - knee, a - k, twist);
            put_part(thigh); put_part(shin); put_part(foot);
        }
        std::vector<Mat34> world(b.nodes.size());
        for (size_t i = 0; i < b.nodes.size(); ++i) {
            const uint32_t node = tree.nodes[i];
            if (!s.ok(node, 0x6C)) continue;
            const auto& n = b.nodes[i];
            const Mat34 goal = mat_concat(matrix(r[n.part], t[n.part]), n.ready);
            const Mat34 local = n.parent < 0 ? goal : mat_concat(inverse(world[size_t(n.parent)]), goal);
            if (s.u32(node + 4) & 8) {                                      // a scaled joint hands its size on
                float size[3];
                s.floats(node + 0x30, size, 3);
                world[i] = n.parent < 0 ? mat_concat_scaled(Mat34{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, local, size) : mat_concat_scaled(world[size_t(n.parent)], local, size);
            } else world[i] = goal;
            put(node, local);
        }
    }
};

HeroPerformer::HeroPerformer() : impl_(std::make_unique<Impl>()) {}
HeroPerformer::~HeroPerformer() = default;

void HeroPerformer::open(const std::filesystem::path& folder) {
    const std::lock_guard<std::mutex> hold(impl_->wish_lock);
    impl_->wish = folder;
    impl_->wished = true;
}
// The wish of another thread is taken up between two steps.
void HeroPerformer::Impl::take_wish() {
    const std::lock_guard<std::mutex> hold(wish_lock);
    if (!wished) return;
    wished = false;
    if (wish == folder) return;
    folder = wish;
    files.clear();
    clear();
    for (Slot& h : slots) h = Slot{};
}
bool HeroPerformer::enabled() const { impl_->take_wish(); return !impl_->folder.empty(); }
void HeroPerformer::begin() { impl_->clear(); for (Slot& h : impl_->slots) h.on = false; }
void HeroPerformer::reset() { impl_->clear(); for (Slot& h : impl_->slots) h = Slot{}; }
const Mat34* HeroPerformer::local_of(uint32_t node) const { return impl_->get(node); }
unsigned HeroPerformer::active() const {
    unsigned bits = 0;
    for (unsigned k = 0; k < 4; ++k) if (impl_->slots[k].on) bits |= 1u << k;
    return bits;
}
std::string HeroPerformer::shown(unsigned slot) const {
    if (slot > 3) return {};
    const Slot& h = impl_->slots[slot];
    if (!h.on || h.act < 0) return h.root ? "arcade" : "";
    char out[96];
    std::snprintf(out, sizeof out, "%.15s %.1f x%.2f %.1f/s", h.perf->acts[size_t(h.act)].name, h.at, h.rate, h.speed);
    return out;
}

bool HeroPerformer::play(const GuestRam& ram, unsigned slot, const HeroTree& tree, const HeroClock& clock, const char* clip) {
    if (slot > 3 || !enabled() || !clip || !tree.nodes || !ram.ok(tree.root, 0x6C)) return false;
    // where the player's node is in the world
    uint32_t above[24];
    unsigned n = 0;
    for (uint32_t node = tree.root; node && n < 24 && ram.ok(node, 0x6C); node = ram.u32(node + 0x18)) above[n++] = node;
    Mat34 world{1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0};
    while (n--) {
        Mat34 local;
        ram.floats(above[n] + 0x3C, local.data(), 12);
        if (ram.u32(above[n] + 4) & 8) {
            float size[3];
            ram.floats(above[n] + 0x30, size, 3);
            world = mat_concat_scaled(world, local, size);
        } else world = mat_concat(world, local);
    }
    return impl_->play(ram, slot, tree, clock, clip, world);
}

// The players of the game: record +0x0C node, +0x08 class, +0xC8 state; the animation tree at +0x5C (gdl_structs.h Atree).
void HeroPerformer::step(const GuestRam& s) {
    const unsigned arcade = arcade_;
    begin();
    if (!enabled()) return;
    for (unsigned k = 0; k < 4; ++k) {
        const uint32_t rec = kPlayers + k * kStride, tree = rec + 0x5C, anim = tree + 4;
        const auto off = [&] { if (impl_->slots[k].root) impl_->slots[k] = Slot{}; };
        if (arcade >> k & 1 || !s.ok(rec, kStride) || !s.u32(rec + 0xC8) || !s.ok(s.u32(rec + 0x0C), 0x6C)) { off(); continue; }
        const uint32_t cls = s.u32(rec + 8), nodes = s.u32(tree + 0x40), seqs = s.u32(anim);
        const int count = s.i32(tree + 0x3C), seq = s.s16(anim + 0x0E), clips = s.s16(anim + 0x0C);
        if (cls >= 16 || count <= 0 || count > 256 || !s.ok(nodes, uint32_t(count) * 0xC4) || seq < 0 || seq >= clips || !s.ok(seqs, uint32_t(clips) * 0x30)) { off(); continue; }
        uint32_t list[256];
        uint32_t model = ~0u;
        for (int i = 0; i < count; ++i) {
            list[i] = s.u32(nodes + uint32_t(i) * 0xC4);
            if (model == ~0u && s.ok(list[i], 0x6C) && s.u8(list[i]) == 2) model = s.u32(list[i] + 0x10) >> 16;
        }
        // "/players/WAR/RED10/": the heroes' own outfits. Secret costumes have other folders and stay as they are.
        if (model > 0x400 || !s.ok(kModelNames + model * 0x30, 0x30)) { off(); continue; }
        char dir[49] = {};
        std::memcpy(dir, s.ptr(kModelNames + model * 0x30), 48);
        const char* p = dir;
        while (*p == '/') ++p;
        size_t len = std::strlen(p);
        while (len && p[len - 1] == '/') --len;
        const auto same = [](const char* a, const char* b, size_t n) {
            for (size_t i = 0; i < n; ++i) if ((a[i] | 32) != (b[i] | 32)) return false;
            return true;
        };
        int colour = -1;
        if (len == (cls < 8 ? 17u : 15u) && same(p, "players/", 8) && same(p + 8, kCodes[cls], 3) && p[11] == '/' && (cls >= 8 || p[16] == '0'))
            for (int c = 0; c < 4; ++c) if (same(p + 12, kColours[c], 3)) colour = c;
        if (colour < 0) { off(); continue; }
        HeroClock t;
        t.seq = seq;
        t.frame = s.f32(anim + 0x18); t.frames = float(s.s16(anim + 0x10)); t.tick = s.f32(anim + 0x2C) / 30;
        t.start = s.f32(anim + 0x20); t.blend_end = s.f32(anim + 0x24); t.now = s.f32(anim + 0x30);
        if (!(t.tick > 1e-3f) || !(t.tick < 1)) t.tick = 1 / 30.f;
        char name[33] = {};
        std::memcpy(name, s.ptr(seqs + uint32_t(seq) * 0x30), 32);
        const HeroTree body{s.u32(rec + 0x0C), list, unsigned(count), int(cls), colour, s.u32(rec + 0x638)};
        play(s, k, body, t, name);
    }
}

} // namespace gdl::scene
