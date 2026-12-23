R"HLSL(
// ---- water (material class 8): deferred surface pass and resolve (docs/scene_render.md "Surface relief and water")
// PSWater draws the water batches into their own targets instead of blending them: target 0 = colour and alpha exactly as the
// arcade blend would take them (texture, light, fog), target 1 = wave normal (octahedral), view depth, coverage, target 2 =
// geometric normal. PSWaterResolve then replaces the picture of those pixels: animated wave normals, refraction of the picture
// behind (offset by the wave, refused where something stands in front of the water), absorption by the real thickness of the
// water (depth copy), caustics on the bed, planar reflections (ray traced where available, screen space and sky fallback), sun glints,
// foam at shores and objects, and a soft shore edge. tier: 1 standard, 2 enhanced, 3 ultra (relief.x of the draw).
// A guard band keeps offscreen geometry available when a wave bends the
// lookup past a screen edge. Match mirror_intersects on the CPU.
static const float mirror_scale = 1.0 / 1.08;

// Shared by open water and rain on masonry. xy = slope in world xz, z = light caught
// by the leading rim. An impact gets a new centre each cycle. Its last echo dies
// before reaching a cell edge so one cell per scale suffices, even near the camera.
float3 wx_rain_drop(float2 p, float footprint) {
    float3 result = 0.0;
    [unroll] for (int layer = 0; layer < 2; ++layer) {
        const float scale = layer == 0 ? 0.92 : 1.59;
        const float pixel = footprint * scale;
        const float resolved = 1.0 - smoothstep(0.025, 0.083, pixel);
        const float2 axis = layer == 0 ? float2(1.0, 0.0) : float2(0.8, 0.6);
        const float2 cross_axis = float2(-axis.y, axis.x);
        const float2 q = float2(dot(p, axis), dot(p, cross_axis)) * scale + layer * 31.7;
        const uint2 cell = uint2(int2(floor(q)));
        uint h = cell.x * 0x8DA6B343u ^ cell.y * 0xD8163841u;
        h = (h ^ (h >> 13)) * 0x5BD1E995u;
        const float cycle = jit.z * (0.93 + (h & 255u) * 0.0022) + float(h >> 16) / 65536.0;
        const float phase = frac(cycle);
        h ^= (uint)(int)floor(cycle) * 0xCB1AB31Fu;
        h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
        const float2 d = frac(q) - 0.5 - (float2(h & 1023u, (h >> 10) & 1023u) / 1023.0 - 0.5) * 0.31;
        const float r = length(d);
        const float age = saturate(phase * 1.22);
        const float front = r - (0.025 + 0.302 * age);
        const float width = 0.033 + pixel * 0.40;
        const float peak = saturate(1.0 - abs(front) / width);
        const float trough = saturate(1.0 - abs(front + 0.052) / width);
        const float echo = saturate(1.0 - abs(front + 0.104) / width);
        const float amp = resolved * smoothstep(0.0, 0.055, age) * (1.0 - age) *
                          (1.0 - smoothstep(0.27, 0.34, r)) * (0.60 + float(h >> 22) * 0.0005);
        const float2 radial = (axis * d.x + cross_axis * d.y) / max(r, 0.025);
        result.xy += radial * ((peak - 0.72 * trough + 0.38 * echo) * 0.25 * amp);
        result.z += (peak + 0.32 * echo) * amp;
    }
    return result * dyn_wx.x;
}
#ifdef GDL_WATER_PASS
cbuffer MirrorPlane : register(b2) { float mirror_y; };
VsOut VSWaterMirror(VsIn i, out float above : SV_ClipDistance0) {
    VsOut o = VS(i);
    // Keep the real vertex lighting and UVs, but project the image behind the
    // plane. Clip crossing triangles at the waterline before rasterization.
    above = world_y.w + dot(world_y.xyz, o.vp.xyz) - mirror_y;
    // This pass has no motion target. Carry the virtual position and height
    // in the previous-position interpolator for the reflection distance.
    o.prv = float4(o.vp.xyz - 2.0 * above * world_y.xyz, above);
    o.cur = project(o.prv.xyz, viewp, false);
    o.pos = o.cur;
    o.pos.xy = (o.pos.xy + jit.xy * o.pos.w) * mirror_scale;
    return o;
}
float4 PSWaterMirror(VsOut i) : SV_Target0 {
    const float4 c = colour_of(i);
    if (blend_dst == 5 && c.a < 0.35) discard;
    // Fade the reflected leg of the ray into the environment before the
    // finite sky ring ends. At the waterline this distance is always zero.
    const float path = length(i.prv.xyz) * i.prv.w / max(-dot(i.prv.xyz, world_y.xyz), 0.001);
    const float coverage = 1.0 - smoothstep(32.0, 110.0, path);
    return float4(c.rgb * coverage, coverage);
}
#endif

float2 oct_wrap_w(float2 v) { return (1.0 - abs(v.yx)) * float2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0); }
float3 oct_decode_w(float2 f) {
    float3 n = float3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));
    const float t = saturate(-n.z);
    n.xy += float2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}
// height (z) and gradient (xy) of the water surface at a world position (x, z), time in seconds; directional waves with a
// domain warp so that no lattice shows, each octave smaller, faster and turned
float3 water_waves(float2 p, float t, uint tier, float2 fdir, float fs, float fphase) {
    float2 grad = float2(0, 0);
    float height = 0.0;
    // flowing water (a scrolling texture: river, waterfall pool): the octaves run along the flow, faster the faster it flows
    const bool flowing = fs > 0.02;
    const float base_angle = flowing ? atan2(fdir.y, fdir.x) : 0.35;
    float amp = 0.55, freq = 0.42, speed = 0.8, angle = base_angle;
    const uint octaves = tier >= 3u ? 6u : (tier == 2u ? 5u : 3u);
    [loop] for (uint k = 0; k < octaves; ++k) {
        const float2 dir = float2(cos(angle), sin(angle));
        // flowing water: every octave's crests travel along the flow at the speed of the texture (speed = freq x velocity)
        float phase = dot(dir, p) * freq + (flowing ? -fphase * freq : t * speed) + float(k) * 1.7;
        phase += 0.6 * sin(dot(float2(-dir.y, dir.x), p) * freq * 0.7 + t * 0.4);
        height += amp * sin(phase);
        grad += amp * freq * cos(phase) * dir;
        amp *= 0.52; freq *= 1.93; speed *= 1.18;
        angle = flowing ? base_angle + ((k & 1u) != 0u ? 0.5 : -0.42) * (0.4 + 0.18 * float(k)) : angle + 2.4;
    }
    return float3(grad, height);
}
float water_hash(float2 p) { return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453); }
float water_noise(float2 p) {
    const float2 i0 = floor(p), f = frac(p), u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(water_hash(i0), water_hash(i0 + float2(1, 0)), u.x),
                lerp(water_hash(i0 + float2(0, 1)), water_hash(i0 + float2(1, 1)), u.x), u.y);
}
// light focused by the waves on the bed: bright crossing lines, moving
float water_caustic(float2 p, float t, uint tier) {
    float2 q = p * 0.55;
    float c1 = abs(sin(q.x * 1.3 + sin(q.y * 0.9 + t * 0.55) * 1.4 + t * 0.35));
    float c2 = abs(sin(q.y * 1.1 + sin(q.x * 1.2 - t * 0.5) * 1.3 - t * 0.30));
    float c = 1.0 - sqrt(c1 * c2);
    float v = c * c * c;
    if (tier >= 2u) {
        q = p * 0.93 + 3.7;
        c1 = abs(sin(q.x * 1.2 + sin(q.y * 1.1 - t * 0.6) * 1.2 - t * 0.4));
        c2 = abs(sin(q.y * 1.3 + sin(q.x * 0.8 + t * 0.45) * 1.5 + t * 0.33));
        c = 1.0 - sqrt(c1 * c2);
        v = 0.65 * v + 0.55 * c * c * c;
    }
    return v * 2.0;
}

#ifdef GDL_FLUIDS
// ---- ocean water (opaque named water: lakes, the sea, rivers; scene_fluids.inl ocean_water_realm; docs/NEXTGEN_OPTIONS_fluids.md section 11)
// Sea state at a world position (x, z): trochoidal waves ("exp-sine": peaked crests, wide troughs), each octave shorter, slower and turned. The
// whole field rides on the flow of the arcade texture (crest velocity = wave speed along the heading + the flow, so the arcade's scroll direction
// is kept). xy = gradient of the height, z = a crest measure (several crests coinciding: whitecaps). Octaves shorter than 2.5 pixels are left out
// (no shimmer, no aliasing); the domain is warped by a slow noise so that no crest line keeps a lattice.
static const float oc_lam[8] = {24.0, 13.0, 7.0, 3.9, 2.1, 1.15, 0.64, 0.38};
static const float oc_slp[8] = {0.085, 0.110, 0.125, 0.125, 0.115, 0.100, 0.085, 0.070};
static const float oc_dir[8] = {0.0, 0.85, -1.05, 1.60, -1.95, 0.55, -0.42, 2.4};
float3 ocean_waves(float2 p, float t, uint tier, float2 fdir, float fspeed, float2 fshift, float footprint) {
    const bool flowing = fspeed > 0.02;
    const float base = flowing ? atan2(fdir.y, fdir.x) : 0.40;
    const float2 q0 = p - (flowing ? fshift : float2(0.0, 0.0));
    const float2 pw = q0 + (float2(water_noise(q0 * 0.043 + 3.1), water_noise(q0 * 0.043 + 41.7)) - 0.5) * 11.0;
    float2 grad = float2(0.0, 0.0);
    float crest = 0.0;
    const uint n = tier >= 3u ? 8u : (tier == 2u ? 6u : 4u);
    [loop] for (uint k = 0; k < n; ++k) {
        const float fade = saturate((oc_lam[k] / max(footprint, 1e-3) - 3.5) / 4.0);
        if (fade <= 0.0) continue;
        const float ang = base + oc_dir[k];
        const float2 d = float2(cos(ang), sin(ang));
        const float kk = 6.2831853 / oc_lam[k];
        const float c = 0.42 * sqrt(32.0 / kk);
        const float phi = dot(d, pw) * kk - c * kk * t + float(k) * 2.17;
        const float e = exp(sin(phi) - 1.0);
        grad += oc_slp[k] * fade * e * cos(phi) * d;
        crest += oc_slp[k] * fade * pow(e, 6.0);
    }
    return float3(grad, crest);
}
// gradient of a value noise by central differences: capillary ripples (ultra / enhanced), advected by the caller
float2 oc_ripple(float2 p, float2 vel, float t, float scale) {
    const float2 q = p * scale + vel * t;
    const float e = 0.22;
    return float2(water_noise(q + float2(e, 0)) - water_noise(q - float2(e, 0)), water_noise(q + float2(0, e)) - water_noise(q - float2(0, e)));
}
#endif

struct PsOutW { float4 base : SV_Target0; float4 surf : SV_Target1; float2 geo : SV_Target2; };
PsOutW PSWater(VsOut i) {
    float3 texel = float3(0.0, 0.0, 0.0);
    PsOut p = (PsOut)0;
#ifdef GDL_FLUIDS
    // ice and opaque water (the solid run) need the surface only (normal, depth, gloss): their picture is already in the colour target, so the whole
    // texture / light / material shading is not run a second time (a per-draw constant: the branch is uniform)
    if (((rtpad2 >> 12u) & 3u) >= 2u && ((rtpad2 >> 17u) & 1u) == 0u) { p.col = float4(0.0, 0.0, 0.0, 1.0); }
    else
#endif
    p = shade_pixel(i, texel);
    PsOutW o;
    o.base = float4(p.col.rgb, p.col.a);
    float3 ng = cross(ddy(i.vp.xyz), ddx(i.vp.xyz));
    const float lg = length(ng);
    ng = lg > 1e-12 ? ng / lg : float3(0, 0, -1);
    if (dot(ng, i.vp.xyz) > 0.0) ng = -ng;
    float3 n = ng;
    const uint tier = (uint)(relief.x + 0.5);
    // flow of the scrolling texture (host: particle.xy = uv units per second): its direction over the water in the world
#ifdef GDL_FLUIDS
    float2 flow_dir; float flow_speed;
    fluid_flow_dir(i, flow_dir, flow_speed);
    const float2 flow_shift = fluid_flow_shift(i);
#else
    const float2 flow_dir = float2(1.0, 0.0);
    const float flow_speed = 0.0;
    const float2 flow_shift = float2(0.0, 0.0);
#endif
    // waves only on surfaces that face up (a waterfall or a basin wall keeps its own normal)
    const float up_facing = dot(ng, world_y.xyz);
#ifdef GDL_FLUIDS
    // ice and ocean water take their normal from their own code below: these waves would be computed and dropped (a per-draw constant)
    const bool plain_waves = ((rtpad2 >> 12u) & 3u) != 2u && !(((rtpad2 >> 12u) & 3u) == 3u && ((rtpad2 >> 17u) & 1u) != 0u);
#else
    const bool plain_waves = true;
#endif
    if (plain_waves && up_facing > 0.35 && tier > 0u) {
        const float3 delta = float3(dot(world_x.xyz, i.vp.xyz), dot(world_y.xyz, i.vp.xyz), dot(world_z.xyz, i.vp.xyz));
        const float2 wp = float2(world_x.w + delta.x, world_z.w + delta.z);
        const float3 w = water_waves(wp, jit.z, tier, flow_dir, flow_speed, length(flow_shift));
        const float3 slope = float3(-w.x, 0.0, -w.y) * 0.34;                       // world space
        const float3 slope_view = world_x.xyz * slope.x + world_y.xyz * slope.y + world_z.xyz * slope.z;
        n = normalize(ng + slope_view * smoothstep(0.35, 0.8, up_facing));
        // Dynamic weather raindrop ripples & 2D interactive wake ripples on real water bodies
        [branch] if (dyn_wx.x > 0.01) {
            [branch] if (wx_exposed(float3(wp.x, world_y.w + delta.y, wp.y))) {
                const float3 V = normalize(-i.vp.xyz);
                const float foot = length(i.vp.xyz) * screen.x / (rt.x * viewp.x * max(dot(ng, V), 0.04));
                const float3 ring = wx_rain_drop(wp, foot) * smoothstep(0.35, 0.8, up_facing);
                n = normalize(n + world_x.xyz * ring.x + world_z.xyz * ring.y);
                o.base.rgb += float3(0.10, 0.14, 0.19) * ring.z * (1.0 - fog_share(i));
            }
        }
        [branch] if (ripple_grid.w > 0.5) {
            const float2 ruv = (wp - ripple_grid.xy) * ripple_grid.z;
            if (all(ruv > 0.02) && all(ruv < 0.98)) {
                const float2 ef = smoothstep(0.02, 0.14, ruv) * smoothstep(0.02, 0.14, 1.0 - ruv);
                const float rfade = ef.x * ef.y;
                const float4 rs = ripple_map.SampleLevel(s_cc, ruv, 0);
                const float eps = 1.0 / 256.0;
                const float rx = ripple_map.SampleLevel(s_cc, ruv + float2(eps, 0.0), 0).r;
                const float rz = ripple_map.SampleLevel(s_cc, ruv + float2(0.0, eps), 0).r;
                const float2 wg = float2(rx - rs.r, rz - rs.r) * (3.0 * rfade);
                n = normalize(n + (world_x.xyz * (-wg.x) + world_z.xyz * (-wg.y)));
                const float foam = saturate(rs.a * 0.50 + smoothstep(0.22, 0.80, abs(rs.r)) * 0.28) * rfade;
                const float3 foam_tint = lerp(o.base.rgb * 1.8 + float3(0.10, 0.14, 0.12), float3(0.72, 0.80, 0.84), 0.55);
                o.base.rgb = lerp(o.base.rgb, foam_tint, foam * 0.32);
            }
        }
    }
#ifdef GDL_FLUIDS
    const uint fkind = (rtpad2 >> 12u) & 3u;
    if (fkind == 3u && ((rtpad2 >> 17u) & 1u) != 0u) {
        // ocean water: the wave normal, the macro colour of the texture (the repeating pattern is blurred away), the flow in the base alpha
        const float3 wpp = fl_world(i);
        // world size of a pixel on the (level) surface, from the depth and the viewing angle: no screen derivatives, which are wrong in the pixel quads
        // that straddle the edge or the diagonal of a polygon (a one-pixel line of other octaves along every edge of the water)
        const float vlen = length(i.vp.xyz);
        const float cosg = max(abs(dot(world_y.xyz, i.vp.xyz)) / max(vlen, 1e-4), 0.04);
        const float foot = (i.vp.z * screen.x / (rt.x * viewp.x)) * (vlen / max(i.vp.z, 1e-3)) / cosg;
        const float3 w = ocean_waves(wpp.xz, jit.z, max(tier, 1u), flow_dir, flow_speed, flow_shift, foot);
        const float3 slope = float3(-w.x, 0.0, -w.y);
        const float3 slope_view = world_x.xyz * slope.x + world_y.xyz * slope.y + world_z.xyz * slope.z;
        // the surface is level: its normal is the world's up, not the screen derivatives (those break along the diagonal of a triangle pair)
        const float3 ngl = normalize(world_y.xyz);
        float3 nn = normalize(ngl + slope_view);
        [branch] if (dyn_wx.x > 0.01 && foot < 0.091) {
            [branch] if (wx_exposed(wpp)) {
                const float2 rg = wx_rain_drop(wpp.xz, foot).xy;
                nn = normalize(nn + world_x.xyz * rg.x + world_z.xyz * rg.y);
            }
        }
        const float2 tuv = (flags & F_AFFINE) ? i.uvn : i.uv;
        // macro colour: use mip 3 when a mip chain is present, else a 5-tap rotated cross blur to average the caustic lattice away
        uint tw, th, tlevels;
        tex0.GetDimensions(0, tw, th, tlevels);
        float3 blur;
        if (tlevels > 3u) {
            blur = tex0.SampleLevel(s_ww, tuv, 3.0).rgb;
        } else {
            const float2 btx = 1.0 / max(float2(tw, th), float2(1.0, 1.0));
            const float2 d0 = float2(6.5, 2.7) * btx, d1 = float2(-2.7, 6.5) * btx;
            blur = (tex0.SampleLevel(s_ww, tuv, 0).rgb +
                    tex0.SampleLevel(s_ww, tuv + d0, 0).rgb + tex0.SampleLevel(s_ww, tuv - d0, 0).rgb +
                    tex0.SampleLevel(s_ww, tuv + d1, 0).rgb + tex0.SampleLevel(s_ww, tuv - d1, 0).rgb) * 0.2;
        }
        const float3 lit = clamp(p.col.rgb / max(texel, float3(0.02, 0.02, 0.02)), 0.0, 6.0);
        o.base = float4(lerp(blur * lit, p.col.rgb, 0.10), frac(atan2(flow_dir.y, flow_dir.x) / 6.2831853 + 1.0));
        o.surf = float4(oct_encode(nn), i.vp.z, 0.570 + 0.016 * saturate(flow_speed / 6.0));
        o.geo = oct_encode(ngl);
        return o;
    }
    if (fkind >= 2u) {
        // ice (a = 0.52) and opaque water (a = 0.56): the resolve adds their reflection (solid_reflect); ice gets a fine jitter of the normal
        float3 nn = n;
        float ice_gloss = 1.0;
        if (fkind == 2u) {
            // solid ice: a rigid normal (pressure ridges), no waves; frost and snow are rough (the resolve takes the gloss from the alpha)
            const float3 wpp = fl_world(i);
            const float3 wnn = normalize(float3(dot(world_x.xyz, ng), dot(world_y.xyz, ng), dot(world_z.xyz, ng)));
            float3 wpi = wpp;
            wpi.xz -= fluid_flow_shift(i) * 0.5;
            float ifrost, isnow;
            nn = ice_surface(i, ng, wnn, ice_plane(wpi, wnn), false, ice_gloss, ifrost, isnow);
        }
        o.surf = float4(oct_encode(nn), i.vp.z, fkind == 2u ? 0.505 + 0.03 * ice_gloss : 0.56);
        o.geo = oct_encode(ng);
        return o;
    }
#endif
    o.surf = float4(oct_encode(n), i.vp.z, 0.6 + 0.4 * saturate(flow_speed * 0.7));     // a: coverage above 0.5, flow speed above 0.6
    o.geo = oct_encode(ng);
    return o;
}

// pixel -> view position at a given depth, and the reverse (the unjittered projection, as the ray-traced passes do)
float3 water_view_pos(int2 px, float z) {
    const float2 jitter_px = float2(jit.x * 0.5 * rt.x, -jit.y * 0.5 * rt.y);
    const float2 pf = float2(px) + 0.5 - jitter_px;
    const float gx = pf.x * screen.x / rt.x, gy = screen.y - pf.y * screen.y / rt.y;
    return float3((gx - viewp.z) * z / viewp.x, (gy - viewp.w) * z / viewp.y, z);
}
float2 water_project(float3 v) {
    const float2 jitter_px = float2(jit.x * 0.5 * rt.x, -jit.y * 0.5 * rt.y);
    return float2((v.x / max(v.z, 1e-4) * viewp.x + viewp.z) * rt.x / screen.x,
                  (screen.y - (v.y / max(v.z, 1e-4) * viewp.y + viewp.w)) * rt.y / screen.y) - 0.5 + jitter_px;
}
// depth copy lives in t3 (mat_n slot), the ray-traced reflection / refraction in t4 / t5, the geometric normal in t6
float water_scene_z(int2 px) {
    const float d = mat_n.Load(int3(px, 0)).r;
    return d > 0.0 ? screen.z / d : 1.0e4;
}
// screen-space reflection of a ray from view position P along R against the depth copy: rgb, w = confidence
float4 water_ssr(float3 P, float3 R, uint steps, bool refine) {
    if (R.z < -0.15) return float4(0, 0, 0, 0);
    float step_len = max(0.035 * P.z, 0.25);
    const float jit_s = 0.25 + 0.75 * water_hash(P.xy * 13.7 + R.xy * 29.3);
    float3 hit = P + R * (step_len * jit_s);
    float3 last = P;
    [loop] for (uint k = 0; k < steps; ++k) {
        if (hit.z < screen.z) break;
        const float2 q = water_project(hit);
        const int2 qi = int2(floor(q));
        if (any(qi < int2(0, 0)) || any(qi >= int2(rt.xy))) break;
        const float scene_z = water_scene_z(qi);
        const float diff = hit.z - scene_z;
        const float thick = max(hit.z * 0.03, 0.35);
        if (diff > 0.0 && diff < thick) {
            float3 a = last, b = hit;
            if (refine) {
                [unroll] for (uint r = 0; r < 3; ++r) {
                    const float3 m = 0.5 * (a + b);
                    const int2 mi = int2(floor(water_project(m)));
                    if (any(mi < int2(0, 0)) || any(mi >= int2(rt.xy))) break;
                    if (m.z > water_scene_z(mi)) b = m; else a = m;
                }
            }
            const float2 hq = clamp(water_project(b), float2(0.0, 0.0), rt.xy - 1.0);
            const int2 hi = int2(floor(hq));
            // soft confidence, so a hit never pops in or out between frames: away from the screen border, short of the last steps, well inside the
            // thickness window, and not for rays turning towards the camera
            const float2 edge = smoothstep(0.0, 1.0, saturate(min(hq, rt.xy - 1.0 - hq) / (0.15 * rt.xy)));
            const float along = 1.0 - smoothstep(0.45, 1.0, float(k + 1u) / float(steps));
            const float dfit = 1.0 - smoothstep(0.35, 1.0, (b.z - water_scene_z(hi)) / thick);
            const float face = smoothstep(-0.15, 0.20, R.z);
            const float fade = min(edge.x, edge.y) * along * saturate(dfit) * face;
            // the picture holds additive glow cards (light shafts, torch and spell glare) as near-white pixels over whatever is behind them: mirrored as white
            // columns. Bright, unsaturated hits are not mirrored (the sky / environment fallback shows instead) and no hit is brighter than the paper white
            const float3 hc = dsttex.SampleLevel(s_cc, (hq + 0.5) / rt.xy, 0).rgb;
            const float hmx = max(hc.r, max(hc.g, hc.b)), hmn = min(hc.r, min(hc.g, hc.b));
            const float glare = smoothstep(0.80, 0.97, dot(hc, float3(0.2126, 0.7152, 0.0722))) * (1.0 - smoothstep(0.12, 0.40, (hmx - hmn) / max(hmx, 1e-3)));
            return float4(min(hc, float3(1.0, 1.0, 1.0)), fade * (1.0 - glare));
        }
        last = hit;
        hit += R * step_len;
        step_len *= 1.28;
    }
    return float4(0, 0, 0, 0);
}
float3 water_sky(float3 R, float3 up, float3 to_light) {
    const float t = saturate(dot(R, up));
    const float3 horizon = lerp(performance.yzw, fogc.rgb, 0.5);
    float3 sky = lerp(horizon, performance.yzw, pow(t, 0.55));
    return sky;
}

// During the resolve t7 holds the mirror instead of the surface ripple map.
// Alpha is coverage. Bilinear samples along silhouettes already include the
// transparent border, so composite them as premultiplied colour.
float4 water_mirror(int2 px, float3 P, float3 ng, float3 n) {
    if (!(flags & F_WATER) || dot(ng, world_y.xyz) < 0.96) return 0;
    // (a soft limit: K1's two water levels lie 0.3 apart, and at a hard cut the rounding of the depth switched the mirror on and off row by row)
    const float dy = abs(world_y.w + dot(P, world_y.xyz) - relief.z) - P.z * 0.001;
    if (dy > 0.60) return 0;
    const float2 bend = (n.xy - ng.xy) * float2(0.026, -0.038);
    const float2 screen_uv = (float2(px) + 0.5) / rt.xy + bend * float2(rt.y / rt.x, 1.0);
    const float2 uv = 0.5 + (screen_uv - 0.5) * mirror_scale;
    return ripple_map.SampleLevel(s_cc, uv, 0) * (1.0 - smoothstep(0.25, 0.60, dy));
}

// The acceleration structure uses simplified character proxies. Preserve
// the animated silhouette and texture where the mirror has full coverage,
// letting the traced radiance take over at distance or on a mirror miss.
float3 reflected_scene(float3 environment, float4 mirror, float4 ray) {
    const float3 planar = mirror.rgb + environment * (1.0 - mirror.a);
    return lerp(planar, ray.rgb, saturate(ray.a) * (1.0 - 0.80 * mirror.a));
}

// Keep the bank and character silhouettes visible even at the steep gameplay
// angle. Open water retains the sky's low normal-incidence reflectance.
float water_reflectance(float fresnel, float coverage) {
    return lerp(fresnel, 1.0, 0.40 * saturate(coverage));
}

// Share of the screen-space reflection in the final water colour: what the planar mirror and the ray-traced hit leave over
// (reflected_scene), times the reflectance that mirror coverage boosts. Ultra (tier 3) traces every pixel the mirror and the
// ray leave over; lower tiers skip pixels whose share is below about 2-5 % (open gameplay water, fresnel ~0.02) and fade in
// above that, so bilinear mirror fringes and oblique views keep the trace without a hard contour.
float water_ssr_weight(uint tier, float fresnel, float4 mirror, float4 ray) {
    if (mirror.a >= 0.99 || ray.a >= 0.99) return 0.0;
    if (tier >= 3u) return 1.0;
    const float share = water_reflectance(fresnel, max(mirror.a, ray.a)) * (1.0 - mirror.a) * (1.0 - saturate(ray.a) * (1.0 - 0.80 * mirror.a));
    return smoothstep(0.02, 0.05, share);
}

// Thickness of the water at a neighbour pixel, along the view ray; -1 where that pixel is not water.
float water_thickness_at(int2 q) {
    const float4 w = tex1.Load(int3(clamp(q, int2(0, 0), int2(rt.xy) - 1), 0));
    if (w.a < 0.5) return -1.0;
    const float d = mat_n.Load(int3(clamp(q, int2(0, 0), int2(rt.xy) - 1), 0)).r;
    return d > 0.0 ? max(screen.z / d - w.b, 0.0) : 24.0;
}

// ---- reflection of ice and opaque water (surface targets with a below 0.59: 0.52 ice, 0.56 opaque water; scene_renderer.cpp flush_water solid run)
// The picture already holds the surface (texture, light, ice tint); this adds the mirror: a screen-space ray against the depth copy, the level's
// sky where it finds nothing, the ray-traced hit when ready (ultra with ray-traced lighting), the sun glint, fresnel weighted, none in dark
// corners. The material class of the surface is not touched (class 7 drew black outlines in the ray-traced composite).
float4 solid_reflect(int2 px, float4 ws) {
    const uint tier = (uint)(relief.x + 0.5);
    const bool ice = ws.a < 0.54;
    const float ice_gloss = ice ? saturate((ws.a - 0.505) / 0.03) : 1.0;       // frost and snow on the ice are rough
    const bool rt_on = relief.y > 0.5;
    const float3 under = dsttex.Load(int3(px, 0)).rgb;
    float3 n = oct_decode_w(ws.rg);
    const float3 P = water_view_pos(px, ws.b);
    const float3 V = -P / max(length(P), 1e-4);
    if (dot(n, V) < 0.0) n = -n;
    const float ndv = saturate(dot(n, V));
    const float F = ice ? 0.16 + 0.84 * pow(1.0 - ndv, 3.0) : 0.08 + 0.92 * pow(1.0 - ndv, 4.0);       // clear ice and wet surfaces: more sheen than the dielectric minimum
    // The game camera looks steeply down, so a true mirror ray points at the sky and never meets a wall or a hero. Tilt it towards the horizon
    // (a glossy surface sees wider than a mirror does): the vertical part of the ray is damped, the screen-space ray then finds what stands around.
    float3 R = reflect(-V, n);
    {
        const float up_c = dot(R, world_y.xyz);
        R = normalize(R - world_y.xyz * (up_c * 0.45));
    }
    const float3 L = normalize(-light.xyz);
    const float sun = saturate(light.w);
    float3 refl = water_sky(R, world_y.xyz, L);
    {
        const float2 cp = float2(dot(R, world_x.xyz), dot(R, world_z.xyz)) / max(dot(R, world_y.xyz) + 0.35, 0.15);
        const float cl = water_noise(cp * 1.7 + jit.z * 0.015) * 0.65 + water_noise(cp * 4.1 - jit.z * 0.03) * 0.35;
        refl *= 0.80 + 0.45 * smoothstep(0.25, 0.8, cl);
    }
    // the weight of the mirror is known before the ray is cast: nothing to do where it is almost nothing (frost, snow, dark corners, head-on ice)
    const float lit = smoothstep(0.04, 0.28, dot(under, float3(0.2126, 0.7152, 0.0722)));
    const float w = saturate(F) * (ice ? 0.95 : 0.90) * (0.30 + 0.70 * lit) * ice_gloss;
    if (w < 0.03) return float4(under, 1.0);
    float4 rr = float4(0, 0, 0, 0);
    if (rt_on) rr = mat_rm.Load(int3(px, 0));
    if (!rt_on || rr.a < 0.99) {
        const float4 ssr = water_ssr(P + n * 0.05, R, ice ? (tier >= 3u ? 16u : 10u) : (tier >= 3u ? 24u : 16u), true);
        refl = lerp(refl, ssr.rgb, ssr.a);
    }
    if (rt_on) refl = lerp(refl, rr.rgb, saturate(rr.a));
    const float rl = saturate(dot(R, L));
    refl += (pow(rl, ice ? 260.0 : 380.0) * sun * (ice ? 1.7 : 2.3) + (ice ? pow(rl, 26.0) * sun * 0.10 : 0.0)) * float3(1.0, 0.97, 0.9);
    if ((flags & F_FOG) && (flags & F_FOG_ON)) refl = lerp(refl, fogc.rgb, saturate(fog_factor(1.0 / max(ws.b, 1e-3))));
    return float4(lerp(under, refl, w), 1.0);
}

#ifdef GDL_FLUIDS
// ---- ocean water resolve (surface alpha code 0.570 .. 0.586; PSWater ocean branch). The batch was not drawn in the opaque pass, so the picture and the
// depth copy hold whatever lies under the surface: the shore, a hull, posts (nothing = open water, deep). Colour = what the eye sees through the water
// (the bed refracted and absorbed, red first, plus the body colour of the water: the authored hue turned to blue-green and varied over large scales)
// x (1 - fresnel) + the reflected scene x fresnel + a GGX sun glitter, then foam
// (shore, contact with hulls and posts, whitecaps on coinciding crests).
float3 ocean_sky(float3 R, float3 up, float3 L, float sun, float t) {
    const float mu = saturate(dot(R, up));
    float3 horizon = ocean_h.rgb, zenith = ocean_z.rgb;
    if (dot(performance.yzw, float3(1, 1, 1)) > 0.06) {      // the level has a sky colour of its own (clear colour, or the measured sky with the sky option)
        horizon = lerp(horizon, lerp(performance.yzw, fogc.rgb, 0.55) * 1.05, 0.7);
        zenith = lerp(zenith, performance.yzw, 0.7);
    }
    const float glow = exp(-mu / 0.20);
    float3 sky = lerp(zenith, horizon, glow);
    // clouds: broken layer projected on a plane, dark bodies, lit rims towards the sun, the glow of the dusk behind them
    const float2 cp = float2(dot(R, world_x.xyz), dot(R, world_z.xyz)) / max(dot(R, up) + 0.22, 0.10);
    const float cl = water_noise(cp * 0.9 + t * 0.010) * 0.50 + water_noise(cp * 2.3 - t * 0.02 + 5.0) * 0.30 + water_noise(cp * 5.9 + 11.0) * 0.20;
    const float cov = smoothstep(0.42, 0.66, cl);
    const float rl = saturate(dot(R, L));
    const float3 rim = lerp(zenith * 1.6, horizon * 1.25, saturate(glow * 1.5 + pow(rl, 3.0)));
    sky = lerp(sky * 1.35 + zenith * 0.4, rim * (0.45 + 0.5 * smoothstep(0.55, 0.80, cl)), cov);
    sky += float3(1.0, 0.72, 0.42) * (pow(rl, 6.0) * 0.14 + pow(rl, 48.0) * 0.40) * sun * (1.0 - 0.5 * mu);
    return sky;
}
// Contact with things that stand in the water (a hull, posts, a pier, the bank): the nearest pixel around that is not water, lies at about the height
// of the surface, and how far it is (world units). Three rings of eight taps (twelve from the enhanced tier up only the first two).
float oc_contact(int2 px, float3 P, uint tier, float fp) {
    const float hw = world_y.w + dot(world_y.xyz, P);
    float best = 1.0e9;
    const float2 dirs[8] = {float2(1, 0), float2(-1, 0), float2(0, 1), float2(0, -1), float2(0.7071, 0.7071), float2(-0.7071, 0.7071), float2(0.7071, -0.7071), float2(-0.7071, -0.7071)};
    const uint rings = tier >= 3u ? 3u : 2u;
    [loop] for (uint r = 0; r < rings; ++r) {
        const float rad = (r == 0u ? 5.0 : (r == 1u ? 12.0 : 24.0)) * rt.y / 1080.0;
        if (rad * fp > 1.7) break;      // a tap that far (in world units) cannot make foam (the foam reaches 1.6): far pixels skip the outer rings
        [unroll] for (uint k = 0; k < 8; ++k) {
            const int2 q = px + int2(round(dirs[k] * rad));
            if (any(q < int2(0, 0)) || any(q >= int2(rt.xy))) continue;
            if (tex1.Load(int3(q, 0)).a > 0.5) continue;                 // water
            const float zq = water_scene_z(q);
            if (zq > 9.0e3) continue;                                     // nothing there
            if (zq > P.z * 1.004 + 0.12) continue;                         // behind the surface: the bed seen through a seam between two water polygons is not a contact
            // a one-pixel crack between two water polygons is not an object: water on both sides of the tap
            const bool crack = (tex1.Load(int3(max(q - int2(1, 0), int2(0, 0)), 0)).a > 0.5 && tex1.Load(int3(min(q + int2(1, 0), int2(rt.xy) - 1), 0)).a > 0.5) ||
                               (tex1.Load(int3(max(q - int2(0, 1), int2(0, 0)), 0)).a > 0.5 && tex1.Load(int3(min(q + int2(0, 1), int2(rt.xy) - 1), 0)).a > 0.5);
            const bool crack2 = (tex1.Load(int3(max(q - int2(2, 0), int2(0, 0)), 0)).a > 0.5 && tex1.Load(int3(min(q + int2(2, 0), int2(rt.xy) - 1), 0)).a > 0.5) ||
                                (tex1.Load(int3(max(q - int2(0, 2), int2(0, 0)), 0)).a > 0.5 && tex1.Load(int3(min(q + int2(0, 2), int2(rt.xy) - 1), 0)).a > 0.5);
            if (crack || crack2) continue;
            const float3 Q = water_view_pos(q, zq);
            const float dh = world_y.w + dot(world_y.xyz, Q) - hw;
            if (dh > 1.8 || dh < -1.2) continue;                          // not at the waterline: a deck, a wall higher up, the far bed
            best = min(best, length(Q - P));
        }
    }
    return best;
}
float4 ocean_resolve(int2 px, float4 ws, int2 sp) {
    const uint tier = (uint)(relief.x + 0.5);
    const bool rt_on = relief.y > 0.5;
    const float4 wb = tex0.Load(int3(sp, 0));
    const float3 under = dsttex.Load(int3(px, 0)).rgb;
    const float zs = ws.b;
    float3 n = oct_decode_w(ws.rg);
    const float3 ng = oct_decode_w(mat_al.Load(int3(sp, 0)).rg);
    const float3 P = water_view_pos(px, zs);
    const float plen = length(P);
    const float3 V = -P / max(plen, 1e-4);
    if (dot(n, V) < 0.0) n = -n;
    const float time = jit.z;
    const float3 up = world_y.xyz;
    const float3 L = normalize(world_x.xyz * ocean_sun.x + world_y.xyz * ocean_sun.y + world_z.xyz * ocean_sun.z);
    const float sun = ocean_sun.w;
    const float fspd = max((ws.a - 0.570) / 0.016, 0.0) * 6.0;
    const float fang = wb.a * 6.2831853;
    const float2 fdir = float2(cos(fang), sin(fang));
    const float2 flow = fdir * min(fspd, 6.0);
    const float2 wxz = float2(world_x.w + dot(world_x.xyz, P), world_z.w + dot(world_z.xyz, P));
    const float fp = length(water_view_pos(px + int2(1, 0), zs) - P);       // world size of a pixel at this depth
    const bool crack_fill = any(px != sp);
    if (relief.w > 0.5 && relief.w < 2.5) {       // test output (GDL_SCENE_FLUID_DEBUG): 1 = the macro colour, 2 = the wave normal in world xz
        const float2 nw = float2(dot(world_x.xyz, n), dot(world_z.xyz, n));
        return relief.w < 1.5 ? float4(wb.rgb, 1.0) : float4(0.5 + nw.x * 1.5, 0.5 + nw.y * 1.5, 0.5, 1.0);
    }
    const float flat_up = saturate(dot(ng, up) * 2.0);
    if (tier >= 2u) {
        // capillary ripples on top of the waves, carried by the flow, fading where their period nears the pixel size
        float2 dg = oc_ripple(wxz, -flow, time, 3.4) * saturate((0.55 / max(fp, 1e-3) - 2.5) / 3.0);
        dg += oc_ripple(wxz + 17.0, -flow * 1.3 + float2(0.12, -0.08), time, 7.1) * saturate((0.27 / max(fp, 1e-3) - 2.5) / 3.0) * 0.6;
        n = normalize(n + (world_x.xyz * dg.x + world_z.xyz * dg.y) * (tier >= 3u ? 0.13 : 0.09) * flat_up);
    }
    const float ndv = saturate(dot(n, V));
    const float fres = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);

    // thickness of the water along the eye ray (nothing under it = open water)
    const float dp = mat_n.Load(int3(px, 0)).r;
    const bool has_bed = dp > 0.0;
    const float zb = has_bed ? screen.z / dp : 1.0e4;
    const float dz = has_bed ? max(zb - zs, 0.0) : 24.0;
    const float path = min(dz * plen / max(zs, 1e-3), 16.0);
    // a bed far below the surface (the edge of the lake floor in the middle of the lake, the painted sky ring behind the far edge of the water) is not
    // seen: the bed fades out with its depth, so that where such a bed starts or ends there is no line in the water
    // Clear pools (ocean_h.w, the desert Ruins): glassy water. Where a wall or bank lies under the surface it shows plainly (little absorption); the open
    // pool has nothing lit under it (a dark void), so there the water takes the pale tone of that shallow edge instead of a dark navy, with no foam
    // anywhere (shore and contact foam drew a hard white line where the pool meets the walkways).
    const bool clear_pool = ocean_h.w > 0.5;
    const float bed_vis = 1.0 - smoothstep(3.0, 9.0, dz);

    // body colour: the authored hue turned towards open-sea blue-green, patchy over large scales, with wind lanes along the flow
    const float lm = dot(wb.rgb, float3(0.2126, 0.7152, 0.0722));
    float3 hue = wb.rgb / max(max(wb.r, max(wb.g, wb.b)), 1e-3);
    const float2 spn = wxz - flow * time * 0.4;
    const float m1 = water_noise(spn * 0.021 + 11.0);
    const float m2 = water_noise(spn * 0.067 - 5.0 + time * 0.02);
    const float lane = water_noise(float2(dot(spn, fdir) * 0.045, dot(spn, float2(-fdir.y, fdir.x)) * 0.30) + 3.0 + time * 0.03);
    // [art-surfaces] only water-coloured art turns towards the sea: a liquid whose authored hue is clearly red keeps it (battle-h3's blood
    // moat is named WATER, avg 0.26 0.03 0.09: it drew as a blue-violet lake)
    hue = lerp(hue, float3(0.10, 0.56, 0.70), (0.50 + 0.30 * (m1 - 0.5)) * (1.0 - smoothstep(0.35, 0.65, hue.r - max(hue.g, hue.b))));
    hue /= max(max(hue.r, max(hue.g, hue.b)), 1e-3);
    float3 body = hue * (0.040 + 1.05 * lm) * (0.65 + 0.70 * (0.5 * m1 + 0.3 * m2 + 0.2 * lane));
    if (clear_pool) body = float3(0.25, 0.37, 0.45) * (0.86 + 0.28 * (0.5 * m1 + 0.3 * m2 + 0.2 * lane));
    // the waves shade the body: faces turned to the light are brighter, the troughs darker; the slopes facing the sun let light through (a green glow)
    {
        const float wl = dot(n, L) - dot(ng, L);
        body *= 1.0 + clamp(wl * 3.0, -0.55, 0.9);
        const float tilt = length((n - ng).xy);
        body += float3(0.05, 0.30, 0.26) * hue * smoothstep(0.05, 0.40, wl) * sun * 0.55 * (0.5 + 0.5 * smoothstep(0.08, 0.35, tilt));
    }

    // what the eye sees through the water: the bed, refracted by what the waves tilt, absorbed (red first), over the body colour
    float3 bed = float3(0.0, 0.0, 0.0);
    float3 transmit = float3(0.0, 0.0, 0.0);
    float scatter = 1.0;
    if (has_bed) {
        bed = under;      // undistorted: no wave refraction offset (removed at the user's request, it warped the bed)
        if (rt_on) {
            const float4 rr = mat_he.Load(int3(px, 0));      // ray-traced refraction: the shaded bed seen through the surface, a = hit
            if (rr.a > 0.5) bed = rr.rgb;
        }
        const float3 bed_view = P * (zb / max(zs, 1e-3));
        const float3 bed_delta = float3(dot(world_x.xyz, bed_view), dot(world_y.xyz, bed_view), dot(world_z.xyz, bed_view));
        const float caustic_raw = water_caustic(float2(world_x.w + bed_delta.x, world_z.w + bed_delta.z), time, tier);
        const float caustic = caustic_raw / (1.0 + caustic_raw * 0.55);
        const float shallow_focus = smoothstep(0.15, 1.8, dz);
        const float bed_headroom = saturate(1.0 - max(bed.r, max(bed.g, bed.b)) * 0.85);
        bed *= 1.0 + (tier >= 3u ? 0.50 : tier == 2u ? 0.42 : 0.34) * caustic * shallow_focus * exp(-path * 0.12) * (0.30 + 0.70 * sun) * flat_up * bed_headroom;
        transmit = exp(-(clear_pool ? float3(0.030, 0.012, 0.008) : float3(0.34, 0.085, 0.045)) * path) * bed_vis;
        scatter = 1.0 - dot(transmit, float3(0.34, 0.33, 0.33));
    }
    // a bed that lies at the surface itself (a rope, a plank edge, the waterline of the bank) is not seen through water: it takes the colour of the water
    bed = lerp(body, bed, smoothstep(0.03, 0.45, dz));
    float3 refracted = bed * transmit + body * scatter;
    // shallows: sunlit turquoise where the bed is close
    if (has_bed) refracted += hue * lm * float3(0.55, 1.0, 1.0) * 0.45 * exp(-path * 0.55) * (0.4 + 0.6 * sun) * flat_up;

    // Fill misses from the screen and sky.
    float3 R = reflect(-V, n);
    {
        const float ru = dot(R, up);
        R = normalize(R - up * min(ru - 0.03, 0.0) * 1.5);
    }
    float3 refl = ocean_sky(R, up, L, sun, time);
    float4 rr = float4(0, 0, 0, 0);
    if (rt_on) rr = mat_rm.Load(int3(px, 0));      // ray-traced reflection: shaded hit, a = 1 hit
    const float4 mirror = water_mirror(px, P, ng, n);
    const float ssr_w = tier >= 2u ? water_ssr_weight(tier, fres, mirror, rr) : 0.0;
    [branch] if (ssr_w > 0.0) {
        // the mirror ray follows the broad surface, not every ripple (per-pixel ripple rays hit and miss from frame to frame: flicker)
        float3 Rs = reflect(-V, normalize(lerp(ng, n, 0.30)));
        Rs = normalize(Rs - up * min(dot(Rs, up) - 0.03, 0.0) * 1.5);
        const float4 ssr = water_ssr(P + ng * 0.05, Rs, tier >= 3u ? 28u : 18u, true);
        refl = lerp(refl, ssr.rgb, ssr.a * ssr_w);
    }
    refl = reflected_scene(refl, mirror, rr);
    // sun glitter: GGX on the wave normals, the lobe widening where the slopes fall below a pixel
    float3 spec = float3(0.0, 0.0, 0.0);
    {
        const float3 H = normalize(L + V);
        const float nh = saturate(dot(n, H)), nl = saturate(dot(n, L)), vh = saturate(dot(V, H));
        const float rough = (tier >= 3u ? 0.085 : 0.12) + 0.35 * saturate(fp * 1.2);
        const float a2 = rough * rough;
        const float dd = nh * nh * (a2 - 1.0) + 1.0;
        const float D = a2 / (3.14159265 * dd * dd);
        const float Fh = 0.02 + 0.98 * pow(1.0 - vh, 5.0);
        spec = min(D * Fh * 0.25 * nl / max(nl * ndv, 0.08), 30.0) * sun * float3(1.0, 0.84, 0.62) * 0.40;
    }
    if ((flags & F_FOG) && (flags & F_FOG_ON)) {
        const float fg = saturate(fog_factor(1.0 / max(zs, 1e-3)));
        refl = lerp(refl, fogc.rgb, fg);
        spec *= 1.0 - fg;
    }
    const float reflectance = water_reflectance(fres, max(mirror.a, rr.a));
    float3 col = lerp(refracted, refl, reflectance) + spec;
    // the far end of a lake (ocean_z.w = where the painted mountains stand): seen edge-on it mirrors only their foot. The waves and the hue of
    // the water fade into that colour, so the shore line is a change of texture, not a hard teal rim
    if (ocean_z.w > 0.0) {
        const float far_k = smoothstep(0.58, 0.98, length(wxz) / ocean_z.w);
        const float3 grey = dot(performance.yzw, float3(0.30, 0.45, 0.25));
        const float swell = clamp((dot(n, L) - dot(ng, L)) * 1.6, -0.22, 0.30) + 0.24 * (0.6 * m1 + 0.4 * lane - 0.5);
        // (it keeps some of the sea's own hue until the last stretch before the shore)
        const float3 tone = lerp(lerp(performance.yzw, grey, 0.35), hue * grey * 1.25, 0.50 * (1.0 - far_k * far_k));
        const float3 foot = tone * 0.80 * (1.0 + swell * (1.0 - 0.55 * far_k));
        col = lerp(col, foot, far_k * (0.55 + 0.45 * far_k));
    }
    if (relief.w > 2.5 && relief.w < 7.5) {       // test outputs: 3 reflection, 4 what is seen through the water, 5 fresnel, 6 thickness, 7 sun glitter
        const float dbg = relief.w;
        return float4(dbg < 3.5 ? refl : dbg < 4.5 ? refracted : dbg < 5.5 ? reflectance.xxx : dbg < 6.5 ? float3(path, path, path) / 8.0 : spec, 1.0);
    }

    // foam: along shores and where hulls and posts meet the water, whitecaps on the steepest crests
    float shore = has_bed ? 1.0 - smoothstep(0.0, 1.3, dz) : 0.0;
    if (has_bed && shore > 0.0) {
        const float dzx = water_thickness_at(px + int2(3, 0)), dzy = water_thickness_at(px + int2(0, 3));
        const float dzm = water_thickness_at(px - int2(3, 0)), dzu = water_thickness_at(px - int2(0, 3));
        const float step_world = max(length(water_view_pos(px + int2(3, 0), zs) - P), 1e-3);
        const bool ends = tier < 2u && (dzx < 0.0 || dzy < 0.0 || dzm < 0.0 || dzu < 0.0);      // from the enhanced tier on the contact search finds the things that stand in the water
        const float slope = (abs((dzx < 0.0 ? dz : dzx) - dz) + abs((dzy < 0.0 ? dz : dzy) - dz) + abs((dzm < 0.0 ? dz : dzm) - dz) + abs((dzu < 0.0 ? dz : dzu) - dz)) / (4.0 * step_world);
        shore *= ends ? 1.0 : max(0.08 + 0.92 * smoothstep(0.10, 0.45, slope), 0.55 * (1.0 - smoothstep(0.0, 0.25, dz)));
    }
    const float nz = water_noise(wxz * 1.9 + time * float2(0.21, -0.17) - flow * time * 0.3) * 0.65 + water_noise(wxz * 4.3 - time * 0.33) * 0.35;
    float foam = shore * smoothstep(0.30, 0.72, nz + shore * 0.45);
    if (has_bed) {
        const float rings = smoothstep(0.62, 0.95, sin(dz * 12.0 - time * 1.9 + nz * 4.0) * 0.5 + 0.5) * (1.0 - smoothstep(0.15, 1.6, dz)) * smoothstep(0.0, 0.25, dz);
        foam = max(foam, rings * 0.5 * smoothstep(0.1, 0.5, shore));
    }
    if (crack_fill || clear_pool) foam = 0.0;
    if (tier >= 3u && !clear_pool) {
        const float crest = length((n - ng).xy);
        foam = max(foam, smoothstep(0.46, 0.64, crest) * smoothstep(0.62, 0.86, nz) * 0.55);
        if (has_bed) foam = max(foam, (1.0 - smoothstep(1.3, 2.8, dz)) * smoothstep(0.62, 0.85, nz) * 0.30);
    }
    // a clear pool meets the arcade's translucent edge strip (the same water drawn by the game): no contact foam there, it drew a white seam
    if (tier >= 2u && !crack_fill && !clear_pool) {
        const float cd = oc_contact(px, P, tier, fp);
        const float cw = 1.6;
        foam = max(foam, (1.0 - smoothstep(0.15, cw, cd)) * smoothstep(0.22, 0.62, nz + (1.0 - saturate(cd / cw)) * 0.55) * 0.95);
    }
    if (relief.w > 9.5) return float4(under, 1.0);      // test output 10: the picture under the water (the bed as drawn)
    if (relief.w > 8.5) return float4(has_bed ? 1.0 : 0.0, saturate(dz / 40.0), bed_vis, 1.0);      // test output 9: bed found, deep thickness, bed visibility
    if (relief.w > 7.5) return float4(foam, shore, has_bed ? dz / 4.0 : 1.0, 1.0);      // test output 8: foam, shore, thickness
    const float3 foam_colour = lerp(float3(0.93, 0.97, 1.0), wb.rgb * 2.2, 0.25) * saturate(lm * 1.5 + 0.36);
    const float cover = 1.0;      // the bed is already in the refraction term: no second, undisturbed copy of it (that drew a hairline where it meets the surface)
    float3 result = lerp(under, col, cover);
    result = lerp(result, foam_colour, foam * 0.85);
    return float4(result, 1.0);
}

#endif
float4 PSWaterResolve(float4 pos : SV_Position) : SV_Target0 {
    const int2 px = int2(pos.xy);
    float4 ws = tex1.Load(int3(px, 0));
#ifdef GDL_FLUIDS
    if (ws.a < 0.5) {
        // a crack between two ocean polygons (one pixel wide, water on both sides): filled from the neighbour, no background line
        const int2 sx = int2(1, 0), sy = int2(0, 1);
        const float4 wl = tex1.Load(int3(max(px - sx, int2(0, 0)), 0)), wr = tex1.Load(int3(min(px + sx, int2(rt.xy) - 1), 0));
        const float4 wu = tex1.Load(int3(max(px - sy, int2(0, 0)), 0)), wd = tex1.Load(int3(min(px + sy, int2(rt.xy) - 1), 0));
        const bool oc_l = wl.a > 0.565 && wl.a < 0.59, oc_r = wr.a > 0.565 && wr.a < 0.59, oc_u = wu.a > 0.565 && wu.a < 0.59, oc_d = wd.a > 0.565 && wd.a < 0.59;
        // shaded as the neighbour (its depth, picture and flags): the crack pixel's own depth / colour belong to what lies behind the gap
        if (oc_l && oc_r) { const int2 q = max(px - sx, int2(0, 0)); return ocean_resolve(q, wl, q); }
        if (oc_u && oc_d) { const int2 q = max(px - sy, int2(0, 0)); return ocean_resolve(q, wu, q); }
        discard;
    }
    if (ws.a > 0.565 && ws.a < 0.59) return ocean_resolve(px, ws, px);
#else
    if (ws.a < 0.5) discard;
#endif
    if (ws.a < 0.59) return solid_reflect(px, ws);
    const uint tier = (uint)(relief.x + 0.5);
    const bool rt_on = relief.y > 0.5;
    const float4 wb = tex0.Load(int3(px, 0));
    const float3 under = dsttex.Load(int3(px, 0)).rgb;
    const float zs = ws.b;
    float3 n = oct_decode_w(ws.rg);
    const float3 ng = oct_decode_w(mat_al.Load(int3(px, 0)).rg);
    const float3 P = water_view_pos(px, zs);
    const float plen = length(P);
    const float3 V = -P / max(plen, 1e-4);
    if (dot(n, V) < 0.0) n = -n;
    if (relief.w > 0.5 && relief.w < 2.5) {       // 1 = water texture, 2 = wave normal in world xz
        const float2 nw = float2(dot(world_x.xyz, n), dot(world_z.xyz, n));
        return relief.w < 1.5 ? float4(wb.rgb, 1.0) : float4(0.5 + nw.x * 1.5, 0.5 + nw.y * 1.5, 0.5, 1.0);
    }
    if (tier >= 2u) {
        // fine ripples on top of the waves (reflection detail): two moving octaves of a gradient noise in world space
        const float2 wq = float2(world_x.w + dot(world_x.xyz, P), world_z.w + dot(world_z.xyz, P));
        const float tt = jit.z;
        const float2 dg = float2(water_noise(wq * 7.0 + tt * float2(0.4, 0.3)) - water_noise(wq * 7.0 + 0.3 + tt * float2(0.4, 0.3)),
                                 water_noise(wq * 13.0 - tt * 0.5) - water_noise(wq * 13.0 + 0.3 - tt * 0.5));
        const float fpw = length(water_view_pos(px + int2(1, 0), zs) - P);       // world size of a pixel: ripples near it alias and sparkle
        n = normalize(n + (world_x.xyz * dg.x + world_z.xyz * dg.y) * (tier >= 3u ? 0.20 : 0.13) * saturate(dot(ng, world_y.xyz) * 2.0) *
                          saturate((0.11 / max(fpw, 1e-4) - 2.0) / 3.0));
    }
    const float ndv = saturate(dot(n, V));
    const float fres = 0.02 + 0.98 * pow(1.0 - ndv, 5.0);
    const float3 up = world_y.xyz;
    const float3 to_light = normalize(-light.xyz);
    const float sun = saturate(light.w);
    // thickness of the water along the eye ray (the depth of the opaque scene is the bed)
    const float dp = mat_n.Load(int3(px, 0)).r;
    const bool has_bed = dp > 0.0;
    const float zb = has_bed ? screen.z / dp : 1.0e4;
    const float dz = has_bed ? max(zb - zs, 0.0) : 24.0;
    const float path = min(dz * plen / max(zs, 1e-3), 14.0);
    const float time = jit.z;

    // what lies behind the water, undistorted: no wave refraction offset (it warped the bed like a heat haze; removed at the user's request)
    const float2 dn = (n - ng).xy;
    float3 bed = under;
    if (rt_on) {
        const float4 rr = mat_he.Load(int3(px, 0));      // ray-traced refraction: the shaded bed seen through the surface, a = hit
        if (rr.a > 0.5) bed = rr.rgb;
    }
    // light focused on the bed by the waves, strongest where the water is shallow
    if (has_bed) {
        const float3 bed_view = P * (zb / max(zs, 1e-3));
        const float3 bed_delta = float3(dot(world_x.xyz, bed_view), dot(world_y.xyz, bed_view), dot(world_z.xyz, bed_view));
        const float caustic_raw = water_caustic(float2(world_x.w + bed_delta.x, world_z.w + bed_delta.z), time, tier);
        const float caustic = caustic_raw / (1.0 + caustic_raw * 0.55);
        const float shallow_focus = smoothstep(0.15, 1.8, dz);
        const float bed_headroom = saturate(1.0 - max(bed.r, max(bed.g, bed.b)) * 0.85);
        bed *= 1.0 + (tier >= 3u ? 0.52 : tier == 2u ? 0.44 : 0.36) * caustic * shallow_focus * exp(-path * 0.10) * (0.35 + 0.65 * sun) *
                     saturate(dot(ng, up) * 2.0) * bed_headroom;
    }
    const float3 transmit = exp(-float3(0.055, 0.022, 0.013) * path);
    const float scatter = 1.0 - exp(-path * 0.08);
    const float body_alpha = saturate(wb.a + scatter * 0.20);
    float3 refracted = lerp(bed * transmit, wb.rgb, body_alpha);
    // murk: the deeper the water, the more of its own dark body colour replaces the bed (darker, never more saturated); shallows stay clear
    {
        const float murk_k = 1.0 - exp(-path * 0.17);
        const float3 murk_col = wb.rgb * 0.34 + float3(0.010, 0.014, 0.008);
        refracted = lerp(refracted, murk_col, murk_k * 0.55);
    }

    // Reflection uses the same priority as the ocean pass.
    const float3 R = reflect(-V, n);
    float3 sky = water_sky(R, up, to_light);
    {
        // reflection detail: the sky is not flat; slow cloud-like variation along the reflected direction
        const float2 cp = float2(dot(R, world_x.xyz), dot(R, world_z.xyz)) / max(dot(R, up) + 0.35, 0.15);
        const float cl = water_noise(cp * 1.7 + time * 0.015) * 0.65 + water_noise(cp * 4.1 - time * 0.03) * 0.35;
        sky *= 0.78 + 0.5 * smoothstep(0.25, 0.8, cl);
    }
    float4 rr = float4(0, 0, 0, 0);
    if (rt_on) rr = mat_rm.Load(int3(px, 0));      // ray-traced reflection: shaded hit, a = 1 hit
    float3 refl = sky;
    const float4 mirror = water_mirror(px, P, ng, n);
    const float ssr_w = water_ssr_weight(tier, fres, mirror, rr);
    [branch] if (ssr_w > 0.0) {
        // the mirror ray follows the broad surface, not every ripple: per-pixel ripple rays hit and miss from frame to frame (flicker)
        const float3 Rs = reflect(-V, normalize(lerp(ng, n, 0.30)));
        const float4 ssr = water_ssr(P + ng * 0.05, Rs, tier >= 3u ? 28u : (tier == 2u ? 20u : 12u), true);
        refl = lerp(sky, ssr.rgb, ssr.a * ssr_w);
    }
    refl = reflected_scene(refl, mirror, rr);
    if (relief.w > 2.5 && relief.w < 3.5) return float4(refl, 1.0);
    // sun glints: a narrow lobe of the light on the waves
    const float glint = pow(saturate(dot(R, to_light)), tier >= 2u ? 420.0 : 260.0) * sun * (tier >= 2u ? 2.6 : 1.8);
    refl += glint * float3(1.0, 0.96, 0.86);
    if ((flags & F_FOG) && (flags & F_FOG_ON)) refl = lerp(refl, fogc.rgb, saturate(fog_factor(1.0 / max(zs, 1e-3))));
    float3 col = lerp(refracted, refl, water_reflectance(fres, max(mirror.a, rr.a)) * 0.92);

    // foam: along shores and where objects meet the water, broken up by moving noise
    // Shallow is not shore: a wide film of water over flat ground (under 1.1 units thick everywhere) used to turn into one pale foam slab.
    // The thickness must also change quickly across the screen (the bed rising through the surface) or the water must end next to it.
    float shore = has_bed ? 1.0 - smoothstep(0.0, 1.1, dz) : 0.0;
    if (has_bed && shore > 0.0) {
        const float dzx = water_thickness_at(px + int2(3, 0)), dzy = water_thickness_at(px + int2(0, 3));
        const float dzm = water_thickness_at(px - int2(3, 0)), dzu = water_thickness_at(px - int2(0, 3));
        const float step_world = max(length(water_view_pos(px + int2(3, 0), zs) - P), 1e-3);
        // Only treat a boundary as a shore end when water stops on one side (not a thin crack between adjacent water quads)
        const bool ends = dz < 0.75 && (((dzx < 0.0) != (dzm < 0.0)) || ((dzy < 0.0) != (dzu < 0.0)));
        const float slope = (abs(max(dzx, 0.0) - dz) + abs(max(dzy, 0.0) - dz) + abs(max(dzm, 0.0) - dz) + abs(max(dzu, 0.0) - dz)) / (4.0 * step_world);
        shore *= ends ? 1.0 : 0.08 + 0.92 * smoothstep(0.10, 0.45, slope);
    }
    const float2 wxz = float2(world_x.w + dot(world_x.xyz, P), world_z.w + dot(world_z.xyz, P));
    const float flow_fast = saturate((ws.a - 0.6) / 0.4);
    const float lum_wb = dot(wb.rgb, float3(0.2126, 0.7152, 0.0722));
    // Feather foam to zero right at dz = 0 so it never paints a hard opaque outline along banks, pilings or flat reed cards
    const float edge_feather = has_bed ? smoothstep(0.0, 0.22, dz) : 1.0;
    const float still_scale = lerp(0.28 + 0.35 * smoothstep(0.08, 0.35, lum_wb), 0.85, flow_fast);
    float nz = water_noise(wxz * 1.9 + time * float2(0.21, -0.17)) * 0.65 + water_noise(wxz * 4.3 - time * 0.33) * 0.35;
    float foam = shore * smoothstep(0.36, 0.78, nz + shore * 0.18) * edge_feather * still_scale;
    if (tier >= 3u) {
        // crest foam on the steepest waves and a faint trail band behind the shore line
        foam = max(foam, smoothstep(0.70, 1.10, length(dn) * 4.0) * smoothstep(0.70, 0.90, nz) * 0.22);
        foam = max(foam, (1.0 - smoothstep(1.1, 2.4, dz)) * smoothstep(0.62, 0.85, nz) * 0.28 * float(has_bed) * still_scale);
    }
    if (flow_fast > 0.05) foam = max(foam, flow_fast * smoothstep(0.66, 0.92, water_noise(wxz * 3.3 + time * float2(1.3, 0.9)) * 0.6 + nz * 0.4) * 0.30);
    if (has_bed) {
        // contact rings: thin bright ripples travelling out from posts, banks and planks where the water meets them
        const float rings = smoothstep(0.62, 0.95, sin(dz * 12.0 - time * 1.9 + nz * 4.0) * 0.5 + 0.5) * (1.0 - smoothstep(0.15, 1.6, dz)) * smoothstep(0.0, 0.25, dz);
        foam = max(foam, rings * 0.45 * smoothstep(0.1, 0.5, shore) * still_scale);
    }
    const float3 foam_colour = lerp(float3(0.88, 0.93, 0.96), wb.rgb * 2.0, 0.45) * saturate(lum_wb * 1.6 + 0.18);
    // a soft shore: the water thins out over the last stretch before it meets the ground
    const float cover = has_bed ? smoothstep(0.0, 0.65, dz) : 1.0;
    float3 result = lerp(under, col, cover);
    result = lerp(result, foam_colour, foam * 0.55);
    return float4(result, 1.0);
}

// ---- stacked multiply blends without target copies (smoke): accumulate, then replay
// Accumulation target (additive): rgb = sum over layers of -log2(layer factor), a = layer count.
float4 PSAccum(VsOut i) : SV_Target0 {
    float4 ca = colour_of(i);
    return float4(-log2(max(ca.rgb, 1.0 / 512.0)), 1.0);
}

// Particle coverage for the reactive mask of a temporal upscaler (docs/upscalers.md 3 and 12): how much
// of the picture behind it a particle replaces. Alpha blends: the alpha; multiply (smoke): the darkening;
// additive: the brightness added. Target R8_UNORM, blend MAX.
float4 PSMask(VsOut i) : SV_Target0 {
    float4 ca = colour_of(i);
    float m = ca.a;
    if (blend_src == 2 && blend_dst == 0) m = 1.0 - min(ca.r, min(ca.g, ca.b));
    else if (blend_src == 4 && blend_dst == 1) m = max(ca.r, max(ca.g, ca.b));
    return float4(saturate(m), 0.0, 0.0, 0.0);
}

Texture2D post_col : register(t0);
Texture2D post_mv : register(t1);
Texture2DMS<float> depth_ms : register(t2);
float4 VSPost(uint id : SV_VertexID) : SV_Position {
    return float4((id == 1) ? 3.0 : -1.0, (id == 2) ? -3.0 : 1.0, 0.0, 1.0);
}
int3 store565(int3 c, int d) {
    return int3(min(((c.r << 1) - (c.r >> 4) + (c.r >> 7) + d) >> 4, 31),
                min(((c.g << 2) - (c.g >> 4) + (c.g >> 6) + d) >> 4, 63),
                min(((c.b << 1) - (c.b >> 4) + (c.b >> 7) + d) >> 4, 31));
}
int3 expand565(int3 q) { return int3((q.r << 3) | (q.r >> 2), (q.g << 2) | (q.g >> 4), (q.b << 3) | (q.b >> 2)); }
// Replays the Voodoo recurrence "read 5-6-5, add the dither subtraction, multiply by the layer,
// store through the dither" once per accumulated layer, every layer taken as the geometric mean
// of the layers of the pixel. The dither cell is taken on the arcade pixel grid.
float4 PSSmoke(float4 pos : SV_Position) : SV_Target0 {
    float4 acc = post_col.Load(int3(pos.xy, 0));
    if (acc.a < 0.5) discard;
    int3 src = (int3)floor(saturate(exp2(-acc.rgb / acc.a)) * 255.0 + 0.5);
    int2 g = int2(floor(pos.xy * smokep.xy));
    int d = dither4[(g.y & 3) * 4 + (g.x & 3)];
    int sub = (15 - d) >> 1;
    int3 q = store565((int3)round(dsttex.Load(int3(pos.xy, 0)).rgb * 255.0), d);
    int k = min((int)floor(acc.a + 0.5), 96);
    for (int j = 0; j < k; ++j) {
        int3 e = expand565(q) + int3(sub, sub >> 1, sub);
        q = store565(clamp((src * (e + 1)) >> 8, 0, 255), d);
    }
    return float4(expand565(q) / 255.0, 1.0);
}

// ---- smoke on the arcade grid (SmokeMode::kArcadeRatio)
// 1. PSDown / PSDownDepth: the scene so far, box-filtered to the arcade grid and stored the way the
//    Voodoo frame buffer would hold it (dithered 5-6-5); depth at the arcade pixel centre.
// 2. the particles are drawn there one by one through the exact path of PS (F_EXACT).
// 3. PSRatio: result / start per channel; PSSmooth: the ratio with the 4x4 dither period averaged out.
// 4. PSApply multiplies the picture (any size, any sample count) by the ratio.
float4 PSDown(float4 pos : SV_Position) : SV_Target0 {
    float2 k = 1.0 / smokep.xy;                    // target pixels per arcade pixel
    int n = clamp((int)ceil(max(k.x, k.y) - 0.01), 1, 8);
    float2 org = floor(pos.xy) * k;
    float3 s = float3(0, 0, 0);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
            s += post_col.SampleLevel(s_cc, (org + (float2(x, y) + 0.5) * k / n) / rt.xy, 0).rgb;
    s /= n * n;
    int2 g = int2(pos.xy);
    int d = dither4[(g.y & 3) * 4 + (g.x & 3)];
    int3 q = store565((int3)floor(saturate(s) * 255.0 + 0.5), d);
    return float4(expand565(q) / 255.0, 1.0);
}
// The arcade-grid colour copied texel for texel into the destination copy (8-bit unorm in and out: exact), drawn under a
// scissor box per particle in place of a copy command (smoke_lo_copy)
float4 PSLoRefresh(float4 pos : SV_Position) : SV_Target0 { return post_col.Load(int3(pos.xy, 0)); }
// Single-sample copy of the scene depth for the soft light shafts: the nearest of the samples (reverse-Z: the largest).
float PSSoftDepth(float4 pos : SV_Position) : SV_Target0 {
    return dsttex.Load(int3(int2(pos.xy), 0)).r;
}
float PSSoftDepthMS(float4 pos : SV_Position) : SV_Target0 {
    uint w, h, ns;
    depth_ms.GetDimensions(w, h, ns);
    float d = 0.0;
    for (uint s = 0; s < ns; ++s) d = max(d, depth_ms.Load(int2(pos.xy), s));
    return d;
}
float PSDownDepth(float4 pos : SV_Position) : SV_Depth {
    return dsttex.Load(int3(int2((floor(pos.xy) + 0.5) / smokep.xy), 0)).r;
}
float PSDownDepthMS(float4 pos : SV_Position) : SV_Depth {
    return depth_ms.Load(int2((floor(pos.xy) + 0.5) / smokep.xy), 0);
}
float4 PSRatio(float4 pos : SV_Position) : SV_Target0 {
    float3 e = post_col.Load(int3(pos.xy, 0)).rgb, b = post_mv.Load(int3(pos.xy, 0)).rgb;
    float3 r = saturate(e / max(b, 1.0 / 255.0));
    // a channel with only a few codes left cannot tell its ratio (the red of a teal sea: smoke over it turned violet); it takes the grey one
    if (finish.w > 0.5) {
        const float3 grey = float3(0.2126, 0.7152, 0.0722);
        r = lerp(saturate(dot(e, grey) / max(dot(b, grey), 1.0 / 255.0)).xxx, r, smoothstep(0.06, 0.22, b));
    }
    return float4(r, 1.0);
}
float4 PSSmooth(float4 pos : SV_Position) : SV_Target0 {
    // 5 x 5 taps with half weight at the ends: every phase of the 4 x 4 dither cell gets the same weight
    static const float w5[5] = {0.5, 1.0, 1.0, 1.0, 0.5};
    int2 p = int2(pos.xy), hi = int2(lo.xy) - 1;
    float3 s = float3(0, 0, 0);
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x)
            s += w5[y + 2] * w5[x + 2] * post_col.Load(int3(clamp(p + int2(x, y), int2(0, 0), hi), 0)).rgb;
    return float4(s / 16.0, 1.0);
}
float4 PSApply(float4 pos : SV_Position) : SV_Target0 {
    float2 g = pos.xy * smokep.xy;                 // arcade pixel coordinates of this target pixel
    int2 gi = clamp(int2(g), int2(0, 0), int2(lo.xy) - 1);
    float3 r;
    if (smokep.z < 0.5) r = post_col.Load(int3(gi, 0)).rgb;
    else if (smokep.z < 1.5) r = post_col.SampleLevel(s_cc, g * lo.zw, 0).rgb;
    else if (smokep.z > 2.5) r = post_mv.SampleLevel(s_cc, g * lo.zw, 0).rgb;
    else {
        float3 sm = post_mv.Load(int3(gi, 0)).rgb;
        r = post_mv.SampleLevel(s_cc, g * lo.zw, 0).rgb * (post_col.Load(int3(gi, 0)).rgb / max(sm, 1.0 / 1024.0));
    }
    return float4(saturate(r), 1.0);               // blended as destination * source
}

// ---- emissive bloom (material model PBR; scene_renderer.cpp bloom_pass)
// Only light that is both bright and saturated glows: lava, fire, torches, runes, coloured magic. White and grey
// (snow, stone in sunlight, white UI art) and dark colours are kept out, so the dungeons stay dark and readable.
float3 bloom_source(float3 c) {
    const float peak = max(c.r, max(c.g, c.b));
    const float saturation = (peak - min(c.r, min(c.g, c.b))) / max(peak, 1e-3);
    const float weight = smoothstep(0.60, 0.97, peak) * smoothstep(0.28, 0.62, saturation);
    return c * weight;
}
float4 PSBloomDown(float4 pos : SV_Position) : SV_Target0 {
    // 4 x 4 target pixels per bloom texel: four bilinear taps, each the mean of a 2 x 2 block
    const float2 base = pos.xy * 4.0 - 2.0;
    float3 s = 0;
    [unroll] for (uint k = 0; k < 4; ++k) {
        const float2 p = base + float2((k & 1) ? 3.0 : 1.0, (k & 2) ? 3.0 : 1.0);
        s += bloom_source(post_col.SampleLevel(s_cc, p / rt.xy, 0).rgb);
    }
    return float4(s * 0.25, 1.0);
}
float3 bloom_blur(float2 pos, float2 axis) {
    // 13-tap Gaussian (sigma about 3 bloom texels = 12 target pixels) from 7 bilinear taps
    static const float w[7] = {0.1964, 0.2969, 0.0945, 0.0104, 0.2969, 0.0945, 0.0104};
    static const float o[7] = {0.0, 1.4118, 3.2941, 5.1765, -1.4118, -3.2941, -5.1765};
    uint width, height;
    post_col.GetDimensions(width, height);
    const float2 size = float2(width, height);
    float3 s = 0;
    [unroll] for (uint k = 0; k < 7; ++k) s += w[k] * post_col.SampleLevel(s_cc, (pos + axis * o[k] * 1.5) / size, 0).rgb;
    return s / (0.1964 + 2.0 * (0.2969 + 0.0945 + 0.0104));
}
float4 PSBloomBlurH(float4 pos : SV_Position) : SV_Target0 { return float4(bloom_blur(pos.xy, float2(1, 0)), 1.0); }
float4 PSBloomBlurV(float4 pos : SV_Position) : SV_Target0 { return float4(bloom_blur(pos.xy, float2(0, 1)), 1.0); }
float4 PSBloomAdd(float4 pos : SV_Position) : SV_Target0 {
    const float3 g = post_col.SampleLevel(s_cc, pos.xy / rt.xy, 0).rgb;
    // the glow spills onto the surroundings; on the emitter itself it is mostly withheld, so a field of lava keeps
    // its texture instead of washing to flat yellow (dsttex: the scene copy the bright pass read)
    const float3 here = dsttex.Load(int3(pos.xy, 0)).rgb;
    const float source = max(bloom_source(here).r, max(bloom_source(here).g, bloom_source(here).b)) /
                         max(max(here.r, max(here.g, here.b)), 1e-3);
    return float4(g * bloom.x * (1.0 - 0.8 * source), 0.0);
}

// ---- delivery into the targets of the caller: colour through the DAC gamma table (gamma1), motion, depth
struct Deliver { float4 col : SV_Target0; float2 mv : SV_Target1; float depth : SV_Depth; };
Deliver deliver(float4 pos, float depth, bool ms) {
    Deliver o;
    float3 raw = post_col.Load(int3(pos.xy, 0)).rgb;
    float3 c = raw;
    if ((finish.x > 0.5 || finish.y > 0.0) && depth > 0.0) {
        // Circle of confusion in arcade pixels (at most 1.5 of them), so the look is the same at 1080p and 4K (it
        // was a fixed 3 target pixels: strong at 512 x 384, invisible at 4K). Two rings of bilinear taps; a tap
        // much nearer than this pixel (a sharp foreground edge) is left out so focused objects do not bleed.
        float coc = finish.x > 0.5 ? saturate(abs(depth - finish.z) * 8.0) * 1.5 * (rt.y / 384.0) : 0.0;
        // [title camera] only the background behind the focal plane softens, by at most 1.1 arcade pixels
        if (finish.y > 0.0 && depth < finish.z)
            coc = max(coc, saturate((finish.z - depth) / finish.z * 1.6) * 1.1 * finish.y * (rt.y / 384.0));
        if (coc > 0.35) {
            static const float2 offs[8] = {
                float2(1,0), float2(-1,0), float2(0,1), float2(0,-1),
                float2(0.7071,0.7071), float2(-0.7071,0.7071), float2(0.7071,-0.7071), float2(-0.7071,-0.7071)
            };
            float3 blur = raw * 2.0;
            float weight = 2.0;
            [unroll] for (uint k = 0; k < 16; ++k) {
                const float2 o = offs[k & 7] * coc * (k < 8 ? 1.0 : 0.5) + (k < 8 ? 0.0 : 0.5) * offs[(k + 1) & 7] * coc * 0.35;
                const float2 q = clamp(pos.xy + o, float2(0.5, 0.5), rt.xy - 0.5);
                const float tap_depth = ms ? depth_ms.Load(int2(q), 0) : dsttex.Load(int3(int2(q), 0)).r;
                const float keep = tap_depth > depth + abs(depth - finish.z) * 0.5 ? 0.0 : 1.0;
                blur += post_col.SampleLevel(s_cc, q / rt.xy, 0).rgb * keep;
                weight += keep;
            }
            c = blur / weight;
        }
    }
    if (finish.y > 0.0) {
        // [title camera] warm cinematic grade: a little warmth, a soft shoulder and a touch more saturation
        const float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
        float3 g = lerp(luma.xxx, c, 1.08) * float3(1.045, 1.0, 0.915);
        g = g / (1.0 + 0.06 * max(g - 0.75, 0.0));
        c = lerp(c, max(g, 0.0), finish.y);
    }
    c *= 255.0;
    o.col = float4(gamma1(c.r, 0), gamma1(c.g, 1), gamma1(c.b, 2), 1.0);
    o.mv = post_mv.Load(int3(pos.xy, 0)).rg;
    o.depth = depth;
    return o;
}
Deliver PSDeliver(float4 pos : SV_Position) { return deliver(pos, dsttex.Load(int3(pos.xy, 0)).r, false); }
// MSAA: the nearest sample (largest value in reverse-Z)
Deliver PSDeliverMS(float4 pos : SV_Position) {
    uint w, h, n;
    depth_ms.GetDimensions(w, h, n);
    float d = 0.0;
    for (uint k = 0; k < n; ++k) d = max(d, depth_ms.Load(int2(pos.xy), k));
    return deliver(pos, d, true);
}
)HLSL"
