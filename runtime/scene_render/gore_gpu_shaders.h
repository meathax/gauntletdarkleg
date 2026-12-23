#pragma once
// HLSL of the GPU gore pass (gore_gpu.h, gore_gpu.inl; docs/NEXTGEN_GORE.md section 12). Compiled with D3DCompile.
//
// Solids (chunks of meat, organs, bone, stumps, bowel, drops, jets, splashes) are ordinary opaque geometry: they write the
// picture, the motion vectors, the depth and, on ray-traced frames, the same G-buffer as the game's characters. The ray-traced
// lighting that runs afterwards therefore gives them shadows, bounce light, coloured lights and wet reflections.
// Liquid on surfaces is projected from the depth into an accumulation (coverage field, depth of liquid, pigment) and resolved
// once: pools that touch merge, a thin film lets the floor show through, a deep one is dark, the rim catches light and dries.
//
// Macros: GORE_RT 1 = write the G-buffer (single sample), GORE_SAMPLES = samples of the scene depth.

namespace gdl::scene_render {

inline const char* const kGoreShader = R"HLSL(
#ifndef GORE_SAMPLES
#define GORE_SAMPLES 1
#endif
#ifndef GORE_RT
#define GORE_RT 0
#endif
static const float PI = 3.14159265;

cbuffer Gore : register(b0) {
    float4 wv[3];                // world -> view rows
    float4 pwv[3];               // the same for the previous picture
    float4 vw[3];                // view -> world rows
    float4 g_time;               // game time, seconds since the previous picture, fog on, lighting mood on
    float4 g_px;                 // target pixels per game unit x / y at distance 1, target pixels per 1080-line pixel, reflection of the surroundings (no ray tracing)
    float4 g_liquid;             // relief of the liquid, wet highlight strength, lamps added here (no ray tracing), -
};
cbuffer Frame : register(b1) {   // the renderer's own frame constants (scene_shaders.h), up to the fields used here
    float4 fogc, viewp, viewp_prev, screen, rt, light, shadeg;
    float4 fogt[16];
    float4 gam[25];
    float4 jit, smokep, lo, finish;
    float4 atmosphere, atmosphere_tint;
    float4 world_x, world_y, world_z;
    float4 visual, performance, bloom;
    float4 lava_n, lava_box[16], lava_top[4];
    float4 ocean_h, ocean_z, ocean_sun;
    float4 sspawn_n, sspawn[16];
    float4 slime_n, slime_glow[12], slime_m, slime_foot[12], slime_trail[48], slime_trail_b[6], slime_splat[8], slime_splat_p[8];
    float4 relight0, relight1, relight2, relight_lp[8], relight_lc[8];
};
cbuffer DrawArgs : register(b2) { uint first_instance; uint arg1; uint arg2; uint arg3; };

struct Inst {
    float4 w[3];                 // object -> world rows (centimetres to world units, any squash included)
    float4 p[3];                 // the same in the previous picture
    float4 tint;                 // colour of the creature's flesh or liquid; a = how far the texture is pushed to it
    float4 hide;                 // colour of the creature's skin; a = strength
    float4 look;                 // wet, dry, charred, frost (0..1)
    float4 fx;                   // ember heat, lightning, fade (1 = solid), seed 0..1
    float4 env;                  // floor height, liquid on that floor (0..1), glow, 1 = the rows are view space (stumps)
    float4 drag;                 // world offset of what hangs free, w = 1: keep above the floor
};
StructuredBuffer<Inst> insts : register(t0);
struct Node { float4 p, q, n, b; };   // position + radius, previous position + v, frame normal + thickness, frame binormal
StructuredBuffer<Node> nodes : register(t1);
StructuredBuffer<uint2> segs : register(t2);   // first node, instance
struct Splat {
    float4 c;                    // centre, reach above the surface
    float4 ax, ay, az;           // frame (unit) + half sizes; ay = away from the surface, w = reach below
    float4 cell;                 // atlas rectangle u0 v0 u1 v1
    float4 grow;                 // progress of the front, depth of liquid, fade, dryness
    float4 col;                  // pigment, glow
    float4 misc;                 // kind (0 liquid, 1 contact shade), softness of the front, seed, texels of the cell
};
StructuredBuffer<Splat> splats : register(t3);

Texture2D tex_a : register(t4);  // kit: albedo + cavity        liquid: splat shape (depth, arrival)
Texture2D tex_n : register(t5);  // kit: normal                 liquid: splat edge (distance field, drying ring)
Texture2D tex_s : register(t6);  // kit: roughness, translucency liquid: skin of blood that has set (height)
#if GORE_SAMPLES > 1
Texture2DMS<float> scene_depth : register(t7);
#else
Texture2D<float> scene_depth : register(t7);
#endif
Texture2D scene_colour : register(t8);
Texture2D scene_albedo : register(t9);
Texture2D acc0 : register(t10);  // coverage field, depth, depth x dryness, drying ring
Texture2D acc1 : register(t11);  // pigment x depth
Texture2D acc2 : register(t12);  // contact shade, glow x depth
SamplerState s_wrap : register(s0);
SamplerState s_clamp : register(s1);

// ---------------------------------------------------------------- shared
float hash1(float n) { return frac(sin(n) * 43758.5453); }
float hash3(float3 p) { p = frac(p * float3(0.1031, 0.1030, 0.0973)); p += dot(p, p.yxz + 33.33); return frac((p.x + p.y) * p.z); }
float noise3(float3 x) {
    const float3 i = floor(x); float3 f = frac(x); f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(lerp(hash3(i), hash3(i + float3(1, 0, 0)), f.x), lerp(hash3(i + float3(0, 1, 0)), hash3(i + float3(1, 1, 0)), f.x), f.y),
                lerp(lerp(hash3(i + float3(0, 0, 1)), hash3(i + float3(1, 0, 1)), f.x), lerp(hash3(i + float3(0, 1, 1)), hash3(i + float3(1, 1, 1)), f.x), f.y), f.z);
}
float ign(float2 p) { return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }
float luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
float3 lin(float3 c) { return pow(max(c, 0.0), 2.2); }
float3 enc(float3 c) { return pow(max(c, 0.0), 1.0 / 2.2); }

float4 project(float3 v, float4 vp) {
    const float sxz = v.x * vp.x + vp.z * v.z, syz = v.y * vp.y + vp.w * v.z;
    return float4(sxz * 2.0 / screen.x - v.z, syz * 2.0 / screen.y - v.z, screen.z, v.z);
}
float4 jittered(float4 p) { p.xy += jit.xy * p.w; return p; }
float3 to_view(float3 w) { const float4 p = float4(w, 1.0); return float3(dot(wv[0], p), dot(wv[1], p), dot(wv[2], p)); }
float3 to_view_prev(float3 w) { const float4 p = float4(w, 1.0); return float3(dot(pwv[0], p), dot(pwv[1], p), dot(pwv[2], p)); }
float3 to_world(float3 v) { const float4 p = float4(v, 1.0); return float3(dot(vw[0], p), dot(vw[1], p), dot(vw[2], p)); }
float3 dir_view(float3 w) { return float3(dot(wv[0].xyz, w), dot(wv[1].xyz, w), dot(wv[2].xyz, w)); }
float3 dir_world(float3 v) { return float3(dot(vw[0].xyz, v), dot(vw[1].xyz, v), dot(vw[2].xyz, v)); }
float2 motion(float4 cur, float4 prv) {
    const float2 nc = cur.xy / cur.w, np = prv.w > 1e-4 ? prv.xy / prv.w : nc;
    return (np - nc) * float2(0.5 * rt.x, -0.5 * rt.y);
}
float2 oct_wrap(float2 v) { return (1.0 - abs(v.yx)) * float2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0); }
float2 oct_encode(float3 n) { n /= (abs(n.x) + abs(n.y) + abs(n.z)); return n.z >= 0.0 ? n.xy : oct_wrap(n.xy); }
float3 oct_decode(float2 e) { float3 n = float3(e, 1.0 - abs(e.x) - abs(e.y)); if (n.z < 0.0) n.xy = oct_wrap(n.xy); return normalize(n); }
float fog_factor(float oow) {    // table fog, as scene_shaders.h
    const float z = clamp(1.0 / max(oow, 1e-9), 1.0, 65535.0), e = floor(log2(z)), m = z / exp2(e), pos = (e + (2.0 - 2.0 / m)) * 4.0;
    const int i = clamp((int)floor(pos), 0, 63), j = min(i + 1, 63);
    const float t = saturate(pos - i);
    return (fogt[i >> 2][i & 3] * (1.0 - t) + fogt[j >> 2][j & 3] * t) / 255.0;
}
float fog_at(float z) { return g_time.z > 0.5 ? saturate(fog_factor(1.0 / max(z, 1e-6))) : 0.0; }
float3 fogged(float3 c, float f) { float3 d = (fogc.rgb - c) * f; if (fogc.a < 0.5) d = max(d, 0.0); return c + d; }

// The game's own light on a character: a key light and an ambient (gamma-coded factors, like the whole picture)
void actor_light(float3 n, float wrap, float ao, out float direct, out float ambient, out float key) {
    const float d = -dot(n, light.xyz);
    key = shadeg.x * light.w / 255.0;
    direct = saturate((d + wrap) / (1.0 + wrap)) * key;
    ambient = shadeg.y / 255.0;
    if (g_time.w > 0.5) {        // lighting mood: as relight_shade_factor for characters (scene_relight.h)
        const float old_sh = min(direct + ambient, 1.0);
        const float new_sh = max(min(direct + ambient * relight1.y, 1.0), old_sh * relight1.z);
        ambient = max(new_sh - min(direct, new_sh), 0.0);
    }
    ambient *= ao;
}
float ggx(float3 n, float3 v, float3 l, float rough) {     // D F G / (4 nl nv) * nl
    const float nl = saturate(dot(n, l));
    if (nl <= 0.0) return 0.0;
    const float3 h = normalize(l + v);
    const float nv = saturate(dot(n, v)) + 1e-3, nh = saturate(dot(n, h)), vh = saturate(dot(v, h));
    const float a = rough * rough, a2 = a * a, d = nh * nh * (a2 - 1.0) + 1.0, k = (rough + 1.0) * (rough + 1.0) / 8.0;
    const float f = 0.045 + 0.955 * pow(1.0 - vh, 5.0);
    return min(a2 / (PI * d * d) * 0.25 / ((nl * (1.0 - k) + k) * (nv * (1.0 - k) + k)) * f * nl, 6.0);
}
// What a wet surface mirrors when no rays are traced: the level's sky colour over the dark of the room, and its lamps
float3 surroundings(float3 r, float rough, float level) {
    const float up = dot(r, vw[1].xyz);
    const float3 sky = lerp(performance.yzw, fogc.rgb, 0.35), ground = fogc.rgb * 0.30;
    const float w = 0.10 + rough * 0.6;
    const float3 base = lerp(ground, sky, smoothstep(-w, 0.45 + w, up));
    return (lin(base) + 0.05 * smoothstep(0.35, 0.95, up)) * level;
}
struct Surf { float3 albedo, n; float rough, trans, ao, emit; float3 glow; float id; };
struct GoreOut {
    float4 col : SV_Target0;
    float2 mv : SV_Target1;
#if GORE_RT
    float4 gb : SV_Target2;
    float4 al : SV_Target3;
    float4 mat : SV_Target4;
#endif
};
GoreOut shade(Surf s, float3 vp, float2 mv) {
    const float3 v = normalize(-vp), l = -normalize(light.xyz + float3(0.0, 1e-5, 0.0));
    float direct, ambient, key;
    actor_light(s.n, 0.42 * s.trans, s.ao, direct, ambient, key);
    const float sh = min(direct + ambient, 1.0);
    float3 c = s.albedo * sh;
    // light that enters flesh comes out red a little past the terminator and through thin edges
    const float d0 = saturate(-dot(s.n, light.xyz)) * key, back = saturate(dot(s.n, light.xyz)) * pow(saturate(dot(v, -l)), 3.0);
    c += s.albedo * float3(0.62, 0.10, 0.07) * s.trans * (saturate(direct - d0) * 0.8 + back * key * 0.6);
    const float spec_ao = saturate(s.ao * 1.35);
    float spec = ggx(s.n, v, l, max(s.rough, 0.13)) * key * 2.2 * spec_ao;
    float3 hl = spec.xxx;
    const float nv = saturate(dot(s.n, v)), fres = 0.045 + (1.0 - s.rough) * 0.955 * pow(1.0 - nv, 5.0);
    if (g_px.w > 0.0)            // no ray-traced reflections: mirror a simple picture of the surroundings
        hl += surroundings(reflect(-v, s.n), s.rough, sh) * fres * g_px.w * spec_ao * saturate(1.15 - s.rough);
    if (g_liquid.z > 0.5) {      // no ray tracing at all: the lamps too
        const int count = g_time.w > 0.5 ? (int)relight2.y : 0;
        float3 sum = 0.0;
        for (int k = 0; k < count; ++k) {
            const float3 d = relight_lp[k].xyz - vp;
            const float dist = length(d), range = relight_lp[k].w;
            if (dist >= range || dist <= 1e-3) continue;
            float fall = saturate(1.0 - dist / range); fall *= fall;
            sum += relight_lc[k].rgb * fall * saturate((dot(s.n, d / dist) + 0.3 * s.trans) / (1.0 + 0.3 * s.trans));
            hl += relight_lc[k].rgb * fall * ggx(s.n, v, d / dist, max(s.rough, 0.13)) * 1.4 * spec_ao;
        }
        const float3 e = s.albedo * sum * relight2.z * s.ao, room = 1.0 - saturate(c);
        c += e / (1.0 + luma(e) * relight2.w) * room * room;
    }
    c = enc(lin(c) + hl * g_liquid.y) + s.glow;
    const float f = fog_at(vp.z);
    GoreOut o;
    o.col = float4(saturate(fogged(c, f)), 1.0);
    o.mv = mv;
#if GORE_RT
    o.gb = float4(oct_encode(s.n), 8.0 + min(direct, 3.99), ambient);     // class 2: lit like a character
    o.al = float4(saturate(s.albedo), 1.0 - f);
    o.mat = float4(s.id / 255.0, s.rough, 0.0, saturate(s.emit));
#endif
    return o;
}
)HLSL" R"HLSL(
// ---------------------------------------------------------------- modelled parts
struct KitIn {
    float3 pos : POSITION; float4 nrm : NORMAL; float4 tan : TANGENT; float2 uv : TEXCOORD0; float4 mask : TEXCOORD1;
};
struct KitVs {
    float4 pos : SV_Position;
    float4 cur : TEXCOORD0;
    float4 prv : TEXCOORD1;
    float3 vp : TEXCOORD2;
    float3 n : TEXCOORD3;
    float4 t : TEXCOORD4;
    float4 uv : TEXCOORD5;       // uv, height over the floor (world), thickness
    float4 mask : TEXCOORD6;
    float3 obj : TEXCOORD7;
    nointerpolation uint id : TEXCOORD8;
};
// normal under rows with a squash: divide by the squared length of each axis
float3 xf_normal(float4 r0, float4 r1, float4 r2, float3 n) {
    const float3 a = float3(r0.x, r1.x, r2.x), b = float3(r0.y, r1.y, r2.y), c = float3(r0.z, r1.z, r2.z);
    return a * (n.x / max(dot(a, a), 1e-12)) + b * (n.y / max(dot(b, b), 1e-12)) + c * (n.z / max(dot(c, c), 1e-12));
}
KitVs VSKit(KitIn i, uint iid : SV_InstanceID) {
    KitVs o;
    const uint id = first_instance + iid;
    const Inst s = insts[id];
    const float4 p = float4(i.pos, 1.0);
    float3 w = float3(dot(s.w[0], p), dot(s.w[1], p), dot(s.w[2], p));
    float3 q = float3(dot(s.p[0], p), dot(s.p[1], p), dot(s.p[2], p));
    float3 n = xf_normal(s.w[0], s.w[1], s.w[2], i.nrm.xyz);
    float3 t = float3(dot(s.w[0].xyz, i.tan.xyz), dot(s.w[1].xyz, i.tan.xyz), dot(s.w[2].xyz, i.tan.xyz));
    float3 v, pv;
    float height = 1.0;
    if (s.env.w > 0.5) { v = w; pv = q; }
    else {
        const float free_end = i.mask.a * i.mask.a;
        w += s.drag.xyz * free_end; q += s.drag.xyz * free_end;
        if (s.drag.w > 0.5) { w.y = max(w.y, s.env.x + 0.004); q.y = max(q.y, s.env.x + 0.004); }   // soft tissue lies on the floor, it does not pass through
        height = w.y - s.env.x;
        v = to_view(w); pv = to_view_prev(q);
        n = dir_view(n); t = dir_view(t);
    }
    o.cur = project(v, viewp); o.prv = project(pv, viewp_prev);
    o.pos = jittered(o.cur);
    o.vp = v;
    o.n = n;
    const float det = dot(cross(s.w[0].xyz, s.w[1].xyz), s.w[2].xyz);
    o.t = float4(t, (i.tan.w < 0.0 ? -1.0 : 1.0) * (det < 0.0 ? -1.0 : 1.0));
    o.uv = float4(i.uv, height, 1.0);
    o.mask = i.mask; o.obj = i.pos; o.id = id;
    return o;
}
// A tube along nodes: bowel, sinew cords, jets of blood. One instance per segment, RING corners.
#ifndef RING
#define RING 10
#endif
KitVs VSTube(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    static const uint2 corner[6] = {uint2(0, 0), uint2(1, 0), uint2(0, 1), uint2(1, 0), uint2(1, 1), uint2(0, 1)};
    KitVs o;
    const uint2 sg = segs[first_instance + iid];
    const uint2 c = corner[vid % 6];                         // x along, y around
    const uint r = vid / 6 + c.y;
    const Node k = nodes[sg.x + c.x];
    const float a = float(r % RING) * (2.0 * PI / RING), ca = cos(a), sa = sin(a);
    const float3 n = k.n.xyz * ca + k.b.xyz * sa;
    const float3 w = k.p.xyz + n * k.p.w, q = k.q.xyz + n * k.p.w;
    const float3 v = to_view(w), pv = to_view_prev(q);
    o.cur = project(v, viewp); o.prv = project(pv, viewp_prev);
    o.pos = jittered(o.cur);
    o.vp = v; o.n = dir_view(n);
    o.t = float4(dir_view(k.b.xyz * ca - k.n.xyz * sa), -1.0);  // around; v runs along the tube, and a relief's y points against v
    const Inst s = insts[sg.y];
    o.uv = float4(float(r) / RING, k.q.w, w.y - s.env.x, k.n.w);
    o.mask = float4(1, 0, 0, 0); o.obj = float3(ca, k.q.w, sa); o.id = sg.y;
    return o;
}

float3 perturbed(KitVs i, float3 n, float2 xy, float strength) {
    const float3 t = normalize(i.t.xyz - n * dot(n, i.t.xyz) + 1e-6);
    const float3 b = cross(n, t) * i.t.w;
    return normalize(t * xy.x * strength + b * xy.y * strength + n * sqrt(saturate(1.0 - dot(xy, xy))));
}
float3 facing_normal(float3 n, float3 vp) {
    float3 g = cross(ddy(vp), ddx(vp));                      // faces the camera
    if (dot(g, vp) > 0.0) g = -g;
    n = normalize(n + 1e-6);
    return dot(n, g) < 0.0 ? -n : n;
}

#define ICE_REACH 3.4      // half the size of a piece (kit units)
#define ICE_GRAIN 0.80
GoreOut PSKit(KitVs i) {
    const Inst s = insts[i.id];
    if (s.fx.z < 1.0) clip(s.fx.z - ign(i.pos.xy + 5.588 * frac(g_time.x * 7.0)) * 0.999);
    const float4 al = tex_a.Sample(s_wrap, i.uv.xy);
    const float2 nm = tex_n.Sample(s_wrap, i.uv.xy).xy * 2.0 - 1.0;
    const float2 sf = tex_s.Sample(s_wrap, i.uv.xy).xy;
    const float3 base_n = facing_normal(i.n, i.vp);
    Surf o;
    o.n = perturbed(i, base_n, nm, 1.0);
    const float bone = i.mask.b, wet = s.look.x, dry = s.look.y;
    const float3 pn = i.obj * (s.env.w > 0.5 ? 24.0 : 0.55) + s.fx.w * 37.0;      // parts are in centimetres, stumps in world units
    float3 a = al.rgb;
    // creatures with another blood: the texture keeps its pattern, not its red
    if (s.tint.a > 0.0) {
        const float y = luma(sqrt(a));
        a = lerp(a, s.tint.rgb * (0.25 + 2.1 * y * y), s.tint.a * (1.0 - 0.55 * bone));
    }
    // skin or fur that still hangs on the piece
    const float hide = i.mask.g * s.hide.a;
    a = lerp(a, s.hide.rgb * (0.45 + 1.1 * luma(al.rgb)), hide);
    float rough = sf.x;
    o.trans = sf.y * (1.0 - hide * 0.7);
    o.ao = al.a * lerp(1.0, i.mask.r, 0.85);
    // blood: a film that collects in the hollows, runs over the skin and thins on the high spots
    if (wet > 0.0) {
        const float run = noise3(pn * float3(1.0, 0.45, 1.0)) * 0.6 + noise3(pn * 2.7) * 0.4;
        const float soaked = min(wet, 1.0) * (1.0 - s.tint.a);
        const float film = saturate((run - 0.33 + (1.0 - al.a) * 0.55 + hide * 0.05) * 3.2) * min(wet, 1.2) * (0.55 + 0.45 * i.mask.r);
        a *= lerp(1.0, lerp(float3(0.74, 0.36, 0.33), float3(0.90, 0.72, 0.64), bone), soaked * (1.0 - hide));      // torn out a moment ago: redder than on a butcher's table
        const float3 blood = lerp(float3(0.33, 0.022, 0.018), s.tint.rgb, s.tint.a);
        a = lerp(a, blood * lerp(1.0, float3(0.45, 0.36, 0.34), dry), min(film * 0.80, 0.92));
        rough = lerp(rough, 0.16, min(film, 1.0) * (1.0 - dry));
        o.trans *= 1.0 - 0.4 * min(film, 1.0);
        // lying in it: the liquid climbs the foot of the piece
        const float line_ = s.env.x > -1.0e8 ? s.env.y * (1.0 - smoothstep(0.012, 0.055, i.uv.z + 0.02 * (run - 0.5))) : 0.0;
        a = lerp(a, blood * lerp(0.8, 0.30, dry), line_);
        rough = lerp(rough, 0.12 + 0.5 * dry, line_);
    }
    a *= lerp(1.0, float3(0.66, 0.52, 0.47), dry * (1.0 - 0.6 * bone));
    rough = lerp(rough, max(rough, 0.58), dry * 0.85);
    o.trans *= 1.0 - 0.6 * dry;
    o.glow = 0.0; o.emit = 0.0; o.id = 2.0;
    if (s.look.z > 0.0) {        // burnt: black crust with a split, still glowing underneath
        const float crust = noise3(pn * 1.7) * 0.65 + noise3(pn * 5.1) * 0.35;
        const float k = saturate((s.look.z * 1.5 - crust) * 3.0);
        a = lerp(a, float3(0.052, 0.045, 0.041) * (0.5 + crust), k);
        rough = lerp(rough, 0.78, k); o.trans *= 1.0 - k;
        const float live = smoothstep(0.40, 0.70, noise3(pn * 0.34 + 3.7) * 0.75 + noise3(pn * 1.1 + 5.3) * 0.25);      // embers glow in patches
        const float split = 1.0 - smoothstep(0.0, 0.018 + 0.045 * live, abs(noise3(pn * 1.25 + 9.1) - 0.5));
        a *= 1.0 - 0.6 * split * k;
        const float heat = s.fx.x * saturate(split * (0.10 + 1.05 * live) + 0.30 * live * (crust - 0.45));
        o.glow = float3(1.0, 0.27, 0.035) * heat; o.emit = saturate(heat);
    }
    if (s.look.w > 1.0) {        // ice through and through: dark and clear, white planes of fracture inside, bright thin edges
        const float3 wd = s.env.w > 0.5 ? normalize(i.vp) : dir_world(normalize(i.vp));
        const float3 od = normalize(float3(dot(float3(s.w[0].x, s.w[1].x, s.w[2].x), wd), dot(float3(s.w[0].y, s.w[1].y, s.w[2].y), wd),
                                           dot(float3(s.w[0].z, s.w[1].z, s.w[2].z), wd)) + 1e-6);
        const float nv = saturate(dot(o.n, normalize(-i.vp)));
        float white = 0.0;
        [unroll] for (int k = 0; k < 4; ++k) {
            const float3 h = float3(hash3(float3(s.fx.w * 91.0, k, 1.0)), hash3(float3(s.fx.w * 91.0, k, 2.0)), hash3(float3(s.fx.w * 91.0, k, 3.0)));
            const float3 pnk = normalize(h * 2.0 - 1.0 + 1e-3);
            const float along = dot(od, pnk), t = ((h.x + h.y - h.z - 0.5) * ICE_REACH - dot(i.obj, pnk)) / (abs(along) < 0.05 ? 0.05 : along);
            if (t < 0.0 || t > ICE_REACH * 2.0) continue;
            const float3 q = i.obj + od * t;
            const float veil = smoothstep(0.44, 0.74, noise3(q * ICE_GRAIN + h * 31.0)) + 0.35 * smoothstep(0.60, 0.80, noise3(q * ICE_GRAIN * 3.7 + h * 13.0));
            white += veil * exp(-t * (0.9 / ICE_REACH)) * (0.35 + 0.65 * (1.0 - abs(along)));
        }
        const float vein = saturate((luma(al.rgb) - 0.42) * 2.2);                    // the photograph's own cracks, on the surface
        const float edge = pow(1.0 - nv, 2.5);
        a = lerp(float3(0.055, 0.115, 0.150), float3(0.20, 0.33, 0.38), saturate(0.25 + 0.75 * edge));
        a = lerp(a, float3(0.62, 0.74, 0.80), saturate(white * 0.50 + vein * 0.18 + edge * 0.20));
        const float up = saturate(dot(o.n, vw[1].xyz) * 0.6 + 0.5);
        const float rime = saturate((noise3(pn * 2.2) * 0.8 + up * 0.75 + hide * 0.6 - 1.08) * 2.4) * 0.70;
        a = lerp(a, float3(0.80, 0.88, 0.93), rime);
        rough = lerp(0.09 + 0.10 * vein, 0.62, rime);
        o.trans = 0.0; o.id = rime > 0.5 ? 2.0 : 8.0;
    } else if (s.look.w > 0.0) {        // frozen: rime on what faces up, glassy where it is bare
        const float up = saturate(dot(o.n, vw[1].xyz) * 0.6 + 0.5);
        const float rime = saturate((noise3(pn * 2.2) * 0.8 + up * 0.75 - 0.75) * 2.4) * s.look.w;
        a = lerp(a, lerp(a, float3(0.52, 0.70, 0.80), 0.5), s.look.w);
        a = lerp(a, float3(0.80, 0.88, 0.93), rime);
        rough = lerp(lerp(rough, 0.18, s.look.w), 0.70, rime);
        o.trans = max(o.trans, 0.5 * s.look.w);
    }
    if (s.fx.y > 0.0) {          // lightning still crawls over it
        const float tick = floor(g_time.x * 24.0);
        const float arc = 1.0 - smoothstep(0.0, 0.03, abs(noise3(pn * 0.9 + tick * 3.7) - 0.5));
        o.glow += float3(0.55, 0.72, 1.0) * arc * s.fx.y; o.emit = max(o.emit, arc * s.fx.y);
    }
    o.glow += s.tint.rgb * s.env.z; o.emit = max(o.emit, s.env.z);
    o.albedo = saturate(a); o.rough = clamp(rough, 0.06, 1.0);
    return shade(o, i.vp, motion(i.cur, i.prv));
}

// ---------------------------------------------------------------- liquid in the air
// drops: an icosphere, drawn out along the flight (its -z end tapers)
KitVs VSDrop(KitIn i, uint iid : SV_InstanceID) {
    KitVs o;
    const uint id = first_instance + iid;
    const Inst s = insts[id];
    // a round head and, behind it, a tail that thins out; the larger ones are lumps that wobble, never balls
    const float tail = saturate(-i.pos.z), ph = s.fx.w * 40.0 + g_time.x * 23.0;
    const float lump = 1.0 + s.drag.x * (sin(dot(i.pos, float3(3.2, 4.4, 2.4)) + ph) + 0.6 * sin(dot(i.pos, float3(-5.1, 2.5, 6.7)) - ph * 1.3 + 1.7));
    const float swing = s.drag.x * 1.7 * sin(ph * 0.71 + 0.9);          // it swings between a lens and a bean
    float3 l = i.pos * lump * float3(1.0 - 0.5 * swing, 1.0 - 0.5 * swing, 1.0 + swing);
    l.xy *= 1.0 - s.drag.w * tail * tail;
    if (l.z < 0.0) l.z *= 1.0 + s.drag.y;
    const float4 p = float4(l, 1.0);
    const float3 w = float3(dot(s.w[0], p), dot(s.w[1], p), dot(s.w[2], p));
    const float3 q = float3(dot(s.p[0], p), dot(s.p[1], p), dot(s.p[2], p));
    const float3 v = to_view(w), pv = to_view_prev(q);
    o.cur = project(v, viewp); o.prv = project(pv, viewp_prev);
    o.pos = jittered(o.cur);
    o.vp = v; o.n = dir_view(xf_normal(s.w[0], s.w[1], s.w[2], normalize(float3(i.pos.xy, i.pos.z < 0.0 ? i.pos.z / (1.0 + s.drag.y) - s.drag.w * tail * 0.25 : i.pos.z))));
    o.t = float4(1, 0, 0, 1); o.uv = float4(0, 0, 1, 0.55); o.mask = float4(1, 0, 0, 0); o.obj = i.pos; o.id = id;
    return o;
}
// simulated splashes: a mesh per simulation step, moved on by its own velocities until the next step
struct SimIn { int4 a : POSITION; int4 b : NORMAL; };
KitVs VSSim(SimIn i, uint iid : SV_InstanceID) {
    KitVs o;
    const uint id = first_instance + iid;
    const Inst s = insts[id];
    const float3 vel = float3(i.b.xyz) * (8.0 / 32767.0);
    const float2 on = float2(int2(i.b.w << 24, i.b.w << 16) >> 24) / 127.0;
    float3 nl = oct_decode(on);
    // the rear of what flies draws together and trails behind: drops get a tail that ends in a point, rows of them join into strands
    const float speed = max(length(vel), 1e-4), deep = float(uint(i.a.w) & 0xffffu) / 65535.0, along = dot(nl, vel) / speed;
    const float rear = saturate(0.12 - 1.05 * along), body = 0.25 * deep;      // deep: liquid behind the point, 1 = half a unit; body: radius of the drop
    const float3 side = nl - vel * (along / speed);
    // Films and threads of liquid tear while they are stretched: they neck, break there and leave pieces that taper to both ends. The speed
    // a piece was thrown with stays its own all its way, so the breaks travel with it and lie further apart the further it is drawn out.
    const float3 thrown = vel + float3(0.0, s.env.y, 0.0);
    const float whole = noise3(thrown * 3.3 + s.env.w * 17.0) * 0.62 + noise3(thrown * 7.9 + 9.0) * 0.38 - s.fx.x * 0.49;      // 0 and less: broken
    const float slim = saturate(1.0 - whole / 0.20) * saturate(s.fx.x * 4.0) * smoothstep(0.62, 0.30, deep);
    const float3 l = float3(i.a.xyz) / 32767.0 * s.hide.xyz + vel * s.hide.w - side * (body * 0.94 * rear * (2.0 - rear) * saturate(s.drag.w * 60.0)) -
                     vel * (min(s.drag.w, 8.0 * body / speed) * rear * rear) - nl * (body * slim * (1.0 - 0.8 * rear));
    nl = normalize(side + vel * (along / speed * lerp(1.0, 0.35, rear)) + 1e-5);
    const float3 e = l - vel * s.drag.x;                     // where it was in the previous picture
    const float4 p = float4(l, 1.0), pe = float4(e, 1.0);
    float3 w = float3(dot(s.w[0], p), dot(s.w[1], p), dot(s.w[2], p));
    float3 q = float3(dot(s.p[0], pe), dot(s.p[1], pe), dot(s.p[2], pe));
    w.y = max(w.y, s.env.x + 0.006); q.y = max(q.y, s.env.x + 0.006);
    const float3 wn = xf_normal(s.w[0], s.w[1], s.w[2], nl), fat = normalize(wn + 1e-6) * s.drag.z;     // strings and drops keep some body from afar
    w += fat; q += fat;
    const float3 v = to_view(w), pv = to_view_prev(q);
    o.cur = project(v, viewp); o.prv = project(pv, viewp_prev);
    o.pos = jittered(o.cur);
    o.vp = v; o.n = dir_view(wn);
    o.t = float4(1, 0, 0, 1);
    o.uv = float4(0, 0, w.y - s.env.x, saturate(deep * s.drag.y));
    o.mask = float4(1, 0, 1.0 + (deep < 0.62 ? whole : 1.0), 0); o.obj = l; o.id = id;
    return o;
}
GoreOut PSLiquid(KitVs i) {
    const Inst s = insts[i.id];
    if (s.fx.z < 1.0) clip(s.fx.z - ign(i.pos.xy + 5.588 * frac(g_time.x * 7.0)) * 0.999);
    if (i.mask.z > 0.0) clip(i.mask.z - 1.0);                // where a thread has parted (VSSim)
    Surf o;
    o.id = s.env.z > 0.01 ? 2.0 : 24.0;                      // a liquid, like what lies on the floor: the mist does not veil it as much
    o.n = facing_normal(i.n, i.vp);
    const float thick = saturate(i.uv.w), thin = 1.0 - thick;
    // torn liquid is never smooth: ripples some centimetres long run over it and break up the light
    const float3 w = to_world(i.vp) * 7.0 + s.fx.w * 31.0;
    const float a0 = noise3(w) + 0.5 * noise3(w * 2.3), e = 0.12;
    const float3 slope = float3(noise3(w + float3(e, 0, 0)) + 0.5 * noise3((w + float3(e, 0, 0)) * 2.3), noise3(w + float3(0, e, 0)) + 0.5 * noise3((w + float3(0, e, 0)) * 2.3),
                                noise3(w + float3(0, 0, e)) + 0.5 * noise3((w + float3(0, 0, e)) * 2.3)) - a0;
    const float3 bend = dir_view(slope) / e * 0.24 * saturate(1.5 - i.vp.z * 0.035);
    o.n = normalize(o.n - (bend - o.n * dot(bend, o.n)));
    if (dot(o.n, i.vp) > 0.0) o.n = normalize(o.n - i.vp * (dot(o.n, i.vp) / dot(i.vp, i.vp)) * 1.05);
    // deep liquid is dark, a thin sheet lets the light through and turns vivid; seen edge on it is deeper
    const float edge = 1.0 - saturate(dot(o.n, -normalize(i.vp)));
    o.albedo = saturate(s.tint.rgb * lerp(0.98, 0.52, saturate(thick * 1.35 + 0.55 * edge * edge + (0.5 - a0 * 0.66) * 0.5)));
    o.rough = lerp(0.15, 0.62, s.look.y);
    o.trans = saturate(0.22 + 0.50 * thin * thin);
    o.ao = 1.0;
    o.glow = s.tint.rgb * s.env.z; o.emit = s.env.z;
    return shade(o, i.vp, motion(i.cur, i.prv));
}
)HLSL" R"HLSL(
// ---------------------------------------------------------------- liquid on surfaces
float load_depth(int2 p) {
    p = clamp(p, int2(0, 0), int2(rt.xy) - 1);
#if GORE_SAMPLES > 1
    return scene_depth.Load(p, 0);
#else
    return scene_depth.Load(int3(p, 0));
#endif
}
float3 view_at(int2 p, float d) {
    const float z = screen.z / max(d, 1e-9);
    const float2 ndc = float2((float(p.x) + 0.5) / rt.x * 2.0 - 1.0, 1.0 - (float(p.y) + 0.5) / rt.y * 2.0) - jit.xy;
    return float3(((ndc.x + 1.0) * screen.x * 0.5 - viewp.z) * z / viewp.x, ((ndc.y + 1.0) * screen.y * 0.5 - viewp.w) * z / viewp.y, z);
}
// normal of the surface in the depth buffer: the smaller step on each axis, so an edge does not bend it
float3 depth_normal(int2 p, float3 c) {
    const float3 l = c - view_at(p - int2(1, 0), load_depth(p - int2(1, 0))), r = view_at(p + int2(1, 0), load_depth(p + int2(1, 0))) - c;
    const float3 u = c - view_at(p - int2(0, 1), load_depth(p - int2(0, 1))), d = view_at(p + int2(0, 1), load_depth(p + int2(0, 1))) - c;
    const float3 x = abs(l.z) < abs(r.z) ? l : r, y = abs(u.z) < abs(d.z) ? u : d;
    float3 n = cross(y, x);
    n = normalize(n + 1e-12);
    return dot(n, c) > 0.0 ? -n : n;
}
static const uint cube_idx[36] = {   // winding as gpu_fx_shaders.h VSDecal: front faces are culled, so the camera may stand in a box
    0, 2, 1, 1, 2, 3,  4, 5, 6, 5, 7, 6,  0, 1, 4, 1, 5, 4,  2, 6, 3, 3, 6, 7,  0, 4, 2, 2, 4, 6,  1, 3, 5, 3, 7, 5 };
struct SplatVs { float4 pos : SV_Position; nointerpolation uint id : TEXCOORD0; };
SplatVs VSSplat(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    SplatVs o;
    const Splat d = splats[first_instance + iid];
    const uint c = cube_idx[vid];
    const float3 k = float3((c & 1u) ? 1.0 : -1.0, (c & 4u) ? d.c.w : -d.ay.w, (c & 2u) ? 1.0 : -1.0);
    float3 v = to_view(d.c.xyz + d.ax.xyz * (k.x * d.ax.w) + d.ay.xyz * k.y + d.az.xyz * (k.z * d.az.w));
    v.z = max(v.z, screen.z * 0.5);
    o.pos = jittered(project(v, viewp));
    o.id = first_instance + iid;
    return o;
}
struct AccOut { float4 a0 : SV_Target0; float4 a1 : SV_Target1; float2 a2 : SV_Target2; };
AccOut PSSplat(SplatVs i) {
    const int2 px = int2(i.pos.xy);
    const float dep = load_depth(px);
    if (dep <= 0.0) discard;
    const Splat s = splats[i.id];
    const float3 vp = view_at(px, dep), r = to_world(vp) - s.c.xyz;
    const float h = dot(r, s.ay.xyz);
    const float2 q = float2(dot(r, s.ax.xyz) / s.ax.w, dot(r, s.az.xyz) / s.az.w);
    if (h > s.c.w || h < -s.ay.w || max(abs(q.x), abs(q.y)) > 1.0) discard;
    AccOut o;
    o.a0 = 0.0; o.a1 = 0.0; o.a2 = 0.0;
    if (s.misc.x > 0.5) {        // the dark under a piece that lies on the floor
        const float e = saturate(1.0 - dot(q, q));
        o.a2.x = e * e * s.grow.y * saturate(1.0 - abs(h) / max(s.c.w, 1e-3));
        return o;
    }
    const float3 n = dir_world(depth_normal(px, vp));
    // (blood on a body wraps round its limbs)
    const float face = smoothstep(s.misc.z > 0.5 ? -0.10 : 0.30, s.misc.z > 0.5 ? 0.30 : 0.62, dot(n, s.ay.xyz)) * saturate((s.c.w - h) / (0.35 * s.c.w)) * saturate((h + s.ay.w) / (0.35 * s.ay.w));
    if (face <= 0.0) discard;
    // texel density of the cell against the size of a pixel on the surface
    const float texel = s.misc.w / (2.0 * max(s.ax.w, s.az.w)), pixel = vp.z / g_px.x;
    const float lod = max(0.0, log2(max(texel * pixel, 1e-4)) + 0.35);
    const float2 uv = lerp(s.cell.xy, s.cell.zw, float2(q.x, q.y) * 0.5 + 0.5);
    const float2 shape = tex_a.SampleLevel(s_clamp, uv, lod).xy, edge = tex_n.SampleLevel(s_clamp, uv, lod).xy;
    // the front runs outwards: a point is wet once the liquid has reached it
    const float front = (s.grow.x - shape.y) * s.misc.y;
    const float f = saturate(min(edge.x, 0.5 + front)) * face;
    const bool powder = s.grow.w > 1.5;
    const float inside = powder ? smoothstep(0.16, 0.72, f) : smoothstep(0.40, 0.64, f);
    float depth_ = max(shape.x, 0.04) * s.grow.y * inside * saturate(0.35 + front);
    if (powder) depth_ = s.grow.y * inside * saturate(s.grow.x - 0.92 * shape.y);        // lies thick in the middle and thins out
    o.a0 = float4(f * saturate(s.grow.z * 4.0), depth_ * s.grow.z, depth_ * s.grow.z * s.grow.w, powder ? 0.0 : (edge.y * 2.0 - 1.0) * inside * s.grow.w * s.grow.z);
    o.a1 = float4(s.col.rgb * depth_ * s.grow.z, 0.0);
    o.a2 = float2(0.0, depth_ * s.grow.z * s.col.a);
    return o;
}

struct FullVs { float4 pos : SV_Position; };
FullVs VSFull(uint vid : SV_VertexID) {
    FullVs o;
    o.pos = float4(vid == 1 ? 3.0 : -1.0, vid == 2 ? -3.0 : 1.0, 0.0, 1.0);
    return o;
}
float grain_hash(float2 p) { float3 q = frac(p.xyx * float3(0.1031, 0.1030, 0.0973)); q += dot(q, q.yzx + 33.33); return frac((q.x + q.y) * q.z); }
float grain(float2 p) {
    const float2 i = floor(p), f = p - i, w = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(grain_hash(i), grain_hash(i + float2(1.0, 0.0)), w.x), lerp(grain_hash(i + float2(0.0, 1.0)), grain_hash(i + 1.0), w.x), w.y);
}
struct Film {
    float cover, depth, dry, ring, shade_, glow;
    float powder;                     // 1: meal or grit, not a liquid
    float3 pigment, through, own;     // share of the floor that shows, colour of the liquid itself
};
Film film_at(int2 px) {
    Film m;
    const float4 a = acc0.Load(int3(px, 0));
    const float2 c = acc2.Load(int3(px, 0)).xy;
    // sharp, evenly anti-aliased rim: distance of the summed field to one half, in pixels
    const float gx = acc0.Load(int3(px + int2(1, 0), 0)).x - acc0.Load(int3(px - int2(1, 0), 0)).x;
    const float gy = acc0.Load(int3(px + int2(0, 1), 0)).x - acc0.Load(int3(px - int2(0, 1), 0)).x;
    const float slope = max(length(float2(gx, gy)) * 0.5, 0.012);
    m.cover = saturate((a.x - 0.5) / slope * 0.75 + 0.5);
    m.depth = 1.0 - exp(-a.y);        // overlapping splats fill up, they do not stack without end
    const float state = a.y > 1e-5 ? a.z / a.y : 0.0;
    m.dry = saturate(state); m.powder = saturate(state - 1.0);
    m.ring = clamp(a.w, -1.0, 1.0);   // dried liquid: > 0 pigment carried to the rim, < 0 a crack
    m.shade_ = 1.0 - exp(-c.x);
    m.pigment = a.y > 1e-5 ? max(acc1.Load(int3(px, 0)).rgb / a.y, 1e-4) : 0.0;
    m.glow = a.y > 1e-5 ? c.y / a.y : 0.0;
    m.cover *= saturate(a.y * 24.0);
    const float top = max(m.pigment.r, max(m.pigment.g, max(m.pigment.b, 1e-3)));
    const float d = m.depth * (m.ring > 0.0 ? 1.0 + 0.9 * m.ring : 1.0 + 0.88 * m.ring) + 0.10 * max(m.ring, 0.0);
    // even a thin film of blood lets no green or blue through, and soot nothing; dried blood turns brown and holds back the red too
    const float3 sigma = lerp(1.3, 5.0, m.dry) + lerp(18.0, 11.0, m.dry) * (1.0 - m.pigment / max(top, 0.26));
    m.through = exp(-sigma * d * lerp(4.4, 5.6, m.dry));
    // thin and fresh: vivid; deep: almost black; dry: brown and dull
    const float deep = 1.0 - exp(-d * 3.2);
    const float3 fresh = m.pigment * lerp(1.60, 0.74, deep);
    const float3 dried = (m.pigment * float3(0.42, 0.44, 0.42) + top * float3(0.055, 0.028, 0.020)) * lerp(1.15, 0.62, deep);
    m.own = lerp(fresh, dried, m.dry) * (1.0 - exp(-d * 7.5));
    [branch] if (m.powder > 0.01) {
        // bone meal, stone dust: heaps, crumbs and single grains with the floor between them, dull and dry
        const float2 at = to_world(view_at(px, load_depth(px))).xz;
        const float heap = grain(at * 3.1) * 0.55 + grain(at * 8.3 + 17.0) * 0.45, crumb = grain(at * 27.0), fine = grain(at * 61.0 + 5.0);
        const float need = 0.10 + 0.52 * heap + 0.30 * crumb;
        const float lies = smoothstep(need - 0.10, need + 0.26, m.depth * 1.35) * (0.62 + 0.38 * fine);
        const float3 tone = m.pigment * (0.62 + 0.34 * heap + 0.22 * crumb);
        m.cover = lerp(m.cover, lies * saturate(a.y * 24.0), m.powder);
        m.through = lerp(m.through, 0.12, m.powder);
        m.own = lerp(m.own, tone, m.powder);
    }
    return m;
}
struct ResolveOut {
    float4 col : SV_Target0;
#if GORE_RT
    float4 gb : SV_Target1;
    float4 mat : SV_Target2;
#endif
};
ResolveOut PSResolve(FullVs i) {
    const int2 px = int2(i.pos.xy);
    const Film m = film_at(px);
    if (m.cover <= 0.002 && m.shade_ <= 0.004) discard;
    const float dep = load_depth(px);
    if (dep <= 0.0) discard;
    const float3 vp = view_at(px, dep), v = normalize(-vp);
    const float f = fog_at(vp.z);
    const float3 here = scene_colour.Load(int3(px, 0)).rgb;
    // light on this spot: the picture divided by the colour of the floor, over a few neighbours of the same surface
    float3 sum = 0.0, alb = 0.0; float weight = 0.0;
    const float reach = max(2.0, 5.0 * g_px.z);
    [unroll] for (int k = 0; k < 9; ++k) {
        static const int2 tap[9] = {int2(0,0), int2(1,0), int2(-1,0), int2(0,1), int2(0,-1), int2(1,1), int2(-1,-1), int2(1,-1), int2(-1,1)};
        const int2 t = clamp(px + int2(float2(tap[k]) * reach), int2(0, 0), int2(rt.xy) - 1);
        const float z = screen.z / max(load_depth(t), 1e-9);
        const float w = k == 0 ? 1.0 : saturate(1.0 - abs(z - vp.z) / (0.03 * vp.z)) * 0.8;
        const float3 c = scene_colour.Load(int3(t, 0)).rgb;
        sum += max(c - fogc.rgb * f, 0.0) * w;
#if GORE_RT
        const float4 a = scene_albedo.Load(int3(t, 0));
        alb += max(a.rgb, 0.02) * max(a.a, 0.05) * w;
#else
        alb += 0.40 * max(1.0 - f, 0.05) * w;
#endif
        weight += w;
    }
    const float3 lit = clamp(sum / max(alb, 1e-3), 0.0, 1.1);
    // (blood stays red under blue moonlight and in dim rooms; in the dark it goes dark)
    const float3 even = lerp((1.0).xxx, lit, 0.45) * smoothstep(0.0, 0.20, luma(lit));
    // relief of the liquid: its rim stands up, ripples and clots catch the light
    const float3 gn = depth_normal(px, vp);
    // (the surface of liquid that has run together is level: what lies deep does not show)
    #define LEVEL(o) ((1.0 - exp(-2.4 * acc0.Load(int3(px + o, 0)).y)) / 2.4)
    const float2 dh = float2(LEVEL(int2(1, 0)) - LEVEL(int2(-1, 0)), LEVEL(int2(0, 1)) - LEVEL(int2(0, -1))) * 0.5;
    const float world_px = vp.z / g_px.x;
    float3 tx = normalize(cross(gn, float3(0.0, 1.0, 0.0)) + 1e-6);     // screen right on the surface
    if (tx.x < 0.0) tx = -tx;
    float3 ty = cross(gn, tx); if (ty.y > 0.0) ty = -ty;                 // screen down on the surface
    // (thin spatter has next to no rim: with one, a fan of fine drops becomes a net of bright outlines)
    const float2 grad = clamp(dh * g_liquid.x / max(world_px, 1e-4), -1.6, 1.6) * (1.0 - 0.45 * m.dry) * smoothstep(0.02, 0.34, m.depth);
    const float up = dir_world(gn).y;
    // what lies deep sets while it dries: jelly lumps under a skin that buckles into folds (clot.py; a tile of one unit)
    const float2 cu = to_world(vp).xz, cx = ddx(cu), cy = ddy(cu);
    const float set_ = smoothstep(0.06, 0.50, m.dry) * saturate(m.depth * 3.2 - 0.30) * smoothstep(0.75, 0.92, up) * (1.0 - m.powder);
    float2 fold = 0.0; float lump = 1.0;
    [branch] if (set_ > 0.01) {
        const float e = 1.5 / 512.0;
        lump = tex_s.SampleGrad(s_wrap, cu, cx, cy).r;
        fold = (float2(tex_s.SampleGrad(s_wrap, cu + float2(e, 0.0), cx, cy).r, tex_s.SampleGrad(s_wrap, cu + float2(0.0, e), cx, cy).r) - lump) * (0.026 / e) * set_;
    }
    const float3 n = normalize(gn - tx * grad.x - ty * grad.y - dir_view(float3(fold.x, 0.0, fold.y)));
    float rough = lerp(0.12 + 0.12 * exp(-m.depth * 9.0), 0.68, saturate(m.dry * 1.15));     // a thin film follows the grain of the floor
    rough = max(rough, 0.42 * (1.0 - smoothstep(0.25, 0.75, up)));                           // on a wall or a body it runs off: wet, but no mirror
    rough = max(rough, 0.46 * set_);                                                         // the skin is dull
    rough = lerp(rough, 0.96, m.powder);
    const float3 film = m.own * lerp(even, lit, m.powder) * lerp(1.0, 0.55 + 0.75 * lump, set_);
    float3 floor_ = max(here - fogc.rgb * f, 0.0) * m.through;
    float3 c = floor_ + film * (1.0 - f) + m.pigment * m.glow * (1.0 - f);
    // wet highlight of the key light; the lamps and the room come from the ray-traced pass, or from here without it
    const float3 l = -normalize(light.xyz + float3(0.0, 1e-5, 0.0));
    const float key = shadeg.x * light.w / 255.0, bright = saturate(luma(lit) * 1.4);
    // (a level pool shows the lamp itself, a small spot; only rims, ripples and drops catch it over a wide angle)
    const float ripple = saturate((length(grad) + length(fold)) * 3.5 - 0.15) * (1.0 - m.powder);
    const float spot = smoothstep(0.9982, 0.9998, dot(reflect(-v, n), l)) * 0.22 * (1.0 - m.dry);
    // (only where the liquid stands deep: on fine spatter it would draw a net; traced reflections bring most of it themselves)
    const float glint = ggx(n, v, l, max(rough, 0.15)) * 1.7 * ripple * smoothstep(0.34, 0.80, m.depth);
#if GORE_RT
    float3 hl = (min(glint, 0.24) + spot) * key * bright;
#else
    float3 hl = (min(glint, 0.55) + spot) * key * bright;
#endif
    if (g_px.w > 0.0) {
        const float fres = 0.045 + 0.955 * (1.0 - rough) * pow(1.0 - saturate(dot(n, v)), 5.0);
        hl += surroundings(reflect(-v, n), rough, max(bright, 0.25)) * fres * g_px.w * 1.4 * saturate(1.1 - rough);
    }
    if (g_liquid.z > 0.5) {
        const int count = g_time.w > 0.5 ? (int)relight2.y : 0;
        for (int j = 0; j < count; ++j) {
            const float3 d = relight_lp[j].xyz - vp;
            const float dist = length(d), range = relight_lp[j].w;
            if (dist >= range || dist <= 1e-3) continue;
            float fall = saturate(1.0 - dist / range); fall *= fall;
            hl += relight_lc[j].rgb * fall * ggx(n, v, d / dist, max(rough, 0.15)) * 1.4;
        }
    }
    hl *= smoothstep(0.004, 0.035, luma(hl));      // glints, not a grey sheen over the whole pool
    c = enc(lin(c) + hl * g_liquid.y * (1.0 - f)) + fogc.rgb * f;
    ResolveOut o;
    const float3 res = lerp(here, saturate(c), m.cover) * (1.0 - m.shade_ * 0.62);
#if GORE_SAMPLES > 1
    o.col = float4(res, max(m.cover, saturate(m.shade_ * 40.0)));
#else
    o.col = float4(res, 1.0);
#endif
#if GORE_RT
    // a deep film is flat whatever the floor under it; a thin one follows its stones
    const float flat_ = m.cover * saturate(0.35 + m.depth * 2.6) * (1.0 - 0.7 * m.powder);
    o.gb = float4(oct_encode(n), 0.0, flat_);
    // Spilt liquid (24): its wet shine is traced (rt_shaders.hlsl PSComposite) and the ground mist thins over it (rt_fog.hlsl). A
    // number is not a colour: it is written whole or not at all, and the shine sets in with the cover instead.
    o.mat = float4(24.0 / 255.0, lerp(0.46, rough, smoothstep(0.30, 0.85, m.cover)), 0.0, m.cover > 0.30 && m.powder < 0.5 ? 1.0 : 0.0);
#endif
    return o;
}
#if GORE_RT
struct AlbedoOut { float4 add : SV_Target0; float4 mul : SV_Target1; };
AlbedoOut PSResolveAlbedo(FullVs i) {
    const Film m = film_at(int2(i.pos.xy));
    if (m.cover <= 0.002) discard;
    AlbedoOut o;
    const float top = max(m.own.r, max(m.own.g, max(m.own.b, 1e-3)));
    o.add = float4(m.own * lerp(m.own / top * 0.12, (1.0).xxx, m.powder) * m.cover, 0.0);     // lamps light a liquid far less than a painted floor: nearly all of it goes in
    o.mul = float4(lerp(1.0, m.through, m.cover), 1.0);
    return o;
}
#endif
)HLSL";

} // namespace gdl::scene_render
