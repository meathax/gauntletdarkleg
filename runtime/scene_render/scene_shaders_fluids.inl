R"HLSL(
// ---- fluids in the main pixel shader (docs/NEXTGEN_OPTIONS_fluids.md): lava (kind 1) and ice (kind 2), rtpad2 bits 12..13.
// Only with water_quality above off. Lava: a molten ramp over the texture's own cracks, slow irregular breathing, glow that
// ignores the baked dimming of the light map and is not fogged out. Ice: fresnel reflection of the level's sky, sun glints,
// bluish transmission, a faint inner layer and frost glitter; the reflection stays out of dark baked corners.
float fl_hash(float2 p) { return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453); }
float fl_noise(float2 p) {
    const float2 i0 = floor(p), f = frac(p), u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(fl_hash(i0), fl_hash(i0 + float2(1, 0)), u.x), lerp(fl_hash(i0 + float2(0, 1)), fl_hash(i0 + float2(1, 1)), u.x), u.y);
}
float3 fl_world(VsOut i) {
    return float3(world_x.w + dot(world_x.xyz, i.vp.xyz), world_y.w + dot(world_y.xyz, i.vp.xyz), world_z.w + dot(world_z.xyz, i.vp.xyz));
}
#ifdef GDL_FLUIDS
uint fluid_tier() { return (rtpad2 >> 14u) & 3u; }      // water_quality: 1 standard, 2 enhanced, 3 ultra
float3 water_waves(float2 p, float t, uint tier, float2 fdir, float fs, float fphase);      // defined with the water pass below
float water_caustic(float2 p, float t, uint tier);
// flow of the scrolling texture of this draw (host: particle.xy = world xz velocity in world units per second, particle.zw = world xz displacement)
void fluid_flow_dir(VsOut i, out float2 dir, out float speed) {
    dir = float2(1.0, 0.0); speed = 0.0;
    const float m = length(particle.xy);
    if (m > 1e-4) { dir = particle.xy / m; speed = min(m, 8.0); }      // world units per second
}
// how far the picture has travelled over the surface since the scroll began, as a world xz displacement (computed per-batch in double precision on the host:
// avoids inverting noisy 2x2 pixel-quad ddx/ddy derivatives which amplified quantization into horizontal scanline streaks as the scroll phase grew).
float2 fluid_flow_shift(VsOut i) {
    return particle.zw;
}
// opaque water (a river or moat the game draws solid, a scrolling texture): animated ripple normals along the flow, fresnel
// reflection of the level's sky, sun glints and light patterns moving over the texture. No refraction: nothing is seen through it.
float3 water_surface_shade(VsOut i, float3 c, float3 base, float3 nrm) {
    const float fogk = fog_share(i);
    const float3 V = normalize(-i.vp.xyz);
    float3 ng = nrm;
    if (dot(ng, V) < 0.0) ng = -ng;
    const float3 wp = fl_world(i);
    float2 fdir; float fspeed;
    fluid_flow_dir(i, fdir, fspeed);
    float3 n = ng;
    const float up_facing = dot(ng, world_y.xyz);
    if (up_facing > 0.35) {
        const float3 w = water_waves(wp.xz, jit.z, max(fluid_tier(), 1u), fdir, fspeed, length(fluid_flow_shift(i)));
        const float3 slope = float3(-w.x, 0.0, -w.y) * 0.30;
        n = normalize(ng + (world_x.xyz * slope.x + world_z.xyz * slope.z) * smoothstep(0.35, 0.8, up_facing));
    }
    const float ndv = saturate(dot(n, V));
    const float F = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);
    const float3 R = reflect(-V, n);
    const float up_r = saturate(dot(R, world_y.xyz) * 0.5 + 0.5);
    const float3 sky = lerp(fogc.rgb * 0.9, performance.yzw, pow(up_r, 0.55));
    const float3 L = normalize(-light.xyz);
    const float sun = saturate(light.w);
    const float rl = saturate(dot(R, L));
    const float glint = pow(rl, 380.0) * 2.4 + pow(rl, 40.0) * 0.12;
    const float lit = smoothstep(0.06, 0.5, saturate(texture_luma(c) / max(texture_luma(base), 0.05)));
    const float caust = water_caustic(wp.xz, jit.z, max(fluid_tier(), 1u));
    c *= 1.0 + 0.22 * caust * lit * (1.0 - F);
    if (((rtpad2 >> 16u) & 1u) == 0u) c += (sky * F * 0.95 + glint * sun * float3(1.0, 0.96, 0.86)) * (0.5 + 0.5 * lit) * (1.0 - fogk);   // else the water resolve reflects
    // fast water breaks into white speckle
    if (fspeed > 0.05) {
        const float s = fl_noise(wp.xz * 3.1 + jit.z * float2(1.3, 0.9)) * 0.6 + fl_noise(wp.xz * 6.3 - jit.z * 0.7) * 0.4;
        c += float3(0.55, 0.62, 0.65) * smoothstep(0.66, 0.92, s) * saturate(fspeed * 0.7) * 0.22 * lit * (1.0 - fogk);
    }
    return c;
}
// ---- lavaice (docs/NEXTGEN_OPTIONS_fluids.md section 12): lava as molten rock, ice as solid ice. Both are procedural in world space (no texture
// lattice, no triangle seams); the arcade texture only gives the macro colour (a blur taken by hand: no mips without anisotropic filtering).
float lv_hash(float2 c) {
    const uint2 u = uint2(int2(floor(c)));
    uint h = u.x * 1597334677u ^ u.y * 3812015801u;
    h = (h ^ (h >> 15u)) * 0x2c1b3c6du;
    h ^= h >> 12u;
    return float(h >> 8u) * (1.0 / 16777216.0);
}
// two values from one hash (the Voronoi cells need two per cell, nine cells per pixel)
float2 lv_h2(float2 c) {
    const uint2 u = uint2(int2(floor(c)));
    uint h = u.x * 1597334677u ^ u.y * 3812015801u;
    h = (h ^ (h >> 15u)) * 0x2c1b3c6du;
    h ^= h >> 12u;
    h *= 0x297a2d39u;
    return float2(float(h & 0xFFFFu), float(h >> 16u)) * (1.0 / 65536.0);
}
float lv_noise(float2 p) {
    const float2 i0 = floor(p), f = frac(p), u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(lv_hash(i0), lv_hash(i0 + float2(1, 0)), u.x), lerp(lv_hash(i0 + float2(0, 1)), lv_hash(i0 + float2(1, 1)), u.x), u.y);
}
float lv_fbm(float2 p, uint oct) {
    float s = 0.0, a = 0.5, norm = 0.0;
    [loop] for (uint k = 0; k < oct; ++k) {
        s += a * lv_noise(p); norm += a;
        p = float2(1.6 * p.x + 1.2 * p.y, -1.2 * p.x + 1.6 * p.y) + 17.3;
        a *= 0.5;
    }
    return s / norm;
}
// cells: x = distance to the nearest point, y = (second - nearest) distance (0 on the border between two cells), z = hash of the nearest cell;
// the points wander slowly with t (t = 0 keeps them still: ice)
float3 lv_vor(float2 p, float t) {
    const float2 ip = floor(p), fp = p - ip;
    float f1 = 8.0, f2 = 8.0, id = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            const float2 g = float2(x, y);
            const float2 h = lv_h2(ip + g);
            float sa, ca;
            sincos(t * (0.07 + 0.09 * h.y) + 6.2831853 * h.x, sa, ca);
            const float2 o = 0.5 + 0.40 * float2(sa, ca);
            const float2 r = g + o - fp;
            const float d = dot(r, r);
            if (d < f1) { f2 = f1; f1 = d; id = h.x; } else if (d < f2) { f2 = d; }
        }
    }
    const float s1 = sqrt(f1);
    return float3(s1, sqrt(f2) - s1, id);
}
// still cells (ice): the points do not move, no sine
float3 lv_vor_s(float2 p) {
    const float2 ip = floor(p), fp = p - ip;
    float f1 = 8.0, f2 = 8.0, id = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            const float2 g = float2(x, y);
            const float2 h = lv_h2(ip + g);
            const float2 r = g + 0.15 + 0.7 * h - fp;
            const float d = dot(r, r);
            if (d < f1) { f2 = f1; f1 = d; id = h.x; } else if (d < f2) { f2 = d; }
        }
    }
    const float s1 = sqrt(f1);
    return float3(s1, sqrt(f2) - s1, id);
}
// normal bent by a height field (surface gradient, Mikkelsen): dHdx / dHdy are the screen derivatives of the height in world units
float3 lv_bump(float3 n, float3 P, float dHdx, float dHdy, float k) {
    const float3 dpdx = ddx_fine(P), dpdy = ddy_fine(P);
    const float3 r1 = cross(dpdy, n), r2 = cross(n, dpdx);
    const float det = dot(dpdx, r1);
    if (abs(det) < 1e-12) return n;
    const float3 grad = sign(det) * (dHdx * r1 + dHdy * r2);
    return normalize(abs(det) * n - k * grad);
}
// macro colour of the arcade texture: seven taps (centre and a ring)
float3 lv_macro_colour(VsOut i, float ring) {
    const float2 tuv = (flags & F_AFFINE) ? i.uvn : i.uv;
    uint tw, th;
    tex0.GetDimensions(tw, th);
    const float2 btx = 1.0 / max(float2(tw, th), float2(1.0, 1.0));
    float3 blur = tex0.SampleLevel(s_ww, tuv, 0).rgb;
    [unroll] for (uint bk = 0; bk < 6; ++bk) {
        const float ba = float(bk) * 1.0471976;
        blur += tex0.SampleLevel(s_ww, tuv + float2(cos(ba), sin(ba)) * btx * ring, 0).rgb;
    }
    return blur * (1.0 / 7.0);
}
// cheap macro colour: centre and three taps
float3 lv_macro_colour3(VsOut i, float ring) {
    const float2 tuv = (flags & F_AFFINE) ? i.uvn : i.uv;
    uint tw, th;
    tex0.GetDimensions(tw, th);
    const float2 btx = 1.0 / max(float2(tw, th), float2(1.0, 1.0));
    float3 blur = tex0.SampleLevel(s_ww, tuv, 0).rgb;
    blur += tex0.SampleLevel(s_ww, tuv + float2(1.0, 0.0) * btx * ring, 0).rgb;
    blur += tex0.SampleLevel(s_ww, tuv + float2(-0.5, 0.866) * btx * ring, 0).rgb;
    blur += tex0.SampleLevel(s_ww, tuv + float2(-0.5, -0.866) * btx * ring, 0).rgb;
    return blur * 0.25;
}
// wide macro colour (13 taps, two rings): averages the blotches of a tiling art texture away
float3 lv_macro_colour_wide(VsOut i, float r1, float r2) {
    const float2 tuv = (flags & F_AFFINE) ? i.uvn : i.uv;
    uint tw, th;
    tex0.GetDimensions(tw, th);
    const float2 btx = 1.0 / max(float2(tw, th), float2(1.0, 1.0));
    float3 blur = tex0.SampleLevel(s_ww, tuv, 0).rgb;
    [unroll] for (uint bk = 0; bk < 6; ++bk) {
        const float ba = float(bk) * 1.0471976;
        blur += tex0.SampleLevel(s_ww, tuv + float2(cos(ba), sin(ba)) * btx * r1, 0).rgb;
        blur += tex0.SampleLevel(s_ww, tuv + float2(cos(ba + 0.5235988), sin(ba + 0.5235988)) * btx * r2, 0).rgb;
    }
    return blur * (1.0 / 13.0);
}
// molten rock colour from its temperature: dark red, red, orange, deep yellow; never white (lesson 61944)
float3 lava_ramp(float T) {
    const float3 a = float3(0.030, 0.002, 0.0), b = float3(0.42, 0.035, 0.0), c = float3(0.95, 0.20, 0.010), d = float3(1.0, 0.43, 0.040),
                 e = float3(1.0, 0.66, 0.12), f = float3(1.0, 0.80, 0.28);
    float3 r = lerp(a, b, smoothstep(0.08, 0.30, T));
    r = lerp(r, c, smoothstep(0.30, 0.50, T));
    r = lerp(r, d, smoothstep(0.50, 0.68, T));
    r = lerp(r, e, smoothstep(0.68, 0.86, T));
    return lerp(r, f, smoothstep(0.86, 1.0, T));
}
// one layer of the lava flow carried a distance trav along the flow: temperature, crust (1 = crusted plate, 0 = open melt), height
float3 lava_layer(float2 q, float2 pc, float trav, float stretch, float foot, float macro, float breath, float2 wq, float t, uint tier) {
    // plates
    const float S1 = 3.6;
    const float2 pp = float2((pc.x - 0.7 * trav) * stretch, pc.y) / S1 + wq * 0.225;      // wobble of the plates 75% below the old 0.9 (user, 2026-11-30)
    const float3 v1 = lv_vor(pp, t);
    const float cell_h = 0.5 + 0.5 * sin(6.2831853 * v1.z + t * (0.020 + 0.030 * v1.z));      // each plate slowly thickens and re-melts
    const float K = smoothstep(0.42, 0.58, 0.55 * macro + 0.45 * cell_h);
    const float fcell = foot / S1;
    const float wcr = 0.055 + 0.11 * breath;
    const float crack = 1.0 - smoothstep(wcr * 0.35, wcr + fcell * 1.2, v1.y);
    const float halo = 1.0 - smoothstep(0.0, 0.42 + fcell, v1.y);
    // the melt: fine flow noise at the full flow speed, with dark scum floating on it
    const float2 mq = float2((pc.x - trav) * stretch, pc.y);
    const float fn = lv_fbm(mq / 1.7 + wq * 0.3, 2u);
    const float fn2 = lv_noise(mq / 0.55 + float2(t * 0.15, -t * 0.1));
    const float scum = smoothstep(0.56, 0.70, lv_fbm(mq / 0.9 + 5.5, 2u));
    const float Tmol = (0.52 + 0.80 * (fn - 0.5) + 0.22 * (fn2 - 0.5)) * (1.0 - 0.62 * scum);
    float Tcr = 0.040 + 0.20 * halo * halo + crack * (0.66 + 0.30 * fn);
    if (tier >= 3u && K > 0.35) {                       // second plate scale: hairline cracks in the crust (only where there is crust)
        const float3 v2 = lv_vor(pp * 2.7 + 11.0, t * 1.3);
        Tcr += (1.0 - smoothstep(0.012, 0.05 + foot / (S1 / 2.7), v2.y)) * 0.22 * (0.4 + 0.6 * breath);
    }
    // heights: plates are domes between their cracks, the melt rolls in slow viscous swells
    const float H = 0.25 * (K * (0.10 * smoothstep(0.0, 0.30, v1.y) + 0.030 * lv_noise(q * 2.7)) + (1.0 - K) * 0.04 * lv_fbm(mq / 2.6, 2u));      // relief 75% lower (user, 2026-11-30)
    return float3(lerp(Tmol, Tcr, K), K, H);
}
// Lava is molten rock, not water: a thick, slow, viscous flow under a dark cooled crust that has broken into plates. The plates are carried a
// little slower than the melt (flow of the scrolling texture, else a slow creep), crack along their borders (the crack width breathes) and
// thicken or re-melt one by one. Light is emission (HDR, saturated: the bloom takes it), the crust is dull basalt lit by the level's light.
// No fresnel, no sky mirror, no ripples, no foam: at most a soft sheen on the molten parts.
float3 lava_shade(VsOut i, float3 c, float3 base, float3 nrm) {
    const float t = jit.z;
    const uint tier = max(fluid_tier(), 1u);
    const float3 wp = fl_world(i);
    const float fogk = fog_share(i);
    const float3 V = normalize(-i.vp.xyz);
    float3 n0 = nrm;
    if (dot(n0, V) < 0.0) n0 = -n0;
    const float3 wn = normalize(float3(dot(world_x.xyz, n0), dot(world_y.xyz, n0), dot(world_z.xyz, n0)));
    const bool flat_surface = wn.y > 0.55;
    // pattern plane: floors and pools use the ground plane, walls (lava falls) the wall plane with the flow running down
    const float2 q = flat_surface ? wp.xz : (abs(wn.x) > abs(wn.z) ? float2(wp.z, wp.y) : float2(wp.x, wp.y));
    float2 fd = float2(0.62, 0.78);
    float fsp = 0.16;                                    // a pool or floor that does not scroll creeps slowly
    {
        float2 sd; float ss;
        fluid_flow_dir(i, sd, ss);
        if (ss > 0.02) { fd = sd; fsp = min(ss, 4.0); }
    }
    if (!flat_surface) { fd = float2(0.0, -1.0); fsp = max(fsp, 0.9); }
    const float2 sd2 = float2(-fd.y, fd.x);
    const float2 pc = float2(dot(q, fd), dot(q, sd2));
    const float stretch = 1.0 / (1.0 + 0.45 * saturate(fsp / 2.5));
    const float foot = max(length(float2(ddx(q.x), ddx(q.y))), length(float2(ddy(q.x), ddy(q.y))));
    // macro: slow patches of hot and cooled lava, no lattice
    const float2 mw = float2(lv_noise(q * 0.05 + 3.1), lv_noise(q * 0.05 + 9.7)) - 0.5;
    const float macro = saturate((lv_fbm(q * 0.028 + mw * 2.0 + fd * (0.002 * t), 2u) - 0.5) * 2.4 + 0.5);
    const float2 wq = float2(lv_noise(q * 0.31 + t * 0.05 + 1.7), lv_noise(q * 0.31 - t * 0.04 + 8.2)) - 0.5;
    const float breath = lv_noise(q * 0.21 + float2(t * 0.06, -t * 0.045));
    // The flow is two layers that each travel a short way and fade out while the other takes over (flow mapping). The travel must stay
    // short: the speed comes from screen derivatives of the uv (per-pixel error, and it varies across affine-mapped triangles), so a
    // distance of the whole scroll (thousands of world units after minutes of play) or of speed x game time scrambled the plates into
    // squiggles (lesson: lava corrupts after a long scroll). The phase offset by a smooth noise keeps the fades from pulsing in step.
    const float Tc = 4.0;
    const float ph0 = frac(t / Tc + lv_noise(q * 0.07 + 2.3));
    const float ph1 = frac(ph0 + 0.5);
    const float w1 = smoothstep(0.2, 0.8, abs(2.0 * ph0 - 1.0));      // 1 while layer 0 resets, 0 while layer 1 resets
    const float3 L = lerp(lava_layer(q, pc, fsp * Tc * ph0, stretch, foot, macro, breath, wq, t, tier),
                          lava_layer(q, pc, fsp * Tc * ph1, stretch, foot, macro, breath, wq, t, tier), w1);
    const float K = L.y;
    float T = L.x;
    const float3 blur = lv_macro_colour3(i, 6.0);
    T += clamp(texture_luma(base) - texture_luma(blur), -0.3, 0.3) * 0.25 * (1.0 - K);
    T = saturate(T);
    const float H = L.z;
    const float3 nb = lv_bump(n0, i.vp.xyz, ddx(H), ddy(H), 3.0);
    const float3 Ld = normalize(-light.xyz);
    const float sun = saturate(light.w);
    const float lit = clamp(texture_luma(c) / max(texture_luma(base), 0.05), 0.12, 1.25);
    // hue of this lava (hell, mount ...) from the arcade art
    const float3 hue = blur / max(max(blur.r, blur.g), max(blur.b, 0.05));
    const float3 tint = lerp(float3(1.0, 1.0, 1.0), clamp(hue / float3(1.0, 0.5, 0.12), 0.55, 1.5), 0.35);
    const float3 emit = lava_ramp(T) * tint * (0.85 + 0.55 * T);
    const float3 basalt = lerp(float3(0.036, 0.029, 0.027), clamp(blur * 0.10, 0.0, 0.14), 0.2) * (0.55 + 0.9 * lv_noise(q * 2.1 + 5.0));
    const float3 crust = basalt * (0.35 + 0.75 * lit) * (0.65 + 0.75 * saturate(dot(nb, Ld)) * sun);
    const float molten = smoothstep(0.10, 0.34, T);
    float3 col = lerp(crust, emit, molten);
    const float3 Hh = normalize(V + Ld);
    col += float3(1.0, 0.55, 0.22) * pow(saturate(dot(nb, Hh)), 24.0) * 0.10 * sun * molten + float3(1.0, 0.8, 0.6) * pow(saturate(dot(nb, Hh)), 60.0) * 0.05 * sun * (1.0 - molten) * K;
    col += max(fogc.rgb - col, 0.0) * fogk * lerp(1.0, 0.45, molten);
    return col;
}
// Animated dual-layer interference caustics (band-limited so zero aliasing at distance)
float env_caustic_pattern(float2 p, float t, float foot) {
    const float fade = 1.0 - smoothstep(0.18, 0.55, foot);
    if (fade <= 0.01) return 0.0;
    const float2 a = p * 0.72 + float2(t * 0.42, -t * 0.31);
    const float2 b = float2(p.x * 0.54 - p.y * 0.48, p.x * 0.48 + p.y * 0.54) + float2(-t * 0.35, t * 0.27);
    const float w1 = abs(sin(a.x + 0.65 * sin(a.y * 1.3 + t * 0.5)) + sin(a.y + 0.65 * cos(a.x * 1.15 - t * 0.4)));
    const float w2 = abs(sin(b.x + 0.60 * cos(b.y * 1.25 - t * 0.45)) + sin(b.y + 0.60 * sin(b.x * 1.2 + t * 0.35)));
    const float u = saturate(1.0 - 0.52 * min(w1, w2));
    const float c = u * u * u * sqrt(u);
    return c * fade;
}
// Projected wall/arch/ceiling water caustics onto geometry near/above water volumes
float3 water_caustics_add(VsOut i, float3 nrm, float3 base, float foot) {
    const float3 wp = fl_world(i);
    float3 wn = float3(0.0, 1.0, 0.0);
    bool have_n = false;
    float sum = 0.0;
    [loop] for (uint k = 0; k < (uint)water_n.x; ++k) {
        const float4 b = water_box[k];
        const float top = water_top[k >> 2][k & 3];
        if (wp.y < top - 1.5 || wp.y > top + 12.5) continue;
        const float3 q = float3(clamp(wp.x, b.x, b.z), top, clamp(wp.z, b.y, b.w));
        const float3 d = wp - q;
        const float d2 = dot(d, d);
        if (d2 >= 144.0) continue;
        if (!have_n) {
            float3 n = nrm;
            if (dot(n, i.vp.xyz) > 0.0) n = -n;
            wn = normalize(float3(dot(world_x.xyz, n), dot(world_y.xyz, n), dot(world_z.xyz, n)));
            have_n = true;
        }
        // Strongest on vertical walls, arches, bridge undersides and hero legs facing the water surface
        const float dist = max(sqrt(d2), 0.05);
        const float att = saturate(1.0 - dist / 12.0);
        const float face = saturate(dot(wn, -d / dist) * 0.55 + 0.45) * smoothstep(0.96, 0.55, wn.y);
        const float h_fade = smoothstep(-0.8, 0.35, wp.y - top) * (1.0 - smoothstep(4.5, 12.0, wp.y - top));
        sum += att * att * face * h_fade;
    }
    [branch] if (sum <= 0.004) return 0.0;
    const float2 cp = float2(wp.x + wp.z * 0.55, wp.y * 1.15 - wp.z * 0.45);
    const float pat = env_caustic_pattern(cp, jit.z, foot);
    const int realm = (int)(water_n.z + 0.5);
    float3 tint = float3(0.42, 0.78, 0.88);
    if (realm == 4) tint = float3(0.46, 0.88, 0.52);        // forest marsh emerald caustics
    else if (realm == 3 || realm == 5) tint = float3(0.70, 0.88, 0.72); // desert/temple oasis aqua-gold
    else if (realm == 7 || realm == 1) tint = float3(0.48, 0.68, 0.86); // castle/town cool moonlight water ripples
    return base * tint * (min(sum, 1.2) * pat * water_n.y * 0.42) * (1.0 - fog_share(i));
}
// Light the lava throws on what stands near it: full glow with RT off, plus animated molten caustic ripples even on RT frames
float lava_glow_sum(VsOut i, float3 nrm) {
    const float3 wp = fl_world(i);
    float3 wn = float3(0.0, 1.0, 0.0);
    bool have_n = false;
    float sum = 0.0;
    [loop] for (uint k = 0; k < (uint)lava_n.x; ++k) {
        const float4 b = lava_box[k];
        const float top = lava_top[k >> 2][k & 3];
        const float3 q = float3(clamp(wp.x, b.x, b.z), top, clamp(wp.z, b.y, b.w));
        const float3 d = wp - q;
        const float d2 = dot(d, d);
        if (d2 >= 196.0) continue;                         // beyond 14 units: no light (most pixels leave here, before the normal is built)
        if (!have_n) {
            float3 n = nrm;
            if (dot(n, i.vp.xyz) > 0.0) n = -n;
            wn = normalize(float3(dot(world_x.xyz, n), dot(world_y.xyz, n), dot(world_z.xyz, n)));
            have_n = true;
        }
        const float dist = max(sqrt(d2), 0.05);
        const float att = saturate(1.0 - dist / 14.0);
        sum += att * att * saturate(dot(wn, -d / dist) * 0.65 + 0.35);
    }
    return min(sum, 1.3);
}
// Ice is a hard, rigid solid: no waves, no ripples. Clear blue-white body that deepens with thickness, fractures and trapped bubbles in two depth
// layers (seen with parallax, so they sit below the surface), pressure ridges, frost and wind-drifted snow on top, a sharp mirror on the clear
// parts only (the resolve pass adds it; frost and snow are rough: gloss falls to zero there). Where the game scrolls the texture (a frozen river)
// the whole pattern slides along rigidly and slowly, like a drifting floe.
float2 ice_plane(float3 wp, float3 wn) {
    const float3 a = abs(wn);
    return a.y >= max(a.x, a.z) ? wp.xz : (a.x >= a.z ? float2(wp.z, wp.y) : float2(wp.x, wp.y));
}
// ridges, frost, snow and the normal they make. q = pattern plane position, wn = world normal, n0 = view-space normal facing the viewer
// fade of a pattern of the given period (pattern-plane units) once a pixel covers more than ~1/8 of it: detail finer than a few pixels
// only aliases, and on drifting ice/water the aliasing reads as a flickering speckle (foot = pattern units per pixel)
float ice_detail(float period, float foot) { return 1.0 - smoothstep(period * 0.125, period * 0.33, foot); }
float ice_foot(float2 q) { return max(length(float2(ddx_fine(q.x), ddx_fine(q.y))), length(float2(ddy_fine(q.x), ddy_fine(q.y)))); }
float3 ice_surface(VsOut i, float3 n0, float3 wn, float2 q, bool bumped, out float gloss, out float frost, out float snow) {
    const float up = saturate(wn.y);
    const float foot = ice_foot(q);
    float H = 0.0;
    if (bumped) {
        const float ridge = pow(saturate(1.0 - abs(2.0 * lv_noise(q * 0.23 + 4.3) - 1.0)), 7.0);
        H = ridge * 0.07 + 0.012 * lv_noise(q * 3.7) * ice_detail(1.0 / 3.7, foot);
    }
    // two-octave fbm of lv_fbm with the second octave only where it can matter: below these first-octave values the result is under the thresholds (same picture)
    const float2 pf = q * 0.55 + 21.0;
    const float n1f = lv_noise(pf);
    float fn = 0.0;
    if (n1f > 0.31) fn = (2.0 * n1f + lv_noise(float2(1.6 * pf.x + 1.2 * pf.y, -1.2 * pf.x + 1.6 * pf.y) + 17.3)) * (1.0 / 3.0);
    frost = smoothstep(0.54, 0.80, fn) * (0.35 + 0.65 * up);
    const float sw = (lv_noise(q * 0.08 + float2(11.3, 5.9)) - 0.5) * 1.4;
    const float2 ps = float2(q.x * 0.10 + sw * 0.18, q.y * 0.34 - sw * 0.32) + float2(7.7, 3.1);
    const float n1s = lv_noise(ps);
    float sn = 0.0;
    if (n1s > 0.35) sn = (2.0 * n1s + lv_noise(float2(1.6 * ps.x + 1.2 * ps.y, -1.2 * ps.x + 1.6 * ps.y) + 17.3)) * (1.0 / 3.0);
    // drifts are broken up by a fine mottle and soft edges so they read as wind-swept snow/slush rather than hard white cutouts
    snow = smoothstep(0.55, 0.78, sn) * smoothstep(0.5, 0.85, up);
    // (soft, lower-frequency mottle: the former hard 2.3/unit holes made a leopard speckle that shimmered as the water drifted;
    // it fades to its mean where it gets too fine for the pixel)
    if (snow > 0.0) {
        const float mk = ice_detail(1.0 / 1.5, foot);
        const float w = 0.12 + 1.2 * foot * 1.5;                                    // edge width grows with the footprint
        const float m = smoothstep(0.50 - 0.22 - w, 0.50 + 0.22 + w, lv_noise(q * 1.5 + 17.0));
        snow *= lerp(0.72, 0.48 + 0.52 * m, mk) * 0.72;
    }
    gloss = saturate(1.0 - max(snow, frost * 0.80));
    return bumped ? lv_bump(n0, i.vp.xyz, ddx_fine(H), ddy_fine(H), 2.2) : n0;
}
float3 ice_shade(VsOut i, float3 c, float3 base, float3 nrm) {
    const float t = jit.z;
    const uint tier = max(fluid_tier(), 1u);
    const float fogk = fog_share(i);
    const float3 V = normalize(-i.vp.xyz);
    float3 n0 = nrm;
    if (dot(n0, V) < 0.0) n0 = -n0;
    const float3 wn = normalize(float3(dot(world_x.xyz, n0), dot(world_y.xyz, n0), dot(world_z.xyz, n0)));
    const float3 Vw = float3(dot(world_x.xyz, V), dot(world_y.xyz, V), dot(world_z.xyz, V));
    float3 wp = fl_world(i);
    wp.xz -= fluid_flow_shift(i) * 0.5;                              // 0 where the game does not scroll the texture
    const float2 q = ice_plane(wp, wn);
    const float foot = ice_foot(q);
    float gloss, frost, snow;
    const float3 nb = ice_surface(i, n0, wn, q, true, gloss, frost, snow);
    const float up = saturate(wn.y);
    // view ray through the ice: shift per unit of depth in the pattern plane
    const float3 aw = abs(wn);
    float2 vin; float vn;
    if (aw.y >= max(aw.x, aw.z)) { vin = Vw.xz; vn = abs(Vw.y); }
    else if (aw.x >= aw.z) { vin = float2(Vw.z, Vw.y); vn = abs(Vw.x); }
    else { vin = Vw.xy; vn = abs(Vw.z); }
    const float2 par = vin / max(vn, 0.28) * 0.76;
    const float3 blur = lv_macro_colour3(i, 14.0);
    const float L = clamp(texture_luma(c) / max(texture_luma(base), 0.05), 0.12, 1.3);
    // body: thin ice is pale, thick ice deep blue-green; the arcade colour only tints it
    const float th = saturate((lv_noise(q * 0.05 + 40.0) - 0.5) * 2.6 + 0.5);
    const float3 deep = lerp(float3(0.36, 0.70, 0.94), float3(0.02, 0.17, 0.42), th);
    const float bright = clamp(texture_luma(blur) * 2.4, 0.30, 1.2);                   // keep the authored depth: dark ice stays dark
    float3 col = lerp(deep * bright, blur * float3(0.80, 1.0, 1.25), 0.40);
    col *= lerp(1.0, clamp(base / max(blur, float3(0.04, 0.04, 0.04)), 0.75, 1.3), 0.10);
    // layer A (0.45 below): fracture patches; layer B (1.3 below): coarse bluer fractures
    const float wn1 = lv_noise(q * 0.45 + 2.0);
    const float2 wa = float2(wn1, frac(wn1 * 11.73 + 0.31)) - 0.5;      // fractures are not a regular lattice (the second component from the same noise: one lookup less)
    const float2 qa = q - par * 0.45 + wa * 1.3, qb = q - par * 1.3 - wa * 2.2;
    // the fracture masks first: where a mask is zero the Voronoi search is not run (same picture)
    float fa = 0.0, fb = 0.0;
    const float ma = smoothstep(0.38, 0.78, lv_noise(qa * 0.30 + 3.0));
    if (ma > 0.04) {
        const float3 va = lv_vor_s(qa / 2.2);
        fa = (1.0 - smoothstep(0.0, 0.030 + 0.8 * foot / 2.2, va.y)) * ma * (0.35 + 0.65 * va.z);
    }
    if (tier >= 3u) {
        const float mb = smoothstep(0.35, 0.72, lv_noise(qb * 0.2 + 13.0));
        if (mb > 0.04) {
            const float3 vb = lv_vor_s(qb / 4.8 + 7.0);
            fb = (1.0 - smoothstep(0.0, 0.04 + 0.8 * foot / 4.8, vb.y)) * mb * (0.4 + 0.6 * vb.z);
        }
    }
    // trapped bubbles (0.8 below): flattened lenses with a bright core and a dark rim
    float bub = 0.0, rim = 0.0;
    if (tier >= 3u) {
        const float2 qc = (q - par * 0.8) * 2.2;
        const float2 cell = floor(qc);
        const float2 hh = lv_h2(cell);
        if (hh.x > 0.55 && hh.x > 0.80 - 0.25 * lv_noise(q * 0.12)) {
            const float2 dd = (frac(qc) - (0.25 + 0.5 * hh.yx)) * float2(1.0, 1.5);
            const float r = 0.10 + 0.14 * lv_hash(cell + 7.0);
            const float d = length(dd);
            bub = 1.0 - smoothstep(r * 0.55, r, d);
            rim = smoothstep(r * 0.60, r * 0.85, d) * (1.0 - smoothstep(r * 0.85, r * 1.15, d));
        }
    }
    col = lerp(col, float3(0.74, 0.90, 1.0), fa * 0.42);
    col = lerp(col, float3(0.30, 0.55, 0.90), fb * 0.35);
    col = lerp(col, float3(0.92, 0.98, 1.0), bub * 0.45);
    col *= 1.0 - rim * 0.22;
    const float3 Ld = normalize(-light.xyz);
    const float sun = saturate(light.w);
    const float ndl = saturate(dot(nb, Ld));
    const float3 Lc = clamp(c / max(base, float3(0.03, 0.03, 0.03)), 0.0, 1.4);       // the level's baked light, with its colour
    col *= 0.16 + 0.62 * Lc;
    col += float3(0.05, 0.12, 0.20) * (0.4 + 0.6 * ndl * sun) * L;      // light carried through the ice
    // frost: fine white crystals on the cold side; snow drifts on top
    const float crystal = frost > 0.05 ? 1.0 + 0.30 * (lv_noise(q * 14.0) - 0.5) * ice_detail(1.0 / 14.0, foot) : 1.0;
    col = lerp(col, float3(0.84, 0.91, 0.97) * (0.40 + 0.60 * L) * crystal, frost * 0.68);
    col = lerp(col, float3(0.93, 0.96, 1.00) * (0.30 + 0.55 * L + 0.35 * ndl * sun), snow);
    // sharp specular and sky mirror (the resolve pass takes over where it runs): clear parts only
    const float ndv = saturate(dot(nb, V));
    const float F = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);
    const float3 R = reflect(-V, nb);
    const float up_r = saturate(dot(R, world_y.xyz) * 0.5 + 0.5);
    const float3 sky = lerp(fogc.rgb * 0.9, performance.yzw, pow(up_r, 0.6));
    const float rl = saturate(dot(R, Ld));
    const float spec = pow(rl, 150.0) * 1.7 + pow(rl, 22.0) * 0.20;
    if (((rtpad2 >> 16u) & 1u) == 0u) col += (sky * F * 1.15 + spec * sun * float3(1.0, 0.97, 0.9)) * (0.45 + 0.55 * L) * gloss;
    // glitter of frost and snow crystals that catch the view
    const float h = lv_hash(floor(q * 26.0));
    const float flick = pow(saturate(sin(dot(V, float3(h, 1.0 - h, h * 0.7 + 0.2)) * 46.0 + h * 6.2831)), 14.0) * step(0.975, h);
    col += flick * ice_detail(1.0 / 26.0, foot) * L * float3(0.85, 0.97, 1.0) * (0.35 * gloss + 0.9 * max(frost, snow)) * (0.35 + 0.65 * up);
    col += max(fogc.rgb - col, 0.0) * fogk;
    return col;
}
// Goo (sludge, tar): thick, slow, glossy, translucent at the crests. Own material: no waves, no foam, no water mirror. Black-brown and
// heavy (slime is not shaded). Swells are advected value noise (viscous), bubbles rise and leave a
// bright rim, the sun makes a tight wet highlight on the swells.
float3 goo_shade(VsOut i, float3 c, float3 base, float3 nrm) {
    const float t = jit.z;
    const uint tier = max(fluid_tier(), 1u);
    const float3 wp = fl_world(i);
    const float fogk = fog_share(i);
    const float3 V = normalize(-i.vp.xyz);
    float3 n0 = nrm;
    if (dot(n0, V) < 0.0) n0 = -n0;
    const float3 wn = normalize(float3(dot(world_x.xyz, n0), dot(world_y.xyz, n0), dot(world_z.xyz, n0)));
    const float2 q = ice_plane(wp, wn);
    float2 fd = float2(0.0, 1.0);
    float fsp = 0.05;
    float2 trv = float2(0.0, 1.0) * (fsp * t);
    {
        float2 sd; float ss;
        fluid_flow_dir(i, sd, ss);
        if (ss > 0.02) { fd = sd; fsp = min(ss, 3.0); trv = fluid_flow_shift(i); }
    }
    if (wn.y < 0.55) { fd = float2(0.0, -1.0); fsp = max(fsp, 0.25); trv = fd * (fsp * t); }      // drips and runs on walls go down
    const float2 mq = q - trv * 0.8;
    const float2 warp = float2(lv_noise(mq * 0.7 + 3.0 + t * 0.03), lv_noise(mq * 0.7 + 9.0 - t * 0.02)) - 0.5;
    const float h = lv_fbm(mq / 1.5 + warp * 1.4, tier >= 2u ? 4u : 3u);
    const float H = (h - 0.5) * 0.14;
    const float3 nb = lv_bump(n0, i.vp.xyz, ddx(H), ddy(H), 2.5);
    const float3 blur = lv_macro_colour(i, 5.0);
    const float3 Ld = normalize(-light.xyz);
    const float sun = saturate(light.w);
    const float3 Lc = clamp(c / max(base, float3(0.03, 0.03, 0.03)), 0.0, 1.4);
    const float ndl = saturate(dot(nb, Ld));
    const float3 deepc = float3(0.010, 0.009, 0.007), midc = float3(0.060, 0.050, 0.034), glowc = float3(0.20, 0.12, 0.05);
    const float gloss = 0.65, glow = 0.04;
    float3 col = lerp(deepc, midc, smoothstep(0.30, 0.72, h));
    col *= lerp(float3(1, 1, 1), clamp(blur / max(max(blur.r, blur.g), max(blur.b, 0.05)) * 1.4, 0.6, 1.4), 0.25);
    col *= (0.25 + 0.80 * Lc) * (0.65 + 0.55 * ndl * sun);
    // light from inside at the swell crests
    col += glowc * glow * smoothstep(0.50, 0.85, h) * (1.0 - fogk);
    // bubbles rise: lens with a bright rim
    float rim = 0.0, core = 0.0;
    if (tier >= 2u) {
        const float2 bq = mq * 3.4 + float2(0.0, -t * 0.30);
        const float2 cell = floor(bq);
        const float2 hh = lv_h2(cell);
        if (hh.x > 0.62) {
            const float r = 0.12 + 0.20 * hh.y;
            const float d = length(frac(bq) - (0.5 + 0.28 * (hh - 0.5)));
            core = 1.0 - smoothstep(r * 0.5, r, d);
            rim = smoothstep(r * 0.55, r * 0.9, d) * (1.0 - smoothstep(r * 0.9, r * 1.2, d));
        }
    }
    col = lerp(col, glowc * 0.9, core * 0.25 * gloss);
    col += float3(0.75, 1.0, 0.75) * rim * 0.35 * gloss * sun;
    // wet highlight of the sun on the swells and a faint sky sheen
    const float3 Hh = normalize(V + Ld);
    const float ndh = saturate(dot(nb, Hh));
    const float F = 0.04 + 0.96 * pow(1.0 - saturate(dot(nb, V)), 5.0);
    const float3 sky = lerp(fogc.rgb * 0.9, performance.yzw, 0.6);
    col += (pow(ndh, 110.0) * 1.1 + pow(ndh, 16.0) * 0.07) * sun * gloss * float3(1.0, 0.97, 0.9) + sky * F * 0.35 * gloss;
    col += max(fogc.rgb - col, 0.0) * fogk;
    return col;
}
#endif

struct ShadeRtCache {
    float3 n_gbuf;
    float roughness, metal, emission, relief_gain, map_emis, fog_s;
    float3 map_albedo;
    bool maps;
    float cm_rough, cm_hair, cm_metal, cm_skin, cm_emit;
    float3 cm_n;
    bool has_cm;
    float3 vp_dx, vp_dy, ng;
};
static ShadeRtCache g_rt_cache;

#ifndef GDL_SOLID_OPAQUE
// Real-time procedural living mist (spfx.w ~ 2) and volumetric cloud (spfx.w ~ 3) for the stage-select hub.
float hub_hash(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}
float hub_noise(float2 p) {
    const float2 i0 = floor(p), f = p - i0;
    const float2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    return lerp(lerp(hub_hash(i0), hub_hash(i0 + float2(1.0, 0.0)), u.x),
                lerp(hub_hash(i0 + float2(0.0, 1.0)), hub_hash(i0 + float2(1.0, 1.0)), u.x), u.y);
}
float hub_fbm(float2 p, int oct) {
    const float2x2 rot = float2x2(0.80, 0.60, -0.60, 0.80);
    float s = 0.0, amp = 0.52;
    [unroll] for (int k = 0; k < 4; ++k) {
        if (k >= oct) break;
        s += amp * hub_noise(p);
        p = mul(rot, p) * 2.03 + float2(17.1, 31.7);
        amp *= 0.50;
    }
    return s;
}
)HLSL"
