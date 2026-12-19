// ReSTIR for the path-tracing mode of the ray-traced lighting (docs/NEXTGEN_OPTIONS_restir.md, docs/raytracing.md section 12).
// Compiled offline to DXIL by tools/gpu/rt/build_rt_restir.py into rt_restir_dxil.h.
//
// This file includes rt_shaders.hlsl: the passes share its root signature, its frame constants (RtFrame), the G-buffer
// reader, the light term (Lambert + bounded GGX lobe), the soft area-light shadow rays and the ray helpers, so the
// estimate is the same quantity the brute-force reference (debug view 13) sums. Only the entry points below are compiled
// from this file.
//
// ReSTIR DI (direct light of the path-tracing light set, pt_lights / t4):
//   CSRestirLights     one group: the lights of this frame in world space (ping-pong) and the maps previous <-> current index
//                      (the host gather reorders its lights every frame), so temporal reuse follows a light and the history's
//                      own target (the light as it was) enters the MIS weights
//   CSRestirDi         per pixel: multi-strategy RIS over the light-grid cell (every candidate) plus uniform picks among all
//                      lights (covers the lights the grid truncation drops), then temporal reuse of the reprojected reservoir
//                      (motion vectors, depth / normal validation, M cap, generalized pairwise MIS). Default (visibility-aware):
//                      the combining target is target x shadow ray of the canonical sample and of the history sample, the
//                      selected sample's visibility is known, it shades here: 2 shadow rays per pixel, no spatial pass
//   CSRestirDiSpatial  optional (unshadowed mode only): k neighbours (disk, per-pixel rotation, depth / normal validated)
//                      combined with pairwise MIS, final visibility ray; the result is the next frame's temporal history
// ReSTIR GI (the bounce of the path-tracing tiers, own denoiser / interleaved mode only):
//   CSRestirGi         per 2x2 block (the block's traced pixel of this frame): N cosine candidates (hit point, normal,
//                      game-lit radiance, emitted radiance) resampled in AREA measure, then temporal reuse of the block
//   CSRestirGiSpatial  per block: k neighbouring blocks, pairwise MIS in area measure with the visibility of each reused
//                      sample from this receiver and of this receiver's sample from the neighbour (2 rays per neighbour: every
//                      block's samples were found by its own rays, so its reservoir follows target x visibility); the
//                      reconnection needs no extra Jacobian (the target carries cos x cos / d^2 of each receiver); the
//                      resampled bounce is written into the raw bounce / emissive-surface signals
//
// Sample spaces. DI: (light index, u in [0,1)^2 of the emitter disk) with the uniform measure on u: the shift between pixels and
// frames is the identity (light remapped), the unshadowed target does not depend on u, the visibility ray uses u (kept with the
// sample in the visibility-aware mode, drawn fresh per frame in the unshadowed mode). GI: a point on a surface (world space) with
// its normal, measure = area; a miss is a point at the bounce reach facing back along the ray.
#include "rt_shaders.hlsl"

// ---------------------------------------------------------------- root constants (b1) of the ReSTIR passes
// (the Pass block of rt_shaders.hlsl, read under other names)
#define rs_pass     pass_step     // unused
#define rs_di_prev  pass_src      // DI reservoirs: final of the previous frame (heap index, RG32_UINT texture)
#define rs_di_tmp   pass_dst      //                after temporal reuse (input of the spatial pass)
#define rs_di_cur   pass_flags    //                final of this frame
#define rs_gi_prev  pass_src_gi   // GI reservoirs (structured buffers, two uint4 per block): previous final
#define rs_gi_tmp   pass_dst_gi   //                after temporal reuse
#define rs_gi_cur   pass_src_dl   //                final of this frame
#define rs_aux      pass_dst_dl   // raw buffer: world-space lights (two parities), light counts, map previous -> current
#define rs_di_cfg   pass_pad0     // bits 0-4 initial candidates (0 = all of the cell), 5-8 spatial neighbours, 9-17 M cap,
                                  // 18 temporal reuse, 19 discard invisible samples, 20 light parity of this frame, 21 shade here,
                                  // 22-25 uniform picks among all lights (covers the lights the grid truncation drops),
                                  // 26 visibility-aware temporal reuse (target x shadow ray; shading in CSRestirDi),
                                  // 27 split: the pixel's brightest lights (u6.y of them, the shadowed-lights setting) shaded
                                  //    exactly with their own shadow rays, the reservoir covers the others
#define rs_gi_cfg   pass_pad1     // bits 0-3 initial rays, 4-7 spatial neighbours, 8-16 M cap, 17 temporal reuse, 18 shade here,
                                  // 19-31 width of the block grid
#define rs_radius   pass_pad2     // asfloat: DI spatial radius (pixels); GI uses half of it in blocks
#define rs_flags    pass_pad3     // also seen by CSTrace: bit 0 ReSTIR DI owns the dynamic light, bit 1 ReSTIR GI owns the bounce

static const uint RS_AUX_LIGHTS = 0;          // 2 parities x 128 lights x 32 bytes: world position + range, colour + intensity
static const uint RS_AUX_COUNT = 8192;        // 2 parities x light count
static const uint RS_AUX_MAP = 8208;          // 128 words: current index of the previous frame's light (0xFFFF = gone)
static const uint RS_AUX_INV = 8720;          // 128 words: previous index of the current frame's light (0xFFFF = new)
static const uint RS_AUX_PREV_VIEW = 9232;    // 128 x 16 bytes: previous frame's lights pre-transformed into current view space
static const uint RS_NO_LIGHT = 0xFFFFu;

// ---------------------------------------------------------------- DI reservoir: 8 bytes
// x: light (7 bits) | M (9 bits) | u (8 bits) | v (8 bits); y: W (float, 0 = empty)
struct DiRes { uint light; uint m; float2 u; float W; };
DiRes di_empty() { DiRes r; r.light = 0; r.m = 0; r.u = 0.5; r.W = 0.0; return r; }
uint2 di_pack(DiRes r) {
    const uint uq = (uint)min(r.u.x * 256.0, 255.0), vq = (uint)min(r.u.y * 256.0, 255.0);
    return uint2((r.light & 127u) | (min(r.m, 511u) << 7) | (uq << 16) | (vq << 24), asuint(max(r.W, 0.0)));
}
DiRes di_unpack(uint2 v) {
    DiRes r;
    r.light = v.x & 127u; r.m = (v.x >> 7) & 511u;
    r.u = (float2((v.x >> 16) & 255u, v.x >> 24) + 0.5) * (1.0 / 256.0);
    r.W = asfloat(v.y);
    if (!(r.W > 0.0) || r.W > 1e30) { r.W = 0.0; }
    return r;
}
// unshadowed target of a light at a surface: luminance of the light term (the quantity every estimator sums)
float di_target(Surface s, LightView lv, uint light, out float3 value) {
    value = 0.0;
    if (light >= (uint)pt1.w) return 0.0;
    PtLight l = pt_lights[light];
    LightTerm t;
    if (!light_term(s, lv, l.pos_range, l.color_intensity, t)) return 0.0;
    value = t.value;
    return lum(t.value);
}
// target of the previous frame's light j (as it was: position pre-transformed to current view space, colour, intensity)
float di_target_prev(Surface s, LightView lv, uint j) {
    if (j == RS_NO_LIGHT) return 0.0;
    RWByteAddressBuffer aux = ResourceDescriptorHeap[rs_aux];
    const uint pb = RS_AUX_LIGHTS + ((((rs_di_cfg >> 20) & 1u) ^ 1u) * 128u + j) * 32u;      // the other parity: the previous frame
    const float4 pv = asfloat(aux.Load4(RS_AUX_PREV_VIEW + j * 16u));
    const float4 pc = asfloat(aux.Load4(pb + 16u));
    LightTerm t;
    if (!light_term(s, lv, pv, pc, t)) return 0.0;
    return lum(t.value);
}
// streaming weighted selection (one random number per candidate)
struct Picker { float wsum; uint pick; float2 u; float p; uint idx; };
Picker picker_init() { Picker k; k.wsum = 0.0; k.pick = 0; k.u = 0.5; k.p = 0.0; k.idx = ~0u; return k; }
bool picker_add(inout Picker k, float w, float rand01) {
    if (!(w > 0.0)) return false;
    k.wsum += w;
    return rand01 * k.wsum < w;
}
uint di_cfg_init() { return rs_di_cfg & 31u; }
uint di_cfg_spatial() { return (rs_di_cfg >> 5) & 15u; }
uint di_cfg_mcap() { return (rs_di_cfg >> 9) & 511u; }
bool di_cfg_temporal() { return ((rs_di_cfg >> 18) & 1u) != 0u; }
bool di_cfg_discard() { return ((rs_di_cfg >> 19) & 1u) != 0u; }
uint di_cfg_parity() { return (rs_di_cfg >> 20) & 1u; }
bool di_cfg_shade_here() { return ((rs_di_cfg >> 21) & 1u) != 0u; }
uint di_cfg_global() { return (rs_di_cfg >> 22) & 15u; }
bool di_cfg_visibility() { return ((rs_di_cfg >> 26) & 1u) != 0u; }
bool di_cfg_split() { return ((rs_di_cfg >> 27) & 1u) != 0u; }
// bit 29: checkerboard (2026-12-17, above 1.1 x 1440p, shade-here modes only): each horizontal pixel pair of a row traces one pixel
// per frame (alternating with the row and the frame); its reservoir is stored for both pixels and CSRestirDiFill reconstructs
// the other pixel's light from its 4 traced neighbours (depth / normal weighted). Keeps the 1440p sample density per screen area
// at 4K, as the occlusion and bounce rays do (rt_lighting.h fill_constants).
bool di_cfg_checker() { return ((rs_di_cfg >> 29) & 1u) != 0u; }
// the traced pixel of the pair holding thread id (checkerboard) and its partner (x < 0: none); false when the pair lies outside the window
bool di_checker_pixel(uint2 id, out int2 px, out int2 partner) {
    const int y = (int)id.y + (int)window.y;
    const int bx = (int)((uint)window.x & ~1u) + (int)id.x * 2;
    const int par = (y + (int)screen.w) & 1;
    px = int2(bx + par, y);
    partner = int2(bx + (par ^ 1), y);
    const bool in_p = px.x >= (int)window.x && px.x < (int)window.z;
    const bool in_q = partner.x >= (int)window.x && partner.x < (int)window.z;
    if (!in_p) { px = partner; partner = int2(-1, -1); return in_q && y < (int)window.w; }    // edge pair: the inside pixel traces
    if (!in_q) partner = int2(-1, -1);
    return y < (int)window.w;
}
void di_store(RWTexture2D<uint2> dst, int2 px, int2 partner, uint2 v) {
    dst[px] = v;
    if (partner.x >= 0) dst[partner] = v;      // the untraced pixel of the pair takes the reservoir (next frame's temporal reuse)
}
#ifndef DI_GROUP_MAX
#define DI_GROUP_MAX 4u
#endif
bool di_cfg_group() { return ((rs_di_cfg >> 28) & 1u) == 0u; }

float3 ray_origin_of(Surface s) { return s.p + s.n * max(s.p.z * radii.w, up_dir.w * 0.01); }
bool surfaces_similar(float z0, float3 n0, float z1, float3 n1, float dz_tol, float n_tol) {
    return abs(z1 - z0) <= dz_tol * max(z0, 1e-3) && dot(n0, n1) >= n_tol;
}
// previous-frame pixel of a pixel (nearest centre) along the motion vectors; false when it left the window
bool reproject(int2 px, out int2 q) {
    Texture2D<float2> mvt = ResourceDescriptorHeap[srv0.w];
    const float2 prevp = float2(px) + mvt.Load(int3(px, 0)) - jit.xy + jit.zw;      // bilinear base (centre - 0.5)
    q = int2(floor(prevp + 0.5));
    return all(q >= int2(window.xy)) && all(q < int2(window.zw));
}
// shading of one DI sample at the surface: the light term x W x visibility of the sample point of the emitter
float3 di_shade(Surface s, LightView lv, DiRes r, float3 o, int2 px, out float vis) {
    vis = 0.0;
    if (r.W <= 0.0) return 0.0;
    float3 value;
    if (di_target(s, lv, r.light, value) <= 0.0) return 0.0;
    // unshadowed mode: the point of the emitter disk is drawn fresh every frame (stratified over the frames, r2_frac): the target does not depend on
    // it, so the reservoir resamples lights only and the soft shadow keeps the per-frame stratification of the per-pixel estimator
    // (reusing the stored point froze each pixel's penumbra sample and measured 2-4x the temporal noise)
    vis = pt_shadow_u(o, r.light, r2_frac(px, 4u));
    return value * (r.W * vis);
}
// CSRestirDi owns raw_dl directly (write-only, no read-modify-write): combines the world radiance cache light
// with the direct ReSTIR light so CSTrace, CSTraceGi, and CSRestirDi touch disjoint UAVs and overlap on the GPU.
float3 di_cache_light(Surface s, int2 px, inout uint seed) {
    const uint dbgv = (uint)gi_ref.w;
    if (dbgv == 6u || dbgv == 12u || dbgv == 13u) return 0.0;
    float3 cache_light;
    // one pixel of each 2x2 block may open a cache cell. With the checkerboard the traced pixel's column follows its row, so the row
    // alone names it (phase_offset() falls on an untraced pixel every other frame): all four pixels take their turn in four frames.
    const bool phase_px = di_cfg_checker() ? ((uint)px.y & 1u) == (((uint)screen.w >> 1) & 1u) : all(uint2(px & 1) == phase_offset());
    return pt_query_light(s.p, s.n, phase_px, seed, cache_light) ? cache_light * pt2.z : 0.0;
}
void di_write_full(int2 px, float3 cache_light, float3 dl, float crowd) {
    RWTexture2D<float4> raw_dl = ResourceDescriptorHeap[u5.x];
    const uint dbgv = (uint)gi_ref.w;
    raw_dl[px] = float4(cache_light + (dbgv == 7u ? 0.0 : dl * crowd), 1.0);
}
void di_write(int2 px, float3 dl) {
    RWTexture2D<float4> raw_dl = ResourceDescriptorHeap[u5.x];
    const float4 cur = raw_dl[px];
    const uint dbgv = (uint)gi_ref.w;
    raw_dl[px] = float4(cur.rgb + (dbgv == 7u ? 0.0 : dl * cur.a), 1.0);
}

// ---------------------------------------------------------------- lights: world space and the previous -> current map
[RootSignature(RS)]
[numthreads(128, 1, 1)]
void CSRestirLights(uint3 id : SV_DispatchThreadID) {
    RWByteAddressBuffer aux = ResourceDescriptorHeap[rs_aux];
    const uint par = di_cfg_parity(), prv = par ^ 1u;
    const uint i = id.x;
    const uint n_cur = min((uint)pt1.w, 128u);
    const uint n_prev = min(aux.Load(RS_AUX_COUNT + prv * 4u), 128u);
    // maps both ways: the light of the other frame nearest in world space with a similar colour, within a tolerance of the emitter
    // (about the emitter radius, PtLight.radius = 0.08 x the range, at least a third of an object radius)
    if (i < 128u) {
        uint best = RS_NO_LIGHT, best_inv = RS_NO_LIGHT;
        if (di_cfg_temporal()) {
            if (i < n_prev) {
                const uint pb = RS_AUX_LIGHTS + (prv * 128u + i) * 32u;
                const float4 pp = asfloat(aux.Load4(pb)), pc = asfloat(aux.Load4(pb + 16u));
                // Pre-transform previous-frame light position into current view space once per frame (avoids millions of world_to_view in CSRestirDi)
                aux.Store4(RS_AUX_PREV_VIEW + i * 16u, asuint(float4(world_to_view(pp.xyz), pp.w)));
                const float tol = max(pp.w * 0.12, up_dir.w * 0.35);
                float best_d = tol * tol;
                for (uint j = 0; j < n_cur; ++j) {
                    PtLight l = pt_lights[j];
                    const float3 d = view_to_world(l.pos_range.xyz) - pp.xyz;
                    const float dd = dot(d, d);
                    const float3 dc = abs(l.color_intensity.rgb - pc.rgb);
                    if (dd < best_d && dc.r + dc.g + dc.b < 0.35 && l.color_intensity.w > 0.0) { best_d = dd; best = j; }
                }
            }
            if (i < n_cur) {
                PtLight l = pt_lights[i];
                const float3 wp = view_to_world(l.pos_range.xyz);
                const float tol = max(l.pos_range.w * 0.12, up_dir.w * 0.35);
                float best_d = tol * tol;
                for (uint j = 0; j < n_prev; ++j) {
                    const uint pb = RS_AUX_LIGHTS + (prv * 128u + j) * 32u;
                    const float4 pp = asfloat(aux.Load4(pb)), pc = asfloat(aux.Load4(pb + 16u));
                    const float3 d = wp - pp.xyz;
                    const float dd = dot(d, d);
                    const float3 dc = abs(l.color_intensity.rgb - pc.rgb);
                    if (dd < best_d && dc.r + dc.g + dc.b < 0.35 && pc.w > 0.0) { best_d = dd; best_inv = j; }
                }
            }
        }
        aux.Store(RS_AUX_MAP + i * 4u, best);
        aux.Store(RS_AUX_INV + i * 4u, best_inv);
    }
    // this frame's lights in world space (read by the next frame's maps and targets): the maps above read the other parity
    // only, so no thread reads what another one writes here
    if (i < n_cur) {
        PtLight l = pt_lights[i];
        const uint cb = RS_AUX_LIGHTS + (par * 128u + i) * 32u;
        aux.Store4(cb, asuint(float4(view_to_world(l.pos_range.xyz), l.pos_range.w)));
        aux.Store4(cb + 16u, asuint(l.color_intensity));
    }
    if (i == 0u) aux.Store(RS_AUX_COUNT + par * 4u, n_cur);
}

// ---------------------------------------------------------------- DI: initial candidates + temporal reuse
[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSRestirDi(uint3 id : SV_DispatchThreadID) {
    int2 px = int2(id.xy) + int2(window.xy), partner = int2(-1, -1);
    if (di_cfg_checker()) { if (!di_checker_pixel(id.xy, px, partner)) return; }
    else if (px.x >= (int)window.z || px.y >= (int)window.w) return;
#ifdef RESTIR_DI_FAST4
    const bool shade_here = true;
    RWTexture2D<uint2> dst = ResourceDescriptorHeap[rs_di_cur];
#else
    const bool shade_here = di_cfg_shade_here();
    RWTexture2D<uint2> dst = ResourceDescriptorHeap[shade_here ? rs_di_cur : rs_di_tmp];
#endif
    const Surface s = surface_trace(px);
    if (!s.valid) {
        RWTexture2D<float4> raw_dl = ResourceDescriptorHeap[u5.x];
        raw_dl[px] = 0.0;
        di_store(dst, px, partner, uint2(0, 0));
        return;
    }
    // ---- canonical: RIS over the candidates of the pixel's light-grid cell
    RWByteAddressBuffer grid = ResourceDescriptorHeap[pu0.y];
    const uint base = pt_grid_cell(px, s.p.z) * 17u;
    const uint n_cell_total = grid.Load(base * 4u);
    const uint n = min(min(n_cell_total, (uint)pt1.x), 16u);
    const uint n_all = min((uint)pt1.w, 128u);
    // CSLightGrid stores n_total (every frame light whose range intersects this froxel's conservative AABB).
    // When n_cell_total <= n and the pixel lies within the grid far plane (pt4.w), 100% of lights that can reach this
    // pixel are already in the cell, so global fallback picks (k_glob) are mathematically unnecessary (and drop variance).
    const float grid_zfar = pt4.w > 0.0 ? pt4.w : (pt2.x * exp2((float)pu1.z / pt2.y));
    const bool cell_truncated = (n_cell_total > n) || (s.p.z > grid_zfar);
    const uint k_glob = (cell_truncated && n_all > n) ? di_cfg_global() : 0u;
    uint seed = hash(px.x * 7919u + px.y * 104729u + (uint)screen.w * 15485863u + 0x2545F491u);
    if (n == 0u && k_glob == 0u) {
        const float3 cache_l = di_cache_light(s, px, seed);
#ifndef RESTIR_DI_FAST4
        if (!shade_here) {
            RWTexture2D<float4> raw_dl = ResourceDescriptorHeap[u5.x];
            raw_dl[px] = float4(cache_l, 1.0);
        } else
#endif
        {
            di_write_full(px, cache_l, 0.0, 1.0);
        }
        di_store(dst, px, partner, uint2(0, 0));
        return;
    }
#ifdef RESTIR_DI_FAST4
    const uint kx = di_cfg_split() ? min(u6.y, 4u) : 0u;
    const bool exact = true;
    const bool fast4 = true;
    const float dens_a = 1.0;
    const bool direct_fit = k_glob == 0u && kx > 0u && n <= kx;
    DlTop4 top4 = dl_top4_init();
    uint contributing = 0u;
    uint4 mask = uint4(0u, 0u, 0u, 0u);
    Picker pk = picker_init();
    const float dens_b = n_all > 0u ? (float)k_glob / (float)n_all : 0.0;
    uint pick2 = 0u;
    float p2 = 0.0;
    float3 v_c = 0.0, v_2 = 0.0;
    bool have_vc = false, have_v2 = false;
    const float inv_dens = 1.0 / max(dens_a + dens_b, 1e-20);
    const float scene_range = max(up_dir.w, 1.0) * 12.0;
    if (direct_fit) {
        // Fast path: all cell lights fit in top4 and no global picks exist. Load all <=4 indices in one 128-bit read and
        // run only the cheap sphere + hemisphere cull here; full light_term is evaluated once in the shading loop below.
        const uint4 ids = grid.Load4((base + 1u) * 4u);
        for (uint k = 0; k < n; ++k) {
            const uint li = k == 0u ? ids.x : k == 1u ? ids.y : k == 2u ? ids.z : ids.w;
            if (li >= (uint)pt1.w) continue;
            const PtLight l = pt_lights[li];
            if (l.color_intensity.w <= 0.0) continue;
            const float3 delta = l.pos_range.xyz - s.p;
            if (dot(s.n, delta) <= 0.0) continue;
            const float range = l.pos_range.w > 0.0 ? l.pos_range.w : scene_range;
            const float d2 = dot(delta, delta);
            if (d2 <= 1e-6 || d2 >= range * range) continue;
            if (contributing == 0u) top4.idx.x = li;
            else if (contributing == 1u) top4.idx.y = li;
            else if (contributing == 2u) top4.idx.z = li;
            else top4.idx.w = li;
            ++contributing;
        }
    }
    const float3 cache_l = di_cache_light(s, px, seed);
    if (direct_fit && contributing == 0u) {
        di_write_full(px, cache_l, 0.0, 1.0);
        di_store(dst, px, partner, uint2(0, 0));
        return;
    }
    const LightView lv = light_view(s);
    if (!direct_fit) {
        uint4 cached_ids = 0;
        for (uint k = 0; k < n; ++k) {
            if ((k & 3u) == 0u) cached_ids = grid.Load4((base + 1u + k) * 4u);
            const uint li = (k & 3u) == 0u ? cached_ids.x : (k & 3u) == 1u ? cached_ids.y : (k & 3u) == 2u ? cached_ids.z : cached_ids.w;
            if (k_glob > 0u)
                mask |= select(uint4(0u, 1u, 2u, 3u) == ((li >> 5) & 3u).xxxx, uint4(1u, 1u, 1u, 1u) << (li & 31u), uint4(0u, 0u, 0u, 0u));
            float3 v;
            const float p = di_target(s, lv, li, v);
            if (p <= 0.0) continue;
            ++contributing;
            if (kx > 0u) {
                uint ei; float ep;
                if (dl_top4_insert_evict(top4, kx, li, p, ei, ep)) {
                    const float w = ep * inv_dens;
                    if (picker_add(pk, w, rnd(seed))) { pk.pick = ei; pk.p = ep; have_vc = (ei == li); if (have_vc) v_c = v; }
                    if (rnd(seed) * pk.wsum < w) { pick2 = ei; p2 = ep; have_v2 = (ei == li); if (have_v2) v_2 = v; }
                }
            } else {
                const float w = p * inv_dens;
                if (picker_add(pk, w, rnd(seed))) { pk.pick = li; pk.p = p; v_c = v; have_vc = true; }
                if (rnd(seed) * pk.wsum < w) { pick2 = li; p2 = p; v_2 = v; have_v2 = true; }
            }
        }
        if (contributing == 0u && k_glob == 0u) {
            di_write_full(px, cache_l, 0.0, 1.0);
            di_store(dst, px, partner, uint2(0, 0));
            return;
        }
    }
    uint nx = 0u;
    uint4 exmask = uint4(0u, 0u, 0u, 0u);
    if (direct_fit) {
        nx = contributing;
    } else {
        nx = dl_top4_count(top4, kx);
        if (k_glob > 0u || contributing > nx) exmask = dl_top4_mask(top4, nx);
    }
    const bool vis_mode = true;
#else
    const LightView lv = light_view(s);
    const uint k_init = di_cfg_init();
    uint4 mask = uint4(0u, 0u, 0u, 0u);    // the canonical domain: the lights of the cell (a vector, not an array: no local memory)
    uint contributing = 0u;
    Picker pk = picker_init();
    const bool exact = k_init == 0u || k_init >= n;
    const float dens_a = exact ? 1.0 : (n > 0u ? (float)k_init / (float)n : 0.0);
    const float dens_b = n_all > 0u ? (float)k_glob / (float)n_all : 0.0;
    const float m_init = 1.0;
    // a second, independent selection from the same candidate stream (same weights): the second canonical sample used when the
    // history has no sample to spend the second shadow ray on
    uint pick2 = 0u;
    float p2 = 0.0;
    float3 v_c = 0.0, v_2 = 0.0;
    bool have_vc = false, have_v2 = false;
    // Split (like the per-pixel estimator): the K brightest lights of the pixel (the shadowed-lights setting) are shaded exactly with
    // their own shadow rays every frame, and the reservoir covers the other lights (its target is 0 for those). Every nearby torch then
    // casts its own shadow without pick noise.
    const uint kx = (exact && di_cfg_split()) ? dl_exact_count() : 0u;
    const bool fast4 = kx <= 4u;
    DlTop4 top4 = dl_top4_init();
    DlTop top = dl_top_init();
    const float inv_dens = 1.0 / max(dens_a + dens_b, 1e-20);
    const bool direct_fit = exact && k_glob == 0u && kx > 0u && n <= kx;
    uint4 cached_ids = 0;
    for (uint k = 0; k < n; ++k) {
        if ((k & 3u) == 0u) cached_ids = grid.Load4((base + 1u + k) * 4u);
        const uint li = (k & 3u) == 0u ? cached_ids.x : (k & 3u) == 1u ? cached_ids.y : (k & 3u) == 2u ? cached_ids.z : cached_ids.w;
        if (k_glob > 0u)
            mask |= select(uint4(0u, 1u, 2u, 3u) == ((li >> 5) & 3u).xxxx, uint4(1u, 1u, 1u, 1u) << (li & 31u), uint4(0u, 0u, 0u, 0u));
        if (exact) {
            // Single-pass RIS over the cell: top-kx lights stay in DlTop4 (registers) or DlTop (>4); evicted lights stream into pk / pick2
            float3 v;
            const float p = di_target(s, lv, li, v);
            if (p <= 0.0) continue;
            if (direct_fit) {
                if (fast4) {
                    if (contributing == 0u) { top4.idx.x = li; top4.w.x = p; }
                    else if (contributing == 1u) { top4.idx.y = li; top4.w.y = p; }
                    else if (contributing == 2u) { top4.idx.z = li; top4.w.z = p; }
                    else { top4.idx.w = li; top4.w.w = p; }
                } else {
                    top.idx[contributing] = li; top.w[contributing] = p;
                }
                ++contributing;
                continue;
            }
            ++contributing;
            if (kx > 0u) {
                uint ei; float ep;
                const bool evicted = fast4 ? dl_top4_insert_evict(top4, kx, li, p, ei, ep)
                                           : dl_top_insert_evict(top, kx, li, p, ei, ep);
                if (evicted) {
                    const float w = ep * inv_dens;
                    if (picker_add(pk, w, rnd(seed))) { pk.pick = ei; pk.p = ep; have_vc = (ei == li); if (have_vc) v_c = v; }
                    if (rnd(seed) * pk.wsum < w) { pick2 = ei; p2 = ep; have_v2 = (ei == li); if (have_v2) v_2 = v; }
                }
            } else {
                const float w = p * inv_dens;
                if (picker_add(pk, w, rnd(seed))) { pk.pick = li; pk.p = p; v_c = v; have_vc = true; }
                if (rnd(seed) * pk.wsum < w) { pick2 = li; p2 = p; v_2 = v; have_v2 = true; }
            }
        } else {
            // the crowd count still covers every candidate of the cell
            PtLight l = pt_lights[li];
            const float3 dlt = l.pos_range.xyz - s.p;
            const float range = l.pos_range.w > 0.0 ? l.pos_range.w : lv.scene_range;
            const float d2 = dot(dlt, dlt);
            if (l.color_intensity.w > 0.0 && d2 > 1e-6 && d2 < range * range && dot(s.n, dlt) > 0.0) ++contributing;
        }
    }
    const float3 cache_l = di_cache_light(s, px, seed);
    if (contributing == 0u && k_glob == 0u) {
        if (!shade_here) {
            RWTexture2D<float4> raw_dl = ResourceDescriptorHeap[u5.x];
            raw_dl[px] = float4(cache_l, 1.0);
        } else {
            di_write_full(px, cache_l, 0.0, 1.0);
        }
        di_store(dst, px, partner, uint2(0, 0));
        return;
    }
    uint nx = 0u;
    uint4 exmask = uint4(0u, 0u, 0u, 0u);
    if (direct_fit) {
        nx = contributing;
    } else if (fast4) {
        nx = dl_top4_count(top4, kx);
        if (k_glob > 0u || contributing > nx) exmask = dl_top4_mask(top4, nx);
    } else {
        for (uint jx = 0; jx < kx; ++jx) if (top.w[jx] > 0.0) nx = jx + 1u;
        float wex_unused;
        if (k_glob > 0u || contributing > nx) exmask = dl_top_mask(top, nx, wex_unused);
    }
    const bool vis_mode = shade_here && di_cfg_visibility();
#endif
    const float crowd = pt_crowd((float)contributing);
    // When all lights of the frame fit in the cell (k_glob == 0) and every contributing light is already in top[0..nx-1],
    // the residual reservoir is identically empty: skip global picks, reprojection, history loads, and MIS completely,
    // while sharing the single top[0..nx-1] shading loop below (avoids duplicating RayQuery state machines).
    const bool skip_res = exact && k_glob == 0u && contributing <= nx;
    DiRes r = di_empty();
    float vis_sel = 1.0;
    float3 v_sel = 0.0;
    bool have_vsel = false;
    const float3 o = ray_origin_of(s);
    if (!skip_res) {
#ifndef RESTIR_DI_FAST4
        if (!exact) {
            for (uint j = 0; j < k_init; ++j) {
                const uint li = grid.Load((base + 1u + min((uint)(rnd(seed) * n), n - 1u)) * 4u);
                float3 v;
                const float p = di_target(s, lv, li, v);
                if (picker_add(pk, p / (dens_a + dens_b), rnd(seed))) { pk.pick = li; pk.p = p; v_c = v; have_vc = true; }
                if (p > 0.0 && rnd(seed) * pk.wsum < p / (dens_a + dens_b)) { pick2 = li; p2 = p; v_2 = v; have_v2 = true; }
            }
        }
#endif
        for (uint g = 0; g < k_glob; ++g) {
            const uint li = min((uint)(rnd(seed) * n_all), n_all - 1u);
            const uint wsel = (li >> 5) & 3u;
            const uint mw = wsel == 0u ? mask.x : wsel == 1u ? mask.y : wsel == 2u ? mask.z : mask.w;
            const bool in_cell = (mw & (1u << (li & 31u))) != 0u;
            float3 v;
            const float p = dl_in_mask(exmask, li) ? 0.0 : di_target(s, lv, li, v);
            if (picker_add(pk, p / ((in_cell ? dens_a : 0.0) + dens_b), rnd(seed))) { pk.pick = li; pk.p = p; v_c = v; have_vc = true; }
            if (p > 0.0 && rnd(seed) * pk.wsum < p / ((in_cell ? dens_a : 0.0) + dens_b)) { pick2 = li; p2 = p; v_2 = v; have_v2 = true; }
        }
        DiRes rc = di_empty();
        float pc_c = 0.0;                       // target of the canonical sample
        if (pk.p > 0.0) {
            rc.light = pk.pick; rc.u = (floor(r2_frac(px, 4u) * 256.0) + 0.5) / 256.0;     // as stored (8 bits per axis)
            rc.W = pk.wsum / pk.p; rc.m = 1u; pc_c = pk.p;
        } else rc.m = 1u;
        float vis_c = 1.0;
        if (vis_mode && pc_c > 0.0) vis_c = pt_shadow_u(o, rc.light, rc.u);
        // the history: reprojected reservoir, its light in this frame (map) and in the previous one (its own target)
        DiRes rp = di_empty();
        uint mapped = RS_NO_LIGHT;
        float Mp = 0.0, pc_p = 0.0, pp_p = 0.0;
        RWByteAddressBuffer aux = ResourceDescriptorHeap[rs_aux];
        float3 v_p = 0.0;
        if (di_cfg_temporal() && temporal.w > 0.5) {
            int2 q;
            Texture2D<uint> zn_prev = ResourceDescriptorHeap[u1.w];
            if (reproject(px, q)) {
                const float4 zp = unpack_zn(zn_prev.Load(int3(q, 0)));
                if (zp.w > 0.5 && surfaces_similar(s.p.z, s.n, zp.x, oct_decode(zp.yz), 0.08, 0.9)) {
                    RWTexture2D<uint2> prev = ResourceDescriptorHeap[rs_di_prev];
                    rp = di_unpack(prev[q]);
                    Mp = (float)min(rp.m, di_cfg_mcap());
                    if (Mp > 0.0 && rp.W > 0.0) {
                        mapped = aux.Load(RS_AUX_MAP + rp.light * 4u);
                        if (mapped != RS_NO_LIGHT) {
                            pc_p = dl_in_mask(exmask, mapped) ? 0.0 : di_target(s, lv, mapped, v_p);
                            pp_p = pc_p > 0.0 ? di_target_prev(s, lv, rp.light) : 0.0;
                        }
                    }
                }
            }
        }
        // Combine the mutually-exclusive second shadow ray (history sample vs second canonical sample) into a single
        // coherent pt_shadow_u call: eliminates a duplicate inline RayQuery and avoids serializing divergent warp lanes.
        const bool second = vis_mode && pc_p <= 0.0 && p2 > 0.0;
        const float Nc = second ? 2.0 : 1.0;
        DiRes r2s = rc;
        r2s.light = pick2; r2s.u = (floor(r2_frac(px, 6u) * 256.0) + 0.5) / 256.0;
        const bool trace_2p = vis_mode && (pc_p > 0.0 || second);
        const float vis_2p = trace_2p ? pt_shadow_u(o, pc_p > 0.0 ? mapped : pick2, pc_p > 0.0 ? rp.u : r2s.u) : 0.0;
        const float vis_2 = second ? vis_2p : 0.0;
        const float vis_p = (vis_mode && pc_p > 0.0) ? vis_2p : (pc_p > 0.0 ? 1.0 : 0.0);
        const float vm_c = vis_mode ? vis_c : 1.0;
        const float pp_c = (Mp > 0.0 && pc_c > 0.0 && vm_c > 0.0) ? di_target_prev(s, lv, aux.Load(RS_AUX_INV + rc.light * 4u)) : 0.0;
        const float pp_2 = (Mp > 0.0 && second && vis_2 > 0.0) ? di_target_prev(s, lv, aux.Load(RS_AUX_INV + pick2 * 4u)) : 0.0;
        const float m_c = pc_c > 0.0 ? pc_c / (Nc * pc_c + Mp * pp_c * vm_c) : 0.0;
        const float m_2 = second ? p2 / (Nc * p2 + Mp * pp_2 * vis_2) : 0.0;
        const float hp = Mp * pp_p * vis_p;
        const float m_p = hp > 0.0 ? hp / (Nc * pc_p + hp) : 0.0;
        const float tc = pc_c * vm_c, t2 = p2 * vis_2, tp = pc_p * vis_p;          // combining targets
        const float wc = m_c * tc * rc.W, w2 = m_2 * t2 * (pk.wsum / max(p2, 1e-20)), wp = m_p * tp * rp.W;
        const float wsum = wc + w2 + wp;
        r = rc;
        r.m = (uint)min(Nc + Mp, (float)di_cfg_mcap());
        vis_sel = vm_c;
        v_sel = v_c;
        have_vsel = have_vc;
        if (wsum > 0.0) {
            const float x = rnd(seed) * wsum;
            if (x < wp) { r.light = mapped; r.u = rp.u; r.W = wsum / tp; vis_sel = vis_p; v_sel = v_p; have_vsel = true; }
            else if (x < wp + w2) { r.light = pick2; r.u = r2s.u; r.W = wsum / t2; vis_sel = vis_2; v_sel = v_2; have_vsel = have_v2; }
            else { r.W = wsum / tc; }
        } else r.W = 0.0;
    }
#ifdef RESTIR_DI_FAST4
    {
        float3 dl = 0.0;
        if (r.W > 0.0) {
            if (!have_vsel) { if (di_target(s, lv, r.light, v_sel) <= 0.0) v_sel = 0.0; }
            dl = v_sel * (r.W * vis_sel);
        }
        // Clustered lights share one shadow ray (2026-12-08). One fire, lava sheet or spell is several lights a few units apart
        // (five per flame in the Underworld): the exact lights of a pixel were then four rays to the same flame. Lights closer to
        // each other than 0.35 of their range form a group; one member is picked with probability proportional to its unshadowed
        // light at this pixel and its visibility is applied to the whole group. E[sum L_i * V_pick] = sum L_i * V_i: the estimator
        // of the group's shadowed light is unbiased, and r2_frac stratifies the pick over the frames of the accumulation.
        // A pixel without a group traces exactly the rays it did (same order, same sample points).
        float4 vr = 0.0, vg = 0.0, vb = 0.0, lw = 0.0, qx = 0.0, qy = 0.0, qz = 0.0, qr = 1.0;
        [unroll] for (uint j0 = 0; j0 < 4u; ++j0) {
            if (j0 >= nx) break;
            const PtLight l0 = pt_lights[dl_top4_idx(top4, j0)];
            LightTerm lt;
            if (light_term(s, lv, l0.pos_range, l0.color_intensity, lt)) {
                const float ltl = lum(lt.value);
                if (ltl > 3e-4) {
                    vr[j0] = lt.value.r; vg[j0] = lt.value.g; vb[j0] = lt.value.b; lw[j0] = ltl;
                    qx[j0] = l0.pos_range.x; qy[j0] = l0.pos_range.y; qz[j0] = l0.pos_range.z;
                    qr[j0] = l0.pos_range.w > 0.0 ? l0.pos_range.w : scene_range;
                }
            }
        }
        uint4 grp = uint4(0u, 1u, 2u, 3u);
        uint4 gsize = uint4(1u, 1u, 1u, 1u);
        const bool group_on = di_cfg_group();
        [unroll] for (uint jg = 1; jg < 4u; ++jg) {
            [unroll] for (uint ig = 0; ig < jg; ++ig) {
                const float3 dq = float3(qx[jg] - qx[ig], qy[jg] - qy[ig], qz[jg] - qz[ig]);
                const float rm = 0.35 * min(qr[jg], qr[ig]);
                // (DI_GROUP_MAX lights at most per ray. Measured against a 400-frame render of the per-light rays, lava realms at 4K:
                // 4 per ray: ReSTIR pass -40..-50%, 0.9..1.7% of the pixels (penumbrae of the flames) about 10 levels darker, since
                // the all-or-nothing samples pass the history clamp and the light knee; 2 per ray: half the gain, 0.4..0.6%)
                if (group_on && grp[jg] == jg && grp[ig] == ig && gsize[ig] < DI_GROUP_MAX && lw[jg] > 0.0 && lw[ig] > 0.0 && dot(dq, dq) < rm * rm) {
                    grp[jg] = ig; gsize[ig] += 1u;
                }
            }
        }
        // (its own step per frame: r2_frac advances every salt by the same two steps, which would lock the pick to the shadow
        // ray's point on the emitter: a member would always be sampled on the same arc of its disk)
        const float u_pick = frac((float)(hash(px.x * 1973u + px.y * 9277u + 0x68E31DA4u) >> 8) * (1.0 / 16777216.0) +
                                  (float)((uint)screen.w & 0xFFFFu) * 0.5497004779);
        [loop] for (uint j = 0; j < nx; ++j) {
            if (lw[j] <= 0.0 || grp[j] != j) continue;
            // (the leader is the group's first member: members are k >= j with grp[k] == j)
            const float4 mw = select(grp == j.xxxx, lw, 0.0);
            const float wsum = mw.x + mw.y + mw.z + mw.w;
            const float3 gsum = float3(dot(vr, select(grp == j.xxxx, 1.0, 0.0)), dot(vg, select(grp == j.xxxx, 1.0, 0.0)), dot(vb, select(grp == j.xxxx, 1.0, 0.0)));
            // one uniform number through the group's cumulative weights: member k with probability lw[k] / wsum
            const float target = frac(u_pick + 0.754878 * (float)j) * wsum;
            const uint pick = target < mw.x ? 0u : target < mw.x + mw.y ? 1u : target < mw.x + mw.y + mw.z ? 2u : (mw.w > 0.0 ? 3u : (mw.z > 0.0 ? 2u : (mw.y > 0.0 ? 1u : 0u)));
            if (j > 0u && wsum < lum(dl) * 0.004) { dl += gsum * 0.5; continue; }
            dl += gsum * pt_shadow_l(o, pt_lights[dl_top4_idx(top4, pick)], r2_frac(px, 3u + 8u * j));
        }
        di_write_full(px, cache_l, dl, crowd);
    }
#else
    if (!shade_here) {
        RWTexture2D<float4> raw_dl = ResourceDescriptorHeap[u5.x];
        raw_dl[px] = float4(cache_l, crowd);
    } else {
        float3 dl = 0.0;
        if (vis_mode) {
            if (r.W > 0.0) {
                if (!have_vsel) { if (di_target(s, lv, r.light, v_sel) <= 0.0) v_sel = 0.0; }
                dl = v_sel * (r.W * vis_sel);
            }
            [loop] for (uint j = 0; j < nx; ++j) {
                const uint li = fast4 ? dl_top4_idx(top4, j) : top.idx[j];
                const PtLight l = pt_lights[li];
                LightTerm lt;
                if (light_term(s, lv, l.pos_range, l.color_intensity, lt)) {
                    const float ltl = lum(lt.value);
                    if (ltl <= 3e-4) continue;
                    if (j > 0u && ltl < lum(dl) * 0.004) { dl += lt.value * 0.5; continue; }
                    dl += lt.value * pt_shadow_l(o, l, r2_frac(px, 3u + 8u * j));
                }
            }
        } else {
            float vis;
            dl = di_shade(s, lv, r, o, px, vis);
            if (di_cfg_discard() && vis <= 0.0) r.W = 0.0;
        }
        di_write_full(px, cache_l, dl, crowd);
    }
#endif
    di_store(dst, px, partner, di_pack(r));
}

// ---------------------------------------------------------------- DI checkerboard: the untraced pixel of each pair
// (same pair grid as CSRestirDi). Its 4 neighbours all traced this frame (the parity alternates with the row); their emitted light
// is averaged with depth / normal weights (a joint bilateral reconstruction, as the interleaved bounce gather of CSTemporal).
// Reads and writes disjoint pixel sets of raw_dl. A neighbour on another surface keeps a tiny weight, so a pixel no neighbour
// matches takes its nearest match instead of nothing.
[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSRestirDiFill(uint3 id : SV_DispatchThreadID) {
    int2 px, m;
    if (!di_checker_pixel(id.xy, px, m) || m.x < 0) return;
    RWTexture2D<float4> raw_dl = ResourceDescriptorHeap[u5.x];
    const Surface s = surface_gi(m, false);
    if (!s.valid) { raw_dl[m] = 0.0; return; }
    const float inv_z = 1.0 / max(s.p.z, 1e-3);
    const int2 nb[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    float3 sum = 0.0;
    float sw = 0.0;
    [unroll] for (int k = 0; k < 4; ++k) {
        const int2 q = m + nb[k];
        if (any(q < int2(window.xy)) || any(q >= int2(window.zw))) continue;
        const Surface t = surface_gi(q, false);
        if (!t.valid) continue;
        const float dz = abs(t.p.z - s.p.z) * inv_z;
        float wn = saturate(dot(t.n, s.n));
        wn *= wn; wn *= wn; wn *= wn;                                  // ^8
        const float w = max(exp2(-dz * 60.0) * wn, 1e-6);
        sum += fin3(raw_dl[q].rgb) * w; sw += w;
    }
    raw_dl[m] = float4(sw > 0.0 ? sum / sw : 0.0, 1.0);
}

// ---------------------------------------------------------------- DI: spatial reuse + shading
[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSRestirDiSpatial(uint3 id : SV_DispatchThreadID) {
    const int2 px = int2(id.xy) + int2(window.xy);
    if (px.x >= (int)window.z || px.y >= (int)window.w) return;
    RWTexture2D<uint2> src = ResourceDescriptorHeap[rs_di_tmp];
    RWTexture2D<uint2> dst = ResourceDescriptorHeap[rs_di_cur];
    RWTexture2D<uint> zn = ResourceDescriptorHeap[u1.z];
    const Surface s = surface_trace(px);
    if (!s.valid) {
        RWTexture2D<float4> raw_dl = ResourceDescriptorHeap[u5.x];
        raw_dl[px] = 0.0;
        dst[px] = uint2(0, 0);
        return;
    }
    const LightView lv = light_view(s);
    uint seed = hash(px.x * 15731u + px.y * 789221u + (uint)screen.w * 1376312589u + 0x68E31DA4u);
    const DiRes rc = di_unpack(src[px]);
    float3 v;
    const float pc_c = rc.W > 0.0 ? di_target(s, lv, rc.light, v) : 0.0;
    const float Mc = (float)max(rc.m, 1u);
    const uint k = di_cfg_spatial();
    const float radius = asfloat(rs_radius);
    const float rot = rnd(seed) * 2.0 * PI;
    // accepted neighbours first (their count k' sets the pairwise shares)
    int2 nb[15];
    uint kk = 0;
    for (uint i = 0; i < k && i < 15u; ++i) {
        const float a = rot + i * 2.39996323, rr = radius * sqrt((i + rnd(seed)) / k);
        const int2 q = px + int2(round(float2(cos(a), sin(a)) * max(rr, 1.0)));
        if (any(q < int2(window.xy)) || any(q >= int2(window.zw)) || all(q == px)) continue;
        const float4 zq = unpack_zn(zn[q]);
        if (zq.w < 0.5 || !surfaces_similar(s.p.z, s.n, zq.x, oct_decode(zq.yz), 0.1, 0.9)) continue;
        nb[kk++] = q;
    }
    float m_tot = Mc;
    DiRes nr[15];
    float pq_own[15];
    for (uint j = 0; j < kk; ++j) {
        nr[j] = di_unpack(src[nb[j]]);
        m_tot += (float)max(nr[j].m, 1u);
    }
    // pairwise MIS (canonical-defensive, confidence weighted): pair j has the share (Mc/k' + Mj) / Mtot and balances the canonical
    // (Mc/k' x target here) against neighbour j (Mj x target at the neighbour)
    float m_c = kk == 0u ? 1.0 : 0.0;
    Picker pk = picker_init();
    DiRes sel = rc;
    float sel_p = pc_c;
    for (uint j2 = 0; j2 < kk; ++j2) {
        const Surface sq = surface_trace(nb[j2]);
        const LightView lq = light_view(sq);
        const DiRes rq = nr[j2];
        const float Mq = (float)max(rq.m, 1u), mcs = Mc / (float)kk;
        const float share = (mcs + Mq) / m_tot;
        // canonical sample seen by neighbour j
        const float pq_c = pc_c > 0.0 ? di_target(sq, lq, rc.light, v) : 0.0;
        if (pc_c > 0.0) m_c += share * (mcs * pc_c) / (mcs * pc_c + Mq * pq_c);
        // neighbour j's sample here and at its owner
        if (rq.W <= 0.0) continue;
        const float pc_q = di_target(s, lv, rq.light, v);
        if (pc_q <= 0.0) continue;
        const float pq_q = di_target(sq, lq, rq.light, v);
        const float m_q = share * (Mq * pq_q) / (Mq * pq_q + mcs * pc_q);
        if (picker_add(pk, m_q * pc_q * rq.W, rnd(seed))) { sel = rq; sel_p = pc_q; }
    }
    if (pc_c > 0.0 && picker_add(pk, m_c * pc_c * rc.W, rnd(seed))) { sel = rc; sel_p = pc_c; }
    DiRes r = sel;
    r.m = (uint)min(m_tot, (float)di_cfg_mcap());
    r.W = (pk.wsum > 0.0 && sel_p > 0.0) ? pk.wsum / sel_p : 0.0;
    float vis;
    const float3 dl = di_shade(s, lv, r, ray_origin_of(s), px, vis);
    di_write(px, dl);
    if (di_cfg_discard() && vis <= 0.0) r.W = 0.0;
    dst[px] = di_pack(r);
}

// ================================================================ ReSTIR GI
// reservoir (32 bytes = two uint4): [0] world position of the sample point (xyz), packed octahedral world normal;
// [1] game-lit radiance (R11G11B10F), emitted radiance (R11G11B10F), W (float), M (16 bits) | flags (16 bits)
struct GiRes { float3 xs; float3 ns; float3 lgi; float3 lge; float W; uint m; };
GiRes gi_empty() { GiRes r; r.xs = 0.0; r.ns = float3(0, 0, 1); r.lgi = 0.0; r.lge = 0.0; r.W = 0.0; r.m = 0; return r; }
uint pack_r11g11b10(float3 c) {
    // round to nearest (truncation biased the stored radiance about 1% low)
    const uint3 h = f32tof16(clamp(c, 0.0, 60000.0)) + uint3(8u, 8u, 16u);
    return (min(h.x >> 4, 0x7BFu)) | (min(h.y >> 4, 0x7BFu) << 11) | (min(h.z >> 5, 0x3DFu) << 22);
}
float3 unpack_r11g11b10(uint v) {
    return f16tof32(uint3((v & 0x7FFu) << 4, ((v >> 11) & 0x7FFu) << 4, ((v >> 22) & 0x3FFu) << 5));
}
void gi_store(RWStructuredBuffer<uint4> b, uint idx, GiRes r) {
    b[idx * 2u] = uint4(asuint(r.xs), pack_oct(r.ns));
    b[idx * 2u + 1u] = uint4(pack_r11g11b10(r.lgi), pack_r11g11b10(r.lge), asuint(max(r.W, 0.0)), min(r.m, 0xFFFFu));
}
GiRes gi_load(RWStructuredBuffer<uint4> b, uint idx) {
    const uint4 a = b[idx * 2u], c = b[idx * 2u + 1u];
    GiRes r;
    r.xs = asfloat(a.xyz); r.ns = unpack_oct(a.w);
    r.lgi = unpack_r11g11b10(c.x); r.lge = unpack_r11g11b10(c.y);
    r.W = asfloat(c.z); r.m = c.w & 0xFFFFu;
    if (!(r.W > 0.0) || r.W > 1e30 || any(!(abs(r.xs) < 1e30))) r.W = 0.0;
    return r;
}
uint gi_cfg_rays() { return rs_gi_cfg & 15u; }
uint gi_cfg_spatial() { return (rs_gi_cfg >> 4) & 15u; }
uint gi_cfg_mcap() { return (rs_gi_cfg >> 8) & 511u; }
bool gi_cfg_temporal() { return ((rs_gi_cfg >> 17) & 1u) != 0u; }
bool gi_cfg_shade_here() { return ((rs_gi_cfg >> 18) & 1u) != 0u; }
uint gi_cfg_bw() { return rs_gi_cfg >> 19; }
uint2 phase_of(uint frame) {
    static const uint2 kPh[4] = {uint2(0, 0), uint2(1, 1), uint2(1, 0), uint2(0, 1)};
    return kPh[frame & 3u];
}
// the surface a block's reservoir belongs to this frame: its traced pixel (one per 2x2 block, rotating)
bool gi_receiver(int2 blk, out int2 px, out Surface s) {
    px = blk * 2 + int2(phase_offset());
    s = (Surface)0;
    s.valid = false;
    if (any(px < int2(window.xy)) || any(px >= int2(window.zw))) return false;
    s = surface_gi(px);
    if (!s.valid) return false;
    if ((s.material == 7u || s.material == 8u) && quality.z >= 3.0) return false;     // reflections: traced by CSTrace
    return true;
}
// target of a GI sample at a receiver, in area measure: f = L x cos_r x cos_s / d^2 (/ PI for the game-lit radiance, x the
// emissive gain for the emitted part, which fades over the bounce reach like the per-pixel bounce); luminance of both parts
static const float GI_MIN_D2_SCALE = 0.04;   // d^2 >= (0.2 x scene scale)^2: no singularity at contact
float gi_target(float3 o_r, float3 n_r, GiRes y, out float3 f_gi, out float3 f_ge) {
    f_gi = 0.0; f_ge = 0.0;
    const float3 xs = world_to_view(y.xs), ns = normalize(world_to_view_dir(y.ns));
    const float3 d = xs - o_r;
    const float d2 = dot(d, d);
    if (d2 <= 1e-8) return 0.0;
    const float dist = sqrt(d2);
    const float3 w = d / dist;
    const float cr = dot(n_r, w), cs = dot(ns, -w);
    if (cr <= 0.0 || cs <= 0.0) return 0.0;
    const float g = cr * cs / max(d2, GI_MIN_D2_SCALE * up_dir.w * up_dir.w);
    f_gi = y.lgi * (g / PI);
    f_ge = y.lge * (g * emit.z * saturate(1.0 - dist / radii.y));
    return lum(f_gi) + lum(f_ge);
}
// visibility of a sample point (world space) from a receiver's ray origin (view space); the ray stops just short of the surface
float gi_visible(float3 o, float3 xs_world) {
    const float3 dv = world_to_view(xs_world) - o;
    const float dist = length(dv);
    if (dist <= 1e-4) return 1.0;
    return trace_visibility(o, dv / dist, max(dist * 0.97 - up_dir.w * 0.02, 1e-3), 0xFF);
}
// one bounce ray as the path-tracing tiers see it (rt_shaders.hlsl trace_radiance with path tracing, no lights at the hit):
// hit point / normal, radiance of the hit as the game lights it plus the cache's multi-bounce part, raw emitted radiance
bool gi_trace(float3 o, float3 d, out float3 xs, out float3 ns, out float3 lgi, out float3 lge) {
    RayQuery<RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> q;
    RayDesc r; r.Origin = o; r.Direction = d; r.TMin = 0.0; r.TMax = radii.y;
    q.TraceRayInline(scene, RAY_FLAG_NONE, RT_MASK_NO_TRANSLUCENT, r);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            alpha_pass(q.CandidateInstanceID(), q.CandidateGeometryIndex(), q.CandidatePrimitiveIndex(), q.CandidateTriangleBarycentrics()))
            q.CommitNonOpaqueTriangleHit();
    }
    lge = 0.0;
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        xs = o + d * radii.y; ns = -d; lgi = sky.rgb;
        return false;
    }
    GeoRecord g = geos[q.CommittedInstanceID() + q.CommittedGeometryIndex()];
    xs = o + d * q.CommittedRayT();
    float3 albedo;
    lgi = shade_hit(g, q.CommittedPrimitiveIndex(), q.CommittedTriangleBarycentrics(), q.CommittedObjectToWorld3x4(), d, xs, false, true,
                    albedo, ns, lge);
    float3 hit_g;
    if (pt_hit_gi(xs + ns * max(up_dir.w * 0.02, 0.01), ns, hit_g)) lgi += albedo * hit_g * pt1.z;
    return true;
}

// ---------------------------------------------------------------- GI: initial candidates + temporal reuse (one thread per block)
[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSRestirGi(uint3 id : SV_DispatchThreadID) {
    const int2 blk = int2(id.xy) + int2(window.xy) / 2;
    const uint bw = gi_cfg_bw();
    if (blk.x * 2 >= (int)window.z || blk.y * 2 >= (int)window.w || (uint)blk.x >= bw) return;
    const uint bidx = (uint)blk.y * bw + (uint)blk.x;
    const bool shade_here = gi_cfg_shade_here();
    RWStructuredBuffer<uint4> dst = ResourceDescriptorHeap[shade_here ? rs_gi_cur : rs_gi_tmp];
    int2 px; Surface s;
    if (!gi_receiver(blk, px, s)) { gi_store(dst, bidx, gi_empty()); return; }
    const float3 o = ray_origin_of(s);
    uint seed = hash(px.x * 2654435761u + px.y * 40503u + (uint)screen.w * 2246822519u + 0x3C6EF372u);
    // ---- canonical: N cosine-weighted rays, resampled in area measure (pdf_A = cos_r / PI x cos_s / d^2)
    const uint nr = max(gi_cfg_rays(), 1u);
    Picker pk = picker_init();
    GiRes rc = gi_empty();
    float pc_c = 0.0;
    const float azimuth = frac(rnd(seed) + ign(float2(px), screen.w) * 0.618);
    const float inv_nr = 1.0 / (float)nr;
    float3 nt, nb; basis(s.n, nt, nb);
    for (uint k = 0; k < nr; ++k) {
        const float3 d = cosine_dir_basis(nt, nb, s.n, (k + rnd(seed)) * inv_nr, frac(azimuth + k * 0.618034));
        GiRes y;
        gi_trace(o, d, y.xs, y.ns, y.lgi, y.lge);
        const float3 dv = y.xs - o;
        const float d2 = max(dot(dv, dv), 1e-8);
        const float cr = max(dot(s.n, d), 1e-4), cs = dot(y.ns, -d);
        if (cs <= 1e-4) continue;
        const float pdf_a = cr / PI * cs / max(d2, GI_MIN_D2_SCALE * up_dir.w * up_dir.w);
        y.xs = view_to_world(y.xs); y.ns = view_to_world_dir(y.ns);
        y.W = 0.0; y.m = 1u;
        float3 fg, fe;
        const float p = gi_target(o, s.n, y, fg, fe);
        if (picker_add(pk, p / pdf_a, rnd(seed))) { rc = y; pc_c = p; }
    }
    if (pc_c > 0.0) rc.W = (pk.wsum / nr) / pc_c;
    rc.m = 1u;
    GiRes r = rc;
    // ---- temporal reuse of the block (its receiver moved by at most a pixel: the target is re-evaluated at this receiver)
    if (gi_cfg_temporal() && temporal.w > 0.5) {
        int2 q;
        if (reproject(px, q)) {
            const int2 pblk = q >> 1;
            const int2 ppx = pblk * 2 + int2(phase_of((uint)screen.w - 1u));
            Texture2D<uint> zn_prev = ResourceDescriptorHeap[u1.w];
            if ((uint)pblk.x < bw && all(ppx >= int2(window.xy)) && all(ppx < int2(window.zw))) {
                const float4 zp = unpack_zn(zn_prev.Load(int3(ppx, 0)));
                if (zp.w > 0.5 && surfaces_similar(s.p.z, s.n, zp.x, oct_decode(zp.yz), 0.1, 0.85)) {
                    RWStructuredBuffer<uint4> prev = ResourceDescriptorHeap[rs_gi_prev];
                    const GiRes rp = gi_load(prev, (uint)pblk.y * bw + (uint)pblk.x);
                    const float Mp = (float)min(rp.m, gi_cfg_mcap());
                    if (Mp > 0.0) {
                        float3 fg, fe;
                        const float pc_p = rp.W > 0.0 ? gi_target(o, s.n, rp, fg, fe) : 0.0;
                        const float Mc = 1.0;
                        const float wc = pc_c > 0.0 ? Mc / (Mc + Mp) * pc_c * rc.W : 0.0;
                        const float wp = pc_p > 0.0 ? Mp / (Mc + Mp) * pc_p * rp.W : 0.0;
                        const float wsum = wc + wp;
                        if (wsum > 0.0 && rnd(seed) * wsum < wp) { r = rp; r.W = wsum / pc_p; }
                        else if (wsum > 0.0) { r = rc; r.W = wsum / pc_c; }
                        else r.W = 0.0;
                        r.m = (uint)min(Mc + Mp, (float)gi_cfg_mcap());
                    }
                }
            }
        }
    }
    if (shade_here) {
        float3 fg = 0.0, fe = 0.0;
        if (r.W > 0.0) gi_target(o, s.n, r, fg, fe);
        RWTexture2D<float4> out_gi = ResourceDescriptorHeap[u0.y];
        RWTexture2D<float4> out_ge = ResourceDescriptorHeap[u5.y];
        out_gi[px] = float4(fg * r.W, 1.0);
        out_ge[px] = float4((gi_ref.w > 11.5 && gi_ref.w < 13.5) ? 0.0 : fe * r.W, 1.0);
    }
    gi_store(dst, bidx, r);
}

// ---------------------------------------------------------------- GI: spatial reuse + shading (one thread per block)
[RootSignature(RS)]
[numthreads(8, 8, 1)]
void CSRestirGiSpatial(uint3 id : SV_DispatchThreadID) {
    const int2 blk = int2(id.xy) + int2(window.xy) / 2;
    const uint bw = gi_cfg_bw();
    if (blk.x * 2 >= (int)window.z || blk.y * 2 >= (int)window.w || (uint)blk.x >= bw) return;
    const uint bidx = (uint)blk.y * bw + (uint)blk.x;
    RWStructuredBuffer<uint4> src = ResourceDescriptorHeap[rs_gi_tmp];
    RWStructuredBuffer<uint4> dst = ResourceDescriptorHeap[rs_gi_cur];
    int2 px; Surface s;
    if (!gi_receiver(blk, px, s)) { gi_store(dst, bidx, gi_empty()); return; }
    const float3 o = ray_origin_of(s);
    uint seed = hash(px.x * 3266489917u + px.y * 668265263u + (uint)screen.w * 374761393u + 0x27D4EB2Fu);
    const GiRes rc = gi_load(src, bidx);
    float3 fg, fe;
    const float pc_c = rc.W > 0.0 ? gi_target(o, s.n, rc, fg, fe) : 0.0;
    const float Mc = (float)max(rc.m, 1u);
    const uint k = gi_cfg_spatial();
    const float radius = max(asfloat(rs_radius) * 0.5, 1.5);
    const float rot = rnd(seed) * 2.0 * PI;
    int2 nb[8];
    uint kk = 0;
    for (uint i = 0; i < k && i < 8u; ++i) {
        const float a = rot + i * 2.39996323, rr = radius * sqrt((i + rnd(seed)) / k);
        const int2 qb = blk + int2(round(float2(cos(a), sin(a)) * max(rr, 1.0)));
        if (all(qb == blk) || qb.x < 0 || qb.y < 0 || (uint)qb.x >= bw) continue;
        int2 qpx; Surface sq;
        if (!gi_receiver(qb, qpx, sq)) continue;
        if (!surfaces_similar(s.p.z, s.n, sq.p.z, sq.n, 0.1, 0.85)) continue;
        nb[kk++] = qb;
    }
    float m_tot = Mc;
    for (uint j = 0; j < kk; ++j) m_tot += (float)max(gi_load(src, (uint)nb[j].y * bw + (uint)nb[j].x).m, 1u);
    float m_c = kk == 0u ? 1.0 : 0.0;
    Picker pk = picker_init();
    GiRes sel = rc;
    float sel_p = pc_c;
    for (uint j2 = 0; j2 < kk; ++j2) {
        int2 qpx; Surface sq;
        gi_receiver(nb[j2], qpx, sq);
        const float3 oq = ray_origin_of(sq);
        const GiRes rq = gi_load(src, (uint)nb[j2].y * bw + (uint)nb[j2].x);
        const float Mq = (float)max(rq.m, 1u), mcs = Mc / (float)kk;
        const float share = (mcs + Mq) / m_tot;
        // The canonical samples of every block were found by its own rays, so each block's reservoir is distributed like target x
        // visibility from its receiver: the pairwise weights use the visibility of the other receiver (one ray each way), which keeps
        // the reuse unbiased (without it a sample hidden from the neighbour lowered the canonical weight: measured 3-7% dark).
        float pq_c = pc_c > 0.0 ? gi_target(oq, sq.n, rc, fg, fe) : 0.0;
        if (pq_c > 0.0) pq_c *= gi_visible(oq, rc.xs);
        if (pc_c > 0.0) m_c += share * (mcs * pc_c) / (mcs * pc_c + Mq * pq_c);
        if (rq.W <= 0.0) continue;
        float pc_q = gi_target(o, s.n, rq, fg, fe);
        if (pc_q > 0.0) pc_q *= gi_visible(o, rq.xs);
        if (pc_q <= 0.0) continue;
        const float pq_q = gi_target(oq, sq.n, rq, fg, fe);
        const float m_q = share * (Mq * pq_q) / (Mq * pq_q + mcs * pc_q);
        if (picker_add(pk, m_q * pc_q * rq.W, rnd(seed))) { sel = rq; sel_p = pc_q; }
    }
    if (pc_c > 0.0 && picker_add(pk, m_c * pc_c * rc.W, rnd(seed))) { sel = rc; sel_p = pc_c; }
    GiRes r = sel;
    r.m = (uint)min(m_tot, (float)gi_cfg_mcap());
    r.W = (pk.wsum > 0.0 && sel_p > 0.0) ? pk.wsum / sel_p : 0.0;
    fg = 0.0; fe = 0.0;
    if (r.W > 0.0) gi_target(o, s.n, r, fg, fe);       // a reused sample was selected only when visible from here
    RWTexture2D<float4> out_gi = ResourceDescriptorHeap[u0.y];
    RWTexture2D<float4> out_ge = ResourceDescriptorHeap[u5.y];
    out_gi[px] = float4(fg * r.W, 1.0);
    out_ge[px] = float4((gi_ref.w > 11.5 && gi_ref.w < 13.5) ? 0.0 : fe * r.W, 1.0);
    gi_store(dst, bidx, r);
}
