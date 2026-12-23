#pragma once
// HLSL of the GPU smoke / fire simulation and of the projected decals (docs/scene_render.md, section "GPU effects").
// Compiled by gpu_fx.h with D3DCompile. Entry points: CSSim, VSParticle, PSParticle, VSDecal, PSDecal.
// Macros: FX_SAMPLES (MSAA sample count of the scene depth, 1 = single sample).
//
// The simulation lives in world space, so smoke stays where it was left when the camera moves. Everything that
// is drawn is blended into the scene colour after the opaque scene and the game's own particles, without writing
// depth or motion vectors; scene depth is read as a texture (soft intersections).

namespace gdl::scene_render {

inline const char* const kFxShader = R"HLSL(
#ifndef FX_SAMPLES
#define FX_SAMPLES 1
#endif
#if FX_SAMPLES > 1
#define FX_MS 1
#endif

cbuffer FxCB : register(b0) {
    float4 vrow0, vrow1, vrow2;   // world -> view rows
    float4 vproj;                 // xscale, yscale, xcenter (with the wide-screen offset), ycenter
    float4 scr;                   // game width, 384, near, samples
    float4 tgt;                   // target width, height, 1 / width, 1 / height
    float4 tm;                    // projection jitter (ndc) xy, game time, dt
    float4 simp;                  // wind xyz, turbulence gain
    float4 misc;                  // x: G-buffer valid, y: -, z: largest particle radius (fraction of the target height), w: quality 1 / 2
    float4 upv;                   // world up in view space xyz, floor height (-1e9 = unknown)
    uint4 cnt;                    // pool size, group count, new particles, ring head
    float4 amb;                   // ambient rgb, key light gain
    float4 lights[32];            // 16 x { view position, range }, { colour, intensity }
    float4 storm;                 // weather kind, gust, lightning, intensity
    float4 cloud[4];              // clouds of explosions: view position, half size (0 = none)
    float4 part;                  // x: 0 = the whole pool, 1 = what stands behind a cloud, 2 = the rest
};
cbuffer Frame : register(b1) {
    float4 fogc;
    float4 viewp;
    float4 viewp_prev;
    float4 screen;
    float4 rt;
    float4 light;                 // light vector xyz (view space, direction of travel), intensity
    float4 shadeg;                // lit scale, lit offset, pre-lit scale, pre-lit offset
    float4 fogt[16];
    float4 shelter_pad[233];     // c23..255, skip scene-only fields to c256
)HLSL"
#include "scene_shelter_shader.inl"
R"HLSL(

struct Particle {
    float4 a;   // pos xyz, age
    float4 b;   // vel xyz, life
    float4 c;   // colour rgb, size
    float4 d;   // heat, kind + 16 * weather kind, seed (0..1), opacity
};
struct Group {
    float4 pos_radius;    // world position, spawn radius
    float4 vel_spread;    // base velocity, random speed
    float4 col_heat;      // colour rgb, heat
    float4 size_life;     // size, life, rise (+ up, - down), drag
    float4 extra;         // opacity, pre-warm, layer half-height, weather kind
    uint4 kcfs;           // kind, count, first (index within the frame's new particles), seed
};
RWStructuredBuffer<Particle> pool_rw : register(u0);
StructuredBuffer<Group> groups : register(t5);
StructuredBuffer<Particle> pool_ro : register(t0);

// ---------------------------------------------------------------- noise
float h11(float p) { p = frac(p * 0.1031); p *= p + 33.33; p *= p + p; return frac(p); }
float h21(float2 p) { float3 q = frac(float3(p.xyx) * 0.1031); q += dot(q, q.yzx + 33.33); return frac((q.x + q.y) * q.z); }
uint pcg(uint v) { uint s = v * 747796405u + 2891336453u; uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u; return (w >> 22u) ^ w; }
float rnd(inout uint s) { s = pcg(s); return float(s >> 8) * (1.0 / 16777216.0); }
float vnoise(float2 p) {
    float2 i = floor(p), f = frac(p);
    float a = h21(i), b = h21(i + float2(1, 0)), c = h21(i + float2(0, 1)), d = h21(i + float2(1, 1));
    float2 u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
}
float fbm(float2 p) {
    float s = 0.0, a = 0.5;
    [unroll] for (int k = 0; k < 4; ++k) { s += a * vnoise(p); p = p * 2.03 + 11.7; a *= 0.5; }
    return s * 1.0667;
}
float2 rot2(float2 p, float a) { float s = sin(a), c = cos(a); return float2(c * p.x - s * p.y, s * p.x + c * p.y); }
float3 curl3(float3 p, float t) {
    float3 q = p * 0.85 + float3(0.0, t * 0.30, 0.0);
    float3 a = float3(sin(q.y * 1.7 + q.z * 1.3 + t * 0.9), sin(q.z * 1.5 + q.x * 1.9 + t * 0.7), sin(q.x * 1.6 + q.y * 1.2 + t * 1.1));
    float3 b = float3(cos(q.z * 2.9 - q.y * 2.3 + t * 0.4), cos(q.x * 3.1 - q.z * 2.1), cos(q.y * 2.7 - q.x * 2.5 + t * 0.5));
    return a + 0.5 * b;
}

// ---------------------------------------------------------------- simulation
// kinds: 0 smoke (heat > 0 = pyroclastic fire-lit blast smoke), 1 flame (heat > 1.05 = explosion fireball),
//        2 ember/spark streak, 3 spell wisp, 4 arcane mote (weather: the splash of a rain drop), 5 gothic ash/leaf, 6 rain/snow/sand,
//        8 horizontal ground shockwave ring, 9 explosive core flash burst,
//        10 Death deep pitch-black billowing smoke (heat > 0.5 = lingering trail),
//        11 Death whipping black shadow streak, 12 Death haunting ghost / spectral wisp,
//        13 Explosive deep red arterial blood mist (heat > 0.5 = lingering low crimson haze),
//        14 Teleport swirling living-fog vortex mist (heat < 0.5 = gathering swirl, heat >= 0.5 = outward bloom),
//        15 Teleport helical arcane energy ribbon / runic thread
Particle spawn(Group g, uint k) {
    uint s = g.kcfs.w * 2654435761u + k * 40503u + cnt.w * 97u + 12345u;
    Particle p;
    float3 u = float3(rnd(s), rnd(s), rnd(s));
    float3 dir = normalize(u * 2.0 - 1.0 + 1e-4);
    float r = g.pos_radius.w * pow(rnd(s), 0.45);
    float y_scale = g.kcfs.x == 1u ? (g.col_heat.w > 1.05 ? 0.65 : 0.25)
                  : (g.kcfs.x == 8u ? 0.02
                  : (g.kcfs.x == 10u ? 0.68
                  : (g.kcfs.x == 11u ? 0.85
                  : (g.kcfs.x == 12u ? 0.90
                  : (g.kcfs.x == 13u ? 0.78
                  : (g.kcfs.x == 14u ? 0.55
                  : (g.kcfs.x == 15u ? 0.72
                  : (g.kcfs.x >= 4u && g.kcfs.x <= 6u ? 0.48 : 1.0))))))));
    float3 flat = float3(1.0, y_scale, 1.0);
    p.a = float4(g.pos_radius.xyz + dir * r * flat, 0.0);
    float3 rv = float3(rnd(s), rnd(s), rnd(s)) * 2.0 - 1.0;
    if (g.kcfs.x == 8u || g.kcfs.x == 9u) {
        p.b.xyz = g.vel_spread.xyz;
        p.b.w = max(0.05, g.size_life.y * (0.90 + 0.20 * rnd(s)));
        p.c = float4(g.col_heat.xyz, g.size_life.x * (0.92 + 0.16 * rnd(s)));
    } else if (g.kcfs.x == 13u) {
        // Explosive directional blood-mist cone bursting outward along the killing blow / gib trajectory
        float3 out_d = normalize(float3(dir.x, abs(dir.y) * 0.65 + 0.14, dir.z));
        float vmag = length(g.vel_spread.xyz);
        float3 fwd = vmag > 0.25 ? (g.vel_spread.xyz / vmag) : out_d;
        // Project backward-facing radial vectors forward so the mist surges with the blood & gibs
        float back = dot(out_d, fwd);
        float3 cone_d = normalize(out_d + fwd * max(0.0, 0.55 - back) * 1.15);
        float jet_k = 0.55 + 0.90 * rnd(s);   // varied speeds string the mist into a directional plume
        p.b.xyz = g.vel_spread.xyz * jet_k + (cone_d * 0.62 + rv * 0.32) * g.vel_spread.w;
        float jl = 0.72 + 0.56 * rnd(s);
        p.b.w = max(0.08, g.size_life.y * jl);
        p.c = float4(g.col_heat.xyz * (0.86 + 0.28 * rnd(s)), g.size_life.x * (0.76 + 0.52 * rnd(s)));
    } else {
        p.b.xyz = g.vel_spread.xyz + rv * g.vel_spread.w;
        float jl = 0.65 + 0.7 * rnd(s);
        p.b.w = max(0.05, g.size_life.y * jl);
        p.c = float4(g.col_heat.xyz * (0.85 + 0.3 * rnd(s)), g.size_life.x * (0.7 + 0.6 * rnd(s)));
    }
    p.d = float4(g.col_heat.w, (float)g.kcfs.x, rnd(s), g.extra.x);
    if (g.extra.w > 0.0) {
        // The horizontal disc and height are independent. Pre-warm along the actual trajectory
        // so drops are already at street level on entry and no gap trails the initial wave.
        float angle = u.x * 6.283185;
        float radius = sqrt(u.z) * g.pos_radius.w;
        p.a.xyz = g.pos_radius.xyz + float3(cos(angle) * radius, (u.y * 2.0 - 1.0) * g.extra.z, sin(angle) * radius);
        p.d.y += g.extra.w * 16.0;
        p.b.w = g.size_life.y * lerp(0.87, 1.13, rnd(s));
        float age = (g.extra.y > 0.0 ? p.b.w : tm.w) * rnd(s);
        p.a.w = age;
        p.a.xyz += p.b.xyz * age;
        if (g.kcfs.x == 6u && g.col_heat.w > 0.5) {
            p.a.y -= 3.5 * age * age;
            p.b.y -= 7.0 * age;
        }
        if (g.kcfs.x == 5u) p.d.x *= lerp(0.08, 1.0, smoothstep(0.25, 0.85, p.d.z));
    }
    return p;
}

[numthreads(64, 1, 1)]
void CSSim(uint3 id : SV_DispatchThreadID) {
    uint slot = id.x;
    uint n = cnt.x;
    if (slot >= n) return;
    uint rel = (slot + n - cnt.w) % n;
    if (rel < cnt.z) {
        // emission: find the group that owns this new particle (groups are sorted by first)
        uint lo = 0, hi = cnt.y;
        while (hi - lo > 1) { uint mid = (lo + hi) >> 1; if (groups[mid].kcfs.z <= rel) lo = mid; else hi = mid; }
        Group g = groups[lo];
        pool_rw[slot] = spawn(g, rel - g.kcfs.z);
        return;
    }
    Particle p = pool_rw[slot];
    float life = p.b.w;
    if (p.a.w >= life) return;
    float dt = tm.w;
    uint tag = (uint)(p.d.y + 0.5);
    uint kind = tag & 15u;
    bool weather = tag >= 16u;
    if (weather && (tag >> 4u) != (uint)storm.x) {
        pool_rw[slot] = (Particle)0;
        return;
    }
    float seed = p.d.z;
    float t = saturate(p.a.w / life);
    float3 pos = p.a.xyz, vel = p.b.xyz;
    // motion scales gently with the size of the puff so larger flames stay grounded instead of rocketing off-screen
    float sc = (kind == 10u || kind == 13u) ? clamp(p.c.w * 1.15, 0.55, 2.0) : ((kind == 2u || kind >= 4u) ? 1.0 : clamp(p.c.w * 1.4, 0.45, 2.4));
    float3 turb = curl3(pos * (kind == 0u ? 0.8 : (kind == 10u ? 0.72 : (kind == 13u ? 0.82 : (kind == 11u ? 1.15 : (kind == 12u ? 0.85 : (kind == 4u ? 0.35 : 1.3)))))) / sqrt(sc) + seed * 7.0,
                        tm.z * (kind == 11u ? 1.75 : (kind == 12u ? 1.15 : 1.0))) * simp.w * sqrt(sc);
    float rise = 0.0, drag = 1.0, tg = 1.0, wind_mul = 0.3;
    float3 extra_acc = float3(0, 0, 0);
    if (kind == 0u) {
        rise = (0.65 + 1.05 * (1.0 - t)) * sc; drag = 0.78; tg = 0.50 + 0.95 * t; wind_mul = 0.8;
        if (p.d.x > 0.001) p.d.x *= exp(-dt * 1.45);  // pyroclastic blast smoke cools from glowing core to dark soot
        if (p.d.x < -0.5) { rise = 1.5 * (1.0 - 0.7 * t) * sc; drag = 0.55; tg = 0.45 + 2.3 * t; wind_mul = 1.5; }   // a chimney's plume: leans and tears as it ages
    }
    else if (kind == 1u) { rise = (p.d.x > 1.05 ? 3.4 : 2.9) * sc; drag = p.d.x > 1.05 ? 1.55 : 1.9; tg = 1.15; p.d.x *= exp(-dt * 1.05); }
    else if (kind == 2u) { rise = -3.4; drag = 0.42; tg = 1.35; wind_mul = 0.50; }
    else if (kind == 3u) { rise = 0.35 * sc; drag = 1.2; tg = 1.0 + 1.5 * t; }
    else if (kind == 4u) { rise = 0.06 + 0.16 * sin(tm.z * 0.85 + seed * 23.0); drag = 1.55; tg = 0.45; wind_mul = 0.25; }
    else if (kind == 5u) { rise = -0.68; drag = 1.20; tg = 1.35; wind_mul = 1.15; }
    else if (kind == 6u) {
        if (p.d.x > 0.5) {
            // Rain: brisk gravity with slight per-drop terminal speed variation
            rise = -15.5 - 3.0 * seed; drag = 0.38; tg = 0.18; wind_mul = 1.25;
        } else if (p.d.x > 0.2) {
            // Desert sand grit: low gravity, strong horizontal wind drive
            rise = -0.55; drag = 0.65; tg = 0.85; wind_mul = 2.05;
        } else {
            // Blizzard snow: gentle settling with swirling flutter eddies
            rise = -1.9 - 0.6 * seed; drag = 1.05; tg = 1.25; wind_mul = 1.55;
            float sa = tm.z * (2.4 + seed * 2.2) + seed * 41.0;
            extra_acc = float3(cos(sa), 0.35 * sin(sa * 1.3), sin(sa)) * 1.15;
        }
    } else if (kind == 8u || kind == 9u) {
        rise = 0.0; drag = 1.8; tg = 0.0; wind_mul = 0.0;
    } else if (kind == 10u) {
        // Death deep pitch-black smoke: heavy, swirling around him and lingering low in a rolling wake behind him
        bool is_trail = p.d.x > 0.5;
        rise = (is_trail ? (0.09 + 0.22 * (1.0 - t)) : (0.26 + 0.48 * (1.0 - t))) * sc;
        drag = is_trail ? 1.48 : 1.18;
        tg = (is_trail ? 0.85 : 1.15) + 0.95 * t;
        wind_mul = is_trail ? 0.52 : 0.38;
        float ang = tm.z * (1.8 + seed * 1.5) + seed * 37.0;
        float sgn = (seed > 0.5) ? 1.0 : -1.0;
        extra_acc = float3(cos(ang) * sgn, 0.16 * sin(ang * 1.7), sin(ang) * sgn) * (is_trail ? 0.55 : 1.45) * (1.0 - 0.55 * t);
    } else if (kind == 11u) {
        // Death whipping black shadow streaks: sinuous curving tendrils spiraling through the black smoke
        rise = 0.24 + 0.42 * sin(tm.z * 4.5 + seed * 29.0);
        drag = 0.85; tg = 1.65; wind_mul = 0.35;
        float sgn = (seed > 0.5) ? 1.0 : -1.0;
        float3 perp = float3(-vel.z, 0.0, vel.x) * sgn;
        float sp_h = max(length(vel.xz), 0.5);
        extra_acc = (perp / sp_h) * (4.8 + 5.2 * sin(tm.z * 7.5 + seed * 41.0)) + float3(0.0, 1.35 * cos(tm.z * 6.0 + seed * 19.0), 0.0);
    } else if (kind == 12u) {
        // Death haunting ghost wisps: weightless helical phantom spirits drifting around him and rising from his trail
        rise = 0.50 + 0.36 * sin(tm.z * 2.2 + seed * 23.0);
        drag = 1.10; tg = 1.20; wind_mul = 0.45;
        float ga = tm.z * (2.6 + seed * 1.8) + seed * 53.0;
        float gs = (seed > 0.5) ? 1.0 : -1.0;
        extra_acc = float3(cos(ga) * gs, 0.35 * sin(ga * 1.4), sin(ga) * gs) * 2.35;
    } else if (kind == 13u) {
        // Explosive directional blood mist: surges forward with the blood & gibs, then slows under aerosol drag and settles low
        bool linger = p.d.x > 0.5;
        rise = (linger ? (0.14 * (1.0 - t) - 0.30 * t) : (0.36 * (1.0 - t) - 0.46 * t)) * sc;
        drag = linger ? 1.15 : 1.55;
        tg = (linger ? 0.82 : 0.95) + 0.85 * t;
        wind_mul = linger ? 0.52 : 0.40;
        float ba = tm.z * (1.9 + seed * 1.4) + seed * 43.0;
        float bs = (seed > 0.5) ? 1.0 : -1.0;
        extra_acc = float3(cos(ba) * bs, -0.10, sin(ba) * bs) * (linger ? 0.45 : 0.85) * (1.0 - 0.55 * t);
    } else if (kind == 14u) {
        // Teleport living-fog vortex mist: helical swirling tendrils coiling around the hero then settling into the floor fog
        bool bloom = p.d.x >= 0.5;
        rise = (bloom ? (0.72 * (1.0 - t) - 0.42 * t) : (1.25 * (1.0 - 0.55 * t))) * sc;
        drag = bloom ? 1.38 : 1.05;
        tg = 0.72 + 0.65 * t;
        wind_mul = bloom ? 0.45 : 0.18;
        float3 perp = float3(-vel.z, 0.0, vel.x);
        float sp_h = max(length(vel.xz), 0.35);
        float swirl_k = bloom ? (4.8 * (1.0 - 0.62 * t)) : (7.8 * (1.0 - 0.25 * t));
        float ma = tm.z * (3.2 + seed * 2.0) + seed * 47.0;
        extra_acc = (perp / sp_h) * swirl_k + float3(cos(ma), 0.28 * sin(ma * 1.3), sin(ma)) * 1.15;
    } else if (kind == 15u) {
        // Teleport helical arcane energy ribbons: tight fast ascending corkscrew threads
        rise = (1.65 + 0.85 * (1.0 - t)) * sc;
        drag = 0.78;
        tg = 0.85;
        wind_mul = 0.12;
        float3 perp = float3(-vel.z, 0.0, vel.x);
        float sp_h = max(length(vel.xz), 0.40);
        extra_acc = (perp / sp_h) * (10.5 + 4.5 * sin(tm.z * 7.0 + seed * 31.0))
                  + float3(0.0, 0.95 * cos(tm.z * 8.0 + seed * 19.0), 0.0);
    }
    if (weather) {
        // A travelling front sweeps neighbouring particles together. Small-scale curl still
        // breaks up individual flakes. Cinders climb in furnace updrafts as cold ash falls.
        float wave = sin(dot(pos.xz, float2(0.22, 0.13)) - tm.z * 1.85 + pos.y * 0.14);
        wind_mul *= 0.90 + 0.70 * storm.y + 0.32 * wave;
        if (kind == 0u) {
            rise = 0.08 + 0.28 * wave; drag = 0.68; tg = 0.36; wind_mul *= 1.55;
        } else if (kind == 2u) {
            rise = 1.25 + wave; drag = 0.72; tg = 1.6; wind_mul *= 1.8;
        } else if (kind == 4u) {
            rise = 0.0; tg = 0.0; wind_mul = 0.0;       // the splash of a drop stays where it fell
        } else if (kind == 6u && p.d.x < 0.2) {
            extra_acc.y += wave * (0.70 + storm.y);
        }
    }
    vel += (float3(0, rise, 0) + simp.xyz * wind_mul + turb * tg + extra_acc) * dt;
    vel *= exp(-drag * dt);
    pos += vel * dt;
    if (kind == 2u && upv.w > -1e8 && pos.y < upv.w) { pos.y = upv.w; vel.y = abs(vel.y) * 0.48; vel.xz *= 0.68; }
    if ((kind == 10u || kind == 13u || kind == 14u) && upv.w > -1e8 && pos.y < upv.w + 0.22) { pos.y = upv.w + 0.22; vel.y = max(vel.y, 0.06); }
    if (kind == 6u && upv.w > -1e8 && pos.y < upv.w - 0.5) { p.a.w = life; }
    p.a.xyz = pos; p.a.w += dt;
    p.b.xyz = vel;
    pool_rw[slot] = p;
}

[numthreads(64, 1, 1)]
void CSClear(uint3 id : SV_DispatchThreadID) {
    if (id.x < cnt.x) pool_rw[id.x] = (Particle)0;
}

// ---------------------------------------------------------------- shared projection and fog
float4 fx_project(float3 v) {
    float sxz = v.x * vproj.x + vproj.z * v.z, syz = v.y * vproj.y + vproj.w * v.z;
    float4 p = float4(sxz * 2.0 / scr.x - v.z, syz * 2.0 / scr.y - v.z, scr.z, v.z);
    p.xy += tm.xy * p.w;
    return p;
}
float3 to_view(float3 w) { float4 p = float4(w, 1.0); return float3(dot(vrow0, p), dot(vrow1, p), dot(vrow2, p)); }
float3 dir_to_view(float3 w) { return float3(dot(vrow0.xyz, w), dot(vrow1.xyz, w), dot(vrow2.xyz, w)); }
float fog_amount(float z) {
    float zz = clamp(z, 1.0, 65535.0);
    float e = floor(log2(zz));
    float m = zz / exp2(e);
    float pos = (e + (2.0 - 2.0 / m)) * 4.0;
    int i = clamp((int)floor(pos), 0, 63);
    float f = saturate(pos - i);
    int j = min(i + 1, 63);
    float a = fogt[i >> 2][i & 3], b = fogt[j >> 2][j & 3];
    return saturate((a * (1.0 - f) + b * f) / 255.0);
}

#ifdef FX_MS
Texture2DMS<float> depth_tex : register(t2);
#else
Texture2D<float> depth_tex : register(t2);
#endif
Texture2D<float4> gbuf_tex : register(t3);
Texture2D<float4> mat_tex : register(t4);

// nearest scene depth of the pixel as view z; 1e30 on the sky
float scene_z_pixel(uint2 p) {
    float d = 0.0;
#ifdef FX_MS
    [unroll] for (uint s = 0; s < FX_SAMPLES; ++s) d = max(d, depth_tex.Load(int2(p), s));
#else
    d = depth_tex.Load(int3(p, 0));
#endif
    return d > 1e-9 ? scr.z / d : 1e30;
}
float scene_z_sample(uint2 p, uint s) {
#ifdef FX_MS
    float d = depth_tex.Load(int2(p), s);
#else
    float d = depth_tex.Load(int3(p, 0));
#endif
    return d > 1e-9 ? scr.z / d : 1e30;
}

// Screen-space occlusion of the key light for a puff of smoke: the ray from the puff towards the light is marched through
// the scene depth; a sample that lies just behind a visible surface is blocked (the usual contact-shadow test, bounded
// thickness so a distant foreground wall does not shade it). Returns the lit fraction. Smoke near walls, props and under
// ledges stops glowing as if the room had no geometry. The result is stable from frame to frame (no noise, six fixed taps).
float key_visibility(float3 vp, float rad) {
    const float3 to_light = -normalize(light.xyz + 1e-6);
    const float reach = rad * 3.0 + 0.4;
    float blocked = 0.0;
    [unroll] for (int k = 1; k <= 6; ++k) {
        const float s = float(k) / 6.0;
        const float3 q = vp + to_light * (reach * s * s);       // denser near the puff
        if (q.z < scr.z * 1.5) break;
        const float4 clip = fx_project(q);
        const float2 ndc = clip.xy / clip.w;
        const int2 pp = int2((ndc.x * 0.5 + 0.5) * tgt.x, (0.5 - ndc.y * 0.5) * tgt.y);
        if (any(pp < 0) || any(pp >= int2(tgt.xy))) break;
        const float zs = scene_z_pixel(uint2(pp));
        const float behind = q.z - zs;                          // > 0: the sample is hidden behind a surface
        blocked = max(blocked, smoothstep(0.03, 0.10 + rad * 0.25, behind) * (1.0 - smoothstep(rad * 1.5 + 0.8, rad * 2.5 + 2.0, behind)));
    }
    return 1.0 - 0.85 * blocked;
}

float3 lighting(float3 vpos, float3 n, float wrap, float key_lit) {
    // scene key light (same scale as the lit meshes), ambient from the lit offset, and the emitter / scene point lights
    float ndl = dot(n, -normalize(light.xyz + 1e-6));
    float key = saturate((ndl + wrap) / (1.0 + wrap)) * shadeg.x * light.w * (1.0 / 255.0) * amb.w * key_lit;
    float3 c = amb.rgb + key.xxx * float3(1.0, 0.96, 0.9);
    [loop] for (uint k = 0; k < 16u; ++k) {
        float4 pr = lights[k * 2], ci = lights[k * 2 + 1];
        if (pr.w <= 0.0) break;
        float3 d = pr.xyz - vpos;
        float dist = length(d);
        float att = saturate(1.0 - dist / pr.w);
        att *= att;
        float facing = 0.4 + 0.6 * saturate(dot(n, d / max(dist, 1e-3)) * 0.5 + 0.5);
        c += ci.rgb * ci.w * att * facing * 0.55;
    }
    return c;
}

// ---------------------------------------------------------------- particles
struct PVs {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 a : TEXCOORD1;   // life fraction, kind, seed, opacity (coverage-scaled)
    float4 b : TEXCOORD2;   // colour, heat
    float4 vp : TEXCOORD3;  // view centre xyz, world radius
    float4 c : TEXCOORD4;   // 2D motion direction xy, stretch, key-light visibility
    float3 world : TEXCOORD5; // interpolated billboard position for weather shelter
};
static const float2 quad_pos[6] = {float2(-1, -1), float2(-1, 1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(1, -1)};

PVs VSParticle(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    PVs o = (PVs)0;
    o.pos = float4(2.0, 2.0, 2.0, 1.0);          // outside the clip volume: dead particles cost nothing after the vertex stage
    Particle p = pool_ro[iid];
    float life = p.b.w;
    if (!(p.a.w < life) || p.c.w <= 0.0) return o;
    uint tag = (uint)(p.d.y + 0.5);
    uint kind = tag & 15u;
    bool weather = tag >= 16u;
    if (weather && (tag >> 4u) != (uint)storm.x) return o;
    float t = saturate(p.a.w / life);
    float3 v = to_view(p.a.xyz);
    float near_fade = saturate((v.z - scr.z * 2.5) / (scr.z * 5.0));
    if (v.z < scr.z * 2.5) return o;
    [branch] if (part.x > 0.5) {
        // round the clouds of explosions: behind or inside one is drawn before it, everything else after it
        bool behind = false;
        [unroll] for (uint k = 0; k < 4u; ++k) {
            const float4 c = cloud[k];
            const float2 off = v.xy * (c.z / v.z) - c.xy;
            const float reach = c.w + 2.0 * p.c.w;
            if (c.w > 0.0 && c.z > 0.0 && v.z > c.z - 0.35 * c.w && dot(off, off) < reach * reach) behind = true;
        }
        if (behind != (part.x < 1.5)) return o;
    }
    [branch] if (weather) {
        if (!wx_exposed(p.a.xyz)) return o;
    }
    float size = p.c.w;
    float stretch = 1.0;
    if (kind == 0u) size *= weather ? (0.85 + 0.62 * sqrt(t)) : p.d.x < -0.5 ? (0.80 + 2.9 * t) : (1.0 + 2.05 * sqrt(t));
    else if (kind == 1u) {
        if (p.d.x > 1.05) size *= (0.65 + 0.95 * smoothstep(0.0, 0.28, t)) * (1.0 - 0.42 * t * t);
        else              size *= (1.0 - 0.55 * t) * (0.85 + 0.32 * smoothstep(0.0, 0.14, t));
    }
    else if (kind == 2u) size *= (1.0 - 0.62 * t);
    else if (kind == 3u) size *= 0.55 + 0.9 * sin(3.14159 * saturate(t * 0.9 + 0.05));
    else if (kind == 4u) size *= weather ? 0.30 + 0.95 * sqrt(t) : 0.85 + 0.25 * sin(tm.z * 2.4 + p.d.z * 27.0);
    else if (kind == 8u) size *= 0.24 + 2.25 * pow(t, 0.58);
    else if (kind == 9u) size *= 0.55 + 1.55 * sqrt(t);
    else if (kind == 10u) size *= (p.d.x > 0.5) ? (0.78 + 1.95 * pow(t, 0.52)) : (0.65 + 1.55 * pow(t, 0.58));
    else if (kind == 11u) size *= (0.75 + 0.45 * sin(3.14159 * t)) * (1.0 - 0.28 * t);
    else if (kind == 12u) size *= 0.58 + 0.95 * sin(3.14159 * saturate(t * 0.92 + 0.04));
    else if (kind == 13u) size *= (p.d.x > 0.5) ? (0.62 + 1.95 * pow(t, 0.48)) : (0.46 + 1.80 * pow(t, 0.44));
    else if (kind == 14u) size *= (p.d.x >= 0.5) ? (0.72 + 1.85 * pow(t, 0.52)) : (0.58 + 1.45 * pow(t, 0.56));
    else if (kind == 15u) size *= (0.70 + 0.52 * sin(3.14159 * t)) * (1.0 - 0.25 * t);
    // bounded screen coverage: no particle fills more than misc.z of the target height (shockwaves & blast flashes get wider headroom)
    float px = size / v.z * abs(vproj.y) * (tgt.y / scr.y);
    float cap = misc.z * tgt.y * ((kind == 8u || kind == 9u) ? 2.6 : (kind == 10u || kind == 14u ? 1.35 : (kind == 13u ? 1.25 : (kind == 1u && p.d.x > 1.05 ? 1.45 : 1.0))));
    float cover = 1.0;
    if (weather) {
        cap = min(cap, tgt.y * (kind == 0u ? 0.12 : (kind == 6u && p.d.x > 0.5 ? 0.004 : 0.009)));
        near_fade *= smoothstep(2.0, 9.0, v.z);
    }
    if (px > cap) { cover = cap / px; size *= cover; cover = cover * cover; }
    if (weather && kind == 4u && px < 1.5) { size *= 1.5 / max(px, 0.05); cover = px * px / 2.25; }
    float2 corner = quad_pos[vid];
    float2 dir2 = float2(0, 1);
    float3 vv = dir_to_view(p.b.xyz);
    float width_scale = 1.0;
    if (weather && kind == 0u) {
        // Flat windrows of ground mist, powder or dust, foreshortened down the wind.
        float3 wind = dir_to_view(simp.xyz);
        dir2 = wind.xy / max(length(wind.xy), 1e-4);
        stretch = 1.1 + min(length(wind.xy) * 0.55, 1.4);
        width_scale = 0.45 + 0.18 * p.d.z;
    } else if (kind == 2u) {
        float sp = length(vv.xy);
        dir2 = sp > 1e-3 ? vv.xy / sp : float2(0, -1);
        stretch = 1.0 + min(sp * 0.72, 5.5);
        width_scale = 0.68;
    } else if (kind == 4u && !weather) {
        // a spark of magic is a fine thread along its path, never a round dot hanging in the air
        float sp = length(vv.xy);
        dir2 = normalize(vv.xy + dir_to_view(float3(0.0, 0.35, 0.0)).xy + float2(0.0, 1e-3));
        stretch = 1.7 + min(sp * 0.60, 3.2);
        width_scale = 0.24;
    } else if (kind == 6u) {
        if (weather) vv.xy -= v.xy * (vv.z / v.z);
        float sp = length(vv.xy);
        dir2 = sp > 1e-3 ? vv.xy / sp : float2(0, -1);
        if (p.d.x > 0.5) {
            // Compact, realistic motion-blurred raindrop (not long laser streaks)
            stretch = (2.05 + min(sp * 0.20, 2.75)) * (0.80 + 0.40 * p.d.z);
            width_scale = 0.26;
            if (weather) {
                // Retain subpixel drops at distance. Widen the quad, conserving its integrated opacity.
                stretch = 1.0 + min(sp * 0.29, 6.2) * (0.72 + 0.48 * p.d.z);
                width_scale = clamp(1.25 / max(px, 0.01), 0.33, 2.5);
                cover *= min(1.0, 0.40 / width_scale);
            }
        } else if (p.d.x > 0.2) {
            // Wind-whipped desert sand grit
            stretch = (1.35 + min(sp * 0.14, 1.85)) * (0.85 + 0.30 * p.d.z);
            width_scale = 0.42;
        } else {
            // Soft swirling snowflakes (subtle wind elongation only in strong gusts)
            stretch = 1.0 + min(sp * 0.08, 0.65);
            width_scale = 0.92;
            if (weather) {                       // falling snow is seen in motion: soft flecks along their path, not round dots that hang in the air
                stretch = 1.25 + min(sp * 0.24, 1.9);
                width_scale = clamp(1.1 / max(px, 0.01), 0.50, 1.2);
            }
        }
    } else if (kind == 11u) {
        float sp = length(vv.xy);
        dir2 = sp > 1e-3 ? vv.xy / sp : float2(0, 1);
        stretch = 2.2 + min(sp * 0.62, 5.2);
        width_scale = 0.50;
    } else if (kind == 12u) {
        float sp = length(vv.xy);
        dir2 = sp > 1e-3 ? vv.xy / sp : float2(0, 1);
        stretch = 1.55 + min(sp * 0.45, 3.4);
        width_scale = 0.52;
    } else if (kind == 13u) {
        float sp = length(vv.xy);
        dir2 = sp > 1e-3 ? vv.xy / sp : float2(0, 1);
        // Subtle velocity stretch during the initial explosive directional blowout, relaxing to round clouds as it slows
        stretch = 1.0 + min(sp * 0.14, 1.35) * (1.0 - smoothstep(0.05, 0.55, t));
        width_scale = 1.0 / sqrt(stretch);
    } else if (kind == 14u) {
        float sp = length(vv.xy);
        dir2 = sp > 1e-3 ? vv.xy / sp : float2(0, 1);
        // Gentle vortex swirl elongation that relaxes into billowy living-fog clouds as the mist settles
        stretch = 1.0 + min(sp * 0.18, 1.45) * (1.0 - smoothstep(0.10, 0.72, t));
        width_scale = 1.0 / sqrt(stretch);
    } else if (kind == 15u) {
        float sp = length(vv.xy);
        dir2 = sp > 1e-3 ? vv.xy / sp : float2(0, 1);
        stretch = 2.4 + min(sp * 0.68, 5.8);
        width_scale = 0.44;
    }
    // Test both ends of elongated drops and sparks so a visible centre cannot drag a streak
    // through a roof edge. Use the same projected direction and extent as the drawn quad.
    [branch] if (weather && (kind == 6u || kind == 2u)) {
        float3 trail = (vrow0.xyz * dir2.x + vrow1.xyz * dir2.y) * (size * stretch);
        if (!wx_exposed(p.a.xyz - trail) || !wx_exposed(p.a.xyz + trail)) return o;
    }
    float3 vp;
    const bool level_card = kind == 8u || (weather && kind == 4u);
    if (level_card) {
        // horizontal world-space shockwave ring sweeping across the dungeon floor; the splash of a rain drop
        float3 wpos = p.a.xyz + float3(corner.x * size, 0.0, corner.y * size);
        vp = to_view(wpos);
        if (vp.z < scr.z * 0.6) vp.z = scr.z * 0.6;
        o.world = wpos;
    } else {
        float2 off = corner * size;
        if ((weather && kind == 0u) || kind == 2u || kind == 4u || kind == 6u || kind == 11u || kind == 12u || kind == 13u || kind == 14u || kind == 15u) {
            float2 nrm = float2(-dir2.y, dir2.x);
            off = dir2 * corner.y * size * stretch + nrm * corner.x * size * width_scale;
        }
        vp = v + float3(off, -0.0);
        if (weather) o.world = p.a.xyz + vrow0.xyz * off.x + vrow1.xyz * off.y;
    }
    o.pos = fx_project(vp);
    o.uv = corner;
    o.a = float4(t, p.d.y, p.d.z, p.d.w * cover * near_fade);
    o.b = float4(p.c.xyz, p.d.x);
    o.vp = float4(level_card ? vp : v, size);
    o.c = float4(dir2, stretch, (kind == 0u || kind == 10u || kind == 13u || kind == 14u) ? key_visibility(v, size) : 1.0);   // w: lit fraction of the key light (smoke only)
    return o;
}

float3 fire_ramp(float x, float3 tint) {
    float3 hue = tint / max(max(tint.r, max(tint.g, tint.b)), 1e-3);
    float3 deep = hue * hue * float3(0.62, 0.26, 0.14);
    float3 mid = hue;
    float3 hot = lerp(hue, float3(1.0, 0.97, 0.86), 0.88);
    float3 c = lerp(float3(0, 0, 0), deep, saturate(x * 2.8));
    c = lerp(c, mid, saturate(x * 2.1 - 0.42));
    c = lerp(c, hot, saturate(x * 1.75 - 0.82));
    return c;
}

float4 particle_color(PVs i) {
    float2 q = i.uv;
    float r2 = dot(q, q);
    if (r2 >= 1.0) discard;
    float t = saturate(i.a.x), seed = i.a.z, op = i.a.w;
    uint tag = (uint)(i.a.y + 0.5);
    uint kind = tag & 15u;
    bool weather = tag >= 16u;
    float rad = i.vp.w;
    // Clip large banks of mist and dust at the roof footprint, including the reactive mask.
    [branch] if (weather) {
        if (!wx_exposed(i.world)) discard;
    }
    float zs = scene_z_pixel(uint2(i.pos.xy));
    float zfront = kind == 8u ? i.vp.z - 0.35 : (i.vp.z - sqrt(1.0 - r2) * rad * 0.9);
    float soft = kind == 8u ? saturate((zs - zfront) / 0.85) : saturate((zs - zfront) / (rad * 0.9 + 0.05));
    soft = soft * soft * (3.0 - 2.0 * soft);
    if (soft <= 0.002 || op <= 0.002) discard;
    float fog = fog_amount(max(zfront, 1.0));
    float3 col = 0;
    float alpha = 0;
    float2 w = rot2(q, seed * 6.2831 + t * (seed - 0.5) * 1.6);
    if (weather && kind == 0u) {
        // Folded wisps advect down the long axis. Keep their edges soft against the playfield.
        float2 uv = q * float2(2.4, 1.25) + seed * 33.0;
        uv.y -= t * 1.6;
        float fold = vnoise(uv);
        float mist = 0.62 * fold + 0.38 * vnoise(uv * 2.6 + fold * 2.0);
        float envelope = smoothstep(0.0, 0.28, t) * (1.0 - smoothstep(0.48, 1.0, t));
        alpha = smoothstep(0.16, 0.78, mist) * (1.0 - r2) * envelope * op * soft * (0.65 + 0.35 * storm.w);
        float3 L = lighting(i.vp.xyz, float3(0, 0, -1), 0.75, i.c.w);
        col = lerp(i.b.rgb * (0.38 + min(L, 1.0)) + storm.z * float3(0.3, 0.4, 0.55), fogc.rgb, fog) * alpha;
    } else if (kind == 0u) {
        // billowy puff: two warped noise octaves thresholded into lobes, a radial window keeps the quad edge invisible
        float r = sqrt(r2);
        float2 w2 = w * 1.5 + float2(seed * 19.0, t * 0.45);
        float n1 = fbm(w2);
        float n2 = fbm(w2 * 2.2 + n1 * 1.7 + 3.3);
        float n = lerp(n1, n2, 0.55);
        float dens = saturate(n1 * 0.50 + n2 * 0.70 - r * 0.95 + 0.30);
        float body = smoothstep(0.06, 0.62, dens) * (1.0 - smoothstep(0.62, 1.0, r));
        float life_fade = smoothstep(0.0, 0.08, t) * pow(1.0 - t, 1.25);
        if (i.b.w < -0.5) {       // a chimney's plume: torn lobes instead of a full disc, the more the older the puff
            float torn = fbm(w * 2.6 + float2(seed * 31.0, seed * 7.0 - t * 1.1) + (n1 - 0.5) * 1.6);
            float edge = lerp(0.24, 0.46, t) + 0.28 * r2;
            body = smoothstep(edge - 0.10, edge + 0.20, torn) * (1.0 - smoothstep(0.45, 0.98, r + (n - 0.5) * 0.55));
        }
        alpha = body * life_fade * op * soft;
        float3 nrm = normalize(float3(q.x + (n - 0.5) * 0.5, q.y + (fbm(w * 2.3 + 5.0) - 0.5) * 0.5, -sqrt(1.0 - r2)));
        // smoke is never a light source: cap its lighting so a nearby flame / lamp cannot blow a puff out to a white cloud
        float3 L = lighting(i.vp.xyz, nrm, 0.55, i.c.w);
        L = L * (1.1 / max(1.1, max(L.r, max(L.g, L.b))));
        float pyro = i.b.w;
        float3 soot_col = pyro > 0.02 ? float3(0.15, 0.14, 0.13) : i.b.rgb;
        float3 albedo = soot_col * (0.65 + 0.35 * (1.0 - body));
        col = albedo * L * alpha;
        // pyroclastic explosion smoke: molten internal fire glowing through cracks in the churning dark soot
        if (pyro > 0.02) {
            float cracks = smoothstep(0.32, 0.78, n2) * exp(-r2 * 1.65) * body;
            float glow_e = saturate(pyro * (0.55 + 0.85 * n1));
            col += fire_ramp(glow_e, i.b.rgb) * cracks * pyro * 1.55 * life_fade * op * soft * (1.0 - fog);
        }
        col = lerp(col, fogc.rgb * alpha, fog);
    } else if (kind == 1u) {
        // multi-octave domain-warped fire & superheated explosion fireballs
        float heat = i.b.w * pow(1.0 - t, 1.05);
        bool blast_ball = i.b.w > 1.05;
        float taper = blast_ball ? 1.0 : lerp(1.0, 0.38, saturate(q.y * 0.5 + 0.5));
        float2 fp = blast_ball ? (w * 1.9 + float2(seed * 11.0, -tm.z * 1.9 + seed * 5.0))
                               : float2(q.x * 2.4 + seed * 9.0, q.y * 1.75 - tm.z * 3.1 + seed * 3.0);
        float n1 = fbm(fp);
        float n2 = fbm(fp * 2.1 + float2(n1 * 1.35, -tm.z * 1.4));
        float n = lerp(n1, n2, 0.52);
        float dist_f = blast_ball ? sqrt(r2) : length(float2(q.x / taper, q.y * 0.84 + 0.12));
        float shape = saturate(1.0 - dist_f + (n - 0.46) * (blast_ball ? 1.05 : 0.98));
        float inten = pow(shape, blast_ball ? 1.25 : 1.45) * (0.34 + heat * (blast_ball ? 1.05 : 1.0));
        float life_fade = smoothstep(0.0, 0.06, t) * (1.0 - smoothstep(0.52, 1.0, t));
        inten *= life_fade * op * soft;
        float3 fc = fire_ramp(saturate(inten * (blast_ball ? 1.35 : 1.22)), i.b.rgb);
        // incandescent white-hot heart for explosion fireballs
        if (blast_ball) fc = lerp(fc, float3(1.0, 0.98, 0.90), saturate(exp(-r2 * 3.8) * heat * 0.65 * (1.0 - t)));
        col = fc * inten * (blast_ball ? 1.55 : 1.28) * (1.0 - fog);
        alpha = saturate(inten * (blast_ball ? 0.30 : 0.22));
    } else if (kind == 2u) {
        // razor-sharp incandescent spark / ember streaks
        float g = exp(-q.x * q.x * 8.5 - q.y * q.y * 3.2);
        float core = exp(-r2 * 14.0);
        float flick = 0.62 + 0.38 * sin(tm.z * 37.0 + seed * 61.0);
        float life_fade = (1.0 - smoothstep(0.50, 1.0, t));
        float3 hot = lerp(i.b.rgb, float3(1.0, 0.96, 0.82), saturate(0.45 + 0.50 * core));
        if (weather) {
            hot = lerp(i.b.rgb, float3(0.60, 0.052, 0.006), t * t) + float3(0.45, 0.28, 0.09) * core * (1.0 - t);
            flick = 0.78 + 0.22 * sin(tm.z * (6.0 + seed * 4.0) + seed * 31.0);
            life_fade *= smoothstep(0.0, 0.1, t);
        }
        col = hot * (g * 1.55 + core * 0.95) * flick * life_fade * op * soft * (1.0 - fog);
        alpha = 0;
    } else if (kind == 3u) {
        float n = fbm(w * 2.1 + seed * 13.0 + tm.z * 0.6);
        float orb = exp(-r2 * 3.2) * (0.55 + 0.9 * n);
        float life_fade = smoothstep(0.0, 0.12, t) * (1.0 - smoothstep(0.5, 1.0, t));
        float3 core = lerp(i.b.rgb, float3(1, 1, 1), exp(-r2 * 9.0) * 0.55);
        col = core * orb * 1.05 * life_fade * op * soft * (1.0 - fog);
        alpha = saturate(orb * 0.08 * life_fade * op);
    } else if (weather && kind == 4u) {
        // The splash of a rain drop: a small broken ring that opens on the ground and is gone in a fifth of a second, lit as the ground is.
        // Only where a surface lies at its height: on stairs, slopes and over a drop there is none.
        float r = sqrt(r2);
        float crown = 0.30 + 0.70 * smoothstep(0.35, 0.70, vnoise(normalize(q + 1e-4) * 2.6 + seed * 41.0));
        float ring = exp(-(r - 0.70) * (r - 0.70) * 46.0) * crown + exp(-r2 * 26.0) * (1.0 - smoothstep(0.0, 0.35, t));
        float contact = 1.0 - smoothstep(0.10, 0.35, abs(zs - i.vp.z));
        float mask = ring * contact * (1.0 - t) * (1.0 - t) * op;
        float3 L = min(lighting(i.vp.xyz, upv.xyz, 0.6, 1.0), 1.0);
        col = i.b.rgb * (0.06 + 0.60 * L) * mask * (1.0 - fog * 0.85);
        alpha = 0.35 * mask;
    } else if (kind == 4u) {
        // arcane mote of magic, teleports and turbo attacks
        float taper = saturate(1.0 - q.y * q.y);
        float bokeh = exp(-q.x * q.x * 4.5 / max(taper, 0.08)) * taper * taper * 0.85;
        float twinkle = 0.80 + 0.20 * sin(tm.z * (3.0 + seed * 4.5) + seed * 71.0);
        float life_fade = smoothstep(0.0, 0.12, t) * (1.0 - smoothstep(0.30, 0.80, t));
        float3 L = lighting(i.vp.xyz, float3(0, 0, -1), 1.0, 1.0);
        float lum = max(L.r, max(L.g, L.b));
        float3 glow = (i.b.w > 0.5)
            ? i.b.rgb * (0.62 + 0.55 * L)
            : i.b.rgb * (L * 1.55 + 0.045) * smoothstep(0.05, 0.62, lum + 0.12);
        col = glow * bokeh * twinkle * life_fade * op * soft * (1.0 - fog * 0.85);
        alpha = 0;
    } else if (kind == 5u) {
        // tumbling gothic ash flake / charred soot / autumn dead leaf (optional glowing cinder rim via heat)
        float spin = seed * 6.2831 + tm.z * (1.4 + seed * 2.2) * (seed > 0.5 ? 1.0 : -1.0);
        float2 fq = rot2(q, spin);
        float tilt = 0.30 + 0.70 * abs(cos(tm.z * (2.1 + seed * 2.5) + seed * 37.0));
        float2 sq = float2(fq.x * (weather ? 2.2 : 1.0) / max(tilt, 0.25), fq.y * 1.15);        // (falling ash: slivers, never round specks)
        float shape = 1.0 - dot(sq, sq) + (vnoise(fq * 3.5 + seed * 17.0) - 0.5) * 0.45;
        float body = smoothstep(0.08, 0.38, shape);
        float life_fade = smoothstep(0.0, 0.12, t) * (1.0 - smoothstep(0.78, 1.0, t));
        alpha = body * life_fade * op * soft;
        float3 L = lighting(i.vp.xyz, float3(0, 0, -1), 0.7, 1.0);
        if (weather) L *= 0.42 / max(max(L.r, max(L.g, L.b)), 0.42);                              // burnt paper: it darkens what lies behind more than it shines
        col = i.b.rgb * (0.14 + L * 0.95) * alpha;
        if (i.b.w > 0.1) {
            float rim = smoothstep(0.10, 0.42, shape) * (1.0 - smoothstep(0.35, 0.78, shape));
            float pulse = 0.50 + 0.50 * sin(tm.z * 9.0 + seed * 43.0);
            if (weather) pulse *= 1.0 - smoothstep(0.2, 0.85, t);
            col += float3(1.0, 0.36, 0.08) * i.b.w * rim * pulse * life_fade * op * soft * (1.0 - fog);
        }
        col = lerp(col, fogc.rgb * alpha, fog);
    } else if (kind == 6u) {
        // Slanted raindrop (heat > 0.5), desert sand grit (0.2 < heat <= 0.5), or blizzard snow (heat <= 0.2)
        float life_fade = smoothstep(0.0, 0.08, t) * (1.0 - smoothstep(0.76, 1.0, t));
        float3 L = lighting(i.vp.xyz, float3(0, 0, -1), 0.9, 1.0);
        if (weather) L = min(L, 1.35) + storm.z * float3(0.38, 0.49, 0.73);
        if (i.b.w > 0.5) {
            // Teardrop profile: fuller glistening leading head (+q.y) with fine tapering motion-blur tail (-q.y)
            float along = smoothstep(-1.0, 0.42, q.y) * (1.0 - smoothstep(0.52, 1.0, q.y));
            float w_taper = lerp(0.42, 1.05, smoothstep(-0.95, 0.48, q.y));
            float qx = q.x / max(w_taper, 0.20);
            float body = exp(-qx * qx * 11.5) * along;
            // Subtle specular water-bead glint near the droplet head catching torchlight & moonlight
            float head_d2 = q.x * q.x * 16.0 + (q.y - 0.44) * (q.y - 0.44) * 6.76;
            float glint = exp(-head_d2) * (0.55 + 0.45 * sin(tm.z * 11.0 + seed * 53.0));
            if (weather) body = exp(-qx * qx * 6.0) * along;
            float mask = saturate(body + glint * 0.42);
            float3 drop_col = i.b.rgb * (0.16 + L * 1.65) + float3(0.88, 0.93, 1.0) * glint * (0.08 + 0.42 * max(L.r, max(L.g, L.b)));
            col = drop_col * mask * life_fade * op * soft * (1.0 - fog * 0.68);
            alpha = saturate(mask * 0.20 * life_fade * op * soft);
        } else if (i.b.w > 0.2) {
            // Dry wind-driven desert sand grit
            float grit = exp(-q.x * q.x * 7.5 - q.y * q.y * 2.4) * (0.72 + 0.28 * vnoise(w * 4.5 + seed * 17.0));
            col = i.b.rgb * (0.24 + L * 1.10) * grit * life_fade * op * soft;
            alpha = saturate(grit * 0.28 * life_fade * op * soft);
            col = lerp(col, fogc.rgb * alpha, fog * 0.55);
        } else {
            // Soft gothic blizzard snowflake with delicate crystalline shimmer
            float shimmer = 0.78 + 0.22 * sin(tm.z * (4.5 + seed * 3.5) + seed * 67.0);
            float flake = (exp(-r2 * 4.8) * 0.78 + exp(-r2 * 14.0) * 0.35) * (0.76 + 0.24 * vnoise(w * 3.2 + seed * 11.0));
            if (weather) {
                flake = exp(-r2 * 3.6) * 0.66 * (0.76 + 0.24 * vnoise(w * 3.2 + seed * 11.0));      // (no bright core)
                // A few tumbling ice facets catch the light. Fade out fine detail on tiny flakes.
                float2 facet = rot2(w, t * (3.0 + 5.0 * seed));
                float edge = min(abs(facet.x), abs(abs(facet.x) * 0.5 - abs(facet.y) * 0.866));
                float radius_px = rad * abs(vproj.y) * tgt.y / (scr.y * i.vp.z);
                flake += 0.26 * exp(-edge * edge * 60.0 - r2 * 1.7) * smoothstep(2.5, 6.5, radius_px);
            }
            col = i.b.rgb * (0.26 + L * 1.25) * flake * shimmer * life_fade * op * soft;
            alpha = saturate(flake * 0.36 * life_fade * op * soft);
            col = lerp(col, fogc.rgb * alpha, fog * 0.62);
        }
    } else if (kind == 8u) {
        // ground-hugging expanding explosion shockwave ring
        float r = sqrt(r2);
        float ang = atan2(q.y, q.x);
        float wave = (vnoise(float2(ang * 3.5 + seed * 17.0, t * 4.0 + seed * 9.0)) - 0.5) * 0.09;
        float dr = (r + wave) - 0.76;
        float front = exp(-dr * dr / 0.011);
        float wake = exp(-max(0.76 - r, 0.0) * 5.2) * smoothstep(0.28, 0.76, r) * 0.55;
        float turb = 0.68 + 0.52 * fbm(w * 3.2 + seed * 13.0 - t * 2.0);
        float edge = 1.0 - smoothstep(0.86, 1.0, r);
        float life_fade = smoothstep(0.0, 0.08, t) * pow(1.0 - t, 1.45);
        float inten = (front * 1.35 + wake) * turb * edge * life_fade * op * soft;
        float3 rc = lerp(i.b.rgb, float3(1.0, 0.98, 0.88), saturate(front * 0.72 * (1.0 - t * 0.6)));
        col = rc * inten * (1.45 * max(i.b.w, 0.6)) * (1.0 - fog);
        alpha = 0;
    } else if (kind == 9u) {
        // explosive detonation core flash & starburst
        float r = sqrt(r2);
        float ang = atan2(q.y, q.x);
        float rays = 0.65 + 0.35 * pow(0.5 + 0.5 * cos(ang * 8.0 + seed * 19.0), 3.0);
        float core = exp(-r2 * 6.5) * 1.65 + exp(-r2 * 2.1) * 0.55 * rays;
        float edge = 1.0 - smoothstep(0.75, 1.0, r);
        float life_fade = smoothstep(0.0, 0.05, t) * pow(1.0 - t, 1.85);
        float3 fc = lerp(i.b.rgb, float3(1.0, 0.99, 0.92), saturate(exp(-r2 * 4.0) * 0.82));
        col = fc * core * edge * life_fade * op * soft * max(i.b.w, 0.8) * (1.0 - fog);
        alpha = 0;
    } else if (kind == 10u) {
        // Death deep pitch-black billowing smoke: dense obsidian core, curling tendrils, soft feathered meld, long linger
        float r = sqrt(r2);
        float spin_dir = (seed > 0.5) ? 1.0 : -1.0;
        float2 dw = rot2(q, seed * 6.2831 + t * spin_dir * (1.35 + seed * 0.95));
        float2 w2 = dw * 1.55 + float2(seed * 17.0, t * 0.52);
        float n1 = fbm(w2);
        float n2 = fbm(w2 * 2.25 + float2(n1 * 1.9 - t * 0.4, n1 * 1.6 + 2.7));
        float n = lerp(n1, n2, 0.58);
        float dens = saturate(n1 * 0.52 + n2 * 0.74 - r * 0.96 + 0.32);
        float body = smoothstep(0.06, 0.54, dens) * (1.0 - smoothstep(0.50, 1.0, r));
        float life_fade = smoothstep(0.0, 0.08, t) * pow(saturate(1.0 - smoothstep(0.24, 1.0, t)), 1.35);
        alpha = saturate(body * life_fade * op * soft);
        float3 nrm = normalize(float3(q.x + (n - 0.5) * 0.6, q.y + (fbm(dw * 2.4 + 4.0) - 0.5) * 0.6, -sqrt(max(1.0 - r2, 1e-4))));
        float3 L = lighting(i.vp.xyz, nrm, 0.45, i.c.w);
        float lmag = min(max(L.r, max(L.g, L.b)), 1.0);
        float3 core_dark = float3(0.008, 0.008, 0.014) * (0.42 + 0.58 * lmag);
        float rim_wisp = saturate((1.0 - body * 1.18) * 1.75) * smoothstep(0.30, 0.80, n2) * smoothstep(0.22, 0.78, r);
        float3 sheen = i.b.rgb * rim_wisp * (0.055 + 0.095 * lmag);
        col = (core_dark + sheen) * alpha;
        col = lerp(col, fogc.rgb * (0.24 * alpha), fog * 0.40);
    } else if (kind == 11u) {
        // Death fierce whipping jet-black shadow streaks: sinuous curling ink ribbons with a whisper of midnight spectral edge
        float wave = sin(q.y * 4.8 + tm.z * 8.5 + seed * 37.0) * 0.32 * (1.0 - q.y * q.y);
        float sx = q.x - wave;
        float along = smoothstep(-1.0, -0.32, q.y) * smoothstep(1.0, 0.22, q.y);
        float n = vnoise(float2(q.y * 4.2 - tm.z * 5.0 + seed * 19.0, sx * 3.5 + seed * 7.0));
        float spine = exp(-sx * sx * 9.0) * along * (0.74 + 0.42 * n);
        float edge = (exp(-sx * sx * 4.2) - exp(-sx * sx * 12.0)) * along * saturate(0.50 + 0.70 * n);
        float life_fade = smoothstep(0.0, 0.08, t) * pow(1.0 - t, 1.20);
        alpha = saturate(spine * 1.22 * life_fade * op * soft);
        float3 dark_ink = float3(0.005, 0.005, 0.011) * alpha;
        float shimmer = (0.55 + 0.45 * sin(tm.z * 14.0 + seed * 53.0)) * max(i.b.w, 0.35);
        float3 rim_glow = i.b.rgb * saturate(edge) * 0.18 * shimmer * life_fade * op * soft * (1.0 - fog * 0.7);
        col = dark_ink + rim_glow;
    } else if (kind == 12u) {
        // Death haunting ghost wisps: translucent eerie spectral spirits with tattered fading tails weaving through the black smoke
        float sway = sin(q.y * 3.8 - tm.z * 5.0 + seed * 29.0) * 0.24 * smoothstep(0.65, -0.9, q.y);
        float2 gq = float2(q.x - sway, q.y);
        float head_r = length(float2(gq.x * 1.75, (gq.y - 0.38) * 1.60));
        float head = exp(-head_r * head_r * 5.2);
        // subtle hollow phantom eye sockets inside the ghostly head wisp
        float eyes = exp(-((abs(gq.x) - 0.11) * (abs(gq.x) - 0.11) * 240.0 + (gq.y - 0.40) * (gq.y - 0.40) * 190.0));
        float width_t = lerp(0.14, 0.52, smoothstep(-0.95, 0.38, gq.y));
        float tail_x = gq.x / max(width_t, 0.10);
        float tail = exp(-tail_x * tail_x * 4.2) * smoothstep(-1.0, -0.08, gq.y) * smoothstep(0.86, 0.18, gq.y);
        float2 np = float2(gq.x * 2.6 + seed * 13.0, gq.y * 2.8 - tm.z * 2.6 + seed * 7.0);
        float n1 = fbm(np);
        float n2 = vnoise(np * 2.5 + n1 * 1.6);
        float spirit = saturate((head * (1.15 - 0.65 * eyes) + tail * (0.40 + 0.85 * n1)) * (0.58 + 0.62 * n2));
        float flicker = 0.65 + 0.35 * sin(tm.z * (5.2 + seed * 4.0) + seed * 67.0);
        float life_fade = smoothstep(0.0, 0.14, t) * pow(1.0 - smoothstep(0.32, 1.0, t), 1.45);
        float mask = spirit * flicker * life_fade * op * soft;
        float halo = saturate(tail * 0.48 + head * 0.40) * life_fade * op * soft;
        float core_w = saturate(pow(spirit, 1.75) * 1.25 + head * 0.55);
        float3 ghost_c = lerp(i.b.rgb * 0.68, float3(0.82, 0.91, 1.00), saturate(core_w * 0.55));
        col = ghost_c * mask * (0.56 * max(i.b.w, 0.5)) * (1.0 - fog * 0.65);
        alpha = saturate(halo * 0.24);
    } else if (kind == 13u) {
        // Deep red explosive arterial blood mist: billowing two-octave domain-warped aerosol cloud with
        // dark venous core, saturated crimson lobes, and subtle torch-backlit translucent mist edges (never blooms white!)
        float r = sqrt(r2);
        float spin_dir = (seed > 0.5) ? 1.0 : -1.0;
        float2 bw = rot2(q, seed * 6.2831 + t * spin_dir * (1.45 + seed * 0.90));
        float2 w2 = bw * 1.60 + float2(seed * 21.0, t * 0.48);
        float n1 = fbm(w2);
        float n2 = fbm(w2 * 2.25 + float2(n1 * 1.85 - t * 0.35, n1 * 1.55 + 3.1));
        float n = lerp(n1, n2, 0.56);
        float dens = saturate(n1 * 0.50 + n2 * 0.74 - r * 0.94 + 0.30);
        float body = smoothstep(0.06, 0.56, dens) * (1.0 - smoothstep(0.50, 1.0, r));
        float life_fade = smoothstep(0.0, 0.045, t) * pow(saturate(1.0 - smoothstep(0.20, 1.0, t)), 1.40);
        alpha = saturate(body * life_fade * op * soft);
        float3 nrm = normalize(float3(q.x + (n - 0.5) * 0.55, q.y + (fbm(bw * 2.3 + 4.5) - 0.5) * 0.55, -sqrt(max(1.0 - r2, 1e-4))));
        float3 L = lighting(i.vp.xyz, nrm, 0.52, i.c.w);
        // Scalar-clamped light magnitude keeps deep crimson rich and saturated even right next to bright torches
        float lmag = clamp(max(L.r, max(L.g, L.b)), 0.16, 1.12);
        float3 L_tint = lerp(lmag.xxx, L * (lmag / max(max(L.r, max(L.g, L.b)), 1e-3)), 0.30);
        float core_k = saturate(body * 1.15);
        float3 blood_albedo = i.b.rgb * lerp(0.92, 0.28, core_k * 0.78);
        float3 lit_blood = blood_albedo * (float3(0.18, 0.18, 0.18) + L_tint * 0.88);
        float rim_wisp = saturate((1.0 - body * 1.12) * 1.65) * smoothstep(0.26, 0.78, n2) * smoothstep(0.18, 0.76, r);
        float3 rim_scatter = i.b.rgb * rim_wisp * (0.20 + 0.42 * lmag);
        col = (lit_blood + rim_scatter) * alpha;
        col = lerp(col, fogc.rgb * (0.38 * alpha), fog * 0.45);
    } else if (kind == 14u) {
        // Teleport swirling living-fog vortex mist: dark gothic shadowed mist body with luminous eldritch backlit rim
        float r = sqrt(r2);
        float spin_dir = (seed > 0.5) ? 1.0 : -1.0;
        float2 tw = rot2(q, seed * 6.2831 + t * spin_dir * (2.6 + seed * 1.4));
        float2 w2 = tw * 1.65 + float2(seed * 19.0, t * 0.72);
        float n1 = fbm(w2);
        float n2 = fbm(w2 * 2.35 + float2(n1 * 2.0 - t * 0.55, n1 * 1.7 + 3.4));
        float n = lerp(n1, n2, 0.55);
        float dens = saturate(n1 * 0.48 + n2 * 0.76 - r * 0.98 + 0.28);
        float edge_fade = 1.0 - smoothstep(0.40, 0.92, r);
        float body = smoothstep(0.08, 0.58, dens) * edge_fade;
        float life_fade = smoothstep(0.0, 0.10, t) * pow(saturate(1.0 - smoothstep(0.28, 1.0, t)), 1.35);
        alpha = saturate(body * life_fade * op * soft);
        float3 nrm = normalize(float3(q.x + (n - 0.5) * 0.6, q.y + (fbm(tw * 2.5 + 4.2) - 0.5) * 0.6, -sqrt(max(1.0 - r2, 1e-4))));
        float3 L = lighting(i.vp.xyz, nrm, 0.50, i.c.w);
        float lmag = clamp(max(L.r, max(L.g, L.b)), 0.15, 1.15);
        // Deep chiaroscuro gothic mist core illuminated by dungeon light + internal arcane radiance on thin curling tendrils
        float3 mist_core = (i.b.rgb * 0.28 + float3(0.025, 0.03, 0.065)) * (0.38 + 0.72 * lmag);
        float rim_wisp = saturate((1.0 - body * 1.15) * 1.65) * smoothstep(0.30, 0.80, n2) * smoothstep(0.14, 0.68, r) * edge_fade * edge_fade;
        float vein = smoothstep(0.56, 0.86, n2) * edge_fade * 0.40;
        float3 arcane_rim = lerp(i.b.rgb, float3(0.68, 0.92, 1.00), 0.38) * (rim_wisp * 0.74 + vein * 0.36) * (0.62 + 0.45 * (1.0 - t));
        col = (mist_core * alpha) + arcane_rim * life_fade * op * soft * (1.0 - fog * 0.55);
        col = lerp(col, fogc.rgb * (0.45 * alpha), fog * 0.35);
    } else if (kind == 15u) {
        // Teleport helical arcane energy ribbon: sinuous glowing eldritch silk with bright silver-cyan core thread
        float wave = sin(q.y * 5.2 + tm.z * 9.5 + seed * 37.0) * 0.28 * (1.0 - q.y * q.y);
        float sx = q.x - wave;
        float along = smoothstep(-1.0, -0.25, q.y) * smoothstep(1.0, 0.20, q.y);
        float n = vnoise(float2(q.y * 4.8 - tm.z * 6.0 + seed * 19.0, sx * 3.5 + seed * 7.0));
        float core = exp(-sx * sx * 14.0) * along * (0.78 + 0.38 * n);
        float aura = exp(-sx * sx * 3.8) * along * (0.52 + 0.62 * n);
        float shimmer = 0.72 + 0.28 * sin(tm.z * 16.0 + seed * 53.0);
        float life_fade = smoothstep(0.0, 0.10, t) * pow(1.0 - t, 1.15);
        float mask = life_fade * op * soft * shimmer * (1.0 - fog * 0.65);
        float3 hot = lerp(i.b.rgb, float3(0.92, 0.97, 1.00), 0.75);
        col = (i.b.rgb * aura * 0.85 + hot * core * 1.45) * mask * max(i.b.w, 0.65);
        alpha = 0;
    }
    return float4(col, alpha);
}
float4 PSParticle(PVs i) : SV_Target0 { return particle_color(i); }
// reactive mask of a temporal upscaler: how much of the picture the effect replaces or adds to (R8, blend MAX)
float4 PSParticleMask(PVs i) : SV_Target0 {
    float4 c = particle_color(i);
    return float4(saturate(max(c.a * 1.5, max(c.r, max(c.g, c.b)))), 0, 0, 0);
}

// ---------------------------------------------------------------- decals
struct Decal {
    float4 c;      // view-space centre xyz, kind
    float4 ax;     // unit axis x (view space) xyz, half extent x
    float4 ay;     // unit axis y = projection axis xyz, half extent y
    float4 az;     // unit axis z xyz, half extent z
    float4 col;    // tint rgb, opacity
    float4 prm;    // seed, age (0..1), glow, wet
    float4 ext;    // fade-in, flip, distance from the box centre up to the ground point the decal was laid at,
                   // scorch: 0 = all of it, 1 = the soot, 2 = the embers, 3 = the soot as albedo; blood: how much soot it lies on
};
StructuredBuffer<Decal> decals : register(t1);

struct DVs {
    float4 pos : SV_Position;
    nointerpolation uint id : TEXCOORD0;
};
static const uint cube_idx[36] = {
    0, 2, 1, 1, 2, 3,  4, 5, 6, 5, 7, 6,  0, 1, 4, 1, 5, 4,  2, 6, 3, 3, 6, 7,  0, 4, 2, 2, 4, 6,  1, 3, 5, 3, 7, 5 };

DVs VSDecal(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    DVs o;
    Decal d = decals[iid];
    uint ci = cube_idx[vid];
    float3 s = float3((ci & 1u) ? 1.0 : -1.0, (ci & 4u) ? 1.0 : -1.0, (ci & 2u) ? 1.0 : -1.0);
    float3 v = d.c.xyz + d.ax.xyz * (s.x * d.ax.w) + d.ay.xyz * (s.y * d.ay.w) + d.az.xyz * (s.z * d.az.w);
    o.id = iid;
    if (v.z < scr.z * 0.5) { o.pos = fx_project(float3(v.xy, scr.z * 0.5)); }   // clamp behind-camera corners to the near plane
    else o.pos = fx_project(v);
    return o;
}

struct DPs { float4 glow : SV_Target0; float4 mult : SV_Target1; };

float2 voronoi(float2 p) {
    float2 ip = floor(p), fp = frac(p);
    float f1 = 8.0, f2 = 8.0;
    [unroll] for (int y = -1; y <= 1; ++y)
        [unroll] for (int x = -1; x <= 1; ++x) {
            float2 g = float2(x, y);
            float2 o = float2(h21(ip + g), h21(ip + g + 17.3));
            float d = length(g + o - fp);
            if (d < f1) { f2 = f1; f1 = d; } else if (d < f2) f2 = d;
        }
    return float2(f1, f2);
}
float sd_ellipse(float2 p, float2 c, float2 r) { return length((p - c) / r) - 1.0; }
float sd_ring(float r, float radius, float w) { return abs(r - radius) - w; }
float sd_seg(float2 p, float2 a, float2 b) {
    float2 pa = p - a, ba = b - a;
    return length(pa - ba * saturate(dot(pa, ba) / dot(ba, ba)));
}

// view-space position of the scene surface under target pixel p (depth read at the pixel, nearest sample with MSAA)
float3 decal_view_pos(int2 p) {
    float z = min(scene_z_pixel(uint2(max(p, int2(0, 0)))), 1.0e6);
    float2 ndc = float2((float(p.x) + 0.5) * tgt.z * 2.0 - 1.0, 1.0 - (float(p.y) + 0.5) * tgt.w * 2.0) - tm.xy;
    return float3(((ndc.x + 1.0) * scr.x * 0.5 - vproj.z) * z / vproj.x, ((ndc.y + 1.0) * scr.y * 0.5 - vproj.w) * z / vproj.y, z);
}

DPs PSDecal(DVs i
#ifdef FX_MS
            , uint smp : SV_SampleIndex
#endif
            ) {
    DPs o;
    o.glow = float4(0, 0, 0, 0);
    o.mult = float4(1, 1, 1, 1);
    Decal d = decals[i.id];
    uint2 px = uint2(i.pos.xy);
#ifdef FX_MS
    float zs = scene_z_sample(px, smp);
#else
    float zs = scene_z_pixel(px);
#endif
    const bool sky = zs > 1e29;
    zs = min(zs, 1.0e6);
    float2 ndc = float2(i.pos.x * tgt.z * 2.0 - 1.0, 1.0 - i.pos.y * tgt.w * 2.0) - tm.xy;
    float3 vpos = float3(((ndc.x + 1.0) * scr.x * 0.5 - vproj.z) * zs / vproj.x, ((ndc.y + 1.0) * scr.y * 0.5 - vproj.w) * zs / vproj.y, zs);
    float3 rel = vpos - d.c.xyz;
    float3 loc = float3(dot(rel, d.ax.xyz) / d.ax.w, dot(rel, d.ay.xyz) / d.ay.w, dot(rel, d.az.xyz) / d.az.w);
    // derivatives are taken before any discard: they need all four lanes of the quad
    float3 dpx = ddx(vpos), dpy = ddy(vpos);
    if (sky || any(abs(loc) > 1.0)) discard;
    // surface orientation: G-buffer normal when the ray-traced lighting provides it, else the depth derivatives
    float3 n;
    float rough = 0.9;
    // geometric normal from the depth derivatives: where the decal lies on the surface (floor / wall split, angle fade) must not
    // follow the normal-mapped G-buffer normal, whose floor relief cut swirling holes in decals (dark zebra patches under kills)
    float3 ng = cross(dpy, dpx);
    {
        const float lng = length(ng);
        ng = lng > 1e-12 ? ng / lng : float3(0, 0, -1);
        if (dot(ng, vpos) > 0.0) ng = -ng;
    }
    if (misc.x > 0.5) {
        float4 g = gbuf_tex.Load(int3(px, 0));
        float2 f = g.xy;
        n = float3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));
        float tt = saturate(-n.z);
        n.xy += lerp(float2(tt, tt), float2(-tt, -tt), step(0.0, n.xy));
        n = normalize(n);
        rough = mat_tex.Load(int3(px, 0)).g;
    } else {
        n = ng;
    }
    float facing = dot(ng, d.ay.xyz);                       // ay points up out of the surface (opposite to the projection)
    float angle_fade = smoothstep(0.30, 0.62, facing);
    // Walls and step risers: the projection turns to the surface normal. The pattern is laid on the plane of the surface
    // (tangent x along the wall, y up the wall, origin above the decal's ground point) and fades with the distance of that
    // plane from the ground point, as a sphere of the decal radius cut by the wall would. Floor pixels (facing above
    // 0.62, where the old projection was fully opaque) keep the straight-down projection and their exact old values. Footprints and runes are floor marks.
    const float kind_id = d.c.w;
    float2 uv = float2(loc.x, loc.z);
    float wall_gain = 0.0;
    if (facing < 0.62 && facing > -0.25 && (kind_id < 3.5 || kind_id > 5.5)) {
        const float3 up = d.ay.xyz;
        float3 t2 = up - ng * facing;
        const float lt2 = length(t2);
        const float view_facing = dot(ng, normalize(-vpos));        // grazing normals are silhouettes or noise: no wall decal
        if (lt2 > 0.25 && view_facing > 0.12) {
            t2 /= lt2;
            const float3 t1 = cross(t2, ng);
            const float3 relg = vpos - (d.c.xyz + up * d.ext.z);
            const float2 uvw = float2(dot(relg, t1) / d.ax.w, dot(relg, t2) / d.az.w);
            const float plane = 1.0 - smoothstep(0.35, 0.90, abs(dot(relg, ng)) / d.ax.w);
            const float floor_w = smoothstep(0.42, 0.62, facing);
            // planarity: two neighbours two pixels away must lie on the plane of the normal. Curved actors, silhouettes and
            // depth steps fail this and keep no wall decal (the floor projection never needed it).
            const float3 e1 = decal_view_pos(int2(px) + int2(2, 0)) - vpos, e2 = decal_view_pos(int2(px) + int2(0, 2)) - vpos;
            const float dev = 0.5 * (abs(dot(e1, ng)) / max(length(e1), 1e-4) + abs(dot(e2, ng)) / max(length(e2), 1e-4));
            const float planar = 1.0 - smoothstep(0.08, 0.30, dev);
            // the same test 0.75 world units away (2026-12-05): a facet of a low-poly character spans many pixels at 4K and passed
            // the 2-pixel test, so pools and scorch marks climbed up the legs and bodies of heroes and enemies standing on them.
            // A real wall or riser is still flat there; a body curves away or ends against the background.
            const int k = int(clamp(0.75 * vproj.x / max(zs, 1e-3) * tgt.x / scr.x, 3.0, 96.0));
            const float3 e3 = decal_view_pos(int2(px) + int2(k, 0)) - vpos, e4 = decal_view_pos(int2(px) + int2(0, k)) - vpos;
            const float dev_w = 0.5 * (abs(dot(e3, ng)) / max(length(e3), 1e-4) + abs(dot(e4, ng)) / max(length(e4), 1e-4));
            const float planar_w = 1.0 - smoothstep(0.10, 0.30, dev_w);
            wall_gain = (1.0 - floor_w) * plane * planar * planar_w * smoothstep(-0.25, 0.05, facing) * smoothstep(0.12, 0.30, view_facing);
            uv = lerp(uvw, uv, floor_w);
        }
    }
    // floor projection only near the ground point (2026-12-05): the decal box is tall, so the up-facing tops of a character
    // standing in it (head, shoulders, arms under the high gameplay camera) took the pattern; the floor below a body never
    // sits a body height above the point the decal was laid on.
    const float lift = dot(vpos - (d.c.xyz + d.ay.xyz * d.ext.z), d.ay.xyz);
    const float lift_max = 0.30 + 0.12 * d.ax.w;
    angle_fade *= 1.0 - smoothstep(lift_max, lift_max + 0.40, lift);
    const float surface_fade = max(angle_fade, wall_gain);
    if (surface_fade <= 0.0) discard;
    // decal-plane coordinates and a vertical fade at the box ends
    float vert = lerp(1.0 - smoothstep(0.55, 1.0, abs(loc.y)), 1.0, saturate(wall_gain));
    float kind = d.c.w;
    float seed = d.prm.x, age = d.prm.y, glow_k = d.prm.z, wet = d.prm.w;
    float L = length(uv);
    float cov = 0.0, rim = 0.0;
    float3 glowc = float3(0, 0, 0);
    float3 tint = d.col.rgb;
    float spec_k = 0.0;
    float3 veil = float3(0, 0, 0);                          // what lies on the ground and has a colour of its own, lit
    if (kind < 0.5) {                                       // scorch: soot thrown out in soft broken rays, pale ash where it burnt longest
        const float s1 = seed * 31.0, s2 = seed * 17.0 + 3.0, sec = age * 8.0;
        // nothing about it is round
        const float2 sp = uv + 0.20 * (float2(fbm(uv * 1.9 + s1), fbm(uv * 1.9 + s2 + 5.0)) - 0.5);
        const float sl = length(sp);
        const float2 dir = sp / max(sl, 1e-4);
        const float grain = fbm(uv * 6.5 + s2), fine = vnoise(uv * 31.0 + s1);
        // soot flies farther in some directions; the rays run outwards, wander a little and break off
        const float tongue = vnoise(dir * (2.0 + 1.2 * frac(seed * 5.7)) + s1);
        const float streak = 0.6 * vnoise(dir * (7.0 + 4.0 * frac(seed * 9.1)) + float2(s2 + 0.35 * sl, s2)) + 0.4 * vnoise(dir * 21.0 + float2(s1, s1 + 0.5 * sl));
        const float rel = sl / (0.50 + 0.62 * tongue);
        const float body = 1.0 - smoothstep(0.05, 1.0, rel);
        cov = body * lerp(1.0, smoothstep(0.26, 0.64, streak + 0.25 * (grain - 0.5)), smoothstep(0.22, 0.70, rel)) * (0.85 + 0.65 * grain);
        // fine soot that settled all round, broken up by the grain of the floor
        cov = max(cov, 0.46 * (1.0 - smoothstep(0.10, 0.95, sl / (0.62 + 0.4 * tongue))) * smoothstep(0.30, 0.70, grain + 0.35 * (fine - 0.5)));
        const float ash = smoothstep(0.46, 0.72, fbm(uv * 4.2 + s1 + 9.0) + 0.10 * (fine - 0.5)) * smoothstep(0.02, 0.16, sl) * (1.0 - smoothstep(0.24, 0.50, sl));
        cov *= 1.0 - 0.62 * ash;
        // spots of soot farther out
        const float2 sc = uv * 15.0 + seed * 9.0, si = floor(sc);
        const float sh = h21(si + 3.0);
        const float2 so = sc - si - 0.5 - (float2(h21(si + 7.0), h21(si + 19.0)) - 0.5) * 0.6;
        cov = max(cov, 0.55 * (1.0 - smoothstep(0.05, 0.10 + 0.16 * frac(sh * 7.0), length(so))) * step(0.80, sh) * smoothstep(0.25, 0.45, sl) * (1.0 - smoothstep(0.55, 0.95, sl)));
        cov = saturate(cov);
        veil = float3(0.50, 0.46, 0.42) * (0.22 * ash * (0.7 + 0.6 * fine) + 0.035 * body);
        // embers: specks of coal that go out within the first second
        const float2 ec = uv * 13.0 + seed * 5.0, ei = floor(ec);
        const float eh = h21(ei), es = h21(ei + 41.0);
        const float2 eo = ec - ei - 0.5 - (float2(h21(ei + 7.0), h21(ei + 19.0)) - 0.5) * 0.6;
        const float heat = saturate(1.0 - sec / (0.40 + 0.65 * es * es));
        const float speck = (1.0 - smoothstep(0.03, 0.10 + 0.10 * es, length(eo))) * step(0.80 + 0.17 * smoothstep(0.15, 0.75, L), eh);
        glowc = lerp(float3(0.60, 0.05, 0.005), float3(1.0, 0.42, 0.07), heat) * speck * heat * glow_k * (0.75 + 0.25 * sin(tm.z * (5.0 + 6.0 * es) + eh * 40.0));
    } else if (kind < 1.5) {                                // blood: pooled centre with satellite droplets
        float n1 = fbm(uv * 3.1 + seed * 23.0);
        float pool = 1.0 - smoothstep(0.30, 0.62, L * (0.9 + 0.7 * (n1 - 0.5)));
        float2 vc = voronoi(uv * 5.5 + seed * 7.0);
        float drop = (1.0 - smoothstep(0.06, 0.20, vc.x)) * step(0.38, h21(floor(uv * 5.5 + seed * 7.0)) + (1.0 - smoothstep(0.35, 1.0, L)) * 0.6);
        float streak = (1.0 - smoothstep(0.0, 0.35, abs(uv.x - (n1 - 0.5) * 0.9))) * smoothstep(0.1, 0.5, uv.y) * (1.0 - smoothstep(0.55, 1.0, L)) * 0.7;
        cov = saturate(max(pool, drop * (1.0 - smoothstep(0.55, 1.0, L))) + streak * 0.0);
        spec_k = 1.0;
        veil = tint * (0.25 * cov * d.ext.w);               // on soot a stain alone would be black: there it shows its own colour
    } else if (kind < 2.5) {                                // acid / ichor crater: etched Voronoi pits + bubbling emerald meniscus
        float n1 = fbm(uv * 3.4 + seed * 17.0);
        float body = 1.0 - smoothstep(0.35, 0.95, L * (0.85 + 0.7 * (n1 - 0.5)));
        float2 vc = voronoi(uv * 5.8 + seed * 7.3);
        float pit = 1.0 - smoothstep(0.0, 0.14, vc.y - vc.x);
        float bubble = (1.0 - smoothstep(0.04, 0.14, abs(vc.x - 0.18 - 0.12 * sin(tm.z * 4.5 + h21(floor(uv * 5.8)) * 25.0)))) * body;
        float pits = vnoise(uv * 12.0 + seed * 3.0);
        cov = saturate(body * (0.68 + 0.45 * pits) + pit * body * 0.35);
        float acid_cool = saturate(1.0 - age * 0.75);
        glowc = tint * (0.28 * body + 0.65 * pit * body + 0.85 * bubble) * glow_k * acid_cool * (0.65 + 0.35 * sin(tm.z * 3.5 + seed * 20.0));
        spec_k = 0.95;
    } else if (kind < 3.5) {                                // cracks radiating from an impact
        float2 vc = voronoi(uv * 3.4 + seed * 13.0);
        float edge = vc.y - vc.x;
        float crk = 1.0 - smoothstep(0.0, 0.075, edge);
        float mask = 1.0 - smoothstep(0.30, 1.0, L * (1.0 + 0.6 * (vnoise(uv * 2.6 + seed) - 0.5)));
        float spall = 1.0 - smoothstep(0.0, 0.30, L);
        cov = saturate(max(crk * mask, spall * 0.55));
        rim = crk * mask;
    } else if (kind < 4.5) {                                // footprint
        float2 p = float2(uv.x * d.ext.y, uv.y);
        float sole = sd_ellipse(p, float2(0.0, 0.30), float2(0.40, 0.62 - (p.y < 0.0 ? 0.1 : 0.0)));
        float heel = sd_ellipse(p, float2(0.0, -0.56), float2(0.30, 0.30));
        float s = min(sole, heel);
        float toe = sd_ellipse(p, float2(0.22, 0.86), float2(0.14, 0.14));
        s = min(s, toe);
        cov = 1.0 - smoothstep(-0.08, 0.10, s);
        cov *= 0.75 + 0.25 * vnoise(uv * 14.0 + seed);
        spec_k = 1.0;
    } else if (kind < 5.5) {                                // rune glyph: glowing magic circle
        float2 p = rot2(uv, tm.z * 0.35 * (seed > 0.5 ? 1.0 : -1.0) + seed * 6.0);
        float r = length(p);
        float ring0 = sd_ring(r, 0.90, 0.030), ring1 = sd_ring(r, 0.62, 0.022);
        float ang = atan2(p.y, p.x);
        float tick = (abs(frac(ang * 8.0 / 6.2831 + 0.5) - 0.5) < 0.05 && r > 0.66 && r < 0.86) ? 1.0 : 0.0;
        float star = 8.0;
        [unroll] for (int k = 0; k < 6; ++k) {
            float a0 = k * 1.0472, a1 = (k + 2) * 1.0472;
            star = min(star, sd_seg(p, float2(cos(a0), sin(a0)) * 0.62, float2(cos(a1), sin(a1)) * 0.62));
        }
        float lines = min(min(ring0, ring1), star - 0.016);
        float glowv = exp(-max(lines, 0.0) * 22.0) + tick * 0.7;
        float pulse = 0.65 + 0.35 * sin(tm.z * 4.0 + seed * 12.0);
        float fade = 1.0 - smoothstep(0.92, 1.05, L);
        glowc = tint * glowv * pulse * glow_k * fade;
        cov = 0.0;
    } else if (kind < 6.5) {                                // frost: rime that grew outwards in feathers and melts away. It lies on the floor and is lit like it, it does not glow
        const float s1 = seed * 23.0;
        const float2 fp = uv + 0.16 * (float2(vnoise(uv * 3.3 + s1), vnoise(uv * 3.3 + s1 + 7.0)) - 0.5);
        const float fl = length(fp);
        // ribs that run outwards, side branches at an angle to them, as on a window
        const float a = atan2(fp.y, fp.x) * (13.0 / 6.2831853) + 13.0, ai = floor(a), side = a - ai - 0.5;
        const float ah = h21(float2(fmod(ai, 13.0), floor(seed * 97.0)));
        const float across = abs(side) * fl * (6.2831853 / 13.0);
        const float grain = vnoise(uv * 34.0 + s1), patchy = fbm(uv * 5.0 + s1);
        const float twig = 1.0 - smoothstep(0.20, 0.70, abs(frac((fl - 0.8 * across) * (13.0 + 7.0 * ah) + ah * 5.0) - 0.5) * 2.0 + 0.7 * (grain - 0.5));
        const float rib = 1.0 - smoothstep(0.006, 0.028, across + 0.010 * (grain - 0.5));
        const float rime = max(max(rib, 0.72 * twig), smoothstep(0.42, 0.66, patchy + 0.25 * (grain - 0.5)) * 0.62);
        const float body = 1.0 - smoothstep(0.45, 1.0, fl / (0.46 + 0.50 * ah + 0.20 * (patchy - 0.5)));
        // it thins from the edge inwards while it melts
        const float melt = saturate(1.0 - age * 0.85);
        cov = saturate(rime * smoothstep(0.0, 0.35, body * (0.35 + 0.65 * melt) - 0.65 * (1.0 - melt) * patchy)) * 0.62;
        // (rime is white: it brightens a dark floor and hardly shows on ice, it darkens neither)
        veil = float3(0.37, 0.42, 0.48) * cov;
        tint = float3(0.93, 0.95, 0.97);
        // a few crystals catch the light
        const float2 gc = uv * 30.0 + seed * 7.0, gi = floor(gc);
        const float gh = h21(gi), gt = h21(gi + 31.0) * 6.2831853;
        const float3 fn = normalize(n + float3(cos(gt), sin(gt), 0.0) * 0.45);
        const float star = 1.0 - smoothstep(0.05, 0.24, length(gc - gi - 0.5));
        glowc = float3(0.80, 0.92, 1.0) * (0.45 * pow(saturate(dot(fn, normalize(-normalize(light.xyz + 1e-6) + normalize(-vpos)))), 40.0) * star * step(0.62, gh) * cov);
    } else {                                                // wet patch
        float n1 = fbm(uv * 2.8 + seed * 5.0);
        cov = (1.0 - smoothstep(0.30, 0.92, L * (0.85 + 0.6 * (n1 - 0.5)))) * 0.9;
        spec_k = 1.0;
    }
    if (kind < 3.5 || kind > 5.5 && kind < 7.5) {
        // keep every pattern inside its box: no visible rectangle where the volume ends
        float edge = 1.0 - smoothstep(0.78, 0.99, L);
        cov *= edge; glowc *= edge; veil *= edge;
    } else if (kind < 4.5) {
        float edge = 1.0 - smoothstep(0.80, 0.99, max(abs(uv.x), abs(uv.y)));
        cov *= edge;
    }
    float fade_in = saturate(d.ext.x);
    float alpha = d.col.a * surface_fade * vert * fade_in;
    if (kind < 0.5) {
        if (abs(d.ext.w - 2.0) < 0.5) { cov = 0.0; veil = float3(0, 0, 0); }    // the soot is down already, under the blood
        else if (d.ext.w > 0.5) glowc = float3(0, 0, 0);                        // the embers come after the light of the scene
    }
    float c = saturate(cov) * alpha;
    float3 m = lerp(float3(1, 1, 1), tint, c);
    // wet look: a tight highlight from the key light, stronger on smoother surfaces
    float3 v = normalize(-vpos);
    float3 lv = -normalize(light.xyz + 1e-6);
    float3 hv = normalize(lv + v);
    float spec = pow(saturate(dot(n, hv)), lerp(70.0, 160.0, 1.0 - rough)) * spec_k * wet * c * shadeg.x * light.w * (1.0 / 255.0);
    // a level wet patch must not mirror the light over all of itself: that is a white disc on the floor
    float3 glow = glowc * alpha + min(spec, 0.10);
    [branch] if (veil.x > 0.001) glow += veil * alpha * (d.ext.w > 2.5 ? float3(1, 1, 1) : min(lighting(vpos, ng, 0.35, 1.0), 1.2));
    o.glow = float4(glow, 0);
    o.mult = float4(m, 1);
    return o;
}
)HLSL";

} // namespace gdl::scene_render
