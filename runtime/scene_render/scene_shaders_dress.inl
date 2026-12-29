R"HLSL(
// ---- fitted heroes with a dress (hero_dress.h, docs/hero_detail.md): real materials in linear light. Appended to the scene
// shader by scene_hero_dress.inl, with entry points of its own. The free constants of a hero's draw hold:
//   matmap        surroundings (layer), their strength, display gamma, self-shadow layer + 1 (0 = none)
//   mattint       key light, exposure
//   relief        part flags (1 cutout, 4 cards, 8 first-person hands), coverage (0 solid, 1 alpha to coverage, 2 dither), texture, room level
//   stain_sphere  0..2 view space to the self-shadow map; 3: its size, normal offset, depth of the map in units, bias
//   stain_pigment 0 sky light, 1 ground light, 2 back light, 3 the team's rim. [3].w marks the select stage.
static const float3 kKey = {1.62, 1.22, 0.86}, kBack = {0.70, 1.02, 1.50};        // torches; moonlight from behind
static const float3 kSky = {0.050, 0.066, 0.098}, kFloor = {0.034, 0.024, 0.016}; // the cold air above, warm stone below
static const float kAir = 0.52, kTeam = 0.42;
Texture2DArray lib_normal : register(t3);
Texture2DArray lib_look : register(t4);
Texture2DArray air_map : register(t5);
Texture2D own_normal : register(t6);
Texture2DArray<float> self_shadow : register(t7);

struct HeroIn {
    float3 pos : POSITION; float2 uv : TEXCOORD0; float2 uv2 : TEXCOORD1; float3 nrm : NORMAL; float shade : TEXCOORD2;
    float3 was : POSITION1;
    int4 rest : REST; uint4 look : LOOK0; float4 tint : LOOK1;
};
struct HeroOut {
    VsOut v;                                       // local_pos: bind pose; lmg: tint
    nointerpolation uint what : TEXCOORD8;
    float4 wear : TEXCOORD9;                       // open, edge, grime, root to tip
    float gloss : TEXCOORD10;
};
HeroOut VSHero(HeroIn i) {
    VsIn q;
    q.pos = i.pos; q.uv = i.uv; q.uv2 = i.uv2; q.nrm = i.nrm; q.shade = i.shade; q.was = i.was;
    HeroOut o;
    o.v = VS(q);
    if ((uint(relief.x + 0.5) & 8u) != 0u) {
        // First-person viewmodels live in isotropic eye space; g.lens only rescales x/y to keep their own FOV on screen.
        // Keep shading position, normals, view ray, reflections, contact AO and self-shadows in isotropic eye space.
        o.v.vp.xyz = i.pos * mv2.z;
        o.v.nv.xyz = i.nrm;
    }
    o.v.local_pos = float3(i.rest.xyz) * (8.0 / 32767.0);
    o.v.lmg = i.tint.rgb * (255.0 / 128.0);
    o.what = i.look.x;
    o.wear = float4(float3(i.look.yzw) / 255.0, float(uint(i.rest.w) & 65535u) / 65535.0);
    o.gloss = i.tint.a - 128.0 / 255.0;
    return o;
}

// ---- the shadow a hero casts on himself: a map from the key light, one layer for each player
struct HeroShade { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
HeroShade VSHeroShadow(HeroIn i) {
    const float4 p = float4(i.pos, 1.0);
    const float4 v = float4(dot(mv0, p), dot(mv1, p), dot(mv2, p), 1.0);
    HeroShade o;
    const float3 s = float3(dot(stain_sphere[0], v), dot(stain_sphere[1], v), dot(stain_sphere[2], v));
    o.pos = float4(s.x * 2.0 - 1.0, 1.0 - s.y * 2.0, s.z, 1.0);
    o.uv = i.uv;
    return o;
}
void PSHeroShadow(HeroShade i) { if (tex0.Sample(s_ww, i.uv).a < 0.45) discard; }

float self_shade(float3 p, float3 n, out float thick) {
    thick = 0.0;
    [branch] if (matmap.w < 0.5) return 1.0;
    const float4 q = float4(p + n * stain_sphere[3].y, 1.0);
    const float3 s = float3(dot(stain_sphere[0], q), dot(stain_sphere[1], q), dot(stain_sphere[2], q));
    const float size = stain_sphere[3].x, z = s.z - stain_sphere[3].w;
    const float2 t = s.xy * size - 0.5, b = floor(t), f = t - b;
    float lit = 0.0, all = 0.0, gap = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y) [unroll] for (int x = -1; x <= 1; ++x) {
        const float4 g = self_shadow.Gather(s_cc, float3((b + float2(x, y) * 2.0 + 1.0) / size, matmap.w - 1.0));
        const float2 o = float2(x, y) * 2.0 - f;
        const float2 u = max(0.0, 3.0 - abs(float2(o.x, o.x + 1.0))), w = max(0.0, 3.0 - abs(float2(o.y, o.y + 1.0)));
        const float4 k = float4(u.x * w.y, u.y * w.y, u.y * w.x, u.x * w.x);
        lit += dot(k, step(z, g));
        gap += dot(k, max(0.0, z - g));
        all += u.x * w.x + u.y * w.x + u.x * w.y + u.y * w.y;
    }
    thick = gap / all * stain_sphere[3].z;
    return lit / all;
}

float3 hero_air(float3 d, float rough) {          // light from a direction of view space, blurred for a roughness
    float3 w = dot(world_y.xyz, world_y.xyz) > 0.5 ? float3(dot(world_x.xyz, d), dot(world_y.xyz, d), dot(world_z.xyz, d)) : d * float3(1.0, 1.0, -1.0);
    w /= max(abs(w.x) + abs(w.y) + abs(w.z), 1e-6);
    const float2 p = w.y >= 0.0 ? w.xz : (1.0 - abs(w.zx)) * float2(w.x >= 0.0 ? 1.0 : -1.0, w.z >= 0.0 ? 1.0 : -1.0);
    // where nobody said what surrounds the hero: a hall of torches, the evening sky in the open, the glow of lava
    const float place = matmap.x >= 0.0 ? matmap.x : lava_n.y > 0.5 && lava_n.x > 0.5 ? 2.0 : dyn_wx2.w > 0.0 ? 1.0 : 0.0;
    return air_map.SampleLevel(s_cc, float3(p * 0.5 + 0.5, place), rough * 6.0).rgb * (kAir * matmap.y);
}

// ---- the library's surfaces, laid on in the bind pose from the two sides the surface faces most
static const float kTile[16] = {0.7, 1.2, 0.8, 1.2, 1.2, 0.45, 0.9, 1.1, 1.6, 1.6, 0.9, 0.5, 1.4, 0.9, 0.6, 0.5};
static const float kBump[16] = {0.55, 1.0, 1.0, 1.0, 0.85, 0.9, 0.85, 1.0, 0.75, 1.0, 0.85, 1.0, 1.0, 0.9, 0.9, 0.9};
struct Grain { float3 slope; float4 look; };
void grain_plane(inout Grain g, float share, float2 uv, float2 dx, float2 dy, float layer, uint plane) {
    [branch] if (share < 0.01) return;
    const float3 at = float3(uv, layer);
    const float2 n = lib_normal.SampleGrad(s_ww, at, dx, dy).rg * 2.0 - 1.0;
    const float2 s = -n / max(sqrt(saturate(1.0 - dot(n, n))), 0.25) * share;
    g.slope += plane == 0u ? float3(0.0, s.y, s.x) : plane == 1u ? float3(s.x, 0.0, s.y) : float3(s.x, s.y, 0.0);
    g.look += lib_look.SampleGrad(s_ww, at, dx, dy) * share;
}
Grain grain_of(float3 r, float3 rx, float3 ry, float3 n, uint layer) {
    Grain g;
    g.slope = 0.0; g.look = 0.0;
    float3 w = n * n; w *= w;
    w = max(w - min(w.x, min(w.y, w.z)), 1e-5);
    w /= w.x + w.y + w.z;
    const float k = 1.0 / kTile[layer];
    grain_plane(g, w.x, float2(r.z, -r.y) * k, float2(rx.z, -rx.y) * k, float2(ry.z, -ry.y) * k, layer, 0u);
    grain_plane(g, w.y, float2(r.x, -r.z) * k, float2(rx.x, -rx.z) * k, float2(ry.x, -ry.z) * k, layer, 1u);
    grain_plane(g, w.z, float2(r.x, -r.y) * k, float2(rx.x, -rx.y) * k, float2(ry.x, -ry.y) * k, layer, 2u);
    g.slope *= kBump[layer];
    return g;
}

// A frame that takes directions from one space to the other: both spaces are seen from the same pixel.
float3 carried(float3 d, float3 t1, float3 t2, float3 n, float3 T1, float3 T2, float3 N) {
    const float det = dot(cross(t1, t2), n);
    const float s = abs(det) < 1e-14 ? 0.0 : 1.0 / det;
    return T1 * (dot(cross(t2, n), d) * s) + T2 * (dot(cross(n, t1), d) * s) + N * dot(n, d);
}

float ggx(float nh, float nl, float nv, float rough) {
    const float a = max(rough * rough, 0.004), a2 = a * a, d = (nh * a2 - nh) * nh + 1.0;
    const float v = nl * (nv * (1.0 - a) + a) + nv * (nl * (1.0 - a) + a);
    return min(a2 / (3.14159265 * d * d) * 0.5 / max(v, 1e-4), 24.0);
}
float3 fresnel(float3 f0, float c) { const float k = 1.0 - c, k2 = k * k; return f0 + (saturate(f0.g * 40.0) - f0) * (k2 * k2 * k); }
float3 mirror_share(float3 f0, float rough, float nv) {          // the share of the surroundings a surface reflects (Karis)
    const float4 r = rough * float4(-1.0, -0.0275, -0.572, 0.022) + float4(1.0, 0.0425, 1.04, -0.04);
    const float k = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    return f0 * (-1.04 * k + r.z) + (1.04 * k + r.w);
}
float hash_noise(float2 p) { return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }
)HLSL"
R"HLSL(
#ifndef HERO_MATTER                                // the hands of the first person fill these in (scene_shaders_view.inl)
#define HERO_MATTER(m) (m)
#define HERO_MAP(x) (x)
#define HERO_CONTACT
#define HERO_LIGHT
#define HERO_GLOW
#endif
struct Lit { PsOut p; float3 base, n; float rough, metal, glow; };
Lit hero_lit(HeroOut h, bool front) {
    VsOut i = h.v;
    Lit o;
    const uint part = uint(relief.x + 0.5), which = uint(relief.z + 0.5);
    const bool cards = (part & 4u) != 0u;
    uint m = h.what;
    // a beard's edge runs smoothly through the triangles of a sculpted face, a little ragged
    if (which == 4u && h.wear.w + (hash_noise(i.pos.xy) - 0.5) * 0.30 > 0.5) m = 15u;
    m = HERO_MATTER(m);
    const float2 ux = ddx(i.uv), uy = ddy(i.uv);
    const float4 map = which == 3u ? float4(1.0, 1.0, 1.0, 1.0) : HERO_MAP(sample_tex(tex0, i.uv, ux, uy, (flags & F_CLAMP_S0) != 0u, (flags & F_CLAMP_T0) != 0u));
    float cover = 1.0;
    const bool dotted = relief.y > 1.5 || (relief.y < 0.5 && any(jit.xy != 0.0));       // a later stage smooths over the frames
    if (cards) {
        // the strands of a lock: the edge of the coverage is one pixel wide at any distance
        const float sharp = saturate((map.a - 0.42) / max(fwidth(map.a), 0.02) + 0.5);
        if (dotted) { if (sharp <= hash_noise(i.pos.xy + 5.588238 * frac(jit.z * 7.31) * 16.0) * 0.96 + 0.02) discard; }
        else if (relief.y > 0.5) { cover = sharp; if (cover < 0.02) discard; }
        else if (map.a < 0.42) discard;
    } else if ((part & 1u) != 0u && map.a < 0.48) discard;

    const float3 P = i.vp.xyz, px = ddx(P), py = ddy(P);
    const float3 V = normalize(-P + 1e-7);
    float3 G = cross(py, px);
    G = dot(G, G) > 1e-20 ? normalize(G) : V;
    if (dot(G, V) < 0.0) G = -G;
    float3 S = dot(i.nv.xyz, i.nv.xyz) > 1e-8 ? normalize(i.nv.xyz) : G;       // smooth surface
    if (cards ? !front && dot(S, V) < 0.0 : dot(S, G) < -0.1) S = -S;
    float3 N = S;

    // ---- what the surface is made of
    const float open = h.wear.x, bend = h.wear.y * 2.0 - 1.0, grime = h.wear.z;
    float3 albedo = pow(saturate((which == 5u ? 1.0 : map.rgb) * i.lmg), 2.2);
    const float3 rx = ddx(i.local_pos), ry = ddy(i.local_pos);
    float3 rn = cross(rx, ry), vn = cross(px, py);
    const float3 rn_area = rn, vn_area = vn;
    rn = dot(rn, rn) > 1e-22 ? normalize(rn) : float3(0.0, 0.0, 1.0);
    vn = dot(vn, vn) > 1e-22 ? normalize(vn) : G;
    float4 look = float4(0.5, 0.5, 0.5, 0.0);
    if (m < 16u && !cards) {
        // The hands of the first person (part 8) are drawn smaller than they are: turn directions, do not stretch them.
        const float even = (part & 8u) != 0u ? sqrt(max(length(vn_area), 1e-24) / max(length(rn_area), 1e-24)) : 1.0;
        const float3 r = normalize(carried(N, px, py, vn, rx * even, ry * even, rn) + 1e-7);
        const Grain g = grain_of(i.local_pos, rx, ry, r, m);
        look = g.look;
        const float3 slope = g.slope - r * dot(g.slope, r);
        N = normalize(N - carried(slope, rx * even, ry * even, rn, px, py, vn));
    }
    float own_metal = 0.0, own_open = 1.0;
    if (which == 4u) {                            // a body with maps of its own
        const float3 t = float3(own_normal.Sample(s_ww, i.uv).rg * 2.0 - 1.0, 0.0);
        const float det = ux.x * uy.y - ux.y * uy.x;
        const float s = abs(det) < 1e-14 ? 0.0 : 1.0 / det;
        const float3 du = (px * uy.y - py * ux.y) * s, dv = (py * ux.x - px * uy.x) * s;
        const float3 a = normalize(du - N * dot(N, du) + 1e-9), b = normalize(dv - N * dot(N, dv) + 1e-9);
        N = normalize(a * t.x - b * t.y + N * sqrt(saturate(1.0 - dot(t.xy, t.xy))));
        const float4 f = tex1.Sample(s_ww, i.uv);
        look.r = lerp(f.r, look.r, 0.35); own_open = f.g; own_metal = f.b;
    }
    if (dot(N, V) < 0.04) N = normalize(N + V * (0.04 - dot(N, V)));
    const float height = look.g, mask = look.a;
    float rough = saturate(look.r + h.gloss), ao = open * own_open, metal = 0.0, sheen = 0.0, glow = 0.0;
    float3 f0 = 0.04, soft = float3(0.16, 0.16, 0.16), dust = 1.0;
    albedo *= m < 16u && !cards ? max(look.b * 2.0, 0.05) : 1.0;
    const float worn = smoothstep(0.16, 0.66, bend + (height - 0.5) * 0.55);
    const float dirt = saturate(smoothstep(0.05, 0.75, -bend * 0.9 + (0.5 - height) * 0.5 + grime * 0.75 - 0.12));
    const bool skin = m <= 2u, hair = cards || m == 14u || m == 15u;
    const bool plate = m >= 8u && m <= 11u;
    if (skin) {
        soft = m == 0u ? float3(0.46, 0.24, 0.17) : float3(0.28, 0.20, 0.17);
        albedo *= m == 0u ? lerp(float3(1.0, 1.0, 1.0), float3(1.10, 0.84, 0.78), mask * 0.55) : 1.0;
        rough = m == 2u ? rough * 0.85 : rough;
        f0 = m == 2u ? 0.05 : 0.032;
        ao *= lerp(0.78, 1.0, smoothstep(0.0, 0.5, height));
    } else if (plate) {
        metal = 1.0;
        const float3 raw = albedo;
        if (m == 8u) {
            f0 = raw * 2.1;
            f0 = lerp(f0, f0 * 1.45 + 0.03, saturate(worn + mask * 0.55));
            rough = lerp(rough, rough * 0.74, worn);
        } else if (m == 9u) {
            const float rust = saturate(mask * 1.15 + dirt * 0.35 - worn * 0.3);
            f0 = raw * 1.5;
            metal = 1.0 - rust * 0.85;
            rough = lerp(rough, 0.9, rust * 0.8);
            albedo = lerp(raw, float3(0.115, 0.043, 0.018), 0.75);
            f0 = lerp(f0, f0 * 1.6 + 0.02, worn * (1.0 - rust));
        } else if (m == 10u) {
            const float patina = saturate(mask * 0.9 + dirt * 0.45 - worn * 0.5);
            f0 = raw * 1.75;
            f0 = lerp(f0, f0 * float3(0.34, 0.37, 0.36), patina);
            f0 = lerp(f0, f0 * 1.35 + float3(0.05, 0.035, 0.012), worn);
            rough = lerp(rough, min(rough + 0.22, 0.9), patina);
            rough = lerp(rough, rough * 0.72, worn);
        } else {
            f0 = raw * 1.9;
            ao *= 1.0 - 0.88 * smoothstep(0.35, 0.8, mask);
        }
        ao *= lerp(0.62, 1.0, smoothstep(0.02, 0.45, height));
        dust = 0.0;
    } else if (m >= 4u && m <= 7u) {
        const float lum = dot(albedo, float3(0.25, 0.65, 0.10));
        sheen = m == 6u ? 1.0 : m == 7u ? 0.45 : 0.22;
        albedo = lerp(albedo, lerp(lum.xxx, albedo, 0.72) * 1.45 + 0.004, worn * (m == 6u ? 0.55 : 0.8));
        if (m == 7u) {                            // metal thread in the pattern
            const float thread = smoothstep(0.35, 0.75, mask);
            metal = thread * 0.72;
            f0 = lerp(f0, albedo * 2.4 + float3(0.030, 0.021, 0.009), thread);
            rough = lerp(rough, 0.44, thread * 0.8);
        }
        ao *= lerp(0.55, 1.0, smoothstep(0.0, 0.5, height));
    } else if (m == 3u) {
        const float scuffed = saturate(mask * 0.8 + worn * 0.65);
        albedo = lerp(albedo, albedo * 1.9 + float3(0.012, 0.008, 0.005), scuffed);
        rough = lerp(rough, min(rough + 0.12, 0.95), scuffed);
        ao *= lerp(0.6, 1.0, smoothstep(0.0, 0.5, height));
    } else if (m == 12u || m == 13u) {
        albedo = lerp(albedo, albedo * float3(0.36, 0.29, 0.22), mask * 0.8);
        albedo = lerp(albedo, albedo * 1.5, worn * 0.7);
        ao *= lerp(0.6, 1.0, smoothstep(0.0, 0.5, height));
    } else if (m == 18u) { rough = 0.08; f0 = 0.045; soft = 0.3; }
    else if (m == 19u) { rough = 0.10; f0 = 0.09; }
    else if (m == 20u) { rough = 0.32; }
    else if (m == 21u) { rough = 0.34; soft = float3(0.42, 0.2, 0.16); }
    else if (m == 22u) { glow = 1.0; }
    const bool enhanced = which == 4u && m == 24u;    // an arcade hero in finer paint: the light is in the picture, as it always was
    // The enhanced packs share material 24. Their surface maps carry the
    // distinction instead: roughness around .58 on skin, .82 on fabric,
    // .34 on plate (body.py). Keep those differences through mip filtering.
    const bool onStage = stain_pigment[3].w > 0.5;
    const bool inGame = slime0.x > 0.0 && !onStage;
    const bool hands = (part & 8u) != 0u;
    if (enhanced) {
        const float fabric = smoothstep(0.61, 0.73, look.r) * (1.0 - own_metal);
        if (!onStage) {
            sheen = 0.32 * fabric;
            f0 = lerp(0.023, 0.012, fabric);
            rough = clamp(rough, hands ? 0.40 : 0.46, 0.89);
            // Keep the close-up weapon reflection calibrated for view_steel.
            own_metal *= hands ? 0.45 : 0.54;
        } else {
            own_metal *= 0.45;
            f0 = 0.014;
            rough = max(rough, 0.70 - 0.45 * own_metal);
        }
    }
    if (own_metal > 0.02) {                       // maps that say themselves what is metal
        metal = own_metal;
        f0 = lerp(f0, albedo * 1.6, own_metal);
    }
    if (dirt > 0.0 && m < 18u && !cards) {        // soot and old dirt in the creases, on hems and boots
        const float3 soot = float3(0.020, 0.0155, 0.0115);
        albedo = lerp(albedo, albedo * 0.35 + soot, dirt * (skin ? 0.38 : 0.82));
        f0 = lerp(f0, plate ? f0 * 0.30 + soot : f0, dirt * 0.8);
        metal *= 1.0 - 0.45 * dirt;
        rough = lerp(rough, 0.93, dirt * (skin ? 0.3 : 0.72));
        sheen *= 1.0 - dirt;
    }
    {   // normals that change within a pixel make a rougher surface (Kaplanyan)
        const float3 nx = ddx(N), ny = ddy(N);
        rough = sqrt(saturate(rough * rough + min(0.5 * (dot(nx, nx) + dot(ny, ny)), 0.18)));
    }
    rough = clamp(rough, 0.07, 0.97);

    // ---- light
    const float3 L = normalize(float3(-0.66, 0.72, -0.54) - 0.42 * light.xyz), B = normalize(float3(0.78, 0.56, 0.53));
    const float3 H = normalize(L + V);
    const float nv = saturate(dot(N, V)) + 1e-4, nl = dot(N, L), nb = dot(N, B), hv = saturate(dot(H, V));
    const float facing = 1.0 - saturate(dot(S, V)), up = saturate(dot(N, world_y.xyz) * 0.5 + 0.5);
    float thick = 0.0;
    float shade = self_shade(P, S, thick);
    HERO_CONTACT
    const float ao2 = saturate(ao);
    // light bounced between folds of the same colour is not black (Jimenez)
    const float3 a1 = 2.0404 * albedo - 0.3324, a3 = -4.7951 * albedo + 0.6417, a5 = 2.7552 * albedo + 0.6903;
    const float3 around = max(ao2.xxx, ((ao2 * a1 + a3) * ao2 + a5) * ao2);
    // the light of the place, as the last picture showed it (scene_hero_meter.inl), tints and dims the hero's own
    float3 room = float3(0.16, 0.16, 0.19);
    [branch] if (slime0.z > 0.5) room = max(dsttex.Load(int3(int(slime1.x), int(slime0.w), 0)).rgb, 0.004);
    const float level = dot(room, float3(0.24, 0.67, 0.09));
    // The meter samples the already display-encoded scene. Keep a neutral
    // key for painted colours and let indirect light carry more of the room.
    // Suppress chroma noise near black and cap spill from saturated scenery.
    const float adapt = saturate(slime0.z);
    const float3 localHue = clamp((room - level) / (level + 0.055), -0.52, 0.72);
    const float3 neutral = float3(1.0, 1.0, 1.0);
    const float3 fallbackHue = lerp(neutral, clamp(room / max(level, 0.01), 0.35, 2.2), enhanced ? 0.25 : 0.42);
    const float3 hue = lerp(fallbackHue, 1.0 + localHue * (enhanced ? 0.21 : 0.32), adapt);
    const float3 bounceHue = hue + adapt * localHue * 0.32;
    // A sunlit floor shouldn't put the whole character at maximum exposure.
    const float share = lerp(clamp(pow(level / 0.17, 0.45), 0.66, 1.5),
                             0.59 + 0.65 * smoothstep(0.035, 0.58, level), adapt);
    // the arcade lit its heroes white: their colours stay their own
    const float3 grey = float3(0.30, 0.59, 0.11);
    const float3 sun = enhanced ? lerp(kKey, dot(kKey, grey), 0.75) * 0.82 : kKey, moon = enhanced ? lerp(kBack, dot(kBack, grey), 0.6) : kBack;
    const float3 key = sun * mattint.rgb * lerp(float3(1.0, 1.0, 1.0), hue, 0.45) * share;
    const float3 back = moon * stain_pigment[2].rgb * lerp(float3(1.0, 1.0, 1.0), bounceHue, 0.2 + 0.43 * adapt)
                        * (1.2 - 0.45 * smoothstep(0.1, 0.6, level)) * lerp(1.0, 0.68 + 0.27 * share, adapt);
    const float3 fill = bounceHue * share, sky = kSky * stain_pigment[0].rgb * fill, floor_ = kFloor * stain_pigment[1].rgb * fill;
    // Broad reflected light on the shadow side keeps faces and cloth folds
    // readable at gameplay size. Preserve cavities and the metal response.
    const float softFill = adapt * (1.0 - saturate(nl)) * saturate(nv) * (0.105 - 0.055 * up);
    const float3 ambient = (hero_air(N, 1.0) * fill + lerp(floor_, sky, up) + hue * softFill) * around;
    float3 lit = 0.0;
    if (hair) {
        // two highlights along the strand, the second one coloured by the hair (Marschner, simplified), and light from behind
        const float det = ux.x * uy.y - ux.y * uy.x;
        const float s = abs(det) < 1e-14 ? 0.0 : 1.0 / det;
        float3 T = cards ? (py * ux.x - px * uy.x) * s : carried(float3(0.0, -1.0, 0.0), rx, ry, rn, px, py, vn);
        const float3 form_ = cards ? N : normalize(S * 0.7 + N * 0.3);    // the highlight follows the lock, not every furrow in it
        T = normalize(T - form_ * dot(T, form_) + 1e-7);
        float tone = cards ? 0.5 : saturate(0.5 + (height - 0.5) * 1.3), along = 1.0;
        if (cards) {
            const float lean = (map.b - 0.5) * 1.5708;
            const float3 U = normalize((px * uy.y - py * ux.y) * s - N * dot(N, (px * uy.y - py * ux.y) * s) + 1e-7);
            T = normalize(T * cos(lean) + U * sin(lean));
            tone = map.r; along = h.wear.w;
            const float depth = lerp(0.30, 1.0, map.g);
            albedo *= lerp(0.45, 1.25, tone) * lerp(0.62, 1.05, along);
            ao *= depth * lerp(0.40, 1.0, smoothstep(0.0, 0.38, along));
        } else ao *= lerp(0.5, 1.0, smoothstep(0.1, 0.6, height));
        albedo = pow(max(albedo, 1e-5), 1.22) * 0.80;                     // light passes many hairs: deeper, richer colour
        rough = clamp(0.40 + h.gloss, 0.2, 0.8);
        const float jitter_ = (tone - 0.5) * (cards ? 0.17 : 0.40);
        const float tl = dot(T, L), th = dot(T, H), tb = dot(T, B), tv = dot(T, V);
        const float sl = sqrt(saturate(1.0 - tl * tl)), sb = sqrt(saturate(1.0 - tb * tb));
        const float w1 = (0.055 + 0.16 * rough) * (cards ? 1.0 : 0.62), w2 = 0.12 + 0.30 * rough;
        const float d1 = (th + 0.085 + jitter_) / w1, d2 = (th - 0.11 + jitter_) / w2;
        const float hb = dot(T, normalize(B + V)), d3 = (hb - 0.05 + jitter_) / w2;
        const float3 dyed = pow(max(albedo, 1e-4), 0.62);
        const float through = exp(-7.0 * thick);                         // light gets a little way into the hair
        const float in_light = lerp(through * 0.55, 1.0, shade) * saturate(0.62 + 0.55 * nl);
        const float3 body = albedo * (0.46 * sl + 0.26 * saturate(nl * 0.6 + 0.4)) * in_light * lerp(0.55, 1.0, ao);
        const float glint = exp(-d1 * d1) * 0.052 / w1 * (cards ? 0.20 : 0.085) * ao, second = exp(-d2 * d2) * 0.10 / w2 * 0.42 * ao;
        const float loose = pow(saturate(dot(-V, B) * 0.5 + 0.5), 3.0) * (0.4 + 0.6 * facing);
        lit = key * (body + (glint * lerp(1.0, dyed, cards ? 0.25 : 0.5) + dyed * second * 0.9) * shade * saturate(0.5 + nl));
        lit += back * ao * (albedo * 0.35 * sb * saturate(nb * 0.6 + 0.4) + dyed * exp(-d3 * d3) * 0.22 * saturate(0.35 + nb) + dyed * loose * 0.32);
        lit += (hero_air(N, 1.0) * fill + lerp(floor_, sky, up)) * ao * albedo * (0.80 + 0.35 * sqrt(saturate(1.0 - tv * tv)));
        lit += hero_air(reflect(-V, normalize(N + T * 0.25)), 0.62) * fill * ao * dyed * 0.030;
        f0 = 0.045; metal = 0.0;
    } else {
        // the shadow's edge glows red on skin; light goes round the form there
        const float3 shut = skin || m == 21u ? pow(max(shade, 1e-3), float3(0.62, 1.0, 1.18)) : shade.xxx;
        const float3 round_ = saturate((nl + soft) / ((1.0 + soft) * (1.0 + soft) * 0.92));
        const float3 matter = albedo * (1.0 - metal);
        lit = matter * (key * round_ * shut * lerp(0.35 + 0.65 * ao2, 1.0, 0.5) + back * saturate((nb + soft) / (1.0 + soft)) * around * 0.62 + ambient);
        const float nls = saturate(nl), nbs = saturate(nb), nh = saturate(dot(N, H));
        const float3 F = fresnel(f0, hv);
        float shine = ggx(nh, nls, nv, rough);
        if (skin) shine = lerp(shine, ggx(nh, nls, nv, min(rough * 1.7, 0.95)), 0.5);
        const float3 HB = normalize(B + V);
        const float shine_back = ggx(saturate(dot(N, HB)), nbs, nv, max(rough, 0.22));
        const float mouth = saturate(pow(nv + ao2, exp2(-12.0 * rough - 1.0)) - 1.0 + ao2);         // reflections that the body itself blocks
        lit += key * F * shine * nls * shade * lerp(ao2, 1.0, 0.6) * 1.5;
        lit += back * fresnel(f0, saturate(dot(HB, V))) * shine_back * nbs * mouth * 1.35;
        const float3 R = lerp(reflect(-V, N), N, rough * rough * 0.6);
        const float3 rays = hero_air(R, rough) * fill + (sky * saturate(dot(R, world_y.xyz)) + floor_ * saturate(-dot(R, world_y.xyz))) * 0.6;
        lit += rays * mirror_share(f0, rough, nv) * mouth * (metal > 0.3 ? 1.5 : 1.0);
        if (sheen > 0.0) {                        // the nap of velvet and wool catches light at its edge
            const float sn = sqrt(saturate(1.0 - nh * nh)), e = 1.0 / 0.32;
            const float nap = (2.0 + e) * pow(sn, e) * 0.159 / max(4.0 * (nls + nv - nls * nv), 0.2);
            const float3 fibre = sqrt(albedo) * 0.55;
            lit += fibre * sheen * (key * nap * nls * shade + (ambient * 0.55 + back * saturate(nb * 0.7 + 0.3) * 0.5) * pow(facing, 3.0));
        }
        if (m == 0u || m == 1u) lit += float3(0.36, 0.085, 0.032) * albedo * (key * exp(-9.0 * thick) * (1.0 - shade) * 0.55 + back * pow(facing, 4.0) * 0.5);
        if (m == 18u) lit += (hero_air(reflect(-V, S), 0.05) * 0.10 + key * pow(saturate(dot(S, H)), 220.0) * 2.2) * open;
    }
    // Model the broad edge in linear light, before the highlight roll-off.
    // Follow the silhouette, not every groove of a normal map. Broad cloth
    // and hair sheen survives at distance, while metal catches a tighter band.
    [branch] if (inGame) {
        const float farView = slime0.y;
        const float edge = lerp(facing * facing, facing, 0.17 + 0.31 * farView);
        const float side = smoothstep(-0.24, 0.70, dot(S, B));
        const float crown = saturate(0.58 + 0.42 * dot(S, world_y.xyz));
        const float low = 1.0 - smoothstep(0.075, 0.46, level);
        const float specEdge = edge * lerp(facing, 1.0, rough);
        const float fibre = hair ? 1.18 : skin ? 0.48 : 0.64 + 0.38 * sheen;
        const float response = lerp(edge * fibre, specEdge * 1.52, metal);
        const float3 tint = lerp(sqrt(saturate(albedo)), neutral, skin ? 0.32 : 0.57);
        const float3 skylight = lerp(back, bounceHue, 0.24);
        lit += skylight * tint * response * (0.21 + 0.28 * low + 0.13 * farView)
             * (0.10 + 0.90 * side) * crown * saturate(ao) * (hands ? 0.45 : 1.0);
        // A broad polished face can catch the entire key. Ease that peak
        // before the per-channel curve turns every part of it solid white.
        if (enhanced && !hands) {
            const float peak = max(lit.r, max(lit.g, lit.b));
            lit /= 1.0 + 0.62 * max(peak - 0.90, 0.0) * saturate(metal * 2.0);
        }
    }
    HERO_LIGHT
    lit *= mattint.w;
    o.base = pow(saturate(albedo), matmap.z / 2.2);          // the ray-traced lights mix with colours before the display's curve
    lit = lit < 0.55 ? lit : 0.55 + 0.45 * (1.0 - exp((0.55 - lit) / 0.45));
    float3 c = pow(max(lit, 0.0), matmap.z / 2.2);

    // ---- what the game shows on a hero: aura, rage, magic, invulnerability, a blow
    const float4 rig = slime0, action = slime1;
    const float grazing = 1.0 - saturate(dot(N, V)), wrap = grazing * grazing, rim = wrap * grazing;
    const float3 team = slime6.rgb, second_ = slime7.rgb;
    float3 aura = c0.rgb;
    [branch] if (rig.x > 0.0) {
        const float side = smoothstep(-0.28, 0.72, dot(S, B)), other = smoothstep(-0.25, 0.80, dot(S, float3(-0.82, 0.40, 0.41)));
        const float where = saturate(dot(P - slime5.xyz, world_y.xyz) / slime5.w), upper = 0.6 + 0.4 * smoothstep(0.16, 0.68, where);
        // Keep the team accent on the opposite edge. On skin, favour the
        // painted complexion over the team colour, especially in close-up.
        const float outline = facing * facing * lerp(facing, 1.0, 0.50 + 0.40 * rig.y);
        const float strength = (skin ? 0.52 : enhanced ? 0.72 + 0.28 * metal + 0.5 * sheen : 1.0) * (hands ? 0.60 : 1.0);
        float3 extra = lerp(team, second_, 0.20) * (outline * upper * (0.06 + 0.57 * other + 0.05 * side)
            * (0.88 + 0.45 * action.w + 0.6 * action.y) * kTeam * stain_pigment[3].x * strength) * saturate(ao);
        if (!inGame) {
            const float stageEdge = lerp(rim, wrap, 0.35 + 0.4 * rig.y);
            extra = team * (stageEdge * upper * (0.10 + 0.34 * other + 0.10 * side)
                * (0.8 + 0.45 * action.w + 0.6 * action.y) * kTeam * stain_pigment[3].x) * ao2;
        }
        const float3 R = reflect(-V, N);
        if (slime4.w > 0.5) {
            const float3 metal_ = slime4.w > 1.5 ? float3(1.0, 0.61, 0.105) : float3(0.64, 0.82, 1.0);
            const float band = 0.5 + 0.5 * sin(6.0 * where + 3.1 * R.x + 2.2 * R.y - 3.4 * action.z);
            extra += metal_ * (0.04 + 0.44 * band * band * band) * (0.26 + 0.74 * grazing);
            aura = lerp(aura, metal_ * max(aura.r, max(aura.g, aura.b)), 0.68);
        }
        if (slime3.w > 0.0) {                     // the casting hand lights the hero
            const float3 delta = (slime3.xyz - P) / slime5.w;
            const float d2 = dot(delta, delta);
            const float fall = saturate(0.21 + 0.79 * dot(N, delta * rsqrt(d2 + 0.0001))) / (1.0 + 9.0 * d2);
            const float sweep = 1.0 - abs(sqrt(d2) - (0.08 + 0.8 * (1.0 - slime3.w)));
            extra += slime4.rgb * slime3.w * fall * (0.55 + 0.92 * pow(saturate(sweep), 5.0));
        }
        const float hit = saturate(dot(N, slime2.xyz) * 0.78 + 0.22) * slime2.w * slime2.w;
        extra += float3(1.0, 0.29, 0.10) * hit * 0.69;
        c += rig.x * extra * saturate(1.0 - c);
        aura *= 0.43 + 0.57 * team;
    }
    c += aura * (grazing * 1.25 + wrap * 0.75) * saturate(1.0 - c);
    if (particle.y < 0.0 && i.uv2.y > 0.0) {      // crystals and spell stones
        const float t = particle.x;
        const bool lunar = particle.y > -1.5 || particle.y == -5.0, jade = particle.y == -2.0 || particle.y == -7.0;
        float3 colour = lunar ? float3(0.19, 0.66, 1.0) : jade ? float3(0.055, 1.0, 0.39) : float3(1.0, 0.32, 0.059);
        if (particle.y == -4.0) colour = float3(1.0, 0.69, 0.13);
        if (particle.y == -6.0) colour = float3(1.0, 0.085, 0.041);
        const float wave = sin((lunar ? 2.6 : jade ? 3.9 : 5.3) * t + dot(N, float3(2.0, 3.0, 1.0)));
        const float flash = pow(saturate(dot(N, normalize(float3(cos(t * 2.0), sin(t * 2.0), -0.84)))), 16.0);
        const float core = smoothstep(0.42, 0.93, i.uv2.y);
        c += i.uv2.y * colour * (0.40 + core * (0.62 + 0.24 * wave));
        c += core * (0.16 * rim + 0.86 * flash) * lerp(colour, 1.0, 0.74);
        glow = max(glow, core * 0.8);
    }
    [branch] if (m == 22u || m == 23u) {                      // decals, spell orbs: as they were painted
        uint surface = uint(max(0.0, floor((i.col.b + 0.5) * 0.25)));
        const float3 pigment = float3(i.col.rg, i.col.b - 4.0 * surface);
        o.base = map.rgb * (m == 22u ? i.lmg : pigment);
        if (surface == 3u) o.base = o.base.r * float3(1.25, 1.19, 1.035);
        c = fitted_hero_light(i, o.base, map.rgb, surface);
        if (m == 22u) c = max(c, o.base * 1.1);
    }

    HERO_GLOW

    // ---- the scene's own effects on every surface
#ifdef GDL_FLUIDS
    [branch] if ((lava_n.y > 0.5 || lava_n.z > 0.5) && lava_n.x > 0.5) {
        const float warm = lava_glow_sum(i, N);
        if (warm > 0.003) c += o.base * float3(1.0, 0.36, 0.07) * warm * (0.92 + 0.07 * sin(jit.z * 2.9 + dot(P.xz, float2(0.7, 0.4))));
    }
#endif
#ifdef GDL_SLIME_GLOW
    if (slime_n.x > 0.5) c += slime_floor_glow(i, N, o.base);
#endif
    [branch] if (dyn_wx2.w > 0.0 && dyn_wx.w > 0.0) c = storm_light(c, i, N, 0.0);
    if ((rtpad1 >> 8u) != 0u) c = summon_light(c, o.base, N, i, summon_front(i));
    if ((rtpad1 & 255u) != 0u) {
        const float3 hit = float3(rtpad0 & 255u, (rtpad0 >> 8u) & 255u, (rtpad0 >> 16u) & 255u) / 255.0;
        const float strength = float(rtpad1 & 255u) / 255.0;
        c = lerp(c, hit, strength * strength * 0.32) + hit * grazing * strength * (0.62 - 0.14 * strength);
    }
    if (atmosphere.x + atmosphere.z > 0.5) c = apply_realm_air(c, P);
    RELIGHT_FINAL(c, 1.0, i, o.base, N);
    o.p.col = float4(max(c, 0.0), relief.y > 0.5 && relief.y < 1.5 ? cover : 1.0);
    const float2 nc = i.cur.xy / i.cur.w, np = i.prv.w > 1e-4 ? i.prv.xy / i.prv.w : nc;
    o.p.mv = (np - nc) * float2(0.5 * rt.x, -0.5 * rt.y);
    o.n = N; o.rough = rough; o.metal = saturate(metal); o.glow = glow;
    return o;
}
PsOut PSHero(HeroOut h, bool front : SV_IsFrontFace) { return hero_lit(h, front).p; }
PsOutRT PSHeroRT(HeroOut h, bool front : SV_IsFrontFace) {
    const Lit l = hero_lit(h, front);
    PsOutRT o;
    o.col = l.p.col; o.mv = l.p.mv;
    o.gb = float4(oct_encode(l.n), rtclass * 4.0 + min(h.v.nv.w, 3.99), RELIGHT_AMBIENT(h.v));
    o.al = float4(l.base, 0.25);                  // most of a hero's light is his own (PSRT)
    o.material = float4(saturate(rtmaterial.x / 255.0), l.rough, l.metal, saturate(l.glow));
    return o;
}
)HLSL"
