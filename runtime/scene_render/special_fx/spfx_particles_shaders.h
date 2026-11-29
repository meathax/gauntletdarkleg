#pragma once
// HLSL of the special_fx L3 particles (owned by fxlayers_a). Entry points: CSSpawnSim (emission + motion, one pass over
// the pool), CSClear, VSPart / PSPart (one instanced draw for every kind: premultiplied "over", additive kinds carry no
// alpha), PSPartMask (R8 reactive mask, blend MAX). Macro SP_SAMPLES = MSAA sample count of the scene depth.
//
// Atlas encoding (assets/fx/atlas.json): premultiplied, rgb = lum * a (greyscale unless intrinsic), a = coverage;
// colour = ramp(lum): black -> rim_dark -> rim -> core -> white, out = colour * a.

namespace gdl::spfx {

inline const char* const kSpfxParticleShader = R"HLSL(
#ifndef SP_SAMPLES
#define SP_SAMPLES 1
#endif
cbuffer PartCB : register(b0) {
    float4 vrow0, vrow1, vrow2;   // world -> view rows
    float4 vproj;                 // xscale, yscale, xcenter, ycenter
    float4 scr;                   // game width, game height, near, -
    float4 tgt;                   // target width, height, 1 / width, 1 / height
    float4 tm;                    // jitter ndc xy, effect time, dt
    float4 misc;                  // unit (world units per u), quality, largest particle (fraction of target height), light count
    float4 upv;                   // world up in view space, ambient
    uint4 cnt;                    // pool size, group count, new particles, ring head
    float4 lights[32];            // 16 x { view position, range }, { rgb * intensity, - }
};
cbuffer Frame : register(b1) {
    float4 fogc;
    float4 viewp;
    float4 viewp_prev;
    float4 screen;
    float4 rt;
    float4 light;                 // key light vector xyz (view space), intensity
    float4 shadeg;                // lit scale, lit offset, pre-lit scale, pre-lit offset
    float4 fogt[16];
};
struct Kind {
    float4 mot;     // gravity (u/s^2, + down), drag (1/s), rise (u/s^2, + up), flutter (u/s)
    float4 shp;     // size at birth, size at death (x size), stretch along the velocity, spin (rad/s)
    uint4 m;        // first atlas rect, rect count, flags, tint (0 core, 1 rim, 2 smoke)
    float4 env;     // fade-in (life fraction), fade-out start (life fraction), brightness, lit emissive share
};
cbuffer KindCB : register(b2) {
    Kind kinds[32];
    float4 rects[96];
};
#define KF_ADD 1u
#define KF_LIT 4u
#define KF_TOON 8u
#define KF_VEL 16u
#define KF_AXIS 32u
#define KF_FLIP 64u
#define KF_BOTTOM 128u
#define KF_INTRINSIC 256u
#define KF_RING 512u
#define KF_FLICKER 1024u
#define KF_RAINBOW 2048u
#define KF_POP 4096u

struct Particle {
    float4 a;   // world pos xyz, age
    float4 b;   // world vel xyz, life
    uint4 c;    // core rgb8, rim rgb8, accent rgb8, kind | variant << 8 | (opacity 0..255) << 16
    float4 d;   // size (world radius), seed, axis angle / spin phase, brightness
};
struct Group {
    float4 pos_radius;    // world centre, jitter radius
    float4 vel_speed;     // inherited velocity, outward speed
    uint4 col;            // core, rim, accent, kind | opacity << 16
    float4 slv;           // size, life, brightness, spread (random speed)
    uint4 idx;            // first (within the frame's new particles), count, sample first, sample count
    float4 dir;           // preferred direction xyz (0 = outward from the centre), seed
    float4 ext;           // floor height (spawn never below it), disc radius, disc inner fraction, mode (1 disc, 2 flat motion)
};
RWStructuredBuffer<Particle> pool_rw : register(u0);
StructuredBuffer<Group> groups : register(t1);
StructuredBuffer<float4> samples : register(t2);
StructuredBuffer<Particle> pool_ro : register(t0);
Texture2D<float4> atlas : register(t3);
#if SP_SAMPLES > 1
Texture2DMS<float> depth_tex : register(t4);
#else
Texture2D<float> depth_tex : register(t4);
#endif
SamplerState lin : register(s0);

uint pcg(uint v) { uint s = v * 747796405u + 2891336453u; uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u; return (w >> 22u) ^ w; }
float rnd(inout uint s) { s = pcg(s); return float(s >> 8) * (1.0 / 16777216.0); }
float3 unpack_rgb(uint v) { return float3(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u) * (1.0 / 255.0); }

// ---------------------------------------------------------------- emission and motion
Particle spawn(Group g, uint k, uint slot) {
    uint s = asuint(g.dir.w) * 2654435761u + k * 40503u + slot * 97u + 12345u;
    Particle p;
    float3 centre = g.pos_radius.xyz;
    float3 at = centre;
    uint mode = (uint)(g.ext.w + 0.5);
    if (mode & 1u) {
        // large flat flip-books (blast rings): across the art's footprint, a horizontal disc / annulus around the centre
        float an = rnd(s) * 6.2831853, q = g.ext.z * g.ext.z;
        float rr = g.ext.y * sqrt(q + (1.0 - q) * rnd(s));
        at = centre + float3(cos(an) * rr, 0.0, sin(an) * rr);
    } else if (g.idx.w > 0u) at = samples[g.idx.z + min(uint(rnd(s) * g.idx.w), g.idx.w - 1u)].xyz;
    float3 r3 = normalize(float3(rnd(s), rnd(s), rnd(s)) * 2.0 - 1.0 + 1e-4);
    at += r3 * g.pos_radius.w * sqrt(rnd(s));
    at.y = max(at.y, g.ext.x);                  // never under the owner's floor (soft depth would hide it)
    float3 out_dir = at - centre;
    float ol = length(out_dir);
    out_dir = ol > 1e-3 ? out_dir / ol : r3;
    float3 dir = dot(g.dir.xyz, g.dir.xyz) > 1e-6 ? normalize(g.dir.xyz + r3 * 0.45) : normalize(out_dir + r3 * 0.6);
    if (mode & 2u) dir = normalize(float3(dir.x, dir.y * 0.08, dir.z) + 1e-4);   // ground fog: spreads along the floor
    p.a = float4(at, 0.0);
    float sp = g.vel_speed.w * (0.55 + 0.9 * rnd(s));
    p.b.xyz = g.vel_speed.xyz + dir * sp + (float3(rnd(s), rnd(s), rnd(s)) * 2.0 - 1.0) * g.slv.w;
    p.b.w = max(0.04, g.slv.y * (0.7 + 0.6 * rnd(s)));
    uint kind = g.col.w & 255u;
    uint nvar = max(kinds[kind].m.y, 1u);
    uint var = min(uint(rnd(s) * nvar), nvar - 1u);
    p.c = uint4(g.col.x, g.col.y, g.col.z, kind | (var << 8) | (g.col.w & 0xFFFF0000u));
    p.d = float4(g.slv.x * (0.7 + 0.6 * rnd(s)), rnd(s), rnd(s) * 6.2831853, g.slv.z);
    return p;
}

[numthreads(64, 1, 1)]
void CSSpawnSim(uint3 id : SV_DispatchThreadID) {
    uint slot = id.x;
    uint n = cnt.x;
    if (slot >= n) return;
    uint rel = (slot + n - cnt.w) % n;
    if (rel < cnt.z) {
        uint lo = 0, hi = cnt.y;
        while (hi - lo > 1) { uint mid = (lo + hi) >> 1; if (groups[mid].idx.x <= rel) lo = mid; else hi = mid; }
        Group g = groups[lo];
        pool_rw[slot] = spawn(g, rel - g.idx.x, slot);
        return;
    }
    Particle p = pool_rw[slot];
    if (!(p.a.w < p.b.w)) return;
    float dt = tm.w;
    if (dt <= 0.0) return;
    Kind k = kinds[p.c.w & 255u];
    float u = misc.x;
    float3 vel = p.b.xyz;
    float seed = p.d.y;
    vel.y += (k.mot.z - k.mot.x) * u * dt;
    if (k.mot.w > 0.0) {
        // flutter (feathers, leaves, petals): a slow side-to-side sway, strongest while falling slowly
        float ph = p.a.w * (2.2 + 1.6 * seed) + seed * 40.0;
        vel.x += cos(ph) * k.mot.w * u * dt * 3.0;
        vel.z += sin(ph * 1.3) * k.mot.w * u * dt * 3.0;
    }
    vel *= exp(-k.mot.y * dt);
    p.a.xyz += vel * dt;
    p.a.w += dt;
    p.b.xyz = vel;
    pool_rw[slot] = p;
}
[numthreads(64, 1, 1)]
void CSClear(uint3 id : SV_DispatchThreadID) { if (id.x < cnt.x) pool_rw[id.x] = (Particle)0; }

// ---------------------------------------------------------------- drawing
float4 project(float3 v) {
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
float scene_z(uint2 p) {
    float d = 0.0;
#if SP_SAMPLES > 1
    [unroll] for (uint s = 0; s < SP_SAMPLES; ++s) d = max(d, depth_tex.Load(int2(p), s));
#else
    d = depth_tex.Load(int3(p, 0));
#endif
    return d > 1e-9 ? scr.z / d : 1e30;
}

struct PVs {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;                       // atlas uv
    float2 q : TEXCOORD1;                        // quad corner -1..1
    nointerpolation uint4 c : TEXCOORD2;         // core, rim, accent, meta
    nointerpolation float4 a : TEXCOORD3;        // life fraction, seed, opacity, brightness
    nointerpolation float4 vp : TEXCOORD4;       // view centre, radius
};
static const float2 quad_pos[6] = {float2(-1, -1), float2(-1, 1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(1, -1)};

PVs VSPart(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    PVs o = (PVs)0;
    o.pos = float4(2.0, 2.0, 2.0, 1.0);
    Particle p = pool_ro[iid];
    if (!(p.a.w < p.b.w) || p.d.x <= 0.0) return o;
    uint kind = p.c.w & 255u;
    Kind k = kinds[kind];
    float t = saturate(p.a.w / p.b.w);
    float3 v = to_view(p.a.xyz);
    if (v.z < scr.z * 2.5) return o;
    float near_fade = saturate((v.z - scr.z * 2.5) / (scr.z * 5.0));
    float size = p.d.x * lerp(k.shp.x, k.shp.y, (k.m.z & KF_RING) ? sqrt(t) : t);
    if (k.m.z & KF_POP) size *= 0.6 + 0.4 * smoothstep(0.0, 0.25, t);
    // no particle covers more than misc.z of the target height (readability, §2.5)
    float px = size / v.z * vproj.y * (tgt.y / scr.y);
    float cap = misc.z * tgt.y;
    float cover = 1.0;
    if (px > cap) { cover = cap / px; size *= cover; }
    float2 corner = quad_pos[vid];
    float2 ax = float2(1, 0), ay = float2(0, 1);
    float sx = size, sy = size;
    if (k.m.z & KF_VEL) {
        float3 vv = dir_to_view(p.b.xyz);
        float sp = length(vv.xy) / max(v.z, 1e-3) * vproj.y;    // screen speed (game px / s)
        float2 d = length(vv.xy) > 1e-4 ? normalize(vv.xy) : float2(0, -1);
        ax = d; ay = float2(-d.y, d.x);
        sx = size * (1.0 + min(sp * k.shp.z * 0.004, 4.0));
        sy = size * 0.55;
    } else if (k.m.z & KF_AXIS) {
        float an = p.d.z;
        ax = float2(cos(an), sin(an)); ay = float2(-ax.y, ax.x);
        sy = size * 0.6;
    } else if (k.shp.w != 0.0) {
        float an = p.d.z + k.shp.w * p.a.w * (p.d.y > 0.5 ? 1.0 : -1.0);
        ax = float2(cos(an), sin(an)); ay = float2(-ax.y, ax.x);
    }
    float2 off = ax * corner.x * sx + ay * corner.y * sy;
    if (k.m.z & KF_BOTTOM) off += ay * sy * 0.8;       // flame licks grow from their base
    o.pos = project(v + float3(off, 0.0));
    uint var = (p.c.w >> 8) & 255u;
    if (k.m.z & KF_FLIP) var = min(uint(t * k.m.y), k.m.y - 1u);
    if (k.m.z & KF_FLICKER) var = (var + uint(tm.z * 24.0 + p.d.y * 7.0)) % max(k.m.y, 1u);   // arcs re-branch, brightness stays
    float4 r = rects[k.m.x + var];
    float2 uv01 = float2(corner.x * 0.5 + 0.5, 0.5 - corner.y * 0.5);
    if (k.m.z & KF_AXIS) uv01 = float2(corner.x * 0.5 + 0.5, 0.5 - corner.y * 0.5);
    o.uv = lerp(r.xy, r.zw, uv01);
    o.q = corner;
    o.c = p.c;
    o.a = float4(t, p.d.y, float((p.c.w >> 16) & 255u) / 255.0 * near_fade * (cover < 1.0 ? cover : 1.0), p.d.w);
    o.vp = float4(v, size);
    return o;
}

// x = (luminance x coverage)^2: the outer band sits at rim_dark, the body at the saturated rim, only the top ~12 %
// reaches the hot core and white
float3 ramp(float x, float3 rim, float3 core) {
    float3 dark = rim * rim * 0.55;
    float3 c = lerp(float3(0, 0, 0), dark, saturate(x / 0.15));
    c = lerp(c, rim, saturate((x - 0.15) / 0.2));
    c = lerp(c, core, saturate((x - 0.86) / 0.09));
    c = lerp(c, float3(1, 1, 1), saturate((x - 0.95) / 0.05) * 0.7);
    return c;
}
float3 lighting(float3 vpos, float3 n) {
    float ndl = dot(n, -normalize(light.xyz + 1e-6));
    float key = saturate((ndl + 0.6) / 1.6) * shadeg.x * light.w * (1.0 / 255.0);
    float3 c = clamp(shadeg.y * (1.0 / 255.0), 0.14, 0.55).xxx + key.xxx * float3(1.0, 0.96, 0.9);
    uint nl = (uint)misc.w;
    [loop] for (uint k = 0; k < nl; ++k) {
        float4 pr = lights[k * 2], ci = lights[k * 2 + 1];
        float3 d = pr.xyz - vpos;
        float dist = length(d);
        float att = saturate(1.0 - dist / max(pr.w, 1e-3));
        c += ci.rgb * att * att * 0.6;
    }
    return c;
}

float4 part_color(PVs i) {
    float4 tx = atlas.Sample(lin, i.uv);
    if (tx.a <= 0.004) discard;
    uint kind = i.c.w & 255u;
    Kind k = kinds[kind];
    float t = i.a.x;
    float zs = scene_z(uint2(i.pos.xy));
    float fade_len = max(i.vp.w * 1.2, misc.x * 0.12);
    float soft = saturate((zs - i.vp.z) / fade_len);
    soft = soft * soft * (3.0 - 2.0 * soft);
    float life = smoothstep(0.0, max(k.env.x, 1e-3), t) * (1.0 - smoothstep(k.env.y, 1.0, t));
    float op = i.a.z * soft * life;
    if (op <= 0.002) discard;
    float fog = fog_amount(max(i.vp.z, 1.0));
    float3 core = unpack_rgb(i.c.x), rim = unpack_rgb(i.c.y), acc = unpack_rgb(i.c.z);
    float a = tx.a;
    float l = saturate(tx.r / max(a, 1e-3));
    uint var = (i.c.w >> 8) & 255u;
    float3 base;
    if ((k.m.z & KF_INTRINSIC) && var == k.m.y - 1u) base = tx.rgb / max(a, 1e-3);        // the painted green leaf
    else if (k.m.z & KF_RAINBOW) {
        float h = frac(i.a.y * 7.13) * 6.0;
        float3 hue = saturate(float3(abs(h - 3.0) - 1.0, 2.0 - abs(h - 2.0), 2.0 - abs(h - 4.0)));
        base = lerp(hue, float3(1, 1, 1), 0.25) * (0.35 + 0.65 * l);
    } else if (k.m.w >= 2u) base = rim * l * 1.15;                                         // smoke: the smoke tint, shaded by lum
    else {
        // thin slot accent: only the dim outer band of the art takes the player's colour
        float x = l * a;
        x = (k.m.z & KF_FLICKER) ? sqrt(x) : x * x;   // arcs keep their glow band at the rim colour                                    // the painted sprites are mostly bright: only their hot centre stays near 1
        float band = saturate(1.0 - x * 2.5) * 0.35;
        float3 r = lerp(rim, acc, band);
        base = ramp(x, r, core);
    }
    if (k.m.z & KF_TOON) {
        // cel register: two flat tones, the painted black outline kept
        float tone = l > 0.62 ? 1.0 : (l > 0.18 ? 0.72 : l * 0.5);
        base = (k.m.w == 2u ? rim : lerp(rim, float3(1, 1, 1), 0.35)) * tone;
        if (l < 0.12) base = float3(0.03, 0.02, 0.04);
    }
    float bright = i.a.w * k.env.z;
    if (k.m.z & KF_ADD) {
        float3 col = base * a * bright * op * (1.0 - fog);
        return float4(col, 0.0);
    }
    float3 c = base;
    if (k.m.z & KF_LIT) {
        float2 qq = i.q;
        float3 n = normalize(float3(qq * 0.6, -1.0));
        float3 L = lighting(i.vp.xyz, n);
        if (k.m.z & KF_TOON) L = L.r > 0.5 ? max(L, 0.85) : L * 0.0 + 0.62;          // flat bands, not gradients
        c = base * L * (1.0 - k.env.w) + base * k.env.w * bright;
    } else c = base * bright;
    float alpha = a * op;
    float3 col = c * alpha;
    col = lerp(col, fogc.rgb * alpha, fog);
    return float4(col, alpha);
}
float4 PSPart(PVs i) : SV_Target0 { return part_color(i); }
float4 PSPartMask(PVs i) : SV_Target0 {
    float4 c = part_color(i);
    return float4(saturate(max(c.a * 1.5, max(c.r, max(c.g, c.b)))), 0, 0, 0);
}
)HLSL";

} // namespace gdl::spfx
