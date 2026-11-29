#pragma once
// Realm-select hub, MOUNTAIN diorama (autoplay realm 2, anchor object 0x7E of model 9): a live volcano.
// Included by scene_realm_hub_fx.h after its helpers (Ctx, layers, rnd, vnoise, smooth01); renderer-only, a pure
// function of game time.
//
// Local frame (units of the hub model), origin = centroid of object 0x7E, y relative to it; right = looking at the
// diorama from the ring centre; out = away from the centre. Measured on a recorded hub (scene record, 2026-11-26):
// crater (0.8, 5.8, 2.45); the painted lava stripe runs down the front of the cone from the crater to y 1 at x 0.6..1.1
// (front surface z 2.3 at the top, 1.85 lower, the foot hump at z -0.2); cone base y -0.5 spans x -4..4.5. The sky ring
// is only 1.5..5.5 units behind the cone, so the plume stays in front of z 2.4 and rises instead of trailing back.

namespace gdl::scene_render::realm_hub {
namespace mountain_fx {

constexpr float kNo = 9.0f;   // no cone surface on this grid point
constexpr int kNX = 19, kNY = 14;
constexpr float kX0 = -4.0f, kY0 = -0.5f, kStep = 0.5f;
// front-most surface z of the cone (object 0x7E, its rock texture) on x = -4..5, y = -0.5..6 (step 0.5)
inline constexpr float kSurf[kNY][kNX] = {
    {0.47f, 0.58f, 0.78f, -0.10f, -0.13f, 0.05f, -1.78f, -1.91f, -1.86f, -1.76f, -0.67f, -0.50f, -0.29f, 0.56f, 0.73f, 0.69f, 0.51f, 0.20f, 0.04f},
    {0.64f, 0.72f, 0.93f, 1.16f, 0.65f, 0.31f, 0.38f, -1.66f, -1.67f, -0.36f, -0.58f, -0.38f, 0.26f, 0.70f, 0.80f, 0.80f, 0.75f, 0.61f, 0.39f},
    {0.82f, 0.87f, 1.09f, 1.32f, 0.89f, 0.47f, 0.57f, 0.66f, 1.08f, 1.38f, -0.47f, -0.26f, 0.40f, 0.77f, 0.87f, 0.91f, 0.86f, 0.81f, kNo},
    {kNo, 1.02f, 1.24f, 1.48f, 1.24f, 0.61f, 0.73f, 0.83f, 1.16f, 1.47f, -0.35f, 0.11f, 0.54f, 0.84f, 0.93f, 1.02f, 0.97f, 0.92f, kNo},
    {kNo, kNo, kNo, kNo, kNo, 0.77f, 0.87f, 0.97f, 1.24f, 1.55f, -0.22f, 0.25f, 0.68f, 0.90f, 1.00f, 1.10f, 1.08f, kNo, kNo},
    {kNo, kNo, kNo, kNo, kNo, 1.01f, 1.01f, 1.10f, 1.33f, 1.64f, 1.87f, 0.39f, 0.82f, 0.97f, 1.07f, 1.16f, kNo, kNo, kNo},
    {kNo, kNo, kNo, kNo, kNo, kNo, 1.14f, 1.22f, 1.41f, 1.73f, 1.95f, 1.87f, 0.94f, 1.04f, 1.26f, kNo, kNo, kNo, kNo},
    {kNo, kNo, kNo, kNo, kNo, kNo, 1.27f, 1.34f, 1.49f, 1.82f, 2.02f, 1.93f, 1.32f, 1.53f, kNo, kNo, kNo, kNo, kNo},
    {kNo, kNo, kNo, kNo, kNo, kNo, kNo, 1.46f, 1.57f, 1.91f, 2.10f, 2.00f, 1.81f, kNo, kNo, kNo, kNo, kNo, kNo},
    {kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, 1.66f, 2.00f, 2.18f, 2.07f, kNo, kNo, kNo, kNo, kNo, kNo, kNo},
    {kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, 2.10f, 2.26f, 2.13f, kNo, kNo, kNo, kNo, kNo, kNo, kNo},
    {kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, 2.19f, 2.33f, 2.20f, kNo, kNo, kNo, kNo, kNo, kNo, kNo},
    {kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, 2.41f, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo},
    {kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo, kNo},
};
// nearest-cell lookup (the grid holds two layers near the foot of the stripe, so no blending across them)
inline float surf_z(float x, float y) {
    const int i = static_cast<int>(std::lround((x - kX0) / kStep)), j = static_cast<int>(std::lround((y - kY0) / kStep));
    if (i < 0 || j < 0 || i >= kNX || j >= kNY) return kNo;
    return kSurf[j][i];
}

// the painted lava stripe (visible surface), crater lip to the foot hump
struct P3 { float x, y, z; };
inline constexpr P3 kStripe[] = {{0.80f, 5.45f, 2.30f}, {0.70f, 5.00f, 2.10f}, {0.62f, 4.60f, 1.98f}, {0.85f, 4.25f, 1.88f},
                                 {1.00f, 3.80f, 1.86f}, {1.05f, 3.30f, 2.00f}, {0.98f, 2.80f, 1.86f}, {0.86f, 2.30f, 1.85f},
                                 {0.92f, 1.95f, -0.15f}, {0.85f, 1.55f, -0.25f}, {0.70f, 1.05f, -0.35f}};
constexpr int kStripeN = sizeof(kStripe) / sizeof(kStripe[0]);
inline P3 stripe_at(float s) {   // s = 0 (crater) .. 1 (foot)
    const float f = std::clamp(s, 0.0f, 1.0f) * (kStripeN - 1);
    const int i = std::min(static_cast<int>(f), kStripeN - 2);
    const float w = f - i;
    const P3 &a = kStripe[i], &b = kStripe[i + 1];
    return {a.x + (b.x - a.x) * w, a.y + (b.y - a.y) * w, a.z + (b.z - a.z) * w};
}

}  // namespace mountain_fx

// Look: black rock and molten orange under a smoky charcoal sky. The painted magenta sky is pushed to a dark ember red
// by a dark ash overlay (behind the cone) and the grade; the realm's light comes from the lava itself (additive layers
// after the grade, so the hot cores stay white-yellow) and from the column of ash boiling out of the crater, which
// climbs straight up through the realm name (dark smoke behind white letters) and spreads downwind to the right of it.
inline void mountain(Ctx& c) {
    using namespace mountain_fx;
    const float t = c.t;
    constexpr float pi = 3.14159265f;
    // eye in the local frame: glows sit a little toward it so the cone does not swallow them
    float eye[3];
    {
        const float d[3] = {c.eye[0] - c.fr.o[0], c.eye[1] - c.fr.o[1], c.eye[2] - c.fr.o[2]};
        eye[0] = d[0] * c.fr.r[0] + d[1] * c.fr.r[1] + d[2] * c.fr.r[2];
        eye[1] = d[1];
        eye[2] = d[0] * c.fr.f[0] + d[1] * c.fr.f[1] + d[2] * c.fr.f[2];
    }
    auto lift = [&](float& x, float& y, float& z, float dist) {
        float d[3] = {eye[0] - x, eye[1] - y, eye[2] - z};
        const float n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) + 1e-4f;
        x += d[0] / n * dist; y += d[1] / n * dist; z += d[2] / n * dist;
    };
    const float crater[3] = {0.80f, 5.85f, 2.20f};
    const size_t first_prim = c.fx.prims.size();

    // ---- big eruption: one every 9 s (+-0.8 s, deterministic), a flash, a burst of ash and a volley of lava bombs
    float erupt = 0.0f, erupt_dt = 99.0f;
    uint32_t erupt_seed = 0;
    {
        const float slot_len = 9.0f;
        const int slot = static_cast<int>(std::floor(t / slot_len));
        for (int s = slot - 1; s <= slot; ++s) {
            const uint32_t ss = static_cast<uint32_t>(s) * 2246822519u + 101u;
            const float at = s * slot_len + 4.9f + rnd(ss, 1) * 1.6f;
            const float dt = t - at;
            if (dt < 0.0f || dt > 4.5f) continue;
            erupt_dt = dt; erupt_seed = ss;
            erupt = std::exp(-dt * 1.8f) * smooth01(0.0f, 0.08f, dt);
        }
    }
    // ---- volcanic lightning inside the ash column: a strike every 3..7 s
    float bolt = 0.0f;
    uint32_t bolt_seed = 0;
    {
        const float slot_len = 5.0f;
        const int slot = static_cast<int>(std::floor(t / slot_len));
        for (int s = slot - 1; s <= slot; ++s) {
            const uint32_t ss = static_cast<uint32_t>(s) * 3266489917u + 7u;
            if (rnd(ss, 9) < 0.25f) continue;
            const float at = s * slot_len + 0.5f + rnd(ss, 1) * 3.8f;
            const float dt = t - at;
            if (dt < 0.0f || dt > 0.6f) continue;
            const float e = std::exp(-dt * 11.0f) + 0.6f * std::exp(-std::fabs(dt - 0.13f) * 35.0f) + 0.35f * std::exp(-std::fabs(dt - 0.29f) * 30.0f);
            if (e > bolt) { bolt = std::min(e, 1.3f); bolt_seed = ss; }
        }
    }
    const float breath = 0.85f + 0.10f * std::sin(t * 1.1f) + 0.08f * vnoise(t * 0.9f, 4401u);   // the lava breathes
    const float heat = breath + 1.2f * erupt;

    // ---- the ash column's path: age u 0..1 -> local position and half size. In the title view the realm name covers
    // everything above the crater (the crater sits just under its lower edge), so a column rising from it would hide
    // behind the letters: the wind lays the plume down the lee side to the right, low over the far ridges, and past
    // the end of the name it towers up beside it to the top of the picture. The painted cloud band right of the cone
    // stands well in front of the sky panel (it hides anything behind it), so the plume comes toward the ring centre.
    auto column_at = [&](float u, float jx, float jy, float jz, float out[4]) {
        const float s1 = smooth01(0.0f, 0.45f, u);              // carried downwind
        const float v2 = std::clamp((u - 0.40f) / 0.60f, 0.0f, 1.0f);   // then towering up
        const float rise = 1.0f - std::pow(1.0f - v2, 1.6f);
        out[0] = crater[0] + 9.2f * s1 + 1.2f * v2 + jx * (0.20f + 1.2f * u);
        out[1] = crater[1] + 0.15f + 0.1f * s1 - 1.7f * s1 * s1 + 6.0f * rise + jy * (0.15f + 0.8f * u);
        out[2] = 0.05f - 8.5f * std::sqrt(s1) - 1.5f * v2 + jz * (0.3f + 0.6f * u);   // in front of an invisible depth-writing card above the crater (z ~0.5..1.4)
        out[3] = 0.26f + 0.75f * std::pow(s1, 0.8f) + 1.35f * v2;
    };

    // ---- sky: a dark ash overcast laid over the painted sky (behind the cone, in front of the sky panel), ember red
    // low down where the volcano lights it, charcoal above; soft-edged wide vertical bands, no flat sheet
    for (int i = 0; i < 13; ++i) {
        const float x = -15.0f + 2.5f * i;
        const float edge = 1.0f - smooth01(9.0f, 15.5f, std::fabs(x - 0.8f));
        const float glow = std::max(0.0f, 1.0f - std::fabs(x - 0.8f) / 9.0f);
        // two stacked bands: the lower behind the cone, the upper (above the summit) nearer, in front of an invisible
        // depth-writing card of the diorama that hides the sky panel between the crater and the title
        for (int layer2 = 0; layer2 < 2; ++layer2) {
            const float xo = x + 1.25f * layer2;
            // right of the cone the painted cloud band stands in front of the sky panel: the bands come forward there
            const float zr = xo > 2.6f ? -7.0f : 3.6f, zu = xo > 2.6f ? -7.0f : 0.35f;
            const float lo[3] = {xo, xo > 2.6f ? 3.2f : 1.5f, zr}, mid[3] = {xo, 6.15f, zr}, mid2[3] = {xo, 6.15f, zu}, hi[3] = {xo, 11.0f, zu};
            // fiery near the volcano (the dark ash column stands out against it), smouldering brown-black up and out
            const float g2 = std::exp(-std::fabs(xo - 1.6f) / 4.0f);   // the sky burns brightest behind the column
            const float cl[4] = {0.62f + 0.25f * glow * heat, 0.16f + 0.05f * glow, 0.03f, (xo > 2.6f ? 0.0f : 0.40f) * edge};   // no hard foot over the ridges
            const float cm[4] = {0.40f + 0.45f * g2 * heat, 0.09f + 0.10f * g2, 0.025f, 0.60f * edge};
            const float ch[4] = {0.05f + 0.30f * g2, 0.022f + 0.05f * g2, 0.02f, 0.85f * edge};
            c.beam(kSkyAlpha, lo, mid, 2.4f, 2.4f, cl, cm);
            c.beam(kSkyAlpha, mid2, hi, 2.3f, 2.4f, cm, ch);
        }
    }
    // the volcano's glow on the smoke-filled sky behind the column (alpha-blended and drawn before the column, which
    // then stands against it as a dark silhouette; an additive glow would wash over the column)
    for (int i = 0; i < 12; ++i) {
        float p[4];
        column_at(0.03f + 0.08f * i, 0.0f, 0.0f, 0.0f, p);
        const float hot = 1.0f - 0.06f * i;
        for (int k = 0; k < 2; ++k)
            c.sprite(kSkyAlpha, p[0], p[1], p[2] + 1.0f, (1.3f + 1.2f * p[3]) * (1.0f - 0.35f * k), (1.0f + 0.9f * p[3]) * (1.0f - 0.35f * k),
                     1.0f, 0.34f + 0.20f * k * hot, 0.05f + 0.06f * k, std::min(1.0f, 0.85f * hot * heat));
    }
    // patch: an invisible card of the diorama just left of the summit hides the far overcast; cover the gap in front
    for (int i = 0; i < 4; ++i) {
        const float a[3] = {-5.2f, 5.85f + 0.16f * i, 0.35f}, b[3] = {0.35f - 0.1f * i, 5.85f + 0.16f * i, 0.35f};
        const float ca[4] = {0.50f, 0.12f, 0.03f, 0.0f}, cb[4] = {0.46f, 0.11f, 0.03f, 0.9f};
        c.beam(kSkyAlpha, a, b, 0.22f, 0.22f, ca, cb);
    }
    // drifting ash clouds either side of the cone, dark crowns, bellies lit by the lava
    for (int i = 0; i < 14; ++i) {
        const float span = 32.0f;
        const float x = -16.0f + std::fmod(rnd(1201, i) * span + t * (0.10f + 0.10f * rnd(1203, i)) + span * 6.0f, span);
        const float y = 3.4f + rnd(1205, i) * 4.4f;
        const float z = (x > 2.0f ? -6.5f : -0.2f) + rnd(1207, i) * 0.4f;   // in front of the upper sky band
        const float hw = 2.6f + rnd(1209, i) * 3.0f, hh = 0.9f + rnd(1211, i) * 0.7f;
        const float edge = smooth01(-16.0f, -11.0f, x) * (1.0f - smooth01(11.0f, 16.0f, x));
        const float side = smooth01(1.8f, 4.0f, std::fabs(x - 0.8f));   // keep the cone itself clear
        const float nearby = std::max(0.0f, 1.0f - std::fabs(x - 0.8f) / 10.0f);
        const float lit = 1.0f + 3.0f * bolt * nearby;
        c.cloud(kSkyAlpha, x, y, z, hw, hh * 1.4f, 0.05f * lit, 0.04f * lit, 0.045f * lit, 0.85f * edge * side, 0.0f, static_cast<uint32_t>(i));
        c.cloud(kSkyAlpha, x, y - hh * 0.55f, z - 0.1f, hw * 0.85f, hh * 0.6f, 0.55f * lit, 0.17f * lit, 0.06f * lit, (0.25f + 0.35f * nearby) * edge * side * heat,
                0.0f, static_cast<uint32_t>(i + 1));
    }

    // ---- black rock: the cone's flanks soot-dark away from the lava channel (soft dabs just in front of the surface)
    for (int j = 1; j < kNY - 1; ++j) {
        for (int i = 1; i < kNX - 1; ++i) {
            const float z0 = kSurf[j][i];
            if (z0 >= kNo || kSurf[j][i - 1] >= kNo || kSurf[j][i + 1] >= kNo || kSurf[j - 1][i] >= kNo || kSurf[j + 1][i] >= kNo) continue;
            float x = kX0 + i * kStep, y = kY0 + j * kStep, z = z0;
            float dmin = 9.0f;   // distance to the lava channel
            for (int k = 0; k < kStripeN; ++k) dmin = std::min(dmin, std::hypot(x - kStripe[k].x, (y - kStripe[k].y) * 0.7f));
            const float a = smooth01(0.30f, 0.9f, dmin);
            if (a < 0.01f) continue;
            lift(x, y, z, 0.10f);
            c.sprite(kSolidAlpha, x, y, z, 0.48f, 0.40f, 0.0f, 0.0f, 0.0f, a, i * 1.3f + j);
            c.sprite(kSolidAlpha, x + 0.12f, y - 0.1f, z, 0.36f, 0.30f, 0.01f, 0.008f, 0.008f, a, j * 0.7f + i);
            c.sprite(kSolidAlpha, x - 0.15f, y + 0.12f, z, 0.30f, 0.26f, 0.0f, 0.0f, 0.0f, a, j + i * 0.4f);
        }
    }

    // ---- ash column: churning billows (procedural cloud puffs), dark grey-black, lit from inside by the lava at its
    // root and by the lightning; the oldest (highest, farthest) drawn first
    {
        struct Puff { float u, x, y, z, hw, a, rot, ember, flash; uint32_t v; };
        constexpr int n = 120;
        std::array<Puff, n> puffs;
        for (int i = 0; i < n; ++i) {
            const float life = 9.0f + 4.0f * rnd(1701, i);
            const float u = std::fmod(t / life + rnd(1703, i), 1.0f);
            Puff& q = puffs[i];
            float p[4];
            column_at(u, rnd(1705, i) - 0.5f + 0.25f * std::sin(t * 0.4f + i), rnd(1715, i) - 0.5f, rnd(1707, i) - 0.5f, p);
            q.u = u; q.x = p[0]; q.y = p[1]; q.z = p[2];
            q.hw = p[3] * (0.75f + 0.5f * rnd(1709, i)) * (1.0f + 0.35f * erupt);
            q.a = smooth01(0.0f, 0.03f, u) * (1.0f - smooth01(0.80f, 1.0f, u));
            q.rot = rnd(1711, i) * 6.28f + t * (0.10f + 0.15f * rnd(1713, i)) * ((i & 1) ? 1.0f : -1.0f);
            q.ember = std::pow(std::max(0.0f, 1.0f - u * 1.8f), 2.0f) * heat;
            q.flash = bolt * std::max(0.0f, 1.0f - std::fabs(u - 0.32f) * 3.0f);
            q.v = static_cast<uint32_t>(i);
        }
        std::sort(puffs.begin(), puffs.end(), [](const Puff& a, const Puff& b) { return a.u > b.u; });
        for (const Puff& q : puffs) {
            const float fr = q.flash, em = q.ember;
            c.cloud(kSkyAlpha, q.x, q.y, q.z, q.hw, q.hw * 0.9f, 0.07f + 0.70f * em + 0.55f * fr, 0.06f + 0.17f * em + 0.50f * fr,
                    0.06f + 0.02f * em + 0.65f * fr, 0.97f * q.a, q.rot, q.v);
            // lava light on the underside of the lower billows (after the grade: stays hot)
            const float belly = 0.26f * std::max(0.0f, 1.0f - q.u * 1.9f) * heat;
            c.sprite(kGlowAdd, q.x, q.y - q.hw * 0.45f, q.z - 0.15f, q.hw * 0.7f, q.hw * 0.28f, 1.0f, 0.30f, 0.05f, belly * q.a);
        }
        // eruption burst: a fast dark cauliflower of ash punching up and out
        if (erupt_dt < 4.5f) {
            for (int i = 0; i < 16; ++i) {
                const float ang = (rnd(erupt_seed, 70 + i) - 0.5f) * 1.9f;
                const float sp = 1.6f + 1.8f * rnd(erupt_seed, 50 + i);
                const float d = sp * (1.0f - std::exp(-erupt_dt * 1.5f)) / 1.5f;
                const float x = crater[0] + std::sin(ang) * d * 1.1f + 0.4f * erupt_dt;
                const float y = crater[1] + 0.3f + std::cos(ang) * d * 1.2f;
                const float hw = 0.5f + 0.75f * erupt_dt;
                const float a = 0.9f * smooth01(0.0f, 0.12f, erupt_dt) * (1.0f - smooth01(2.5f, 4.5f, erupt_dt));
                const float hot = std::exp(-erupt_dt * 1.3f);
                // (soft glow-disc sprites: cloud-texture puffs here blacked out the whole frame, see the report)
                for (int k = 0; k < 2; ++k) c.sprite(kSolidAlpha, x + 0.15f * k, y + 0.1f * k, 0.1f - 0.4f * erupt_dt - 0.05f * k, hw * (1.0f - 0.25f * k), hw * (0.9f - 0.2f * k), 0.10f + 0.75f * hot, 0.08f + 0.22f * hot, 0.07f + 0.04f * hot, a, ang * 3.0f + erupt_dt * 0.3f + k);
            }
        }
    }

    // ---- crater: a white-hot throat and a fierce orange crown; its light floods the summit
    {
        c.sprite(kGlowAdd, crater[0], crater[1] + 0.2f, crater[2] - 1.2f, 3.2f, 2.0f, 1.0f, 0.28f, 0.04f, 0.10f * heat);
        float x = crater[0], y = crater[1] - 0.05f, z = crater[2];
        lift(x, y, z, 0.45f);
        c.sprite(kGlowAdd, x, y + 0.05f, z, 1.15f, 0.55f, 1.0f, 0.36f, 0.05f, 0.40f * heat);
        c.sprite(kGlowAdd, x, y + 0.02f, z, 0.55f, 0.22f, 1.0f, 0.70f, 0.22f, 0.80f * std::min(1.2f, heat));
        c.sprite(kGlowAdd, x, y, z, 0.26f, 0.09f, 1.0f, 0.96f, 0.80f, 1.0f);
        for (int i = 0; i < 8; ++i) {   // fountaining spatter on the rim
            const float a = rnd(1301, i) * 2.0f * pi;
            const float fl = std::max(0.0f, std::sin(t * (3.0f + 2.0f * rnd(1303, i)) + i * 2.1f));
            c.sprite(kGlowAdd, x + std::cos(a) * 0.32f, y + 0.08f + 0.18f * fl, z, 0.06f, 0.06f, 1.0f, 0.85f, 0.50f, fl * fl);
        }
    }

    // ---- the lava channel: a molten river with a white-yellow core, orange body and a red rim, waves of heat running
    // downhill and hot clots riding it; its light spills sideways onto the black slopes
    {
        const int n = 30;
        float prev[3] = {0, 0, 0};
        for (int i = 0; i <= n; ++i) {
            const float s = i / static_cast<float>(n);
            P3 p = stripe_at(s);
            float q[3] = {p.x, p.y, p.z};
            lift(q[0], q[1], q[2], 0.28f);
            if (i > 0) {
                const float sm = (i - 0.5f) / n;
                const float wave = 0.5f + 0.5f * std::sin(sm * 16.0f - t * 1.8f);
                const float cool = 1.0f - 0.45f * sm;
                const float k = cool * breath * (1.0f + 0.6f * erupt);
                const float body[4] = {1.0f, 0.30f + 0.12f * wave, 0.04f, (0.30f + 0.25f * wave) * k};
                const float core[4] = {1.0f, 0.80f + 0.15f * wave, 0.45f + 0.25f * wave, (0.45f + 0.45f * wave) * k};
                const float rim[4] = {0.85f, 0.12f, 0.02f, 0.16f * k};
                c.beam(kGlowAdd, prev, q, 0.28f, 0.28f, rim, rim);
                c.beam(kGlowAdd, prev, q, 0.13f, 0.13f, body, body);
                c.beam(kGlowAdd, prev, q, 0.045f, 0.045f, core, core);
            }
            for (int k = 0; k < 3; ++k) prev[k] = q[k];
        }
        for (int k = 0; k < 7; ++k) {   // hot clots riding the flow
            const float s = std::fmod(t * (0.05f + 0.015f * rnd(1401, k)) + rnd(1403, k), 1.0f);
            P3 p = stripe_at(s);
            float x = p.x, y = p.y, z = p.z;
            lift(x, y, z, 0.34f);
            const float a = std::sin(pi * s) * (1.0f - 0.4f * s);
            c.sprite(kGlowAdd, x, y, z, 0.20f, 0.14f, 1.0f, 0.55f, 0.12f, 0.35f * a);
            c.sprite(kGlowAdd, x, y, z, 0.06f, 0.05f, 1.0f, 0.97f, 0.80f, 0.95f * a);
        }
        // the light it throws on the black rock either side, and on the foothills and forest edge below
        for (int i = 0; i < 9; ++i) {
            const float s = (i + 0.5f) / 9.0f;
            P3 p = stripe_at(s);
            for (int sd = -1; sd <= 1; sd += 2) {
                float x = p.x + sd * 0.55f, y = p.y, z = p.z;
                const float zs = surf_z(x, y);
                if (zs < kNo) z = zs;
                lift(x, y, z, 0.2f);
                c.sprite(kGlowAdd, x, y, z, 0.75f, 0.6f, 1.0f, 0.26f, 0.04f, 0.10f * heat * (1.0f - 0.4f * s));
            }
        }
        for (int i = 0; i < 4; ++i) {
            const float s = 0.62f + 0.12f * i;
            P3 p = stripe_at(s);
            float x = p.x, y = p.y - 0.5f, z = p.z;
            lift(x, y, z, 0.9f);
            c.sprite(kGlowAdd, x, y, z, 1.6f + 0.4f * i, 0.9f, 1.0f, 0.26f, 0.04f, 0.05f * heat);
        }
    }

    // ---- emissive cracks across the cone: veins branching from the channel, hot cores pulsing slowly
    for (int k = 0; k < 22; ++k) {
        const uint32_t ks = 1500u + k;
        const float s0 = 0.04f + 0.66f * rnd(ks, 1);
        P3 p = stripe_at(s0);
        float x = p.x, y = p.y;
        const float side = (k % 2) ? 1.0f : -1.0f;
        const float pulse = 0.40f + 0.60f * smooth01(0.2f, 0.8f, vnoise(t * 0.45f + k * 3.7f, 1601u + k));
        const float a0 = pulse * breath * (1.0f + 0.8f * erupt);
        const int segs = 3 + static_cast<int>(rnd(ks, 2) * 3.0f);
        for (int sgi = 0; sgi < segs; ++sgi) {
            const float ang = (0.25f + 0.9f * rnd(ks, 10 + sgi)) * side + (rnd(ks, 30 + sgi) - 0.5f) * 1.2f;
            const float len = 0.12f + 0.18f * rnd(ks, 20 + sgi);
            const float nx = x + std::sin(ang) * len, ny = y - std::cos(ang) * len * 0.8f;
            const float za = surf_z(x, y), zb = surf_z(nx, ny);
            if (za >= kNo || zb >= kNo) break;
            float a[3] = {x, y, za}, b[3] = {nx, ny, zb};
            lift(a[0], a[1], a[2], 0.14f); lift(b[0], b[1], b[2], 0.14f);
            const float fade = 1.0f - sgi / static_cast<float>(segs + 1), fade2 = fade - 1.0f / (segs + 1);
            const float core[4] = {1.0f, 0.72f, 0.30f, 0.85f * a0 * fade}, core2[4] = {1.0f, 0.62f, 0.22f, 0.85f * a0 * fade2};
            const float glo[4] = {1.0f, 0.20f, 0.03f, 0.22f * a0 * fade}, glo2[4] = {1.0f, 0.20f, 0.03f, 0.22f * a0 * fade2};
            c.beam(kGlowAdd, a, b, 0.022f, 0.016f, core, core2);
            c.beam(kGlowAdd, a, b, 0.12f, 0.10f, glo, glo2);
            x = nx; y = ny;
        }
    }

    // ---- volcanic lightning inside the column
    if (bolt > 0.02f) {
        float bp[4];
        column_at(0.22f + 0.25f * rnd(bolt_seed, 2), 0.0f, 0.0f, 0.0f, bp);
        const float bx = bp[0], by = bp[1], bz = bp[2] - 0.6f;
        c.sprite(kGlowAdd, bx, by, bz, 2.4f, 2.0f, 0.75f, 0.62f, 1.0f, 0.20f * bolt);
        if (bolt > 0.3f) {
            float p[3] = {bx - 0.3f + rnd(bolt_seed, 4) * 0.6f, by + 1.2f, bz - 0.1f};
            const float a = std::min(1.0f, bolt);
            for (int sgi = 0; sgi < 8; ++sgi) {
                float q[3] = {p[0] + (rnd(bolt_seed, 100 + sgi) - 0.5f) * 0.55f, p[1] - 0.22f - rnd(bolt_seed, 200 + sgi) * 0.25f, p[2]};
                const float core[4] = {0.95f, 0.93f, 1.0f, a}, halo[4] = {0.62f, 0.52f, 1.0f, 0.35f * a};
                c.beam(kGlowAdd, p, q, 0.022f, 0.022f, core, core);
                c.beam(kGlowAdd, p, q, 0.16f, 0.16f, halo, halo);
                if (sgi % 3 == 1) {
                    const float br[3] = {q[0] + (rnd(bolt_seed, 300 + sgi) - 0.5f) * 0.9f, q[1] - 0.3f - rnd(bolt_seed, 400 + sgi) * 0.4f, q[2]};
                    const float bc[4] = {0.85f, 0.80f, 1.0f, 0.6f * a}, be[4] = {0.6f, 0.5f, 1.0f, 0.0f};
                    c.beam(kGlowAdd, q, br, 0.018f, 0.005f, bc, be);
                }
                for (int k = 0; k < 3; ++k) p[k] = q[k];
            }
        }
    }

    // ---- lava bombs: glowing rocks lobbed out of the crater on arcs either side of the realm name, trailing fire and
    // smoke, bursting in sparks on the slopes. A steady strombolian stream, and a volley with every big eruption.
    {
        const float g = -6.0f;
        auto bomb = [&](uint32_t sd, int i, float dt, float life, float vx, float vy, float vz, float size) {
            if (dt <= 0.0f || dt > life) return;
            auto at = [&](float tt, float out[3]) {
                out[0] = crater[0] + vx * tt; out[1] = crater[1] + 0.1f + vy * tt + 0.5f * g * tt * tt; out[2] = crater[2] - 0.45f + vz * tt;
            };
            const float fade = 1.0f - smooth01(life - 0.25f, life, dt);
            const float cool = 1.0f - 0.45f * dt / life;
            float prev[3];
            at(std::max(0.0f, dt - 0.45f), prev);
            for (int sgi = 1; sgi <= 5; ++sgi) {   // fiery trail, then a thin smoke trail behind it
                float q[3];
                at(std::max(0.0f, dt - 0.45f + 0.09f * sgi), q);
                const float a0 = 0.13f * (sgi - 1) * fade * cool, a1 = 0.13f * sgi * fade * cool;
                const float ca[4] = {1.0f, 0.30f, 0.04f, a0}, cb[4] = {1.0f, 0.55f, 0.15f, a1};
                c.beam(kGlowAdd, prev, q, 0.012f * sgi * size, 0.012f * (sgi + 1) * size, ca, cb);
                if (sgi <= 3) c.sprite(kSolidAlpha, prev[0], prev[1] + 0.03f, prev[2] + 0.05f, 0.07f * size * (4 - sgi), 0.07f * size * (4 - sgi), 0.09f, 0.07f, 0.07f,
                                       0.35f * fade * (sgi / 3.0f), static_cast<float>(i + sgi));
                for (int k = 0; k < 3; ++k) prev[k] = q[k];
            }
            float p[3];
            at(dt, p);
            c.sprite(kGlowAdd, p[0], p[1], p[2], 0.30f * size, 0.30f * size, 1.0f, 0.38f, 0.06f, 0.45f * fade * cool);
            c.sprite(kGlowAdd, p[0], p[1], p[2], 0.085f * size, 0.085f * size, 1.0f, 0.88f, 0.55f, fade);
            c.sprite(kGlowAdd, p[0], p[1], p[2], 0.04f * size, 0.04f * size, 1.0f, 1.0f, 0.95f, fade * cool);
            (void)sd;
        };
        for (int i = 0; i < 12; ++i) {
            const uint32_t sd = 2201u + i;
            const float life = 1.6f + 0.9f * rnd(sd, 1);
            const float period = life + 0.6f + 1.8f * rnd(sd, 2);
            const float ph = std::fmod(t + rnd(sd, 3) * period, period);
            const uint32_t cyc = static_cast<uint32_t>(std::floor((t + rnd(sd, 3) * period) / period));
            const float side = (i & 1) ? 1.0f : -1.0f;
            const float vx = side * (0.8f + 2.4f * rnd(sd * 31u + cyc, 4)), vy = 3.4f + 1.6f * rnd(sd * 31u + cyc, 5);
            bomb(sd, i, ph, life, vx, vy, -0.3f - 0.6f * rnd(sd, 6), 0.8f + 0.4f * rnd(sd, 7));
        }
        if (erupt_dt < 4.5f) {
            for (int i = 0; i < 20; ++i) {
                const float vx = (rnd(erupt_seed, 500 + i) - 0.5f) * 8.0f, vy = 3.8f + rnd(erupt_seed, 520 + i) * 2.4f, vz = -0.4f - rnd(erupt_seed, 540 + i) * 1.2f;
                const float life = 1.7f + rnd(erupt_seed, 560 + i) * 1.1f;
                bomb(erupt_seed, i, erupt_dt - 0.04f * (i % 5), life, vx, vy, vz, 1.0f + 0.5f * rnd(erupt_seed, 580 + i));
            }
            // the flash at the crater lights the summit and the underside of the column
            c.sprite(kGlowAdd, crater[0], crater[1] + 0.6f, crater[2] - 1.6f, 5.0f, 3.4f, 1.0f, 0.40f, 0.08f, 0.30f * erupt);
            float x = crater[0], y = crater[1] + 0.15f, z = crater[2];
            lift(x, y, z, 0.5f);
            c.sprite(kGlowAdd, x, y, z, 1.2f, 0.8f, 1.0f, 0.80f, 0.45f, 0.75f * erupt);
            c.sprite(kGlowAdd, x, y, z, 0.45f, 0.30f, 1.0f, 1.0f, 0.95f, 0.9f * erupt);
        }
    }

    // ---- sparks: fast streaks spat from the crater, and embers drifting up off the lava
    for (int i = 0; i < 80; ++i) {
        const float life = 1.4f + 1.8f * rnd(1801, i);
        const float tt = std::fmod(t + rnd(1803, i) * life, life);
        const float u = tt / life;
        const float vx = (rnd(1805, i) - 0.45f) * 2.6f, vy = 2.4f + 2.6f * rnd(1807, i);
        float p[3] = {crater[0] + (rnd(1809, i) - 0.5f) * 0.5f + vx * tt, crater[1] + 0.1f + vy * tt - 2.2f * tt * tt, crater[2] - 0.35f - 0.3f * tt};
        float q[3] = {p[0] - vx * 0.05f, p[1] - (vy - 4.4f * tt) * 0.05f, p[2]};
        const float a = std::sin(pi * u) * (0.6f + 0.4f * std::sin(t * 13.0f + i * 2.0f)) * (0.8f + 0.6f * erupt);
        const float ca[4] = {1.0f, 0.88f, 0.55f, a}, cb[4] = {1.0f, 0.40f, 0.06f, 0.0f};
        c.beam(kGlowAdd, p, q, 0.022f, 0.008f, ca, cb);
    }
    for (int i = 0; i < 60; ++i) {
        const float life = 5.0f + 5.0f * rnd(1901, i);
        const float u = std::fmod(t / life + rnd(1903, i), 1.0f);
        const float s0 = rnd(1905, i);
        P3 p = stripe_at(s0 * 0.9f);
        const float x = p.x + (rnd(1907, i) - 0.5f) * 3.0f + 1.8f * u + 0.3f * std::sin(t * 0.8f + i);
        const float y = p.y + u * 6.5f;
        const float z = std::min(p.z, 1.5f) - 0.6f - rnd(1909, i) * 1.5f;
        const float a = std::sin(pi * u) * (0.55f + 0.45f * std::sin(t * 9.0f + i * 3.0f));
        c.sprite(kGlowAdd, x, y, z, 0.045f, 0.045f, 1.0f, 0.62f + 0.25f * rnd(1911, i), 0.18f, a);
        c.sprite(kGlowAdd, x, y, z, 0.16f, 0.16f, 1.0f, 0.30f, 0.05f, 0.12f * a);
    }

    // ---- ash flecks settling over the diorama
    for (int i = 0; i < 34; ++i) {
        const float life = 9.0f + 6.0f * rnd(2001, i);
        const float u = std::fmod(t / life + rnd(2003, i), 1.0f);
        const float x = -8.0f + rnd(2005, i) * 18.0f + 2.0f * u + 0.3f * std::sin(t * 1.3f + i * 2.0f);
        const float y = 9.0f - u * 10.0f;
        const float z = -6.0f + rnd(2007, i) * 7.0f;
        const float a = 0.75f * smooth01(0.0f, 0.1f, u) * (1.0f - smooth01(0.85f, 1.0f, u));
        c.sprite(kSolidAlpha, x, y, z, 0.035f, 0.028f, 0.10f, 0.09f, 0.09f, a, t * 2.0f + i);
    }

    // ---- low volcanic smoke creeping over the foothills, dark, only warmed near the lava (no full-frame veil)
    for (int i = 0; i < 16; ++i) {
        const float span = 20.0f;
        const float x = -10.0f + std::fmod(rnd(2101, i) * span + t * (0.10f + 0.08f * rnd(2103, i)) * ((i & 1) ? 1.0f : -0.8f) + span * 5.0f, span);
        const float z = -9.0f + rnd(2105, i) * 9.0f;
        const float y = -2.4f + 1.0f * rnd(2107, i) + 0.15f * std::sin(t * 0.3f + i);
        const float edge = smooth01(-10.0f, -7.0f, x) * (1.0f - smooth01(7.0f, 10.0f, x));
        const float warm = std::max(0.0f, 1.0f - std::fabs(x - 0.9f) / 5.0f);
        const float hw = 2.5f + 2.0f * rnd(2109, i), hh = 0.6f + 0.4f * rnd(2111, i);
        c.sprite(kFogAlpha, x, y, z, hw, hh, 0.07f + 0.30f * warm * heat, 0.05f + 0.06f * warm, 0.05f, (0.30f + 0.15f * rnd(2113, i)) * edge);
    }

    // ---- heat haze: the air shimmers over the crater, the lava channel and the column's root
    {
        for (int i = 0; i < 5; ++i) {
            const float ph = std::fmod(t * 0.45f + i * 0.21f, 1.0f);
            c.sprite(kHaze, crater[0] + 0.15f * i - 0.2f, crater[1] + 0.7f + 0.7f * i, crater[2] - 0.6f, 0.9f + 0.3f * i, 0.8f + 0.25f * i,
                     0.55f + 0.25f * erupt, ph, 0.4f + 0.1f * i, 0.85f);
        }
        for (int i = 0; i < 8; ++i) {
            const float s = (i + 0.5f) / 8.0f;
            P3 p = stripe_at(s);
            float x = p.x, y = p.y + 0.45f, z = p.z;
            lift(x, y, z, 0.6f);
            c.sprite(kHaze, x, y, z, 0.7f, 0.75f, 0.22f, std::fmod(t * 0.5f + i * 0.37f, 1.0f), 0.7f, 0.7f);
        }
    }

    // ---- grade: magenta and violet pulled to ember red and charcoal, a smoky dark rim; eruptions and lightning lift it
    const float up = 0.10f * erupt + 0.06f * bolt;
    const float cen[3] = {1.00f, 0.60f + up, 0.26f + up}, edg[3] = {0.30f + up * 2.0f, 0.10f + up, 0.05f + up};
    set_grade(c, cen, edg);
    // alpha-blended layers are premultiplied (one, 1 - alpha): an alpha above 1 subtracts the picture and a negative
    // pixel spreads through the bloom (black frame), so the heat-driven alphas are capped here
    for (size_t k = first_prim; k < c.fx.prims.size(); ++k) {
        Prim& p = c.fx.prims[k];
        if (p.layer == kGlowAdd || p.layer == kSkyAdd || p.layer == kHeat || p.layer == kHaze) continue;
        p.rgba[0][3] = std::min(p.rgba[0][3], 1.0f);
        p.rgba[1][3] = std::min(p.rgba[1][3], 1.0f);
    }
}

}  // namespace gdl::scene_render::realm_hub
