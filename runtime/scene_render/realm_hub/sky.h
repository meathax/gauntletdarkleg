#pragma once
// Realm-select hub: SKY diorama (autoplay realm 11). Included by scene_realm_hub_fx.h after Ctx/helpers.
//
// Local frame as for the castle (x right, y up, z out; this diorama reaches to z 9 (the ship), the painted ring is further
// out here; camera about 48 units in front). Effects: a clear saturated blue sky dome, a crisp sun, sunlit cumulus with
// shadowed bases and warm rims behind the ship and as a cloud sea below, glowing balloon burners, streamers on the rigging,
// wind streaks, drifting feathers, gliding gulls, sunlit motes, clean blue grade.

namespace gdl::scene_render::realm_hub::sky_hub {

struct Burner { float x, y, z, size; };
// Measured on the diorama (hub frames, see build/agent_hub_sky); local units.
inline constexpr Burner kBurners[] = {{-3.82f, 4.0f, 0.5f, 1.0f}, {8.40f, 4.25f, 3.45f, 1.0f}, {-8.25f, 6.3f, 8.4f, 0.7f}, {-0.77f, 3.65f, 9.2f, 0.4f}};
struct Mast { float x, y, z, h; };
inline constexpr Mast kMasts[] = {{2.19f, 7.1f, 9.0f, 0.4f}, {3.34f, 7.35f, 9.0f, 0.4f}, {4.62f, 6.6f, 9.0f, 0.4f}};
inline constexpr float kBase = -3.5f;   // the ring floor (farm fields) under the sky diorama

inline void build(Ctx& c) {
    const float t = c.t;
    constexpr float pi = 3.14159265f;

    // ---- clear high sky: a saturated blue dome over the whole view, deep at the zenith, paler at the horizon (replaces the
    //      painted stormy backdrop). Flat-colour strips sampled at the glow disc's centre cover at the requested alpha; they
    //      sit on a curve round the hub centre (local z -29) far enough behind the ship (z 9) at the centre and in front of
    //      the painted ring at the sides; every strip reaches past kSpillFar, so neighbours never show it.
    for (int j = 0; j < 20; ++j) {
        const float y0 = -2.0f + 0.95f * j, y1 = y0 + 0.95f;
        const float u = (j + 0.5f) / 20.0f;
        const float h = smooth01(0.0f, 1.0f, u);
        const float col[4] = {0.36f - 0.33f * h, 0.66f - 0.44f * h, 1.00f - 0.22f * h, std::min(0.96f, 0.86f + 0.20f * h)};
        for (int i = 0; i < 12; ++i) {
            const float a0 = -1.45f + 2.9f * i / 12.0f, a1 = a0 + 2.9f / 12.0f;
            const float r0 = 43.0f - 11.5f * smooth01(0.0f, 0.62f, std::fabs(a0)), r1 = 43.0f - 11.5f * smooth01(0.0f, 0.62f, std::fabs(a1));
            const float x0 = r0 * std::sin(a0), z0 = r0 * std::cos(a0) - 29.0f, x1 = r1 * std::sin(a1), z1 = r1 * std::cos(a1) - 29.0f;
            float p00[3], p10[3], p11[3], p01[3];
            c.fr.at(x0, y0, z0, p00); c.fr.at(x1, y0, z1, p10); c.fr.at(x1, y1, z1, p11); c.fr.at(x0, y1, z0, p01);
            c.tri_world(kSkyAlpha, p00, p11, p10, col);
            c.tri_world(kSkyAlpha, p00, p01, p11, col);
        }
    }

    // ---- the sun, high to the right of the title: white-hot disc, tight corona, a crisp star of short rays
    const float sun[3] = {10.0f, 6.6f, 13.0f};
    const float pulse = 0.95f + 0.05f * std::sin(t * 0.5f);
    {
        c.sprite(kSkyAdd, sun[0], sun[1], sun[2], 14.0f, 12.0f, 1.0f, 0.86f, 0.55f, 0.10f * pulse);   // warm sky glow round it
        c.sprite(kSkyAdd, sun[0], sun[1], sun[2], 4.2f, 4.2f, 1.0f, 0.92f, 0.70f, 0.38f * pulse);
        c.sprite(kSkyAdd, sun[0], sun[1], sun[2], 1.6f, 1.6f, 1.0f, 0.98f, 0.88f, 1.0f);
        c.sprite(kSkyAdd, sun[0], sun[1], sun[2], 1.05f, 1.05f, 1.0f, 1.0f, 1.0f, 1.0f);
        c.sprite(kSkyAdd, sun[0], sun[1], sun[2], 0.75f, 0.75f, 1.0f, 1.0f, 1.0f, 1.0f);
        const int rays = 16;
        for (int i = 0; i < rays; ++i) {
            const float ang = 2.0f * pi * i / rays + 0.03f * t;
            const float len = (i % 2 ? 2.4f : 4.2f) * (0.85f + 0.15f * std::sin(t * 0.9f + i * 1.3f));
            const float end[3] = {sun[0] + std::sin(ang) * len, sun[1] + std::cos(ang) * len, sun[2] - 0.05f};
            const float ca[4] = {1.0f, 0.97f, 0.85f, 0.55f * pulse}, cb[4] = {1.0f, 0.90f, 0.65f, 0.0f};
            c.beam(kSkyAdd, sun, end, 0.10f, 0.02f, ca, cb);
        }
    }

    // ---- cumulus: puffs of the procedural cloud texture. Each cloud: a flat blue-grey shadowed base, sunlit white
    //      domes stacked on it, a warm rim on the sun side (additive), so every cloud has shape, light and shadow
    auto cumulus = [&](uint8_t layer, float x, float y, float z, float w, float a, uint32_t sd) {
        const float dx = sun[0] - x, dy = sun[1] - y;
        const float dl = std::sqrt(dx * dx + dy * dy) + 1e-3f;
        const float sx = dx / dl, sy = dy / dl;
        const float lit = std::max(0.0f, 1.0f - dl / 26.0f);
        // shadowed underside
        for (int l = 0; l < 3; ++l) {
            const float lx = x + (l - 1) * w * 0.62f + (rnd(sd, l) - 0.5f) * w * 0.2f;
            c.vol_cloud(layer, lx, y - 0.12f * w, z, w * 0.64f, w * 0.34f, 0.64f, 0.72f, 0.90f, a * 0.95f, 0.0f, sd + static_cast<uint32_t>(l * 13));
        }
        // sunlit domes (higher and brighter towards the middle)
        for (int l = 0; l < 4; ++l) {
            const float f = (l - 1.5f) / 1.5f;
            const float lx = x + f * w * 0.55f + (rnd(sd, l + 8) - 0.5f) * w * 0.15f;
            const float ly = y + w * (0.22f + 0.20f * (1.0f - f * f)) + rnd(sd, l + 16) * w * 0.08f;
            const float lr = w * (0.38f + 0.16f * (1.0f - f * f) + 0.08f * rnd(sd, l + 24));
            const float sh = 1.0f;
            const uint32_t v = sd + static_cast<uint32_t>(l * 29 + 7);
            c.vol_cloud(layer, lx, ly, z - 0.04f - 0.01f * l, lr, lr * 0.84f, sh, sh, sh * 0.98f, a, (rnd(sd, l + 48) - 0.5f) * 0.35f, v);
            // a second, slightly smaller puff of another seed fills the billows so the dome reads solid
            c.vol_cloud(layer, lx + 0.05f * lr, ly + 0.06f * lr, z - 0.045f - 0.01f * l, lr * 0.86f, lr * 0.74f, sh, sh, sh * 0.98f, a, 0.45f, v + 17u);
            // warm rim light on the sun-facing edge of the dome
            c.vol_cloud(kSkyAdd, lx + sx * lr * 0.10f, ly + sy * lr * 0.10f, z - 0.10f, lr * 0.96f, lr * 0.82f, 1.0f, 0.88f, 0.62f,
                        a * (0.10f + 0.28f * lit), 0.0f, v + 31u);
        }
    };
    {
        // high sunlit cirrus mist streaks drifting across the deep blue zenith
        for (int i = 0; i < 8; ++i) {
            const float span = 44.0f;
            const float x = -22.0f + std::fmod(rnd(2091, i) * span - t * (0.14f + 0.08f * rnd(2093, i)) + span * 10.0f, span);
            const float y = 6.0f + rnd(2095, i) * 6.5f;
            const float z = 12.2f + rnd(2097, i) * 1.2f;
            const float edge = smooth01(-22.0f, -15.0f, x) * (1.0f - smooth01(15.0f, 22.0f, x));
            c.mist(kSkyAlpha, x, y, z, 5.5f + 3.5f * rnd(2099, i), 0.85f + 0.45f * rnd(2100, i),
                   0.98f, 0.98f, 1.0f, 0.34f * edge, 0.04f * std::sin(i), static_cast<uint32_t>(10 + i * 13));
        }
        // towering clouds behind the ship, drifting slowly left (hard depth test: the ship and balloons stay in front)
        for (int i = 0; i < 9; ++i) {
            const float span = 44.0f;
            const float x = -22.0f + std::fmod(rnd(2101, i) * span - t * (0.20f + 0.12f * rnd(2103, i)) + span * 20.0f, span);
            const float y = -0.5f + rnd(2105, i) * 5.0f;
            const float z = 11.0f + rnd(2107, i) * 1.5f;
            const float edge = smooth01(-22.0f, -15.0f, x) * (1.0f - smooth01(15.0f, 22.0f, x));
            cumulus(kSkyAlpha, x, y, z, 3.0f + 2.4f * rnd(2109, i), 1.0f * edge, 2111u + i * 37u);
        }
        // a sea of cumulus tops along the horizon far beyond the ship (the hub floor sinks into it), sunlit, drifting
        for (int i = 0; i < 14; ++i) {
            const float span = 46.0f;
            const float x = -23.0f + std::fmod(rnd(2121, i) * span - t * (0.10f + 0.05f * rnd(2123, i)) + span * 20.0f, span);
            const float y = -1.3f + 0.9f * rnd(2127, i);
            const float z = 12.6f + 0.6f * rnd(2129, i);
            const float edge = smooth01(-23.0f, -16.0f, x) * (1.0f - smooth01(16.0f, 23.0f, x));
            cumulus(kSkyAlpha, x, y, z, 2.2f + 1.6f * rnd(2125, i), 1.0f * edge, 2131u + i * 41u);
        }
        // living drifting cloud wisps floating gently past and beneath the airship & balloons (depth-feathered)
        for (int i = 0; i < 14; ++i) {
            const float span = 34.0f;
            const float x = -17.0f + std::fmod(rnd(2141, i) * span - t * (0.26f + 0.18f * rnd(2143, i)) + span * 12.0f, span);
            const float edge = smooth01(-17.0f, -11.5f, x) * (1.0f - smooth01(11.5f, 17.0f, x));
            const bool lower = (i < 9);
            const float y = lower ? (-2.6f + rnd(2145, i) * 3.0f) : (2.2f + rnd(2145, i) * 4.8f);
            const float z = lower ? (-3.0f + rnd(2147, i) * 10.5f) : (1.5f + rnd(2147, i) * 6.5f);
            const float breathe = 0.72f + 0.28f * std::sin(t * 0.24f + i * 1.7f);
            const float a = (lower ? 0.44f : 0.26f) * edge * breathe;
            c.mist(kFogAlpha, x, y, z, 3.8f + 2.8f * rnd(2149, i), 0.85f + 0.52f * rnd(2151, i),
                   0.98f, 0.99f, 1.0f, a, 0.03f * std::sin(i * 1.9f), static_cast<uint32_t>(70 + i * 11));
        }
    }


    // ---- gulls gliding in wide arcs, occasional slow flaps
    for (int i = 0; i < 9; ++i) {
        const float rr = 6.0f + rnd(2201, i) * 8.0f;
        const float sp = (0.16f + rnd(2203, i) * 0.14f) * (i % 2 ? -1.0f : 1.0f);
        const float ph = rnd(2205, i) * 2.0f * pi + t * sp;
        const float cy = 2.0f + rnd(2207, i) * 7.0f + 0.8f * std::sin(t * 0.5f + i);
        const float cx = std::cos(ph) * rr, cz = -2.0f + std::sin(ph) * rr * 0.6f;
        float body[3];
        c.fr.at(cx, cy, cz, body);
        const float dx = -std::sin(ph) * sp, dz = std::cos(ph) * sp * 0.6f;
        const float n = std::sqrt(dx * dx + dz * dz) + 1e-4f;
        float wing[3], up[3], fw[3];
        for (int k = 0; k < 3; ++k) { wing[k] = (c.fr.f[k] * dx - c.fr.r[k] * dz) / n; up[k] = c.fr.u[k]; fw[k] = (c.fr.r[k] * dx + c.fr.f[k] * dz) / n; }
        const float cyc = std::fmod(t * 0.35f + rnd(2209, i), 1.0f);
        const float flap = cyc < 0.3f ? std::sin(cyc / 0.3f * 2.0f * pi * 2.0f) * 0.7f : 0.12f * std::sin(t * 1.3f + i);
        const float span = 0.85f + 0.35f * rnd(2211, i);
        const float col[4] = {0.80f, 0.82f, 0.86f, 0.97f}, dark[4] = {0.28f, 0.30f, 0.36f, 0.97f};
        float tipL[3], tipR[3], elL[3], elR[3], head[3], tail[3];
        for (int k = 0; k < 3; ++k) {
            const float lift = up[k] * flap * span * 0.5f;
            tipL[k] = body[k] - wing[k] * span + lift - fw[k] * 0.12f;
            tipR[k] = body[k] + wing[k] * span + lift - fw[k] * 0.12f;
            elL[k] = body[k] - wing[k] * span * 0.45f + up[k] * (0.10f + flap * span * 0.15f);
            elR[k] = body[k] + wing[k] * span * 0.45f + up[k] * (0.10f + flap * span * 0.15f);
            head[k] = body[k] + fw[k] * 0.22f;
            tail[k] = body[k] - fw[k] * 0.20f;
        }
        c.tri_world(kSolidAlpha, head, tail, elL, col);
        c.tri_world(kSolidAlpha, head, tail, elR, col);
        c.tri_world(kSolidAlpha, elL, tail, tipL, dark);
        c.tri_world(kSolidAlpha, elR, tail, tipR, dark);
    }

    // ---- balloon burners: warm flickering flame, glow on the envelope above, light spill
    for (size_t bi = 0; bi < std::size(kBurners); ++bi) {
        const Burner& B = kBurners[bi];
        const uint32_t sd = 2301u + static_cast<uint32_t>(bi) * 17u;
        const float roar = smooth01(0.3f, 0.6f, vnoise(t * 0.5f + bi * 4.0f, sd));   // the burner blasts now and then
        const float fl = 0.75f + 0.15f * vnoise(t * 9.0f + bi * 7.0f, sd + 1u) + 0.10f * std::sin(t * 27.0f + bi);
        const float s = B.size;
        c.sprite(kGlowAdd, B.x, B.y + 1.1f * s, B.z - 0.2f, 1.9f * s, 1.9f * s, 1.0f, 0.50f, 0.12f, (0.22f + 0.18f * roar) * fl);   // envelope lit from inside
        c.sprite(kGlowAdd, B.x, B.y + 1.0f * s, B.z - 0.25f, 0.9f * s, 1.1f * s, 1.0f, 0.72f, 0.30f, (0.30f + 0.25f * roar) * fl);   // hot glow through the fabric
        c.sprite(kGlowAdd, B.x, B.y, B.z - 0.2f, 1.1f * s, 1.1f * s, 1.0f, 0.55f, 0.15f, (0.30f + 0.2f * roar) * fl);
        c.sprite(kGlowAdd, B.x, B.y + 0.12f * s * (1.0f + roar), B.z - 0.25f, 0.18f * s, (0.28f + 0.35f * roar) * s, 1.0f, 0.80f, 0.40f, 0.95f * fl);
        c.sprite(kGlowAdd, B.x, B.y + 0.05f * s, B.z - 0.3f, 0.08f * s, 0.12f * s, 0.80f, 0.90f, 1.0f, 0.9f);   // blue base of the flame
    }

    // ---- streamers on the masts and rigging, flicking in the wind
    for (size_t mi = 0; mi < std::size(kMasts); ++mi) {
        const Mast& M = kMasts[mi];
        float top[3];
        c.fr.at(M.x, M.y + M.h, M.z, top);
        const int segs = 7;
        float prev_hi[3], prev_lo[3];
        for (int k = 0; k < 3; ++k) { prev_hi[k] = top[k]; prev_lo[k] = top[k] - c.fr.u[k] * 0.22f; }
        for (int s = 1; s <= segs; ++s) {
            const float u = static_cast<float>(s) / segs;
            const float wave = std::sin(t * 7.0f - u * 6.0f + mi * 1.3f) * 0.16f * u;
            const float w = 0.22f * (1.0f - 0.85f * u);
            float hi[3], lo[3];
            for (int k = 0; k < 3; ++k) {
                hi[k] = top[k] - c.fr.r[k] * 1.6f * u + c.fr.f[k] * wave + c.fr.u[k] * (0.05f * std::sin(t * 3.0f + u * 4.0f));
                lo[k] = hi[k] - c.fr.u[k] * w;
            }
            const float shade = 0.8f + 0.2f * std::sin(t * 7.0f - u * 6.0f + mi * 1.3f + 1.2f);
            const float col[4] = {0.95f * shade, 0.78f * shade, 0.22f * shade, 1.0f};
            c.tri_world(kSolidAlpha, prev_hi, hi, lo, col);
            c.tri_world(kSolidAlpha, prev_hi, lo, prev_lo, col);
            for (int k = 0; k < 3; ++k) { prev_hi[k] = hi[k]; prev_lo[k] = lo[k]; }
        }
    }

    // ---- wind streaks: long faint lines racing past
    for (int i = 0; i < 16; ++i) {
        const float life = 2.2f + 1.5f * rnd(2401, i);
        const float cyc = t / life + rnd(2403, i);
        const float u = cyc - std::floor(cyc);
        const uint32_t gen = static_cast<uint32_t>(static_cast<int32_t>(std::floor(cyc)));
        const float y = -3.0f + 12.0f * rnd(2405 + gen, i);
        const float z = -14.0f + 16.0f * rnd(2407 + gen, i);
        const float x0 = -22.0f + 44.0f * u - 3.0f;
        const float len = 3.0f + 4.0f * rnd(2409 + gen, i);
        const float a = 0.16f * std::sin(pi * u);
        const float pa[3] = {x0, y, z}, pb[3] = {x0 + len, y + 0.15f * std::sin(t + i), z};
        const float ca[4] = {1.0f, 1.0f, 1.0f, 0.0f}, cb[4] = {1.0f, 0.98f, 0.92f, a};
        c.beam(kGlowAdd, pa, pb, 0.02f, 0.04f, ca, cb);
    }

    // ---- feathers tumbling down on the wind
    for (int i = 0; i < 12; ++i) {
        const float life = 9.0f + 5.0f * rnd(2501, i);
        const float u = std::fmod(t / life + rnd(2503, i), 1.0f);
        const float x = -14.0f + 28.0f * u + 1.2f * std::sin(t * 0.8f + i) - 4.0f + 8.0f * rnd(2505, i);
        const float y = 9.0f - 14.0f * u + 0.6f * std::sin(t * 1.9f + i * 2.0f);
        const float z = -12.0f + 14.0f * rnd(2507, i);
        const float ang = std::sin(t * 1.7f + i) * 1.1f + i;
        float ctr[3];
        c.fr.at(x, y, z, ctr);
        const float L = 0.22f, W = 0.055f;
        float ax[3], wy[3];
        for (int k = 0; k < 3; ++k) {
            ax[k] = (c.fr.r[k] * std::cos(ang) + c.fr.u[k] * std::sin(ang)) * L;
            wy[k] = (-c.fr.r[k] * std::sin(ang) + c.fr.u[k] * std::cos(ang)) * W * (0.4f + 0.6f * std::fabs(std::sin(t * 2.3f + i)));
        }
        float p0[3], p1[3], p2[3], p3[3];
        for (int k = 0; k < 3; ++k) { p0[k] = ctr[k] - ax[k]; p1[k] = ctr[k] + ax[k]; p2[k] = ctr[k] + wy[k]; p3[k] = ctr[k] - wy[k]; }
        const float a = std::sin(pi * u);
        const float col[4] = {1.0f, 0.98f, 0.95f, 0.9f * a};
        c.tri_world(kSolidAlpha, p0, p1, p2, col);
        c.tri_world(kSolidAlpha, p0, p3, p1, col);
    }

    // ---- sunlit motes / pollen drifting
    for (int i = 0; i < 50; ++i) {
        const float x = -12.0f + rnd(2601, i) * 24.0f + 1.5f * std::sin(t * 0.13f + i);
        const float y = kBase + rnd(2603, i) * 12.0f + 0.5f * std::sin(t * 0.2f + i * 1.7f);
        const float z = -10.0f + rnd(2605, i) * 12.0f;
        const float tw = 0.5f + 0.5f * std::sin(t * (1.2f + rnd(2607, i)) + i * 2.3f);
        c.sprite(kGlowAdd, x, y, z, 0.05f, 0.05f, 1.0f, 0.90f, 0.65f, 0.35f * tw);
    }

    // ---- grade: bright clean centre, deeper sky-blue edges (only when this diorama is the most centred)
    const float cen[3] = {1.0f, 1.0f, 0.97f}, edg[3] = {0.66f, 0.80f, 1.0f};
    set_grade(c, cen, edg);
}

} // namespace gdl::scene_render::realm_hub::sky_hub
