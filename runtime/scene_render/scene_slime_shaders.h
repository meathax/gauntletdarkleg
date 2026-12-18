#pragma once
// HLSL of the living slime enemies (scene_slime.inl). Spliced into the scene shader in front of shade_pixel when the option is
// on (SceneRenderer::Impl::slime_shader_source). Two parts:
//   GDL_SLIME       the pixel shader variant of slime cards: the eye ray is intersected with a low goo dome standing on the floor
//                   (height field: dome profile, creeping edge, slide stretch, hit quiver), the hit is written as depth
//                   (SV_Depth; the host moved the card in front of the dome) and shaded as wet translucent slime
//                   (sharp highlights, fresnel environment, wet rim, thin translucent edge, murky glowing core, ripples, bubbles).
//   GDL_SLIME_GLOW  the main pixel shaders: the nearest slimes (Frame slime_glow: view position, packed 8-bit rgb; at most 12)
//                   tint the lit surfaces around them (slime_n: count, strength, reach).
// Draw constants of a slime card (DrawCB::slime, set by slime_batch):
//   slime[0] xyz floor centre (view space), w radius      slime[1] xyz world up (view space), w dome height
//   slime[2] xyz world X axis (view space), w clock (s)   slime[3] xy slide direction (world x, z), z slide amount 0..1, w seconds since the last hit
//   slime[4] uv rectangle of the card (Glide units): centre, half size     slime[5] rgb hue of the slime's texture, w seed
//   slime[6] x hit strength, y glow gain, z handedness of the view (world Z = cross(X, up) * z), w reserved
// Every pattern is a function of the clock and of world-anchored floor coordinates around the slime: nothing is advected with a
// re-estimated velocity, so nothing can jump.

namespace gdl::scene_render {

inline const char* const kSlimeHlsl = R"HLSL(
// ---- living slime enemies (scene_slime.inl, scene_slime_shaders.h)
static const uint SLIME_DRAW = 2097152u;      // rtpad2 bit 21
static float3 g_slime_n = float3(0.0, 0.0, -1.0);
static float g_slime_emit = 0.0;
bool slime_draw_px() { return (rtpad2 & SLIME_DRAW) != 0u && !(flags & (F_SCREEN | F_EXACT)); }

#ifdef GDL_SLIME_GLOW
static float3 g_pool_n = float3(0.0, 0.0, 0.0);      // acid pool: its goo normal for the ray-traced G-buffer (0 = none)
float slg_hash(float2 p) { float3 q = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973)); q += dot(q, q.yzx + 33.33); return frac((q.x + q.y) * q.z); }
float slg_noise(float2 p) {
    const float2 c = floor(p), f = frac(p), u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(slg_hash(c), slg_hash(c + float2(1.0, 0.0)), u.x), lerp(slg_hash(c + float2(0.0, 1.0)), slg_hash(c + float2(1.0, 1.0)), u.x), u.y);
}
float3 slg_world(VsOut i) { return float3(world_x.w + dot(world_x.xyz, i.vp.xyz), world_y.w + dot(world_y.xyz, i.vp.xyz), world_z.w + dot(world_z.xyz, i.vp.xyz)); }
float3 slg_rgb(float w) { return fmod(floor(w / float3(1.0, 256.0, 65536.0)), 256.0) / 255.0; }   // packed 8-bit colour

// green light of the nearest slimes on the surfaces around them (bounded loop, most pixels leave at the distance test)
float3 slime_floor_glow(VsOut i, float3 nrm, float3 base) {
    float3 n = nrm;
    if (dot(n, i.vp.xyz) > 0.0) n = -n;
    float3 sum = float3(0.0, 0.0, 0.0);
    [loop] for (uint k = 0; k < (uint)slime_n.x; ++k) {
        const float4 g = slime_glow[k];
        const float3 d = g.xyz - i.vp.xyz;
        const float d2 = dot(d, d);
        const float r2 = slime_n.z * slime_n.z;
        if (d2 >= r2) continue;
        const float fall = 1.0 - d2 / r2;
        const float facing = saturate(dot(n, d) * rsqrt(max(d2, 1e-4)) * 0.75 + 0.25);
        sum += slg_rgb(g.w) * (fall * fall * facing);
    }
    // a little light of its own as well, so that the halo still shows on a dark floor
    return (base + 0.05) * sum * slime_n.y * (1.0 - fog_share(i));
}

// Goo on the floor round the slimes: the contact shadow and wet halo of each body, the wet streak a slime leaves as it slides
// (drying over kTrailLife seconds), and the puddle a dead slime or a broken generator leaves (soaks in over kSplatLife). One
// wet-floor look: darker, goo-tinted, glossy while fresh (a rippled sheen of the scene light and the sky), a thin bright edge.
float3 slime_floor_marks(VsOut i, float3 c, inout float3 base, float3 nrm) {
    const float3 U = world_y.xyz;                                       // world up in view space
    float3 n = nrm;
    if (dot(n, i.vp.xyz) > 0.0) n = -n;
    const float upk = smoothstep(0.55, 0.8, dot(n, U));
    if (upk <= 0.0) return c;
    const float3 wp = slg_world(i);
    const float t = slime_m.z;
    float wet = 0.0, gloss = 0.0, shadow = 0.0, edge = 0.0, emit = 0.0, film = 0.0, layer = 0.0;
    float3 goo = float3(0.0, 0.0, 0.0);
    float gw = 0.0;
    // under and round each living slime
    [loop] for (uint k = 0; k < (uint)slime_n.x; ++k) {
        const float4 f = slime_foot[k];
        const float3 d = wp - f.xyz;
        if (abs(d.y) > f.w * 0.6) continue;
        const float2 dx = d.xz / f.w;
        const float r2 = dot(dx, dx);
        if (r2 > 5.0) continue;
        const float r = sqrt(r2);
        const float wob = (slg_noise(d.xz * (2.2 / f.w) + f.xz) - 0.5) * 0.45;
        const float halo = 1.0 - smoothstep(1.0, 1.55, r + wob);
        shadow = max(shadow, exp(-r2 * 1.6) * 0.62);
        wet = max(wet, halo * 0.85);
        gloss = max(gloss, halo * 0.6);
        edge = max(edge, halo * (1.0 - halo) * 4.0 * 0.5);
        goo += slg_rgb(slime_glow[k].w) * halo; gw += halo;
        emit = max(emit, exp(-r2 * 0.7) * 0.10);
    }
    // trails
    [loop] for (uint g = 0; g < (uint)slime_m.x; ++g) {
        const float4 b = slime_trail_b[g];
        const float3 db = wp - b.xyz;
        if (dot(db, db) > b.w * b.w) continue;
        float4 p0 = slime_trail[g * 8u];
        const float width = floor(p0.w / 8.0) / 20.0;
        [loop] for (uint k = 1u; k < 8u; ++k) {
            const float4 p1 = slime_trail[g * 8u + k];
            if (p1.w < 0.0) break;
            const float2 s = p1.xz - p0.xz;
            const float sl = max(length(s), 1e-3);
            const float2 q = wp.xz - p0.xz;
            const float h = saturate(dot(q, s) / (sl * sl));
            const float dist = length(q - s * h);
            if (abs(wp.y - lerp(p0.y, p1.y, h)) < width * 1.2 && dist < width * 1.4) {
                const float a0 = p0.w - floor(p0.w / 8.0) * 8.0, a1 = p1.w - floor(p1.w / 8.0) * 8.0;
                const float age = lerp(a0, a1, h);
                const float life = saturate(1.0 - age / 4.5);
                // the streak narrows as it dries; its edge wanders (noise fixed to the floor)
                const float wob = (slg_noise(wp.xz * (1.3 / width)) - 0.5) * 0.6 * width;
                const float w = width * (0.55 + 0.45 * life);
                const float cov = (1.0 - smoothstep(w * 0.55, w, dist + wob)) * smoothstep(0.0, 0.25, life);
                wet = max(wet, cov * (0.35 + 0.5 * life));
                gloss = max(gloss, cov * life * life);
                layer = max(layer, cov * life * 0.35);
                film = max(film, cov * life * (1.0 - saturate(dist / max(w, 1e-3))));   // the glossy middle of a fresh streak
                edge = max(edge, cov * (1.0 - cov) * 4.0 * life * 0.6);
                goo += float3(0.35, 0.9, 0.2) * cov; gw += cov;
            }
            p0 = p1;
        }
    }
    // splats
    [loop] for (uint s2 = 0; s2 < (uint)slime_m.y; ++s2) {
        const float4 sp = slime_splat[s2];
        const float3 d = wp - sp.xyz;
        if (abs(d.y) > sp.w * 0.7 || dot(d.xz, d.xz) > sp.w * sp.w * 4.0) continue;
        const float4 pp = slime_splat_p[s2];
        const float age = pp.x, seed = pp.y * 6.2831853;
        const float grow = 0.55 + 0.45 * smoothstep(0.0, 0.35, age) + 0.12 * smoothstep(0.5, 6.0, age);   // splashes out, then creeps a little
        const float2 q = d.xz / (sp.w * grow);
        const float th = atan2(q.y, q.x);
        const float lobes = 1.0 + 0.22 * sin(3.0 * th + seed) + 0.13 * sin(5.0 * th - seed * 2.3) + (slg_noise(q * 2.5 + seed) - 0.5) * 0.3;
        const float r = length(q) / lobes;
        float cov = 1.0 - smoothstep(0.82, 1.0, r);
        // droplets thrown round it
        const float sector = floor((th / 6.2831853 + 0.5) * 11.0);
        const float hs = slg_hash(float2(sector, seed * 3.1));
        const float da = (frac((th / 6.2831853 + 0.5) * 11.0) - 0.5) * 0.55;
        const float dr = length(float2(length(q) - (1.15 + 0.35 * hs), da));
        cov = max(cov, (1.0 - smoothstep(0.06 + 0.06 * hs, 0.12 + 0.08 * hs, dr)) * step(0.55, hs));
        const float fresh = exp(-age / 2.2), stay = 1.0 - smoothstep(6.0, 10.0, age);
        wet = max(wet, cov * (0.45 + 0.5 * fresh) * stay);
        gloss = max(gloss, cov * fresh);
        layer = max(layer, cov * fresh);                                 // a body of goo on the floor while fresh
        edge = max(edge, cov * (1.0 - cov) * 4.0 * fresh);
        goo += slg_rgb(pp.w) * cov * stay; gw += cov * stay;
        emit = max(emit, cov * exp(-age * 3.0) * 0.25);
        shadow = max(shadow, cov * fresh * 0.25);
    }
    if (wet + shadow <= 0.002) return c;
    const float fogk = fog_share(i);
    goo = gw > 1e-3 ? goo / gw : float3(0.4, 1.0, 0.2);
    wet *= upk; gloss *= upk; edge *= upk; shadow *= upk; layer *= upk;
    // the soaked floor: darker, tinted by the goo
    const float3 tint = lerp(float3(1.0, 1.0, 1.0), goo * 0.85 + 0.08, 0.55);
    c *= 1.0 - shadow;
    c = lerp(c, c * tint * 0.5, wet);
    base = lerp(base * (1.0 - shadow), base * tint * 0.6, wet);
    c = lerp(c, goo * 0.26 + c * 0.35, layer * 0.75);                  // fresh goo: its own deep green over the soaked floor
    base = lerp(base, goo * 0.4, layer * 0.6);
    // glossy while fresh: a rippled sheen (world-anchored, slow), the sky in the film, a bright wet edge
    const float2 rp = wp.xz * 2.6;
    const float2 grad = float2(slg_noise(rp + float2(t * 0.05, 0.0)) - slg_noise(rp + float2(0.37, t * 0.04)),
                               slg_noise(rp.yx + 3.1 - t * 0.03) - slg_noise(rp.yx + 7.7)) * 0.30;
    const float3 V = normalize(-i.vp.xyz);
    const float3 nw = normalize(n + (world_x.xyz * grad.x + world_z.xyz * grad.y) * gloss);
    float3 L = -light.xyz;
    L = dot(L, L) > 0.01 ? normalize(L) : U;
    const float spec = pow(saturate(dot(nw, normalize(L + V))), 45.0) * 0.7 * saturate(light.w + 0.3);
    const float3 sky = lerp(performance.yzw, fogc.rgb, 0.3) + 0.08;
    const float F = min(0.04 + 0.96 * pow(1.0 - saturate(dot(nw, V)), 5.0), 0.3);   // no pale wash at grazing views
    const float3 add = (spec * float3(0.95, 1.0, 0.9) + sky * F * 0.35) * gloss + lerp(goo, float3(1.0, 1.0, 1.0), 0.45) * edge * 0.35 + goo * emit +
                       (sky * 0.20 + goo * 0.05) * film * upk;
    return c + add * (1.0 - fogk);
}

// Acid trap pool (the green-barrel poison laid on the floor, slime_pool_object): the same wet goo as the slimes. The painted cloud
// gives the hue; the surface is a slowly turning, world-anchored film with sharp gloss, fresnel sky, bubbles that swell and pop and
// a bright wet rim; the middle is darker, murky goo.
float3 slime_pool_shade(VsOut i, float3 c, inout float3 base, float3 nrm) {
    const float3 wp = slg_world(i);
    const float3 org = slime0.xyz;
    const float R = slime0.w;
    const float t = slime_m.z, seed = slime1.x * 6.2831853;
    const float2 q = (wp.xz - org.xz) / R;                              // -1..1 across the pool
    const float rr = length(q);
    const float3 U = world_y.xyz;
    const float3 V = normalize(-i.vp.xyz);
    // slow currents: the pattern turns about the centre at a constant rate
    const float ang = t * 0.08 + seed;
    const float2 qr = float2(q.x * cos(ang) - q.y * sin(ang), q.x * sin(ang) + q.y * cos(ang));
    const float2 cp = qr * 3.0 + float2(slg_noise(qr * 2.0 + t * 0.04), slg_noise(qr * 2.0 - 4.0 - t * 0.035)) * 1.2;
    const float e = 0.08;
    const float n0 = slg_noise(cp);
    float2 gr = float2(slg_noise(cp + float2(e, 0.0)) - n0, slg_noise(cp + float2(0.0, e)) - n0) / e * 0.10;
    // bubbles: one per cell, swelling and popping
    const float2 bq = q * 2.2 + seed;
    const float2 cell = floor(bq), f = frac(bq) - 0.5;
    const float h1 = slg_hash(cell), h2 = slg_hash(cell + 7.7), h3 = slg_hash(cell + 3.3);
    const float ph = frac(t / (2.2 + 2.4 * h1) + h2);
    const float2 bc = (float2(h2, h3) - 0.5) * 0.3;
    const float bd = length(f - bc);
    const float brad = (0.13 + 0.15 * h3) * smoothstep(0.0, 0.85, ph) * step(0.35, h1) * (1.0 - smoothstep(0.75, 0.9, rr));
    float bubble = 0.0, spray = 0.0;
    if (ph < 0.88) {
        bubble = 1.0 - smoothstep(brad * 0.8, brad, bd);
        gr += (f - bc) / max(brad, 1e-3) * bubble * 0.9;
    } else {
        const float k = (ph - 0.88) / 0.12;
        spray = (1.0 - smoothstep(0.0, 0.04, abs(bd - brad * (1.0 + 1.5 * k)))) * (1.0 - k) * step(0.35, h1);
    }
    const float3 n = normalize(U - (world_x.xyz * gr.x + world_z.xyz * gr.y));
    g_pool_n = n;
    const float tmax = max(c.r, max(c.g, c.b));
    const float3 hue = tmax > 0.02 ? saturate(c / tmax) : float3(0.4, 1.0, 0.2);
    const float rim = smoothstep(0.70, 0.86, rr) * (1.0 - smoothstep(0.90, 1.0, rr));
    const float deep = saturate(1.0 - rr / 0.75);
    float3 L = -light.xyz;
    L = dot(L, L) > 0.01 ? normalize(L) : U;
    const float lit = 0.5 + 0.5 * saturate(light.w);
    const float3 H = normalize(L + V), Hg = normalize(normalize(U + V * 0.7) + V);
    const float spec = pow(saturate(dot(n, H)), 120.0) * 2.2 * saturate(light.w + 0.4) + pow(saturate(dot(n, Hg)), 80.0) * 0.20;
    const float F = 0.04 + 0.96 * pow(1.0 - saturate(dot(n, V)), 5.0);
    const float3 sky = lerp(performance.yzw, fogc.rgb, 0.3) + 0.12;
    // body: murky and deep in the middle, a brighter translucent film towards the edge, slow glow from inside
    float3 col = lerp(hue * 0.55 * lit, hue * hue * 0.10 + 0.01, deep * (0.75 + 0.25 * n0));
    col += hue * (0.10 + 0.08 * sin(t * 1.3 + seed)) * (1.0 - deep * 0.5);
    col += sky * F * 0.55 + spec * float3(0.95, 1.0, 0.88);
    col += lerp(hue, float3(1.0, 1.0, 1.0), 0.5) * rim * 0.45 + float3(0.75, 1.0, 0.6) * (bubble * 0.10 + spray * 0.8);
    base = lerp(hue * 0.5, hue * 0.12, deep);
    return lerp(col, c, fog_share(i));
}
#endif

#ifdef GDL_SLIME
static float2 sl_dir, sl_j;
static float sl_sn, sl_R, sl_H, sl_t, sl_seed, sl_hs, sl_lod;   // sl_lod: 0 at about 10 px across the screen .. 1 from 60 px
static float sl_ph, sl_amp, sl_sq, sl_bend, sl_L, sl_E, sl_D, sl_rk, sl_hk;
static float sl_cw, sl_cr;                                       // crawl wave: front reach, rear pull (phase by distance)

float sl_hash(float2 p) {
    float3 q = frac(float3(p.xyx) * float3(0.1031, 0.1030, 0.0973));
    q += dot(q, q.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}
float sl_noise(float2 p) {
    const float2 c = floor(p), f = frac(p);
    const float2 u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(sl_hash(c), sl_hash(c + float2(1.0, 0.0)), u.x), lerp(sl_hash(c + float2(0.0, 1.0)), sl_hash(c + float2(1.0, 1.0)), u.x), u.y);
}
// Motion state (scene_slime_motion.h, set per draw): sl_dir heading, sl_sn slide stretch, sl_hs hit ring (signed spring),
// sl_ph / sl_amp crawl phase (cycles, by distance) / strength, sl_j jelly lean (radii), sl_sq squash, sl_bend turn swing,
// sl_L lunge (< 0 gather, > 0 surge), sl_E emerge (0 flat .. 1), sl_D death collapse (0 .. 1); sl_rk / sl_hk the body's
// radius / height multipliers (SlimeMotion::body_scale).

// normalised radius of a floor point p (world-anchored axes, world units from the centre): 1 = the edge of the goo.
// lead: -1 rear .. 1 front along the heading.
float slime_rho(float2 p, out float lead) {
    const float2 side = float2(-sl_dir.y, sl_dir.x);
    // jelly lean: the body's footprint follows its top a little
    const float2 pj = p - sl_j * (0.30 * sl_R);
    float a = dot(pj, sl_dir), b = dot(pj, side);
    const float an = a / sl_R;
    // the body swings out behind a turn: its long axis bends (both ends towards the outside of the turn)
    const float ab = clamp(an, -1.5, 1.5);
    b += sl_bend * sl_R * (0.55 * ab * ab - 0.12);
    // along the heading: the front reaches out while the rear pulls in, a quarter cycle apart (crawl); slide and surge stretch it
    const float Lp = max(sl_L, 0.0), Lm = min(sl_L, 0.0);
    const float front = 1.0 + 0.45 * sl_sn + 0.20 * sl_amp * sl_cw + 0.70 * Lp + 0.30 * Lm;
    const float rear = 1.0 + 0.10 * sl_sn - 0.16 * sl_amp * sl_cr + 0.15 * Lp + 0.30 * Lm;
    const float st = lerp(rear, front, smoothstep(-0.4 * sl_R, 0.4 * sl_R, a));
    const float2 q = float2((a - (0.15 * sl_sn + 0.30 * Lp) * sl_R) / st, b * (1.0 + 0.15 * sl_sn + 0.10 * sl_amp * sl_cw + 0.25 * Lp));
    lead = clamp(q.x / sl_R, -1.0, 1.0);
    const float th = atan2(p.y, p.x);                                     // world-anchored angle: integer harmonics only (no seam)
    const float t = sl_t, s = sl_seed * 6.2831853;
    // an irregular, lobed puddle outline (a fixed shape of its own plus slow creep)
    float creep = 0.10 * sin(2.0 * th + s * 3.0) + 0.06 * sin(3.0 * th + 0.50 * t + s) + 0.04 * sin(5.0 * th - 0.73 * t + s * 2.7);
    // pseudopods: two families of lobes that reach out and pull back slowly (broader when small on the screen: no aliasing);
    // calmer while it crawls (the crawl carries the motion then)
    const float sharp = lerp(4.0, 10.0, sl_lod);
    const float pod1 = pow(saturate(sin(2.0 * th + 0.21 * t + s * 5.0)), sharp) * (0.55 + 0.45 * sin(0.57 * t + s * 1.7));
    const float pod2 = pow(saturate(sin(3.0 * th - 0.16 * t + s * 1.3)), sharp * 1.4) * (0.5 + 0.5 * sin(0.43 * t + s * 3.1 + 2.0));
    creep += (0.26 * pod1 + 0.18 * pod2) * (1.0 - 0.5 * sl_amp) * (1.0 - 0.6 * Lp);
    creep += 0.09 * sl_hs * sin(4.0 * th + s);                             // a hit wobbles the outline
    creep += 0.14 * sl_D * sin(5.0 * th + s * 2.3);                        // a dying body runs out unevenly
    return length(q) / (sl_R * sl_rk * (1.0 + creep));
}
float slime_base_height(float rho, float lead, float2 p) {
    const float s = saturate(1.0 - rho * rho);
    float h = sl_H * s * (0.40 + 0.60 * s);                               // thick centre, thin edge hugging the floor
    h *= 1.0 + 0.30 * sl_sn * lead + 0.25 * max(sl_L, 0.0) * lead;          // the leading edge piles up
    h *= 1.0 + 0.30 * sl_amp * sin(6.2831853 * sl_ph - lead * 2.8);        // the crawl hump runs from the rear to the front
    h *= 1.0 + (0.05 + 0.05 * (1.0 - sl_amp)) * sin(sl_t * 1.3 + sl_seed * 31.0);   // slow breathing, deeper at rest
    h *= 1.0 + 0.5 * sl_hs * cos(rho * 5.0 - 0.6);                        // a hit sends a standing ring through the body
    h *= saturate(1.0 + 0.9 * dot(p, sl_j) / sl_R);                       // jelly lean: the top lags behind / runs ahead
    return h * sl_hk;
}
// surface detail (normal and colour only, not the silhouette): slow ripple and bubbles that swell and pop
float slime_detail(float2 p, float rho, out float pop) {
    const float2 n = p / sl_R;
    const float2 drift = float2(0.11, 0.07) * sl_t;
    const float r = sl_noise(n * 2.3 + drift + sl_seed * 17.0) * 0.65 + sl_noise(n * 4.9 - drift * 1.6 + sl_seed * 5.0) * 0.35;
    float d = (r - 0.5) * 0.12 * sl_H;
    const float2 bp = n * lerp(1.5, 2.6, sl_lod) + sl_seed * 13.0;    // fewer, bigger bubbles when small
    const float2 cell = floor(bp), f = frac(bp) - 0.5;
    const float h1 = sl_hash(cell), h2 = sl_hash(cell + 7.31), h3 = sl_hash(cell + 3.17);
    pop = 0.0;
    [branch] if (h1 < 0.5 && rho < 0.78) {
        const float period = 2.4 + 3.0 * h2;
        const float life = frac(sl_t / period + h3);
        const float2 c = (float2(h2, h3) - 0.5) * 0.36;
        const float rb = 0.20 + 0.14 * h1;
        const float dist = length(f - c);
        const float swell = smoothstep(0.0, 0.82, life) * step(life, 0.86);
        const float x = dist / max(rb * swell, 1e-3);
        d += sqrt(saturate(1.0 - x * x)) * 0.30 * sl_H * swell;
        if (life > 0.86) { const float k = (life - 0.86) / 0.14; const float e = (dist - rb * (0.6 + 1.2 * k)) / 0.035; pop = exp(-e * e) * (1.0 - k); }
    }
    return d;
}
float slime_height(float2 p, out float rho, out float pop) {
    float lead;
    rho = slime_rho(p, lead);
    pop = 0.0;
    if (rho >= 1.0) return 0.0;
    return slime_base_height(rho, lead, p) + slime_detail(p, rho, pop) * saturate((1.0 - rho) * 6.0) * lerp(0.5, 1.0, sl_lod);
}

PsOut slime_shade(VsOut i, out float3 base) {
    PsOut o;
    base = slime5.rgb;
    sl_R = slime0.w; sl_H = slime1.w; sl_t = slime2.w; sl_seed = slime5.w;
    sl_dir = dot(slime3.xy, slime3.xy) > 1e-6 ? normalize(slime3.xy) : float2(1.0, 0.0);
    clip(slime6.w - 0.5);                                                  // the body is gone (offline death checks)
    sl_sn = slime3.z; sl_hs = slime3.w; sl_D = slime6.x;
    sl_ph = slime7.x; sl_amp = slime7.y; sl_j = slime7.zw;
    sl_sq = slime8.x; sl_bend = slime8.y; sl_L = slime8.z; sl_E = slime8.w;
    sl_cw = sin(6.2831853 * sl_ph); sl_cr = sin(6.2831853 * sl_ph - 1.9);
    // = SlimeMotion::body_scale
    const float Ec = max(sl_E, 0.0);
    sl_rk = (0.35 + 0.65 * min(Ec, 1.0)) * (1.0 + 0.18 * max(Ec - 1.0, 0.0)) * (1.0 + 0.22 * sl_sq) * (1.0 + 0.5 * sl_D);
    sl_hk = max(pow(min(Ec, 1.3), 1.5) * (1.0 - 0.45 * sl_sq) * (1.0 - 0.5 * min(sl_L, 0.0) - 0.25 * max(sl_L, 0.0)) * (1.0 - 0.88 * sl_D), 0.0);
    clip(sl_hk - 1e-3);                                                    // not risen yet / fully run out
    const float3 C = slime0.xyz, U = slime1.xyz, X = slime2.xyz;
    const float px = sl_R * viewp.x / max(C.z, 0.1) * rt.x / max(screen.x, 1.0);   // its radius in target pixels
    sl_lod = smoothstep(10.0, 60.0, px);
    const float3 Zs = cross(X, U) * slime6.z;
    const float3 dv = normalize(i.vp.xyz);
    const float3 ro = float3(dot(-C, X), dot(-C, U), dot(-C, Zs));         // the eye in the slime's floor frame
    const float3 rd = float3(dot(dv, X), dot(dv, U), dot(dv, Zs));
    // the ray inside the bounding cylinder (radius Rb, floor to Hb)
    // = SlimeMotion::bounds (slime_batch sizes the card from it)
    const float jl = length(sl_j), Lp = max(sl_L, 0.0);
    const float Rb = sl_R * (max(sl_rk, 1.0) * (1.85 + 0.9 * sl_sn + 0.35 * sl_amp + 1.9 * Lp + 0.15 * abs(sl_hs)) + 0.3 * jl + 1.2 * abs(sl_bend));
    const float Hb = sl_H * (sl_hk * (1.0 + 0.3 * sl_sn + 0.25 * Lp) * (1.0 + 0.3 * sl_amp) * 1.1 * (1.0 + 0.5 * abs(sl_hs)) * (1.0 + 1.4 * jl) + 0.45);
    const float A = max(dot(rd.xz, rd.xz), 1e-8), B = dot(ro.xz, rd.xz), Cc = dot(ro.xz, ro.xz) - Rb * Rb;
    const float disc = B * B - A * Cc;
    clip(disc);
    const float sq = sqrt(max(disc, 0.0));
    float t0 = (-B - sq) / A, t1 = (-B + sq) / A;
    if (abs(rd.y) > 1e-6) {
        const float ta = (Hb - ro.y) / rd.y, tb = -ro.y / rd.y;
        t0 = max(t0, min(ta, tb)); t1 = min(t1, max(ta, tb));
    } else if (ro.y < 0.0 || ro.y > Hb) t1 = -1.0;
    t0 = max(t0, 0.0);
    clip(t1 - t0);
    // march on the dome profile (silhouette), refine by bisection
    float ta = t0, tb = t1;
    bool hit = false;
    const uint steps = px < 30.0 ? 8u : 14u;
    [loop] for (uint k = 1u; k <= steps; ++k) {
        const float tc = lerp(t0, t1, float(k) / float(steps));
        const float3 pc = ro + rd * tc;
        float lead;
        const float rho = slime_rho(pc.xz, lead);
        if (rho < 1.0 && pc.y < slime_base_height(rho, lead, pc.xz)) { tb = tc; hit = true; break; }
        ta = tc;
    }
    clip(hit ? 1.0 : -1.0);
    [unroll] for (uint b = 0u; b < 5u; ++b) {
        const float tm = 0.5 * (ta + tb);
        const float3 pm = ro + rd * tm;
        float lead;
        const float rho = slime_rho(pm.xz, lead);
        if (rho < 1.0 && pm.y < slime_base_height(rho, lead, pm.xz)) tb = tm; else ta = tm;
    }
    const float th = tb;
    const float2 p = (ro + rd * th).xz;
    // surface normal of the full height field (dome + ripple + bubbles)
    const float eps = sl_R * 0.035;
    float rho, pop, r1, r2, p1, p2;
    const float h0 = slime_height(p, rho, pop);
    const float hx = slime_height(p + float2(eps, 0.0), r1, p1);
    const float hz = slime_height(p + float2(0.0, eps), r2, p2);
    const float3 nl = normalize(float3(-(hx - h0) / eps, 1.0, -(hz - h0) / eps));
    float3 n = normalize(X * nl.x + U * nl.y + Zs * nl.z);
    const float3 V = -dv;
    if (dot(n, V) < 0.02) n = normalize(n + V * (0.02 - dot(n, V)));
    const float3 P = dv * th;
    o.depth = screen.z / max(P.z, screen.z);
    // colour identity: the hue of the arcade texture, with its own picture laid over the dome
    const float2 q = clamp(p / (sl_R * 1.1), -1.0, 1.0);
    const float2 uv = ((slime4.xy + q * slime4.zw) * uvx.xy + uvx.zw) * uvs.xy;
    const float4 tx = tex0.SampleLevel(s_cc, uv, 0.0);
    const float tmax = max(tx.r, max(tx.g, tx.b));
    const float3 hue = saturate(slime5.rgb);
    const float3 albedo = lerp(hue, tmax > 0.05 ? tx.rgb / tmax : hue, 0.30 * saturate(tx.a * 2.0)) * 0.92;
    base = albedo;
    const float thick = saturate(h0 / max(sl_H, 1e-3));
    // light
    float3 L = -light.xyz;
    L = dot(L, L) > 0.01 ? normalize(L) : normalize(U + V * 0.3);
    const float lightk = lerp(0.65, 1.0, saturate(light.w));
    const float ndl = saturate(dot(n, L)), ndv = saturate(dot(n, V));
    const float F = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);
    const float nh = saturate(dot(n, normalize(L + V)));
    // gloss: a sharp highlight close up; small on the screen a broader, still bright one that survives (no sub-pixel speck)
    const float spec = (pow(nh, lerp(60.0, 260.0, sl_lod)) * lerp(1.5, 4.0, sl_lod) + pow(nh, 44.0) * 0.30) * (0.35 + 0.65 * ndl);
    // a wet glint the play camera always sees (a soft light above and behind the eye), strongest when small
    const float3 Lg = normalize(U * 1.0 + V * 0.6 - X * 0.35);
    const float glint = pow(saturate(dot(n, normalize(Lg + V))), lerp(40.0, 160.0, sl_lod)) * lerp(0.8, 0.35, sl_lod);
    // body: murky, saturated depth in the thick core; thin parts let light through and read lighter
    // (darker than before: the floor seen through it and the bright rim / glint carry the shape)
    const float3 murk = albedo * albedo * 0.035;
    const float thin = 1.0 - thick;
    float3 col = lerp(murk, albedo * 0.6, 0.08 + 0.92 * thin * thin) * (0.45 + 0.55 * ndl) * lightk;
    // glowing core (light from inside the goo, slow pulse), hottest and a little yellower in the middle
    const float core = pow(thick, 1.6) * (0.8 + 0.2 * sin(sl_t * 1.7 + sl_seed * 9.0));
    col += (albedo * (0.12 + 0.55 * core) + lerp(albedo, float3(0.9, 1.0, 0.55), 0.35) * core * core * 0.24) * slime6.y;
    // wet surface: environment by fresnel (sky above, its own green below), sharp highlights of the scene light
    const float3 sky = lerp(performance.yzw, fogc.rgb, 0.3) + 0.12;
    col += lerp(albedo * 0.25, sky * lerp(float3(1.0, 1.0, 1.0), albedo, 0.55), saturate(dot(n, U) * 0.5 + 0.5)) * F * 0.5;
    col += float3(1.0, 1.0, 0.94) * spec * lightk + lerp(albedo, float3(1.0, 1.0, 0.94), 0.6) * glint;
    // wet meniscus where the goo meets the floor, bubbles popping, a hit flaring the glow
    // the rim is at least about 1.5 pixels wide so that it never breaks up at the play camera
    const float rw = max(0.17, 1.6 / max(px, 1.0));
    const float rim = smoothstep(0.95 - rw, 0.95 - rw * 0.25, rho) * (1.0 - smoothstep(0.96, 1.0, rho));
    col += lerp(albedo, float3(1.0, 1.0, 1.0), 0.5) * rim * lerp(0.80, 0.45, sl_lod);
    col += lerp(albedo, float3(1.0, 1.0, 1.0), 0.6) * pop * 0.8;
    col += albedo * abs(sl_hs) * 0.6;
    // the game's own hit flash (impact colour in rtpad0, strength in rtpad1)
    if ((rtpad1 & 255u) != 0u) {
        const float3 flash = float3(rtpad0 & 255u, (rtpad0 >> 8u) & 255u, (rtpad0 >> 16u) & 255u) / 255.0;
        const float k = float(rtpad1 & 255u) / 255.0;
        col = lerp(col, flash, k * k * 0.42) + flash * (1.0 - ndv) * k * 0.48;
    }
    // opacity: the floor shows through the thin edge; reflections and the rim are surface light
    float a = saturate(lerp(0.32, 0.86, smoothstep(0.0, 0.5, thick)) + F * 0.20 + rim * 0.40 + (spec + glint) * 0.25);
    col = lerp(col, fogc.rgb, fog_share(i));
    g_slime_n = n;
    g_slime_emit = saturate(core * 0.6 * slime6.y);
    if (smokep.w > 0.5 && blend_src == 1) col *= a;                       // pso() blends with source factor ONE here (blend bias path)
    o.col = float4(col, a);
    // as shade_pixel: a point behind the previous camera (prv.w <= 0) has no previous screen position: zero motion, never inf / NaN
    const float2 nc = i.cur.xy / i.cur.w, np = i.prv.w > 1e-4 ? i.prv.xy / i.prv.w : nc;
    o.mv = (np - nc) * float2(0.5 * rt.x, -0.5 * rt.y);
    return o;
}
#endif
)HLSL";

} // namespace gdl::scene_render
