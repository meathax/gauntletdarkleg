// SPDX-License-Identifier: BSD-3-Clause
#pragma once
// Cloth, hair, cloaks and tails of a sculpted hero (docs/hero_detail.md, "The figure"): some hundred particles on links, drawn a
// little towards the hero's own movement, blown by the air and pushed out of his body. The workshop's copy of the same steps is
// tools/hero_studio/next/sculpt/drape.py. Lengths are the figure's own units, places are the world's over the size of a unit there.
#include "hero_cloth.h"
#include "hero_ensemble.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace gdl::hero {
struct DrapeParticle {
    float x[3], share, pull, damp, air, leash;   // place in the figure's own pose; share of the second joint
    int32_t root;                                // the fastened particle its leash runs to, -1: none
    uint8_t bones[2], pinned, group;
    int16_t beside[6];                           // neighbours that show how it is turned, -1: none
    int8_t meets[6];                             // capsules, -1: none
    uint8_t reserved[2];
    float keep[6];                               // how far from each it stays
};
static_assert(sizeof(DrapeParticle) == 84);
struct DrapeLink { uint16_t a, b; float length, stiff; };
static_assert(sizeof(DrapeLink) == 12);
struct DrapeCapsule { uint32_t joint; float a[3], b[3], r[2]; };
static_assert(sizeof(DrapeCapsule) == 36);
struct Turn { float x = 0, y = 0, z = 0, w = 1; };
struct Mover { float row[3][4], turn[4]; };      // what the shader reads: from the figure's own pose to the world

struct DrapeData {
    std::array<Matrix, ensemble::joints> back{}; // from the bind pose to the figure's own
    float gravity = 29.f;                        // units / s2
    uint32_t carrier = 0;                        // the joint that carries the whole hero, and the middle of his hips
    Vec hips{};
    std::vector<DrapeParticle> particles;
    std::vector<DrapeLink> links, folds;
    std::vector<DrapeCapsule> capsules;

    bool valid() const {
        const auto n = particles.size();
        if (n > 4096 || capsules.size() > 64) return false;
        for (const auto& p : particles) {
            if (p.bones[0] >= ensemble::joints || p.bones[1] >= ensemble::joints || p.root >= int64_t(n)) return false;
            for (int k : p.beside) if (k >= int64_t(n)) return false;
            for (int k : p.meets) if (k >= int64_t(capsules.size())) return false;
        }
        for (const auto* list : {&links, &folds}) for (const auto& e : *list) if (e.a >= n || e.b >= n) return false;
        for (const auto& c : capsules) if (c.joint >= ensemble::joints) return false;
        return true;
    }
};

inline Matrix join(const Matrix& a, const Matrix& b) {       // first b, then a
    Matrix m;
    for (int c = 0; c < 4; ++c) {
        const Vec v = c < 3 ? rotate(a, {b[3 * c], b[3 * c + 1], b[3 * c + 2]}) : transform(a, {b[9], b[10], b[11]});
        m[3 * c] = v.x; m[3 * c + 1] = v.y; m[3 * c + 2] = v.z;
    }
    return m;
}
inline Turn turn_of(const Matrix& m) {                       // of a rotation, whatever its size
    const Vec a = unit({m[0], m[1], m[2]});
    Vec b{m[3], m[4], m[5]};
    b = unit(b - a * dot(a, b));
    const Vec c = cross(a, b);
    const float t = a.x + b.y + c.z;
    Turn q;
    if (t > 0) { const float s = std::sqrt(t + 1.f) * 2.f; q = {(b.z - c.y) / s, (c.x - a.z) / s, (a.y - b.x) / s, .25f * s}; }
    else if (a.x > b.y && a.x > c.z) { const float s = std::sqrt(1.f + a.x - b.y - c.z) * 2.f; q = {.25f * s, (b.x + a.y) / s, (c.x + a.z) / s, (b.z - c.y) / s}; }
    else if (b.y > c.z) { const float s = std::sqrt(1.f + b.y - a.x - c.z) * 2.f; q = {(b.x + a.y) / s, .25f * s, (c.y + b.z) / s, (c.x - a.z) / s}; }
    else { const float s = std::sqrt(1.f + c.z - a.x - b.y) * 2.f; q = {(c.x + a.z) / s, (c.y + b.z) / s, .25f * s, (a.y - b.x) / s}; }
    return q;
}
inline Vec turned(const Turn& q, Vec v) {
    const Vec u{q.x, q.y, q.z}, t = cross(u, v) * 2.f;
    return v + t * q.w + cross(u, t);
}

class Drape {
public:
    void forget() { ready_ = false; }
    // `pose`: every joint from the bind pose to the world; `scale`: size of a unit there; `wind`: units / s; `floor`: height, world.
    void move(const DrapeData& d, const ensemble::Rig& pose, float scale, float dt, Vec wind, float floor, bool loose) {
        const size_t n = d.particles.size();
        const float small = 1.f / scale;
        for (size_t j = 0; j < ensemble::joints; ++j) {
            Matrix m = join(pose[j], d.back[j]);
            for (float& f : m) f *= small;
            joint_[j] = m;
            turn_[j] = turn_of(m);
        }
        goal_.swap(last_goal_); a_.swap(last_a_); b_.swap(last_b_);
        goal_.resize(n); a_.resize(d.capsules.size()); b_.resize(d.capsules.size());
        for (size_t i = 0; i < n; ++i) {
            const auto& p = d.particles[i];
            const Vec x{p.x[0], p.x[1], p.x[2]};
            goal_[i] = transform(joint_[p.bones[0]], x);
            if (p.share > 0) goal_[i] = mix(goal_[i], transform(joint_[p.bones[1]], x), p.share);
        }
        for (size_t k = 0; k < d.capsules.size(); ++k) {
            const auto& c = d.capsules[k];
            a_[k] = transform(joint_[c.joint], {c.a[0], c.a[1], c.a[2]});
            b_[k] = transform(joint_[c.joint], {c.b[0], c.b[1], c.b[2]});
        }
        bool fresh = !ready_ || x_.size() != n || last_goal_.size() != n;
        if (!fresh && n) {
            const Vec way = goal_[0] - last_goal_[0];
            fresh = !(dot(way, way) < 1.e6f) || dt > .25f || dt < 0;
        }
        if (fresh || !loose) {
            x_ = goal_; v_.assign(n, {}); q_.resize(n);
            for (size_t i = 0; i < n; ++i) q_[i] = turn_[d.particles[i].bones[0]];
            last_goal_ = goal_; last_a_ = a_; last_b_ = b_;
            was_carrier_ = joint_[d.carrier]; was_turn_ = turn_[d.carrier];
            ready_ = true;
            if (loose) for (int k = 0; k < 60; ++k) { step(d, 1.f / 60.f, wind, floor * small); turn(d); }
            return;
        }
        if (dt <= 0) return;
        follow(d, dt);
        was_carrier_ = joint_[d.carrier]; was_turn_ = turn_[d.carrier];
        step(d, std::min(dt, .05f), wind, floor * small);
        turn(d);
    }
    // 40 joints and the particles.
    void write(const DrapeData& d, float scale, Mover* out) const {
        for (size_t j = 0; j < ensemble::joints; ++j) {
            const Matrix& m = joint_[j];
            for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) out[j].row[r][c] = m[3 * c + r] * scale;
            store(out[j], turn_[j]);
        }
        for (size_t i = 0; i < d.particles.size(); ++i) {
            const auto& p = d.particles[i];
            Mover& o = out[ensemble::joints + i];
            const Turn& q = q_[i];
            const Vec x = turned(q, {1, 0, 0}), y = turned(q, {0, 1, 0}), z = turned(q, {0, 0, 1});
            const Vec t = x_[i] - turned(q, {p.x[0], p.x[1], p.x[2]});
            const float rows[3][4] = {{x.x, y.x, z.x, t.x}, {x.y, y.y, z.y, t.y}, {x.z, y.z, z.z, t.z}};
            for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) o.row[r][c] = rows[r][c] * scale;
            store(o, q);
        }
    }
private:
    static void store(Mover& o, const Turn& q) { o.turn[0] = q.x; o.turn[1] = q.y; o.turn[2] = q.z; o.turn[3] = q.w; }
    // What is faster than a person moves (a hero turns on the spot from one picture to the next) takes the cloth along as a whole.
    void follow(const DrapeData& d, float dt) {
        const Vec a = transform(was_carrier_, d.hips), way = transform(joint_[d.carrier], d.hips) - a;
        const Turn& p = turn_[d.carrier], & o = was_turn_;
        const float y = p.y * o.w - p.w * o.y + p.x * o.z - p.z * o.x, w = p.w * o.w + p.x * o.x + p.y * o.y + p.z * o.z;
        float angle = 2.f * std::atan2(y, w);
        if (angle > 3.14159265f) angle -= 6.2831853f; else if (angle < -3.14159265f) angle += 6.2831853f;
        const float most = 5.2f * dt, over = angle - std::clamp(angle, -most, most), l = length(way), reach = 26.f * dt;
        const Vec extra = l > reach ? way * (1.f - reach / l) : Vec{};
        if (over == 0 && l <= reach) return;
        const float c = std::cos(over), s = std::sin(over);
        const auto spin = [&](Vec v) { return Vec{c * v.x + s * v.z, v.y, c * v.z - s * v.x}; };
        const auto carry = [&](std::vector<Vec>& list) { for (Vec& x : list) x = spin(x - a) + a + extra; };
        carry(x_); carry(last_goal_); carry(last_a_); carry(last_b_);
        for (Vec& v : v_) v = spin(v);
        const float hs = std::sin(.5f * over), hc = std::cos(.5f * over);
        for (Turn& q : q_) q = {hc * q.x + hs * q.z, hc * q.y + hs * q.w, hc * q.z - hs * q.x, hc * q.w - hs * q.y};
    }
    void links(const DrapeData& d, const std::vector<DrapeLink>& list, float rate) {
        for (const auto& e : list) {
            const float wa = d.particles[e.a].pinned ? 0.f : 1.f, wb = d.particles[e.b].pinned ? 0.f : 1.f;
            if (wa + wb == 0) continue;
            const Vec way = x_[e.b] - x_[e.a];
            const float l = length(way);
            if (l < 1.e-6f) continue;
            const float stiff = e.stiff >= 1 ? 1.f : 1.f - std::pow(1.f - e.stiff, rate);
            const Vec move = way * ((l - e.length) / (l * (wa + wb)) * stiff);
            x_[e.a] = x_[e.a] + move * wa;
            x_[e.b] = x_[e.b] - move * wb;
        }
    }
    void step(const DrapeData& d, float dt, Vec wind, float floor) {
        const size_t n = d.particles.size();
        if (!n) return;
        const int steps = std::clamp(int(std::ceil(dt * 240.f - .01f)), 1, 12);
        const float h = dt / float(steps), rate = h * 240.f;
        for (int s = 1; s <= steps; ++s) {
            const float k = float(s) / float(steps);
            was_ = x_;
            for (size_t i = 0; i < n; ++i) {
                const auto& p = d.particles[i];
                const Vec goal = mix(last_goal_[i], goal_[i], k);
                if (p.pinned) { x_[i] = goal; continue; }
                Vec& v = v_[i];
                v = v + (wind - v) * (1.f - std::exp(-p.air * h));
                v.y -= d.gravity * h;
                v = v * std::exp(-p.damp * h);
                x_[i] = x_[i] + v * h;
                x_[i] = x_[i] + (goal - x_[i]) * (1.f - std::exp(-p.pull * h));
            }
            links(d, d.folds, rate);
            links(d, d.links, rate);
            links(d, d.links, rate);
            for (size_t i = 0; i < n; ++i) {
                const auto& p = d.particles[i];
                if (p.pinned) continue;
                Vec& x = x_[i];
                if (p.root >= 0) {
                    const Vec way = x - x_[size_t(p.root)];
                    const float l = length(way);
                    if (l > p.leash) x = x_[size_t(p.root)] + way * (p.leash / l);
                }
                for (int c = 0; c < 6 && p.meets[c] >= 0; ++c) {
                    const size_t j = size_t(p.meets[c]);
                    const Vec a = mix(last_a_[j], a_[j], k), ab = mix(last_b_[j], b_[j], k) - a;
                    const float t = std::clamp(dot(x - a, ab) / std::max(dot(ab, ab), 1.e-9f), 0.f, 1.f);
                    const Vec way = x - a - ab * t;
                    const float l = length(way), need = d.capsules[j].r[0] + (d.capsules[j].r[1] - d.capsules[j].r[0]) * t + p.keep[c];
                    if (l >= need || l < 1.e-6f) continue;
                    // out of the limb, and a part of the way along with it
                    const Vec side = way * (1.f / l);
                    x = x + side * (need - l);
                    const Vec carried = ((a_[j] - last_a_[j]) * (1.f - t) + (b_[j] - last_b_[j]) * t) * (1.f / float(steps));
                    Vec slip = x - was_[i] - carried;
                    slip = slip - side * dot(slip, side);
                    x = x - slip * .25f;
                }
                x.y = std::max(x.y, floor);
            }
            for (size_t i = 0; i < n; ++i) v_[i] = limit((x_[i] - was_[i]) * (1.f / h), 70.f);
        }
    }
    // Each particle's own rotation, from where its neighbours went (Mueller and others 2016, warm started).
    void turn(const DrapeData& d) {
        for (size_t i = 0; i < d.particles.size(); ++i) {
            const auto& p = d.particles[i];
            const Turn& bone = turn_[p.bones[0]];
            Turn& q = q_[i];
            if (p.pinned) { q = bone; continue; }
            const Vec home{p.x[0], p.x[1], p.x[2]};
            for (int round = 0; round < 3; ++round) {
                Vec o{};
                float down = 1.e-9f;
                const auto pair = [&](Vec have, Vec want, float w) { o = o + cross(have, want) * w; down += dot(have, want) * w; };
                // the joint counts a little: it settles what the neighbours leave open
                pair(turned(q, {1, 0, 0}), turned(bone, {1, 0, 0}), .0008f);
                pair(turned(q, {0, 1, 0}), turned(bone, {0, 1, 0}), .0008f);
                pair(turned(q, {0, 0, 1}), turned(bone, {0, 0, 1}), .0008f);
                for (int c = 0; c < 6 && p.beside[c] >= 0; ++c) {
                    const auto& other = d.particles[size_t(p.beside[c])];
                    pair(turned(q, Vec{other.x[0], other.x[1], other.x[2]} - home), x_[size_t(p.beside[c])] - x_[i], 1.f);
                }
                o = o * (1.f / std::max(std::abs(down), 1.e-7f));
                const float l = length(o);
                if (l < 1.e-5f) break;
                const float half = .5f * std::min(l, 1.2f), s = std::sin(half) / l, c = std::cos(half);
                const Vec a = o * s;
                const Turn was = q;
                q = {c * was.x + a.x * was.w + a.y * was.z - a.z * was.y, c * was.y + a.y * was.w + a.z * was.x - a.x * was.z,
                     c * was.z + a.z * was.w + a.x * was.y - a.y * was.x, c * was.w - a.x * was.x - a.y * was.y - a.z * was.z};
                const float size = 1.f / std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
                q = {q.x * size, q.y * size, q.z * size, q.w * size};
            }
        }
    }
    bool ready_ = false;
    Matrix was_carrier_{};
    Turn was_turn_{};
    std::array<Matrix, ensemble::joints> joint_{};
    std::array<Turn, ensemble::joints> turn_{};
    std::vector<Vec> x_, v_, was_, goal_, last_goal_, a_, b_, last_a_, last_b_;
    std::vector<Turn> q_;
};
} // namespace gdl::hero
