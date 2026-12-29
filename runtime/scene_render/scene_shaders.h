#pragma once
// HLSL for the scene renderer (compiled at start with D3DCompile).
//
// The pixel pipeline follows tools/scene_export/preview.py (colour_path, fog_factor, the integer
// 5-6-5 blend) which in turn follows MAME voodoo_render.cpp; runtime/gpu/voodoo_shader.h of the
// gpu agent implements the complete Voodoo register model for screen-space triangles and was
// read for the exact-path idea (destination read from a copy, integer blend, dithered store).
// Nothing here is shared with it at build time.

namespace gdl::scene_render {

inline const char* const kSceneShader = R"HLSL(
#ifdef GDL_RT_SOLID_WORLD
#define GDL_SOLID_OPAQUE 1
#define GDL_NO_PARALLAX 1
#define GDL_NO_WEATHERING 1
#define GDL_NO_CHAR 1
#endif
#ifdef GDL_RT_SOLID_POM
#define GDL_SOLID_OPAQUE 1
#define GDL_NO_CHAR 1
#endif
#if defined(GDL_FLUID_LAVA) || defined(GDL_FLUID_ICE) || defined(GDL_FLUID_MISC)
#define GDL_NO_WEATHERING 1
#define GDL_NO_CHAR 1
#endif
#if defined(GDL_SLIME) || defined(GDL_WATER_PASS)
#define GDL_NO_PARALLAX 1
#define GDL_NO_WEATHERING 1
#define GDL_NO_CHAR 1
#endif
cbuffer Draw : register(b0) {
    float4 mv0, mv1, mv2;        // model-view rows: view.k = dot(mvK, float4(pos, 1))
    float4 pmv0, pmv1, pmv2;     // model-view of the previous displayed frame
    float4 c0, c1;               // Voodoo colour 0 / colour 1 (rgba)
    float4 tint;                 // iterated rgb (white except particles), a = brightness (node +0xE)
    float4 uvs;                  // base uv scale xy, light-map uv scale zw
    uint fbz; uint flags; float atest; uint shademode;
    uint blend_src; uint blend_dst; float xoff; float zbias;   // zbias: Voodoo depth bias in 16-bit W-buffer units
    float4 uvx;                  // texture scroll: uv' = uv * xy + zw (Glide units)
    uint rtclass; uint rtpad0, rtpad1, rtpad2;   // ray-traced lighting surface class: 0 none, 1 light-mapped, 2 lit, 3 pre-lit
    float4 rtmaterial;           // material class, roughness, metallic, emission
    float4 particle;             // element, energy, deterministic seed, authored motion strength
    float4 stain_sphere[8], stain_pigment[8];
    float4 matmap;               // authored material maps: map mask (1 normal, 2 rough/metal, 4 height/emissive, 8 albedo; x / 16 = top levels the pack left off the height map), normal strength, emissive gain, height scale
    float4 mattint;              // authored material maps: rgb albedo tint, a = roughness bias
    float4 relief;               // surface relief: strength (0 = none), depth (fraction of a texture tile), max steps, packed flags
    float4 summon_origin;        // summoning: floor point of a materialising creature (view space), w = 1 / height
    float4 summon_up;            // summoning: world up in view space, w = noise frequency
    float4 spfx;                 // special_fx L1 (special_fx/spfx_core.h): emissive gain (0 = off), soft-fade length, hot threshold; w = 1: 2D-layer HD HUD art (no DAC table)
    float4 slime0, slime1, slime2, slime3, slime4, slime5, slime6, slime7, slime8;   // living slime card (scene_slime_shaders.h; rtpad2 bit 21)
    uint place_mul; float place_foot; float place_inv; float place_share;            // place light of a prop (scene_prop_light.h; 0 = none)
};
cbuffer Frame : register(b1) {
    float4 fogc;                 // fog colour rgb, a = 1: signed fog (can darken)
    float4 viewp;                // xscale, yscale, xcenter, ycenter
    float4 viewp_prev;
    float4 screen;               // game width, game height (384), near, snap (1 = 1/8 pixel)
    float4 rt;                   // target width, height, exact 5-6-5 (1), 2D layer through the DAC table (1)
    float4 light;                // light vector xyz, intensity
    float4 shadeg;               // lit scale, lit offset, pre-lit scale, pre-lit offset
    float4 fogt[16];             // fog table, 64 entries 0..255
    float4 gam[25];              // DAC gamma: 3 tables of 33 entries (r, g, b), 0..255
    float4 jit;                  // projection jitter in NDC (x, y); zw unused
    float4 smokep;               // arcade pixels per target pixel (x, y); z = SmokeUpsample; w = 1: blend bias of the 5-6-5 path
    float4 lo;                   // arcade-grid smoke targets: width, height, 1 / width, 1 / height
    float4 finish;               // DOF enabled, title camera weight (title_camera.h), focal plane, particle quality
    float4 atmosphere;           // mist enabled, floor Y, themed lighting, reserved
    float4 atmosphere_tint;
    float4 world_x, world_y, world_z;
    float4 visual;               // PBR mode, derived texture detail, enhanced transparency, environment lighting
    float4 performance;          // adaptive sample scale, reserved
    float4 bloom;                // emissive bloom: strength (0 = off), reserved
    float4 lava_n;               // lava volumes: count, glow on the surroundings, - (scene_fluids.inl)
    float4 lava_box[16];         // lo.x, lo.z, hi.x, hi.z (world)
    float4 lava_top[4];          // top y, four to a row
    float4 ocean_h;              // ocean water: horizon colour of the level's sky
    float4 ocean_z;              // ocean water: zenith colour of the level's sky
    float4 ocean_sun;            // ocean water: world direction towards the authored sun, strength
    float4 sspawn_n;             // slime spawners (scene_slime_spawner_shaders.h): floor glows, clock offset, debug, -
    float4 sspawn[16];           // per floor glow: world base xyz + radius, glow rgb x strength + health
    float4 slime_n;              // living slimes (scene_slime_shaders.h): glow count, strength, reach, -
    float4 slime_glow[12];       // living slimes: view position of the glow, packed 8-bit rgb
    float4 slime_m;              // living slimes: trail groups, splats, clock (s), -
    float4 slime_foot[12];       // living slimes: world floor centre + goo radius (same order as slime_glow)
    float4 slime_trail[48];      // living slimes: 6 trails x 8 world points, w = 8 x width code + age; w < 0 unused
    float4 slime_trail_b[6];     // living slimes: world bounding sphere of each trail
    float4 slime_splat[8];       // goo splats (death, broken generator): world centre + radius
    float4 slime_splat_p[8];     // goo splats: age (s), seed, kind (0 slime, 1 generator), packed 8-bit rgb
    float4 relight0, relight1, relight2, relight_lp[8], relight_lc[8];   // lighting mood (scene_relight.h)
    float4 water_n;              // projected water caustics: count, strength, realm, -
    float4 water_box[8];         // lo.x, lo.z, hi.x, hi.z (world)
    float4 water_top[2];         // top y, four to a row
    float4 dyn_wx;               // dynamic weather: rain_ripples, wall_rivulets, wetness_boost, lightning_flash
    float4 dyn_wx2;              // dynamic weather: kind, snow_drift, sand_veil, intensity
    float4 storm_wind;           // world XZ velocity, local gust, quality
    float4 ripple_grid;          // 2D interactive ripple/trail grid: origin_x, origin_z, 1 / span, active (0/1)
    float4 sight[4];
    float4 weather[6];           // surface weathering (scene_weathering.h fill_frame): amounts, tints, baked-light range, floor map
    float4 shelter_pad[15];      // c241..255, keep the shelter map at c256
)HLSL"
#include "scene_shelter_shader.inl"
R"HLSL(
// Soften the edge of the wet film on the open side only. Filtering the
// heights themselves would let water through a thin roof or raised deck.
float wx_surface_exposure(float3 wp) {
    if (!wx_exposed(wp)) return 0.0;
    const float2 q = frac((wp.xz - wx_grid.xy) * wx_grid.z) - 0.5;
    const float2 step_xz = (step(0.0, q) * 2.0 - 1.0) / wx_grid.z;
    const float2 near_edge = smoothstep(0.0, 0.5, abs(q));
    const float3 dx = float3(step_xz.x, 0.0, 0.0), dz = float3(0.0, 0.0, step_xz.y);
    const float nx = wx_exposed(wp + dx) ? 1.0 : 0.0;
    const float nz = wx_exposed(wp + dz) ? 1.0 : 0.0;
    const float corner = wx_exposed(wp + dx + dz) ? nx * nz : 0.0;
    return lerp(lerp(1.0, nx, near_edge.x), lerp(nz, corner, near_edge.x), near_edge.y);
}
static const uint F_TEX0 = 1, F_TEX1 = 2, F_FOG = 4, F_AFFINE = 8, F_CLAMP_S0 = 16, F_CLAMP_T0 = 32,
                  F_CLAMP_S1 = 64, F_CLAMP_T1 = 128, F_A2C = 256, F_SCREEN = 512, F_FOG_ON = 1024,
                  F_EXACT = 2048,   // this draw goes through the exact 5-6-5 path (arcade-grid smoke pass)
                  F_NOJIT = 4096,   // screen draw into a 2D layer of its own: no projection jitter
                  F_PARTICLE = 8192, F_HOST_GLOW = 16384, F_GLOW_CARD = 32768, F_TEX0_POINT = 65536, F_WORLD_FAN = 131072, F_DEATH_CUTOUT = 262144,
                  F_WATER = 524288,   // a water surface for the deferred water pass (PSWater): no blending, no colour change
                  F_SOFT = 1048576,   // translucent light shaft: fades out where it meets the scene (the depth copy is in t3, scene_renderer.cpp soft_shaft)
                  F_ALPHA_MASK1 = 2097152,   // tex1 is the second texture of a two-texture item (scene_renderer.cpp combine_words)
                  F_ENV1 = 4194304;          // environment map of the view-space normal (env_coords): tex1 with F_ALPHA_MASK1, else tex0 (tex_sel == -3)
// bits 23..24 of flags: 0 alpha mask (modes 9/10), 1 detail blend (0/1/3/4), 2 TMU0 over TMU1 (2/5), 3 TMU1 only (6/7);
// bits 25..31: the item's parameter / 2
uint comb_kind() { return (flags >> 23) & 3u; }
float comb_param() { const uint p = flags >> 25; return p == 0u ? 0.0 : (float(p * 2u + 1u) / 255.0); }

Texture2D tex0 : register(t0);
Texture2D tex1 : register(t1);
Texture2D dsttex : register(t2);
// Authored material maps of the draw texture (runtime/scene_render/material_pack.h). Four consecutive descriptors; a draw
// without maps binds neutral ones and has matmap.x = 0.
Texture2D mat_n : register(t3);      // rg = tangent-space normal x = -dh/du, y = -dh/dv (v grows down the image rows)
Texture2D mat_rm : register(t4);     // r = roughness, g = metallic
Texture2D mat_he : register(t5);     // r = height (1 = towards the viewer), g = emissive mask
Texture2D mat_al : register(t6);     // rgb = albedo override, a = its weight
Texture2D ripple_map : register(t7); // 2D sliding-grid interactive water ripples (RG) + footprints (B) + wake foam (A)
SamplerState s_ww : register(s0);
SamplerState s_cw : register(s1);
SamplerState s_wc : register(s2);
SamplerState s_cc : register(s3);

struct VsIn {
    float3 pos : POSITION;       // object space; F_SCREEN: sx, sy (game pixels, y up), 1/w
    float2 uv : TEXCOORD0;
    float2 uv2 : TEXCOORD1;      // light-map uv; F_SCREEN: previous sx, sy
    float3 nrm : NORMAL;         // F_SCREEN: iterated rgb
    float shade : TEXCOORD2;     // pre-lit shade 0..255 or -1; F_SCREEN: iterated alpha 0..1
    float3 was : POSITION1;      // fitted heroes: the vertex in the previous picture (scene_hero.inl); else not bound
};
struct VsOut {
    float3 local_pos : TEXCOORD7;
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float2 uv2 : TEXCOORD1;
    noperspective float2 uvn : TEXCOORD2;
    float4 col : COLOR0;         // iterated rgb, iterated alpha (= shade for objects)
    float4 cur : TEXCOORD3;      // clip position of this frame
    float4 prv : TEXCOORD4;      // clip position of the previous displayed frame
    float4 nv : TEXCOORD5;       // ray-traced lighting: view-space normal (as rotated, unnormalised), direct shade term / 255
    float4 vp : TEXCOORD6;       // ray-traced lighting: view position, ambient shade term / 255
    float3 lmg : COLOR1;         // what the light map is multiplied with: evens out the light baked plate by plate (scene/mesh_round.h)
};

static float g_stain_mul = 1.0;
static float3 g_stain_add = float3(0.0, 0.0, 0.0);
float3 apply_gore_stains(float3 c, VsOut i) {
    g_stain_mul = 1.0;
    g_stain_add = float3(0.0, 0.0, 0.0);
    [branch] if (!(flags & (F_SCREEN | F_EXACT)) && (rtpad2 & 1u) != 0u) {
        // Stable object-space multi-scale splatter with gravity drips and wet glossy clearcoat.
        const float nv_len = length(i.nv.xyz);
        const float3 N = nv_len > 1e-4 ? (i.nv.xyz / nv_len) : float3(0.0, 1.0, 0.0);
        const float3 V = normalize(-i.vp.xyz + float3(0.0, 0.0, 1e-4));
        const float3 H = normalize(float3(0.24, 0.86, -0.45) + V);
        const float wet_spec = pow(saturate(dot(N, H)), 26.0);
        float m = 1.0;
        float3 a = float3(0.0, 0.0, 0.0);
        [loop] for (uint s = 0; s < 8; ++s) {
            if (stain_pigment[s].a <= 0.001 || stain_sphere[s].w <= 0.0) continue;
            float3 delta = i.local_pos - stain_sphere[s].xyz;
            float radius = stain_sphere[s].w;
            // Stretch reach slightly downward for natural gravity runs on walls and torsos
            float3 d_ell = float3(delta.x, delta.y < 0.0 ? delta.y * 0.72 : delta.y, delta.z);
            float falloff = saturate(1.0 - dot(d_ell, d_ell) / (radius * radius));
            if (falloff <= 0.0) continue;
            // Layer 1: heavy organic splash blobs stretched vertically into drips
            float3 q1 = float3(delta.x, delta.y * 0.56, delta.z) / radius * 2.0 + float(s) * 1.73;
            q1 += 0.26 * sin(q1.yzx * 2.2 + cos(q1.zxy * 1.8));
            float3 b1 = frac(q1) - 0.5;
            float3 c1 = floor(q1);
            float v1 = frac(dot(frac(c1 * float3(0.1031, 0.11369, 0.13787)), float3(17.1, 31.7, 11.3)));
            float blobs = (1.0 - smoothstep(0.08, 0.22, dot(b1, b1))) * smoothstep(0.12, 0.50, v1);
            // Layer 2: fine high-velocity satellite spray droplets around the splash
            float3 q2 = delta / radius * 5.0 + float(s) * 3.19;
            q2 += 0.18 * sin(q2.zxy * 2.7);
            float3 b2 = frac(q2) - 0.5;
            float3 c2 = floor(q2);
            float v2 = frac(dot(frac(c2 * float3(0.13787, 0.1031, 0.11369)), float3(23.7, 13.1, 29.3)));
            float spray = (1.0 - smoothstep(0.03, 0.11, dot(b2, b2))) * smoothstep(0.42, 0.78, v2);
            float coverage = saturate(blobs + spray * 0.75);
            float ink = saturate(coverage * pow(falloff, 0.75) * stain_pigment[s].a * 1.15);
            float3 pigment = stain_pigment[s].rgb * (0.55 + saturate(i.col.a) * 0.45);
            // Deepen thick center of splash, add crisp wet meniscus glint (exact affine composition c -> c * ms + as)
            float glint = wet_spec * ink * (0.28 + 0.22 * blobs);
            float ms = 1.0 - 0.80 * ink;
            float3 as_ = pigment * ((0.95 - 0.22 * blobs * falloff) * ink) + float3(glint, glint * 0.72, glint * 0.72);
            m *= ms;
            a = a * ms + as_;
        }
        g_stain_mul = m;
        g_stain_add = a;
        c = c * m + a;
    }
    return c;
}

float4 project(float3 v, float4 vp, bool snap) {
    // sx = x/z * xscale + xcenter (game pixels, y up); ndc = s / size * 2 - 1; clip.w = z;
    // depth is reverse-Z: z_ndc = near / z.
    float sxz = v.x * vp.x + vp.z * v.z, syz = v.y * vp.y + vp.w * v.z;
    if (snap && v.z > screen.z) {
        sxz = round(sxz / v.z * 8.0) / 8.0 * v.z;
        syz = round(syz / v.z * 8.0) / 8.0 * v.z;
    }
    return float4(sxz * 2.0 / screen.x - v.z, syz * 2.0 / screen.y - v.z, screen.z, v.z);
}

VsOut VS(VsIn i) {
    VsOut o;
    o.lmg = 1.0;
    if (shademode == 0u && i.shade >= 0.0) { const uint g = (uint)i.shade; o.lmg = exp2((float3(g & 255u, (g >> 8u) & 255u, g >> 16u) - 128.0) / 64.0); }
    o.local_pos = i.pos;
    if (flags & F_WORLD_FAN) {
        // Keep homogeneous positions so the rasterizer clips each triangle at the near plane.
        o.cur = project(i.pos, viewp, false);
        o.prv = i.nrm.z >= screen.z ? project(i.nrm, viewp_prev, false) : o.cur;
        o.pos = o.cur;
        if (zbias != 0.0 && i.pos.z >= screen.z) {
            float dz = zbias * exp2(floor(log2(i.pos.z))) / 4096.0;
            o.pos.z = screen.z * i.pos.z / max(i.pos.z + dz, 1e-3);
        }
        if (!(flags & F_EXACT)) o.pos.xy += jit.xy * o.pos.w;
        o.uv = i.uv; o.uvn = i.uv; o.uv2 = 0;
        o.col = 1; o.nv = 0; o.vp = 0;
        return o;
    }
    if (flags & F_SCREEN) {
        float z = 1.0 / max(i.pos.z, 1e-9);
        float zn = min(screen.z * i.pos.z, 1.0);
        float2 n = float2((i.pos.x + xoff) * 2.0 / screen.x - 1.0, i.pos.y * 2.0 / screen.y - 1.0);
        float2 np = float2((i.uv2.x + xoff) * 2.0 / screen.x - 1.0, i.uv2.y * 2.0 / screen.y - 1.0);
        o.pos = float4(n * z, zn * z, z);
        o.cur = o.pos;
        o.prv = float4(np * z, zn * z, z);
        o.uv = i.uv; o.uvn = i.uv; o.uv2 = float2(0, 0);
        o.col = float4(i.nrm, i.shade);
        if ((flags & F_PARTICLE) && finish.w > 0.5) {
            // enhanced particles: alpha + 2 * ring slot (scene_renderer.cpp); the slot seeds the decorative copies
            const float slot = floor(i.shade * 0.5);
            o.col.a = i.shade - 2.0 * slot;
            o.uv2 = float2(slot, 0.0);
        }
        o.nv = float4(0, 0, 0, 0); o.vp = float4(0, 0, (flags & F_SOFT) ? z : 0.0, 0);   // soft screen sprites (realm hub fog/rays) fade on the view depth
        if (!(flags & (F_EXACT | F_NOJIT))) o.pos.xy += jit.xy * o.pos.w;
        return o;
    }
    float3 lpos = i.pos;
    // Subtle joint-pinned vertex cloth/cape/hair breeze sway on Ultra characters (pinned at local_r <= 0.18 so joints never crack)
    if (!(flags & F_EXACT) && (rtpad0 & 33554432u) != 0u && (shademode == 1u || shademode == 3u)) {
        const float lr = length(lpos.xz);
        const float hang = smoothstep(0.20, 0.78, lr) * (1.0 - smoothstep(1.8, 3.2, lr));
        const float wind = 0.0085 + dyn_wx2.w * 0.011;
        const float ph = visual.w * 3.6 + lpos.y * 4.8 + lpos.x * 2.9 + lpos.z * 2.3;
        lpos.x += sin(ph) * wind * hang;
        lpos.z += cos(ph * 0.87 + 1.1) * wind * 0.85 * hang;
    }
    float4 p = float4(lpos, 1.0);
    float3 v = float3(dot(mv0, p), dot(mv1, p), dot(mv2, p));
    // A fitted hero's vertices are in world space: body, cloth and hair move by themselves, not with a matrix.
    const float4 q = (shademode >= 5u && shademode <= 8u) ? float4(i.was, 1.0) : p;
    float3 pv = float3(dot(pmv0, q), dot(pmv1, q), dot(pmv2, q));
    o.pos = project(v, viewp, screen.w > 0.5);
    o.cur = o.pos;
    o.prv = project(pv, viewp_prev, false);
    if (zbias != 0.0) {
        // grDepthBiasLevel: the bias is added to the 16-bit W-buffer value (4.12 float of W), so one
        // unit is 2^exponent / 4096 of view depth; negative = towards the viewer
        float zz = max(v.z, screen.z);
        float dz = zbias * exp2(floor(log2(zz))) / 4096.0;
        o.pos.z = screen.z * v.z / max(v.z + dz, 1e-3);
    }
    o.uv = (i.uv * uvx.xy + uvx.zw) * uvs.xy; o.uvn = o.uv; o.uv2 = ((flags & F_ALPHA_MASK1) ? i.uv : i.uv2) * uvs.zw;
    // shade (object_shades in preview.py; formulas from MBDrawObject / the mesh vertex routines)
    float sh = 255.0;
    float bright = tint.a;
    float3 rn = float3(dot(mv0.xyz, i.nrm), dot(mv1.xyz, i.nrm), dot(mv2.xyz, i.nrm));
    if (flags & F_ENV1) {
        // env_coords (mb_draw_shade.c) / MBXformVertsLitEnv (tree_xform.c):
        // u = 210 + 56 x, v = 100 - 166 y of the normalised view-space normal, Glide units
        const float l2 = dot(rn, rn);
        const float inv = l2 < 1e-4 ? 0.0 : rsqrt(l2);
        const float2 euv = float2(210.0 + 56.0 * rn.x * inv, 100.0 - 166.0 * rn.y * inv);
        if (flags & F_ALPHA_MASK1) {
            o.uv2 = euv * uvs.zw;
        } else if (!(flags & F_HOST_GLOW)) {
            o.uv = euv * uvs.xy;
            o.uvn = o.uv;
        }
    }
    float sh_direct = 0.0;
    if (shademode == 1 || shademode == 3) {
        float3 r = rn;
        float d;
        if (shademode == 1) d = r.x * light.x + r.y * light.y - r.z * light.z;
        else { float l = length(r); d = -dot(r, light.xyz) / (l > 0 ? l : 1.0); }
        sh_direct = max(0.0, d) * shadeg.x * light.w;
        sh = sh_direct + shadeg.y + bright;
    } else if (shademode == 2) {
        sh = shadeg.w + bright + shadeg.z * (1.0 - i.shade / 255.0);
    } else if (shademode == 4) {
        sh = i.shade * shadeg.z / 255.0 + shadeg.w + bright;
    }
    o.col = float4(tint.rgb, saturate(sh / 255.0));
    // Native skinned heroes carry material tint and a paint mask instead of a second UV.
    if (shademode >= 5u && shademode <= 8u) {
        float3 normal = rn * rsqrt(max(1.e-8, dot(rn,rn)));
        sh_direct = saturate(-dot(normal,light.xyz)) * 152.0;
        sh = clamp(105.0 + sh_direct + bright, 32.0, 306.0);
        float cavity=floor(i.shade/32.);
        o.col = float4(i.uv2, i.shade-32.*cavity, sh / 255.0);
        float crystal=floor(cavity/16.);
        o.uv2 = float2(.1*(cavity-16.*crystal),crystal/15.);
    }
    o.nv = float4(rn, sh_direct / 255.0);
    o.vp = float4(v, (sh - sh_direct) / 255.0);
    o.pos.xy += jit.xy * o.pos.w;     // sub-pixel jitter; cur / prv stay unjittered
    return o;
}

// ---- surface relief, shared by the displacement and the parallax. Both are measured on the screen, so the relief follows the
// right-stick dolly zoom, the field of view and the resolution, and the two trade places without a visible step.
float relief_focal_px() { return abs(viewp.x) * rt.x / screen.x; }       // pixels per unit of (length / distance)
// Displacement fades out over this view distance; scene_renderer.cpp picks the batches with the same far end (kReliefDispFar).
float2 relief_disp_range(bool ultra_disp) { return ultra_disp ? float2(50.0, 100.0) : float2(40.0, 80.0); }
float relief_disp_weight(float z, bool ultra_disp) {
    const float2 r = relief_disp_range(ultra_disp);
    return 1.0 - smoothstep(r.x, r.y, z);
}
// Depth of the relief as a fraction of the tile. The authored depth is a share of the tile, and tiles are from one to dozens of
// units long: a soft limit in world units keeps the gravel of a huge tile from standing as high as a hero's knee.
float relief_depth(float tile) { return relief.y / (1.0 + relief.y * tile * 1.5); }      // never more than 2/3 unit (a hero is about 2.5)

#ifdef GDL_DISPLACE
// ---- true displacement of close architecture (parallax_relief = high): hardware tessellation of the drawn triangle, the
// vertices moved along the face normal by the authored height map. The border of every patch keeps weight 0, so the original
// edges, the neighbouring patches and the texture seams stay watertight; the tessellation factor follows the size of the edge
// on the screen, so far or small triangles stay as they are. Only draws the host marks (relief.w bit 8) take this path.
struct PatchTess {
    float edge[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
    float3 n : PATCH_N;
    float tile : PATCH_TILE;
    float h_lod : PATCH_HLOD;
};
bool patch_ndc_culled(float4 c0, float4 c1, float4 c2) {
    if (c0.w <= 0.0 && c1.w <= 0.0 && c2.w <= 0.0) return true;
    if (c0.w > 0.0 && c1.w > 0.0 && c2.w > 0.0) {
        const float lim = 1.15;
        if ((c0.x < -lim * c0.w && c1.x < -lim * c1.w && c2.x < -lim * c2.w) ||
            (c0.x >  lim * c0.w && c1.x >  lim * c1.w && c2.x >  lim * c2.w) ||
            (c0.y < -lim * c0.w && c1.y < -lim * c1.w && c2.y < -lim * c2.w) ||
            (c0.y >  lim * c0.w && c1.y >  lim * c1.w && c2.y >  lim * c2.w)) return true;
    }
    return false;
}
// pixels of an edge of this length seen head-on at its closest point to the eye: no jump while the camera dollies, turns or lets
// the edge pass behind the near plane. Symmetric in a and b, so both patches of a shared edge get the same factor.
float disp_edge_pixels(float3 a, float3 b) {
    const float3 ab = a - b;
    const float len = length(ab);
    const float ends = min(length(a), length(b));
    const float dist = (dot(a, ab) > 0.0 && dot(b, ab) < 0.0) ? length(cross(a, b)) / max(len, 1e-6) : ends;
    return len * relief_focal_px() / max(dist, screen.z);
}
PatchTess HSPatch(InputPatch<VsOut, 3> p) {
    PatchTess t = (PatchTess)0;
    if (patch_ndc_culled(p[0].cur, p[1].cur, p[2].cur)) return t;
    const uint rbits = (uint)(relief.w + 0.5);
    const float max_factor = float((rbits >> 9) & 15u);
    const bool ultra_disp = (rbits & 8192u) != 0u;
    const float near_w = min(p[0].cur.w, min(p[1].cur.w, p[2].cur.w));
    const bool usable = near_w < relief_disp_range(ultra_disp).y;     // a patch that reaches behind the camera keeps its relief
    if (!usable) {
        t.edge[0] = t.edge[1] = t.edge[2] = t.inside = 1.0;
        return t;
    }
    const float e0 = disp_edge_pixels(p[1].vp.xyz, p[2].vp.xyz), e1 = disp_edge_pixels(p[2].vp.xyz, p[0].vp.xyz), e2 = disp_edge_pixels(p[0].vp.xyz, p[1].vp.xyz);
    const float px_step = ultra_disp ? 13.5 : 20.0;
    t.edge[0] = clamp(e0 / px_step, 1.0, max_factor);
    t.edge[1] = clamp(e1 / px_step, 1.0, max_factor);
    t.edge[2] = clamp(e2 / px_step, 1.0, max_factor);
    t.inside = (t.edge[0] + t.edge[1] + t.edge[2]) * (1.0 / 3.0);
    const float3 e1v = p[1].vp.xyz - p[0].vp.xyz, e2v = p[2].vp.xyz - p[0].vp.xyz;
    float3 n = cross(e1v, e2v);
    const float area = 0.5 * length(n);
    const float2 u1 = p[1].uv - p[0].uv, u2 = p[2].uv - p[0].uv;
    const float uv_area = 0.5 * abs(u1.x * u2.y - u1.y * u2.x);
    if (area > 1e-8 && uv_area > 1e-10 && relief.x > 0.0) {
        n /= 2.0 * area;
        if (dot(n, -p[0].vp.xyz) < 0.0) n = -n;
        t.n = n;
        t.tile = sqrt(area / uv_area);                       // length of one texture tile
        // The height is read at the mip whose texel matches the spacing of the tessellated vertices. Read finer than that
        // (it used to be a fixed 0.65 / 1.0) every vertex took an unrelated height, and the ring of vertices beside each
        // pinned patch border alternated up and down: saw teeth and stair steps along every edge and silhouette.
        uint he_w, he_h; mat_he.GetDimensions(he_w, he_h);
        const float uv_span = max(length(u1), max(length(u2), length(u2 - u1)));
        const float seg = max(min(t.inside, min(t.edge[0], min(t.edge[1], t.edge[2]))), 1.0);
        // he_skip: top levels the pack left off the height map (material_pack.h height_lod_bias). The level numbers
        // below are those of the full chain, so the same stored level is read whatever the pack left out.
        const float he_skip = float(((uint)(matmap.x + 0.5)) >> 4);
        const float vertex_texels = uv_span * float(max(he_w, he_h)) * exp2(he_skip) / seg;
        t.h_lod = max(max(log2(max(vertex_texels, 1.0)) + 0.5, ultra_disp ? 0.65 : 1.0) - he_skip, 0.0);
    }
    return t;
}
[domain("tri")] [partitioning("fractional_even")] [outputtopology("triangle_cw")] [outputcontrolpoints(3)] [patchconstantfunc("HSPatch")]
VsOut HS(InputPatch<VsOut, 3> p, uint id : SV_OutputControlPointID) { return p[id]; }

[domain("tri")]
VsOut DS(PatchTess t, float3 b : SV_DomainLocation, const OutputPatch<VsOut, 3> p) {
    VsOut o;
    o.local_pos = p[0].local_pos * b.x + p[1].local_pos * b.y + p[2].local_pos * b.z;
    o.uv = p[0].uv * b.x + p[1].uv * b.y + p[2].uv * b.z;
    o.uv2 = p[0].uv2 * b.x + p[1].uv2 * b.y + p[2].uv2 * b.z;
    o.uvn = p[0].uvn * b.x + p[1].uvn * b.y + p[2].uvn * b.z;
    o.col = p[0].col * b.x + p[1].col * b.y + p[2].col * b.z;
    o.cur = p[0].cur * b.x + p[1].cur * b.y + p[2].cur * b.z;
    o.prv = p[0].prv * b.x + p[1].prv * b.y + p[2].prv * b.z;
    o.nv = p[0].nv * b.x + p[1].nv * b.y + p[2].nv * b.z;
    o.vp = p[0].vp * b.x + p[1].vp * b.y + p[2].vp * b.z;
    o.lmg = p[0].lmg * b.x + p[1].lmg * b.y + p[2].lmg * b.z;
    if (t.tile > 0.0) {
        const bool ultra_disp = ((uint)(relief.w + 0.5) & 8192u) != 0u;
        const float border = smoothstep(0.0, ultra_disp ? 0.12 : 0.16, min(b.x, min(b.y, b.z)));
        const float w_disp = border * relief_disp_weight(o.vp.z, ultra_disp);
        if (w_disp > 0.0) {
            const float h = mat_he.SampleLevel(s_ww, o.uv, t.h_lod).r;   // 1 = towards the viewer
            const float depth = (h - 0.5) * relief_depth(t.tile) * (ultra_disp ? 0.65 : 0.55) * t.tile * relief.x * w_disp;
            const float3 moved = o.vp.xyz + t.n * depth;
            const float4 cur_new = project(moved, viewp, screen.w > 0.5);
            o.prv += cur_new - o.cur;
            o.cur = cur_new;
            o.vp.xyz = moved;
        }
    }
    // Every patch gets the vertex shader's depth bias and sub-pixel jitter, displaced or not: a patch that skipped them (degenerate
    // uv) sat a fraction of a pixel off its jittered neighbours, and the hairline gap showed the horizon fill behind it.
    o.pos = o.cur;
    if (zbias != 0.0) {
        const float zz = max(o.vp.z, screen.z);
        const float dz = zbias * exp2(floor(log2(zz))) / 4096.0;
        o.pos.z = screen.z * o.vp.z / max(o.vp.z + dz, 1e-3);
    }
    o.pos.xy += jit.xy * o.pos.w;
    return o;
}
#endif

#ifdef GDL_PN_TESS
// ---- adaptive GPU Vlachos Curved PN-Triangle tessellation (geometry_detail = 3 / ultra): rounds low-poly hero, monster,
// boss and prop silhouettes smoothly in view space with quadratic normal interpolation while keeping hard creases watertight.
struct PnPatchTess {
    float edge[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
    float3 b210 : PN_POS0;
    float3 b120 : PN_POS1;
    float3 b021 : PN_POS2;
    float3 b012 : PN_POS3;
    float3 b102 : PN_POS4;
    float3 b201 : PN_POS5;
    float4 b111 : PN_POS6;   // xyz = b111, w = 1 when PN surface is active
    float3 n0 : PN_NRM0;
    float3 n1 : PN_NRM1;
    float3 n2 : PN_NRM2;
    float3 n01 : PN_NRM3;
    float3 n12 : PN_NRM4;
    float3 n20 : PN_NRM5;
};
bool pn_ndc_culled(float4 c0, float4 c1, float4 c2) {
    if (c0.w <= 0.0 && c1.w <= 0.0 && c2.w <= 0.0) return true;
    if (c0.w > 0.0 && c1.w > 0.0 && c2.w > 0.0) {
        const float lim = 1.15;
        if ((c0.x < -lim * c0.w && c1.x < -lim * c1.w && c2.x < -lim * c2.w) ||
            (c0.x >  lim * c0.w && c1.x >  lim * c1.w && c2.x >  lim * c2.w) ||
            (c0.y < -lim * c0.w && c1.y < -lim * c1.w && c2.y < -lim * c2.w) ||
            (c0.y >  lim * c0.w && c1.y >  lim * c1.w && c2.y >  lim * c2.w)) return true;
    }
    return false;
}
float pn_edge_pixels(float4 a, float4 b) {
    const float2 pa = a.xy / max(a.w, 1e-3), pb = b.xy / max(b.w, 1e-3);
    return length((pa - pb) * 0.5 * rt.xy);
}
float pn_edge_weight(float3 na, float3 nb) {
    const float d = dot(na, nb);
    return smoothstep(0.25, 0.65, d) * smoothstep(0.9985, 0.985, d);
}
float3 pn_safe_norm(float3 v) {
    const float l2 = dot(v, v);
    return l2 > 1e-6 ? v * rsqrt(l2) : float3(0.0, 0.0, 1.0);
}
float3 pn_ctrl_offset(float3 pa, float3 na, float3 pb, float w_edge, float dfade) {
    const float3 d = pb - pa;
    const float elen = length(d);
    float3 off = -dot(d, na) * na * (0.72 * w_edge * dfade * (1.0 / 3.0));
    const float olen = length(off);
    const float cap = 0.14 * elen;
    if (olen > cap && olen > 1e-6) off *= cap / olen;
    return off;
}
PnPatchTess HSPNPatch(InputPatch<VsOut, 3> p) {
    PnPatchTess t = (PnPatchTess)0;
    if (pn_ndc_culled(p[0].cur, p[1].cur, p[2].cur)) return t;
    const float near_w = min(p[0].cur.w, min(p[1].cur.w, p[2].cur.w));
    const float dfade = 1.0 - smoothstep(42.0, 76.0, near_w);
    const float l0 = dot(p[0].nv.xyz, p[0].nv.xyz), l1 = dot(p[1].nv.xyz, p[1].nv.xyz), l2 = dot(p[2].nv.xyz, p[2].nv.xyz);
    const bool usable = near_w > screen.z * 1.5 && dfade > 0.01 && l0 > 1e-5 && l1 > 1e-5 && l2 > 1e-5;
    if (!usable) { t.edge[0] = t.edge[1] = t.edge[2] = t.inside = 1.0; return t; }
    const float3 p0 = p[0].vp.xyz, p1 = p[1].vp.xyz, p2 = p[2].vp.xyz;
    const float3 n0 = p[0].nv.xyz * rsqrt(l0), n1 = p[1].nv.xyz * rsqrt(l1), n2 = p[2].nv.xyz * rsqrt(l2);
    const float e0 = pn_edge_pixels(p[1].cur, p[2].cur), e1 = pn_edge_pixels(p[2].cur, p[0].cur), e2 = pn_edge_pixels(p[0].cur, p[1].cur);
    const float w12 = pn_edge_weight(n1, n2), w20 = pn_edge_weight(n2, n0), w01 = pn_edge_weight(n0, n1);
    const float c0 = sqrt(saturate(1.0 - dot(n1, n2)) * 4.5) * w12;
    const float c1 = sqrt(saturate(1.0 - dot(n2, n0)) * 4.5) * w20;
    const float c2 = sqrt(saturate(1.0 - dot(n0, n1)) * 4.5) * w01;
    t.edge[0] = clamp(1.0 + c0 * (e0 / 11.0) * dfade, 1.0, 5.0);
    t.edge[1] = clamp(1.0 + c1 * (e1 / 11.0) * dfade, 1.0, 5.0);
    t.edge[2] = clamp(1.0 + c2 * (e2 / 11.0) * dfade, 1.0, 5.0);
    t.inside = (t.edge[0] + t.edge[1] + t.edge[2]) * (1.0 / 3.0);
    const float df01 = 1.0 - smoothstep(42.0, 76.0, 0.5 * (p0.z + p1.z));
    const float df12 = 1.0 - smoothstep(42.0, 76.0, 0.5 * (p1.z + p2.z));
    const float df20 = 1.0 - smoothstep(42.0, 76.0, 0.5 * (p2.z + p0.z));
    t.b210 = (2.0 * p0 + p1) * (1.0 / 3.0) + pn_ctrl_offset(p0, n0, p1, w01, df01);
    t.b120 = (2.0 * p1 + p0) * (1.0 / 3.0) + pn_ctrl_offset(p1, n1, p0, w01, df01);
    t.b021 = (2.0 * p1 + p2) * (1.0 / 3.0) + pn_ctrl_offset(p1, n1, p2, w12, df12);
    t.b012 = (2.0 * p2 + p1) * (1.0 / 3.0) + pn_ctrl_offset(p2, n2, p1, w12, df12);
    t.b102 = (2.0 * p2 + p0) * (1.0 / 3.0) + pn_ctrl_offset(p2, n2, p0, w20, df20);
    t.b201 = (2.0 * p0 + p2) * (1.0 / 3.0) + pn_ctrl_offset(p0, n0, p2, w20, df20);
    const float3 E = (t.b210 + t.b120 + t.b021 + t.b012 + t.b102 + t.b201) * (1.0 / 6.0);
    const float3 V = (p0 + p1 + p2) * (1.0 / 3.0);
    t.b111 = float4(E + (E - V) * 0.5, 1.0);
    const float3 d01 = p1 - p0, d12 = p2 - p1, d20 = p0 - p2;
    const float v01 = 2.0 * dot(d01, n0 + n1) / max(dot(d01, d01), 1e-5);
    const float v12 = 2.0 * dot(d12, n1 + n2) / max(dot(d12, d12), 1e-5);
    const float v20 = 2.0 * dot(d20, n2 + n0) / max(dot(d20, d20), 1e-5);
    t.n0 = n0; t.n1 = n1; t.n2 = n2;
    t.n01 = pn_safe_norm(n0 + n1 - v01 * d01 * (w01 * df01));
    t.n12 = pn_safe_norm(n1 + n2 - v12 * d12 * (w12 * df12));
    t.n20 = pn_safe_norm(n2 + n0 - v20 * d20 * (w20 * df20));
    return t;
}
[domain("tri")] [partitioning("fractional_even")] [outputtopology("triangle_cw")] [outputcontrolpoints(3)] [patchconstantfunc("HSPNPatch")]
VsOut HSPN(InputPatch<VsOut, 3> p, uint id : SV_OutputControlPointID) { return p[id]; }

[domain("tri")]
VsOut DSPN(PnPatchTess t, float3 b : SV_DomainLocation, const OutputPatch<VsOut, 3> p) {
    VsOut o;
    o.local_pos = p[0].local_pos * b.x + p[1].local_pos * b.y + p[2].local_pos * b.z;
    o.uv = p[0].uv * b.x + p[1].uv * b.y + p[2].uv * b.z;
    o.uv2 = p[0].uv2 * b.x + p[1].uv2 * b.y + p[2].uv2 * b.z;
    o.uvn = p[0].uvn * b.x + p[1].uvn * b.y + p[2].uvn * b.z;
    o.col = p[0].col * b.x + p[1].col * b.y + p[2].col * b.z;
    o.cur = p[0].cur * b.x + p[1].cur * b.y + p[2].cur * b.z;
    o.prv = p[0].prv * b.x + p[1].prv * b.y + p[2].prv * b.z;
    o.nv = p[0].nv * b.x + p[1].nv * b.y + p[2].nv * b.z;
    o.vp = p[0].vp * b.x + p[1].vp * b.y + p[2].vp * b.z;
    o.lmg = p[0].lmg * b.x + p[1].lmg * b.y + p[2].lmg * b.z;
    if (t.b111.w > 0.5) {
        const float u = b.x, v = b.y, w = b.z;
        const float u2 = u * u, v2 = v * v, w2 = w * w;
        const float3 moved = p[0].vp.xyz * (u2 * u) + p[1].vp.xyz * (v2 * v) + p[2].vp.xyz * (w2 * w) +
                             3.0 * (t.b210 * u2 * v + t.b120 * u * v2 + t.b021 * v2 * w + t.b012 * v * w2 + t.b102 * w2 * u + t.b201 * w * u2) +
                             6.0 * t.b111.xyz * u * v * w;
        const float4 cur_new = project(moved, viewp, screen.w > 0.5);
        o.prv += cur_new - o.cur;
        o.cur = cur_new;
        o.vp.xyz = moved;
        // Quadratic PN normal interpolation: smooth specular highlights across curved armor and organic limbs
        const float3 qn = t.n0 * u2 + t.n1 * v2 + t.n2 * w2 + 2.0 * (t.n01 * u * v + t.n12 * v * w + t.n20 * w * u);
        const float lin_len = length(o.nv.xyz);
        if (lin_len > 1e-5) o.nv.xyz = pn_safe_norm(qn) * lin_len;
    }
    o.pos = o.cur;
    if (zbias != 0.0) {
        const float zz = max(o.vp.z, screen.z);
        const float dz = zbias * exp2(floor(log2(zz))) / 4096.0;
        o.pos.z = screen.z * o.vp.z / max(o.vp.z + dz, 1e-3);
    }
    o.pos.xy += jit.xy * o.pos.w;
    return o;
}
#endif

float particle_hash(float p) { return frac(sin(p * 91.3458 + 12.345) * 47453.5453); }
float2 particle_axis(float angle) { return float2(cos(angle), sin(angle)); }
uint particle_auto_element(float3 colour) {
    float high = max(colour.r, max(colour.g, colour.b));
    float low = min(colour.r, min(colour.g, colour.b));
    if (colour.r > colour.g * 1.15 && colour.r > colour.b * 1.2)
        return (colour.g > colour.b * 1.2) ? 1u : 6u;
    if (colour.g > colour.r * 1.1 && colour.g > colour.b * 1.06) return 4u;
    if (colour.b > colour.r * 1.12 && colour.b > colour.g * 1.04) return 5u;
    if (colour.r > colour.g * 1.1 && colour.b > colour.g * 1.1) return 3u;
    if (high - low < 0.30 && high > 0.72) return 7u;
    return 0u;
}
float2 particle_transform(float2 rel, float2 axis, float2 scale) {
    float2 normal = float2(-axis.y, axis.x);
    return axis * dot(rel, axis) * scale.x + normal * dot(rel, normal) * scale.y;
}
float3 particle_tint(uint element, float3 source) {
    float3 accent = source;
    if (element == 0u) accent = float3(0.56, 0.61, 0.67);
    else if (element == 1u) accent = float3(1.0, 0.24, 0.025);
    else if (element == 2u) accent = float3(1.0, 0.68, 0.18);
    else if (element == 3u) accent = float3(0.48, 0.18, 1.0);
    else if (element == 4u) accent = float3(0.16, 1.0, 0.20);
    else if (element == 5u) accent = float3(0.08, 0.62, 1.0);
    else if (element == 6u) accent = float3(0.56, 0.008, 0.018);
    else if (element == 7u) accent = float3(1.0, 0.91, 0.58);
    else if (element == 8u) accent = float3(0.64, 0.44, 0.27);
    else accent = float3(0.35, 0.90, 1.0);
    return lerp(source, accent, 0.58);
}

// Enhanced (two copies) and Ultra (six) are separate entry points: the declared output size of a geometry shader
// is what it costs, and Enhanced paid for twenty-one vertices while emitting nine.
void particle_copies(triangle VsOut input[3], inout TriangleStream<VsOut> stream, uint max_copies) {
    stream.Append(input[0]); stream.Append(input[1]); stream.Append(input[2]); stream.RestartStrip();
    if (!(flags & F_PARTICLE)) return;
    float2 centre = (input[0].pos.xy / input[0].pos.w +
                     input[1].pos.xy / input[1].pos.w +
                     input[2].pos.xy / input[2].pos.w) / 3.0;
    float2 previous = (input[0].prv.xy / input[0].prv.w +
                       input[1].prv.xy / input[1].prv.w +
                       input[2].prv.xy / input[2].prv.w) / 3.0;
    float2 travel = centre - previous;
    float travel_length = length(travel);
    float2 trail = travel_length > 0.00001 ? -travel / travel_length : float2(0, -1);
    uint element = particle.x > 0.5
        ? (uint)round(particle.x - 1.0)
        : particle_auto_element((input[0].col.rgb + input[1].col.rgb + input[2].col.rgb) / 3.0);
    uint extras = min(finish.w > 1.5 ? 6u : 2u, max_copies);
    // Keep the authored triangle; shed only decorative copies under GPU pressure.
    extras = (uint)floor(float(extras) * saturate(performance.x));
    [unroll] for (uint extra = 0; extra < 6; ++extra) {
        if (extra >= extras || finish.w < 0.5) break;
        // Seed per particle (its ring slot, from the vertex shader) and per copy. The phase used to hash the game
        // time, which threw every copy to a new random place each game frame (sparkle / shimmer, and the same
        // pattern on every particle of a system); now each copy circles smoothly about its own particle.
        float id = particle.z * 97.0 + input[0].uv2.x * 7.137 + float(extra + 1) * 1.6180339;
        float spin = (particle_hash(id + 5.3) - 0.5) * (2.4 + element * 0.15);
        float phase = 6.2831853 * particle_hash(id) + jit.z * spin;
        float spread = particle_hash(id + 19.7);
        float2 radial = particle_axis(phase);
        float2 axis = normalize(radial + trail * (0.25 + particle.w * 0.75));
        float2 offset = radial * (0.0015 + spread * 0.003);
        float2 scale = float2(0.52 + spread * 0.28, 0.52 + spread * 0.28);
        float opacity = 0.20;
        if (element == 0u) {
            offset += radial * (0.004 + spread * 0.006) + trail * min(travel_length, 0.012) * 0.16;
            scale = float2(1.08 + spread * 0.55, 0.95 + spread * 0.48);
            opacity = 0.12;
        } else if (element == 1u) {
            offset += float2(0.0, 0.004 + spread * 0.008) + trail * min(travel_length, 0.016) * (0.24 + extra * 0.035);
            scale = float2(0.18 + spread * 0.22, 0.48 + spread * 0.42);
            opacity = 0.34;
        } else if (element == 2u) {
            axis = normalize(lerp(trail, radial, 0.62));
            offset += axis * (0.003 + spread * 0.009) + trail * min(travel_length, 0.02) * (0.32 + extra * 0.03);
            scale = float2(0.72 + spread * 0.8, 0.10 + spread * 0.14);
            opacity = 0.38;
        } else if (element == 3u) {
            float orbit = sin(jit.z * 0.19 + id * 2.3);
            offset += radial * (0.005 + 0.004 * orbit) + trail * min(travel_length, 0.014) * 0.35;
            scale = float2(0.36 + spread * 0.34, 0.36 + spread * 0.34);
            opacity = 0.29;
        } else if (element == 4u) {
            axis = float2(particle_axis(phase).x, -1.0);
            axis = normalize(axis);
            offset += radial * 0.005 + float2(0.0, -0.002 - spread * 0.004);
            scale = float2(0.18 + spread * 0.20, 0.48 + spread * 0.38);
            opacity = 0.30;
        } else if (element == 5u) {
            offset += radial * (0.004 + spread * 0.008) + float2(0.0, -0.003 - spread * 0.006);
            scale = float2(0.18 + spread * 0.23, 0.34 + spread * 0.44);
            opacity = 0.31;
        } else if (element == 6u) {
            axis = normalize(trail + radial * 0.55);
            offset += radial * (0.003 + spread * 0.006) + float2(0.0, -0.002 - spread * 0.004);
            scale = float2(0.22 + spread * 0.26, 0.18 + spread * 0.20);
            opacity = 0.42;
        } else if (element == 7u) {
            offset += radial * (0.002 + spread * 0.005) + trail * min(travel_length, 0.009) * 0.22;
            scale = float2(0.54 + spread * 0.78, 0.12 + spread * 0.22);
            if ((extra & 1u) != 0u) scale = scale.yx;
            opacity = 0.27;
        } else if (element == 8u) {
            offset += radial * (0.004 + spread * 0.009) + float2(0.0, 0.002 + spread * 0.004);
            scale = float2(0.74 + spread * 0.56, 0.68 + spread * 0.46);
            opacity = 0.15;
        } else {
            axis = normalize(lerp(float2(0, -1), radial, 0.35));
            offset += radial * 0.004 + float2(0.0, -0.003 - spread * 0.005);
            scale = float2(0.20 + spread * 0.20, 0.62 + spread * 0.54);
            opacity = 0.32;
        }
        [unroll] for (uint k = 0; k < 3; ++k) {
            VsOut v = input[k];
            float2 rel = v.pos.xy / v.pos.w - centre;
            float2 p = centre + particle_transform(rel, axis, scale) + offset;
            v.pos.xy = p * v.pos.w;
            v.col.rgb = particle_tint(element, v.col.rgb);
            v.col.a = saturate(v.col.a * opacity * (0.68 + particle.y * 0.64));
            v.nv.w = 0.0;
            stream.Append(v);
        }
        stream.RestartStrip();
    }
}
[maxvertexcount(9)]
void GSParticle(triangle VsOut input[3], inout TriangleStream<VsOut> stream) { particle_copies(input, stream, 2u); }
[maxvertexcount(21)]
void GSParticleUltra(triangle VsOut input[3], inout TriangleStream<VsOut> stream) { particle_copies(input, stream, 6u); }

float4 sample_tex(Texture2D t, float2 uv, float2 dx, float2 dy, bool cs, bool ct) {
    if (cs && ct) return t.SampleGrad(s_cc, uv, dx, dy);
    if (cs) return t.SampleGrad(s_cw, uv, dx, dy);
    if (ct) return t.SampleGrad(s_wc, uv, dx, dy);
    return t.SampleGrad(s_ww, uv, dx, dy);
}
float4 sample_tex_lod(Texture2D t, float2 uv, float lod, bool cs, bool ct) {
    if (cs && ct) return t.SampleLevel(s_cc, uv, lod);
    if (cs) return t.SampleLevel(s_cw, uv, lod);
    if (ct) return t.SampleLevel(s_wc, uv, lod);
    return t.SampleLevel(s_ww, uv, lod);
}

float fog_factor(float oow) {
    // table fog: 4.12 float of W, index = top six bits, linear between entries
    float z = clamp(1.0 / max(oow, 1e-9), 1.0, 65535.0);
    float e = floor(log2(z));
    float m = z / exp2(e);
    float pos = (e + (2.0 - 2.0 / m)) * 4.0;
    int i = clamp((int)floor(pos), 0, 63);
    float t = saturate(pos - i);
    int j = min(i + 1, 63);
    float a = fogt[i >> 2][i & 3], b = fogt[j >> 2][j & 3];
    return (a * (1.0 - t) + b * t) / 255.0;
}

static const int dither4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

#ifdef GDL_SLIME
struct PsOut { float4 col : SV_Target0; float2 mv : SV_Target1; float depth : SV_Depth; };   // slime cards write their dome's depth (only the slime pixel shader variant)
#else
struct PsOut { float4 col : SV_Target0; float2 mv : SV_Target1; };
#endif

// ---- parallax occlusion relief (docs/scene_render.md "Surface relief and water")
// Compiled in only when the option is on (GDL_PARALLAX): the text of the shader without it is the code it had before.
// The eye ray is marched through a height field in tangent space (authored height map of the material pack, or a band-pass
// of the texel luminance where the pack has none and the surface is stone), refined at the contact point, and the texture
// lookups (colour, normal, roughness, emissive) move to the hit. The light map is not moved: it belongs to the macro surface.
// The relief fades when its whole depth gets smaller than a pixel on the screen (never by texel density: HD textures would lose
// it at the stock camera distance) and with the grazing angle, and the
// draws it is not made for (screen, exact, particles, clamped decals, cut-outs) never get relief constants from the host.
#if defined(GDL_PARALLAX) && !defined(GDL_NO_PARALLAX)
static float2 g_uv_shift = float2(0, 0);       // displacement of the texture coordinate (0 without relief)
static float2 g_uv_native = float2(0, 0);      // the undisplaced coordinate: the derivatives for filtering come from it
static float g_relief_shadow = 1.0;            // < 1: the relief shadows itself towards the scene light
static float g_relief_cavity = 1.0;            // < 1: grooves
float relief_height_lod(float2 uv, float lod, float3 base_mip3, bool authored) {
    if (authored) return mat_he.SampleLevel(s_ww, uv, lod).r;
    // derived: the texel luminance minus its blurred self (mip 3): joints and cracks stay, painted shading and shadows go
    const float3 a = tex0.SampleLevel(s_ww, uv, lod).rgb;
    return saturate(0.5 + 2.4 * (dot(a - base_mip3, float3(0.2126, 0.7152, 0.0722))));
}
// uv per length unit of a tangent vector t (view space), through the Gram matrix of the surface derivatives
float2 relief_uv_of(float3 t, float3 pu, float3 pv, float uu, float vv, float uvd, float gdet) {
    const float r0 = dot(pu, t), r1 = dot(pv, t);
    return float2(vv * r0 - uvd * r1, uu * r1 - uvd * r0) / gdet;
}
float2 parallax_uv(VsOut i, float2 uv) {
    g_uv_shift = float2(0, 0); g_uv_native = uv; g_relief_shadow = 1.0; g_relief_cavity = 1.0;
    const uint excluded = F_SCREEN | F_EXACT | F_PARTICLE | F_HOST_GLOW | F_WORLD_FAN | F_CLAMP_S0 | F_CLAMP_T0 | F_TEX0_POINT | F_WATER;
    if (relief.x <= 0.0 || (flags & excluded) != 0u || (flags & F_TEX0) == 0u) return uv;
    const uint rflags = (uint)(relief.w + 0.5);
    const bool authored = (rflags & 1u) != 0u;
    const float3 P = i.vp.xyz;
    const float3 dpx = ddx(P), dpy = ddy(P);
    const float2 ux = ddx(uv), uy = ddy(uv);
    float3 N = cross(dpy, dpx);
    const float nlen = length(N);
    if (nlen < 1e-12) return uv;
    N /= nlen;
    const float plen = max(length(P), 1e-3);
    const float3 V = -P / plen;
    if (dot(N, V) < 0.0) N = -N;
    const float ndv = dot(N, V);
    if (ndv <= 0.08) return uv;
    uint tw, th;
    tex0.GetDimensions(tw, th);
    const float2 tsize = float2(tw, th);
    const float foot_x = length(ux * tsize), foot_y = length(uy * tsize), foot_max = max(foot_x, foot_y);
    const float footprint = max(sqrt(foot_x * foot_y), foot_max * 0.35);      // an oblique floor is not blurred by its long axis alone
    const float edge = max(length(dpx), length(dpy)) / plen;
    const float det = ux.x * uy.y - ux.y * uy.x;
    if (abs(det) < 1e-14) return uv;
    float3 pu = (uy.y * dpx - ux.y * dpy) / det;      // view-space length per texture-coordinate unit
    float3 pv = (ux.x * dpy - uy.x * dpx) / det;
    pu -= N * dot(N, pu); pv -= N * dot(N, pv);
    const float uu = dot(pu, pu), vv = dot(pv, pv), uvd = dot(pu, pv);
    const float gdet = uu * vv - uvd * uvd;
    if (uu <= 0.0 || vv <= 0.0 || gdet <= 1e-4 * uu * vv) return uv;
    const float tile = sqrt(0.5 * (uu + vv));          // length of one texture tile
    const float depth_full = relief_depth(tile);
    const float relief_px = depth_full * tile * relief_focal_px() / plen;      // the whole depth, in pixels
    const float strength = relief.x * smoothstep(0.45, 1.6, relief_px) * smoothstep(0.08, 0.32, ndv) *
                           (1.0 - smoothstep(0.08, 0.30, edge));
    if (strength < 0.02) return uv;
    // a displaced draw carries part of the depth in its geometry; the parallax takes it back as the displacement fades
    const float depth_frac = depth_full * ((rflags & 256u) ? lerp(1.0, 0.58, relief_disp_weight(P.z, (rflags & 8192u) != 0u)) : 1.0);
    const float depth_len = depth_frac * tile;
    // eye ray: the uv shift at full depth (offset limited at grazing angles)
    float2 off = -relief_uv_of(V - N * ndv, pu, pv, uu, vv, uvd, gdet) * (depth_len / ndv);
    const float olen = length(off), omax = depth_frac * 3.0;
    if (olen > omax) off *= omax / olen;
    off *= strength;
    const float tmax = max(tsize.x, tsize.y);
    float h_lod;
    float3 base_mip3 = float3(0, 0, 0);
    if (authored) {
        // authored height uses a 2.5x wider footprint (log2 = 1.3) and nothing finer than 1/128 of the tile, so fine grain is not relief (a ray through
        // grain tears carvings and edges apart; the normal map shows the grain). Counted in the texels of
        // the stored height map: the HD colour texture is usually several times larger.
        uint he_w, he_h; mat_he.GetDimensions(he_w, he_h);
        h_lod = max(log2(max(footprint * float(max(he_w, he_h)) / tmax, 1e-4)) + 1.3, log2(float(max(he_w, he_h))) - 7.0);
        h_lod = max(h_lod, 0.0);
    } else {
        // derived height: features between 1/128 and 1/8 of the tile, whatever the resolution of the texture
        h_lod = max(log2(max(footprint, 1e-4)), log2(tmax) - 7.0);
        h_lod = max(h_lod, 0.0);
        base_mip3 = tex0.SampleLevel(s_ww, uv + off * 0.5, max(max(log2(tmax) - 3.0, 3.0), h_lod + 1.0)).rgb;
    }
    // layer count from the host (relief.z: 40 on high, 16 on low), denser at grazing angles where the offset is longest, and
    // never more than the pixels the ray can cross: a pulled-back camera has relief everywhere and must not pay for it
    const float n_steps = max(min(lerp(relief.z * 0.4, relief.z, saturate(1.0 - ndv)), 4.0 + 2.0 * relief_px), 3.0);
    const uint n = (uint)ceil(n_steps);
    const float layer = 1.0 / n;
    float d = 0.0, prev_d = 0.0;
    float h = relief_height_lod(uv, h_lod, base_mip3, authored);
    float prev_h = h;
    [loop] for (uint k = 0; k < n; ++k) {
        if (1.0 - d <= h) break;
        prev_d = d;
        prev_h = h;
        d += layer;
        h = relief_height_lod(uv + off * d, h_lod, base_mip3, authored);
    }
    // contact refinement between the last ray point above the surface and the first below it
    float lo = prev_d, hi = d;
    float h_hit = h;
    const uint refine = (rflags >> 2) & 3u;
    [loop] for (uint r = 0; r < refine; ++r) {
        const float mid = 0.5 * (lo + hi);
        const float hm = relief_height_lod(uv + off * mid, h_lod, base_mip3, authored);
        if (1.0 - mid <= hm) { hi = mid; h_hit = hm; } else lo = mid;
    }
    float d_hit = hi;
    if (refine == 0u) {
        const float a0 = (1.0 - prev_d) - prev_h;
        const float a1 = (1.0 - d) - h;
        const float t_lin = saturate(a0 / max(a0 - a1, 1e-5));
        d_hit = lerp(prev_d, d, t_lin);
        h_hit = lerp(prev_h, h, t_lin);
    }
    const float2 uv_hit = uv + off * d_hit;
    g_uv_shift = uv_hit - uv;
    g_relief_cavity = 1.0 - strength * 0.30 * 2.0 * max(0.5 - h_hit, 0.0);
    const uint shadow_steps = min((rflags >> 4) & 15u, 3u + (uint)relief_px);
    if (shadow_steps > 0u && h_hit < 0.999 && light.w > 0.01) {
        const float3 L = normalize(-light.xyz);
        const float ndl = dot(N, L);
        if (ndl > 0.05) {
            float2 up = relief_uv_of(L - N * ndl, pu, pv, uu, vv, uvd, gdet) * (depth_len * (1.0 - h_hit) / ndl);
            const float ulen = length(up), umax = depth_frac * 4.0;
            if (ulen > umax) up *= umax / ulen;
            float occlusion = 0.0;
            [loop] for (uint s = 1; s <= shadow_steps; ++s) {
                const float t = float(s) / float(shadow_steps);
                const float ray_h = h_hit + (1.0 - h_hit) * t;
                occlusion = max(occlusion, (relief_height_lod(uv_hit + up * t, h_lod, base_mip3, authored) - ray_h) * (1.0 - 0.45 * t));
                if (occlusion >= 0.20) break;   // saturate(occlusion * 5.0) is already 1.0
            }
            g_relief_shadow = 1.0 - saturate(occlusion * 5.0) * 0.55 * strength * smoothstep(0.05, 0.35, ndl) * saturate(light.w);
        }
    }
    return uv_hit;
}
// the self-shadow and the grooves darken the light that is baked into the pixel (never the pixels that are dark already)
float3 relief_apply(float3 c, float3 base, VsOut i) {
    if (relief.x <= 0.0) return c;
    const float baked = saturate(dot(c, float3(0.2126, 0.7152, 0.0722)) / max(dot(base, float3(0.2126, 0.7152, 0.0722)), 0.04));
    const float gate = smoothstep(0.12, 0.6, baked);
    return c * lerp(1.0, g_relief_shadow * g_relief_cavity, gate);
}
#define PARA_UV(u) ((u) + g_uv_shift)
#define PARA_GRAD(u) g_uv_native
#define PARA_APPLY(i, u) parallax_uv(i, u)
#else
#define PARA_UV(u) (u)
#define PARA_GRAD(u) (u)
#define PARA_APPLY(i, u) (u)
#endif

// fbzColorPath / alpha path of the Voodoo colour combine for one texel (colour_path in preview.py)
float4 voodoo_combine(float3 tex_rgb, float tex_a, float4 icol) {
    // ---- fbzColorPath (colour_path in preview.py)
    float3 it_rgb = icol.rgb;
    float it_a = icol.a;
    uint cs = fbz & 3;
    float3 c_other = cs == 0 ? it_rgb : (cs == 1 ? tex_rgb : c1.rgb);
    uint as = (fbz >> 2) & 3;
    float a_other = as == 0 ? it_a : (as == 1 ? tex_a : c1.a);
    float3 c_local = (fbz & 0x10) ? c0.rgb : it_rgb;
    float a_local = ((fbz >> 5) & 3) == 1 ? c0.a : it_a;
    float3 c = (fbz & 0x100) ? float3(0, 0, 0) : c_other;
    if (fbz & 0x200) c -= c_local;
    uint m = (fbz >> 10) & 7;
    float3 bl = float3(0, 0, 0);
    if (m == 1) bl = c_local; else if (m == 2) bl = a_other.xxx; else if (m == 3) bl = a_local.xxx;
    else if (m == 4) bl = tex_a.xxx; else if (m == 5) bl = tex_rgb;
    if (!(fbz & 0x2000)) bl = 1.0 - bl;
    c *= bl;
    uint add = (fbz >> 14) & 3;
    if (add == 1) c += c_local; else if (add == 2) c += a_local;
    c = saturate(c);
    if (fbz & 0x10000) c = 1.0 - c;
    float a = (fbz & 0x20000) ? 0.0 : a_other;
    if (fbz & 0x40000) a -= a_local;
    m = (fbz >> 19) & 7;
    float ab = 0.0;
    if (m == 1 || m == 3) ab = a_local; else if (m == 2) ab = a_other; else if (m == 4) ab = tex_a;
    if (!(fbz & 0x400000)) ab = 1.0 - ab;
    a *= ab;
    if ((fbz >> 23) & 3) a += a_local;
    a = saturate(a);
    if (fbz & 0x2000000) a = 1.0 - a;
    return float4(c, a);
}
// ---- lighting mood (scene_relight.h, GDL_SCENE_LIGHTING_MOOD): its code is inserted above this line when the option is on; off = identity
#ifndef GDL_RELIGHT
#define RELIGHT_LM(l) (l)
#define RELIGHT_SHADE(c, i, base) (c)
#define RELIGHT_AMBIENT(i) (i.vp.w)
#define RELIGHT_FINAL(c, a, i, base, n)
#define RELIGHT_OPEN_AIR (rtclass == 1u ? 1.0 : 0.0)
#endif
static float3 g_lm_rgb = float3(0, 0, 0);
static bool g_lm_sampled = false;
)HLSL"
#include "scene_shaders_hero.inl"
R"HLSL(
// The rain painted into the level art (temple E1's porch, forest D4's shaft: standing cards with one blunt dash per tile; DRIPA..C: ring cards on
// the floor). With the weather option on (rtpad2 bits 23 and 24) the same cards with the same scroll show thin streaks that taper at both ends, and
// the rings are half the size, faint and broken.
static const uint RT_RAIN_CARD = 0x800000u, RT_RAIN_RING = 0x1000000u;
float4 rain_card(float2 uv, float2 gx, float2 gy, float z) {
    const float2 cells = float2(9.0, 3.0);
    const float2 p = frac(uv) * cells;
    const uint col = (uint)p.x;
    const float y = p.y + frac(col * 0.618034 + 0.17);                    // every column at a height of its own
    const uint row = (uint)y >= 3u ? 0u : (uint)y;                         // the tile repeats without a seam
    uint h = (col * 0x8DA6B343u) ^ (row * 0xD8163841u); h = (h ^ (h >> 13)) * 0x5BD1E995u; h ^= h >> 15;
    const float4 r = float4(h & 255u, (h >> 8) & 255u, (h >> 16) & 255u, h >> 24) / 255.0;
    const float along = frac(y) / (0.30 + 0.42 * r.y);
    const float foot = max(length(float2(gx.x, gy.x)), 1e-6);              // width of a pixel in the tile
    const float half_width = max(0.0032, 0.62 * foot);                     // a drop never gets thinner than a pixel, only fainter
    const float across = (frac(p.x) - 0.5 - (r.x - 0.5) * 0.7) / (cells.x * half_width);
    const float streak = exp(-across * across * 2.0) * smoothstep(0.0, 0.65, along) * (1.0 - smoothstep(0.80, 1.0, along));
    const float share = clamp(0.0032 / half_width, 0.45, 1.0) * (r.z < 0.35 ? 0.0 : 0.35 + 0.65 * r.w);
    return float4(0.60, 0.70, 0.84, 0.34 * streak * share * smoothstep(2.5, 9.0, z));
}
float4 rain_ring(float2 uv, float2 gx, float2 gy) {
    const float2 q = (frac(uv) - 0.5) * 2.1;
    if (max(abs(q.x), abs(q.y)) > 0.5) return 0.0;
    float4 t = tex0.SampleGrad(s_cc, q + 0.5, gx * 2.1, gy * 2.1);
    const float turn = atan2(q.y, q.x + 1e-5);
    t.a *= 0.30 * smoothstep(-0.35, 0.75, sin(turn * 2.0 + 0.9) + 0.6 * sin(turn * 5.0 + 2.1));
    return t;
}
float4 colour_base(VsOut i, out float3 base) {
    g_lm_rgb = float3(0, 0, 0); g_lm_sampled = false;
    float2 uv = (flags & F_AFFINE) ? i.uvn : i.uv;
    uv = PARA_APPLY(i, uv);
    float3 tex_rgb = float3(1, 1, 1);
    float tex_a = 1.0;
    base = tex_rgb;
    if (flags & F_TEX0) {
        // arcade-grid pass: largest level only, as the game draws it
        // A generated mip can average an entire thin cutout below its discard threshold.
#ifdef GDL_SOLID_OPAQUE
        const bool native_footprint = atest >= 128;
#else
        const bool native_footprint = (flags & F_EXACT) || atest >= 128 || (flags & F_DEATH_CUTOUT);
#endif
        float2 gx = native_footprint ? float2(0, 0) : ddx(PARA_GRAD(uv)), gy = native_footprint ? float2(0, 0) : ddy(PARA_GRAD(uv));
        float4 t;
        if (flags & F_TEX0_POINT) {
            uint width, height;
            tex0.GetDimensions(width, height);
            int2 size = int2(width, height);
            int2 pixel = clamp(int2(floor(uv * float2(size))), int2(0, 0), size - 1);
            t = tex0.Load(int3(pixel, 0));
        } else {
            t = sample_tex(tex0, uv, gx, gy, (flags & F_CLAMP_S0) != 0, (flags & F_CLAMP_T0) != 0);
        }
#ifndef GDL_SOLID_OPAQUE
        if ((rtpad2 & RT_RAIN_CARD) != 0u) t = rain_card(uv, gx, gy, i.vp.z);
        else if ((rtpad2 & RT_RAIN_RING) != 0u) t = rain_ring(uv, gx, gy);
        if ((flags & F_DEATH_CUTOUT) && t.a < 0.5) discard;
        // Lit bomb sprite with GPU fuse fire (rtpad2 bit 28): clip the old 2D spark top half (uv.y < 0.43) and
        // semi-transparent border halo (t.a < 0.78), keeping the iron bomb body cleanly opaque for depth + G-buffer.
        if ((rtpad2 & 0x10000000u) != 0u) {
            if (uv.y < 0.43 || t.a < 0.78) discard;
            t.a = 1.0;
        }
#endif
        tex_rgb = t.rgb; tex_a = t.a;
        base = tex_rgb;
        if (flags & F_TEX1) {
            // TMU1 = light map passed through; TMU0 = base x other (textureMode 0x8C224009)
            float4 l = sample_tex(tex1, i.uv2, ddx(i.uv2), ddy(i.uv2), (flags & F_CLAMP_S1) != 0, (flags & F_CLAMP_T1) != 0);
            if (!(flags & F_ALPHA_MASK1)) l.rgb = min(l.rgb * i.lmg, 1.0);
#ifdef GDL_SOLID_OPAQUE
            g_lm_rgb = l.rgb; g_lm_sampled = true; tex_rgb *= RELIGHT_LM(l.rgb);   // lighting mood: baked level remapped
#else
            // combine modes 9/10 (textureMode 0x85841009): TMU0 colour, alpha = TMU0 alpha x TMU1 alpha; the game reads the
            // TMU1 intensity texture as alpha-8, so its value is in every channel
            if (flags & F_ALPHA_MASK1) {
                const uint kind = comb_kind();
                if (kind == 0u) tex_a *= l.r;
                else if (kind == 1u) tex_rgb = lerp(tex_rgb, l.rgb, comb_param());
                else if (kind == 2u) { tex_rgb = lerp(l.rgb, tex_rgb, tex_a); tex_a = 1.0; }
                else { tex_rgb = l.rgb; tex_a = 1.0; }
                base = tex_rgb;
            } else { g_lm_rgb = l.rgb; g_lm_sampled = true; tex_rgb *= RELIGHT_LM(l.rgb); }   // lighting mood: baked level remapped
#endif
        }
    }
    if (shademode >= 5u && shademode <= 8u) {
        // The hero atlas retains the cutouts of crests, shields, hair and tassels.
        if (shademode == 6u && tex_a < .48) discard;
        uint surface = (uint)max(0.0, floor((i.col.b+0.5)*0.25));
        bool ivory = surface == 3u;
        bool dye = surface == 1u;
        bool skin = surface == 4u || shademode >= 7u;
        bool hair = surface == 5u;
        float3 pigment = float3(i.col.rg,i.col.b-4.0*surface);
        base = shademode >= 7u ? lerp(float3(.646,.381,.227),tex_rgb,saturate(pigment.r)) : tex_rgb*pigment;
        if (shademode >= 7u && particle.y > .5)
            base *= particle.x < 1.5 ? float3(.90,.84,.79) : particle.x < 2.5 ?
                    float3(.52,.405,.36) : float3(.81,.71,.63);
        if (ivory) base = base.r*float3(1.25,1.19,1.035);
        if (dye && particle.x > .5) {
            float3 team = particle.x < 1.5 ? float3(.13,.46,1.08) : particle.x < 2.5 ?
                float3(1.10,.77,.07) : float3(.125,.785,.27);
            base = lerp(base,base.r*team,1.0-smoothstep(.20,.42,base.g/max(base.r,.01)));
        }
        if(fitted_hero_surface())return float4(fitted_hero_light(i,base,tex_rgb,surface),c1.a);
        // Keep the native light and display curve. Evaluate a roughness-dependent
        // GGX lobe for the fittings, silk, hair, leather, mail and skin separately.
        float3 N = normalize(i.nv.xyz+1.e-7);
        float3 V = normalize(-i.vp.xyz+1.e-7);
        if(dot(N,V)<0.0) N=-N;
        float3 L = normalize(-light.xyz+float3(-.24,.32,-.42));
        float3 H = normalize(V+L+1.e-7);
        float nv=max(.045,saturate(dot(N,V))),nl=saturate(dot(N,L));
        float nh=saturate(dot(N,H)),vh=saturate(dot(V,H));
        float cavity=dot(saturate(tex_rgb),float3(.299,.587,.114));
        float metal=surface==2u?.79:surface==7u?.57:0.0;
        float rough=skin?.50:hair?.405:surface==6u?.56:surface==7u?.46:surface==2u?.325:.73;
        rough=clamp(rough+.105*(.55-cavity),.265,.855);
        float a2=rough*rough*rough*rough, denom=nh*nh*(a2-1.0)+1.0;
        float D=a2/(3.14159265*denom*denom);
        float k=(rough+1.0)*(rough+1.0)*.125;
        float visibility=.25/(lerp(nv,1.0,k)*lerp(nl,1.0,k));
        float3 albedo=pow(saturate(base),1.46);
        float3 f0=lerp(float3(.038,.038,.038),albedo,metal);
        float3 F=f0+(1.0-f0)*pow(1.0-vh,5.0);
        float3 spec=F*(D*visibility*nl);
        float rim=pow(1.0-nv,3.0);
        float3 lit=albedo*(i.col.a*(1.0-.34*metal)+rim*(hair?.31:.11));
        lit+=min(spec,.85)*.58+f0*(.18+.43*rim);
        float shade=1.0-smoothstep(.035,.24,dot(lit,float3(.213,.715,.072)));
        lit+=float3(.065,.082,.105)*rim*shade*(.5+.5*saturate(dot(N,world_y.xyz)));
        if(skin)lit+=albedo*float3(.13,.048,.027)*saturate(.5-dot(N,L));
        if(hair)lit+=sqrt(albedo)*.13*pow(nh,13.0);
        return float4(lit,c1.a);
    }
    float4 comb = voodoo_combine(tex_rgb, tex_a, i.col);
    float3 c = RELIGHT_SHADE(comb.rgb, i, base);   // lighting mood: vertex shade / ambient remapped
    float a = comb.a;
#ifndef GDL_SOLID_OPAQUE
    // ---- alpha test: GREATER than the reference
    if (flags & F_A2C) {
        float ref = (atest + 0.5) / 255.0;
        a = saturate((a - ref) / max(fwidth(a), 1e-4) + 0.5);
        if (a <= 0.0) discard;
    } else if (a * 255.0 <= atest + 0.5) discard;
#endif
    // ---- table fog (MAME / the port clamp the term, so fog only brightens unless fogc.a is set)
    if ((flags & F_FOG) && (flags & F_FOG_ON)) {
        float3 d = (fogc.rgb - c) * fog_factor(1.0 / max(i.cur.w, 1e-6));
        if (fogc.a < 0.5) d = max(d, 0.0);
        c += d;
    }
    return float4(c, a);
}
float4 colour_of(VsOut i) { float3 base; return colour_base(i, base); }
float texture_luma(float3 c) { return dot(c, float3(0.2126, 0.7152, 0.0722)); }
float derive_pbr_detail(VsOut i, float3 base, inout float3 n, inout float roughness, inout float emission) {
    if (visual.y < 0.5 || performance.x <= 0.45 || !(flags & F_TEX0) ||
        (flags & (F_SCREEN | F_EXACT | F_PARTICLE))) return 1.0;
    float2 uv = PARA_UV((flags & F_AFFINE) ? i.uvn : i.uv);
    uint width, height, levels;
    tex0.GetDimensions(0, width, height, levels);
    float2 tsize = max(float2(width, height), float2(1.0, 1.0));
    float2 texel = 1.0 / tsize;
    // Match the base texture footprint: explicit mip level avoids 8x 16x-anisotropic SampleGrad taps for auxiliary luma derivatives.
    float2 duv_dx = ddx(PARA_GRAD(uv)), duv_dy = ddy(PARA_GRAD(uv));
    float2 dx_t = duv_dx * tsize, dy_t = duv_dy * tsize;
    float footprint2 = max(dot(dx_t, dx_t), dot(dy_t, dy_t));
    float detail_lod = max(0.0, 0.5 * log2(max(footprint2, 1e-6)));
    bool clampS0 = (flags & F_CLAMP_S0) != 0, clampT0 = (flags & F_CLAMP_T0) != 0;
    float hl = texture_luma(sample_tex_lod(tex0, uv - float2(texel.x, 0), detail_lod, clampS0, clampT0).rgb);
    float hr = texture_luma(sample_tex_lod(tex0, uv + float2(texel.x, 0), detail_lod, clampS0, clampT0).rgb);
    float hd = texture_luma(sample_tex_lod(tex0, uv - float2(0, texel.y), detail_lod, clampS0, clampT0).rgb);
    float hu = texture_luma(sample_tex_lod(tex0, uv + float2(0, texel.y), detail_lod, clampS0, clampT0).rgb);
    float detailGain = 1.0;
    const bool remaster = visual.y > 1.5;
    const bool reliefSurface = rtmaterial.x != 4.0 && rtmaterial.x != 6.0;
    const float relief = remaster && reliefSurface ? lerp(2.8, 0.8, rtmaterial.z) : 1.4;
    const float2 slope = float2(hr - hl, hu - hd);
    float determinant = duv_dx.x * duv_dy.y - duv_dx.y * duv_dy.x;
    // Degenerate UVs have no usable tangent frame. Preserve the geometric normal.
    // Solve dP/du and dP/dv in the same orientation as authored normals.
    // Positive luma slopes tilt away from rising height, including mirrored UVs.
    float3 tangent = ddx(i.vp.xyz) * duv_dy.y - ddy(i.vp.xyz) * duv_dx.y;
    float3 bitangent = ddy(i.vp.xyz) * duv_dx.x - ddx(i.vp.xyz) * duv_dy.x;
    tangent -= n * dot(n, tangent);
    bitangent -= n * dot(n, bitangent);
    float tangent_len2 = dot(tangent, tangent), bitangent_len2 = dot(bitangent, bitangent);
    bool has_frame = abs(determinant) > 1e-12 && tangent_len2 > 1e-12 && bitangent_len2 > 1e-12;
    if (has_frame) {
        tangent *= sign(determinant) * rsqrt(tangent_len2);
        bitangent *= sign(determinant) * rsqrt(bitangent_len2);
        float2 pert = slope * relief;
        const float plen2 = dot(pert, pert);
        // Limit derived tilt to ~30 deg so sharp painted edges never spark or invert
        if (plen2 > 0.25) pert *= rsqrt(plen2 / 0.25);
        n = normalize(n - tangent * pert.x - bitangent * pert.y);
    }
    const float texture_variation = saturate((abs(slope.x) + abs(slope.y)) * 2.5);
    roughness = lerp(roughness, saturate(roughness * 0.82 + texture_variation * 0.28 + 0.06), 0.7);
    const float3 chroma = base - texture_luma(base).xxx;
    const float emissive_lift = smoothstep(0.72, 0.98, texture_luma(base)) *
                                smoothstep(0.10, 0.45, max(abs(chroma.r), max(abs(chroma.g), abs(chroma.b))));
    if (remaster && reliefSurface) {
        // Recover local ridges and cavities from painted features. Fade detail
        // below a pixel so distant floor tiles retain their authored silhouette.
        float centre = texture_luma(base);
        float surround = (hl + hr + hd + hu) * 0.25;
        float footprint = sqrt(footprint2);
        float resolve = 1.0 - smoothstep(0.65, 2.0, footprint);
        // A broader relief band brings out carved joints, plank seams and
        // painted folds even where the immediate neighbours interpolate flat.
        float ridge = 0.0;
        if (footprint < 4.0) {
            float broad = texture_luma(sample_tex_lod(tex0, uv, detail_lod + 2.0, clampS0, clampT0).rgb);
            ridge = clamp((centre - surround) + 0.85 * (centre - broad), -0.23, 0.23);
            ridge *= 1.0 - smoothstep(1.2, 4.0, footprint);
        }
        uint finishKind = (rtpad2 >> 1) & 0xFFu;   // bit 31 is RT_CUTOUT_CARD
        [branch] if (resolve > 0.01 && finishKind >= 1u && finishKind <= 5u) {
            // Material-specific micro-grain following original UVs; band-limited before Nyquist to avoid shimmer.
            float2 axis = finishKind == 3u ? float2(0.09, 0.77) :
                          finishKind == 4u ? float2(0.14, 0.88) :
                          finishKind == 2u ? float2(0.66, 0.19) : float2(0.57, 0.41);
            float bandwidth = abs(dot(dx_t, axis)) + abs(dot(dy_t, axis));
            [branch] if (bandwidth < 0.5) {
                float2 coord = uv * tsize;
                float phase = dot(coord, axis);
                float envelope = 1.0 - smoothstep(0.18, 0.5, bandwidth);
                float warp = 2.0 * sin(dot(coord, float2(0.37, 0.23)));
                float grain = sin(6.283185 * phase + warp);
                float grain2 = cos(6.283185 * (phase * 1.93) - warp * 0.6);
                if (finishKind == 1u) {
                    // Stone: dual-octave mineral speckle
                    grain = grain * cos(dot(coord, float2(2.4, -3.1))) * 0.65 + grain2 * sin(dot(coord, float2(-1.7, 2.9))) * 0.35;
                } else if (finishKind == 5u) {
                    // Fabric: orthogonal thread weave
                    grain = 0.5 * (sin(6.283185 * coord.x * 0.85) * cos(6.283185 * coord.y * 0.85) + grain * 0.4);
                } else if (finishKind == 3u || finishKind == 4u) {
                    // Timber / brushed metal: stretched fibrous / brushed streaks
                    grain = grain * 0.70 + grain2 * 0.30;
                }
                float amplitude = finishKind == 4u ? 0.026 : finishKind == 1u ? 0.075 : finishKind == 3u ? 0.058 : 0.050;
                float env_res = envelope * resolve;
                detailGain += amplitude * grain * env_res;
                roughness += grain * env_res * (finishKind == 4u ? 0.055 : 0.048);
                if (has_frame && env_res > 0.02) {
                    // Subtle tactile normal micro-perturbation aligned with the grain
                    const float micro_s = (finishKind == 1u ? 0.065 : finishKind == 3u ? 0.055 : finishKind == 4u ? 0.032 : 0.040) * env_res;
                    n = normalize(n + (tangent * grain + bitangent * grain2) * micro_s);
                }
            }
        }
        detailGain += ridge * lerp(1.15, 0.55, rtmaterial.z);
        roughness = clamp(roughness + (texture_variation * 0.13 - ridge * 0.8) * resolve, 0.08, 1.0);
    } else if (!remaster || rtmaterial.x == 4.0) {
        emission = max(emission, emissive_lift * 0.5);
    }
    return detailGain;
}
#ifndef GDL_MATERIAL_MAPS
// Without authored material maps the metallic term is the draw constant: the text after preprocessing is the code the
// shader had before maps existed, so the Off path is bit-identical (the pack is optional and so is its shader code).
#define metallic rtmaterial.z
#else
// ---- authored material maps (docs/scene_render.md "Material maps"). Channel contract for the passes that read them:
//   height  mat_he.r in 0..1, 1 = towards the viewer; matmap.w is the full 0..1 range as a fraction of one texture tile (UV units)
//   emissive mat_he.g in 0..1, multiplied by matmap.z (the gain of the entry) and the texel colour
bool material_maps_active() {
    return matmap.x > 0.5 && visual.x > 0.5 && (flags & F_TEX0) && !(flags & (F_SCREEN | F_EXACT | F_PARTICLE | F_HOST_GLOW));
}
float2 material_uv(VsOut i) { return PARA_UV((flags & F_AFFINE) ? i.uvn : i.uv); }
float4 material_tex(Texture2D t, float2 uv, float2 gx, float2 gy) {
    return sample_tex(t, uv, gx, gy, (flags & F_CLAMP_S0) != 0, (flags & F_CLAMP_T0) != 0);
}
// height (x) and emissive mask (y) at a UV, for the parallax / water passes (same footprint rules as the base texture)
float2 material_height_emissive(float2 uv, float2 gx, float2 gy) { return material_tex(mat_he, uv, gx, gy).rg; }
// Replaces the derived normal / roughness / emission of derive_pbr_detail for a texture that has authored maps.
//   n        view-space normal, turned towards the viewer and perturbed by the normal map
//   relief   change of N.L the map causes (bump lighting of the baked light), 0 without a normal map
//   emis     emissive mask * gain (0 without maps)
//   albedo   colour multiplier (entry tint and optional albedo override)
bool apply_material_maps(VsOut i, float3 base, float3 vp_dx, float3 vp_dy, inout float3 n, inout float roughness, inout float metallic,
                         out float relief, out float emis, out float3 albedo, out float cavity) {
    relief = 0.0; emis = 0.0; albedo = float3(1.0, 1.0, 1.0); cavity = 1.0;
    if (!material_maps_active()) return false;
    const uint mask = (uint)(matmap.x + 0.5);
    const float2 uv = material_uv(i);
    const bool native_footprint = atest >= 128 || (flags & F_DEATH_CUTOUT);
    const float2 duv_dx = ddx(PARA_GRAD(uv)), duv_dy = ddy(PARA_GRAD(uv));
    const float2 gx = native_footprint ? float2(0, 0) : duv_dx, gy = native_footprint ? float2(0, 0) : duv_dy;
    if (mask & 1u) {
        const float3 view = normalize(-i.vp.xyz);
        if (dot(n, view) < 0.0) n = -n;
        const float det = duv_dx.x * duv_dy.y - duv_dx.y * duv_dy.x;
        const float3 px = vp_dx, py = vp_dy;
        // surface derivatives of the position by u and by v (solve the 2 x 2 system of the screen derivatives)
        float3 pu = duv_dy.y * px - duv_dx.y * py;
        float3 pv = duv_dx.x * py - duv_dy.x * px;
        pu -= n * dot(n, pu); pv -= n * dot(n, pv);
        const float lu = dot(pu, pu), lv = dot(pv, pv);
        if (abs(det) > 1e-12 && lu > 1e-14 && lv > 1e-14) {
            pu *= sign(det) * rsqrt(lu); pv *= sign(det) * rsqrt(lv);
            float2 nxy = (material_tex(mat_n, uv, gx, gy).rg * 2.0 - 1.0) * matmap.y;
            const float len2 = dot(nxy, nxy);
            // [art-surfaces] slope limit 30 degrees (was 0.92, 74 degrees): the maps are derived from painted luminance, and at full size
            // (maps high) the grout and crack edges carry near-vertical normals. A low traced or effect light then lit the crack walls
            // and left the flat tops at grazing N.L: black tiles with glittering cracks under the dark mood (castle-a2 floor high-frequency
            // energy 37.5 vs 12.6 arcade). Gentler relief is untouched.
            if (len2 > 0.25) nxy *= rsqrt(len2 / 0.25);
            const float3 mapped = normalize(pu * nxy.x + pv * nxy.y + n * sqrt(saturate(1.0 - dot(nxy, nxy))));
            const float3 to_light = -light.xyz;
            const float light_len = length(to_light);
            if (light_len > 0.1) relief = dot(mapped - n, to_light / light_len);
            n = mapped;
        }
    }
    if (mask & 2u) {
        const float2 rm = material_tex(mat_rm, uv, gx, gy).rg;
        metallic = rm.y;
        // Geometric Specular AA in shade_pixel prevents distant normal sparkle, so glossy dielectrics (ice, gems,
        // polished marble, glazed tile) can safely reach 0.20 while rough stone/wood/cloth stay at their authored 0.70-0.92.
        const float rough_floor = (rtmaterial.x > 7.5 && rtmaterial.x < 9.5) ? 0.06 : lerp(0.20, 0.06, metallic);
        roughness = clamp(rm.x + mattint.w, rough_floor, 1.0);
    }
    if (mask & 4u) {
        const float2 he = material_tex(mat_he, uv, gx, gy).rg;
        emis = he.y * matmap.z;
        // Micro-cavity / crevice AO from authored height map (0 = deep mortar/crack, 0.5 = flat face, 1 = raised bevel).
        // Fade with texel footprint so distant surfaces never alias or darken artificially.
        uint hw, hh, hl;
        mat_he.GetDimensions(0, hw, hh, hl);
        const float2 hsize = max(float2(hw, hh), float2(1.0, 1.0)) * exp2(float(mask >> 4));   // size of the full chain
        const float hfoot = max(length(duv_dx * hsize), length(duv_dy * hsize));
        const float hresolve = 1.0 - smoothstep(1.2, 4.0, hfoot);
        const float cav_raw = lerp(0.62, 1.04, smoothstep(0.18, 0.68, he.x));
        cavity = lerp(1.0, cav_raw, hresolve);
    }
    albedo = mattint.rgb;
    if (mask & 8u) {
        const float4 al = material_tex(mat_al, uv, gx, gy);
        albedo *= lerp(float3(1.0, 1.0, 1.0), clamp(al.rgb / max(base, 0.04), 0.0, 4.0), al.a);
    }
    return true;
}
#endif
// fog share of a surface (0 = none), as colour_base applies it
float fog_share(VsOut i) {
    if (!((flags & F_FOG) && (flags & F_FOG_ON))) return 0.0;
    return saturate(fog_factor(1.0 / max(i.cur.w, 1e-6)));
}

// DAC gamma table (33 knots per channel, linear between), 8-bit input, 0..1 output
float gamma1(float c8, int ch) {
    float i = clamp(floor(c8 / 8.0), 0.0, 31.0);
    float fr = c8 - i * 8.0;
    int a = ch * 33 + (int)i, b = a + 1;
    return (gam[a >> 2][a & 3] * (8.0 - fr) + gam[b >> 2][b & 3] * fr) / 8.0 / 255.0;
}
float2 mist_interval(float y, float dy, float floor, float ceiling) {
    if (abs(dy) < 0.0001) return (y > floor && y < ceiling) ? float2(0, 1) : float2(0, 0);
    const float2 t = (float2(floor, ceiling) - y) / dy;
    return saturate(float2(min(t.x, t.y), max(t.x, t.y)));
}

float3 apply_realm_air(float3 colour, float3 vp) {
    const float3 delta = float3(dot(world_x.xyz, vp), dot(world_y.xyz, vp), dot(world_z.xyz, vp));
    const float3 camera = float3(world_x.w, world_y.w, world_z.w);
    if (atmosphere.z > 0.5) {
        // slow realm-coloured drift of the light: a hue shift towards the realm tint, not a brightness swing
        const float2 p = camera.xz + delta.xz;
        const float drift = sin(dot(p, float2(0.24, 0.17)) + jit.z * 0.72);
        const float3 hue = atmosphere_tint.rgb - dot(atmosphere_tint.rgb, float3(0.2126, 0.7152, 0.0722));
        colour *= 1.0 + hue * (0.05 + 0.04 * drift);
    }
    if (atmosphere.x < 0.5) return colour;
    const float distance = length(vp);
    const float2 low = mist_interval(camera.y, delta.y, atmosphere.y - 0.18, atmosphere.y + 0.74);
    const float2 high = mist_interval(camera.y, delta.y, atmosphere.y + 0.74, atmosphere.y + 2.8);
    const float2 p = camera.xz + delta.xz * (0.5 * (low.x + low.y));
    const float2 q = camera.xz + delta.xz * (0.5 * (high.x + high.y));
    const float tendrils = 0.55 + 0.40 * sin(dot(p, float2(0.48, 0.24)) - jit.z * 0.85 +
                                            sin(p.y * 0.62 + jit.z * 0.43));
    const float veil = 0.62 + 0.32 * sin(dot(q, float2(-0.14, 0.32)) + jit.z * 0.61);
    // Path length inside each layer, bounded: a ray that crosses the layer towards a surface far below the floor
    // (an abyss, a lava pit, the sky level's void) must not collect a whole wall of mist. The mist lies on the
    // floor: surfaces more than a short way below it receive none.
    const float surface_y = camera.y + delta.y;
    const float on_floor = saturate(1.0 - (atmosphere.y - 0.18 - surface_y) / 1.2);
    // 2026-11-26: upper layer 0.006 (was 0.020), cap 0.16 (was 0.38): seen from the steep game camera every ray crosses the
    // upper layer, so it laid a grey veil over the level and every character in it (hero saturation 0.50 -> 0.33 in the forest)
    const float depth = min(distance * (low.y - low.x), 6.0) * tendrils * 0.070 +
                        min(distance * (high.y - high.x), 10.0) * veil * 0.006;
    float opacity = min(0.16, 1.0 - exp2(-depth * on_floor * 1.4427));
    // glowing surfaces (lava, fire) shine through the mist
    opacity *= 1.0 - 0.6 * smoothstep(0.55, 0.95, max(colour.r, max(colour.g, colour.b)));
    return lerp(colour, atmosphere_tint.rgb * 0.66, opacity);
}

// ---- summoning (kSummoningEffects; rtpad1 bits 8..15 form progress, 16..23 generator glow, colour in rtpad0 bits 0..23)
// A spawned creature forms from the floor up through a noise front with a burning edge; a generator glows from its
// crevices and rim with its heartbeat. Emission for the ray-traced composite is left in g_summon_emit.
static float g_summon_emit = 0.0;
float summon_hash(float3 p) {
    p = frac(p * 0.3183099 + 0.1);
    p *= 17.0;
    return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}
float summon_noise(float3 x) {
    const float3 i = floor(x);
    float3 f = frac(x);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(lerp(summon_hash(i), summon_hash(i + float3(1, 0, 0)), f.x),
                     lerp(summon_hash(i + float3(0, 1, 0)), summon_hash(i + float3(1, 1, 0)), f.x), f.y),
                lerp(lerp(summon_hash(i + float3(0, 0, 1)), summon_hash(i + float3(1, 0, 1)), f.x),
                     lerp(summon_hash(i + float3(0, 1, 1)), summon_hash(i + float3(1, 1, 1)), f.x), f.y), f.z);
}
// 0 = not forming; else the distance (0..1) of this pixel behind the forming front (1 = on the front). Discards
// the part of the body that has not formed yet.
float summon_front(VsOut i) {
    const uint q = (rtpad1 >> 8u) & 255u;
    if (q == 0u || (flags & (F_SCREEN | F_EXACT | F_PARTICLE))) return 0.0;
    const float p = float(q) / 255.0;
    const float3 rel = i.vp.xyz - summon_origin.xyz;
    const float h = saturate(dot(rel, summon_up.xyz) * summon_origin.w);
    const float3 np = rel * summon_up.w;
    const float n = summon_noise(np) * 0.64 + summon_noise(np * 2.71 + 7.3) * 0.36;
    const float field = h * 0.58 + n * 0.42;
    const float cut = p * 1.18 - 0.09;
    if (field > cut) discard;
    return saturate(1.0 - (cut - field) / 0.12);
}
float3 summon_light(float3 c, float3 base, float3 nrm, VsOut i, float front) {
    g_summon_emit = 0.0;
    const uint q = (rtpad1 >> 8u) & 255u, gq = (rtpad1 >> 16u) & 255u;
    if ((q == 0u && gq == 0u) || (flags & (F_SCREEN | F_EXACT | F_PARTICLE))) return c;
    const float3 col = float3(rtpad0 & 255u, (rtpad0 >> 8u) & 255u, (rtpad0 >> 16u) & 255u) / 255.0;
    const float rim = pow(1.0 - abs(dot(nrm, normalize(i.vp.xyz))), 2.0);
    if (q != 0u) {
        const float p = float(q) / 255.0;
        const float young = (1.0 - p) * (1.0 - p);
        // the new body is energy first: tinted towards the summoning colour, then its own texture
        c = lerp(c, col * (0.6 + 0.4 * dot(base, float3(0.3, 0.5, 0.2))), young * 0.55);
        const float edge = front * front;
        const float3 hot = lerp(col, float3(1.0, 1.0, 1.0), edge * edge * 0.55);
        c += hot * edge * 2.6 + col * rim * young * 1.1;
        g_summon_emit = saturate(edge + young * 0.5);
    }
    if (gq != 0u) {
        const float glow = float(gq) / 255.0;
        // energy seeping from the dark crevices of the model and along its silhouette
        const float lum = dot(base, float3(0.2126, 0.7152, 0.0722));
        const float crevice = saturate(1.0 - lum * 1.5);
        // veins of energy crawling up the model (ridges of a slowly rising noise field), stronger with the glow
        const float3 vp = i.local_pos * 0.9 + float3(0.0, -jit.z * 0.55, 0.0);
        const float ridge = 1.0 - abs(summon_noise(vp) * 2.0 - 1.0);
        const float veins = pow(ridge, 7.0) * smoothstep(0.15, 0.6, glow);
        c = lerp(c, c * (1.0 - 0.35 * glow) , glow * 0.5);                      // the body darkens under its own light
        c += col * glow * (0.16 + 0.70 * crevice + 1.0 * rim) + lerp(col, float3(1, 1, 1), 0.35) * veins * glow * 1.8;
        g_summon_emit = max(g_summon_emit, saturate(glow * (0.5 + 0.5 * crevice) + veins * glow));
    }
    return c;
}

// Procedural gothic post beacon (BEACONBRIGHT on Sky/Spire docks, rtpad2 bit 29): replaces the 16x32 stepped flipbook
// (and its occasional corrupt opaque frame) with a crisp forged-iron post, lantern collar/finial, and continuously pulsing
// crimson-rose beacon glow + micro-rays. Never samples tex0, so corrupt frames cannot leak through.
static const uint RT_BEACON_CARD = 0x20000000u;
float beacon_card_solid(float2 uv, out float collar_mask, out float cap_mask, out float cage_mask) {
    const float dx = uv.x - 0.5;
    const float ax = abs(dx);
    const float v = uv.y;
    // Tapered forged-iron shaft from base (v=1) to lantern collar (v=0.28)
    const float shaft_t = saturate((v - 0.28) / 0.72);
    const float shaft_w = lerp(0.044, 0.068, shaft_t);
    const float shaft = smoothstep(shaft_w + 0.008, shaft_w - 0.008, ax) * smoothstep(0.265, 0.295, v);
    // Flared wrought-iron lantern socket / collar under the glowing globe (v ~ 0.245..0.305)
    const float col_y = (v - 0.272) / 0.032;
    const float col_w = 0.086 * sqrt(saturate(1.0 - col_y * col_y * 0.55));
    collar_mask = smoothstep(col_w + 0.008, col_w - 0.008, ax) * smoothstep(1.15, 0.75, abs(col_y));
    // Small gothic finial cap above the globe (v ~ 0.085..0.135)
    const float cap_t = saturate((v - 0.085) / 0.050);
    const float cap_w = lerp(0.006, 0.072, pow(cap_t, 0.75));
    cap_mask = smoothstep(cap_w + 0.007, cap_w - 0.007, ax) * smoothstep(0.080, 0.095, v) * smoothstep(0.142, 0.128, v);
    // Subtle lantern cage side bars framing the glass globe (v ~ 0.13..0.26)
    const float rib = smoothstep(0.011, 0.004, abs(ax - 0.054)) * smoothstep(0.125, 0.145, v) * smoothstep(0.268, 0.248, v);
    cage_mask = rib;
    return saturate(max(max(shaft, collar_mask), max(cap_mask, cage_mask * 0.78)));
}
float4 beacon_card_light(VsOut i) {
    const float2 uv = saturate((flags & F_AFFINE) ? i.uvn : i.uv);
    const float t = particle.x;
    const float seed = particle.y;
    // Smooth continuous lighthouse pulse (~0.95 Hz, synchronized with dynamic light in scene_emitters.inl)
    const float wave = 0.5 - 0.5 * cos(frac(t * 0.95) * 6.2831853);
    const float pulse = pow(saturate(wave), 1.65);
    const float shimmer = 0.95 + 0.05 * sin(t * 17.3 + seed * 41.0) * cos(t * 11.7 + seed * 23.0);
    const float p = (0.14 + 0.86 * pulse) * shimmer;

    float collar_m, cap_m, cage_m;
    const float solid = beacon_card_solid(uv, collar_m, cap_m, cage_m);
    const float dx = uv.x - 0.5;
    const float v = uv.y;
    const float shaft_w = lerp(0.044, 0.068, saturate((v - 0.28) / 0.72));
    const float nx = clamp(dx / max(shaft_w, 0.02), -1.0, 1.0);
    const float nz = sqrt(saturate(1.0 - nx * nx));

    // Shaded forged-iron / aged-bronze post + warm top-down light from the beacon above
    float3 metal = lerp(float3(0.05, 0.035, 0.028), float3(0.19, 0.13, 0.085), pow(nz, 2.4));
    metal += float3(0.04, 0.055, 0.08) * pow(saturate(-nx * 0.7 + 0.3), 2.8);   // subtle cool moonlight rim
    const float collar_bevel = collar_m * smoothstep(0.290, 0.255, v);
    const float cap_under = cap_m * smoothstep(0.108, 0.135, v);
    const float shaft_lit = exp(-max(v - 0.26, 0.0) * 5.8) * (0.30 + 0.70 * nz);
    const float3 warm_reflect = float3(1.00, 0.28, 0.24) * p;
    metal += warm_reflect * (shaft_lit * 0.65 + collar_bevel * 1.15 + cap_under * 0.95 + cage_m * 0.75);
    const float fogk = fog_share(i);
    metal = lerp(metal, fogc.rgb, fogk * 0.75);

    // World-isotropic coordinates around the glass globe centre (0.5, 0.195) on the tall post card
    const float2 q = float2(dx, (v - 0.195) * 3.35);
    const float r = length(q);
    // Strict radial window before quad boundary (r = 0.48) so edges never clip
    const float edge_mask = smoothstep(0.48, 0.24, r);
    // Incandescent filament core + inner ruby-rose corona + soft atmospheric halo
    const float core = exp(-r * r * 115.0) * (0.32 + 1.05 * p);
    const float inner = exp(-r * r * 22.0) * (0.22 + 1.05 * p);
    const float halo = pow(saturate(1.0 - r / 0.47), 2.4) * (0.12 + 0.92 * p) * edge_mask;
    // Delicate starlight micro-rays at peak flare
    const float ray_h = exp(-abs(q.y) * 38.0) * exp(-abs(q.x) * 5.8);
    const float ray_v = exp(-abs(q.x) * 40.0) * exp(-abs(q.y) * 6.5);
    const float2 qr = float2(q.x + q.y, q.x - q.y) * 0.70710678;
    const float ray_d = (exp(-abs(qr.y) * 48.0) * exp(-abs(qr.x) * 8.5) + exp(-abs(qr.x) * 48.0) * exp(-abs(qr.y) * 8.5)) * 0.48;
    const float rays = (ray_h + ray_v * 0.72 + ray_d) * pulse * pulse * shimmer * smoothstep(0.45, 0.14, r);

    const float3 col_halo = float3(0.96, 0.16, 0.26);
    const float3 col_inner = float3(1.00, 0.42, 0.44);
    const float3 col_core = float3(1.00, 0.94, 0.90);
    float3 light = col_halo * halo * 1.30 + col_inner * inner * 1.10 + col_core * core * 1.35 + lerp(col_inner, col_core, 0.55) * rays * 0.85;
    light *= (1.0 - fogk * 0.85);
    return float4(metal * solid + light, solid);
}

// Lamp / lantern / hearth glow cards (F_GLOW_CARD: the Sky decks' post beacons BEACONBRIGHT, lamps, lanterns, candles,
// the hearth fire logs H_FIREWOOD, the fire-portal sheets FIRE_PORT_BK*), re-made. The arcade draws them alpha-blended
// (SRC_ALPHA / INV_SRC_ALPHA): when a beacon pulses down its colour falls while the card's alpha stays, so the card
// painted a dark / fog-grey square over the water and deck behind it. One card holds both kinds of texel: solid art (the
// beacon's pole, candle sticks, the hearth's logs) and light (glow, flame). pso() blends premultiplied (ONE /
// INV_SRC_ALPHA): the solid share keeps its own shaded colour and covers what is behind; the light share only adds, so
// it can never darken the background. The light: a softened core with a white-hot centre and a wide halo from a blurred
// mip, in the art's own hue; the draw's own Voodoo combine evaluated for a white texel gives the arcade tint and pulse;
// distance fog fades it. Returns premultiplied rgb and the solid coverage.
float glow_emissive_share(float3 rgb) { return smoothstep(0.42, 0.82, max(rgb.r, max(rgb.g, rgb.b))); }
float4 glow_card_light(VsOut i, float3 shaded) {
    if ((rtpad2 & RT_BEACON_CARD) != 0u) return beacon_card_light(i);
    const float2 uv = (flags & F_AFFINE) ? i.uvn : i.uv;
    const float4 sharp = tex0.SampleBias(s_cc, uv, 0.75);
    const float4 soft = tex0.SampleBias(s_cc, uv, 3.0);
    const float4 gain = voodoo_combine(float3(1.0, 1.0, 1.0), 1.0, i.col);     // arcade tint x pulse of this draw
    const float e_sharp = glow_emissive_share(sharp.rgb), e_soft = glow_emissive_share(soft.rgb);
    const float sharp_max = max(sharp.r, max(sharp.g, sharp.b));
    const float near_glow = smoothstep(0.2, 0.55, soft.a * max(soft.r, max(soft.g, soft.b)));   // inside the glow's falloff
    // pole, sticks, logs: drawn as surface; the dark ring of the glow art is not a surface (it darkened the water behind)
    // only the translucent rim texels (alpha well below 1) are faded when dark: a dark but opaque texel (dark wood, a log, a pole)
    // is surface and keeps its coverage
    const float rim = 1.0 - smoothstep(0.55, 0.9, sharp.a);
    const float dark_fade = lerp(1.0, smoothstep(0.05, 0.2, sharp_max) * (1.0 - 0.85 * near_glow * (1.0 - smoothstep(0.2, 0.4, sharp_max))), rim);
    const float solid = saturate(sharp.a * (1.0 - e_sharp)) * dark_fade;
    const float3 hue = soft.rgb / max(max(soft.r, max(soft.g, soft.b)), 1e-3);
    const float core_d = sharp.a * e_sharp * max(sharp.r, max(sharp.g, sharp.b));
    const float halo_d = soft.a * e_soft * max(soft.r, max(soft.g, soft.b));
    const float core = core_d * core_d * core_d;                                // the bright centre, faint rays drop away
    const float halo = halo_d * (0.6 + 0.4 * halo_d);
    float3 light = hue * hue * halo * 1.25 + lerp(hue, float3(1.0, 1.0, 1.0), 0.4) * core * 0.75;
    light *= gain.rgb * gain.a * (1.0 - fog_share(i));
    return float4(shaded * solid + light, solid);
}
// the card owns the ray-tracing G-buffer where its texel is at least half opaque (PSRT)
bool glow_card_owns(VsOut i) {
    if ((rtpad2 & RT_BEACON_CARD) != 0u) {
        float c1, c2, c3;
        return beacon_card_solid(saturate((flags & F_AFFINE) ? i.uvn : i.uv), c1, c2, c3) >= 0.5;
    }
    return tex0.SampleBias(s_cc, (flags & F_AFFINE) ? i.uvn : i.uv, 0.75).a >= 0.5;
}

// The first three helpers are also used by storm_light with water off.
)HLSL"
#include "scene_shaders_fluids.inl"
R"HLSL(
float4 hub_living_fx(float2 uv_packed, float4 col, float tm, float mode) {
    const float2 id = floor(uv_packed);
    const float2 q = frac(uv_packed);
    const float2 p = q * 2.0 - 1.0;
    const float2 seed = float2(id.x * 13.7 + id.y * 5.3, id.y * 19.1 + id.x * 7.9);
    if (mode < 2.5) {
        // Living curling mist / ground fog wisps (domain-warped multi-octave fBm + self-shadowed rim)
        const float t = tm * 0.15;
        const float2 w = float2(hub_fbm(p * 1.45 + seed + float2(t * 0.65, -t * 0.25), 3),
                                hub_fbm(p * 1.45 + seed + float2(5.2 - t * 0.45, 1.3 + t * 0.35), 3)) - 0.5;
        const float n1 = hub_fbm(p * float2(1.85, 2.45) + w * 1.35 + seed + float2(t * 0.85, -t * 0.15), 4);
        const float n2 = hub_fbm(p * float2(3.10, 3.70) - w * 0.90 + seed * 1.7 + float2(-t * 0.55, t * 0.22), 3);
        const float raw = n1 * 0.64 + n2 * 0.36;
        const float r2 = dot(p, p);
        const float mask = smoothstep(0.98, 0.08, r2) * smoothstep(1.06, 0.16, r2 + dot(w, p) * 0.28);
        const float dens = smoothstep(0.20, 0.82, raw) * mask;
        const float n_up = hub_fbm((p + float2(0.06, -0.16)) * float2(1.85, 2.45) + w * 1.35 + seed + float2(t * 0.85, -t * 0.15), 3);
        const float lit = saturate(0.56 + 1.45 * (n1 - n_up) + 0.28 * (-p.y));
        const float rim = exp(-abs(dens - 0.34) * 5.5) * saturate(0.55 - p.y * 0.7) * mask;
        return float4(col.rgb * (0.48 + 0.74 * lit + 0.26 * rim), saturate(col.a * dens));
    } else {
        // Living volumetric billowing clouds / storm banks / volcanic plumes
        const float t = tm * 0.085;
        const float r2 = p.x * p.x * 0.88 + (p.y > 0.0 ? p.y * p.y * 1.50 : p.y * p.y * 0.86);
        const float mask = smoothstep(0.98, 0.06, r2);
        const float2 w = float2(hub_fbm(p * 1.60 + seed + float2(t * 0.45, -t * 0.20), 2),
                                hub_fbm(p * 1.60 + seed + float2(4.1 - t * 0.35, 2.7 + t * 0.25), 2)) - 0.5;
        const float f1 = hub_fbm(p * 2.15 + w * 0.95 + seed + float2(t * 0.35, -t * 0.12), 4);
        const float f2 = 1.0 - abs(hub_fbm(p * 3.50 - w * 0.65 + seed * 1.3 + float2(-t * 0.22, t * 0.18), 3) * 2.0 - 1.0);
        const float raw = f1 * 0.68 + f2 * 0.32;
        const float dens = saturate((raw * 1.35 - 0.24) * 2.0) * mask * smoothstep(0.98, 0.20, r2 + (0.50 - raw) * 0.35);
        const float f_up = hub_fbm((p + float2(0.08, -0.18)) * 2.15 + w * 0.95 + seed + float2(t * 0.35, -t * 0.12), 3);
        const float shade = saturate(0.36 + 1.55 * (f1 - f_up) + 0.38 * (-p.y));
        const float powder = 0.66 + 0.34 * (1.0 - exp(-dens * 3.0));
        const float rim = saturate(1.0 - dens * 1.35) * saturate(0.50 - p.y) * mask * 0.30;
        return float4(col.rgb * ((0.38 + 0.82 * shade) * powder + rim), saturate(col.a * dens));
    }
}
#endif

// Moving gaps in the cloud deck project onto the level, including when the
// steep play camera cannot see the sky. Keep actors out of the shadow wash.
float3 storm_light(float3 c, VsOut i, float3 n, float fog) {
    const float3 wp = fl_world(i);
    const float up = saturate(dot(n, world_y.xyz));
    const float rim = 1.0 - saturate(dot(n, normalize(-i.vp.xyz)));
    const float strength = dyn_wx2.w * (1.0 - fog);
    const float3 moon = float3(0.55, 0.73, 1.0);
    const float open_air = RELIGHT_OPEN_AIR;      // the light-mapped world, and under the lighting mood the props standing in it
    if (open_air > 0.0) {
        // Constant advection velocity. Modulating velocity by the current
        // gust here would jump the shadow position on long-running levels.
        const float2 drift = storm_wind.xy * jit.z;
        const float2 p = (wp.xz + wp.y * float2(0.29, -0.16) - drift) * 0.063;
        float cover = fl_noise(p);
        [branch] if (storm_wind.w > 1.5) {
            const float2 wisp = float2(p.x + p.y, p.y - p.x) * 1.76 - drift * 0.035;
            cover = cover * 0.72 + fl_noise(wisp + 17.4) * 0.28;
        }
        const float bank = smoothstep(0.21, 0.76, cover);
        const float peak = max(c.r, max(c.g, c.b));
        // Leave firelight, spell pools and hot texture details luminous.
        const float fire = smoothstep(0.12, 0.53, c.r - c.b) * smoothstep(0.42, 0.85, c.r);
        const float amount = saturate(strength * 0.78) * open_air * (1.0 - max(fire, smoothstep(0.62, 1.0, peak)));
        const float3 shade = dyn_wx2.x < 1.5 ? float3(0.50, 0.63, 0.82) :
                             dyn_wx2.x < 2.5 ? float3(0.62, 0.75, 0.90) :
                             dyn_wx2.x < 3.5 ? float3(0.88, 0.62, 0.56) : float3(0.92, 0.74, 0.60);
        const float3 shaft = dyn_wx2.x < 2.5 ? moon :
                             dyn_wx2.x < 3.5 ? float3(1.0, 0.29, 0.08) : float3(1.0, 0.68, 0.33);
        const float occlusion = (0.50 + 0.35 * bank) * (0.88 + 0.12 * storm_wind.z);
        // The indirect light cools under eaves too. Only direct glints and
        // precipitation have hard silhouettes at the shelter boundary.
        const float luma = dot(c, float3(0.22,0.69,0.09));
        c = lerp(c, luma.xxx, amount * (dyn_wx2.x < 1.5 ? 0.20 : 0.10));
        c *= lerp(1.0, shade, amount * occlusion);
        const float opening = (1.0 - bank) * (1.0 - bank);
        c += shaft * amount * opening * (0.010 + peak * 0.17) * (0.3 + 0.7 * up);
    }
    // Cold edge light ties characters and architecture to the discharge.
    // The wet-surface shader adds the sharper specular glint separately.
    const float edge = rim * rim * (0.2 + 0.8 * up);
    [branch] if (dyn_wx.w > 0.0) {
        const float direct = wx_surface_exposure(wp);
        c += moon * dyn_wx.w * ((0.042 * up + 0.14 * edge) * direct + 0.17 * c) * (1.0 - fog);
    }
    return c;
}

PsOut shade_pixel(VsOut i, out float3 base) {
    g_rt_cache = (ShadeRtCache)0;
    g_rt_cache.relief_gain = 1.0;
    g_rt_cache.map_albedo = float3(1, 1, 1);
    g_stain_mul = 1.0;
    g_stain_add = float3(0.0, 0.0, 0.0);
#ifdef GDL_SLIME
    if (slime_draw_px()) return slime_shade(i, base);     // living slime card (scene_slime_shaders.h)
#endif
    PsOut o;
#ifdef GDL_SLIME
    o.depth = i.pos.z;
#endif
#ifndef GDL_SOLID_OPAQUE
    // Additive hero sprites own neither surface lighting nor motion. A
    // zero rim must stay zero even with the arcade blend bias switched on.
    if ((flags & F_HOST_GLOW) && spfx.w < -.5) {
        base = 0;
        o.col = float4(hero_spark(i.uv, i.col), 1.);
        o.mv = 0;
        g_rt_cache.n_gbuf = float3(0., 0., 1.);   // PSRT still encodes a normal (its G-buffer write is masked for these draws)
        return o;
    }
#endif
#ifdef GDL_SOLID_OPAQUE
    const float summon_at = 0.0;
    float4 ca = colour_base(i, base);
#else
    const float summon_at = summon_front(i);   // before any texture or lighting work: unformed pixels are discarded
    float4 ca;
    if (flags & F_HOST_GLOW) {
        base = i.col.rgb;
        if (spfx.w > 1.5) {
            ca = hub_living_fx(i.uv, i.col, spfx.z, spfx.w);
        } else {
            const float4 falloff = tex0.Sample(s_cc, i.uv);
            ca = float4(i.col.rgb * falloff.rgb, i.col.a * falloff.a);
            if (flags & F_ALPHA_MASK1) {   // realm hub heat haze (scene_realm_hub_fx.h kHeat): rg = screen offset (1080p pixels), the copy of the picture in t2
                const int2 sp = clamp(int2(i.pos.xy + i.col.rg * falloff.a * (rt.y / 1080.0)), int2(0, 0), int2(rt.xy) - 1);
                ca = float4(dsttex.Load(int3(sp, 0)).rgb, i.col.a * falloff.a);
            } else if (flags & F_ENV1) {   // realm-hub heat haze (scene_realm_hub_fx.h kHaze): the copied picture, rippled; r amplitude, g phase (whole turns, so it loops seamlessly), b ripple scale
                const float s = rt.y / 1080.0, ph = i.col.g * 6.2831853, k = (0.6 + i.col.b) / s;
                const float2 q = i.pos.xy;
                const float2 off = float2(sin(q.y * 0.19 * k + ph) + 0.55 * sin(q.y * 0.43 * k - ph * 2.0 + q.x * 0.031 * k),
                                          0.45 * sin(q.x * 0.11 * k + ph) + 0.35 * sin(q.y * 0.27 * k - ph)) * i.col.r * 7.0 * s;
                ca = float4(dsttex.Load(int3(clamp(int2(q + off), int2(0, 0), int2(rt.xy) - 1), 0)).rgb, i.col.a * falloff.a);
                base = ca.rgb;
            }
        }
    } else {
        ca = colour_base(i, base);
    }
#endif
    float3 c = ca.rgb;
    float a = ca.a;
#if defined(GDL_PARALLAX) && !defined(GDL_NO_PARALLAX)
    if (!(flags & (F_SCREEN | F_EXACT))) c = relief_apply(c, base, i);   // never on the 2D layer (HUD, text, menus)
#endif
#ifdef GDL_SOLID_OPAQUE
    const bool scene_surface = true;
#else
    const bool scene_surface = !(flags & (F_SCREEN | F_EXACT));
#endif
    const float fog_s = fog_share(i);
    g_rt_cache.fog_s = fog_s;
    const float vp_len2 = dot(i.vp.xyz, i.vp.xyz);
    const float3 view_dir = vp_len2 > 1e-12 ? -i.vp.xyz * rsqrt(vp_len2) : float3(0, 0, -1);
    const float material_class = rtmaterial.x;
    const float3 vp_dx = ddx(i.vp.xyz), vp_dy = ddy(i.vp.xyz);
    float3 ng = cross(vp_dy, vp_dx);
    float lg = length(ng);
    ng = lg > 1e-12 ? ng / lg : float3(0, 0, -1);
    if (dot(ng, i.vp.xyz) > 0.0) ng = -ng;
    g_rt_cache.vp_dx = vp_dx; g_rt_cache.vp_dy = vp_dy; g_rt_cache.ng = ng;
    float3 nrm = ng;
    float lr = length(i.nv.xyz);
    if (lr > 0.1) { nrm = i.nv.xyz / lr; if (dot(nrm, ng) < 0.0) nrm = -nrm; }
    if (rtmaterial.x >= 7.5 && rtmaterial.x < 8.5) {
        float w0 = sin(i.vp.x * 0.72 + i.vp.z * 0.13 + jit.z * 1.9);
        float w1 = cos(i.vp.y * 0.61 - i.vp.z * 0.11 + jit.z * 1.5);
        nrm = normalize(nrm + float3(w0, w1, w0 + w1) * 0.055);
    }
    float roughness = rtmaterial.y;
    float emission = rtmaterial.w;
    float map_cavity = 1.0;
#ifdef GDL_MATERIAL_MAPS
    float metallic = rtmaterial.z;
    float map_relief, map_emis;
    float3 map_albedo;
    const bool maps = apply_material_maps(i, base, vp_dx, vp_dy, nrm, roughness, metallic, map_relief, map_emis, map_albedo, map_cavity);
    float reliefGain = 1.0;
    if (!maps) {
        reliefGain = derive_pbr_detail(i, base, nrm, roughness, emission);
        map_cavity = saturate(reliefGain);
    }
    if (maps) {
        const float cav_ao = lerp(0.84, 1.03, saturate(map_cavity));
        const float3 eff_albedo = map_albedo * cav_ao;
        c *= lerp(eff_albedo, float3(1.0, 1.0, 1.0), fog_s);
        map_albedo = eff_albedo;
    }
    g_rt_cache.maps = maps;
    g_rt_cache.metal = metallic;
    g_rt_cache.map_albedo = map_albedo;
    g_rt_cache.map_emis = map_emis;
#else
    float reliefGain = derive_pbr_detail(i, base, nrm, roughness, emission);
    map_cavity = saturate(reliefGain);
    g_rt_cache.metal = metallic;
#endif
    // Geometric Specular AA (Toksvig / Kaplanyan-Hill): widen roughness where screen-space normals vary rapidly
    // across a pixel quad, eliminating distant specular sparkle while keeping close-up glossy materials crisp.
    {
        const float3 dn_dx = ddx(nrm), dn_dy = ddy(nrm);
        const float n_var = max(dot(dn_dx, dn_dx), dot(dn_dy, dn_dy));
        if (scene_surface && visual.x > 0.5)
            roughness = sqrt(saturate(roughness * roughness + min(n_var * 0.35, 0.18)));
    }
    g_rt_cache.n_gbuf = nrm;
    g_rt_cache.roughness = roughness;
    g_rt_cache.emission = emission;
    g_rt_cache.relief_gain = reliefGain;
    if (visual.y > 1.5 && scene_surface) {
        // Arcade fog can be additive-only. Preserve its colour contribution
        // while still lighting the diffuse image underneath.
        c += (c - min(c, fogc.rgb * fog_s)) * (reliefGain - 1.0);
        if ((flags & F_PARTICLE) || material_class == 4.0) {
            if (blend_src == 4 && blend_dst == 1)
                c += c * (1.0 - saturate(c)) * smoothstep(0.25, 0.85, texture_luma(c)) * 0.35;
        }
    }
#if defined(GDL_WEATHERING) && !defined(GDL_NO_WEATHERING)
    // surface weathering (scene_weathering.h): grime, damp, puddles, moss on the static world; albedo, roughness and normal change before the lobes
    if (scene_surface) c = weathering_apply(i, c, base, nrm, roughness);
#endif
    if (scene_surface && visual.x > 0.5 &&
#if defined(GDL_CHARACTER_SHADING) && !defined(GDL_NO_CHAR)
        !character_draw() &&           // character pixels get their own lobes (character_shade)
#endif
        material_class >= 0.5 && material_class <= 9.5 &&
        material_class != 4.0 && material_class != 6.0) {
        const float3 view = view_dir;
        // The normal must face the viewer (the world's derived normal faced away, so n.v and n.h were zero) and
        // the light vector of the capture is the direction the light travels (MBDrawObject shade mode 3 uses
        // -dot(n, light)); the highlight needs the direction towards the light. Both errors kept the lobe at zero.
        if (dot(nrm, view) < 0.0) nrm = -nrm;
        const float3 raw_light_direction = -light.xyz;
        const float light_length = length(raw_light_direction);
        // Baked light already in the pixel (light map, pre-lit shade): highlights appear only where the art is lit,
        // so dark dungeon corners keep their shadows and the active light cannot shine through baked occlusion.
        const float baked = saturate(texture_luma(c) / max(texture_luma(base), 0.04));
        const float lit_share = smoothstep(0.10, 0.65, baked) * (1.0 - fog_s);
        const float spec_occ = lerp(0.35, 1.0, saturate(map_cavity));
        const float3 f0 = lerp(float3(0.04, 0.04, 0.04), base, metallic);
        // Metallic diffuse energy conservation: real metals absorb diffuse and reflect through their tinted specular
        if (metallic > 0.05) c *= 1.0 - 0.28 * metallic * (1.0 - fog_s);
        if (light_length > 0.1 && lit_share > 0.0) {
            const float3 light_direction = raw_light_direction / light_length;
            const float ndotl = saturate(dot(nrm, light_direction));
            const float3 half_direction = normalize(view + light_direction);
            const float ndoth = saturate(dot(nrm, half_direction));
            const float omv = 1.0 - saturate(dot(view, half_direction));
            const float omv2 = omv * omv;
            const float omv5 = omv2 * omv2 * omv;
            if (visual.y > 1.5) {
                // GGX distribution, correlated Smith visibility, roughness-aware Fresnel, and rough-metal multi-scatter compensation.
                float nv = max(abs(dot(nrm, view)), 0.02);
                float alpha = max(roughness * roughness, 0.025);
                float a2 = alpha * alpha;
                float d = ndoth * ndoth * (a2 - 1.0) + 1.0;
                float distribution = a2 / max(3.14159 * d * d, 0.0001);
                float visibility = 0.5 / max(ndotl * sqrt(nv * nv * (1.0 - a2) + a2) +
                                             nv * sqrt(ndotl * ndotl * (1.0 - a2) + a2), 0.001);
                float3 reflectance = f0 + (max((1.0 - roughness).xxx, f0) - f0) * omv5;
                float3 ms_comp = 1.0 + f0 * (0.45 * roughness * roughness * metallic);
                float cap = lerp(0.40, 0.72, metallic);
                float3 highlight = min(cap, distribution * visibility * reflectance * ms_comp * ndotl);
                c += highlight * saturate(light.w) * lit_share * spec_occ;
            } else {
                const float fresnel = 0.04 + 0.96 * omv5;
                const float specular_power = lerp(96.0, 8.0, saturate(roughness));
                const float3 specular = f0 * (0.15 + 0.85 * fresnel) * pow(ndoth, specular_power) * (specular_power + 8.0) / 25.0 *
                                        ndotl * saturate(light.w) * lit_share * spec_occ;
                c += min(specular * (0.30 + 0.50 * metallic), 0.30);
            }
#ifdef GDL_MATERIAL_MAPS
            // authored normal map: the change it makes to N.L modulates the baked light (bounded, only where it is lit)
            c *= 1.0 + clamp(map_relief * 0.32, -0.14, 0.14) * lit_share;
#endif
        }
        // Physically-based roughness-weighted Specular IBL (sky / horizon / ground hemisphere along R = reflect(-V, N))
        if (visual.w > 0.0 && !(flags & F_HOST_GLOW)) {
            const float3 refl = reflect(-view, nrm);
            const float r_up = dot(world_y.xyz, refl);
            const float3 ibl_sky = lerp(performance.yzw, fogc.rgb, 0.30) + float3(0.06, 0.06, 0.07);
            const float3 ibl_gnd = fogc.rgb * 0.38 + float3(0.015, 0.015, 0.018);
            const float3 ibl_hor = lerp(ibl_gnd, ibl_sky, 0.58) * (1.0 + 0.25 * (1.0 - roughness));
            const float band = 0.22 + roughness * 0.52;
            const float3 ibl_env = r_up >= 0.0 ? lerp(ibl_hor, ibl_sky, smoothstep(0.0, band, r_up))
                                               : lerp(ibl_hor, ibl_gnd, smoothstep(0.0, band, -r_up));
            const float ndotv = saturate(dot(nrm, view));
            const float omnv = 1.0 - ndotv, omnv2 = omnv * omnv;
            const float3 f_env = f0 + (max((1.0 - roughness).xxx, f0) - f0) * (omnv2 * omnv2 * omnv);
            const float gloss_w = saturate(1.0 - roughness * 0.78);
            const float ibl_gain = lerp(0.24, 0.62, metallic) * (0.65 + 0.35 * saturate(visual.w));
            c += min(ibl_env * f_env * gloss_w * ibl_gain, 0.45) * spec_occ * (0.20 + 0.80 * lit_share) * (1.0 - fog_s);
        }
        c += base * emission * 0.22;
    }
#ifdef GDL_MATERIAL_MAPS
    // authored emissive mask: lava, torches, runes and gems add their own colour (fog-free); bloom and the ray-traced
    // emitters pick it up
    if (maps && map_emis > 0.0) c += base * map_emis * 0.3 * (1.0 - fog_s);
#endif
#if defined(GDL_CHARACTER_SHADING) && !defined(GDL_NO_CHAR)
    // next-gen character shading: per-texel skin / metal / cloth / hair / leather / gem lobes, light-relative rim (scene_character.inl)
    if (scene_surface && character_draw()) {
        const CharMat cm = character_material(i, base, (rtpad0 & CHAR_ULTRA) != 0u);
        g_rt_cache.cm_rough = cm.rough; g_rt_cache.cm_hair = cm.hair;
        g_rt_cache.cm_metal = cm.metal; g_rt_cache.cm_skin = cm.skin; g_rt_cache.cm_emit = cm.eye_glow;
        g_rt_cache.cm_n = character_normal(i, g_rt_cache.n_gbuf, cm);
        g_rt_cache.has_cm = true;
        c = character_shade(i, c, base, nrm, cm);
    }
#endif
    // Environment lighting: a world-space sky/ground hemisphere (the normal was taken in view space before, where
    // "up" tilts with the game's steep camera, and the terms were 0.4 to 1.8 percent: invisible). The sky colour is
    // the level's clear colour, the ground a darker fog colour; dark realms stay dark because both are authored.
    float3 env_n = nrm;
    if (dot(env_n, i.vp.xyz) > 0.0) env_n = -env_n;          // facing the camera
    const float env_up = dot(world_y.xyz, env_n);
    const float3 env_sky = lerp(performance.yzw, fogc.rgb, 0.35);
    const float3 env_ground = fogc.rgb * 0.45;
    if (scene_surface && visual.w > 0.0 && !(flags & F_HOST_GLOW) && rtmaterial.x < 4.5 && rtmaterial.x != 4.0) {
        const float hemi = saturate(env_up * 0.5 + 0.5);
        const float3 environment = lerp(env_ground, env_sky, hemi);
        // shape: surfaces facing the sky a little brighter, overhangs a little darker (never below 88 percent)
        c *= 1.0 + (hemi - 0.5) * (0.10 + 0.08 * visual.w) * (1.0 - fog_s);
        // fill: albedo lit by the environment, bounded, kept out of fog (attenuated on metals which reflect via specular IBL)
        c += base * environment * (0.05 + 0.05 * visual.w) * (1.0 - metallic * 0.75) * (1.0 - fog_s);
    } else if (scene_surface && visual.w > 0.0 && material_class >= 6.5 && material_class < 8.5) {
        const float facing = saturate(dot(env_n, view_dir));
        const float3 environment = lerp(env_ground, env_sky, saturate(env_up * 0.5 + 0.5));
        c += environment * (0.04 + 0.025 * visual.w) * pow(1.0 - facing, 3.0);
    }
    if (scene_surface && visual.z > 0.5 && (material_class >= 7.5 && material_class <= 9.5) && !(flags & F_WATER)) {
        const float3 view = view_dir;
        const float facing = saturate(dot(nrm, view));
        const float fresnel = 0.018 + 0.982 * pow(1.0 - facing, 5.0);
        int2 behind_px = clamp(int2(i.pos.xy) + int2(round(nrm.x * 3.0), round(nrm.y * 3.0)),
                               int2(0, 0), int2(rt.xy) - 1);
        float3 behind = dsttex.Load(int3(behind_px, 0)).rgb;
        float3 refracted;
        float opacity;
        if (material_class < 8.5) {
            const float depth_distance = max(i.cur.w / max(screen.z, 1e-3), 1.0);
            const float3 absorption = exp(-float3(0.045, 0.018, 0.008) * min(depth_distance * 0.0025, 2.5));
            refracted = behind * absorption;
            opacity = max(a, 0.30);
        } else {
            refracted = behind * lerp(float3(0.98, 0.99, 1.0), c, 0.08);
            opacity = max(a, 0.16);
        }
        const float3 reflected = lerp(fogc.rgb * 0.9,
                                      lerp(performance.yzw, light.xyz * 0.2 + performance.yzw, 0.45),
                                      saturate(nrm.y * 0.5 + 0.5));
        c = lerp(c, lerp(refracted, reflected, saturate(fresnel * 0.82 + 0.03)), 0.72);
        a = opacity;
    }
#ifndef GDL_SOLID_OPAQUE
    if ((flags & F_SOFT) != 0u) {
        // Soft shaft: the picture behind the surface ends the shaft. depth copy = reverse-Z (near / z), t3 holds it for this draw.
        // The fade runs over a stretch of view depth (a few units plus a share of the distance); nothing behind a nearer surface.
        const int2 spx = clamp(int2(i.pos.xy), int2(0, 0), int2(rt.xy) - 1);
        const float sd = mat_n.Load(int3(spx, 0)).r;
        const float zscene = sd > 0.0 ? screen.z / sd : 1.0e4;
        const float zhere = i.vp.z;
        const float fade_len = spfx.y > 0.0 ? spfx.y * (1.0 + 0.02 * zhere) : 6.0 + 0.04 * zhere;   // special_fx effects: their own fade length
        const float soft = saturate((zscene - zhere) / fade_len);
        const float shape = soft * soft * (3.0 - 2.0 * soft);
        a *= shape;
        if (blend_src == 4) c *= shape;
    }
#endif
#ifdef GDL_FLUIDS
#if defined(GDL_FLUID_LAVA) || defined(GDL_FLUID_ICE) || defined(GDL_FLUID_MISC)      // fluid surfaces get their own pixel shader (scene_renderer.cpp pso()): the heavy lava / ice / goo code stays out of the one every other draw runs (register pressure)
    if (scene_surface && ((rtpad2 >> 12u) & 3u) != 0u) {
        const uint fluid_kind = (rtpad2 >> 12u) & 3u;
        // the second draw of ice and opaque water into the water targets (flush_water, solid run) needs the surface (normal, depth, gloss) only: its colour is not used
        if (!(flags & F_WATER)) {
        // one pixel shader per kind (GDL_FLUID_LAVA / _ICE / _MISC): each keeps only its own shading code, so the others do not cost registers
#ifdef GDL_FLUID_LAVA
        if (fluid_kind == 1u) c = lava_shade(i, c, base, nrm);
#endif
#ifdef GDL_FLUID_ICE
        if (fluid_kind == 2u) c = ice_shade(i, c, base, nrm);
#endif
#ifdef GDL_FLUID_MISC
        if (fluid_kind == 3u && ((rtpad2 >> 17u) & 1u) == 0u) c = water_surface_shade(i, c, base, nrm);
#endif
        }
    } else if (scene_surface && ((rtpad2 >> 18u) & 7u) != 0u) {
#ifdef GDL_FLUID_MISC
        c = goo_shade(i, c, base, nrm);
#endif
    }
    else
#endif
#ifndef GDL_WATER_PASS
    {
        [branch] if (scene_surface && (lava_n.y > 0.5 || lava_n.z > 0.5) && lava_n.x > 0.5 && material_class != 4.0 && material_class != 6.0 &&
                     !(flags & (F_PARTICLE | F_HOST_GLOW | F_WATER))) {
            // the glow & animated molten caustic up-lighting ripples of lava on nearby cavern walls, arches and bosses
            const float glow = lava_glow_sum(i, nrm);
            [branch] if (glow > 0.003) {
                const float caust_foot = max(length(vp_dx), length(vp_dy));
                const float3 wp = fl_world(i);
                const float ripple = env_caustic_pattern(float2(wp.x * 0.85 + wp.z * 0.45, wp.y * 0.9 - wp.z * 0.35), jit.z * 0.75, caust_foot);
                if (lava_n.y > 0.5)
                    c += base * float3(1.0, 0.36, 0.07) * glow * (0.72 + 0.35 * ripple) * (0.93 + 0.07 * sin(jit.z * 2.9 + dot(i.vp.xz, float2(0.7, 0.4)))) * (1.0 - fog_s);
                else
                    c += base * float3(1.0, 0.42, 0.10) * (glow * ripple * 0.34) * (1.0 - fog_s);
            }
        }
        [branch] if (scene_surface && water_n.y > 0.01 && water_n.x > 0.5 && material_class != 4.0 && material_class != 6.0 &&
                     !(flags & (F_PARTICLE | F_HOST_GLOW | F_WATER))) {
            const float caust_foot = max(length(vp_dx), length(vp_dy));
            c += water_caustics_add(i, nrm, base, caust_foot);
        }
    }
#endif
#endif
#ifdef GDL_SLIME_GLOW
    // the nearest living slimes light the floor and walls round them (scene_slime_shaders.h)
    // and leave goo on the floor: contact shadow and wet halo, trails, death splats; acid trap pools get the goo surface
    if (scene_surface && (rtpad2 & 4194304u) != 0u) c = slime_pool_shade(i, c, base, nrm);
    else if (scene_surface && !(flags & (F_PARTICLE | F_HOST_GLOW | F_WATER))) {
        if (slime_n.x > 0.5) c += slime_floor_glow(i, nrm, base);
        if (slime_n.x + slime_m.x + slime_m.y > 0.5) c = slime_floor_marks(i, c, base, nrm);
    }
#endif
    [branch] if (dyn_wx2.w > 0.0 && scene_surface && (RELIGHT_OPEN_AIR > 0.0 || (rtclass != 0u && dyn_wx.w > 0.0)) &&
                 ((blend_src == 4u && blend_dst == 0u) || (blend_src == 1u && blend_dst == 5u)) &&
                 !(flags & (F_PARTICLE | F_HOST_GLOW | F_WATER | F_GLOW_CARD)) &&
                 material_class != 4.0 && material_class != 6.0)
        c = storm_light(c, i, nrm, fog_s);
    if (scene_surface) c = apply_gore_stains(c, i);                          // never on the 2D layer (HUD, text, menus)
    if (scene_surface && (rtpad1 >> 8u) != 0u) c = summon_light(c, base, nrm, i, summon_at);
#ifdef GDL_SLIME_SPAWNER
    // living slime spawners (scene_slime_spawner.inl): the generator mesh, then the wet green-lit floor round it
    if (scene_surface && (rtpad1 >> 24u) != 0u) c = ssp_shade(i, c, base, nrm);
    if (scene_surface && sspawn_n.x > 0.5) c = ssp_floor(i, c, base, nrm);
#endif
    if (scene_surface && (rtpad1 & 255u) != 0u) {
        const float3 hit = float3(rtpad0 & 255u, (rtpad0 >> 8u) & 255u, (rtpad0 >> 16u) & 255u) / 255.0;
        const float strength = float(rtpad1 & 255u) / 255.0;
        const float rim = 1.0 - abs(dot(nrm, view_dir));
        // Keep the texture visible through the strike and let the edge linger.
        c = lerp(c, hit, strength * strength * 0.32) + hit * saturate(rim) * strength * (0.62 - 0.14 * strength);
    }
    if (scene_surface && (atmosphere.x + atmosphere.z > 0.5))
        c = apply_realm_air(c, i.vp.xyz);
#ifndef GDL_SOLID_OPAQUE
    if ((flags & F_PARTICLE) && finish.w > 0.5) {
        float coverage = smoothstep(0.0, 1.0, saturate(a));
        // Keep the game's blend alpha, including faint trails and multiply effects.
        if (blend_src == 2 && blend_dst == 0) {
            // smoke that darkens what lies behind it: the arcade's card is a square with round corners, and on the sea behind the ship of
            // sky-k2 it read as one. Torn lobes with a soft rim, another shape for every puff (uv2.x = its ring slot)
            const float2 q = (i.uv - 0.5) * 2.0;
            const float3 at = float3(q * 1.35, i.uv2.x * 3.71 + particle.z * 41.0 + jit.z * 0.20);
            const float torn = summon_noise(at) * 0.62 + summon_noise(at * 2.3 + 17.0) * 0.38;
            const float body = smoothstep(0.02, 0.62, 1.04 - length(q) - (torn - 0.5) * 1.25);
            c = lerp(float3(1.0, 1.0, 1.0), c, lerp(0.82, 0.93, particle.y) * body * 0.80);
        }
        else if (finish.w > 1.5 && blend_src == 4 && blend_dst == 1)
            c = saturate(c * (1.0 + (0.08 + particle.y * 0.08) * coverage));
    }
#endif
    if ((scene_surface || (flags & F_WORLD_FAN)) && spfx.x > 0.0) {
        // special_fx L1: the hot texels of a recognised additive effect lift towards white-hot. Only the brightness of texels
        // that are already bright changes: the drawn shape, timing and colours of the art stay as authored.
        const float peak = max(c.r, max(c.g, c.b));
        const float hot = smoothstep(spfx.z, 1.0, peak);
        c = c * (1.0 + spfx.x * hot) + (hot * hot * spfx.x * 0.25 * peak);
    }
#ifndef GDL_SOLID_OPAQUE
    // 2D layer of its own (rt.w = 1): it is composited after the delivery pass, so its draws go through the
    // DAC table here (exact for opaque pixels; translucent 2D blends in output space, the arcade before the table)
    // HD HUD pack art (spfx.w = 1) is authored as a display image and skips the table: the lift washes it out.
    if ((flags & F_NOJIT) && rt.w > 0.5 && spfx.w < 0.5) {
        float3 s = saturate(c) * 255.0;
        c = float3(gamma1(s.r, 0), gamma1(s.g, 1), gamma1(s.b, 2));
    }
    // glow cards leave here premultiplied for pso()'s ONE / INV_SRC_ALPHA (no 5-6-5 rounding or blend-bias term)
    const bool glow_drawn = (flags & F_GLOW_CARD) && !(flags & F_EXACT);
    if (glow_drawn) { const float4 g = glow_card_light(i, c); c = g.rgb; a = g.a; }
    else if (rt.z > 0.5 || (flags & F_EXACT)) {
        // exact path: destination from the copy, dither subtraction, integer factors, dithered
        // 5-6-5 store (MAME voodoo_render.cpp alpha_blend / dither_helper)
        int2 px = int2(i.pos.xy);
        int d = dither4[(px.y & 3) * 4 + (px.x & 3)];
        int3 dst = (int3)round(dsttex.Load(int3(px, 0)).rgb * 255.0);
        int sub = (15 - d) >> 1;
        dst += int3(sub, sub >> 1, sub);
        int3 src = (int3)floor(saturate(c) * 255.0 + 0.5);
        int sa = (int)floor(a * 255.0 + 0.5);
        int3 res;
        if (blend_src == 4 && blend_dst == 0) res = src;
        else {
            int3 sf = int3(256, 256, 256), df = int3(0, 0, 0);
            if (blend_src == 0) sf = 0; else if (blend_src == 1) sf = sa + 1; else if (blend_src == 2) sf = dst + 1;
            else if (blend_src == 5) sf = 256 - sa; else if (blend_src == 6) sf = 256 - dst;
            if (blend_dst == 1) df = sa + 1; else if (blend_dst == 2) df = src + 1; else if (blend_dst == 4) df = 256;
            else if (blend_dst == 5) df = 256 - sa; else if (blend_dst == 6) df = 256 - src;
            res = clamp((src * sf + dst * df) >> 8, 0, 255);
        }
        int r5 = min(((res.r << 1) - (res.r >> 4) + (res.r >> 7) + d) >> 4, 31);
        int g6 = min(((res.g << 2) - (res.g >> 4) + (res.g >> 6) + d) >> 4, 63);
        int b5 = min(((res.b << 1) - (res.b >> 4) + (res.b >> 7) + d) >> 4, 31);
        c = float3((r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2)) / 255.0;
        a = 1.0;
    }
    else
#endif
    if (smokep.w > 0.5 && !(flags & (F_NOJIT | F_WATER)) && (blend_src == 1 || blend_src == 4) && !(blend_src == 4 && blend_dst == 0)) {
        // Mean of the Voodoo blend that the float path leaves out (round 8): the destination read back from the
        // 5-6-5 buffer gets the dither subtraction ((15 - d) >> 1 on red and blue, half that on green: 3.5 / 1.5 / 3.5
        // levels on average) before it is multiplied by its factor, and the sum is truncated (>> 8: -0.5 level unless a = 1).
        // The pipeline blends with source factor ONE here (pso()), so the shader premultiplies and adds the term.
        float df = blend_dst == 5 ? 1.0 - a : (blend_dst == 4 ? 1.0 : (blend_dst == 1 ? a : 0.0));
        float3 bias = (float3(3.5, 1.5, 3.5) * df - (a < 0.998 ? 0.5 : 0.0)) / 255.0;   // a = 1: the source term is exact
        c = (blend_src == 1 ? c * a : c) + bias;
    }
    RELIGHT_FINAL(c, a, i, base, nrm);   // lighting mood: actor rim, unshadowed effect lights
    [branch] if (scene_surface && rtclass==1u && dot(ng,world_y.xyz)>.55 && rt.z<.5) {
        float contact=0;
        [unroll] for(uint j=0;j<4;++j){
            float4 h=sight[j];
            float3 delta=(i.vp.xyz-h.xyz)+.5*h.w*world_y.xyz;
            float y=dot(delta,world_y.xyz);
            float r2=dot(delta,delta)+6.0*y*y;
            contact=max(contact,saturate(1.0-r2/max(.001,.085*h.w*h.w))*step(.1,h.w));
        }
        c*=1.0-.19*contact*contact;
    }
    o.col = float4(c, a);
    // motion vector: previous minus current position, in target pixels, x right, y down
    // a point behind the previous camera (prv.w <= 0) has no previous screen position: zero motion, never inf / NaN into the upscaler
    float2 nc = i.cur.xy / i.cur.w, np = i.prv.w > 1e-4 ? i.prv.xy / i.prv.w : nc;
    o.mv = (np - nc) * float2(0.5 * rt.x, -0.5 * rt.y);
    return o;
}

PsOut PS(VsOut i) { float3 base; return shade_pixel(i, base); }

// ---- ray-traced lighting (runtime/gpu/rt): the picture as PS, plus the G-buffer of the opaque surface
// gbuffer: rg = octahedral view normal (facing the camera), b = class * 4 + direct shade, a = ambient shade.
// albedo:  rgb = base texel (before the light map), a = 1 - fog share
// material: r = class / 255, g = roughness, b = metallic, a = emission
// rtpad2 bit 31: an alpha-blended cut-out card (src alpha / 1 - src alpha, depth-writing, texture with holes; the forest
// trees of the realm-select hub). PSRT puts 0 / 1 in the alpha of the G-buffer targets and pso() blends them, so the card
// owns the G-buffer only where its texel is (nearly) opaque; the surface seen through the rest keeps its own.
static const uint RT_CUTOUT_CARD = 0x80000000u;
#ifdef GDL_SLIME
struct PsOutRT { float4 col : SV_Target0; float2 mv : SV_Target1; float4 gb : SV_Target2; float4 al : SV_Target3; float4 material : SV_Target4; float depth : SV_Depth; };
#else
struct PsOutRT { float4 col : SV_Target0; float2 mv : SV_Target1; float4 gb : SV_Target2; float4 al : SV_Target3; float4 material : SV_Target4; };
#endif
float2 oct_wrap(float2 v) { return (1.0 - abs(v.yx)) * float2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0); }
float2 oct_encode(float3 n) { n /= (abs(n.x) + abs(n.y) + abs(n.z)); return n.z >= 0.0 ? n.xy : oct_wrap(n.xy); }
#ifdef GDL_SOLID_OPAQUE
[earlydepthstencil]
#endif
PsOutRT PSRT(VsOut i) {
    float3 base;
    PsOut p = shade_pixel(i, base);
    const ShadeRtCache rc = g_rt_cache;
    PsOutRT o;
    o.col = p.col; o.mv = p.mv;
#ifdef GDL_SLIME
    o.depth = p.depth;
#endif
    float3 n = rc.n_gbuf;
    float roughness = rc.roughness;
    float emission = rc.emission;
    if (visual.y > 1.5) base *= rc.relief_gain;
#ifdef GDL_MATERIAL_MAPS
    if (rc.maps) { base *= rc.map_albedo; emission = max(emission, rc.map_emis); }
#endif
    uint cls = (flags & F_SCREEN) ? 0u : rtclass;
    o.gb = float4(oct_encode(n), cls * 4.0 + min(i.nv.w, 3.99), RELIGHT_AMBIENT(i));   // lighting mood: the ambient the picture was shaded with
    o.al = float4(saturate(base * g_stain_mul + g_stain_add), 1.0 - rc.fog_s);
    // Rays hit the arcade limbs, which can be outside the fitted skin.
    // Keep a small share of traced lighting on the portrait-lit surface
    // without weakening the shadow its proxy casts on other surfaces.
    if (fitted_hero_surface()) o.al.a *= .25;
    o.material = float4(saturate(rtmaterial.x / 255.0), saturate(rtmaterial.y),
                        saturate(rtmaterial.z), saturate(max(emission, g_summon_emit)));   // summoning glow is its own light
    if (visual.x > 0.5) o.material.g = saturate(roughness);
#if defined(GDL_WEATHERING) && !defined(GDL_NO_WEATHERING)
    weathering_gbuffer(o.gb, o.al, o.material, n);      // surface weathering (scene_weathering.h): the same albedo, roughness and normal for the ray-traced composite
#endif
#ifndef GDL_SOLID_OPAQUE
    if (flags & F_GLOW_CARD) {
        // luminous glow card (pso(): RGB written, alpha = blend factor only): the card owns the G-buffer where its texel is
        // at least half opaque, as class 0 (self-lit: the ray-traced composite leaves it as drawn); the surface seen through
        // the rest of the card keeps its own normal, class, albedo and material
        const float own = glow_card_owns(i) ? 1.0 : 0.0;
        o.gb = float4(o.gb.xy, 0.0, own);
        o.al.a = own;
        o.material = float4(o.material.x, o.material.y, o.material.z, own);
    }
#endif
#ifdef GDL_MATERIAL_MAPS
    if (rc.maps) o.material.b = saturate(rc.metal);
#endif
#if defined(GDL_CHARACTER_SHADING) && !defined(GDL_NO_CHAR)
    if (character_draw()) {
        // per-texel roughness / metal of the character for the ray-traced lights; metal armour reflects with RT Ultra (class 7)
        float cm_rough = rc.cm_rough, cm_hair = rc.cm_hair, cm_metal = rc.cm_metal, cm_skin = rc.cm_skin, cm_emit = rc.cm_emit;
        float3 cm_n = rc.cm_n;
        if (!rc.has_cm) {
            const CharMat cm = character_material(i, base, (rtpad0 & CHAR_ULTRA) != 0u);
            cm_rough = cm.rough; cm_hair = cm.hair; cm_metal = cm.metal; cm_skin = cm.skin; cm_emit = cm.eye_glow;
            cm_n = character_normal(i, n, cm);
        }
        o.material.g = saturate(cm_rough + cm_hair * 0.22);   // the strand highlight is raster; RT lights stay broad on hair
        o.material.b = saturate(cm_metal * 0.92);
        if (cm_emit > 0.05) o.material.a = max(o.material.a, saturate(cm_emit * 0.90));
        o.gb.xy = oct_encode(cm_n);                           // soft classes without the painted bump (no speckled RT N.L)
        if (rtmaterial.x != 7.0) {
            const float armour = smoothstep(0.80, 0.97, cm_metal);
            const float skin_w = saturate(cm_skin);
            if (armour > 0.07) o.material.r = (48.0 + round(armour * 7.0)) / 255.0;
            else if (skin_w > 0.07) o.material.r = (32.0 + round(skin_w * 7.0)) / 255.0;
        }
    }
#endif
    // De-lit albedo (scene_delit.inl, bloom.w = blend, 0 = off): reuse the light map already sampled in colour_base.
    if (bloom.w > 0.0 && rtclass == 1u && (flags & F_TEX1) && !(flags & F_SCREEN)) {
        const float3 lm = g_lm_sampled ? g_lm_rgb : sample_tex(tex1, i.uv2, ddx(i.uv2), ddy(i.uv2), (flags & F_CLAMP_S1) != 0, (flags & F_CLAMP_T1) != 0).rgb;
        o.material.a = max(o.material.a, saturate(bloom.w * texture_luma(RELIGHT_LM(lm))));
    }
#ifndef GDL_SOLID_OPAQUE
    if (rtpad2 & RT_CUTOUT_CARD) {
        // blend factors only (pso(): RGB written, alpha kept): the holes of the card leave the G-buffer behind them alone
        // only (nearly) opaque texels: a soft mist layer (the river haze of the forest hub, alpha 0.2..0.8) never owns it,
        // otherwise its pale albedo was relit as a flat beige panel
        const float own = p.col.a >= 0.9 ? 1.0 : 0.0;
        o.gb.w = own; o.al.a = own; o.material.a = own;
    }
#endif
#ifdef GDL_SLIME
    if (slime_draw_px()) {      // living slime card: the dome's normal and the glow of its core for the ray-traced light
        o.gb.xy = oct_encode(g_slime_n);
        o.material.a = saturate(max(o.material.a, g_slime_emit));
    }
#endif
#ifdef GDL_SLIME_GLOW
    if (dot(g_pool_n, g_pool_n) > 0.5) { o.gb.xy = oct_encode(g_pool_n); o.material.g = 0.08; }   // acid trap pool: its goo normal, glossy
#endif
#ifdef GDL_SLIME_SPAWNER
    if (g_ssp_k > 0.01) { o.gb.xy = oct_encode(normalize(lerp(n, g_ssp_n, g_ssp_k))); o.material.g = lerp(o.material.g, 0.06, g_ssp_k); }   // generator goo
#endif
    return o;
}

)HLSL"
#include "scene_shaders_water_post.inl"
R"HLSL(
)HLSL";

} // namespace gdl::scene_render
