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
    uint8_t slack, reach;                        // 32nds: how far through him it may go (from 128 on: behind him, else before him), how far
                                                 // from where it hangs in his own pose; reach 0: neither holds it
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

    static constexpr uint8_t panel_flag = 0x80;
    static constexpr size_t max_panel_nodes = 264;
    size_t panel_count = 0, panel_edges = 0;

    void prepare_panels() {
        panel_count = panel_edges = 0;
        const size_t n = particles.size();
        if (!n || !valid()) return;
        // The marked panels have 9 rows of 5 particles. The original Medusa
        // and Ogre outfits also contain narrow ribbons and wide double hems.
        auto contacts = [&](const auto& joints) {
            if (joints.size() != capsules.size()) return false;
            for (size_t i = 0; i < joints.size(); ++i)
                if (capsules[i].joint != joints[i]) return false;
            return true;
        };
        const bool ribbons = carrier == 26 && n == 129 && links.size() == 364 &&
                             folds.size() == 150 && contacts(std::array<unsigned,6>{16,23,14,25,18,21});
        const bool hems = carrier == 28 && n == 264 && links.size() == 922 &&
                          folds.size() == 436 && contacts(std::array<unsigned,7>{13,23,11,25,28,9,27});
        size_t first = 0;
        if (!ribbons && !hems) {
            while (first < n && !(particles[first].group & panel_flag)) ++first;
            if (n - first != 45 && n - first != 90) return;
        }
        const size_t edges = ribbons || hems ? links.size() : (n - first) / 45 * 140;
        if (links.size() < edges) return;
        size_t j = links.size() - edges;
        for (size_t k = 0; k < j; ++k)
            if (links[k].a >= first || links[k].b >= first) return;
        for (size_t start = first; start < n;) {
            const bool ribbon = ribbons && start < 84;
            const size_t cols = ribbon ? 3 : hems ? 12 : 5;
            const size_t rows = ribbon ? 7 : hems ? 11 : 9;
            const size_t end = start + cols * rows;
            const unsigned group = particles[start].group;
            if (end > n) return;
            if (ribbon || hems) {
                if (group != start / (cols * rows)) return;
            } else if (!(group & panel_flag)) return;
            for (size_t i = start; i < end; ++i) {
                const auto& p = particles[i];
                bool pin = i - start < cols * (hems ? 2u : 1u);
                if (p.group != group || p.pinned != pin || p.root != (pin ? -1 : int(start + (i-start)%cols))) return;
                if (!(p.leash >= 0 && std::isfinite(p.leash))) return;
                if (ribbon && p.bones[0] != (start < 42 ? 14 : 25)) return;
                if (hems && p.bones[0] != 28) return;
                for (int c = 0; c < 6 && p.meets[c] >= 0; ++c)
                    if (!std::isfinite(p.keep[c])) return;
            }
            const size_t stop = j + rows*(cols-1) + (rows-1)*cols + 2*(rows-1)*(cols-1);
            if (stop > links.size()) return;
            for (; j < stop; ++j) {
                const auto& e = links[j];
                if (e.a < start || e.b < start || e.a >= end || e.b >= end || e.a == e.b ||
                    !(e.length > 1.e-6f && e.length < 8.f)) return;
            }
            start = end;
        }
        if (j == links.size()) {
            panel_count = n - first;
            panel_edges = edges;
        }
    }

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
        panel_floor_ = floor * small;
        show_legacy_ = loose && std::isfinite(panel_floor_);
        show_panels_ = loose && d.panel_count && std::isfinite(panel_floor_);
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
            ride_ = {};
            if (loose) for (int k = 0; k < 60; ++k) { step(d, 1.f / 60.f, wind, floor * small); turn(d); }
            return;
        }
        if (dt <= 0) return;
        follow(d, dt);
        {   // the air goes along with a hero who falls or is thrown, all but a part of it
            const Vec way = transform(joint_[d.carrier], d.hips) - transform(was_carrier_, d.hips);
            const float l = length(way), fast = std::min(l / dt, 26.f);
            ride_ = way * (std::max(0.f, fast - 6.f) / std::max(l, 1.e-9f));
        }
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
        const size_t first = show_panels_ ? d.particles.size() - d.panel_count : d.particles.size();
        std::vector<Vec> display;
        legacy_positions(d, d.particles.size() - d.panel_count, display);
        const auto& legacy = display.empty() ? x_ : display;
        std::array<Vec, DrapeData::max_panel_nodes> panel;
        if (first < d.particles.size()) panel_positions(d, first, panel);
        for (size_t i = 0; i < d.particles.size(); ++i) {
            const auto& p = d.particles[i];
            Mover& o = out[ensemble::joints + i];
            const Turn q = i < first || p.pinned ? q_[i] : panel_turn(d, first, i);
            const Vec x = turned(q, {1, 0, 0}), y = turned(q, {0, 1, 0}), z = turned(q, {0, 0, 1});
            const Vec t = (i < first ? legacy[i] : panel[i-first]) - turned(q, {p.x[0], p.x[1], p.x[2]});
            const float rows[3][4] = {{x.x, y.x, z.x, t.x}, {x.y, y.y, z.y, t.y}, {x.z, y.z, z.z, t.z}};
            for (int r = 0; r < 3; ++r) for (int c = 0; c < 4; ++c) o.row[r][c] = rows[r][c] * scale;
            store(o, q);
        }
    }
private:
    // Fast turns can leave neighbouring hair or beard guides separated by
    // a shoulder. Limit the displayed stretch without feeding it back into
    // the simulation. Keep the pinned row and the authored turns intact.
    void legacy_positions(const DrapeData& d, size_t count, std::vector<Vec>& display) const {
        if (!show_legacy_ || !count) return;
        for (int pass = 0; pass < 8; ++pass) {
            bool moved = false;
            for (size_t k = 0; k < d.links.size(); ++k) {
                const auto& e = d.links[(pass & 1) ? d.links.size()-1-k : k];
                if (e.a >= count || e.b >= count) continue;
                const auto& a = d.particles[e.a];
                const auto& b = d.particles[e.b];
                if (a.group != b.group || (a.pinned && b.pinned)) continue;
                // These lattices share a head joint and use the carrier as
                // secondary target. Exclude tails, trousers and loose skirts.
                if ((!a.reach && !b.reach) || a.bones[1] != d.carrier || a.bones[0] == d.carrier ||
                    a.bones[0] != b.bones[0] || a.bones[1] != b.bones[1]) continue;
                const auto& pos = display.empty() ? x_ : display;
                const Vec delta = pos[e.b] - pos[e.a];
                // Short links can have large ratios even when barely moving.
                const float cap = std::max(e.length * 1.55f, e.length + .085f);
                const float len2 = dot(delta, delta);
                if (!(len2 > cap * cap)) continue;
                if (display.empty()) display.assign(x_.begin(), x_.begin()+count);
                moved = true;
                const Vec change = delta * ((1.f - cap / std::sqrt(len2)) * ((a.pinned || b.pinned) ? 1.f : .5f));
                if (!a.pinned) { auto& v = display[e.a]; v = v+change; v.y = std::max(v.y, panel_floor_); }
                if (!b.pinned) { auto& v = display[e.b]; v = v-change; v.y = std::max(v.y, panel_floor_); }
            }
            if (!moved) break;
            if (pass % 2 == 0) continue;
            // Restore lost separation gradually to avoid recreating the split.
            for (size_t i = 0; i < count; ++i) {
                Vec& v = display[i];
                const auto& p = d.particles[i];
                if (p.pinned || dot(v-x_[i], v-x_[i]) <= 1.e-10f) continue;
                const Vec start = v;
                for (int c = 0; c < 6 && p.meets[c] >= 0; ++c) {
                    const size_t j = size_t(p.meets[c]);
                    const Vec a = a_[j], ab = b_[j]-a;
                    const float t = std::clamp(dot(v-a, ab) / std::max(dot(ab, ab), 1.e-9f), 0.f, 1.f);
                    const Vec delta = v-a-ab*t;
                    const auto& cap = d.capsules[j];
                    const float need = cap.r[0]+(cap.r[1]-cap.r[0])*t+p.keep[c];
                    const float safe = std::min(need, length(x_[i]-a-ab*t)), l = length(delta);
                    if (l < safe && l > 1.e-6f) v = v + delta*((safe-l)/l);
                }
                v = start + limit(v-start, .035f);
                v.y = std::max(v.y, panel_floor_);
            }
        }
    }

    // A kick or fall can drive adjacent particles to opposite sides of a
    // limb. Reconcile the displayed contact and link constraints, keeping
    // the simulator's positions, orientation history and velocities intact.
    void panel_positions(const DrapeData& d, size_t first,
                         std::array<Vec, DrapeData::max_panel_nodes>& x) const {
        std::copy_n(x_.begin()+first, d.panel_count, x.begin());
        // Use the author's contact set and a small allowance for the space
        // between samples. The display solve never changes simulated velocity.
        const bool wide = d.panel_count == 264;
        const int settle = wide ? 9 : 6;
        for (int pass = 0; pass < 24; ++pass) {
            if (pass < 4) for (size_t i = 0; i < d.panel_count; ++i) {
                const auto& p = d.particles[first+i];
                if (p.pinned) continue;
                for (int c = 0; c < 6 && p.meets[c] >= 0; ++c) {
                    const size_t j = size_t(p.meets[c]);
                    const Vec a = a_[j], ab = b_[j]-a;
                    const float t = std::clamp(dot(x[i]-a, ab) / std::max(dot(ab, ab), 1.e-9f), 0.f, 1.f);
                    const Vec way = x[i]-a-ab*t;
                    const auto& cap = d.capsules[j];
                    const float extra = wide ? .069f : std::clamp(.092f - .5f*p.keep[c], .018f, .086f);
                    const float need = cap.r[0]+(cap.r[1]-cap.r[0])*t + std::max(p.keep[c],-.045f) + extra;
                    const float l2 = dot(way,way);
                    if (need > 0 && l2 < need*need && l2 > 1.e-10f) x[i] = x[i] + way*((need/std::sqrt(l2)-1.f) * .75f);
                }
                x[i].y = std::max(x[i].y, panel_floor_);
            }
            // Spread abrupt bends over adjacent samples before tightening
            // the links. The wide double hem needs more smoothing passes.
            if (pass >= 4 && pass < settle) {
                for (size_t i = 0; i < d.panel_count; ++i) {
                    const auto& p = d.particles[first+i];
                    if (p.pinned) continue;
                    const Turn q = panel_turn(d, first, first+i);
                    Vec relax{};
                    for (int k = 0; k < 6 && p.beside[k] >= 0; ++k) {
                        const size_t j = size_t(p.beside[k]);
                        const auto& b = d.particles[j];
                        if (j < first || b.group != p.group) continue;
                        const Vec rest{p.x[0]-b.x[0], p.x[1]-b.x[1], p.x[2]-b.x[2]};
                        const Vec delta = x[j-first]+turned(q,rest)-x[i];
                        relax += delta - limit(delta, (wide ? .15f : .40f)*length(rest));
                    }
                    x[i] += relax * (wide ? .18f : .14f);
                    x[i].y = std::max(x[i].y, panel_floor_);
                }
            }
            float worst = 0;
            for (size_t j = 0; j < d.panel_edges; ++j) {
                const auto& e = d.links[d.links.size() - d.panel_edges + (pass % 2 ? j : d.panel_edges-1-j)];
                const size_t a = e.a-first, b = e.b-first;
                const Vec way = x[b] - x[a];
                const float l2 = dot(way, way), radius = 1.19f * e.length;
                if (l2 <= radius*radius || l2 <= 1.e-10f) continue;
                const auto& pa = d.particles[e.a];
                const auto& pb = d.particles[e.b];
                // Give the shorter leash more influence so extension travels
                // toward the free end instead of accumulating at the waist.
                const float wa = pa.pinned ? 0.f : pa.leash < pb.leash - .012f ? .08f : 1.f;
                const float wb = pb.pinned ? 0.f : pb.leash < pa.leash - .012f ? .08f : 1.f;
                if (!(wa+wb)) continue;
                const float scale = 1.f-radius/std::sqrt(l2);
                worst = std::max(worst,scale);
                const Vec offset = way * (scale * 1.08f / (wa+wb));
                if (wa) { x[a] = x[a]+offset*wa; x[a].y = std::max(x[a].y, panel_floor_); }
                if (wb) { x[b] = x[b]-offset*wb; x[b].y = std::max(x[b].y, panel_floor_); }
            }
            if (pass+1 >= settle && worst < .025f) break;
        }
    }

    // The skinning shader blends rotated offsets around pivots. At sharp
    // folds two adjacent particles can face in opposite directions, tearing
    // the half-step between them even after the link lengths are corrected.
    Turn panel_turn(const DrapeData& d, size_t first, size_t i) const {
        const auto& p = d.particles[i];
        const Turn q = turn_[p.bones[0]];
        Turn sum = q;
        const float gain = std::min(1.2f, p.leash * 1.2f);
        for (int k = -1; k < 6 && (k < 0 || p.beside[k] >= 0); ++k) {
            const size_t j = k < 0 ? i : size_t(p.beside[k]);
            if (j < first || d.particles[j].group != p.group) continue;
            const Turn r = q_[j];
            const float w = gain * (q.x*r.x + q.y*r.y + q.z*r.z + q.w*r.w);
            sum.x += r.x*w; sum.y += r.y*w; sum.z += r.z*w; sum.w += r.w*w;
        }
        const float f = 1.f / std::sqrt(sum.x*sum.x + sum.y*sum.y + sum.z*sum.z + sum.w*sum.w);
        return {sum.x*f, sum.y*f, sum.z*f, sum.w*f};
    }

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
    // 0..1: a sash before his legs goes half with a thigh. When that is raised high it hangs down beside it, and is not held out along it.
    float raised(const DrapeParticle& p) const {
        if (!(p.share > 0) || !(p.group & DrapeData::panel_flag) || p.root < 0 || p.bones[0] == p.bones[1]) return 0;
        const Vec out = mix(turned(turn_[p.bones[0]], {0, 0, 1}), turned(turn_[p.bones[1]], {0, 0, 1}), p.share);
        return std::clamp((out.y / std::max(length(out), 1.e-6f) - .5f) * 3.f, 0.f, 1.f);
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
                const float blown = 1.f - std::exp(-p.air * h);
                v = v + (wind - v) * blown;
                if (p.reach) v = v + ride_ * blown;
                v.y -= d.gravity * h;
                v = v * std::exp(-p.damp * h);
                x_[i] = x_[i] + v * h;
                // what hangs from the hips is not held to the pose when he bends over
                const float ease = p.root >= 0 && p.bones[0] == p.bones[1] ? std::max(1.f - 1.5f * std::abs(turned(turn_[p.bones[0]], {0, 0, 1}).y), 0.f) : 1.f - raised(p);
                x_[i] = x_[i] + (goal - x_[i]) * (1.f - std::exp(-p.pull * ease * h));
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
                if (p.reach) {                                  // never far from where it hangs, never through to the other side of him
                    const Vec goal = mix(last_goal_[i], goal_[i], k);
                    Vec way = x - goal;
                    const float l = length(way), most = p.reach / 32.f, side = p.slack & 128 ? -1.f : 1.f;
                    if (l > most) way = way * (most / l);
                    Vec out = turned(turn_[p.bones[0]], {0, 0, side});
                    if (p.share > 0) {
                        out = mix(out, turned(turn_[p.bones[1]], {0, 0, side}), p.share);
                        out = out * (1.f / std::max(length(out), 1.e-6f));
                    }
                    // he bends over: that side of him looks up, and what hangs from his hips hangs plumb all the same (a cape lies on his back)
                    const float fall = p.root >= 0 ? p.leash * std::max(out.y, 0.f) * (p.bones[0] == p.bones[1] ? 1.f : raised(p)) : 0.f;
                    const float inside = -float(p.slack & 127) / 32.f - fall - dot(way, out);
                    if (inside > 0) way = way + out * inside;
                    x = goal + way;
                    if (p.root >= 0) x.y -= .15f * std::max(x.y - x_[size_t(p.root)].y - .15f * p.leash, 0.f);  // a bow does not throw it over his head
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
                // the unseen stays that hold a hem open start below the ground: raised to it, they would roll the hem under
                x.y = std::max(x.y, floor + std::min(p.x[1], 0.f));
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
    bool show_legacy_ = false;
    bool show_panels_ = false;
    float panel_floor_ = 0;
    Matrix was_carrier_{};
    Turn was_turn_{};
    Vec ride_{};
    std::array<Matrix, ensemble::joints> joint_{};
    std::array<Turn, ensemble::joints> turn_{};
    std::vector<Vec> x_, v_, was_, goal_, last_goal_, a_, b_, last_a_, last_b_;
    std::vector<Turn> q_;
};
} // namespace gdl::hero
