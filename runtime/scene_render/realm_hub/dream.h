#pragma once
// Realm-select hub: DREAM diorama (realm 10), included by scene_realm_hub_fx.h after its helpers.
//
// Local frame: origin = centroid of the haunted-house island (object 0x99); right / up / out as in the castle notes
// (out = away from the ring centre). Measured from the hub model and the centred camera (depth about 50):
//   vortex disc (sky objects 0xDF / 0x1A5) centre (-11, 3.1, 5.8), radius about 7.5 on screen; the sky is about 6..7
//   units behind it, so nothing here goes further out than +5.6.
//   floating islands 0x95 (-7.5, 3.8, -2.1) 0x96 (-5.6, 0.8, -0.3) 0x97 (-11.7, 1.4, -6.7) 0x98 (-7.6, -1.0, -8.6),
//   foreground island 0x121 (-3.6, -3.8, -15.3); iron gate posts (-2.6, -0.2, -11.4) (-4.6, -0.2, -12.7);
//   house on the island: roof about y 3.2, the two red attic windows ("eyes") about (-0.3, 2.15, -1.8) (0.65, 2.15, -1.8).
//   Black gaps of the original picture: under the house island (x -3..8, y -7..-3) and left of the islands.

namespace gdl::scene_render::realm_hub {

inline void dream(Ctx& c) {
    const float t = c.t;
    constexpr float pi = 3.14159265f, tau = 6.2831853f;
    const float V[3] = {-9.5f, 2.25f, 1.0f};   // vortex centre (in front of the painted disc mesh, behind the islands)
    const float spin = t * 0.32f;              // the galaxy turns counter-clockwise on screen
    const float home = 0.3f + 0.7f * c.centred;   // the wide sky glows stay mostly at home when a neighbour is in view
    const float breathe = 0.82f + 0.12f * std::sin(t * 0.9f) + 0.06f * std::sin(t * 2.3f + 1.0f);

    // ---- nebula: fill the black gaps and give the sky depth (soft additive, behind everything solid)
    {
        struct Neb { float x, y, z, hw, hh, r, g, b, a; };
        const Neb neb[] = {
            {2.0f, -6.0f, 4.0f, 9.0f, 4.0f, 0.30f, 0.07f, 0.55f, 0.24f}, {7.0f, -4.5f, 4.5f, 7.0f, 3.5f, 0.18f, 0.06f, 0.50f, 0.22f},
            {-3.0f, -7.0f, 3.5f, 7.0f, 3.0f, 0.55f, 0.12f, 0.45f, 0.22f}, {-19.0f, -5.0f, 4.0f, 9.0f, 4.0f, 0.30f, 0.08f, 0.55f, 0.26f},
            {-26.0f, 2.0f, 5.0f, 8.0f, 8.0f, 0.16f, 0.05f, 0.42f, 0.16f}, {6.0f, 6.0f, 5.2f, 7.0f, 5.0f, 0.16f, 0.04f, 0.40f, 0.10f},
            {-14.0f, 10.0f, 5.2f, 10.0f, 4.0f, 0.24f, 0.05f, 0.40f, 0.14f},
        };
        int i = 0;
        for (const Neb& n : neb) {
            const float drift = 0.6f * std::sin(t * 0.11f + i * 1.9f), pul = 0.8f + 0.2f * std::sin(t * 0.37f + i * 2.4f);
            c.sprite(kSkyAdd, n.x + drift, n.y + 0.3f * std::cos(t * 0.13f + i), n.z, n.hw, n.hh, n.r, n.g, n.b, n.a * pul * home, 0.3f * std::sin(i * 1.3f));
            c.sprite(kSkyAdd, n.x - drift * 1.5f + 2.0f, n.y + 1.0f, n.z, n.hw * 0.5f, n.hh * 0.6f, n.r * 1.4f, n.g * 1.2f, n.b, n.a * 0.6f * pul * home);
            ++i;
        }
    }

    // ---- stars: twinkle over the painted starfield; a few bright ones get diffraction crosses
    {
        for (int i = 0; i < 150; ++i) {
            const float x = -30.0f + rnd(1001, i) * 42.0f, y = -5.0f + rnd(1003, i) * 18.0f, z = 4.6f + rnd(1005, i) * 0.9f;
            const float dv = std::hypot(x - V[0], y - V[1]);
            if (dv < 4.5f) continue;                                    // the vortex core swallows them
            const float tw = 0.5f + 0.5f * std::sin(t * (1.5f + 3.0f * rnd(1007, i)) + i * 2.1f);
            const float tw2 = tw * tw * tw;
            const float hue = rnd(1009, i);
            const float r = 0.75f + 0.25f * hue, g = 0.70f + 0.15f * (1.0f - hue), b = 1.0f;
            const float sz = 0.05f + 0.07f * rnd(1011, i);
            c.sprite(kGlowAdd, x, y, z, sz, sz, r, g, b, 0.25f + 0.75f * tw2);
            if (i % 9 == 0) {
                const float s = sz * (6.0f + 8.0f * tw2);
                const float a[3] = {x - s, y, z}, b2[3] = {x + s, y, z}, d1[3] = {x, y - s, z}, d2[3] = {x, y + s, z};
                const float cc[4] = {0.85f, 0.80f, 1.0f, 0.55f * tw2}, ce[4] = {0.6f, 0.5f, 1.0f, 0.0f};
                const float mid[3] = {x, y, z};
                c.beam(kGlowAdd, mid, a, 0.035f, 0.0f, cc, ce); c.beam(kGlowAdd, mid, b2, 0.035f, 0.0f, cc, ce);
                c.beam(kGlowAdd, mid, d1, 0.035f, 0.0f, cc, ce); c.beam(kGlowAdd, mid, d2, 0.035f, 0.0f, cc, ce);
                c.sprite(kGlowAdd, x, y, z, sz * 4.0f, sz * 4.0f, 0.6f, 0.5f, 1.0f, 0.35f * tw2);
            }
        }
        // shooting stars: one every 2.6 s slot (some slots stay empty), a bright head with a fading tail
        const float slot_len = 2.6f;
        const int slot = static_cast<int>(std::floor(t / slot_len));
        for (int s = slot - 1; s <= slot; ++s) {
            const uint32_t ss = static_cast<uint32_t>(s) * 2246822519u + 77u;
            if (rnd(ss, 0) < 0.25f) continue;
            const float at = s * slot_len + rnd(ss, 1) * 1.2f, life = 0.9f + 0.5f * rnd(ss, 2);
            const float u = (t - at) / life;
            if (u < 0.0f || u > 1.0f) continue;
            const float x0 = -26.0f + rnd(ss, 3) * 30.0f, y0 = 7.0f + rnd(ss, 4) * 6.0f;
            const float dx = (rnd(ss, 5) < 0.5f ? -1.0f : 1.0f) * (9.0f + 6.0f * rnd(ss, 6)), dy = -(3.0f + 4.0f * rnd(ss, 7));
            const float hx = x0 + dx * u, hy = y0 + dy * u, z = 5.0f;
            const float fade = std::sin(pi * u);
            const float head[3] = {hx, hy, z}, tail[3] = {hx - dx * 0.22f, hy - dy * 0.22f, z};
            const float ch[4] = {1.0f, 0.95f, 1.0f, 0.95f * fade}, ct[4] = {0.55f, 0.35f, 1.0f, 0.0f};
            c.beam(kGlowAdd, head, tail, 0.07f, 0.01f, ch, ct);
            const float ch2[4] = {0.8f, 0.5f, 1.0f, 0.35f * fade}, ct2[4] = {0.5f, 0.2f, 1.0f, 0.0f};
            c.beam(kGlowAdd, head, tail, 0.30f, 0.02f, ch2, ct2);
            c.sprite(kGlowAdd, hx, hy, z, 0.5f, 0.5f, 0.9f, 0.8f, 1.0f, 0.6f * fade);
        }
    }

    // ---- the vortex: a living spiral galaxy / portal
    {
        // deep glow behind it (soft, fills the disc) and the swallowing dark lanes
        c.sprite(kSkyAdd, V[0], V[1], V[2] + 0.6f, 12.0f, 11.0f, 0.45f, 0.10f, 0.65f, 0.30f * breathe);
        c.sprite(kSkyAdd, V[0], V[1], V[2] + 0.6f, 6.5f, 6.0f, 0.70f, 0.25f, 0.85f, 0.35f * breathe);
        constexpr int kArms = 3;
        for (int arm = 0; arm < kArms; ++arm) {
            const float base = arm * tau / kArms + spin;
            // the arm's spine: a continuous glowing filament with a wide soft sheath (beams joined along the spiral)
            float prev[3] = {};
            for (int k = 0; k <= 40; ++k) {
                const float u = k / 40.0f;
                const float r = 0.5f + u * 8.2f, th = base + std::log(r) * 1.9f;
                const float wob = 0.12f * std::sin(t * 1.3f + u * 9.0f + arm);
                const float q[3] = {V[0] + std::cos(th) * (r + wob), V[1] + std::sin(th) * (r + wob) * 0.92f, V[2] + 0.05f};
                if (k > 0) {
                    const float u0 = (k - 1) / 40.0f;
                    const float fall0 = (1.0f - u0) * (1.0f - u0), fall1 = (1.0f - u) * (1.0f - u);
                    const float s0[4] = {1.0f - 0.4f * u0, 0.62f - 0.4f * u0, 1.0f, 0.20f * fall0 * breathe}, s1[4] = {1.0f - 0.4f * u, 0.62f - 0.4f * u, 1.0f, 0.20f * fall1 * breathe};
                    c.beam(kGlowAdd, prev, q, 0.35f + 1.3f * u0, 0.35f + 1.3f * u, s0, s1);
                    const float f0[4] = {1.0f, 0.92f, 1.0f, 0.75f * fall0}, f1[4] = {1.0f, 0.92f, 1.0f, 0.75f * fall1};
                    c.beam(kGlowAdd, prev, q, 0.05f + 0.05f * u0, 0.05f + 0.05f * u, f0, f1);
                    // chromatic fringes: a red copy pushed outward, a blue copy pulled in
                    const float ca0 = 0.08f + 0.30f * u0, ca1 = 0.08f + 0.30f * u;
                    const float th0 = base + std::log(0.5f + u0 * 8.2f) * 1.9f;
                    const float pr0[3] = {prev[0] + std::cos(th0) * ca0, prev[1] + std::sin(th0) * ca0, prev[2]}, pr1[3] = {q[0] + std::cos(th) * ca1, q[1] + std::sin(th) * ca1, q[2]};
                    const float pb0[3] = {prev[0] - std::cos(th0) * ca0, prev[1] - std::sin(th0) * ca0, prev[2]}, pb1[3] = {q[0] - std::cos(th) * ca1, q[1] - std::sin(th) * ca1, q[2]};
                    const float r0[4] = {0.9f, 0.0f, 0.15f, 0.22f * fall0}, r1[4] = {0.9f, 0.0f, 0.15f, 0.22f * fall1};
                    const float b0[4] = {0.0f, 0.35f, 1.0f, 0.22f * fall0}, b1[4] = {0.0f, 0.35f, 1.0f, 0.22f * fall1};
                    c.beam(kGlowAdd, pr0, pr1, 0.10f + 0.25f * u0, 0.10f + 0.25f * u, r0, r1);
                    c.beam(kGlowAdd, pb0, pb1, 0.10f + 0.25f * u0, 0.10f + 0.25f * u, b0, b1);
                }
                for (int j = 0; j < 3; ++j) prev[j] = q[j];
            }
            // glowing arm: logarithmic spiral of soft stars, hot pink-white inside, violet-blue outside, with chromatic fringes
            for (int k = 0; k < 46; ++k) {
                const float u = (k + 0.5f) / 46.0f;
                const float jit = (rnd(2001 + arm, k) - 0.5f) * 0.5f;
                const float r = 0.7f + u * 8.0f + jit, th = base + std::log(std::max(0.3f, r)) * 1.9f + (rnd(2003 + arm, k) - 0.5f) * 0.18f;
                const float x = V[0] + std::cos(th) * r, y = V[1] + std::sin(th) * r * 0.92f;
                const float flick = 0.7f + 0.3f * std::sin(t * 3.0f + k * 1.7f + arm * 2.0f);
                const float cr = 1.0f - 0.45f * u, cg = 0.75f - 0.55f * u, cb = 1.0f;
                const float a = (0.55f - 0.42f * u) * flick * breathe;
                const float sz = 0.35f + 1.1f * u;
                c.sprite(kGlowAdd, x, y, V[2], sz * 1.2f, sz * 0.7f, cr, cg, cb, a * 0.40f, th + pi * 0.5f);
                if (k % 3 == 0) c.sprite(kGlowAdd, x, y, V[2] - 0.1f, 0.06f + 0.06f * rnd(2005, k), 0.06f + 0.06f * rnd(2005, k), 1.0f, 0.95f, 1.0f, 0.9f * flick);
                // chromatic aberration: red pushed out, blue pulled in (strongest at the rim)
                if (k % 4 == 0) {
                    const float ca = 0.10f + 0.35f * u;
                    const float ox = std::cos(th) * ca, oy = std::sin(th) * ca;
                    c.sprite(kGlowAdd, x + ox, y + oy, V[2] + 0.05f, sz * 1.3f, sz * 0.8f, 0.55f, 0.0f, 0.10f, a * 0.35f, th + pi * 0.5f);
                    c.sprite(kGlowAdd, x - ox, y - oy, V[2] + 0.05f, sz * 1.3f, sz * 0.8f, 0.0f, 0.20f, 0.65f, a * 0.35f, th + pi * 0.5f);
                }
            }
        }
        // inner light: white-hot core that breathes, a ring of light and slow rays
        const float core = 0.85f + 0.15f * std::sin(t * 2.2f) + 0.10f * std::sin(t * 5.3f + 0.7f);
        c.sprite(kGlowAdd, V[0], V[1], V[2] - 0.2f, 3.2f, 3.0f, 0.85f, 0.45f, 1.0f, 0.45f * core);
        c.sprite(kGlowAdd, V[0], V[1], V[2] - 0.2f, 1.3f, 1.25f, 1.0f, 0.85f, 1.0f, 0.85f * core);
        c.sprite(kGlowAdd, V[0], V[1], V[2] - 0.2f, 0.55f, 0.55f, 1.0f, 1.0f, 1.0f, 1.0f);
        for (int i = 0; i < 16; ++i) {   // event-horizon ring: a slowly counter-turning bead necklace
            const float th = i * tau / 16.0f - t * 0.8f;
            const float rr = 2.0f + 0.15f * std::sin(t * 3.0f + i);
            c.sprite(kGlowAdd, V[0] + std::cos(th) * rr, V[1] + std::sin(th) * rr * 0.92f, V[2] - 0.15f, 0.55f, 0.25f, 0.95f, 0.55f, 1.0f, 0.30f * core, th + pi * 0.5f);
        }
        // pulled particles: matter spiralling in, faster as it nears the core (streaks along the motion)
        for (int i = 0; i < 90; ++i) {
            const float life = 3.5f + 3.0f * rnd(2201, i);
            const float u = std::fmod(t / life + rnd(2203, i), 1.0f);
            const float r0 = 4.0f + 6.0f * rnd(2205, i);
            auto pos = [&](float uu, float& x, float& y) {
                const float r = r0 * (1.0f - uu) * (1.0f - uu) + 0.4f;
                const float th = rnd(2207, i) * tau + spin + 2.4f * (1.0f / (0.25f + (1.0f - uu)) - 1.0f / 1.25f);
                x = V[0] + std::cos(th) * r; y = V[1] + std::sin(th) * r * 0.92f;
            };
            float x, y, px, py;
            pos(u, x, y); pos(std::max(0.0f, u - 0.025f), px, py);
            const float a = std::sin(pi * u) * (0.35f + 0.5f * u);
            const float hp[3] = {x, y, V[2] - 0.3f}, tp[3] = {px, py, V[2] - 0.3f};
            const float ch[4] = {0.95f, 0.80f, 1.0f, a}, ct[4] = {0.6f, 0.3f, 1.0f, 0.0f};
            c.beam(kGlowAdd, hp, tp, 0.04f + 0.04f * u, 0.0f, ch, ct);
        }
        // chromatic shimmer at the rim: thin red and blue arcs slightly offset, wavering
        for (int i = 0; i < 40; ++i) {
            const float th = i * tau / 40.0f + spin * 0.7f;
            const float rr = 7.2f + 0.4f * std::sin(t * 1.7f + i * 0.9f);
            const float w = 0.5f + 0.5f * std::sin(t * 2.1f + i * 1.3f);
            const float x = V[0] + std::cos(th) * rr, y = V[1] + std::sin(th) * rr * 0.92f;
            c.sprite(kGlowAdd, x + std::cos(th) * 0.25f, y + std::sin(th) * 0.25f, V[2] + 0.3f, 0.9f, 0.22f, 0.50f, 0.02f, 0.25f, 0.20f * w, th + pi * 0.5f);
            c.sprite(kGlowAdd, x - std::cos(th) * 0.25f, y - std::sin(th) * 0.25f, V[2] + 0.3f, 0.9f, 0.22f, 0.05f, 0.25f, 0.70f, 0.20f * w, th + pi * 0.5f);
        }
    }

    // ---- floating islands: a violet under-glow and falling dust and rock chips (the islands themselves are game models)
    {
        struct Isl { float x, y, z, w, bottom; };
        const Isl isl[] = {{-7.5f, 3.8f, -2.1f, 1.2f, 3.0f}, {-5.6f, 0.8f, -0.3f, 1.3f, -0.8f}, {-11.7f, 1.4f, -6.7f, 1.8f, -0.7f},
                           {-7.6f, -1.0f, -8.6f, 2.3f, -3.8f}, {0.0f, 0.0f, -0.5f, 3.4f, -4.8f}};
        int n = 0;
        for (const Isl& s : isl) {
            const float bob = 0.12f * std::sin(t * 0.8f + n * 1.7f);
            // under-glow: the portal light catching the bottom of the rock
            c.sprite(kGlowAdd, s.x, s.bottom + 0.3f + bob, s.z + 0.2f, s.w * 1.3f, s.w * 0.55f, 0.55f, 0.18f, 0.85f, 0.18f);
            // dust trail (soft fog) beneath
            for (int k = 0; k < 5; ++k) {
                const float u = std::fmod(t * 0.18f + k / 5.0f + n * 0.13f, 1.0f);
                c.sprite(kFogAlpha, s.x + 0.3f * std::sin(t * 0.5f + k + n), s.bottom - u * 4.0f, s.z, s.w * (0.4f + 0.5f * u), 0.5f + 0.8f * u,
                         0.42f, 0.30f, 0.55f, 0.16f * std::sin(pi * u));
            }
            // rock chips and dust grains falling, tumbling, fading
            for (int k = 0; k < 9; ++k) {
                const uint32_t sd = 3001u + n * 31u + k;
                const float life = 2.2f + 2.0f * rnd(sd, 1);
                const float u = std::fmod(t / life + rnd(sd, 2), 1.0f);
                const float x = s.x + (rnd(sd, 3) - 0.5f) * s.w * 1.6f + 0.3f * u * (rnd(sd, 4) - 0.5f);
                const float y = s.bottom + 0.2f - 4.5f * u * u - 0.6f * u;
                const float z = s.z + (rnd(sd, 5) - 0.5f) * s.w;
                const float a = (1.0f - u) * std::min(1.0f, u * 8.0f);
                if (k % 3 == 0) {
                    // a chip: small dark triangle, tumbling
                    float p0[3], p1[3], p2[3];
                    const float rot = t * (2.0f + 3.0f * rnd(sd, 6)) + k, sz = 0.06f + 0.07f * rnd(sd, 7);
                    c.fr.at(x + std::cos(rot) * sz, y + std::sin(rot) * sz, z, p0);
                    c.fr.at(x + std::cos(rot + 2.2f) * sz, y + std::sin(rot + 2.2f) * sz, z, p1);
                    c.fr.at(x + std::cos(rot + 4.1f) * sz * 0.7f, y + std::sin(rot + 4.1f) * sz * 0.7f, z, p2);
                    const float col[4] = {0.16f, 0.10f, 0.12f, a};
                    c.tri_world(kSolidAlpha, p0, p1, p2, col);
                } else {
                    c.sprite(kGlowAdd, x, y, z, 0.04f, 0.04f, 0.75f, 0.55f, 0.95f, 0.45f * a);
                }
            }
            ++n;
        }
    }

    // ---- the haunted house: the two attic windows are eyes that glow and pulse, with a red light spill
    {
        const float beat = std::max(0.0f, std::sin(t * 1.4f));
        const float pulse = 0.55f + 0.30f * beat * beat + 0.15f * vnoise(t * 4.0f, 4001u);
        // a slow "narrowing" every 9 s: the eyes squint and flare
        const float sq = std::fmod(t, 9.0f);
        const float flare = sq > 7.6f ? std::sin(pi * (sq - 7.6f) / 1.4f) : 0.0f;
        const float eye[2][3] = {{-0.30f, 2.15f, -1.9f}, {0.65f, 2.15f, -1.9f}};
        for (int i = 0; i < 2; ++i) {
            const float x = eye[i][0], y = eye[i][1], z = eye[i][2];
            c.sprite(kGlowAdd, x, y, z, 0.26f, 0.13f * (1.0f - 0.5f * flare), 1.0f, 0.18f, 0.08f, 0.95f * pulse + 0.4f * flare);
            c.sprite(kGlowAdd, x, y, z, 0.10f, 0.06f, 1.0f, 0.75f, 0.55f, 0.8f * pulse + 0.2f * flare);
            c.sprite(kGlowAdd, x, y, z, 0.75f, 0.45f, 1.0f, 0.08f, 0.04f, 0.35f * pulse + 0.25f * flare);
        }
        // the small windows of the two lower floors: dim red, each smouldering on its own
        for (int row = 0; row < 2; ++row) {
            for (int k = 0; k < 6; ++k) {
                const float x = -1.15f + k * 0.60f + row * 0.05f, y = row ? 0.74f : 1.22f, z = row ? -2.8f : -2.6f;
                const float on = 0.35f + 0.65f * smooth01(0.3f, 0.7f, vnoise(t * 0.4f + k * 3.7f + row * 11.0f, 4101u + row * 8 + k));
                const float w = on * (0.75f + 0.25f * pulse);
                c.sprite(kGlowAdd, x, y, z, 0.09f, 0.06f, 1.0f, 0.25f, 0.10f, 0.75f * w);
                c.sprite(kGlowAdd, x, y, z, 0.32f, 0.22f, 1.0f, 0.06f, 0.04f, 0.22f * w);
            }
        }
        // light spill on the house front and the island top, and a menacing aura round the house
        c.sprite(kGlowAdd, 0.18f, 1.6f, -2.0f, 2.2f, 1.4f, 0.9f, 0.05f, 0.04f, 0.12f * pulse + 0.10f * flare);
        c.sprite(kGlowAdd, 0.2f, 0.4f, -2.4f, 3.0f, 0.8f, 0.8f, 0.04f, 0.05f, 0.06f * pulse);
        c.sprite(kSkyAdd, 0.2f, 2.0f, 1.5f, 5.0f, 4.0f, 0.55f, 0.02f, 0.10f, 0.12f * pulse + 0.08f * flare);
    }

    // ---- the gate: a faint violet glow behind the iron gate (the way into the dream)
    {
        const float g = 0.8f + 0.2f * std::sin(t * 1.1f);
        c.sprite(kGlowAdd, -3.6f, -1.0f, -11.6f, 1.6f, 1.6f, 0.55f, 0.25f, 1.0f, 0.22f * g);
        c.sprite(kGlowAdd, -3.6f, -1.6f, -11.4f, 2.6f, 0.6f, 0.45f, 0.20f, 0.95f, 0.12f * g);
    }

    // ---- ethereal wisps: ghostly ribbons drifting round the islands (smooth beam chains, brightest at the head)
    {
        for (int w = 0; w < 6; ++w) {
            const uint32_t sd = 5001u + w * 17u;
            const float cx = -14.0f + rnd(sd, 1) * 14.0f, cy = -3.5f + rnd(sd, 2) * 7.0f, cz = -7.0f + rnd(sd, 3) * 6.0f;
            const float sp = 0.22f + 0.15f * rnd(sd, 4), ph = rnd(sd, 5) * tau;
            const float fade = smooth01(0.0f, 0.6f, 0.5f + 0.5f * std::sin(t * 0.19f + w * 1.9f));
            const float col[3] = {w % 2 ? 0.80f : 0.45f, w % 2 ? 0.55f : 0.80f, 1.0f};
            float prev[3] = {};
            for (int k = 0; k <= 14; ++k) {
                const float tt = t * sp + ph - k * 0.07f;
                float q[3];
                c.fr.at(cx + 3.5f * std::sin(tt), cy + 1.0f * std::sin(tt * 1.7f + w) + 0.4f * std::sin(tt * 3.1f), cz + 1.5f * std::cos(tt * 0.8f), q);
                if (k > 0) {
                    const float u0 = (k - 1) / 14.0f, u1 = k / 14.0f;
                    const float c0[4] = {col[0], col[1], col[2], 0.14f * (1.0f - u0) * fade}, c1[4] = {col[0], col[1], col[2], 0.14f * (1.0f - u1) * fade};
                    c.beam_world(kGlowAdd, prev, q, 0.30f * (1.0f - 0.6f * u0), 0.30f * (1.0f - 0.6f * u1), c0, c1);
                    const float d0[4] = {1.0f, 0.95f, 1.0f, 0.20f * (1.0f - u0) * (1.0f - u0) * fade}, d1[4] = {1.0f, 0.95f, 1.0f, 0.20f * (1.0f - u1) * (1.0f - u1) * fade};
                    c.beam_world(kGlowAdd, prev, q, 0.05f, 0.04f, d0, d1);
                }
                for (int j = 0; j < 3; ++j) prev[j] = q[j];
            }
        }
    }

    // ---- dream motes: soft pastel sparkles drifting upward and sideways
    {
        for (int i = 0; i < 110; ++i) {
            const float life = 7.0f + 6.0f * rnd(6001, i);
            const float u = std::fmod(t / life + rnd(6003, i), 1.0f);
            const float x = -22.0f + rnd(6005, i) * 30.0f + 1.2f * std::sin(t * 0.4f + i);
            const float y = -7.0f + rnd(6007, i) * 8.0f + u * 7.0f;
            const float z = -12.0f + rnd(6009, i) * 16.0f;
            const float tw = 0.6f + 0.4f * std::sin(t * 5.0f + i * 2.7f);
            const float a = std::sin(pi * u) * 0.55f * tw;
            const float hue = rnd(6011, i);
            const float r = hue < 0.33f ? 1.0f : (hue < 0.66f ? 0.6f : 0.85f), g = hue < 0.33f ? 0.55f : (hue < 0.66f ? 0.85f : 0.60f), b = 1.0f;
            c.sprite(kGlowAdd, x, y, z, 0.07f, 0.07f, r, g, b, a);
            if (i % 4 == 0) c.sprite(kGlowAdd, x, y, z, 0.28f, 0.28f, r, g, b, a * 0.25f);
        }
    }

    // ---- the dream moon, high on the left: a cratered sphere lit from the right by the vortex (pale lilac lit limb,
    //      deep violet night side), a soft magenta halo and a thin bright rim on the lit edge. Solid tris (shaded per
    //      facet as a sphere), so it reads as a body, not a glow blob.
    {
        const float M[3] = {-19.5f, 6.2f, -2.0f};   // the painted sky curves in close here (ring radius ~36)
        const float R = 1.6f;
        float L[3] = {0.80f, 0.30f, -0.52f};
        const float ln = std::sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
        for (float& v : L) v /= ln;
        const float glow = 0.85f + 0.15f * std::sin(t * 0.7f);
        c.sprite(kSkyAdd, M[0], M[1], M[2] + 0.2f, R * 3.4f, R * 3.4f, 0.55f, 0.20f, 0.85f, 0.20f * glow * home);   // halo
        c.sprite(kSkyAdd, M[0] + 0.25f * R, M[1], M[2] + 0.1f, R * 1.7f, R * 1.7f, 0.85f, 0.55f, 1.0f, 0.22f * glow * home);
        auto shade = [&](float px, float py, float out[4]) {
            const float r2 = std::min(0.999f, px * px + py * py);
            const float nz = -std::sqrt(1.0f - r2);
            const float lam = std::max(0.0f, px * L[0] + py * L[1] + nz * L[2]);
            const float k = std::pow(lam, 0.7f);
            const float mare = 1.0f - 0.16f * smooth01(0.35f, 0.75f, vnoise(px * 2.3f + 7.0f, 7111u) * vnoise(py * 2.1f + 3.0f, 7113u) * 2.2f);   // darker seas
            out[0] = (0.10f + 0.90f * k) * mare; out[1] = (0.06f + 0.88f * k) * mare; out[2] = (0.22f + 0.78f * k) * mare; out[3] = 1.0f;
        };
        constexpr int kRings = 16, kSegs = 64;   // fine facets: the shading reads smooth
        for (int ri = 0; ri < kRings; ++ri) {
            const float r0 = static_cast<float>(ri) / kRings, r1 = static_cast<float>(ri + 1) / kRings;
            for (int si = 0; si < kSegs; ++si) {
                const float a0 = tau * si / kSegs, a1 = tau * (si + 1) / kSegs, am = 0.5f * (a0 + a1), rm = 0.5f * (r0 + r1);
                float col[4];
                shade(std::cos(am) * rm, std::sin(am) * rm, col);
                float p00[3], p01[3], p10[3], p11[3];
                c.fr.at(M[0] + std::cos(a0) * r0 * R, M[1] + std::sin(a0) * r0 * R, M[2], p00);
                c.fr.at(M[0] + std::cos(a1) * r0 * R, M[1] + std::sin(a1) * r0 * R, M[2], p01);
                c.fr.at(M[0] + std::cos(a0) * r1 * R, M[1] + std::sin(a0) * r1 * R, M[2], p10);
                c.fr.at(M[0] + std::cos(a1) * r1 * R, M[1] + std::sin(a1) * r1 * R, M[2], p11);
                c.tri_world(kSolidAlpha, p00, p10, p11, col);
                if (ri > 0) c.tri_world(kSolidAlpha, p00, p11, p01, col);
            }
        }
        // craters: dark floors with a lit rim on the side facing the light (only where the surface is lit)
        for (int i = 0; i < 16; ++i) {
            const float ang = tau * rnd(7101, i), rr = 0.88f * std::sqrt(rnd(7103, i));
            const float px = std::cos(ang) * rr, py = std::sin(ang) * rr;
            const float cr = (0.07f + 0.17f * rnd(7105, i)) * R * std::sqrt(1.0f - rr * rr * 0.8f);
            float col[4];
            shade(px, py, col);
            const float lit = std::min(1.0f, col[0] * 1.2f);
            if (lit < 0.12f) continue;
            const float x = M[0] + px * R, y = M[1] + py * R;
            c.sprite(kSolidAlpha, x - 0.25f * cr, y - 0.10f * cr, M[2] - 0.01f, cr, cr * 0.9f, col[0] * 0.45f, col[1] * 0.42f, col[2] * 0.55f, 0.75f * lit);
            c.sprite(kSolidAlpha, x + 0.35f * cr, y + 0.12f * cr, M[2] - 0.02f, cr * 0.55f, cr * 0.5f, std::min(1.0f, col[0] * 1.25f), std::min(1.0f, col[1] * 1.25f), std::min(1.0f, col[2] * 1.15f), 0.55f * lit);
        }
        // the lit face glows (added after the grade, so the corner vignette does not dull it)
        c.sprite(kGlowAdd, M[0] + 0.38f * R, M[1] + 0.16f * R, M[2] - 0.08f, R * 0.70f, R * 0.80f, 0.70f, 0.50f, 1.0f, 0.30f * glow);
        // thin bright rim along the lit limb, and a faint earthshine-like violet glow on the night side
        for (int si = 0; si < 20; ++si) {
            const float a0 = -1.35f + 2.7f * si / 20.0f, a1 = -1.35f + 2.7f * (si + 1) / 20.0f;
            const float w = std::sin(pi * (si + 0.5f) / 20.0f);
            const float pa[3] = {M[0] + std::cos(a0) * R * 0.985f, M[1] + std::sin(a0) * R * 0.985f, M[2] - 0.05f};
            const float pb[3] = {M[0] + std::cos(a1) * R * 0.985f, M[1] + std::sin(a1) * R * 0.985f, M[2] - 0.05f};
            const float cc[4] = {1.0f, 0.90f, 1.0f, 0.95f * w * glow};
            c.beam(kGlowAdd, pa, pb, 0.035f, 0.035f, cc, cc);
        }
    }

    // ---- ethereal cosmic nebula mist curling beneath and around the floating islands
    {
        for (int i = 0; i < 28; ++i) {
            const float span = 36.0f;
            const float x = -26.0f + std::fmod(rnd(7001, i) * span + t * (0.18f + 0.12f * (i % 3)) + span * 4.0f, span);
            const float edge = smooth01(-26.0f, -21.0f, x) * (1.0f - smooth01(5.0f, 10.0f, x));
            const float y = -6.6f + (i % 3) * 0.95f + 0.32f * std::sin(t * 0.35f + i);
            const float z = -14.0f + rnd(7003, i) * 16.0f;
            const float br = 0.72f + 0.28f * std::sin(t * 0.25f + i * 1.1f);
            const float mag = 0.5f + 0.5f * std::sin(i * 2.1f);
            c.mist(kFogAlpha, x, y, z, 4.4f + 3.2f * rnd(7005, i), 1.25f + 0.72f * rnd(7007, i),
                   0.42f + 0.20f * mag, 0.20f + 0.08f * (1.0f - mag), 0.74f + 0.16f * (1.0f - mag),
                   0.38f * edge * br, 0.06f * std::sin(i * 1.3f), static_cast<uint32_t>(i * 9 + 3));
        }
        // luminous dream-cloud tendrils drifting past the upper floating islands & cosmic chasm
        for (int i = 0; i < 10; ++i) {
            const float span = 30.0f;
            const float x = -18.0f + std::fmod(rnd(7021, i) * span + t * (0.14f + 0.08f * rnd(7023, i)) + span * 4.0f, span);
            const float edge = smooth01(-18.0f, -13.0f, x) * (1.0f - smooth01(7.0f, 12.0f, x));
            const float y = -1.2f + rnd(7025, i) * 5.5f + 0.3f * std::sin(t * 0.22f + i);
            const float z = -2.0f + rnd(7027, i) * 7.0f;
            const float br = 0.68f + 0.32f * std::sin(t * 0.21f + i * 1.7f);
            c.mist(kSkyAlpha, x, y, z, 3.8f + 2.6f * rnd(7029, i), 1.1f + 0.6f * rnd(7031, i),
                   0.55f, 0.24f, 0.85f, 0.26f * edge * br, 0.08f * std::sin(i), static_cast<uint32_t>(140 + i * 11));
        }
    }

    // ---- grade: deep violet / magenta dream, dark vignette
    const float cen[3] = {0.86f, 0.68f, 0.98f}, edg[3] = {0.26f, 0.07f, 0.40f};
    set_grade(c, cen, edg);
}

} // namespace gdl::scene_render::realm_hub
