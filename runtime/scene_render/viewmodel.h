// SPDX-License-Identifier: BSD-3-Clause
#pragma once
// The first-person viewmodel of a hero (docs/viewmodels.md): two whole arms and what they carry, built for this view only.
//   Model     <code>.gdv: geometry in metres in a rest pose, the frames of its nodes there, its pictures
//   Moves     fx/viewmodels/<code>.txt: how the hands go, as keys of grips, and which clip of the arcade plays which stretch
//   Animator  one player's hands: clip and clock in, the matrices of the nodes out, in eye space (x right, y up, z ahead)
// Plain algebra without a graphics card, so the tests run it alone. Nothing here knows the third-person hero.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace gdl::viewmodel {
struct V { float x = 0, y = 0, z = 0; };
inline V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V operator*(V a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(V a) { return std::sqrt(dot(a, a)); }
inline V unit(V a, V other = {0, 1, 0}) { const float l = length(a); return l > 1e-6f ? a * (1 / l) : other; }
inline V mix(V a, V b, float t) { return a + (b - a) * t; }
inline float smooth(float t) { t = std::clamp(t, 0.f, 1.f); return t * t * (3 - 2 * t); }

struct Q { float w = 1, x = 0, y = 0, z = 0; };
inline float dot(Q a, Q b) { return a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z; }
inline Q unit(Q a) { const float l = std::sqrt(dot(a, a)); return l > 1e-9f ? Q{a.w / l, a.x / l, a.y / l, a.z / l} : Q{}; }
inline Q operator*(Q a, Q b) {
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}
inline Q conj(Q a) { return {a.w, -a.x, -a.y, -a.z}; }
inline V turn(Q q, V v) { const V u{q.x, q.y, q.z}, t = cross(u, v) * 2; return v + t * q.w + cross(u, t); }
inline Q about(V axis, float angle) { const float s = std::sin(angle / 2); return {std::cos(angle / 2), axis.x * s, axis.y * s, axis.z * s}; }
inline Q slerp(Q a, Q b, float t) {
    if (dot(a, b) < 0) b = {-b.w, -b.x, -b.y, -b.z};
    return unit(Q{a.w + (b.w - a.w) * t, a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t});
}
// A rigid frame: columns x, y, z and an origin.
struct Frame {
    V x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1}, o{};
    V dir(V v) const { return x * v.x + y * v.y + z * v.z; }
    V at(V v) const { return o + dir(v); }
    Frame inverse() const {
        Frame r{{x.x, y.x, z.x}, {x.y, y.y, z.y}, {x.z, y.z, z.z}, {}};
        r.o = r.dir(o) * -1.f;
        return r;
    }
};
inline Frame operator*(const Frame& a, const Frame& b) { return {a.dir(b.x), a.dir(b.y), a.dir(b.z), a.at(b.o)}; }
inline Frame frame(Q q, V o = {}) { return {turn(q, {1, 0, 0}), turn(q, {0, 1, 0}), turn(q, {0, 0, 1}), o}; }
inline Q rotation(const Frame& f) {
    const float t = f.x.x + f.y.y + f.z.z;
    if (t > 0) { const float s = std::sqrt(t + 1) * 2; return unit(Q{s / 4, (f.y.z - f.z.y) / s, (f.z.x - f.x.z) / s, (f.x.y - f.y.x) / s}); }
    if (f.x.x > f.y.y && f.x.x > f.z.z) { const float s = std::sqrt(1 + f.x.x - f.y.y - f.z.z) * 2; return unit(Q{(f.y.z - f.z.y) / s, s / 4, (f.y.x + f.x.y) / s, (f.z.x + f.x.z) / s}); }
    if (f.y.y > f.z.z) { const float s = std::sqrt(1 + f.y.y - f.x.x - f.z.z) * 2; return unit(Q{(f.z.x - f.x.z) / s, (f.y.x + f.x.y) / s, s / 4, (f.z.y + f.y.z) / s}); }
    const float s = std::sqrt(1 + f.z.z - f.x.x - f.y.y) * 2;
    return unit(Q{(f.x.y - f.y.x) / s, (f.z.x + f.x.z) / s, (f.z.y + f.y.z) / s, s / 4});
}
// y along `y`, z as near to `z` as it can be, x = y x z.
inline Frame look(V y, V z, V o = {}) {
    y = unit(y);
    z = z - y * dot(y, z);
    if (length(z) < 1e-4f) z = cross(y, std::fabs(y.x) < .8f ? V{1, 0, 0} : V{0, 0, 1});
    z = unit(z, {0, 0, 1});
    return {cross(y, z), y, z, o};
}
inline Frame mirrored(const Frame& f) { return {{f.x.x, -f.x.y, -f.x.z}, {-f.y.x, f.y.y, f.y.z}, {-f.z.x, f.z.y, f.z.z}, {-f.o.x, f.o.y, f.o.z}}; }

// ---- the model
// kSleeveR, kSleeveL: the loose hem of a sleeve or fur at the wrist (rest as the arm's kTwist); kDangle: something loose on the main
// weapon, a tassel or a ribbon (rest: the weapon's axes, origin at its pivot). A file may leave these last three out.
enum Node : int { kUpper, kFore, kTwist, kHand, kFinger, kArm = 19, kMain = 38, kOff, kNock, kArrow, kLimbUp, kLimbDown,
                  kSleeveR, kSleeveL, kDangle, kNodes, kLeast = kSleeveR };
enum Group : uint32_t { kGroupArms, kGroupMain, kGroupOff, kGroupArrow, kGroups };

struct Model {
    static constexpr size_t kPart = 32, kFigure = 48, kLook = 16, kExtra = 32;
    uint32_t parts = 0, points = 0, indices = 0, figure_points = 0, figure_indices = 0, cls = 0;
    std::array<Frame, kNodes> rest{};
    float upper[2]{}, fore[2]{};                     // lengths; right, left
    float grip[2][25]{};                             // the fist around what it holds: five fingers of (spread, turn, bend, bend, bend)
    Frame hold[2];                                   // the grip in the hand: y the shaft, z the way the knuckles look
    V low{}, high{}, string{}, fuse{};               // the weapon in its own frame; middle of the string; end of the fuse
    float radius = .016f, arrow = 0;
    V tip{}, edge[2]{};                              // its light or its point; the blade from guard to point
    V rest_on{.012f, .02f, .01f};                    // where an arrow lies on the bow, frame of the weapon
    float glow[4]{};                                 // the light the tip throws on hand and shaft: colour, strength
    Frame bind;                                      // from the bind pose of the arcade's weapon (units) to the weapon's frame; scaled
    std::vector<uint8_t> geometry;                   // DressPart, DressFigure, DressLook, indices, as they stand in the file, then the pictures
    // Sets of pictures, the arms' and the things' (DressPart.reserved[1]): albedo with the dye in its alpha, normal, surface with
    // the glow in its alpha; GTEX files in `geometry`. No set: a file of the first format, which can be moved but not drawn.
    struct Span { size_t at = 0, bytes = 0; };
    uint32_t sets = 0;
    Span picture[2][3]{};

    const uint8_t* part_data() const { return geometry.data(); }
    size_t figure_at() const { return parts * kPart; }
    size_t look_at() const { return figure_at() + points * kFigure; }
    size_t index_at() const { return look_at() + points * kLook; }

    bool parse(const std::vector<uint8_t>& d) {
        constexpr size_t kHead = 64, kNumbers = 4 + 2 * (25 + 12) + 12 + 12;
        uint32_t h[14];
        if (d.size() < kHead || std::memcmp(d.data(), "GDLVIEW", 7) || (d[7] != '1' && d[7] != '2')) return false;
        const bool two = d[7] == '2';
        std::memcpy(h, d.data() + 8, sizeof h);
        parts = h[0]; points = h[1]; indices = h[2]; figure_points = two ? 0 : h[4]; figure_indices = two ? 0 : h[5]; cls = h[6];
        sets = two ? h[4] : 0;
        if (two && (!sets || sets > 2 || h[5] != kExtra)) return false;
        const uint32_t nodes = h[3];
        if (nodes < kLeast || nodes > kNodes || !parts || parts > 64 || !points || points > 1u << 20 || !indices || indices > 1u << 23 || indices % 3 || cls > 15) return false;
        const size_t numbers = kNumbers + (two ? kExtra : 0);
        size_t at = kHead + nodes * 48 + numbers * 4;
        // Kinds of file: 1 slim: of a DressLook only `open`, the rest is alike everywhere or follows from the place; 2 brief: and three
        // bytes an index; 3 tight: and a DressFigure of 40 bytes; 4 close: of 34, `middle` as steps of 1/262136 m from the place.
        const bool slim = two && h[7] >= 1 && h[7] <= 4, brief = slim && h[7] >= 2, tight = slim && h[7] >= 3, close = slim && h[7] == 4;
        const size_t look = slim ? 1 : kLook, figure = close ? 34 : tight ? 40 : kFigure, bytes = parts * kPart + size_t(points) * (figure + look) + size_t(indices) * (brief ? 3 : 4);
        if (two ? d.size() < at + bytes : d.size() != at + bytes) return false;
        size_t end = bytes;
        for (uint32_t k = 0; k < sets * 3; ++k) {
            uint32_t n = 0;
            if (d.size() - at - end < 4) return false;
            std::memcpy(&n, d.data() + at + end, 4);
            end += 4;
            if (d.size() - at - end < n) return false;
            picture[k / 3][k % 3] = {end, n};
            end += n;
        }
        if (at + end != d.size()) return false;
        const auto rows = [](const float* m) { return Frame{{m[0], m[4], m[8]}, {m[1], m[5], m[9]}, {m[2], m[6], m[10]}, {m[3], m[7], m[11]}}; };
        std::vector<float> n(nodes * 12 + numbers);
        std::memcpy(n.data(), d.data() + kHead, n.size() * 4);
        for (float x : n) if (!std::isfinite(x) || std::fabs(x) > 100) return false;
        for (uint32_t k = 0; k < nodes; ++k) rest[k] = rows(&n[k * 12]);
        if (nodes <= kSleeveR) rest[kSleeveR] = rest[kTwist];
        if (nodes <= kSleeveL) rest[kSleeveL] = rest[kArm + kTwist];
        if (nodes <= kDangle) rest[kDangle] = rest[kMain];
        const float* p = &n[nodes * 12];
        for (int s = 0; s < 2; ++s) { upper[s] = *p++; fore[s] = *p++; if (!(upper[s] > .05f) || !(fore[s] > .05f)) return false; }
        for (int s = 0; s < 2; ++s) { std::copy_n(p, 25, grip[s]); p += 25; hold[s] = rows(p); p += 12; }
        low = {p[0], p[1], p[2]}; high = {p[3], p[4], p[5]}; radius = p[6];
        string = fuse = {p[7], p[8], p[9]}; arrow = p[10];
        bind = rows(p + 12);
        tip = edge[1] = {0, high.y * .90f, 0}; edge[0] = {0, high.y * .35f, 0};
        if (two) {
            p += 24;
            tip = {p[0], p[1], p[2]}; std::copy_n(p + 3, 4, glow);
            edge[0] = {p[7], p[8], p[9]}; edge[1] = {p[10], p[11], p[12]};
            rest_on = {p[13], p[14], p[15]};
        }
        const uint8_t* from = d.data() + at;
        if (!slim) geometry.assign(from, d.data() + d.size());
        else {                                           // as DressPart, DressFigure, DressLook and indices of four bytes
            float scale = 0;                             // metres to DressLook::rest
            std::memcpy(&scale, &h[8], 4);
            if (!(scale > 0) || !(scale < 1e6f)) return false;
            const size_t full = index_at() + size_t(indices) * 4;
            geometry.assign(full + (d.size() - at - bytes), 0);
            std::memcpy(geometry.data(), from, parts * kPart);
            std::memcpy(geometry.data() + full, from + bytes, d.size() - at - bytes);
            for (auto& set : picture) for (auto& one : set) one.at += full - bytes;
            const uint8_t *figures = from + parts * kPart, *open = figures + points * figure, *list = open + points;
            for (uint32_t k = 0; k < points; ++k) {
                uint8_t *f = &geometry[figure_at() + size_t(k) * kFigure], *to = &geometry[look_at() + size_t(k) * kLook];
                const uint8_t* in = figures + size_t(k) * figure;
                if (!tight) std::memcpy(f, in, kFigure);
                else {                                   // the joints as bytes, no reserved word
                    std::memcpy(f, in, close ? 16 : 32);
                    if (close) {
                        float p[3]; int16_t by[3];
                        std::memcpy(p, in, 12); std::memcpy(by, in + 16, 6);
                        for (int c = 0; c < 3; ++c) p[c] += float(by[c]) / 262136.f;
                        std::memcpy(f + 16, p, 12); std::memcpy(f + 28, in + 22, 4);
                    }
                    const uint8_t* last = in + (close ? 26 : 32);
                    for (int c = 0; c < 4; ++c) f[32 + 2 * c] = last[c];
                    std::memcpy(f + 40, last + 4, 4);
                }
                std::memcpy(to, &h[9], kLook);
                float v[3];
                std::memcpy(v, f, 12);
                for (int c = 0; c < 3; ++c) { const int16_t q = int16_t(std::lrint(std::clamp(v[c] * scale, -32767.f, 32767.f))); std::memcpy(to + c * 2, &q, 2); }
                to[9] = open[k];
            }
            const size_t wide = brief ? 3 : 4;
            for (uint32_t k = 0; k < indices; ++k) std::memcpy(&geometry[index_at() + size_t(k) * 4], list + size_t(k) * wide, wide);
        }
        // What the graphics card will follow must stay inside.
        for (uint32_t k = 0; k < parts; ++k) {
            uint32_t v[2], group, set;
            std::memcpy(v, &geometry[k * kPart], 8); std::memcpy(&group, &geometry[k * kPart + 12], 4); std::memcpy(&set, &geometry[k * kPart + 16], 4);
            const uint8_t stream = geometry[k * kPart + 8], texture = geometry[k * kPart + 9];
            if (stream != 1 || v[0] > indices || v[1] > indices - v[0] || v[1] % 3 || group >= kGroups || texture > 4 || (two && set >= sets)) return false;
        }
        for (uint32_t k = 0; k < points; ++k) {
            uint16_t node[4];
            std::memcpy(node, &geometry[figure_at() + k * kFigure + 32], 8);
            const uint8_t* w = &geometry[figure_at() + k * kFigure + 40];
            for (int c = 0; c < 4; ++c) if (w[c] && node[c] >= nodes) return false;
        }
        for (uint32_t k = 0; k < indices; ++k) { uint32_t i; std::memcpy(&i, &geometry[index_at() + size_t(k) * 4], 4); if (i >= points) return false; }
        return true;
    }
    bool read(const std::filesystem::path& file) {
        std::ifstream in(file, std::ios::binary | std::ios::ate);
        if (!in) return false;
        const auto n = in.tellg();
        if (n <= 0 || n > std::streamoff(256) << 20) return false;
        std::vector<uint8_t> d(static_cast<size_t>(n));
        in.seekg(0);
        if (in.read(reinterpret_cast<char*>(d.data()), n) && parse(d)) return true;
        std::fprintf(stderr, "scene renderer: %s is damaged\n", file.string().c_str());
        return false;
    }
};

// ---- the moves
// An arm: from where a hand is to where its arm has to be, and how far the hand may ask
inline V spin(Q q) {                                     // a turn as axis times angle, the short way
    if (q.w < 0) q = {-q.w, -q.x, -q.y, -q.z};
    const V u{q.x, q.y, q.z}; const float s = length(u);
    return s < 1e-7f ? u * 2 : u * (2 * std::atan2(s, q.w) / s);
}
inline Q turned(V w) { const float a = length(w); return a < 1e-7f ? unit(Q{1, w.x / 2, w.y / 2, w.z / 2}) : about(w * (1 / a), a); }
inline V between(V a, V b) { const V c = cross(a, b); const float s = length(c); return s < 1e-6f ? V{} : c * (std::atan2(s, dot(a, b)) / s); }
inline float held(float x, float most) { return most * std::tanh(x / most); }        // never beyond, without an edge

// A wrist is at ease up to 35 degrees to the palm or the back and 15 to a side; 50 and 25 are its limit, a share of 1.
struct Arm { V shoulder, elbow, wrist, down; float share, bend, flex, side, roll, sure, helped; };
class Arms {
public:
    static constexpr float kFlexMost = .873f, kSideMost = .436f, kSeam = 2.18f, kStretch = .92f, kSink = 2.5f, kTurn = 6.2831853f;
    Arms(const Model& model, V elbow, float give) : m(model), out_{elbow}, give_(std::clamp(give, .01f, 1.2f)) {}

    // Before the wrist bends, the arm comes round to the hand: first the elbow swings about shoulder and wrist, then the forearm goes along
    // and the shoulder, which nobody sees, behind it. In closed form, so that a small change of the hand is a small one of the arm.
    Arm solve(int s, const Frame& hand, V shoulder, float swing) const {
        const float side = s ? -1.f : 1.f, a = m.upper[s], b = m.fore[s], near_ = std::fabs(a - b) * 1.05f + .02f;
        Arm t{};
        t.wrist = hand.o; t.shoulder = shoulder;
        V line = t.wrist - t.shoulder;
        float d = length(line);
        // An arm is not stretched to its end: the chest turns and the shoulder follows, so that the elbow keeps hanging below the picture.
        if (const float easy = kStretch * (a + b), more = (.985f - kStretch) * (a + b); d > easy) {
            const float to = easy + more * (1 - std::exp(-(d - easy) / more));
            t.shoulder = t.wrist - unit(line + V{0, (d - to) * (1 + kSink * (d - to)), 0}) * to; d = to;
        }
        if (d < near_) { t.shoulder = t.wrist - unit(line, {0, 0, 1}) * near_; d = near_; }
        const V axis = (t.wrist - t.shoulder) * (1 / d);
        V pole{side * out_.x, out_.y, out_.z};
        pole = turn(about(axis, -side * swing), pole - axis * dot(pole, axis));
        pole = unit(pole - axis * dot(pole, axis), {0, -1, 0});
        const float along = (a * a - b * b + d * d) / (2 * d), high = std::sqrt(std::max(0.f, a * a - along * along));
        t.elbow = t.shoulder + axis * along + pole * high;
        bent(s, hand, t);
        {   // about shoulder and wrist: outwards further than in front of the chest
            const float sure = smooth(std::min(length(cross(t.down, axis)), length(cross(hand.y, axis))) * 4), out = -side * round(axis, t.down, hand.y);
            const float by = soft(out, out > 0 ? 1.25f : .70f) * smooth((t.share - .25f) / .5f) * sure;
            t.elbow = t.shoulder + axis * along + turn(about(axis, -side * by), pole) * high;
            bent(s, hand, t);
        }
        constexpr float easy = .45f;
        if (const V over = cross(t.down, hand.y); t.share > easy && length(over) > 1e-4f) {
            const float left_over = easy + .22f * (1 - std::exp(-(t.share - easy) / .7f));
            const V home = t.shoulder;
            t.elbow = t.wrist - turn(about(unit(over), soft(t.bend * (1 - left_over / t.share), give_)), t.down) * b;
            t.shoulder = t.elbow + unit(home - t.elbow, {0, 0, -1}) * a;
            bent(s, hand, t);
        }
        // The forearm turns some 85 degrees either way from where the thumb points along the bend of the elbow; the upper arm helps. Arms held up
        // before the eyes turn the hand the one way far more than the other, so what counts as "round the other way" begins late there: the
        // range is from -235 to 125 degrees.
        const V up = t.shoulder - t.elbow, thumb = unit(up - t.down * dot(up, t.down), {0, 1, 0});
        const V level = cross(thumb, t.down) * side, z = hand.z - t.down * dot(hand.z, t.down);
        const float x = length(z) < .05f ? 0.f : std::atan2(dot(cross(level, z), t.down), dot(level, z)) * side;
        t.roll = (x > kSeam ? x - kTurn : x) * side;
        t.sure = smooth(std::min(kSeam - t.roll * side, t.roll * side + kTurn - kSeam) / .6f);
        if (const float over = std::fabs(t.roll) - .8f; over > 0) {
            // a straight arm turns as one, a bent one would take the shoulder along: no further than .2 m. The shoulder drawn stays where it is,
            // out of the picture; only the bend of the elbow turns.
            const float off_axis = a * length(cross(unit(up), t.down)), most = std::min(.1f / std::max(off_axis, 1e-3f), 1.f) * 2.6f;
            t.helped = std::copysign(held(over, most) * t.sure, t.roll);
            t.roll -= t.helped;
        }
        return t;
    }
    // What is still too much, the hand gives way to: first about the shaft, so that the weapon keeps its way and only its edge turns, then the
    // weapon too. `stiff`: 1 as far as a wrist can just go, .66 where it is at ease. `whole`: all of it at once, as a blade trails its hand.
    void ease(int s, Frame& grip, V shoulder, float swing, float stiff, float share, bool whole = false) const {
        if (share <= 0) return;
        const Frame hold = m.hold[s].inverse();
        const float free = .62f * stiff, more = .32f * stiff;
        for (int k = 0; k < 10; ++k) {
            const bool about_shaft = k < 5 && !whole;
            Arm t = solve(s, grip * hold, shoulder, swing);
            if (const float over = std::fabs(t.roll) - 1.15f; over > 0 && !about_shaft) {        // back about the forearm
                const float most = k > 5 ? 1.50f : 1.15f + .35f * (1 - std::exp(-over / .35f));
                if (const float by = std::fabs(t.roll) - most; by > 0) grip = frame(about(t.down, -std::copysign(by * share * t.sure, t.roll)) * rotation(grip), grip.o);
                t = solve(s, grip * hold, shoulder, swing);
            }
            const float most = k % 5 ? free + more : free + more * (1 - std::exp(-std::max(0.f, t.share - free) / more));
            if (t.share <= most) continue;
            const V axis = cross((grip * hold).y, t.down);
            if (length(axis) < 1e-4f) continue;
            const V way = unit(axis) * (t.bend * (1 - most / t.share) * share * (1 - smooth((t.bend - 2.1f) / .9f)));
            grip = frame((about_shaft ? about(grip.y, dot(way, grip.y)) : turned(way)) * rotation(grip), grip.o);
        }
    }
    // How a second hand has to be turned about the shaft for its wrist to be at ease, looked for from `turned`. `on` gives its grip.
    template <class F> float round_shaft(int s, const F& on, V shaft, float turned, V shoulder, float swing) const {
        const Frame hold = m.hold[s].inverse();
        for (int k = 0; k < 6; ++k) {
            const Frame hand = on(turned) * hold;
            const Arm t = solve(s, hand, shoulder, swing);
            turned += .8f * round(shaft, hand.y, t.down) * smooth(std::min(length(cross(t.down, shaft)), length(cross(hand.y, shaft))) * 3);
        }
        return turned;
    }

private:
    // A turn that never exceeds `most` and dies away towards half a turn, where both ways are as far: no flip there.
    static float soft(float x, float most) { return held(x, most) * (1 - smooth(std::fabs(x) - 2.f)); }
    static float round(V axis, V from, V to) { from = from - axis * dot(from, axis); to = to - axis * dot(to, axis); return std::atan2(dot(cross(from, to), axis), dot(from, to)); }
    static void bent(int s, const Frame& hand, Arm& t) {
        t.down = unit(t.wrist - t.elbow);
        const float a = dot(t.down, hand.x) * (s ? -1.f : 1.f), b = dot(t.down, hand.z), c = dot(t.down, hand.y);
        const float across = std::max(std::hypot(a, b), 1e-6f);
        t.bend = std::atan2(across, c); t.flex = t.bend * b / across; t.side = t.bend * a / across;
        t.share = std::hypot(t.flex / kFlexMost, t.side / kSideMost);
    }
    const Model& m;
    V out_;                                              // where the elbow points, for a right arm
    float give_;
};

enum Channel : int {
    kGripR, kGripL,                                  // position (3), then the way the shaft and the knuckles point (6)
    kPoseR, kPoseL,                                  // angles of the fingers
    kTwo,                                            // the left hand on the weapon: share, place along the shaft, turn about it (degrees)
    kDraw,                                           // the string: how far it is drawn (metres), share of the left hand on it
    kShow,                                           // weapon, other item, arrow: 0 hidden
    kRig,                                            // everything together: pitch, yaw, roll (degrees), x, y, z (metres)
    kElbow,                                          // lifts of the elbows (degrees about shoulder and wrist), right and left
    kAddR, kAddL,                                    // on top of wherever that hand is: x, y, z (metres), pitch, yaw, roll about its grip (degrees)
    kHold,                                           // the leading hand on the weapon: metres along the shaft, degrees about it, degrees the head tips over
    kFree, kItem,                                    // the weapon, and what the other hand holds, out of the hand: as a grip, then the share
    kNocked,                                         // the arrow: 1 lies on the string, 0 is in the hand; without keys it goes with the hand on the string
    kShake,                                          // trembling: amount, speed
    kLit,                                            // the fuse: 0 dark, 1 burns, 2 about to go off
    kEye,                                            // what the eye itself does: pitch, yaw, roll (degrees), x, y, z (metres)
    kAlong,                                          // no keys of one's own: how the body goes along with a blow, a turn about the weapon's hand (`fit`)
    kChannels
};
inline constexpr int kWidth[kChannels] = {9, 9, 25, 25, 3, 2, 3, 6, 2, 6, 6, 3, 10, 10, 1, 2, 1, 6, 3};
constexpr bool has_turn(int c) { return c == kGripR || c == kGripL || c == kFree || c == kItem; }     // numbers 3..6 are a quaternion

struct Key { float t; char ease; std::array<float, 25> v; };
struct Track {
    std::string name;
    float length = 1;
    bool loop = false, stride = false;               // stride: `length` is one walk cycle of two steps, driven by the ground covered
    std::map<std::string, float> marks;
    std::array<std::vector<Key>, kChannels> keys;
    std::array<bool, 2> by_weapon{};                 // the additions are for the weapon's and the other hand, not for right and left
    std::array<bool, kChannels> lent{};              // keys taken over from another track; the first key of one's own replaces them
};
struct Clip { int track = 0; float from = 0, to = 0, blend = .12f, step = -1; bool own = false, back = false; std::string first, second; };

struct Moves {
    std::vector<Track> tracks;
    std::map<std::string, Clip> clips;
    std::map<std::string, std::array<float, 25>> poses;
    std::map<std::string, std::vector<float>> set;   // lens, shoulder, elbow, weight, sway, breath, run ... (docs/viewmodels.md)
    std::string error;

    float number(const char* name, size_t k, float other) const {
        const auto f = set.find(name);
        return f != set.end() && k < f->second.size() ? f->second[k] : other;
    }
    V shoulder(int s) const { return {(s ? -1.f : 1.f) * number("shoulder", 0, .19f), number("shoulder", 1, -.27f), number("shoulder", 2, -.10f)}; }
    Arms arms(const Model& m) const { return {m, {number("elbow", 0, .55f), number("elbow", 1, -1.f), number("elbow", 2, -.25f)}, number("give", 0, .5f)}; }
    int find(const std::string& name) const {
        for (size_t k = 0; k < tracks.size(); ++k) if (tracks[k].name == name) return int(k);
        return -1;
    }
    static bool number_of(const std::string& s, float& out) { char* e = nullptr; out = std::strtof(s.c_str(), &e); return e != s.c_str() && !*e && std::isfinite(out); }
    // A time of a track: "0.25", "hit", "hit+0.05", "end-0.1".
    static bool when(const std::string& s, const Track& t, float& out) {
        if (number_of(s, out)) return true;
        const size_t cut = s.find_first_of("+-", 1);
        const std::string mark = s.substr(0, cut);
        float add = 0;
        if (cut != std::string::npos && !number_of(s.substr(s[cut] == '+' ? cut + 1 : cut), add)) return false;
        const auto m = t.marks.find(mark);
        if (mark != "end" && m == t.marks.end()) return false;
        out = (mark == "end" ? t.length : m->second) + add;
        return true;
    }
    // `load`: the text of another file of the folder, by name.
    bool parse(const std::string& text, const std::function<bool(const std::string&, std::string&)>& load, int depth = 0) {
        std::istringstream in(text);
        std::string line;
        int row = 0, now = -1;
        bool skip = false;                           // a "default" track the hero has already
        const auto fail = [&](const std::string& why) { if (error.empty()) error = "line " + std::to_string(row) + ": " + why; return false; };
        while (std::getline(in, line)) {
            ++row;
            if (const size_t c = line.find('#'); c != std::string::npos) line.resize(c);
            std::istringstream words(line);
            std::vector<std::string> w;
            for (std::string s; words >> s;) w.push_back(s);
            if (w.empty()) continue;
            const auto num = [](const std::string& s, float& out) { return number_of(s, out); };
            if (w[0] == "use") {
                std::string other;
                if (w.size() != 2 || depth > 4 || !load || !load(w[1], other)) return fail("cannot read " + (w.size() > 1 ? w[1] : "?"));
                if (!parse(other, load, depth + 1)) { error = w[1] + ", " + error; return false; }
                now = -1; skip = false;
            } else if (w[0] == "set") {
                if (w.size() < 3) return fail("set NAME NUMBERS");
                std::vector<float> v(w.size() - 2);
                for (size_t k = 0; k < v.size(); ++k) if (!num(w[k + 2], v[k])) return fail("not a number: " + w[k + 2]);
                set[w[1]] = v;
            } else if (w[0] == "pose") {             // pose NAME, then 25 numbers in degrees, thumb first
                if (w.size() != 27) return fail("pose NAME and 25 angles");
                auto& p = poses[w[1]];
                for (int k = 0; k < 25; ++k) { if (!num(w[size_t(k) + 2], p[size_t(k)])) return fail("not a number: " + w[size_t(k) + 2]); p[size_t(k)] *= .0174532925f; }
            } else if (w[0] == "track") {            // track NAME SECONDS [loop|stride] [like TRACK] [default]; the same name again starts it anew
                if (w.size() < 3) return fail("track NAME SECONDS");
                now = find(w[1]);
                skip = now >= 0 && w.back() == "default";
                if (skip) continue;
                Track t;
                int like = -1;
                for (size_t k = 3; k < w.size(); ++k) {
                    if (w[k] == "loop") t.loop = true;
                    else if (w[k] == "stride") t.loop = t.stride = true;
                    else if (w[k] == "like" && k + 1 < w.size()) { like = find(w[++k]); if (like < 0) return fail("no track " + w[k]); }
                    else if (w[k] == "default" && k + 1 == w.size()) {}
                    else return fail("unknown word " + w[k]);
                }
                if (w[2] == "=" && like >= 0) t.length = tracks[size_t(like)].length;
                else if (!num(w[2], t.length) || t.length < .01f) return fail("length of the track");
                const int place = now < 0 ? int(tracks.size()) : now;
                std::vector<Fist> fists;
                if (like >= 0) {                     // the other's keys and marks, stretched to this length
                    const Track& o = tracks[size_t(like)];
                    const float by = t.length / o.length;
                    t.keys = o.keys; t.marks = o.marks; t.by_weapon = o.by_weapon; t.lent.fill(true);
                    for (auto& [n, at] : t.marks) at *= by;
                    for (auto& c : t.keys) for (auto& k : c) k.t *= by;
                    for (Fist g : grips_) if (g.track == like) { g.track = place; fists.push_back(g); }
                }
                t.name = w[1];
                std::erase_if(grips_, [&](const Fist& g) { return g.track == now; });
                grips_.insert(grips_.end(), fists.begin(), fists.end());
                if (now < 0) { now = place; tracks.push_back(t); } else tracks[size_t(now)] = t;
            } else if (skip && w[0] != "clip") {
            } else if (w[0] == "mark") {
                float t;
                if (now < 0 || w.size() != 3 || !num(w[2], t)) return fail("mark NAME SECONDS, in a track");
                tracks[size_t(now)].marks[w[1]] = t;
            } else if (w[0] == "clip") {             // clip NAME TRACK [FROM TO] [blend SECONDS] [step SHARE]; without a stretch the track plays by itself
                if (w.size() < 3) return fail("clip NAME TRACK FROM TO");
                Clip c;
                c.track = find(w[2]);
                if (c.track < 0) return fail("no track " + w[2]);
                size_t k = 3;
                if (w.size() > 4 && w[3] != "blend" && w[3] != "step") { c.first = w[3]; c.second = w[4]; k = 5; } else c.own = true;
                for (; k < w.size(); k += 2) {
                    float v = 0;
                    if (k + 1 >= w.size() || !num(w[k + 1], v) || v < 0 || v > 2) return fail("blend SECONDS or step SHARE");
                    if (w[k] == "blend") c.blend = v; else if (w[k] == "step") c.step = v; else return fail("unknown word " + w[k]);
                }
                clips[w[1]] = c;
                if (skip) { skip = false; now = -1; }
            } else {
                if (now < 0) return fail("unknown word " + w[0]);
                Track& t = tracks[size_t(now)];
                Key key{};
                size_t k = 1;
                static const std::map<std::string, int> names{{"r", kGripR}, {"l", kGripL}, {"rf", kPoseR}, {"lf", kPoseL}, {"two", kTwo}, {"draw", kDraw}, {"show", kShow}, {"rig", kRig}, {"elbow", kElbow},
                    {"r+", kAddR}, {"l+", kAddL}, {"w+", kAddR}, {"o+", kAddL}, {"hold", kHold}, {"free", kFree}, {"item", kItem}, {"arrow", kNocked}, {"shake", kShake}, {"lit", kLit}, {"eye", kEye}};
                const auto c = names.find(w[0]);
                if (c == names.end()) return fail("unknown word " + w[0]);
                if (w.size() < 3 || !when(w[1], t, key.t)) return fail("time of the key");
                if (c->second == kAddR || c->second == kAddL) t.by_weapon[size_t(c->second - kAddR)] = w[0][0] == 'w' || w[0][0] == 'o';
                k = 2;
                key.ease = 0;
                if (w[k].size() == 1 && std::strchr("=!~", w[k][0])) key.ease = w[k++][0];     // still, impact, straight
                auto& keys = t.keys[size_t(c->second)];
                if (t.lent[size_t(c->second)]) {     // what was taken over gives way to the first key of one's own
                    t.lent[size_t(c->second)] = false;
                    keys.clear();
                    std::erase_if(grips_, [&](const Fist& g) { return g.track == now && g.channel == c->second; });
                }
                if (c->second == kPoseR || c->second == kPoseL) {       // a pose, or two and the share of the second
                    if (k >= w.size()) return fail("name of the pose");
                    float share = 0;
                    const std::string a = w[k], b = k + 1 < w.size() ? w[k + 1] : a;
                    if (k + 2 < w.size() && !num(w[k + 2], share)) return fail("share of the second pose");
                    if (k + 1 < w.size() && k + 2 >= w.size()) return fail("share of the second pose");
                    for (const auto* n : {&a, &b}) if (*n != "grip" && !poses.count(*n)) return fail("no pose " + *n);
                    // The fist belongs to the model, so it is mixed in when the track is played: the last numbers say so.
                    key.v.fill(0);
                    const auto of = [&](const std::string& n, float s) { if (n != "grip") for (size_t q = 0; q < 25; ++q) key.v[q] += poses[n][q] * s; else grips_.push_back({now, c->second, keys.size(), s}); };
                    of(a, 1 - share); of(b, share);
                } else {
                    const size_t need = size_t(kWidth[c->second]);
                    if (w.size() - k != need) return fail(w[0] + " needs " + std::to_string(need) + " numbers");
                    std::array<float, 25> n{};
                    for (size_t q = 0; q < need; ++q) if (!num(w[k + q], n[q])) return fail("not a number: " + w[k + q]);
                    if (c->second == kFree || c->second == kItem) std::rotate(n.begin(), n.begin() + 1, n.begin() + 10);      // written with the share first
                    key.v = n;
                    if (has_turn(c->second)) {
                        const Q q = rotation(look({n[3], n[4], n[5]}, {n[6], n[7], n[8]}));
                        key.v[3] = q.w; key.v[4] = q.x; key.v[5] = q.y; key.v[6] = q.z; key.v[7] = key.v[8] = 0;
                    }
                }
                if (!keys.empty() && key.t <= keys.back().t) return fail("keys must go forward in time");
                if (has_turn(c->second) && !keys.empty()) {             // the short way round
                    const auto& b = keys.back().v;
                    if (b[3] * key.v[3] + b[4] * key.v[4] + b[5] * key.v[5] + b[6] * key.v[6] < 0) for (int q = 3; q < 7; ++q) key.v[size_t(q)] = -key.v[size_t(q)];
                }
                keys.push_back(key);
            }
        }
        if (depth) return true;
        if (find("idle") < 0) return fail("no track idle");
        // A hero may give a track of the common file new marks, so the clips look them up last.
        for (auto& [name, c] : clips) if (!c.own) {
            const Track& t = tracks[size_t(c.track)];
            if (!when(c.first, t, c.from) || !when(c.second, t, c.to) || c.to < c.from) return fail("clip " + name + ": no stretch " + c.first + " " + c.second + " in " + t.name);
            c.back = c.to > t.length - .01f || (name.back() == 'R' && clips.count(name.substr(0, name.size() - 1)));       // the way back from a blow, not one
        }
        return true;
    }
    // The shares of the fist, by key.
    struct Fist { int track, channel; size_t key; float share; };
    std::vector<Fist> grips_;
    // Makes the moves this model's: puts its fist into the finger keys, and turns every key of a hand to what the wrist can do.
    void fit(const Model& m) {
        for (const auto& g : grips_) {
            auto& keys = tracks[size_t(g.track)].keys[size_t(g.channel)];
            if (g.key >= keys.size()) continue;
            for (size_t q = 0; q < 25; ++q) keys[g.key].v[q] += m.grip[g.channel == kPoseL][q] * g.share;
        }
        grips_.clear();
        eased.clear();
        outline(m);
        const int idle = find("idle"), lead = m.cls % 8 == 7;
        // The projectile travels separately. Keep the throwing hand closed
        // around the shaft, or cupped under the next bomb for Jester and Hyena.
        for (Track& t : tracks) {
            const auto& keys = t.keys[kShow];
            if (std::any_of(keys.begin(), keys.end(), [lead](const Key& k) { return k.v[lead] < .5f; })) {
                for (Key& k : t.keys[kPoseR]) for (size_t j = 0; j < k.v.size(); ++j)
                    k.v[j] = lead ? .75f * m.grip[0][j] + .25f * k.v[j] : m.grip[0][j];
            }
        }
        if (lead) for (Track& t : tracks) if (t.by_weapon[0] || t.by_weapon[1]) {          // the weapon is in the left hand: the mirror image
            t.by_weapon.fill(false);
            std::swap(t.keys[kAddR], t.keys[kAddL]);
            for (int c : {kAddR, kAddL}) for (Key& k : t.keys[size_t(c)]) for (size_t q : {0, 4, 5}) k.v[q] = -k.v[q];
        }
        // Two edges or none: the weapon is the same the other way round.
        const bool even = m.high.z > 0 ? -m.low.z > .5f * m.high.z : true;
        for (int s = 0; s < 2; ++s) {
            Pinned pin;
            if (idle >= 0) ease_track(m, idle, s, s == lead, even, pin);
            for (size_t t = 0; t < tracks.size(); ++t) if (int(t) != idle) ease_track(m, int(t), s, s == lead, even, pin);
        }
    }
    // What `fit` had to change: degrees about the shaft, and the shaft itself.
    struct Eased { int track; float t; int hand; float round, tilt; V edge, shaft; };
    std::vector<Eased> eased;

private:
    struct Pinned { bool set = false; V o{}; Q asked{}; float round = 0; };        // the stance: where every move begins and ends
    float value(const Track& t, int c, float time, int k) const {                 // of a channel at a time, straight between the keys
        const auto& a = t.keys[size_t(c)];
        if (a.empty()) return 0;
        size_t b = 0; while (b < a.size() && a[b].t <= time) ++b;
        if (!b || b == a.size()) return a[b ? b - 1 : 0].v[size_t(k)];
        return a[b - 1].v[size_t(k)] + (a[b].v[size_t(k)] - a[b - 1].v[size_t(k)]) * (time - a[b - 1].t) / std::max(a[b].t - a[b - 1].t, 1e-4f);
    }
    float idle_value(const Track& t, int c, float time, int k) const { return value(t.keys[size_t(c)].empty() ? tracks[size_t(find("idle"))] : t, c, time, k); }
    // A blade: thin one way, broad the other, held near one end.
public:
    static bool cuts(const Model& m) { const float broad = std::max(m.high.z, -m.low.z); return m.arrow <= 0 && broad > .11f && m.high.x < .45f * broad && m.low.y > -.5f * m.high.y; }
private:
    // Some points all over the weapon, in its own frame: enough to know where it is.
    void outline(const Model& m) {
        shape.clear();
        if (m.geometry.size() < m.look_at()) return;
        std::vector<V> all;
        const Frame home = m.rest[kMain].inverse();
        for (uint32_t k = 0; k < m.points; ++k) {
            const uint8_t* f = &m.geometry[m.figure_at() + size_t(k) * Model::kFigure];
            uint16_t node[4]; float p[3];
            std::memcpy(p, f, 12); std::memcpy(node, f + 32, 8);
            const int n = node[std::max_element(f + 40, f + 44) - (f + 40)];
            if (n == kMain || n == kNock || n == kLimbUp || n == kLimbDown) all.push_back(home.at({p[0], p[1], p[2]}));
        }
        std::vector<float> away(all.size(), 9.f);
        const size_t step = 1 + all.size() / 4000;
        for (size_t at = 0; at < all.size() && shape.size() < 48;) {              // each the farthest from those before it
            shape.push_back(all[at]);
            size_t next = 0;
            for (size_t k = 0; k < all.size(); k += step) { away[k] = std::min(away[k], length(all[k] - shape.back())); if (away[k] > (next ? away[next] : 0.f)) next = k; }
            if (!next) break;
            at = next;
        }
    }
    // How near the weapon comes to the eye, metres, and at `where` which way it would have to go.
public:
    std::vector<V> shape;
    float before_eye(const Frame& g, V* where = nullptr) const {
        float near_ = 9, all = 0;
        V away{};
        for (const V& s : shape) {
            const V p = g.at(s);
            if (p.z < -.12f) continue;
            const float l = length(p), w = std::pow(std::max(0.f, kClear + .15f - l), 4.f);
            near_ = std::min(near_, l);
            away = away + unit(p, {0, -1, 0}) * w; all += w;
        }
        if (where) *where = all > 0 ? unit(away, {0, -1, 0}) : V{};
        return near_;
    }
    static constexpr float kClear = .15f;                // no weapon comes nearer to the eye
private:
    // Two hands on one shaft: it leans and shifts until both wrists can hold it, no further from its key than they need. And its other end
    // stays out of the eye.
    void settle(const Model& m, const Arms& arm, const Track& t, float time, int s, Frame& grip, V home, float swing, float stiff) const {
        const int o = 1 - s;
        const bool second = m.arrow <= 0 && idle_value(t, kTwo, time, 0) > .5f;
        if (!second && before_eye(grip) > kClear + .02f) return;
        const Frame hold[2] = {m.hold[0].inverse(), m.hold[1].inverse()};
        const float along = idle_value(t, kTwo, time, 1), asked = idle_value(t, kTwo, time, 2) * .0174532925f, other = idle_value(t, kElbow, time, o) * .0174532925f;
        const Frame start = grip;
        const auto cost = [&](const Frame& g) {
            const Arm a = arm.solve(s, g * hold[s], home, swing);
            const auto on = [&](float turned) { return g * frame(about({0, 1, 0}, turned), {0, along, 0}); };
            const Arm b = second ? arm.solve(o, on(arm.round_shaft(o, on, g.y, asked, shoulder(o), other)) * hold[o], shoulder(o), other) : Arm{};
            const float e = std::max(0.f, a.share / stiff - .8f), f = std::max(0.f, b.share / stiff - 1.1f), eye = std::max(0.f, kClear + .02f - before_eye(g)) / .06f, q = std::max(0.f, std::fabs(a.roll) / 1.4f - .8f), p = std::max(0.f, std::fabs(b.roll) / 1.4f - .9f);
            const float lean = length(spin(rotation(g) * conj(rotation(start)))), away = length(g.o - start.o) / .10f;
            return 3 * (e * e + f * f) + 2 * (p * p + q * q) + eye * eye + .10f * lean * lean + .3f * away * away;
        };
        float best = cost(grip);
        for (float step = .20f; step > .02f; step *= .6f) for (int round = 0; round < 3; ++round) for (int k = 0; k < 12; ++k) {
            const float by = k & 1 ? -step : step;
            const V axis = k / 2 % 3 == 0 ? grip.x : k / 2 % 3 == 1 ? grip.y : grip.z;
            Frame to = grip;
            if (k < 6) to = frame(about(axis, by) * rotation(grip), grip.o); else to.o = grip.o + V{k / 2 == 3 ? by * .2f : 0, k / 2 == 4 ? by * .2f : 0, k / 2 == 5 ? by * .2f : 0};
            if (const float c = cost(to); c < best - 1e-5f) { best = c; grip = to; }
        }
    }
    // Every key may turn about its shaft; which way each of them turns is chosen for the whole track at once, so that wrists stay straight, the
    // edge leads where it was meant to, and the hand does not spin between two keys. What is left, the shaft gives.
    void ease_track(const Model& m, int track, int s, bool weapon, bool even, Pinned& pin) {
        Track& t = tracks[size_t(track)];
        auto& keys = t.keys[size_t(s ? kGripL : kGripR)];
        if (keys.empty()) return;
        constexpr int kWays = 24;
        constexpr float kLead = 4.f, kLean = .3f;
        const Arms arm = arms(m);
        const V home = shoulder(s);
        const Frame hold = m.hold[s].inverse();
        const float stiff = std::clamp(number("wrist", size_t(s), 1), .15f, 1.f) * (t.loop ? .66f : .78f);
        const size_t n = keys.size();
        std::vector<std::array<float, kWays>> cost(n);
        std::vector<std::array<int, kWays>> from(n);
        std::vector<char> stance(n, 0);
        const auto asked = [&](size_t k) { return Q{keys[k].v[3], keys[k].v[4], keys[k].v[5], keys[k].v[6]}; };
        const auto way = [&](size_t k, float by) { return asked(k) * about({0, 1, 0}, by); };
        const auto place = [&](size_t k) { return V{keys[k].v[0], keys[k].v[1], keys[k].v[2]}; };
        const auto angle = [](int j) { return float(j <= kWays / 2 ? j : j - kWays) * (Arms::kTurn / kWays); };
        const auto swing = [&](size_t k) { return value(t, kElbow, keys[k].t, s) * .0174532925f; };
        // Where the head of a blade is going: when it is fast across its shaft, the edge leads there. Not for clubs and staffs.
        std::vector<V> lead(n);
        if (weapon && !t.loop && cuts(m)) for (size_t k = 1; k < n; ++k) {
            const auto head = [&](size_t i) { return place(i) + turn(asked(i), {0, m.high.y * .75f, 0}); };
            const size_t b = keys[k].ease == '!' || k + 1 == n ? k : k + 1;
            const V up = turn(asked(k), {0, 1, 0}), v = (head(b) - head(k - 1)) * (1 / std::max(keys[b].t - keys[k - 1].t, .03f)), over = v - up * dot(v, up);
            lead[k] = unit(v) * smooth((length(over) - 2.5f) / 3.f);
        }
        // Turned about the shaft like this, what does the wrist make of it: in a blow the blade trails the hand, so that its edge can come round.
        const auto held_so = [&](size_t k, float by) {
            Frame g = frame(way(k, by), place(k));
            if (weapon && !t.loop) arm.ease(s, g, home, swing(k), length(lead[k]) > .1f ? .92f : stiff, 1, true);
            return g;
        };
        const auto effort = [&](size_t k, float by) {
            const Frame g = held_so(k, by);
            const Arm a = arm.solve(s, g * hold, home, swing(k));
            const float e = std::max(0.f, a.share / (length(lead[k]) > .1f ? 1.f : stiff) - .6f), q = std::max(0.f, std::fabs(a.roll) / 1.4f - .7f), off = std::fabs(by);
            const float edge = weapon ? even && off > Arms::kTurn / 4 ? Arms::kTurn / 2 - off + .5f : off : off * 3;       // an open hand is seen from every side
            const float lean = length(between(turn(asked(k), {0, 1, 0}), g.y));
            float flat = kLean * lean * lean;
            if (length(lead[k]) > 0) {
                const V over = lead[k] - g.y * dot(lead[k], g.y);
                const float c = dot(g.z, unit(over));
                flat += kLead * length(over) * (1 - (even ? std::fabs(c) : c));
            }
            return 3 * std::min(e * e, 4.f) + 2 * q * q + (1 - a.sure) + .05f * edge * edge + flat;
        };
        std::vector<float> chosen(n, 0.f);
        std::vector<std::array<Q, kWays>> ways(n);
        for (size_t k = 0; k < n; ++k) for (int j = 0; j < kWays; ++j) ways[k][size_t(j)] = rotation(held_so(k, angle(j)));
        for (size_t k = 0; k < n; ++k) {
            stance[k] = pin.set && length(place(k) - pin.o) < .025f && length(spin(asked(k) * conj(pin.asked))) < .08f;
            for (int j = 0; j < kWays; ++j) {
                float before = 0;
                if (k) {
                    before = 1e9f;
                    const float dt = std::max(keys[k].t - keys[k - 1].t, .02f);
                    for (int i = 0; i < kWays; ++i) {
                        const float a = length(spin(ways[k][size_t(j)] * conj(ways[k - 1][size_t(i)]))) / dt / 14;
                        if (const float c = cost[k - 1][size_t(i)] + .06f * a * a; c < before) { before = c; from[k][size_t(j)] = i; }
                    }
                }
                cost[k][size_t(j)] = before + (stance[k] ? 40 * std::pow(std::remainder(angle(j) - pin.round, Arms::kTurn), 2.f) : effort(k, angle(j)));
            }
        }
        int best = 0;
        for (int j = 1; j < kWays; ++j) if (cost[n - 1][size_t(j)] < cost[n - 1][size_t(best)]) best = j;
        for (size_t k = n; k-- > 0;) { chosen[k] = angle(best); if (k) best = from[k][size_t(best)]; }
        for (size_t k = 0; k < n; ++k) {
            float by = chosen[k];
            if (stance[k]) by = pin.round;
            else for (float step = .13f; step > .01f; step *= .5f)                      // between the ways that were tried
                for (float to : {by - step, by + step}) if (effort(k, to) < effort(k, by)) by = to;
            const Q was = asked(k), now = way(k, by);
            if (!pin.set && k == 0 && track == find("idle")) pin = {true, place(k), was, by};
            Frame grip = frame(now, place(k));
            if (!stance[k] && weapon && !t.loop) grip = held_so(k, by); else arm.ease(s, grip, home, swing(k), stiff, 1);
            if (weapon) settle(m, arm, t, keys[k].t, s, grip, home, swing(k), stiff);
            // What the wrist cannot give the shaft in a blow, shoulders and back do, as far as they go: he leans into it.
            if (weapon && !t.loop) {
                V lean = stance[k] ? V{} : between(grip.y, turn(was, {0, 1, 0}));
                const float l = length(lean), most = std::clamp(number("follow", 0, 5), 0.f, 45.f) * .0174532925f;
                lean = lean * (l > 1e-4f ? most * std::tanh(.5f * l / std::max(most, 1e-4f)) / l : 0.f);
                t.keys[kAlong].push_back({keys[k].t, ' ', {lean.x, lean.y, lean.z}});
            }
            Q q = rotation(grip);
            if (std::fabs(by) > .3f || length(cross(grip.y, turn(was, {0, 1, 0}))) > .25f)
                eased.push_back({track, keys[k].t, s, by * 57.29578f, length(between(turn(was, {0, 1, 0}), grip.y)) * 57.29578f, grip.z, grip.y});
            if (k) { const auto& b = keys[k - 1].v; if (b[3] * q.w + b[4] * q.x + b[5] * q.y + b[6] * q.z < 0) q = {-q.w, -q.x, -q.y, -q.z}; }
            keys[k].v[0] = grip.o.x; keys[k].v[1] = grip.o.y; keys[k].v[2] = grip.o.z;
            keys[k].v[3] = q.w; keys[k].v[4] = q.x; keys[k].v[5] = q.y; keys[k].v[6] = q.z;
        }
    }
};

// ---- a player's hands
struct Input {
    std::string clip;                                // of the arcade
    uint32_t play = 0;                               // changes with every start of a clip
    float clip_end = 0;                              // on `clock`
    float clock = 0;                                 // seconds of the game
    float yaw = 0, pitch = 0;                        // where the eye looks, radians
    V feet{};                                        // metres
    float health = 0;
    bool reduced_motion = false;
    bool weapon = true;                              // false if a pickup replaces the right-hand weapon
    uint32_t blow = 0;                               // changes whenever a blow of this hand meets something; may stay 0
    float blow_strength = .6f;                       // 0..1
};
struct Output {
    std::array<Frame, kNodes> node{};                // rest pose to eye space, metres
    std::array<bool, kGroups> show{};
    V tip{}, palm{}, fuse{};
    Frame main;                                      // the weapon's own frame in eye space
    Frame hand[2];
    float strain[2]{}, flex[2]{}, side[2]{}, roll[2]{};  // of the wrists: 1 is as far as they go; radians to the palm, to the little finger, along the forearm
    float yield[2]{};                                // how far a hand had to turn away from its keys, radians
    float lit = 1;                                   // the fuse: 0 dark, 1 burns, 2 about to go off
    V kick{}, lean{};                                // what the eye should do: pitch, yaw, roll in radians; x, y, z in metres
    float stride = 0;                                // where in the two steps he is: 0 the right foot lands, .5 the left one
};

class Animator {
public:
    static constexpr int kValues = [] { int n = 0; for (int w : kWidth) n += w; return n; }();
    using Values = std::array<float, kValues>;
    void reset() { *this = Animator{}; }
    float track_time() const { return time_; }
    int track() const { return playing_; }
    float two() const { return last_[size_t(kAt[kTwo])]; }              // share of the other hand on the shaft, for the checks
    float drawn() const { return last_[size_t(kAt[kDraw]) + 1]; }

    void step(const Model& model, const Moves& moves, const Input& in, Output& out) {
        float dt = started_ ? in.clock - clock_ : 0;
        const bool cut = !started_ || dt < -1e-4f || dt > .5f;
        if (cut || dt < 0) dt = 0;
        const float before = clock_;
        const int idle = moves.find("idle");
        const float calm = in.reduced_motion ? .25f : 1.f, weight = std::clamp(moves.number("weight", 0, 1), .4f, 2.5f);
        if (cut) forget();
        clock_ = in.clock;
        left_ = model.cls % 8 == 7;
        // ---- contact: the hand stops in what it met for a moment and makes the time up again
        if (!cut && in.blow != blow_) stop_ = .055f * std::clamp(in.blow_strength, 0.f, 1.f);
        const float hold = std::min(dt, stop_);
        stop_ -= hold; late_ += hold;
        late_ = std::max(0.f, late_ - (dt - hold) * .35f);
        const float now = in.clock - late_;
        // ---- which move, and where in it
        bool fresh = false;                              // another track, or another stretch: the hands go on from where and how they were moving
        float ease = 0, quick = 0;                       // seconds; how much of a blow it is
        if (cut || in.play != play_ || in.clip != clip_) {
            play_ = in.play; clip_ = in.clip;
            const auto f = moves.clips.find(in.clip);
            Clip c;
            c.track = idle; c.own = true; c.blend = .22f;
            if (f != moves.clips.end()) c = f->second;
            const bool same = track_ == c.track && c.own && !linger_;   // a loop that goes on
            begin_ = !cut && dt < .06f ? before : in.clock;             // it began between two pictures
            step_ = c.step;
            const auto stands = [&](const Clip& k) { return k.own && (k.track == idle || moves.tracks[size_t(k.track)].stride); };
            // The arcade gives a recovery a few pictures only. When nothing but standing or walking follows, the hands end theirs in peace.
            if (!cut && tail_ && time_ < stretch_.to - .03f && stands(c)) { linger_ = true; after_ = c; }
            else {
                const bool through = !tail_ && !stretch_.own && !c.own && track_ == c.track && std::fabs(stretch_.to - c.from) < .02f;      // straight on in the same move
                if (!same) go_to(moves, c, idle, fresh, ease, quick);
                if (through) fresh = false;
                tail_ = c.back;
                const float all = in.clip_end - begin_;
                aim_ = std::min(all > .02f ? (c.to - c.from) / all : 9.f, 1.35f);
                if (!through || !tail_) rate_ = aim_;
                if (tail_) time_ = c.from;
                stretch_ = c;
            }
        }
        if (linger_ && time_ > stretch_.to - (moves.tracks[size_t(after_.track)].stride ? .10f : .02f)) {
            go_to(moves, after_, idle, fresh, ease, quick);
            stretch_ = after_; tail_ = linger_ = false;
        }
        walk(moves, in, dt, cut, now);
        own_ += dt; rest_ += dt;
        if (track_ == idle && stretch_.own) fresh |= fidget(moves, dt, ease);
        playing_ = fidget_ >= 0 ? fidget_ : track_;
        const Track& t = moves.tracks[size_t(playing_)];
        const Track& rest = moves.tracks[size_t(idle)];
        const float all = in.clip_end - begin_;
        float rate = 1;                                  // seconds of the track in one of the game
        if (t.stride) { time_ = stride_ * t.length; rate = pace_ * t.length; }
        else if (fidget_ >= 0) time_ = std::min(own_, t.length);
        else if (stretch_.own) time_ = playing_ == idle ? std::fmod(rest_, t.length) : t.loop ? std::fmod(own_, t.length) : std::min(own_, t.length);
        else if (tail_) {                                // out of the blow at the blow's speed, then at its own
            const float on = dt - hold, more = std::exp(-16 * on);
            time_ = std::min(time_ + aim_ * on + (rate_ - aim_) * (1 - more) / 16, stretch_.to);
            rate_ = aim_ + (rate_ - aim_) * more;
            rate = time_ < stretch_.to && stop_ <= 0 ? rate_ : 0.f;
        } else {
            const float u = all > 1e-3f ? std::clamp((now - begin_) / all, 0.f, 1.f) : 1.f;
            time_ = stretch_.from + (stretch_.to - stretch_.from) * u;
            rate_ = all > 1e-3f ? (stretch_.to - stretch_.from) / all : 0.f;
            rate = u < 1 && stop_ <= 0 ? rate_ : 0.f;
        }
        // ---- the pose of the keys
        const auto target = [&](float ahead) {
            const auto of = [&](const Track& k) {
                float at = time_ + ahead * rate;
                at = k.loop ? turns(at, k.length) : std::clamp(at, stretch_.own || fidget_ >= 0 ? 0.f : stretch_.from, stretch_.own || fidget_ >= 0 ? k.length : stretch_.to);
                return sample(k, at, rest, turns(rest_ + ahead, rest.length));
            };
            Values v = of(t);
            if (t.stride) {                              // against a wall the hands come to rest; to the sides and back they go their own way
                const auto side = [&](const char* name, float share) { if (share > .01f) if (const int k = moves.find(name); k >= 0) { const Track& o = moves.tracks[size_t(k)]; v = blend(v, sample(o, turns(stride_ + ahead * pace_, 1) * o.length, rest, turns(rest_ + ahead, rest.length)), share); } };
                const V g = drift_.x;
                const float speed = std::hypot(g.x, g.z), way = std::max(speed, .6f);
                side("backward", smooth(-g.z / way));
                side(g.x > 0 ? "strafer" : "strafel", smooth((std::fabs(g.x) / way - .35f) * 1.6f));
                const float going = smooth(speed / 1.1f);
                if (going < 1) v = blend(sample(rest, turns(rest_ + ahead, rest.length), rest, 0), v, going);
            }
            return v;
        };
        Values v = target(0);
        // The new move began when the last picture was made: from there it is compared with where the hands were and how fast they went.
        if (fresh && !cut) leave(moves, target(-dt), target(1 / 120.f - dt), ease, quick, stretch_.own ? 1.f : all, weight, stretch_.own && !t.stride);
        if (cut) length_ = 0;
        arrive(moves, v, dt);
        remember(v, dt);
        // ---- what the body adds
        Body b = live(moves, v, in, dt, cut, weight, calm, quick);
        pose(model, moves, v, b, in, dt, out);
        started_ = true;
        out.stride = stride_;
    }

private:
    static constexpr std::array<int, kChannels> kAt = [] { std::array<int, kChannels> a{}; for (int k = 1; k < kChannels; ++k) a[size_t(k)] = a[size_t(k) - 1] + kWidth[k - 1]; return a; }();
    static constexpr float kDeg = .0174532925f, kTurn = 6.2831853f;

    // A weight on a spring, stepped so finely that the rate of the pictures does not matter.
    struct Spring {
        V x{}, v{};
        void go(V to, float h, float speed, float damping) {
            v = v + ((to - x) * (speed * speed) - v * (2 * damping * speed)) * h;
            x = x + v * h;
        }
        void limit(float most) { if (const float l = length(x); l > most) { x = x * (most / l); if (const float out = dot(v, x); out > 0) v = v - x * (out / dot(x, x) * .6f); } }
    };
    void follow(Spring& s, V to, float dt, float speed = 55) const {       // quickly, without overshoot, and with no jump in speed
        if (!started_) { s.x = to; s.v = {}; return; }
        const int n = std::max(1, int(std::ceil(dt * 240 - 1e-3f)));
        for (int k = 0; k < n && dt > 0; ++k) s.go(to, dt / float(n), speed, 1);
    }
    static float turns(float x, float all) { x = std::fmod(x, all); return x < 0 ? x + all : x; }
    static Q quat(const float* p) { return {p[0], p[1], p[2], p[3]}; }
    static void put(float* p, Q q) { p[0] = q.w; p[1] = q.x; p[2] = q.y; p[3] = q.z; }
    static V vec(const float* p) { return {p[0], p[1], p[2]}; }
    static void put(float* p, V v) { p[0] = v.x; p[1] = v.y; p[2] = v.z; }
    static float hum(float t, int k) {                   // -1..1, smooth, never the same; `k` tells the voices apart
        const float a = float(k) * 1.618f;
        return .5f * std::sin(t * 1.00f + a * 2.1f) + .31f * std::sin(t * 1.73f + a * 4.7f) + .19f * std::sin(t * 2.91f + a * 1.3f);
    }
    float chance() { dice_ ^= dice_ << 13; dice_ ^= dice_ >> 17; dice_ ^= dice_ << 5; return float(dice_ >> 8) / 16777216.f; }
    void vary() { varied_ = {chance() * 2 - 1, chance() * 2 - 1, chance() * 2 - 1}; }

    void go_to(const Moves& moves, const Clip& c, int idle, bool& fresh, float& ease, float& quick) {
        fresh = true; ease = c.blend; quick = c.own ? 0.f : 1.f;
        if (c.track == idle && track_ >= 0 && !moves.tracks[size_t(track_)].keys[left_ ? kGripL : kGripR].empty()) rest_ = 0;
        track_ = c.track; own_ = 0; fidget_ = -1; wait_ = 0; linger_ = false;
        vary();
    }
    void forget() {
        const uint32_t dice = dice_;
        reset();
        dice_ = dice ? dice : 2463534242u;
    }

    static void curve(const std::vector<Key>& keys, float t, float length, bool loop, int channel, float* out) {
        const int n = int(keys.size()), width = kWidth[channel];
        int b = 0;
        while (b < n && keys[size_t(b)].t <= t) ++b;
        int a = b - 1;
        const auto at = [&](int k, float& when) -> const Key& {
            const int r = ((k % n) + n) % n;
            when = keys[size_t(r)].t + float((k - r) / n) * length;
            return keys[size_t(r)];
        };
        if (n == 1 || channel == kShow || (!loop && (a < 0 || b >= n))) {              // shown or not: that changes at its key, not half-way to it
            if (loop && a < 0) a = n - 1;
            std::copy_n(keys[size_t(std::clamp(a, 0, n - 1))].v.data(), width, out);
            return;
        }
        float ta, tb, tp, tn;
        const Key &ka = at(a, ta), &kb = at(b, tb);
        const bool first = !loop && a == 0, last = !loop && b == n - 1;
        const Key &kp = at(first ? a : a - 1, tp), &kn = at(last ? b : b + 1, tn);
        // Around the seam of a loop a turn may come back with the other sign.
        float sb = 1, sp = 1, sn = 1;
        if (has_turn(channel)) {
            const auto sign = [&](const Key& o) { float d = 0; for (size_t q = 3; q < 7; ++q) d += ka.v[q] * o.v[q]; return d < 0 ? -1.f : 1.f; };
            sb = sign(kb); sp = sign(kp); sn = sign(kn);
        }
        const float h = std::max(tb - ta, 1e-4f), u = (t - ta) / h, u2 = u * u, u3 = u2 * u;
        const float h00 = 2 * u3 - 3 * u2 + 1, h10 = u3 - 2 * u2 + u, h01 = -2 * u3 + 3 * u2, h11 = u3 - u2;
        for (int k = 0; k < width; ++k) {
            const size_t q = size_t(k);
            const bool turn = has_turn(channel) && k >= 3 && k < 7;
            const float va = ka.v[q], vb = kb.v[q] * (turn ? sb : 1), vp = kp.v[q] * (turn ? sp : 1), vn = kn.v[q] * (turn ? sn : 1);
            const float line = (vb - va) / h;
            // "~" goes through with the speed of both sides, so that it is the same before and after
            const float in_ = first ? line : (va - vp) / std::max(ta - tp, 1e-4f), on = last ? line : (vn - vb) / std::max(tn - tb, 1e-4f);
            float ma = first || ka.ease == '=' || ka.ease == '!' ? (first && ka.ease == '~' ? line : 0) : ka.ease == '~' ? (line + in_) / 2 : (vb - vp) / std::max(tb - tp, 1e-4f);
            float mb = last || kb.ease == '=' ? (last && kb.ease == '~' ? line : 0) : kb.ease == '~' ? (line + on) / 2 : kb.ease == '!' ? line * 1.6f : (vn - va) / std::max(tn - ta, 1e-4f);
            if (last && kb.ease == '!') mb = line * 1.6f;
            // no swing past a key that turns back
            const float most = 3 * std::fabs(line);
            ma = std::clamp(ma, -most, most); mb = std::clamp(mb, -most, most);
            out[k] = h00 * va + h10 * h * ma + h01 * vb + h11 * h * mb;
        }
    }
    static Values sample(const Track& t, float time, const Track& idle, float idle_time) {
        Values v{};
        for (int c = 0; c < kChannels; ++c) {
            float* out = &v[size_t(kAt[size_t(c)])];
            const auto& own = t.keys[size_t(c)];
            const auto& other = idle.keys[size_t(c)];
            if (!own.empty()) curve(own, time, t.length, t.loop, c, out);
            else if (!other.empty()) curve(other, idle_time, idle.length, idle.loop, c, out);
            else if (c == kShow) out[0] = out[1] = 1;
            else if (c == kLit) out[0] = 1;
            else if (c == kNocked) out[0] = -1;
            if (has_turn(c)) unit_at(out + 3);
        }
        return v;
    }
    static void unit_at(float* q) { put(q, unit(quat(q))); }
    static Values blend(const Values& a, const Values& b, float t) {
        Values v;
        for (size_t k = 0; k < v.size(); ++k) v[k] = a[k] + (b[k] - a[k]) * t;
        for (int c = 0; c < kChannels; ++c) if (has_turn(c)) {
            const size_t k = size_t(kAt[size_t(c)]) + 3;
            put(&v[k], slerp(quat(&a[k]), quat(&b[k]), t));
        }
        for (size_t k = size_t(kAt[kShow]); k < size_t(kAt[kShow]) + 3; ++k) v[k] = b[k];
        return v;
    }

    // ---- ground covered, the steps, how he moves against the way he looks
    void walk(const Moves& moves, const Input& in, float dt, bool cut, float now) {
        const V way = in.feet - feet_;
        const float travel = std::hypot(way.x, way.z);
        jumped_ = cut || travel > 8 * dt + .3f || std::fabs(way.y) > 14 * dt + .4f;                       // a transporter is no step
        const V was = go_;
        if (dt > 1e-5f && !jumped_) {
            const float s = std::sin(in.yaw), c = std::cos(in.yaw);
            V v{(way.x * c - way.z * s) / dt, way.y / dt, (way.x * s + way.z * c) / dt};                  // right, up, ahead
            if (const float l = std::hypot(v.x, v.z); l > 6) { v.x *= 6 / l; v.z *= 6 / l; }
            v.y = std::clamp(v.y, -11.f, 11.f);
            const float k = 1 - std::exp(-dt * 13);
            go_ = go_ + (v - go_) * k;
        } else if (jumped_) go_ = {};
        push_ = jumped_ ? V{} : go_ - was;                                                                // change of speed in this picture
        if (jumped_) drift_ = {};
        else follow(drift_, go_, dt, 20);                                                                 // the arms take up the step, they do not jump into it
        if (dt > 0 || cut) feet_ = in.feet;
        // The hands keep step with the arcade's feet: a clip says which foot lands when it starts. Ground covered sets the pace for the rest.
        const float speed = std::hypot(go_.x, go_.z), all = in.clip_end - begin_;
        const float cycle = std::max(moves.number("run", 0, 2.4f), .3f);
        pace_ = speed / cycle;
        if (dt > 0 && speed > .25f) {
            if (step_ >= 0 && all > .08f && all < 1.2f) {
                const float steps = .5f / all;                                                            // one step in a clip
                pace_ = std::min(steps, speed / .9f);
                const float want = step_ + std::clamp((now - begin_) / all, 0.f, 1.f) * .5f;
                float off = want - stride_; off -= std::round(off);
                stride_ += off * (1 - std::exp(-dt * 5)) * std::min(1.f, speed / 2);
            }
            stride_ += pace_ * dt;
            stride_ -= std::floor(stride_);
        }
    }
    // A rare little move out of the stance, once in a while: any track whose name begins with "fidget".
    bool fidget(const Moves& moves, float dt, float& ease) {
        if (fidget_ >= 0) {
            if (own_ < moves.tracks[size_t(fidget_)].length) return false;
            fidget_ = -1; rest_ = 0; wait_ = 0; ease = .30f;
            return true;
        }
        if (std::hypot(go_.x, go_.z) > .3f) { wait_ = 0; return false; }
        if (wait_ <= 0) next_ = moves.number("fidget", 0, 7) + chance() * std::max(0.f, moves.number("fidget", 1, 16) - moves.number("fidget", 0, 7));
        wait_ += dt;
        if (wait_ < next_) return false;
        std::vector<int> all;
        for (size_t k = 0; k < moves.tracks.size(); ++k) if (!moves.tracks[k].name.compare(0, 6, "fidget") && (int(k) != told_ || all.empty())) all.push_back(int(k));
        if (all.size() > 1) std::erase(all, told_);
        wait_ = 0;
        if (all.empty()) return false;
        fidget_ = told_ = all[std::min(size_t(chance() * float(all.size())), all.size() - 1)];
        own_ = 0; ease = .30f;
        return true;
    }

    // ---- from one move to another. The new one plays from its start; what is left of the old one, its place and its speed, dies away on top
    // of it. So nothing jumps, neither in place nor in speed, and an interrupted blow swings out. Hands travel about their shoulders.
    struct Trail { V swing{}, speed{}, turn{}, spin{}; float away = 0; };
    static V shoulder_of(const Moves& moves, int s) { return moves.shoulder(s); }
    void leave(const Moves& moves, const Values& to, const Values& soon, float ease, float quick, float all, float weight, bool home) {
        constexpr float kSoon = 120.f;
        float need = 0;
        for (size_t k = 0; k < to.size(); ++k) { off_[k] = last_[k] - to[k]; off_speed_[k] = speed_[k] - (soon[k] - to[k]) * kSoon; }
        // What it takes to get there without a jerk: a hand at rest goes slowly, one in a fight fast.
        const float fast = quick > 0 ? 6.5f : home ? 2.6f / std::sqrt(weight) : 4.f, wild = quick > 0 ? 26.f : home ? 10.f / std::sqrt(weight) : 14.f;
        for (int c = 0; c < kChannels; ++c) if (has_turn(c)) {
            const size_t k = size_t(kAt[size_t(c)]);
            Trail& r = trail_[c <= kGripL ? c : c - kFree + 2];
            r = {};
            if (c > kGripL && (to[k + 9] < .01f || last_[k + 9] < .01f)) continue;                       // one of both has no place: it stays where the other is
            const V a = vec(&last_[k]), b = vec(&to[k]);
            const Q qa = quat(&last_[k + 3]), qb = quat(&to[k + 3]);
            const V centre = c <= kGripL ? shoulder_of(moves, c) : V{0, -.3f, 0};
            const V da = a - centre, db = b - centre;
            r.swing = between(unit(db), unit(da));
            r.away = length(da) - length(db);
            r.turn = spin(qa * conj(qb));
            r.speed = vec(&speed_[k]) - turn(turned(r.swing), (vec(&soon[k]) - b) * kSoon);
            r.spin = vec(&speed_[k + 3]) - turn(turned(r.turn), spin(quat(&soon[k + 3]) * conj(qb)) * kSoon);
            if (c <= kGripL) need = std::max({need, 1.875f * length(a - b) / fast, 1.875f * length(r.turn) / wild});
        }
        const float most = quick > 0 ? std::min(.20f, std::max(all, .05f)) : home ? .55f : .32f;
        length_ = std::max(ease, std::min(need, most));
        passed_ = 0;
    }
    void arrive(const Moves& moves, Values& v, float dt) {
        if (!(length_ > 0)) return;
        passed_ += dt;
        const float u = passed_ / length_;
        if (u >= 1) { length_ = 0; return; }
        const float left = 1 + u * u * u * (-10 + u * (15 - 6 * u));
        // An old speed carries on for no more than `most`.
        const auto carry = [&](float speed, float most) {
            const float over = std::min(length_, most / std::max(.19f * speed, 1e-4f)), s = passed_ / over;
            return s >= 1 ? 0.f : passed_ * (1 + s * s * (-6 + s * (8 - 3 * s)));
        };
        for (int c = 0; c < kChannels; ++c) {
            const size_t k = size_t(kAt[size_t(c)]);
            if (c == kShow || c == kNocked) continue;
            if (has_turn(c)) {
                const Trail& r = trail_[c <= kGripL ? c : c - kFree + 2];
                const V centre = c <= kGripL ? shoulder_of(moves, c) : V{0, -.3f, 0};
                const V d = vec(&v[k]) - centre;
                const float l = length(d);
                const V p = centre + turn(turned(r.swing * left), unit(d) * (l + r.away * left)) + r.speed * carry(length(r.speed), .16f);
                const Q q = unit(turned(r.turn * left + r.spin * carry(length(r.spin), .38f)) * quat(&v[k + 3]));
                put(&v[k], p); put(&v[k + 3], q);
                if (c > kGripL) v[k + 9] += off_[k + 9] * left;
                continue;
            }
            const bool lively = c == kRig || c == kAddR || c == kAddL || c == kEye;
            for (size_t q = k; q < k + size_t(kWidth[c]); ++q) {
                v[q] += off_[q] * left;
                if (lively) v[q] += off_speed_[q] * carry(std::fabs(off_speed_[q]), (q - k) % 6 < 3 == (c == kRig || c == kEye) ? 3.f : .03f);
            }
        }
    }
    void remember(const Values& v, float dt) {
        if (dt > 1e-5f) for (int c = 0; c < kChannels; ++c) {
            const size_t k = size_t(kAt[size_t(c)]), n = size_t(kWidth[c]);
            for (size_t q = k; q < k + n; ++q) speed_[q] = (v[q] - last_[q]) / dt;
            if (has_turn(c)) put(&speed_[k + 3], spin(quat(&v[k + 3]) * conj(quat(&last_[k + 3]))) * (1 / dt));
        }
        last_ = v;
    }

    // ---- what the body adds to the keys: breath, steps, the weight of arms and weapon when the eye turns and the feet start, stop and land,
    // blows given and taken, the small life of a hand at rest
    struct Body {
        Q all{};                                         // about the chest
        V push{};
        V hand[2]{};                                     // each hand by itself: place
        Q wrist[2]{};                                    // and turn about its grip
        std::array<float, 10> finger{};                  // radians on the bends of each
        V down{0, -1, 0};                                // where things hang to, for this eye
    };
    static constexpr V kChest{0, -.22f, .05f};           // the chest, not the eye, carries the arms
    Body live(const Moves& moves, const Values& v, const Input& in, float dt, bool cut, float weight, float calm, float quick) {
        const auto set = [&](const char* name, float other) { return moves.number(name, 0, other); };
        const bool blow = !cut && in.blow != blow_;
        const float speed = std::hypot(go_.x, go_.z), going = std::clamp(speed / 3.6f, 0.f, 1.2f);
        const bool strides = moves.tracks[size_t(playing_)].stride, fights = !stretch_.own;
        const float lag = set("lag", 1) * calm, loose = set("loose", 1) * calm, light = 1 / std::sqrt(weight);
        // ---- effort: blows, runs and pain quicken the breath, rest calms it; so does little health
        const float worn = in.health > 0 ? 1 - smooth((in.health - 60) / 140) : 0;
        const bool strikes = fights && (!clip_.compare(0, 3, "ATT") || !clip_.compare(0, 5, "THROW") || !clip_.compare(0, 5, "SSHOT") || !clip_.compare(0, 5, "COMBO"));
        heat_ += ((fights ? 1.f : 0.f) - heat_) * (1 - std::exp(-dt * 9));
        effort_ += dt * (strikes ? .30f * (1 - effort_) : speed > 3.5f ? .07f * (.6f - effort_) : -.09f * effort_);
        const float hurry = std::clamp(std::max(effort_, .85f * worn), 0.f, 1.f);
        breath_ += dt * (1.55f + 2.7f * hurry);
        if (breath_ > 1000 * kTurn) breath_ -= 1000 * kTurn;
        const float air = (std::sin(breath_) + .2f * std::sin(2 * breath_ + .7f)) * set("breath", 1) * calm * (1 + 1.1f * hurry) * (1 - .55f * std::min(going, 1.f)) * (fights ? .4f : 1.f);
        // ---- steps: down where the foot takes the weight, up over the standing leg, and to that leg's side: a lying eight in every two steps
        const float phase = stride_ * kTurn, sway = set("sway", 1) * calm * going * (strides ? .62f : 1.f);
        const float dip = std::cos(2 * phase - .27f * kTurn);      // 1 a quarter into the step
        const float fall = dip + .22f * (dip * dip - .5f);         // short at the bottom, long at the top
        const V step{std::sin(phase) * .0105f * sway, -fall * .0095f * sway, std::cos(2 * phase) * .003f * sway};
        const V rock{-fall * .0085f * sway, std::sin(phase) * .007f * sway, -std::sin(phase + .35f) * .0135f * sway};        // pitch, yaw, roll
        // ---- the springs
        const float share = std::max(v[size_t(kAt[kTwo])], v[size_t(kAt[kDraw]) + 1]), firm = 1 - .62f * std::clamp(share, 0.f, 1.f);
        const int lead = left_, other = 1 - lead;
        V tips[2];                                       // how fast the head of the weapon and the other hand go in the keys
        for (int s = 0; s < 2; ++s) {
            const float* g = &v[size_t(kAt[size_t(s)])];
            tips[s] = vec(g) + turn(quat(g + 3), {0, s == lead ? .32f : .12f, 0});
        }
        if (cut) {
            lag_ = push_spring_ = kick_ = steps_ = rocks_ = whip_[0] = whip_[1] = Spring{};
            tip_speed_[0] = tip_speed_[1] = {};
        } else if (dt > 1e-5f) {
            float dy = in.yaw - yaw_; dy -= std::round(dy / kTurn) * kTurn;
            const float still = jumped_ ? 0.f : 1.f;
            const float wy = std::clamp(dy / dt, -7.f, 7.f) * still, wp = std::clamp((in.pitch - pitch_) / dt, -5.f, 5.f) * still;
            const float hurt = in.health < health_ - .01f && health_ > 0 ? std::min(1.1f, .35f + (health_ - in.health) * .02f) : 0.f;
            const float side = chance() < .5f ? -1.f : 1.f;
            if (hurt > 0) {
                push_spring_.v = push_spring_.v + V{side * .25f, -.45f, -1.f} * hurt;
                kick_.v = kick_.v + V{.42f, side * .16f, side * .30f} * hurt;
                effort_ = std::min(1.f, effort_ + .15f * hurt);
            }
            if (blow) {
                const float s = std::clamp(in.blow_strength, 0.f, 1.f);
                push_spring_.v = push_spring_.v + V{0, .10f, -.55f} * s;
                kick_.v = kick_.v + V{-.16f, side * .05f, side * .07f} * s;
                whip_[lead].v = whip_[lead].v * -.5f;
            }
            if (push_.y > 0 && go_.y - push_.y < -2) kick_.v.x -= .045f * push_.y;                         // a landing
            const int n = std::max(1, int(std::ceil(dt * 240 - 1e-3f)));
            const float h = dt / float(n), part = 1 / float(n);
            // the arms about the chest: behind the eye when it turns, into the side step, back a little when he backs off
            const V turn_to{-held(.027f * std::sqrt(weight) * wp, .075f), -held(.030f * std::sqrt(weight) * wy, .095f),
                            -held(.0105f * std::sqrt(weight) * wy, .035f) - held(go_.x * .0060f, .030f)};
            const V move_to{-held(go_.x * .0012f, .006f), -held(go_.y * .0085f, .045f), go_.z < 0 ? held(go_.z * .0045f, .016f) : 0.f};
            const V shove{-push_.x * .105f, -push_.y * .050f, -push_.z * .085f};
            V beat[2];
            for (int s = 0; s < 2; ++s) {
                const V now = (tips[s] - tip_at_[s]) * (1 / dt), change = now - tip_speed_[s];
                const V along = turn(quat(&v[size_t(kAt[size_t(s)]) + 3]), {0, 1, 0});
                // the head of the weapon stays behind when hand or body change their speed, the more the heavier it is
                const float own = s == lead ? .085f * weight * firm : .05f;
                beat[s] = cross(change * own + V{push_.x, push_.y * .6f, push_.z} * (s == lead ? .24f * std::sqrt(weight) * firm : .12f), along);
                if (const float l = length(beat[s]), most = 130 * dt; l > most) beat[s] = beat[s] * (most / l);
                tip_speed_[s] = now;
            }
            for (int k = 0; k < n; ++k) {
                lag_.go(turn_to * lag, h, 10.5f * light, .60f);
                push_spring_.v = push_spring_.v + shove * (part * lag * std::sqrt(weight));
                push_spring_.go(move_to * lag, h, 11.5f * light, .58f);
                kick_.go({}, h, 17, .62f);
                steps_.go(step, h, 34 * light, .95f);
                rocks_.go(rock, h, 30 * light, .95f);
                for (int s = 0; s < 2; ++s) {
                    const float much = s == lead ? firm * weight : .6f;
                    whip_[s].v = whip_[s].v + beat[s] * (part * loose);
                    whip_[s].go(V{held(.034f * much * wp, .085f), -held(.040f * much * wy, .105f), 0} * loose, h, (s == lead ? 12.5f * light : 14.f), .46f);
                }
            }
            lag_.limit(.12f); push_spring_.limit(.065f); kick_.limit(.022f);
            whip_[lead].limit(.13f); whip_[other].limit(.09f);
            vary_ = mix(vary_, fights ? varied_ : V{}, 1 - std::exp(-dt * 11));
        }
        for (int s = 0; s < 2; ++s) tip_at_[s] = tips[s];
        if (dt > 0 || cut) { yaw_ = in.yaw; pitch_ = in.pitch; health_ = in.health; }
        blow_ = in.blow;
        // ---- all of it together
        const float differ = set("vary", 1) * calm;
        V tilt = lag_.x + rocks_.x;                      // pitch, yaw, roll
        V push = push_spring_.x + steps_.x;
        push.x += lag_.x.y * .10f; push.y += lag_.x.x * .06f;
        push.y += air * .0034f; push.z -= air * .0012f; tilt.x += air * .0048f;
        tilt.y += vary_.x * .020f * differ; tilt.z += vary_.y * .022f * differ; push.y += vary_.z * .006f * differ;
        Body b;
        const float* rig = &v[size_t(kAt[kRig])];
        b.all = about({0, 1, 0}, rig[1] * kDeg + tilt.y) * about({1, 0, 0}, -rig[0] * kDeg - tilt.x) * about({0, 0, 1}, rig[2] * kDeg + tilt.z);
        b.push = V{rig[3], rig[4], rig[5]} + push;
        const float* shake = &v[size_t(kAt[kShake])];
        const float trembling = shake[0] * (in.reduced_motion ? .4f : 1.f) + (fights ? 0.f : worn * .10f * calm), beat = in.clock * (shake[1] > 0 ? shake[1] : 1.f) * 24.f;
        for (int s = 0; s < 2; ++s) {
            const float* add = &v[size_t(kAt[size_t(kAddR + s)])];
            const V tremble{hum(beat, 10 * s + 1), hum(beat, 10 * s + 2), hum(beat, 10 * s + 3)}, twist{hum(beat, 10 * s + 4), hum(beat, 10 * s + 5), hum(beat, 10 * s + 6)};
            // neither hand hangs quite still
            const V drift{hum(in.clock * .9f, 40 + s), hum(in.clock * .8f, 50 + s), 0};
            b.hand[s] = V{add[0], add[1], add[2]} + tremble * (.0055f * trembling) + V{(s ? -1.f : 1.f) * air * .0011f, 0, 0} + drift * (.0016f * calm * (fights ? 0.f : 1.f));
            b.wrist[s] = turned(whip_[s].x + twist * (.022f * trembling) + drift * (.007f * calm * (fights ? 0.f : 1.f))) *
                         about({0, 1, 0}, add[4] * kDeg) * about({1, 0, 0}, -add[3] * kDeg) * about({0, 0, 1}, add[5] * kDeg);
            // fingers breathe on the grip, those of an open hand more
            const float* f = &v[size_t(kAt[size_t(kPoseR + s)])];
            float bent = 0; for (int i = 1; i < 5; ++i) bent += f[5 * i + 2] + f[5 * i + 3];
            const float open = 1 - smooth((bent / 4 - .7f) / 1.3f), much = set("fingers", 1) * calm * (.007f + .042f * open) * (fights ? .3f : 1.f);
            for (int i = 0; i < 5; ++i) b.finger[size_t(5 * s + i)] = much * (hum(in.clock * 1.35f - float(i) * .55f, 20 + s) + .5f * hum(in.clock * 2.6f, 30 + 5 * s + i));
        }
        b.down = {0, -std::cos(in.pitch), -std::sin(in.pitch)};
        (void)quick;
        return b;
    }

    // A turn, or the same one the other way round: whichever is nearer to the last.
    static V same_way(V way, V last) {
        const float l = length(way);
        return l > 1e-3f && length(way * (1 - Arms::kTurn / l) - last) < length(way - last) ? way * (1 - Arms::kTurn / l) : way;
    }
    void pose(const Model& m, const Moves& moves, const Values& v, const Body& body, const Input& in, float dt, Output& out) {
        const auto value = [&](int c) { return &v[size_t(kAt[size_t(c)])]; };
        const Q along = turned(vec(value(kAlong))), all = along * body.all;
        const auto leaning = [&](V p) { return kChest + turn(body.all, p - kChest) + body.push; };
        const V pivot = leaning(vec(value(m.cls % 8 == 7)));
        const auto carried = [&](V p) { return pivot + turn(along, leaning(p) - pivot); };
        Frame grip[2];
        for (int s = 0; s < 2; ++s) {
            const float* g = value(s);
            grip[s] = frame(body.wrist[s] * all * quat(g + 3), carried(vec(g)) + body.hand[s]);
        }
        const bool left = m.cls % 8 == 7;            // the Jester and the Hyena strike with the left hand and throw with the right
        const float *show = value(kShow), *draw = value(kDraw), *two = value(kTwo), *hold_ = value(kHold), *free = value(kFree), *item = value(kItem);
        const bool wants = left || in.weapon;
        // the string and the hand on it
        const bool bow = m.arrow > 0;
        const V nock = bow ? m.string + V{0, 0, -draw[0]} : V{};
        const auto join = [&](Frame& hand, const Frame& to, float share) {
            if (share <= 0) return;
            hand = frame(slerp(rotation(hand), rotation(to), smooth(share)), mix(hand.o, to.o, smooth(share)));
        };
        const Arms arms = moves.arms(m);
        const float swing[2] = {v[size_t(kAt[kElbow])] * kDeg, v[size_t(kAt[kElbow] + 1)] * kDeg};
        const V shoulders[2] = {carried(shoulder_of(moves, 0)), carried(shoulder_of(moves, 1))};
        // A hand gives way to what no wrist does. It takes a moment to: were the keys to ask for the other way round from one picture to the next,
        // it would still go there, not be there.
        const auto ease_wrist = [&](int s, float share) {
            Frame to = grip[s];
            arms.ease(s, to, shoulders[s], swing[s], std::clamp(moves.number("wrist", size_t(s), 1), .15f, 1.f) * (.66f + .12f * heat_), share);
            follow(yield_[s], same_way(spin(rotation(to) * conj(rotation(grip[s]))), yield_[s].x), dt);
            grip[s] = frame(turned(yield_[s].x) * rotation(grip[s]), grip[s].o);
        };
        const Frame asked_grip[2] = {grip[0], grip[1]};
        const float joined = bow && !left ? draw[1] : two[0];
        ease_wrist(left, 1);
        // the weapon in the leading hand: held elsewhere on the shaft, turned in the fist, tipped over the knuckles; or on a way of its own
        out.main = grip[left] * frame(about({1, 0, 0}, hold_[2] * kDeg) * about({0, 1, 0}, hold_[1] * kDeg));
        out.main.o = out.main.at({0, -hold_[0], 0});
        if (free[9] > 0) join(out.main, frame(all * quat(free + 3), carried(vec(free))), free[9]);
        // Between the keys, too, nothing swings through the eye: what comes near is pushed aside, hand and all.
        if (wants) {
            V way; const float near_ = moves.before_eye(out.main, &way);
            follow(clear_, way * (.03f * std::log1p(std::exp((Moves::kClear - near_) / .03f))), dt, 45);
            grip[left].o = grip[left].o + clear_.x; out.main.o = out.main.o + clear_.x;
        }
        // Keep a section of the shaft within the 4:3 safe frame, even at
        // full recoil. Move the grip before solving the second hand and elbows.
        if (wants && !in.clip.starts_with("DEATH")) {
            const float half = std::tan(std::clamp(moves.number("lens", 0, 58), 20.f, 110.f) * .00872664626f);
            const auto inset = [&](V p) {
                const float z = std::max(p.z, .12f), y = z * half * .85f, x = y * (4.f / 3.f);
                return V{std::clamp(p.x, -x, x) - p.x, std::clamp(p.y, -y, y) - p.y, z - p.z};
            };
            V shift = inset(out.main.o);
            for (int i = 1; i <= 8 && dot(shift, shift) > 0; ++i) {
                const V d = inset(out.main.at({0, m.high.y * (.10f * i), 0}));
                if (dot(d, d) < dot(shift, shift)) shift = d;
            }
            out.main.o = out.main.o + shift;
            grip[left].o = grip[left].o + shift;
            if (left && in.weapon) grip[0].o = grip[0].o + inset(grip[0].o);
        }
        if (bow && !left) join(grip[1], out.main * Frame{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, nock}, draw[1]);
        else if (two[0] > 0) {
            // the second hand turns about the shaft to where its wrist is at ease, and leans on it to where its arm comes from
            const int s = 1 - int(left);
            const auto on = [&](float turned) { return out.main * frame(about({0, 1, 0}, turned), {0, two[1], 0}); };
            const Frame hold = m.hold[s].inverse();
            // Where to begin: as it lies already, else as the keys say.
            const float now = held_ > 0 ? round_.x.x : two[2] * kDeg, want = arms.round_shaft(s, on, out.main.y, now, shoulders[s], swing[s]);
            if (!(held_ > 0)) round_ = {{want, 0, 0}, {}};
            follow(round_, {want, 0, 0}, dt);
            Frame to = on(round_.x.x);
            const Arm t = arms.solve(s, to * hold, shoulders[s], swing[s]);
            if (const V axis = cross((to * hold).y, t.down); t.share > .5f && length(axis) > 1e-4f)
                to = frame(about(unit(axis), held(t.bend * (1 - .5f / t.share), .24f) * (1 - smooth((t.bend - 2.1f) / .9f))) * rotation(to), to.o);
            // Turned from one to the other always the same way round while it holds on, else it would flip where both are as far.
            V way = spin(rotation(to) * conj(rotation(grip[s])));
            if (held_ > 0) way = same_way(way, joining_);
            joining_ = way;
            const float share = smooth(two[0]);
            grip[s] = frame(turned(way * share) * rotation(grip[s]), mix(grip[s].o, to.o, share));
        }
        held_ = two[0];
        ease_wrist(1 - int(left), 1 - std::clamp(joined, 0.f, 1.f));
        Frame twists[2];
        for (int s = 0; s < 2; ++s) {
            const float side = s ? -1.f : 1.f;
            const Frame hand = grip[s] * m.hold[s].inverse();
            const Arm arm = arms.solve(s, hand, shoulders[s], swing[s]), &t = arm;
            out.yield[s] = s == int(left) || joined < .01f ? length(spin(rotation(grip[s]) * conj(rotation(asked_grip[s])))) : 0.f;
            out.strain[s] = t.share; out.flex[s] = t.flex; out.side[s] = t.side; out.roll[s] = t.roll;
            const V shoulder = arm.shoulder, elbow = arm.elbow, wrist = arm.wrist;
            const V down = unit(wrist - elbow);
            // The elbow bends about one axis; the wrist's roll is shared out along the arm.
            const V bend = unit(turn(about(down, arm.helped), cross(unit(elbow - shoulder), down)), hand.x);
            const Frame& ru = m.rest[size_t(s * kArm + kUpper)];
            const Frame& rf = m.rest[size_t(s * kArm + kFore)];
            // The same bend in the rest pose tells how the bones stand to the elbow's axis: that far the back of the hand is from level there.
            // Rest poses are nearly straight, so what they say is not taken further than half a radian.
            V bend0 = unit(cross(ru.y, rf.y), ru.x);
            const V level = bend0 * side * -1.f, back = m.rest[size_t(s * kArm + kHand)].z;
            float off = std::atan2(dot(cross(level, back), rf.y), dot(level, back));
            { const float most = std::clamp(off, -.5f, .5f); bend0 = turn(about(rf.y, off - most), bend0); off = most; }
            const auto stand = [&](const Frame& rest, V y, V bend_now) {
                const V x0 = unit(bend0 - rest.y * dot(bend0, rest.y)), x1 = unit(bend_now - y * dot(bend_now, y), hand.x);
                const Frame from{x0, rest.y, unit(cross(x0, rest.y)), {}}, to{x1, y, unit(cross(x1, y)), {}};
                return to * (from.inverse() * Frame{rest.x, rest.y, rest.z, {}});
            };
            Frame upper = stand(ru, unit(elbow - shoulder), bend), fore = stand(rf, down, bend);
            upper.o = shoulder; fore.o = elbow;
            // Between elbow and wrist the skin takes no more than some 48 degrees, so that a bracer stays near the back of the hand and nothing is
            // wrung; the elbow and the upper arm take the rest.
            const float roll = arm.roll - off, low = roll - held(roll * .6f, .84f);
            upper = frame(about(upper.y, low * .6f) * rotation(upper), shoulder);
            const Frame base = frame(about(down, low) * rotation(fore), elbow);
            const Frame twist = frame(about(down, low + (roll - low) * .86f) * rotation(fore), elbow);
            Frame* n = &out.node[size_t(s * kArm)];
            n[kUpper] = upper; n[kFore] = base; n[kTwist] = twist; n[kHand] = hand;
            twists[s] = twist;
            // ---- fingers, on the angles of a right hand
            const float* f = &v[size_t(kAt[size_t(kPoseR + s)])];
            const Frame hand_rest = m.rest[size_t(s * kArm + kHand)].inverse();
            for (int i = 0; i < 5; ++i) {
                Frame up = hand, above{};
                const float alive = body.finger[size_t(5 * s + i)];
                for (int k = 0; k < 3; ++k) {
                    Frame rest = hand_rest * m.rest[size_t(s * kArm + kFinger + 3 * i + k)];
                    const Frame local = k ? above.inverse() * rest : rest;
                    above = rest;
                    Q r = about({1, 0, 0}, -f[5 * i + 2 + k] - alive * (k ? 1.f : .7f));
                    if (!k) r = about({0, 0, 1}, f[5 * i] * side) * about({0, 1, 0}, f[5 * i + 1] * side) * r;
                    up = up * local * frame(r);
                    n[kFinger + 3 * i + k] = up;
                }
            }
            out.hand[s] = hand;
        }
        // ---- what they hold
        out.node[kMain] = out.main;
        out.node[kOff] = left ? grip[0] : grip[1];
        if (item[9] > 0) join(out.node[kOff], frame(all * quat(item + 3), carried(vec(item))), item[9]);
        out.node[kNock] = out.main; out.node[kLimbUp] = out.node[kLimbDown] = out.main;
        if (bow) {
            const float lean = std::clamp(draw[0], 0.f, .6f) * .55f;
            for (int k = 0; k < 2; ++k) {
                const float turn_ = k ? lean : -lean;
                const V foot{0, k ? m.low.y * .12f : m.high.y * .12f, 0};
                Frame limb = frame(about({1, 0, 0}, turn_));
                limb.o = foot - limb.dir(foot);
                out.node[size_t(kLimbUp + k)] = out.main * limb;
            }
            out.node[kNock].o = out.main.at(nock - m.string);
            // The arrow lies on the bow while the hand holds the string, and in the hand before that.
            Frame arrow = grip[1];
            arrow.o = grip[1].at({0, 0, -.01f});
            const V rest_on = out.main.at(m.rest_on), tail = out.main.at(nock);
            const Frame laid = [&] { Frame l = look(out.main.y, rest_on - tail); const V z = unit(rest_on - tail); l.z = z; l.x = unit(cross(out.main.y, z)); l.y = cross(z, l.x); l.o = tail; return l; }();
            join(arrow, laid, *value(kNocked) >= 0 ? *value(kNocked) : draw[1]);
            out.node[kArrow] = arrow;
        } else out.node[kArrow] = out.main;
        hang(m, twists, body.down, dt, out);
        out.tip = out.main.at(tip_of(m));
        out.palm = out.hand[1].at({0, .085f, -.055f});
        out.fuse = out.node[kOff].at(m.fuse);
        out.lit = std::clamp(*value(kLit), 0.f, 2.f);
        const float *eye = value(kEye), quiet = in.reduced_motion ? .25f : 1.f;
        out.kick = (kick_.x + V{eye[0], eye[1], eye[2]} * kDeg) * quiet;
        out.lean = V{eye[3], eye[4], eye[5]} * quiet;
        out.show = {true, wants, left ? in.weapon : show[1] > .5f, bow && show[2] > .5f};
        for (int k = 0; k < kNodes; ++k) out.node[size_t(k)] = out.node[size_t(k)] * m.rest[size_t(k)].inverse();
    }
    template <class M> static V tip_of(const M& m) { if constexpr (requires { m.tip; }) return m.tip; else return {0, m.high.y * .90f, 0}; }
    // What hangs loose follows: the hems of the sleeves about the wrists, a tassel under the weapon.
    void hang(const Model& m, const Frame twist[2], V down, float dt, Output& out) {
        const int n = std::max(1, int(std::ceil(dt * 240 - 1e-3f)));
        const float h = dt / float(n);
        const bool first = !hung_ || jumped_;
        hung_ = true;
        for (int k = 0; k < 3; ++k) {
            const bool sleeve = k < 2;
            const V at = sleeve ? out.hand[k].o : out.main.at(m.rest[kMain].inverse().at(m.rest[kDangle].o));
            // a hem stands off along the forearm and sinks a little; a tassel hangs straight down
            const V arm = sleeve ? unit(out.hand[k].o - (out.node[size_t(k * kArm + kFore)]).o) : V{};
            const V rest = sleeve ? unit(arm + down * .16f) : down;
            const float away = sleeve ? .10f : .12f, speed = sleeve ? 13.f : 9.f, damping = sleeve ? .30f : .16f;
            Spring& s = loose_[k];
            if (first) { s.x = at + rest * away; s.v = {}; }
            const V from = hung_at_[k], way = at - from;
            for (int i = 0; i < n && dt > 0 && !first; ++i) s.go(from + way * (float(i + 1) / float(n)) + rest * away, h, speed, damping);
            hung_at_[k] = at;
            V d = unit(s.x - at, rest);
            if (const V w = between(rest, d); length(w) > (sleeve ? .45f : 1.3f)) d = turn(turned(w * ((sleeve ? .45f : 1.3f) / length(w))), rest);
            if (sleeve) {
                const Q q = turned(between(arm, d));
                Frame f = twist[k];
                f.o = at + turn(q, f.o - at); f.x = turn(q, f.x); f.y = turn(q, f.y); f.z = turn(q, f.z);
                out.node[size_t(kSleeveR + k)] = f;
            } else {
                Frame f = look(d * -1.f, out.main.z, at);
                out.node[kDangle] = f;
            }
        }
    }

    bool started_ = false, jumped_ = true, left_ = false, hung_ = false;
    std::string clip_;
    uint32_t play_ = 0, blow_ = 0, dice_ = 2463534242u;
    Clip stretch_{}, after_{};
    bool tail_ = false, linger_ = false;                 // a recovery, in its own time; the arcade is already past it
    float rate_ = 0, aim_ = 0, step_ = -1, held_ = 0;      // held_: share of the second hand on the shaft a moment ago
    V joining_;
    int track_ = -1, playing_ = 0, fidget_ = -1, told_ = -1;
    float clock_ = 0, begin_ = 0, own_ = 0, rest_ = 0, time_ = 0;
    float stop_ = 0, late_ = 0, wait_ = 0, next_ = 0;
    float stride_ = 0, pace_ = 0, yaw_ = 0, pitch_ = 0, health_ = 0, effort_ = 0, breath_ = 0, heat_ = 0;
    float length_ = 0, passed_ = 0;                      // of the way from the last move into this one
    Spring drift_;                                       // how he goes, as the arms feel it
    Spring clear_;                                       // what keeps the weapon out of the eye
    Spring yield_[2], round_;                            // how far a hand gives way to what its wrist does not do; the second hand about the shaft
    V feet_{}, go_{}, push_{}, vary_{}, varied_{}, tip_at_[2]{}, tip_speed_[2]{}, hung_at_[3]{};
    Values last_{}, speed_{}, off_{}, off_speed_{};
    Trail trail_[4];
    Spring lag_, push_spring_, kick_, steps_, rocks_, whip_[2], loose_[3];
};
} // namespace gdl::viewmodel
