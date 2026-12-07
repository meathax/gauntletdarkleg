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
    float4 matmap;               // authored material maps: map mask (1 normal, 2 rough/metal, 4 height/emissive, 8 albedo), normal strength, emissive gain, height scale
    float4 mattint;              // authored material maps: rgb albedo tint, a = roughness bias
    float4 relief;               // surface relief: strength (0 = none), depth (fraction of a texture tile), max steps, packed flags
    float4 summon_origin;        // summoning: floor point of a materialising creature (view space), w = 1 / height
    float4 summon_up;            // summoning: world up in view space, w = noise frequency
    float4 spfx;                 // special_fx L1 (special_fx/spfx_core.h): emissive gain (0 = off), soft-fade length, hot threshold; w = 1: 2D-layer HD HUD art (no DAC table)
    float4 slime0, slime1, slime2, slime3, slime4, slime5, slime6, slime7, slime8;   // living slime card (scene_slime_shaders.h; rtpad2 bit 21)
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
    float4 ripple_grid;          // 2D interactive ripple/trail grid: origin_x, origin_z, 1 / span, active (0/1)
#ifdef GDL_WEATHERING
    float4 weather[6];           // surface weathering (scene_weathering.h fill_frame): amounts, tints, baked-light range, floor map
#endif
};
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
};

float3 apply_gore_stains(float3 c, VsOut i) {
    [branch] if (!(flags & (F_SCREEN | F_EXACT)) && (rtpad2 & 1u) != 0u) {
        // Stable object-space multi-scale splatter with gravity drips and wet glossy clearcoat.
        const float nv_len = length(i.nv.xyz);
        const float3 N = nv_len > 1e-4 ? (i.nv.xyz / nv_len) : float3(0.0, 1.0, 0.0);
        const float3 V = normalize(-i.vp.xyz + float3(0.0, 0.0, 1e-4));
        const float3 H = normalize(float3(0.24, 0.86, -0.45) + V);
        const float wet_spec = pow(saturate(dot(N, H)), 26.0);
        [unroll] for (uint s = 0; s < 8; ++s) {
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
            // Deepen thick center of splash, add crisp wet meniscus glint
            float3 stained = c * 0.20 + pigment * (0.95 - 0.22 * blobs * falloff);
            float glint = wet_spec * ink * (0.28 + 0.22 * blobs);
            c = lerp(c, stained, ink) + float3(glint, glint * 0.72, glint * 0.72);
        }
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
    float3 pv = float3(dot(pmv0, p), dot(pmv1, p), dot(pmv2, p));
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
    o.nv = float4(rn, sh_direct / 255.0);
    o.vp = float4(v, (sh - sh_direct) / 255.0);
    o.pos.xy += jit.xy * o.pos.w;     // sub-pixel jitter; cur / prv stay unjittered
    return o;
}

#ifdef GDL_DISPLACE
// ---- true displacement of close architecture (parallax_relief = high): hardware tessellation of the drawn triangle, the
// vertices moved along the face normal by the authored height map. The border of every patch keeps weight 0, so the original
// edges, the neighbouring patches and the texture seams stay watertight; the tessellation factor follows the size of the edge
// on the screen, so far or small triangles stay as they are. Only draws the host marks (relief.w bit 8) take this path.
struct PatchTess { float edge[3] : SV_TessFactor; float inside : SV_InsideTessFactor; };
float patch_edge_pixels(float4 a, float4 b) {
    const float2 pa = a.xy / max(a.w, 1e-3), pb = b.xy / max(b.w, 1e-3);
    return length((pa - pb) * 0.5 * rt.xy);
}
PatchTess HSPatch(InputPatch<VsOut, 3> p) {
    PatchTess t;
    const uint rbits = (uint)(relief.w + 0.5);
    const float max_factor = float((rbits >> 9) & 15u);
    const bool ultra_disp = (rbits & 8192u) != 0u;
    const float near_w = min(p[0].cur.w, min(p[1].cur.w, p[2].cur.w));
    const float e0 = patch_edge_pixels(p[1].cur, p[2].cur), e1 = patch_edge_pixels(p[2].cur, p[0].cur), e2 = patch_edge_pixels(p[0].cur, p[1].cur);
    const bool usable = near_w > screen.z * 2.0;
    const float px_step = ultra_disp ? 13.5 : 20.0;
    t.edge[0] = usable ? clamp(e0 / px_step, 1.0, max_factor) : 1.0;
    t.edge[1] = usable ? clamp(e1 / px_step, 1.0, max_factor) : 1.0;
    t.edge[2] = usable ? clamp(e2 / px_step, 1.0, max_factor) : 1.0;
    t.inside = (t.edge[0] + t.edge[1] + t.edge[2]) * (1.0 / 3.0);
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
    o.pos = o.cur;
    float3 e1 = p[1].vp.xyz - p[0].vp.xyz, e2 = p[2].vp.xyz - p[0].vp.xyz;
    float3 n = cross(e1, e2);
    const float area = 0.5 * length(n);
    const float2 u1 = p[1].uv - p[0].uv, u2 = p[2].uv - p[0].uv;
    const float uv_area = 0.5 * abs(u1.x * u2.y - u1.y * u2.x);
    if (area > 1e-8 && uv_area > 1e-10 && relief.x > 0.0) {
        const bool ultra_disp = ((uint)(relief.w + 0.5) & 8192u) != 0u;
        n /= 2.0 * area;
        if (dot(n, -o.vp.xyz) < 0.0) n = -n;
        const float tile = sqrt(area / uv_area);                       // length of one texture tile
        const float border = smoothstep(0.0, ultra_disp ? 0.12 : 0.16, min(b.x, min(b.y, b.z)));
        const float distance_fade = 1.0 - smoothstep(ultra_disp ? 72.0 : 55.0, ultra_disp ? 135.0 : 120.0, o.vp.z);
        // The height is read at the mip whose texel matches the spacing of the tessellated vertices. Read finer than that
        // (it used to be a fixed 0.65 / 1.0) every vertex took an unrelated height, and the ring of vertices beside each
        // pinned patch border alternated up and down: saw teeth and stair steps along every edge and silhouette.
        uint he_w, he_h; mat_he.GetDimensions(he_w, he_h);
        const float uv_span = max(length(u1), max(length(u2), length(u2 - u1)));
        const float seg = max(min(t.inside, min(t.edge[0], min(t.edge[1], t.edge[2]))), 1.0);
        const float vertex_texels = uv_span * float(max(he_w, he_h)) / seg;
        const float h_lod = max(log2(max(vertex_texels, 1.0)) + 0.5, ultra_disp ? 0.65 : 1.0);
        const float h = mat_he.SampleLevel(s_ww, o.uv, h_lod).r;   // 1 = towards the viewer
        const float depth = (h - 0.5) * relief.y * (ultra_disp ? 1.12 : 1.0) * tile * relief.x * border * distance_fade;
        const float3 moved = o.vp.xyz + n * depth;
        const float4 cur_new = project(moved, viewp, screen.w > 0.5);
        o.prv += cur_new - o.cur;
        o.cur = cur_new;
        o.vp.xyz = moved;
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
struct PnPatchTess { float edge[3] : SV_TessFactor; float inside : SV_InsideTessFactor; };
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
PnPatchTess HSPNPatch(InputPatch<VsOut, 3> p) {
    PnPatchTess t;
    const float near_w = min(p[0].cur.w, min(p[1].cur.w, p[2].cur.w));
    const float dfade = 1.0 - smoothstep(42.0, 76.0, near_w);
    const bool usable = near_w > screen.z * 1.5 && dfade > 0.01 &&
                        dot(p[0].nv.xyz, p[0].nv.xyz) > 1e-5 &&
                        dot(p[1].nv.xyz, p[1].nv.xyz) > 1e-5 &&
                        dot(p[2].nv.xyz, p[2].nv.xyz) > 1e-5;
    if (!usable) { t.edge[0] = t.edge[1] = t.edge[2] = t.inside = 1.0; return t; }
    const float3 n0 = pn_safe_norm(p[0].nv.xyz), n1 = pn_safe_norm(p[1].nv.xyz), n2 = pn_safe_norm(p[2].nv.xyz);
    const float e0 = pn_edge_pixels(p[1].cur, p[2].cur), e1 = pn_edge_pixels(p[2].cur, p[0].cur), e2 = pn_edge_pixels(p[0].cur, p[1].cur);
    const float w0 = pn_edge_weight(n1, n2), w1 = pn_edge_weight(n2, n0), w2 = pn_edge_weight(n0, n1);
    const float c0 = sqrt(saturate(1.0 - dot(n1, n2)) * 4.5) * w0;
    const float c1 = sqrt(saturate(1.0 - dot(n2, n0)) * 4.5) * w1;
    const float c2 = sqrt(saturate(1.0 - dot(n0, n1)) * 4.5) * w2;
    t.edge[0] = clamp(1.0 + c0 * (e0 / 11.0) * dfade, 1.0, 5.0);
    t.edge[1] = clamp(1.0 + c1 * (e1 / 11.0) * dfade, 1.0, 5.0);
    t.edge[2] = clamp(1.0 + c2 * (e2 / 11.0) * dfade, 1.0, 5.0);
    t.inside = (t.edge[0] + t.edge[1] + t.edge[2]) * (1.0 / 3.0);
    return t;
}
[domain("tri")] [partitioning("fractional_even")] [outputtopology("triangle_cw")] [outputcontrolpoints(3)] [patchconstantfunc("HSPNPatch")]
VsOut HSPN(InputPatch<VsOut, 3> p, uint id : SV_OutputControlPointID) { return p[id]; }

float3 pn_ctrl_offset(float3 pa, float3 na, float3 pb, float w_edge, float dfade) {
    const float3 d = pb - pa;
    const float elen = length(d);
    float3 off = -dot(d, na) * na * (0.72 * w_edge * dfade * (1.0 / 3.0));
    const float olen = length(off);
    const float cap = 0.14 * elen;
    if (olen > cap && olen > 1e-6) off *= cap / olen;
    return off;
}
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
    const float l0 = dot(p[0].nv.xyz, p[0].nv.xyz), l1 = dot(p[1].nv.xyz, p[1].nv.xyz), l2 = dot(p[2].nv.xyz, p[2].nv.xyz);
    const float dfade = 1.0 - smoothstep(42.0, 76.0, o.vp.z);
    if (l0 > 1e-5 && l1 > 1e-5 && l2 > 1e-5 && dfade > 0.005) {
        const float3 p0 = p[0].vp.xyz, p1 = p[1].vp.xyz, p2 = p[2].vp.xyz;
        const float3 n0 = p[0].nv.xyz * rsqrt(l0), n1 = p[1].nv.xyz * rsqrt(l1), n2 = p[2].nv.xyz * rsqrt(l2);
        const float w01 = pn_edge_weight(n0, n1), w12 = pn_edge_weight(n1, n2), w20 = pn_edge_weight(n2, n0);
        const float3 b210 = (2.0 * p0 + p1) * (1.0 / 3.0) + pn_ctrl_offset(p0, n0, p1, w01, dfade);
        const float3 b120 = (2.0 * p1 + p0) * (1.0 / 3.0) + pn_ctrl_offset(p1, n1, p0, w01, dfade);
        const float3 b021 = (2.0 * p1 + p2) * (1.0 / 3.0) + pn_ctrl_offset(p1, n1, p2, w12, dfade);
        const float3 b012 = (2.0 * p2 + p1) * (1.0 / 3.0) + pn_ctrl_offset(p2, n2, p1, w12, dfade);
        const float3 b102 = (2.0 * p2 + p0) * (1.0 / 3.0) + pn_ctrl_offset(p2, n2, p0, w20, dfade);
        const float3 b201 = (2.0 * p0 + p2) * (1.0 / 3.0) + pn_ctrl_offset(p0, n0, p2, w20, dfade);
        const float3 E = (b210 + b120 + b021 + b012 + b102 + b201) * (1.0 / 6.0);
        const float3 V = (p0 + p1 + p2) * (1.0 / 3.0);
        const float3 b111 = E + (E - V) * 0.5;
        const float u = b.x, v = b.y, w = b.z;
        const float u2 = u * u, v2 = v * v, w2 = w * w;
        const float3 moved = p0 * (u2 * u) + p1 * (v2 * v) + p2 * (w2 * w) +
                             3.0 * (b210 * u2 * v + b120 * u * v2 + b021 * v2 * w + b012 * v * w2 + b102 * w2 * u + b201 * w * u2) +
                             6.0 * b111 * u * v * w;
        const float4 cur_new = project(moved, viewp, screen.w > 0.5);
        o.prv += cur_new - o.cur;
        o.cur = cur_new;
        o.vp.xyz = moved;
        // Quadratic PN normal interpolation: smooth specular highlights across curved armor and organic limbs
        const float3 d01 = p1 - p0, d12 = p2 - p1, d20 = p0 - p2;
        const float v01 = 2.0 * dot(d01, n0 + n1) / max(dot(d01, d01), 1e-5);
        const float v12 = 2.0 * dot(d12, n1 + n2) / max(dot(d12, d12), 1e-5);
        const float v20 = 2.0 * dot(d20, n2 + n0) / max(dot(d20, d20), 1e-5);
        const float3 n01 = pn_safe_norm(n0 + n1 - v01 * d01 * (w01 * dfade));
        const float3 n12 = pn_safe_norm(n1 + n2 - v12 * d12 * (w12 * dfade));
        const float3 n20 = pn_safe_norm(n2 + n0 - v20 * d20 * (w20 * dfade));
        const float3 qn = n0 * u2 + n1 * v2 + n2 * w2 + 2.0 * (n01 * u * v + n12 * v * w + n20 * w * u);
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
// The relief fades with the texel density (a joint smaller than a pixel is not relief) and with the grazing angle, and the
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
    float3 N = cross(dpy, dpx);
    const float nlen = length(N);
    if (nlen < 1e-12) return uv;
    N /= nlen;
    const float plen = max(length(P), 1e-3);
    const float3 V = -P / plen;
    if (dot(N, V) < 0.0) N = -N;
    const float ndv = dot(N, V);
    const float2 ux = ddx(uv), uy = ddy(uv);
    const float det = ux.x * uy.y - ux.y * uy.x;
    if (abs(det) < 1e-14) return uv;
    float3 pu = (uy.y * dpx - ux.y * dpy) / det;      // view-space length per texture-coordinate unit
    float3 pv = (ux.x * dpy - uy.x * dpx) / det;
    pu -= N * dot(N, pu); pv -= N * dot(N, pv);
    const float uu = dot(pu, pu), vv = dot(pv, pv), uvd = dot(pu, pv);
    const float gdet = uu * vv - uvd * uvd;
    if (uu <= 0.0 || vv <= 0.0 || gdet <= 1e-4 * uu * vv) return uv;
    const float tile = sqrt(0.5 * (uu + vv));          // length of one texture tile
    uint tw, th;
    tex0.GetDimensions(tw, th);
    const float2 tsize = float2(tw, th);
    const float footprint = max(length(ux * tsize), length(uy * tsize));
    const float edge = max(length(dpx), length(dpy)) / plen;
    const float strength = relief.x * (1.0 - smoothstep(0.7, 1.9, footprint)) * smoothstep(0.08, 0.32, ndv) *
                           (1.0 - smoothstep(0.08, 0.30, edge));
    if (strength < 0.02) return uv;
    const float depth_len = relief.y * tile;
    // eye ray: the uv shift at full depth (offset limited at grazing angles)
    float2 off = -relief_uv_of(V - N * ndv, pu, pv, uu, vv, uvd, gdet) * (depth_len / ndv);
    const float olen = length(off), omax = relief.y * 3.0;
    if (olen > omax) off *= omax / olen;
    off *= strength;
    if (length(off * tsize) < 0.25) return uv;
    const float base_lod = max(0.0, log2(max(footprint, 1e-4)));
    // authored height uses a 2.2x wider footprint (log2(2.2) = 1.1375) so fine grain is not relief
    const float h_lod = authored ? (base_lod + 1.1375) : base_lod;
    const float3 base_mip3 = authored ? float3(0, 0, 0) : tex0.SampleLevel(s_ww, uv + off * 0.5, 3.0).rgb;
    const float n_steps = max(lerp(relief.z * 0.4, relief.z, saturate(1.0 - ndv)), 3.0);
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
    const uint shadow_steps = (rflags >> 4) & 15u;
    if (shadow_steps > 0u && h_hit < 0.999) {
        const float3 L = normalize(-light.xyz);
        const float ndl = dot(N, L);
        if (ndl > 0.05 && light.w > 0.01) {
            float2 up = relief_uv_of(L - N * ndl, pu, pv, uu, vv, uvd, gdet) * (depth_len * (1.0 - h_hit) / ndl);
            const float ulen = length(up), umax = relief.y * 4.0;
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
#define RELIGHT_SHADE(c, i) (c)
#define RELIGHT_AMBIENT(i) (i.vp.w)
#define RELIGHT_FINAL(c, a, i, base, n)
#endif
static float3 g_lm_rgb = float3(0, 0, 0);
static bool g_lm_sampled = false;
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
    float4 comb = voodoo_combine(tex_rgb, tex_a, i.col);
    float3 c = RELIGHT_SHADE(comb.rgb, i);   // lighting mood: vertex shade / ambient remapped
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
    float3 tangent = ddy(i.vp.xyz) * duv_dx.y - ddx(i.vp.xyz) * duv_dy.y;
    float3 bitangent = ddx(i.vp.xyz) * duv_dy.x - ddy(i.vp.xyz) * duv_dx.x;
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
            float2 radius = texel * 3.0;
            float broad = 0.25 * (
                texture_luma(sample_tex_lod(tex0, uv + radius, detail_lod, clampS0, clampT0).rgb) +
                texture_luma(sample_tex_lod(tex0, uv - radius, detail_lod, clampS0, clampT0).rgb) +
                texture_luma(sample_tex_lod(tex0, uv + float2(radius.x,-radius.y), detail_lod, clampS0, clampT0).rgb) +
                texture_luma(sample_tex_lod(tex0, uv + float2(-radius.x,radius.y), detail_lod, clampS0, clampT0).rgb));
            ridge = clamp((centre - surround) + 0.85 * (centre - broad), -0.23, 0.23);
            ridge *= 1.0 - smoothstep(1.2, 4.0, footprint);
        }
        uint finishKind = (rtpad2 >> 1) & 0xFFu;   // bit 31 is RT_CUTOUT_CARD
        if (finishKind >= 1u && finishKind <= 5u) {
            // Material-specific micro-grain following original UVs; band-limited before Nyquist to avoid shimmer.
            float2 coord = uv / texel;
            float2 axis = finishKind == 3u ? float2(0.09, 0.77) :
                          finishKind == 4u ? float2(0.14, 0.88) :
                          finishKind == 2u ? float2(0.66, 0.19) : float2(0.57, 0.41);
            float phase = dot(coord, axis);
            float bandwidth = abs(dot(duv_dx / texel, axis)) + abs(dot(duv_dy / texel, axis));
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
bool apply_material_maps(VsOut i, float3 base, inout float3 n, inout float roughness, inout float metallic,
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
        const float3 px = ddx(i.vp.xyz), py = ddy(i.vp.xyz);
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
        const float2 hsize = max(float2(hw, hh), float2(1.0, 1.0));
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

#ifdef GDL_FLUIDS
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
uint fluid_tier() { return (rtpad2 >> 14u) & 3u; }      // water_quality: 1 standard, 2 enhanced, 3 ultra
float3 water_waves(float2 p, float t, uint tier, float2 fdir, float fs, float fphase);      // defined with the water pass below
float water_caustic(float2 p, float t, uint tier);
// flow of the scrolling texture of this draw (host: particle.xy = uv units per second) as a world direction and a speed in world units per second
void fluid_flow_dir(VsOut i, out float2 dir, out float speed) {
    dir = float2(1.0, 0.0); speed = 0.0;
    if (dot(particle.xy, particle.xy) < 1e-10) return;
    const float2 fuv = (flags & F_AFFINE) ? i.uvn : i.uv;
    const float2 fdx = ddx(fuv), fdy = ddy(fuv);
    const float fdet = fdx.x * fdy.y - fdx.y * fdy.x;
    if (abs(fdet) < 1e-14) return;
    const float3 pu = (fdy.y * ddx(i.vp.xyz) - fdx.y * ddy(i.vp.xyz)) / fdet;
    const float3 pv = (fdx.x * ddy(i.vp.xyz) - fdy.x * ddx(i.vp.xyz)) / fdet;
    // particle.xy is the velocity of the texture offset; the picture moves the other way (uv' = uv + offset), and the water flows with the picture
    const float3 wv = -(pu * particle.x + pv * particle.y);
    const float2 fw = float2(dot(world_x.xyz, wv), dot(world_z.xyz, wv));
    const float m = length(fw);
    if (m > 1e-4) { dir = fw / m; speed = min(m, 8.0); }      // world units per second
}
// how far the picture has travelled over the surface since the scroll began, as a world xz displacement (host: particle.zw = the unwrapped uv offset).
// Exact and continuous, unlike velocity * game time, which jumps whenever the per-frame velocity estimate changes.
float2 fluid_flow_shift(VsOut i) {
    if (dot(particle.zw, particle.zw) < 1e-12) return float2(0.0, 0.0);
    const float2 fuv = (flags & F_AFFINE) ? i.uvn : i.uv;
    const float2 fdx = ddx(fuv), fdy = ddy(fuv);
    const float fdet = fdx.x * fdy.y - fdx.y * fdy.x;
    if (abs(fdet) < 1e-14) return float2(0.0, 0.0);
    const float3 pu = (fdy.y * ddx(i.vp.xyz) - fdx.y * ddy(i.vp.xyz)) / fdet;
    const float3 pv = (fdx.x * ddy(i.vp.xyz) - fdy.x * ddx(i.vp.xyz)) / fdet;
    const float3 wv = -(pu * particle.z + pv * particle.w);
    return float2(dot(world_x.xyz, wv), dot(world_z.xyz, wv));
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
    const float3 dpdx = ddx(P), dpdy = ddy(P);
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
float ice_foot(float2 q) { return max(length(float2(ddx(q.x), ddx(q.y))), length(float2(ddy(q.x), ddy(q.y)))); }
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
    const float2 ps = float2(q.x * 0.10, q.y * 0.36) + float2(7.7, 3.1);
    const float n1s = lv_noise(ps);
    float sn = 0.0;
    if (n1s > 0.43) sn = (2.0 * n1s + lv_noise(float2(1.6 * ps.x + 1.2 * ps.y, -1.2 * ps.x + 1.6 * ps.y) + 17.3)) * (1.0 / 3.0);
    // drifts are broken up by a fine mottle: a solid white patch of several units reads as a glowing column (and mirrors like one)
    snow = smoothstep(0.62, 0.70, sn) * smoothstep(0.5, 0.85, up);
    // (soft, lower-frequency mottle: the former hard 2.3/unit holes made a leopard speckle that shimmered as the water drifted;
    // it fades to its mean where it gets too fine for the pixel)
    if (snow > 0.0) {
        const float mk = ice_detail(1.0 / 1.5, foot);
        const float w = 0.10 + 1.2 * foot * 1.5;                                    // edge width grows with the footprint
        const float m = smoothstep(0.50 - 0.20 - w, 0.50 + 0.20 + w, lv_noise(q * 1.5 + 17.0));
        snow *= lerp(0.70, 0.45 + 0.55 * m, mk) * 0.85;
    }
    gloss = saturate(1.0 - max(snow, frost * 0.85));
    return bumped ? lv_bump(n0, i.vp.xyz, ddx(H), ddy(H), 2.2) : n0;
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
    const float foot = max(length(float2(ddx(q.x), ddx(q.y))), length(float2(ddy(q.x), ddy(q.y))));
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
    const float3 deep = lerp(float3(0.40, 0.66, 0.92), float3(0.03, 0.20, 0.46), th);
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
    col = lerp(col, float3(0.84, 0.91, 0.97) * (0.40 + 0.60 * L) * crystal, frost * 0.80);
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

PsOut shade_pixel(VsOut i, out float3 base) {
    g_rt_cache = (ShadeRtCache)0;
    g_rt_cache.relief_gain = 1.0;
    g_rt_cache.map_albedo = float3(1, 1, 1);
#ifdef GDL_SLIME
    if (slime_draw_px()) return slime_shade(i, base);     // living slime card (scene_slime_shaders.h)
#endif
    PsOut o;
#ifdef GDL_SLIME
    o.depth = i.pos.z;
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
    const bool maps = apply_material_maps(i, base, nrm, roughness, metallic, map_relief, map_emis, map_albedo, map_cavity);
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
        const float3 view = normalize(-i.vp.xyz);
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
        const float facing = saturate(dot(env_n, normalize(-i.vp.xyz)));
        const float3 environment = lerp(env_ground, env_sky, saturate(env_up * 0.5 + 0.5));
        c += environment * (0.04 + 0.025 * visual.w) * pow(1.0 - facing, 3.0);
    }
    if (scene_surface && visual.z > 0.5 && (material_class >= 7.5 && material_class <= 9.5) && !(flags & F_WATER)) {
        const float3 view = normalize(-i.vp.xyz);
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
        const float caust_foot = max(length(vp_dx), length(vp_dy));
        [branch] if (scene_surface && (lava_n.y > 0.5 || lava_n.z > 0.5) && lava_n.x > 0.5 && material_class != 4.0 && material_class != 6.0 &&
                     !(flags & (F_PARTICLE | F_HOST_GLOW | F_WATER))) {
            // the glow & animated molten caustic up-lighting ripples of lava on nearby cavern walls, arches and bosses
            const float glow = lava_glow_sum(i, nrm);
            [branch] if (glow > 0.003) {
                const float3 wp = fl_world(i);
                const float ripple = env_caustic_pattern(float2(wp.x * 0.85 + wp.z * 0.45, wp.y * 0.9 - wp.z * 0.35), jit.z * 0.75, caust_foot);
                if (lava_n.y > 0.5)
                    c += base * float3(1.0, 0.36, 0.07) * glow * (0.72 + 0.35 * ripple) * (0.93 + 0.07 * sin(jit.z * 2.9 + dot(i.vp.xz, float2(0.7, 0.4)))) * (1.0 - fog_share(i));
                else
                    c += base * float3(1.0, 0.42, 0.10) * (glow * ripple * 0.34) * (1.0 - fog_share(i));
            }
        }
        [branch] if (scene_surface && water_n.y > 0.01 && water_n.x > 0.5 && material_class != 4.0 && material_class != 6.0 &&
                     !(flags & (F_PARTICLE | F_HOST_GLOW | F_WATER))) {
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
        const float rim = 1.0 - abs(dot(nrm, normalize(i.vp.xyz)));
        c = lerp(c, hit, strength * strength * 0.42) + hit * rim * strength * 0.48;
    }
    if (scene_surface && (atmosphere.x + atmosphere.z > 0.5))
        c = apply_realm_air(c, i.vp.xyz);
#ifndef GDL_SOLID_OPAQUE
    if ((flags & F_PARTICLE) && finish.w > 0.5) {
        float coverage = smoothstep(0.0, 1.0, saturate(a));
        // Keep the game's blend alpha, including faint trails and multiply effects.
        if (blend_src == 2 && blend_dst == 0)
            c = lerp(float3(1.0, 1.0, 1.0), c, lerp(0.82, 0.93, particle.y));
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
    o.col = float4(c, a);
    // motion vector: previous minus current position, in target pixels, x right, y down
    float2 nc = i.cur.xy / i.cur.w, np = i.prv.xy / i.prv.w;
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
    o.al = float4(saturate(apply_gore_stains(base, i)), 1.0 - rc.fog_s);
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

// ---- water (material class 8): deferred surface pass and resolve (docs/scene_render.md "Surface relief and water")
// PSWater draws the water batches into their own targets instead of blending them: target 0 = colour and alpha exactly as the
// arcade blend would take them (texture, light, fog), target 1 = wave normal (octahedral), view depth, coverage, target 2 =
// geometric normal. PSWaterResolve then replaces the picture of those pixels: animated wave normals, refraction of the picture
// behind (offset by the wave, refused where something stands in front of the water), absorption by the real thickness of the
// water (depth copy), caustics on the bed, fresnel reflection (screen space, sky fallback, ray traced when ready), sun glints,
// foam at shores and objects, and a soft shore edge. tier: 1 standard, 2 enhanced, 3 ultra (relief.x of the draw).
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
            float2 rg = float2(0.0, 0.0);
            [unroll] for (int rl = 0; rl < 2; ++rl) {
                const float sc = rl == 0 ? 1.25 : 1.95;
                const float2 rp = wp * sc + float2(rl * 13.7, rl * 7.1);
                const float2 cid = floor(rp);
                const float2 cf = frac(rp) - 0.5;
                const float rh = frac(sin(dot(cid, float2(127.1, 311.7)) + rl * 19.3) * 43758.5453);
                const float ph = frac(jit.z * (1.2 + rh * 0.5) + rh * 5.0);
                const float2 d = cf;
                const float dist = length(d);
                const float rr = ph * 0.45;
                const float de = (dist - rr) * 14.0;
                const float wv = cos((dist - rr) * 38.0) * (1.0 - ph) * (1.0 - ph) * exp(-(de * de));
                rg += (dist > 1e-4 ? d / dist : float2(0.0, 0.0)) * (wv * 0.28);
            }
            n = normalize(n + (world_x.xyz * rg.x + world_z.xyz * rg.y) * (dyn_wx.x * smoothstep(0.35, 0.8, up_facing)));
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
        const float3 nn = normalize(ngl + slope_view);
        const float2 tuv = (flags & F_AFFINE) ? i.uvn : i.uv;
        // macro colour: 13 taps in two rings, wide enough to average the lattice of caustic lines of the arcade texture away (the texture has
        // no mip chain without anisotropic filtering, so the blur is taken by hand)
        uint tw, th;
        tex0.GetDimensions(tw, th);
        const float2 btx = 1.0 / max(float2(tw, th), float2(1.0, 1.0));
        float3 blur = tex0.SampleLevel(s_ww, tuv, 0).rgb;
        [unroll] for (uint bk = 0; bk < 6; ++bk) {
            const float ba = float(bk) * 1.0471976;
            blur += tex0.SampleLevel(s_ww, tuv + float2(cos(ba), sin(ba)) * btx * 4.5, 0).rgb;
            blur += tex0.SampleLevel(s_ww, tuv + float2(cos(ba + 0.5235988), sin(ba + 0.5235988)) * btx * 10.0, 0).rgb;
        }
        blur *= 1.0 / 13.0;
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
// x (1 - fresnel) + the mirror (screen-space ray, the level's sky elsewhere, the ray-traced hit when ready) x fresnel + a GGX sun glitter, then foam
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
        const float caustic = water_caustic(float2(world_x.w + bed_delta.x, world_z.w + bed_delta.z), time, tier);
        bed *= 1.0 + (tier >= 3u ? 0.70 : tier == 2u ? 0.55 : 0.40) * caustic * exp(-path * 0.12) * (0.30 + 0.70 * sun) * flat_up;
        transmit = exp(-(clear_pool ? float3(0.030, 0.012, 0.008) : float3(0.34, 0.085, 0.045)) * path) * bed_vis;
        scatter = 1.0 - dot(transmit, float3(0.34, 0.33, 0.33));
    }
    // a bed that lies at the surface itself (a rope, a plank edge, the waterline of the bank) is not seen through water: it takes the colour of the water
    bed = lerp(body, bed, smoothstep(0.03, 0.45, dz));
    float3 refracted = bed * transmit + body * scatter;
    // shallows: sunlit turquoise where the bed is close
    if (has_bed) refracted += hue * lm * float3(0.55, 1.0, 1.0) * 0.45 * exp(-path * 0.55) * (0.4 + 0.6 * sun) * flat_up;

    // mirror: screen space where the ray finds the picture, the level's sky elsewhere, ray traced when ready
    float3 R = reflect(-V, n);
    {
        const float ru = dot(R, up);
        R = normalize(R - up * min(ru - 0.03, 0.0) * 1.5);
    }
    float3 refl = ocean_sky(R, up, L, sun, time);
    float4 rr = float4(0, 0, 0, 0);
    if (rt_on) rr = mat_rm.Load(int3(px, 0));      // ray-traced reflection: shaded hit, a = 1 hit
    if (tier >= 2u && (!rt_on || rr.a < 0.99)) {
        // the mirror ray follows the broad surface, not every ripple (per-pixel ripple rays hit and miss from frame to frame: flicker)
        float3 Rs = reflect(-V, normalize(lerp(ng, n, 0.30)));
        Rs = normalize(Rs - up * min(dot(Rs, up) - 0.03, 0.0) * 1.5);
        const float4 ssr = water_ssr(P + ng * 0.05, Rs, tier >= 3u ? 28u : 18u, true);
        refl = lerp(refl, ssr.rgb, ssr.a);
    }
    if (rt_on) refl = lerp(refl, rr.rgb, saturate(rr.a));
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
    float3 col = lerp(refracted, refl, saturate(fres)) + spec;
    if (relief.w > 2.5 && relief.w < 7.5) {       // test outputs: 3 reflection, 4 what is seen through the water, 5 fresnel, 6 thickness, 7 sun glitter
        const float dbg = relief.w;
        return float4(dbg < 3.5 ? refl : dbg < 4.5 ? refracted : dbg < 5.5 ? float3(fres, fres, fres) : dbg < 6.5 ? float3(path, path, path) / 8.0 : spec, 1.0);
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
    if (relief.w > 0.5) {       // test output (GDL_SCENE_FLUID_DEBUG): 1 = the water texture as drawn, 2 = the wave normal in world xz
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
        const float caustic = water_caustic(float2(world_x.w + bed_delta.x, world_z.w + bed_delta.z), time, tier);
        bed *= 1.0 + (tier >= 3u ? 0.80 : tier == 2u ? 0.65 : 0.50) * caustic * exp(-path * 0.10) * (0.35 + 0.65 * sun) *
                     saturate(dot(ng, up) * 2.0);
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

    // reflection: screen space where the ray finds the picture, the sky of the level elsewhere, ray traced when ready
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
    if (!rt_on || rr.a < 0.99) {
        // the mirror ray follows the broad surface, not every ripple: per-pixel ripple rays hit and miss from frame to frame (flicker)
        const float3 Rs = reflect(-V, normalize(lerp(ng, n, 0.30)));
        const float4 ssr = water_ssr(P + ng * 0.05, Rs, tier >= 3u ? 28u : (tier == 2u ? 20u : 12u), true);
        refl = lerp(sky, ssr.rgb, ssr.a);
    }
    if (rt_on) refl = lerp(refl, rr.rgb, saturate(rr.a));
    // sun glints: a narrow lobe of the light on the waves
    const float glint = pow(saturate(dot(R, to_light)), tier >= 2u ? 420.0 : 260.0) * sun * (tier >= 2u ? 2.6 : 1.8);
    refl += glint * float3(1.0, 0.96, 0.86);
    if ((flags & F_FOG) && (flags & F_FOG_ON)) refl = lerp(refl, fogc.rgb, saturate(fog_factor(1.0 / max(zs, 1e-3))));
    float3 col = lerp(refracted, refl, saturate(fres * 0.92));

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
    return float4(saturate(e / max(b, 1.0 / 255.0)), 1.0);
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
)HLSL";

} // namespace gdl::scene_render
