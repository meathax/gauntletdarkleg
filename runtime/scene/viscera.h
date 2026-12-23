#pragma once
#include "gore_ground.h"
#include "gore_motion.h"
#include "limb_anatomy.h"

namespace gdl::scene {
struct VisceraPose {
    using P = std::array<float, 3>;
    P head, chest, abdomen, legs[2];
    float cm, head_cm, yaw;
    bool horizontal;
    P eye(float side) const {
        const float ratio = head_cm / cm;
        return offset(head, side * 3.2f * ratio, -2 * ratio, 7 * ratio);
    }
    P offset(P p, float side, float up, float front) const {
        p[0] += cm * (side * std::cos(yaw) + front * std::sin(yaw));
        p[1] += cm * up;
        p[2] += cm * (front * std::cos(yaw) - side * std::sin(yaw));
        return p;
    }
    VisceraPose(unsigned kind, const float pos[3], float h, float facing, std::span<const LimbPieceIn> parts,
                const float center[3], uint16_t hint) {
        const auto plan = limb_kind_info(kind).plan;
        horizontal = plan == LimbBodyPlan::kQuadruped || plan == LimbBodyPlan::kSerpent ||
                     plan == LimbBodyPlan::kArachnid;
        yaw = facing;
        cm = h / 175 * (plan == LimbBodyPlan::kSerpent ? .78f : horizontal ? 1.55f : 1.f);
        head_cm = cm;
        P base{pos[0], pos[1], pos[2]};
        chest = offset(base, 0, horizontal ? 65 : 123, horizontal ? 21 : 0);
        head = offset(base, 0, horizontal ? 86 : 163, horizontal ? 69 : 0);
        abdomen = offset(base, 0, horizontal ? 62 : 95, horizontal ? -17 : 0);
        for (int i = 0; i < 2; ++i)
            legs[i] = offset(base, i ? 10 : -10, horizontal ? 33 : 67, horizontal ? -29 : 0);
        if (parts.size() < 2)
            return;
        std::vector<LimbRole> roles(parts.size());
        auto cls = limb_classify(kind, parts.data(), parts.size(), pos[1], h, center, roles.data(), hint);
        if (!cls.reliable)
            return;
        bool skull = false, lower = false, upper = false;
        float width = 0, depth = 0, skull_width = 0;
        for (size_t i = 0; i < parts.size(); ++i) {
            const auto &part = parts[i];
            P p{part.com[0], part.com[1], part.com[2]};
            // An airborne part can be well above the guest floor. Dimensions are independent of translation.
            if (roles[i] == LimbRole::kHead)
                skull_width = 2 * part.ext[1];
            if (roles[i] == LimbRole::kUpperTorso || roles[i] == LimbRole::kTorso) {
                width = part.ext[1] * 2;
                depth = part.ext[2] * 2;
            }
            if (std::hypot(p[0] - pos[0], p[2] - pos[2]) > h * 2 || p[1] < pos[1] - .1f * h || p[1] > pos[1] + 2.f * h)
                continue;
            switch (roles[i]) {
            case LimbRole::kHead:
                head = p;
                skull = true;
                break;
            case LimbRole::kUpperTorso:
            case LimbRole::kTorso:
                chest = p;
                upper = true;
                break;
            case LimbRole::kLowerTorso:
                abdomen = p;
                lower = true;
                break;
            case LimbRole::kLeg: {
                const float side = (p[0] - pos[0]) * std::cos(yaw) - (p[2] - pos[2]) * std::sin(yaw);
                if (p[1] > pos[1] + .2f * h)
                    legs[side > 0] = p;
                break;
            }
            default:
                break;
            }
        }
        if (width > 0) {
            cm *= std::clamp(width / (cm * 34), .72f, 1.32f);
            // The exported rib cage is 29 cm wide and 20 cm deep. Leave room for skin.
            cm = std::min(cm, width / 32);
            if (depth > 0) cm = std::min(cm, depth / 22);
        }
        head_cm = skull_width > 0 ? std::min(cm, skull_width / 17) : cm;
        if (horizontal && skull && upper)
            yaw = std::atan2(head[0] - chest[0], head[2] - chest[2]);
        if (upper && !lower)
            abdomen = offset(chest, 0, horizontal ? -3 : -25, horizontal ? -36 : 0);
        if (upper && !skull)
            head = offset(chest, 0, horizontal ? 20 : 37, horizontal ? 43 : 0);
    }
};

// Fixed-step position-based dynamics. Every step is solved once, so rewind and interpolation
// sample the same contacts. Individual links keep their own floor, friction and inertia.
inline std::shared_ptr<BowelTrack> launch_bowel(const GoreFragment &f) {
    auto track = std::make_shared<BowelTrack>();
    constexpr int n = BowelTrack::nodes;
    constexpr float dt = 1.f / BowelTrack::hz;
    const float cm = std::abs(f.cm), radius = 1.55f * cm;
    static constexpr short rest[][3] = {
#include "bowel_rest.inl"
    };
    static_assert(std::size(rest) == n);
    auto &[p, last, length, floors, probe_x, probe_z, settled] = track->solver;
    length[0] = 0;
    const float sn = std::sin(f.rotation[1]), cs = std::cos(f.rotation[1]);
    for (int i = 0; i < n; ++i) {
        float x = rest[i][0] * .01f * cm, y = rest[i][2] * .01f * cm, z = rest[i][1] * .01f * cm;
        if (f.rotation[0] > 1) {
            std::swap(y, z);
            y = -y;
        }
        p[i] = {cs * x + sn * z, y, cs * z - sn * x};
        if (i)
            length[i] = std::hypot(p[i][0] - p[i - 1][0], p[i][1] - p[i - 1][1], p[i][2] - p[i - 1][2]);
        float u = i / float(n - 1);
        for (int k = 0; k < 3; ++k) {
            float v = f.velocity[k] * (.32f + u * 1.25f) + cm * 110 * std::sin(i * .17f + 2 * k);
            last[i][k] = p[i][k] - dt * v;
        }
        floors[i] = f.floor_y - f.origin[1] + radius;
        probe_x[i] = probe_z[i] = 1e8f;
    }
    track->data[0] = p;
    track->count.store(1, std::memory_order_release);
    return track;
}

// Solves until `wanted` frames exist or the line has come to rest. `f` is the fragment as it is now: on a moving
// platform its origin has moved with the floor the links are tested against.
inline void advance_bowel(BowelTrack &track, const GoreFragment &f, const GroundProbe *ground, unsigned wanted) {
    constexpr int n = BowelTrack::nodes;
    constexpr float dt = 1.f / BowelTrack::hz;
    const float cm = std::abs(f.cm), radius = 1.55f * cm;
    auto &[p, last, length, floors, probe_x, probe_z, settled] = track.solver;
    wanted = std::min(wanted, BowelTrack::capacity);
    for (unsigned done = track.count.load(std::memory_order_relaxed); done < wanted && !settled; ++done) {
        for (int i = 0; i < n; ++i) {
            auto old = p[i];
            bool contact = old[1] <= floors[i] + .0001f;
            for (int k = 0; k < 3; ++k)
                p[i][k] += (old[k] - last[i][k]) * (contact ? .868f : .997f);
            last[i] = old;
            p[i][1] -= f.gravity * dt * dt;
            if (ground && ground->valid() && p[i][1] < .1f &&
                std::hypot(p[i][0] - probe_x[i], p[i][2] - probe_z[i]) > radius) {
                probe_x[i] = p[i][0];
                probe_z[i] = p[i][2];
                GroundHit hit;
                auto g = ground->probe(f.origin[0] + p[i][0], f.origin[2] + p[i][2], f.origin[1] + .5f, hit);
                if (g == Ground::kHit)
                    floors[i] = hit.y - f.origin[1] + radius;
                if (g == Ground::kVoid)
                    floors[i] = -kGroundFallDepth;
            }
        }
        // Separate non-adjacent folds so loops can pile up on contact.
        for (int i = 2; i < n; ++i)
            for (int j = 0; j < i - 1; ++j) {
                float dx = p[i][0] - p[j][0], dy = p[i][1] - p[j][1], dz = p[i][2] - p[j][2];
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 >= 4 * radius * radius || d2 < 1.e-12f)
                    continue;
                float w = radius / std::sqrt(d2) - .5f;
                for (int k = 0; k < 3; ++k) {
                    float d = (p[i][k] - p[j][k]) * w;
                    p[i][k] += d;
                    p[j][k] -= d;
                }
            }
        for (int iter = 0; iter < 8; ++iter) {
            for (int j = 1; j < n; ++j) {
                int i = iter % 2 ? n - j : j;
                auto &a = p[i - 1];
                auto &b = p[i];
                float x = b[0] - a[0], y = b[1] - a[1], z = b[2] - a[2];
                float w = .5f * (1 - length[i] / std::max(.00001f, std::sqrt(x * x + y * y + z * z)));
                for (int k = 0; k < 3; ++k) {
                    float d = (b[k] - a[k]) * w;
                    a[k] += d;
                    b[k] -= d;
                }
            }
            for (int i = 0; i < n; ++i)
                p[i][1] = std::max(p[i][1], floors[i]);
        }
        float motion = 0;
        for (int i = 0; i < n; ++i)
            for (int k = 0; k < 3; ++k)
                motion = std::max(motion, std::abs(p[i][k] - last[i][k]));
        track.data[done] = p;
        track.count.store(done + 1, std::memory_order_release);
        settled = motion < .025f * cm || done + 1 == BowelTrack::capacity;
    }
}
} // namespace gdl::scene
