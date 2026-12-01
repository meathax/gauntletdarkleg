// Dismemberment of qualifying deaths into the creature's real meshes. See scene_limbs.h.
#include "scene_capture.h"
#include "scene_geometry.h"
#include "gore_ground.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gdl::scene {

namespace {
constexpr float kRestLife = 60.0f;     // seconds a piece lies on the floor
constexpr float kFadeLife = 2.0f;      // then fades out (node transparency, the game's own fade)
constexpr size_t kMaxLimbs = 256;      // up to six pieces per death
constexpr uint32_t kLimbNodeBase = 0xC0000000u;   // outside KSEG0: never a guest node

float rnd(uint32_t& s) {
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return static_cast<float>(s & 0xFFFFFFu) / 16777215.0f;
}
float len3(const float* v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

// first t > 0 with y0 + vy t - g t^2 / 2 = floor
float contact(float y0, float vy, float g, float floor) {
    const float disc = vy * vy + 2.0f * g * (y0 - floor);
    if (!(disc > 0.0f) || !(g > 0.0f)) return 0.0f;
    return std::max(0.0f, (vy + std::sqrt(disc)) / g);
}
}  // namespace

void limb_split(const Mesh& mesh, unsigned pieces, std::vector<uint8_t>* assign, float (*centres)[4]) {
    pieces = std::clamp(pieces, 1u, kLimbMaxPieces);
    const size_t nt = mesh.tris.size(), nv = mesh.pos.size() / 3;
    std::vector<float> c(nt * 3, 0.0f);
    std::vector<uint8_t> valid(nt, 0), piece(nt, 0);
    double mean[3] = {};
    size_t n = 0;
    for (size_t t = 0; t < nt; ++t) {
        const MeshTri& tri = mesh.tris[t];
        if (tri.i0 >= nv || tri.i1 >= nv || tri.i2 >= nv) continue;
        bool finite = true;
        for (int a = 0; a < 3; ++a) {
            const float v = (mesh.pos[3 * tri.i0 + a] + mesh.pos[3 * tri.i1 + a] + mesh.pos[3 * tri.i2 + a]) / 3.0f;
            finite = finite && std::isfinite(v);
            c[3 * t + a] = v;
        }
        if (!finite) continue;
        valid[t] = 1;
        for (int a = 0; a < 3; ++a) mean[a] += c[3 * t + a];
        ++n;
    }
    float seed[kLimbMaxPieces][3] = {};
    for (int a = 0; a < 3; ++a) seed[0][a] = n ? static_cast<float>(mean[a] / static_cast<double>(n)) : 0.0f;
    auto dist2 = [&](size_t t, const float* s) {
        const float dx = c[3 * t] - s[0], dy = c[3 * t + 1] - s[1], dz = c[3 * t + 2] - s[2];
        return dx * dx + dy * dy + dz * dz;
    };
    unsigned k_used = 1;
    if (n >= pieces) {
        // seed 0 = the body centre (torso); the others are the extremities, each farthest from all seeds so far
        std::vector<float> nearest(nt, std::numeric_limits<float>::infinity());
        for (unsigned k = 1; k < pieces; ++k) {
            size_t best = nt;
            float best_d = -1.0f;
            for (size_t t = 0; t < nt; ++t) {
                if (!valid[t]) continue;
                nearest[t] = std::min(nearest[t], dist2(t, seed[k - 1]));
                if (nearest[t] > best_d) { best_d = nearest[t]; best = t; }
            }
            if (best == nt || !(best_d > 0.0f)) break;
            for (int a = 0; a < 3; ++a) seed[k][a] = c[3 * best + a];
            k_used = k + 1;
        }
        for (int iter = 0; iter < 6; ++iter) {
            double sum[kLimbMaxPieces][3] = {};
            size_t cnt[kLimbMaxPieces] = {};
            for (size_t t = 0; t < nt; ++t) {
                if (!valid[t]) continue;
                unsigned best = 0;
                float bd = dist2(t, seed[0]);
                for (unsigned k = 1; k < k_used; ++k) {
                    const float d = dist2(t, seed[k]);
                    if (d < bd) { bd = d; best = k; }
                }
                piece[t] = static_cast<uint8_t>(best);
                for (int a = 0; a < 3; ++a) sum[best][a] += c[3 * t + a];
                ++cnt[best];
            }
            for (unsigned k = 0; k < k_used; ++k)
                if (cnt[k]) for (int a = 0; a < 3; ++a) seed[k][a] = static_cast<float>(sum[k][a] / static_cast<double>(cnt[k]));
        }
    }
    if (assign) assign->assign(piece.begin(), piece.end());
    if (centres) {
        for (unsigned k = 0; k < kLimbMaxPieces; ++k) {
            for (int a = 0; a < 3; ++a) centres[k][a] = seed[k < k_used ? k : 0][a];
            centres[k][3] = 0.0f;
        }
        for (size_t t = 0; t < nt; ++t) {
            if (!valid[t]) continue;
            float* ce = centres[piece[t]];
            for (uint32_t i : {mesh.tris[t].i0, mesh.tris[t].i1, mesh.tris[t].i2}) {
                const float dx = mesh.pos[3 * i] - ce[0], dy = mesh.pos[3 * i + 1] - ce[1], dz = mesh.pos[3 * i + 2] - ce[2];
                ce[3] = std::max(ce[3], std::sqrt(dx * dx + dy * dy + dz * dz));
            }
        }
    }
}

std::unique_ptr<Mesh> limb_submesh(const Mesh& mesh, uint8_t code) {
    const unsigned pieces = code >> 4, index = (code & 15u) - 1u;
    if (pieces < 2 || pieces > kLimbMaxPieces || index >= pieces) return nullptr;
    std::vector<uint8_t> assign;
    limb_split(mesh, pieces, &assign, nullptr);
    auto out = std::make_unique<Mesh>();
    out->path = mesh.path; out->mesh_type = mesh.mesh_type; out->complete = mesh.complete; out->notes = mesh.notes;
    out->strips = mesh.strips; out->two_texture_items = mesh.two_texture_items;
    out->model = mesh.model; out->lodrec = mesh.lodrec; out->model_base = mesh.model_base;
    out->pos = mesh.pos; out->uv = mesh.uv; out->uv2 = mesh.uv2; out->nrm = mesh.nrm;
    out->shade = mesh.shade; out->vflags = mesh.vflags; out->lightmaps = mesh.lightmaps;
    for (size_t t = 0; t < mesh.tris.size(); ++t)
        if (assign[t] == index) out->tris.push_back(mesh.tris[t]);
    if (out->tris.empty()) return nullptr;
    return out;
}

void LimbTracker::spawn(const DismemberEvent& ev, const SceneObject& part, float now, uint32_t seed,
                        const float* piece, uint8_t code, const GuestRam& ram, const GroundProbe& ground) {
    if (limbs_.size() >= kMaxLimbs) limbs_.erase(limbs_.begin());
    Limb l;
    l.obj = part;
    l.obj.limb_piece = code;
    // The piece keeps the original part's identity on the death capture, so interpolation carries the body
    // straight from its pose into flight on that frame. It moves to a synthetic node once it is at rest (or
    // earlier if the game reuses the node), where the switch cannot be seen.
    l.synthetic_node = kLimbNodeBase + ((++serial_ & 0x3FFFFFu) << 4);
    l.obj.parent = 0;
    l.obj.alpha_list = -1;
    l.obj.billboard_applied = 0;
    l.obj.billboard = 0;
    for (int k = 0; k < 9; ++k) l.basis[k] = part.world[k];
    // origin = the pivot in world space at death (the object origin for a whole part)
    if (piece) for (int k = 0; k < 3; ++k) l.pivot[k] = piece[k];
    for (int k = 0; k < 3; ++k)
        l.origin[k] = part.world[9 + k] + part.world[k] * l.pivot[0] + part.world[3 + k] * l.pivot[1] + part.world[6 + k] * l.pivot[2];
    for (int k = 0; k < 3; ++k) l.last[k] = part.world[9 + k];
    l.has_last = true;
    l.born = now;

    const float h = ev.height;
    // Direction away from the body centre, pushed along the blow.
    float out[2] = {l.origin[0] - ev.center[0], l.origin[2] - ev.center[2]};
    float ol = std::sqrt(out[0] * out[0] + out[1] * out[1]);
    if (ol < 1e-4f) {
        const float a = rnd(seed) * 6.2831853f;
        out[0] = std::cos(a); out[1] = std::sin(a); ol = 1.0f;
    }
    out[0] /= ol; out[1] /= ol;
    const float push = h * 2.4f * std::clamp(ev.blow.strength, 0.3f, 1.5f) * ev.blow.confidence();
    const float spread = h * (0.9f + 1.5f * rnd(seed));
    // Higher parts (head, arms) pop up more; the lowest parts mostly topple.
    const float rel = std::clamp((l.origin[1] - ev.floor_y) / h, 0.0f, 1.2f);
    const bool explosive = ev.element == 1 || ev.element == 3;
    const float boost = explosive ? 1.5f : 1.0f;
    l.velocity[0] = (out[0] * spread + ev.blow.dir[0] * push) * boost;
    l.velocity[2] = (out[1] * spread + ev.blow.dir[1] * push) * boost;
    l.velocity[1] = h * (0.8f + 2.6f * rel + 0.8f * rnd(seed)) * boost;
    const bool torso = piece && (code & 15u) == 1u;   // piece 0: the heavy trunk slumps rather than flies
    if (torso) for (float& v : l.velocity) v *= 0.4f;
    l.gravity = h * 9.0f;

    float ax[3] = {rnd(seed) - 0.5f, rnd(seed) - 0.5f, rnd(seed) - 0.5f};
    // tumble mostly about a horizontal axis perpendicular to the flight
    ax[0] += -l.velocity[2] * 0.4f / h; ax[2] += l.velocity[0] * 0.4f / h;
    const float al = len3(ax);
    if (al > 1e-5f) for (int k = 0; k < 3; ++k) l.axis[k] = ax[k] / al;
    l.spin = (5.0f + 9.0f * rnd(seed)) * (rnd(seed) < 0.5f ? -1.0f : 1.0f);   // <= 14 rad/s: < 120 deg per logic frame
    if (torso) l.spin *= 0.35f;

    const float scale = len3(&l.basis[0]);
    const float local_r = piece && std::isfinite(piece[3]) && piece[3] > 0.0f ? piece[3] : part.radius;
    const float r = std::isfinite(local_r) ? local_r * (scale > 1e-6f ? scale : 1.0f) : 0.2f * h;
    const float lift = std::clamp(r * 0.22f, 0.02f * h, 0.18f * h);
    // The real floor under where the piece comes down (the creature's own floor without collision data).
    float floor = ev.floor_y;
    GroundHit hit;
    const Ground landed = ground_arc(ground, l.origin, l.velocity, l.origin[1] + 0.5f, [&](float y) {
        return contact(l.origin[1], l.velocity[1], l.gravity, y + lift);
    }, hit);
    if (landed == Ground::kHit) {
        floor = hit.y;
        if (hit.carrier && node_world(ram, hit.carrier, l.carrier_world)) l.carrier = hit.carrier;
    } else if (landed == Ground::kVoid) {
        floor = l.origin[1] - kGroundFallDepth;
        l.falls = true;
    }
    l.rest_y = floor + lift;
    l.t1 = contact(l.origin[1], l.velocity[1], l.gravity, l.rest_y);
    const float vy_contact = l.velocity[1] - l.gravity * l.t1;
    l.bounce_vy = std::max(0.0f, -vy_contact * 0.28f);
    l.t2 = 2.0f * l.bounce_vy / l.gravity;
    if (landed == Ground::kHit) {
        // a bounce that would slide it off the edge or onto another level stops where it lands
        GroundHit rest;
        const float t = l.t1 + l.t2 * l.slide;
        if (ground.probe(l.origin[0] + l.velocity[0] * t, l.origin[2] + l.velocity[2] * t, floor + 0.6f, rest) != Ground::kHit ||
            std::fabs(rest.y - floor) > 0.35f)
            l.slide = 0.0f;
    }
    LimbBleed b;
    b.kind = ev.kind; b.element = ev.element; b.seed = seed ^ 0xB1EEDu;
    b.height = ev.height; b.floor_y = floor;
    b.born = now; b.flight = l.t1; b.settle = l.t1 + l.t2;
    for (int k = 0; k < 3; ++k) { b.origin[k] = l.origin[k]; b.velocity[k] = l.velocity[k]; }
    b.gravity = l.gravity;
    b.rest[0] = l.origin[0] + l.velocity[0] * (l.t1 + l.t2 * l.slide);
    b.rest[1] = l.rest_y;
    b.rest[2] = l.origin[2] + l.velocity[2] * (l.t1 + l.t2 * l.slide);
    b.radius = r;
    bleed_.push_back(b);
    limbs_.push_back(l);
}

Mat34 LimbTracker::pose(const Limb& l, float now) const {
    const float t = std::max(0.0f, now - l.born);
    float p[3], angle;
    if (t < l.t1) {
        for (int k = 0; k < 3; ++k) p[k] = l.origin[k] + l.velocity[k] * t;
        p[1] = l.origin[1] + l.velocity[1] * t - 0.5f * l.gravity * t * t;
        angle = l.spin * t;
    } else {
        const float tb = std::min(t - l.t1, l.t2);
        const float sx = l.velocity[0] * (l.t1 + tb * l.slide), sz = l.velocity[2] * (l.t1 + tb * l.slide);
        p[0] = l.origin[0] + sx;
        p[2] = l.origin[2] + sz;
        p[1] = l.rest_y + l.bounce_vy * tb - 0.5f * l.gravity * tb * tb;
        angle = l.spin * (l.t1 + 0.35f * tb);
    }
    // Rodrigues rotation about the tumble axis, applied to the part's death basis
    const float c = std::cos(angle), s = std::sin(angle), C = 1.0f - c;
    const float x = l.axis[0], y = l.axis[1], z = l.axis[2];
    const float R[9] = {c + x * x * C, x * y * C - z * s, x * z * C + y * s,
                        y * x * C + z * s, c + y * y * C, y * z * C - x * s,
                        z * x * C - y * s, z * y * C + x * s, c + z * z * C};
    Mat34 m{};
    for (int col = 0; col < 3; ++col)
        for (int row = 0; row < 3; ++row)
            m[col * 3 + row] = R[row * 3 + 0] * l.basis[col * 3 + 0] + R[row * 3 + 1] * l.basis[col * 3 + 1] +
                               R[row * 3 + 2] * l.basis[col * 3 + 2];
    // p is where the pivot is: the origin sits at p minus the turned pivot offset
    for (int k = 0; k < 3; ++k)
        m[9 + k] = p[k] - (m[k] * l.pivot[0] + m[3 + k] * l.pivot[1] + m[6 + k] * l.pivot[2]);
    return m;
}

// Pieces lying on a moving floor (a lift, the Sky boat) ride it: the carrier's motion since the previous capture is
// applied rigidly to the closed-form flight (start, velocity, death basis, tumble axis and floor height).
void LimbTracker::carry(const GuestRam& ram) {
    for (Limb& l : limbs_) {
        if (!l.carrier) continue;
        Mat34 now, inv;
        if (!node_world(ram, l.carrier, now) || !affine_inverse(l.carrier_world, inv)) continue;
        const Mat34 d = mat_concat(now, inv);
        const float jump = std::fabs(now[9] - l.carrier_world[9]) + std::fabs(now[10] - l.carrier_world[10]) +
                           std::fabs(now[11] - l.carrier_world[11]);
        l.carrier_world = now;
        if (jump > 8.0f) continue;    // a teleport or a reused node, not carried motion
        float o[3];
        const float rest[3] = {l.origin[0], l.rest_y, l.origin[2]};
        mat_xform(d, rest, o);
        l.rest_y = o[1];
        mat_xform(d, l.origin, o); std::copy_n(o, 3, l.origin);
        mat_xform(d, l.last, o); std::copy_n(o, 3, l.last);
        mat_rotate(d, l.velocity, o); std::copy_n(o, 3, l.velocity);
        mat_rotate(d, l.axis, o);
        const float al = len3(o);
        if (al > 1e-5f) for (int k = 0; k < 3; ++k) l.axis[k] = o[k] / al;
        for (int c = 0; c < 3; ++c) { mat_rotate(d, &l.basis[c * 3], o); std::copy_n(o, 3, &l.basis[c * 3]); }
    }
}

void LimbTracker::apply(const GoreTracker& gore, SceneFrame& f, const GuestRam& ram) {
    if (gore.level_epoch() != epoch_ || !gore.dismembers()) { clear(); epoch_ = gore.level_epoch(); }
    if (!gore.dismembers()) return;
    const float now = f.state.game_time;
    bleed_.clear();
    carry(ram);
    const GroundProbe ground(ram);

    for (const DismemberEvent& ev : gore.dismember_events()) {
        uint32_t seed = 0x6D2B79F5u ^ (ev.kind * 0x9E3779B9u) ^ (ev.slot * 0x85EBCA6Bu) ^
                        static_cast<uint32_t>(now * 1000.0f) ^ serial_;
        if (!seed) seed = 1;
        for (unsigned j = 0; j < ev.count; ++j) {
            for (const SceneObject& o : f.objects) {
                if (((uint64_t(o.generation) << 32) | o.node) != ev.parts[j]) continue;
                const unsigned pieces = ev.splits[j];
                if (pieces >= 2) {
                    // every piece starts under the original identity at the death pose (they all pair with the
                    // whole body of the previous capture, so the cut is seamless at any interpolation phase)
                    for (unsigned k = 0; k < pieces; ++k)
                        spawn(ev, o, now, seed + j * 0x2545F491u + k * 0x9E3779B9u, ev.piece[j][k], limb_piece_code(pieces, k),
                              ram, ground);
                } else {
                    spawn(ev, o, now, seed + j * 0x2545F491u, nullptr, 0, ram, ground);
                }
                severed_.push_back({ev.parts[j], now + 40.0f});
                break;
            }
        }
    }
    severed_.erase(std::remove_if(severed_.begin(), severed_.end(),
                                  [&](const Severed& s) { return now >= s.until; }),
                   severed_.end());
    limbs_.erase(std::remove_if(limbs_.begin(), limbs_.end(),
                                [&](const Limb& l) {
                                    return now - l.born > (l.falls ? l.t1 : l.t1 + l.t2 + kRestLife + kFadeLife);
                                }),
                 limbs_.end());
    if (limbs_.empty() && severed_.empty()) return;

    if (!severed_.empty()) {
        auto cut = [&](const SceneObject& o) {
            const uint64_t id = (uint64_t(o.generation) << 32) | o.node;
            for (const Severed& s : severed_) if (s.identity == id) return true;
            return false;
        };
        f.objects.erase(std::remove_if(f.objects.begin(), f.objects.end(), cut), f.objects.end());
    }
    std::vector<uint32_t> live_nodes;
    live_nodes.reserve(f.objects.size());
    for (const SceneObject& o : f.objects) live_nodes.push_back(o.node);
    std::sort(live_nodes.begin(), live_nodes.end());
    for (Limb& l : limbs_) {
        if (f.objects.size() >= 0xFFF0u) break;
        if (!l.synthetic && (now - l.born > l.t1 + l.t2 + 0.25f ||
                             std::binary_search(live_nodes.begin(), live_nodes.end(), l.obj.node))) {
            l.synthetic = true;
            l.obj.node = l.synthetic_node;
            l.obj.generation = 1;
        }
        SceneObject o = l.obj;
        o.world = pose(l, now);
        const float fade = std::clamp((now - l.born - l.t1 - l.t2 - kRestLife) / kFadeLife, 0.0f, 1.0f);
        if (fade > 0.0f) {
            // alpha = 255 - transparency; flag 0x800 sends it to the game's alpha-sorted pass
            o.transparency = static_cast<int16_t>(std::min(254.0f, std::max(static_cast<float>(o.transparency), fade * 255.0f)));
            o.flags |= 0x800u;
            o.deferred = 1;
        }
        o.mv_raw = mat_concat(f.view.view_matrix, o.world);
        o.model_view = o.mv_raw;
        o.step = l.has_last ? std::sqrt((o.world[9] - l.last[0]) * (o.world[9] - l.last[0]) +
                                        (o.world[10] - l.last[1]) * (o.world[10] - l.last[1]) +
                                        (o.world[11] - l.last[2]) * (o.world[11] - l.last[2])) : -1.0f;
        o.sort_key = alpha_sort_key(o.model_view, o.flags);
        for (int k = 0; k < 3; ++k) l.last[k] = o.world[9 + k];
        l.has_last = true;
        f.objects.push_back(o);
    }
    rebuild_draw_order(f);
}

}  // namespace gdl::scene
