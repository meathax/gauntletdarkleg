#pragma once
// Realm-select hub: PROVINCE diorama (autoplay realm 7). Included by scene_realm_hub_fx.h.
//
// Local frame (hub units), origin = centroid of the big windmill's sails (object 0x93, 102 vertices: a 5.4-wide disc,
// so the origin is the sail hub), right / up / out as in the castle builder. The province sits far out on the ring
// (radius 37.6): the painted sky is only about 2 units behind the mills, so the sun and its rays stay within out +1.8.
// Measured from the hub model (state 0x400C):
//   big mill tower 0x83 right -0.3..3.3, up -4.2..3.8, out -0.4..2.5; small mill sails 0x94 hub (-11.2, -2.5, -0.9),
//   radius ~2, tower 0x91; tombstones 0xD4..0xD9 right -10.5..-5, up -5..-3.6, out -9.3..-1.6; willows 0xFA (-10.8,-4.2,
//   -7.2), 0xFF (-6.9,-2.5,0.1), 0x11B (-3.7,-3,1.6), 0xFE (4.1,-3,-10), 0xFB (4.5,-1.9,0.9); iron fence cards 0xFC/0xFD/
//   0x187 at out -20..-18; hill ground 0x11E/0x11F/0x120 up -8..-2 reaching out -32; the camera sits near (2.1, 2.7, -56.4).
// Cut-out cards (willow leaves, fence, the dark thicket 0x180..0x183 at the left front) write depth over the whole quad,
// so soft effects keep in front of the cards that cover them on screen (see forest.h).

namespace gdl::scene_render::realm_hub {

// One windmill's turning sails, drawn as translucent ghost blades with a fading trail: the original sails are a static
// mesh, so this reads as the blur of sails in motion. hub: local centre; rad: blade length; h: in-plane horizontal axis.
inline void province_sails(Ctx& c, const float hub[3], float rad, const float h[3], float speed, float phase, float alpha) {
    const float t = c.t;
    constexpr float pi = 3.14159265f;
    for (int b = 0; b < 4; ++b) {
        for (int k = 0; k < 4; ++k) {
            const float a = phase + t * speed + b * pi * 0.5f - k * 0.10f * (speed > 0 ? 1.0f : -1.0f);
            const float ca = std::cos(a), sa = std::sin(a);
            // blade axis d = h cos + u sin; cross axis e (in plane, perpendicular)
            const float d[3] = {h[0] * ca, sa, h[2] * ca}, e[3] = {-h[0] * sa, ca, -h[2] * sa};
            const float r0 = rad * 0.12f, r1 = rad;
            const float w0 = rad * 0.035f, w1 = rad * 0.11f;
            float p[4][3];
            for (int i = 0; i < 3; ++i) {
                p[0][i] = hub[i] + d[i] * r0 - e[i] * w0;
                p[1][i] = hub[i] + d[i] * r1 - e[i] * w1;
                p[2][i] = hub[i] + d[i] * r1 + e[i] * w1;
                p[3][i] = hub[i] + d[i] * r0 + e[i] * w0;
            }
            const float fade = (k == 0 ? 1.0f : 0.6f * (1.0f - k / 4.0f));
            const float col[4] = {0.42f, 0.30f, 0.22f, alpha * fade};   // backlit cloth: dark warm
            fp::quad_local(c, kSolidAlpha, p[0], p[1], p[2], p[3], col);
        }
    }
}

inline void province(Ctx& c) {
    const float t = c.t;
    constexpr float pi = 3.14159265f;
    const float front = fp::facing(c);   // fog and glare out towards the ring centre fade when the camera turns away
    const float wind = 0.6f + 0.4f * std::sin(t * 0.23f) * std::sin(t * 0.09f + 0.5f);   // breeze strength

    // ---- low golden-hour sun on the bright right horizon, long rays fanning up behind the mills and out over the fields.
    // The sky is only 2-3 units behind, inside the soft-fade stretch (6 units plus 4% of the distance), so the sun and
    // its sky rays are hard depth-tested glow; the haze glare sits on the line of sight 26 units nearer, where soft works.
    const float sun[3] = {7.5f, -2.75f, 0.8f};
    // the sky panel to the right of the sun (ring angle beyond -88 deg) is nearer than the sun: glow and rays come forward
    const float glow_z = -0.8f;
    const float shimmer = 0.9f + 0.06f * std::sin(t * 0.8f) + 0.04f * std::sin(t * 2.3f + 1.0f);
    c.sprite(kGlowAdd, sun[0] + 1.0f, sun[1] + 0.4f, glow_z, 7.0f, 3.0f, 1.00f, 0.50f, 0.18f, 0.18f * shimmer);   // horizon glow
    c.sprite(kGlowAdd, sun[0], sun[1], glow_z, 3.6f, 2.2f, 1.00f, 0.64f, 0.26f, 0.30f * shimmer);
    // the core sits within kSpillNear of the anchor, so fade_spill keeps it: fade it here, or it flares in the castle view
    c.sprite(kGlowAdd, sun[0], sun[1], sun[2], 1.1f, 1.1f, 1.00f, 0.84f, 0.52f, 0.75f * front);
    c.sprite(kGlowAdd, sun[0], sun[1], sun[2], 0.55f, 0.55f, 1.00f, 0.97f, 0.85f, 1.00f * front);
    // The camera in the local frame (it dollies in after the title appears). Haze glare goes on the line of sight to
    // its target at out -21, in front of the tall dark willow card 0x187 (right -3.5..-0.6, up -4.6..0.4, out -19) and
    // the fence cards, which would otherwise cut a rectangle out of any light behind them.
    float cam[3];
    {
        const float d[3] = {c.eye[0] - c.fr.o[0], c.eye[1] - c.fr.o[1], c.eye[2] - c.fr.o[2]};
        cam[0] = d[0] * c.fr.r[0] + d[1] * c.fr.r[1] + d[2] * c.fr.r[2];
        cam[1] = d[0] * c.fr.u[0] + d[1] * c.fr.u[1] + d[2] * c.fr.u[2];
        cam[2] = d[0] * c.fr.f[0] + d[1] * c.fr.f[1] + d[2] * c.fr.f[2];
    }
    auto haze_at = [&](const float tgt[3], float z, float out[3]) {   // returns the scale of the move
        const float f = std::clamp((z - cam[2]) / (tgt[2] - cam[2]), 0.05f, 1.0f);
        for (int k = 0; k < 3; ++k) out[k] = cam[k] + (tgt[k] - cam[k]) * f;
        return f;
    };
    {
        float g[3];
        const float f = haze_at(sun, -21.0f, g);
        c.sprite(kSkyAdd, g[0], g[1] + 0.3f * f, g[2], 9.0f * f, 2.6f * f, 1.00f, 0.52f, 0.22f, 0.16f * shimmer * front);   // glare in the evening haze
        c.sprite(kSkyAdd, g[0] - 3.0f * f, g[1] - 0.6f * f, g[2], 12.0f * f, 1.4f * f, 1.00f, 0.45f, 0.25f, 0.08f * front);
        // the low sun raking the hill crest, as warm light in the air over it
        const float crest[3] = {3.5f, -3.4f, -1.2f};
        const float h = haze_at(crest, -21.0f, g);
        c.sprite(kSkyAdd, g[0], g[1], g[2], 8.0f * h, 0.9f * h, 1.0f, 0.55f, 0.20f, 0.10f * shimmer * front);
    }
    constexpr float kProvRayZ = -9.0f;
    for (int i = 0; i < 32; ++i) {   // rays in the sky plane, behind the mills (the towers and sails cut dark shafts)
        const float base = -0.90f + 1.9f * (i + 0.5f) / 32.0f + 0.04f * std::sin(t * 0.12f + i * 1.7f);
        const float len = 12.0f + 12.0f * rnd(c.seed + 1, i) + 2.0f * std::sin(t * 0.19f + i);
        const float flick = 0.45f + 0.55f * vnoise(t * 0.30f + i * 3.3f, 7100u + i);
        const float a0 = (0.14f + 0.16f * rnd(c.seed + 2, i)) * flick * shimmer * front;   // short left rays stay near the anchor: fade here
        const float end[3] = {sun[0] + std::sin(base) * len * 1.2f, sun[1] + 0.3f + std::cos(base) * len * 0.5f, base < 0.0f ? sun[2] + 1.3f : sun[2] - 2.0f - 1.5f * std::sin(base)};   // left: behind the big tower; right: before the near sky panel
        const float st[3] = {sun[0], sun[1] + 0.3f, sun[2]};
        const float ca[4] = {1.0f, 0.76f, 0.40f, a0}, cb[4] = {0.95f, 0.40f, 0.45f, 0.0f};
        if (base < 0.0f) { c.beam(kGlowAdd, st, end, 0.15f, 1.2f + 2.0f * rnd(c.seed + 3, i), ca, cb); continue; }
        // right rays: the translucent sky panel there writes depth in front of the sky plane and cut a hard-edged
        // rectangle out of them, so draw them on the line of sight well in front of it (same place on screen)
        float s2[3], e2[3];
        const float fs = haze_at(st, kProvRayZ, s2), fe = haze_at(end, kProvRayZ, e2);
        c.beam(kGlowAdd, s2, e2, 0.15f * fs, (1.2f + 2.0f * rnd(c.seed + 3, i)) * fe, ca, cb);
    }
    for (int i = 0; i < 6; ++i) {    // long crepuscular rays reaching out over the fields towards the viewer (right of the willow card)
        const float ex = 0.5f + 2.4f * i + 0.8f * std::sin(t * 0.07f + i * 2.0f);
        const float end[3] = {ex, -4.0f + 0.6f * std::sin(i * 1.3f), -27.0f};
        const float flick = 0.55f + 0.45f * vnoise(t * 0.25f + i * 5.1f, 7200u + i);
        const float ca[4] = {1.0f, 0.72f, 0.40f, 0.14f * flick * front}, cb[4] = {1.0f, 0.55f, 0.35f, 0.0f};
        c.beam(kSkyAdd, sun, end, 0.4f, 3.0f, ca, cb);
    }
    c.sprite(kGlowAdd, -10.6f, -2.6f, -1.4f, 0.8f, 2.4f, 1.0f, 0.50f, 0.18f, 0.07f);

    // ---- chimney smoke curling from the cottages beyond the hill, bending with the breeze
    {
        const float chim[][3] = {{6.6f, -3.6f, -2.5f}, {-14.5f, -3.8f, -1.5f}};   // clear of the sail and willow cards
        for (int ch = 0; ch < 2; ++ch) {
            for (int i = 0; i < 16; ++i) {
                const float life = 7.0f;
                const float u = std::fmod(t / life + i / 16.0f, 1.0f);
                const float rise = u * 5.5f;
                const float x = chim[ch][0] + wind * 2.6f * u * u + 0.35f * std::sin(t * 0.9f + u * 7.0f + ch * 2.0f);
                const float s = 0.35f + u * 1.9f;
                const float a = (0.50f * smooth01(0.0f, 0.12f, u) * (1.0f - smooth01(0.5f, 1.0f, u))) * (0.8f + 0.2f * std::sin(i * 2.1f));
                const float warm = 1.0f - u;   // lit by the low sun near the roof, cooling violet as it rises
                c.sprite(kSolidAlpha, x, chim[ch][1] + rise, chim[ch][2], s, s * 0.85f, 0.20f + 0.22f * warm, 0.18f + 0.10f * warm, 0.24f - 0.02f * warm, a,
                         u * 2.0f + i);
            }
        }
    }

    // ---- warm lit windows and a lantern at the cemetery gate
    auto flicker = [&](int i) { return 0.78f + 0.14f * vnoise(t * 6.0f + i * 13.0f, 7300u + i) + 0.08f * std::sin(t * 19.0f + i * 5.0f); };
    {
        const float win[][3] = {{1.3f, -2.7f, -1.0f}, {1.7f, 1.0f, -0.8f}, {-11.3f, -3.7f, -1.6f}, {-11.4f, -1.5f, -1.5f}};
        for (int i = 0; i < 4; ++i) {
            const float fl = flicker(i);
            c.sprite(kGlowAdd, win[i][0], win[i][1], win[i][2], 0.70f, 0.70f, 1.0f, 0.48f, 0.12f, 0.16f * fl);
            c.sprite(kGlowAdd, win[i][0], win[i][1], win[i][2], 0.10f, 0.17f, 1.0f, 0.80f, 0.42f, 0.95f * fl);
        }
        const float lan[3] = {-2.2f, -2.0f, -21.0f};   // on the fence post by the gate
        const float fl = flicker(9);
        c.sprite(kGlowAdd, lan[0], lan[1] - 1.6f, lan[2] + 0.2f, 2.2f, 0.6f, 1.0f, 0.50f, 0.15f, 0.12f * fl);   // pool on the path
        c.sprite(kGlowAdd, lan[0], lan[1], lan[2], 0.9f, 0.9f, 1.0f, 0.52f, 0.16f, 0.25f * fl);
        c.sprite(kGlowAdd, lan[0], lan[1], lan[2], 0.12f, 0.16f, 1.0f, 0.90f, 0.60f, 1.0f);
    }

    // ---- the sails turning, with their blur, and chaff and dust thrown off the tips downwind
    {
        const float hb[3] = {0.0f, 0.0f, 0.0f}, hs[3] = {-11.2f, -2.5f, -1.0f};
        const float hbig[3] = {0.87f, 0.0f, -0.49f}, hsml[3] = {0.96f, 0.0f, -0.28f};
        province_sails(c, hb, 2.7f, hbig, 0.55f + 0.25f * wind, 0.3f, 0.17f);
        province_sails(c, hs, 2.0f, hsml, 0.65f + 0.25f * wind, 1.1f, 0.12f);
        for (int i = 0; i < 36; ++i) {
            const float life = 3.5f + rnd(c.seed + 10, i) * 2.5f;
            const float u = std::fmod(t / life + rnd(c.seed + 11, i), 1.0f);
            const bool big = i % 3 != 0;
            const float* hub = big ? hb : hs;
            const float rad = big ? 2.6f : 1.9f;
            const float a0 = rnd(c.seed + 12, i) * 2.0f * pi;
            const float x = hub[0] + std::cos(a0) * rad + u * (2.5f + 3.0f * wind), y = hub[1] + std::sin(a0) * rad * 0.9f - u * 1.6f + 0.3f * std::sin(u * 9.0f + i);
            const float a = std::sin(pi * u) * 0.45f;
            c.sprite(kGlowAdd, x, y, hub[2] - 0.8f, 0.035f, 0.035f, 1.0f, 0.80f, 0.45f, a);
        }
    }

    // ---- warm sunset dusk clouds drifting behind the windmills
    for (int i = 0; i < 10; ++i) {
        const float span = 34.0f;
        const float x = -17.0f + std::fmod(rnd(c.seed + 85, i) * span + t * (0.10f + 0.07f * rnd(c.seed + 86, i)) + span * 5.0f, span);
        const float edge = smooth01(-17.0f, -11.5f, x) * (1.0f - smooth01(11.5f, 17.0f, x));
        const float y = 3.2f + rnd(c.seed + 87, i) * 5.2f;
        const float z = 3.0f + rnd(c.seed + 88, i) * 1.8f;
        const float warm = 0.55f + 0.45f * std::max(0.0f, 1.0f - std::fabs(x - 6.0f) / 14.0f);
        c.vol_cloud(kSkyAlpha, x, y, z, 3.6f + 2.6f * rnd(c.seed + 89, i), 1.05f + 0.55f * rnd(c.seed + 90, i),
                    0.52f + 0.40f * warm, 0.26f + 0.28f * warm, 0.34f + 0.10f * warm, 0.36f * edge * front,
                    0.04f * std::sin(i * 1.5f), static_cast<uint32_t>(180 + i * 11));
    }

    // ---- graveyard & dusk valley living mist: curling twilight fog among the stones and over the fields
    {
        for (int i = 0; i < 20; ++i) {
            const float span = 9.0f;
            const float x = -12.2f + std::fmod(rnd(c.seed + 20, i) * span + t * (0.11f + 0.07f * rnd(c.seed + 21, i)) + span * 9.0f, span);
            const float edge = smooth01(-12.2f, -10.5f, x) * (1.0f - smooth01(-4.8f, -3.2f, x));
            const float z = -10.2f + rnd(c.seed + 22, i) * 2.2f;
            const float y = -4.25f + 0.45f * rnd(c.seed + 23, i) + 0.12f * std::sin(t * 0.4f + i);
            const float breathe = 0.68f + 0.32f * std::sin(t * 0.3f + i * 1.9f);
            c.mist(kFogAlpha, x, y, z, 1.9f + rnd(c.seed + 24, i) * 1.8f, 0.55f + rnd(c.seed + 25, i) * 0.32f,
                   0.68f, 0.64f, 0.66f, 0.44f * edge * breathe, 0.04f * std::sin(i), static_cast<uint32_t>(10 + i * 7));
        }
        for (int i = 0; i < 18; ++i) {   // gentle golden-rose dusk mist lying over the fields in front of the fence
            const float span = 30.0f;
            const float x = -17.0f + std::fmod(rnd(c.seed + 26, i) * span + t * 0.13f + span * 5.0f, span);
            const float edge = smooth01(-17.0f, -12.0f, x) * (1.0f - smooth01(8.0f, 13.0f, x));
            c.mist(kFogAlpha, x, -5.0f + 0.95f * rnd(c.seed + 27, i), -24.5f + 2.0f * rnd(c.seed + 28, i),
                   4.6f + 3.4f * rnd(c.seed + 29, i), 1.15f + 0.40f * rnd(c.seed + 27, i),
                   0.80f, 0.50f, 0.34f, 0.34f * front * edge * (0.7f + 0.3f * std::sin(t * 0.2f + i)),
                   0.03f * std::sin(i), static_cast<uint32_t>(80 + i * 9));
        }
        // smoky rose-amber dusk banks over the far-left fields, beyond the dark thicket
        for (int i = 0; i < 7; ++i) {
            const float x = -17.0f + 1.9f * i + 0.8f * std::sin(t * 0.11f + i * 1.3f);
            c.mist(kFogAlpha, x, -4.9f + 0.5f * (i % 2), -28.5f + 1.2f * std::sin(i * 1.7f), 3.8f, 1.2f,
                   0.62f, 0.38f, 0.30f, 0.30f * front * (0.75f + 0.25f * std::sin(t * 0.23f + i)),
                   0.0f, static_cast<uint32_t>(140 + i * 13));
        }
        // dark warm veil at the foot of the hill (closes the black gaps to the neighbouring dioramas). The flat near
        // ground lies across the ring centre, where build() drops every primitive (rune wheel), and in front of anything
        // placed beyond it, so it is the grade's dark vignette that sinks it into dusk shadow.
        for (int i = 0; i < 12; ++i) {
            const float x = -17.0f + 2.6f * i + 0.6f * std::sin(t * 0.15f + i * 1.7f);
            c.sprite(kSolidAlpha, x, -8.2f, -29.0f + 1.5f * std::sin(i * 2.3f), 4.4f, 1.6f, 0.07f, 0.04f, 0.04f, 0.80f * front);
        }
        // will-o'-wisps drifting among the stones, each trailing a few fading ghosts of itself
        for (int i = 0; i < 6; ++i) {
            for (int k = 0; k < 5; ++k) {
                const float tt = t - k * 0.10f;
                const float x = -8.2f + 3.0f * (vnoise(tt * 0.18f + i * 9.0f, 7400u + i) - 0.5f) * 2.0f;
                const float z = -9.6f + 0.8f * (vnoise(tt * 0.16f + i * 4.0f, 7500u + i) - 0.5f);
                const float y = -3.7f + 0.45f * std::sin(tt * (0.9f + 0.3f * i) + i * 2.0f);
                const float b = (0.35f + 0.65f * fp::blink(t, 3.0f + i * 0.7f, i * 0.31f)) * (k == 0 ? 1.0f : 0.45f * (1.0f - k / 5.0f));
                if (k == 0) c.sprite(kGlowAdd, x, y, z, 0.75f, 0.75f, 0.30f, 0.85f, 1.00f, 0.26f * b);
                if (k == 0) c.sprite(kGlowAdd, x, y - 0.5f, z, 0.9f, 0.12f, 0.30f, 0.80f, 1.00f, 0.18f * b);   // its light on the mist
                c.sprite(kGlowAdd, x, y, z, 0.13f, 0.13f, 0.70f, 1.0f, 1.0f, 0.95f * b);
            }
        }
    }

    // ---- crows wheeling over the mills, flapping then gliding
    for (int i = 0; i < 9; ++i) {
        const float rr = 4.0f + rnd(c.seed + 30, i) * 5.0f;
        const float sp = (0.22f + rnd(c.seed + 31, i) * 0.18f) * (i % 3 == 0 ? -1.0f : 1.0f);
        const float ph = rnd(c.seed + 32, i) * 2.0f * pi + t * sp;
        const float cy = 3.0f + rnd(c.seed + 33, i) * 5.0f + 0.5f * std::sin(t * 0.6f + i);
        const float cx = -4.5f + std::cos(ph) * rr * 1.3f, cz = -2.0f + std::sin(ph) * 2.6f;
        float body[3];
        c.fr.at(cx, cy, cz, body);
        const float dx = -std::sin(ph) * rr * 1.3f * sp, dz = std::cos(ph) * 2.6f * sp;
        const float n = std::sqrt(dx * dx + dz * dz) + 1e-4f;
        float wing[3], up[3], fwd[3];
        for (int k = 0; k < 3; ++k) {
            wing[k] = (c.fr.f[k] * dx - c.fr.r[k] * dz) / n;
            fwd[k] = (c.fr.r[k] * dx + c.fr.f[k] * dz) / n;
            up[k] = c.fr.u[k];
        }
        const float cyc = std::fmod(t * 0.35f + rnd(c.seed + 34, i), 1.0f);
        const float flapping = cyc < 0.55f ? 1.0f : 0.0f;
        const float flap = flapping * std::sin(t * (7.0f + 2.0f * rnd(c.seed + 35, i)) + i) + (1.0f - flapping) * 0.15f;
        const float span = 0.70f + 0.25f * rnd(c.seed + 36, i);
        const float col[4] = {0.03f, 0.025f, 0.04f, 0.95f};
        float tipL[3], tipR[3], elL[3], elR[3], head[3], tail[3];
        for (int k = 0; k < 3; ++k) {
            const float lift = up[k] * flap * span * 0.45f;
            elL[k] = body[k] - wing[k] * span * 0.45f + up[k] * (0.10f + flap * span * 0.25f) + fwd[k] * 0.06f;
            elR[k] = body[k] + wing[k] * span * 0.45f + up[k] * (0.10f + flap * span * 0.25f) + fwd[k] * 0.06f;
            tipL[k] = body[k] - wing[k] * span + lift - fwd[k] * 0.12f;
            tipR[k] = body[k] + wing[k] * span + lift - fwd[k] * 0.12f;
            head[k] = body[k] + fwd[k] * 0.30f + up[k] * 0.03f;
            tail[k] = body[k] - fwd[k] * 0.32f;
        }
        c.tri_world(kSolidAlpha, head, tail, elL, col);
        c.tri_world(kSolidAlpha, head, tail, elR, col);
        c.tri_world(kSolidAlpha, elL, tail, tipL, col);
        c.tri_world(kSolidAlpha, elR, tail, tipR, col);
        const float hd[4] = {0.03f, 0.025f, 0.04f, 0.95f};
        c.sprite_world(kSolidAlpha, head, 0.07f, 0.06f, hd);
    }

    // ---- dandelion seeds and chaff drifting across on the breeze, some catching the low sun
    for (int i = 0; i < 80; ++i) {
        const float span = 30.0f;
        const float sp = 0.5f + 0.6f * rnd(c.seed + 40, i);
        const float x = -16.0f + std::fmod(rnd(c.seed + 41, i) * span + t * sp * (0.6f + 0.6f * wind) + span * 9.0f, span);
        const float edge = smooth01(-16.0f, -13.0f, x) * (1.0f - smooth01(11.0f, 14.0f, x));
        const float y = -4.5f + rnd(c.seed + 42, i) * 8.0f + 0.6f * std::sin(t * (0.5f + 0.4f * rnd(c.seed + 43, i)) + i * 1.7f);
        const float z = -12.0f + rnd(c.seed + 44, i) * 11.0f;
        const float glint = smooth01(0.6f, 0.95f, vnoise(t * 0.8f + i * 3.7f, 7600u + i));
        const float a = edge * (0.45f + 0.45f * glint);
        if (i % 4 == 0) c.sprite(kGlowAdd, x, y, z, 0.07f, 0.07f, 1.0f, 0.70f, 0.32f, 0.70f * a);   // sun-caught chaff
        else            c.sprite(kGlowAdd, x, y, z, 0.045f, 0.045f, 1.0f, 0.95f, 0.85f, 0.55f * a); // seed fluff
    }

    // ---- grade: warm amber golden hour in the middle, falling to a deep plum-brown dusk at the edges (blue pulled down
    //      so the painted violet sky turns rose-amber instead of lavender)
    // (the grade acts on display values with roughly a 0.6 power: a multiplier m dims a displayed pixel to about m^0.6 (measured))
    const float cen[3] = {1.00f, 0.76f, 0.46f}, edg[3] = {0.16f, 0.07f, 0.07f};
    fp::set_grade(c, cen, edg);
}

} // namespace gdl::scene_render::realm_hub
