#pragma once
// HLSL of the sky and atmosphere option (`sky_quality`, docs/NEXTGEN_OPTIONS_sky.md). Compiled on its own by scene_sky.h;
// nothing here is part of the arcade scene shader (scene_shaders.h), so with the option off no shader text of the renderer
// changes.
//
//   PSSkyBackground  full-screen, drawn right after the clear: replaces the flat clear colour of outdoor levels with the
//                    analytic single-scattering sky of the level (only where no geometry is drawn later)
//   PSSkyAerial      full-screen, drawn after the opaque scene and before the first translucent draw: backdrop smoothing
//                    (edge-aware, de-banded), aerial perspective / height haze, sun glare and, on ultra, a ray-marched
//                    cloud layer over the void of open-air levels. Blends as  C' = C * a_dst + src  (ONE, INV_SRC_ALPHA),
//                    so every MSAA sample keeps its own coverage. Two draws, one entry point per kind of pixel:
//                    PSSkyAerialEmpty (no geometry) and PSSkyAerialSurface (see "The aerial pass is two draws" below).
//
// The atmosphere functions (sky_colour, sky_aerial) are the clean interface other passes may reuse: include this text
// (kSkyAtmosphereHlsl) in a shader with a SkyCB bound and call sky_aerial(view_pos) to get (inscatter rgb, transmittance).

inline const char* const kSkyAtmosphereHlsl = R"HLSL(
cbuffer SkyCB : register(b0) {
    float4 v2w[3];        // view -> world rows: world = (dot(v2w[k].xyz, vp) + v2w[k].w)
    float4 viewp;         // xscale, yscale, xcenter, ycenter (game pixels, y up)
    float4 screen;        // game width, 384, near z, 1 / scene reference depth
    float4 rtsize;        // target width, height, 1 / width, 1 / height
    float4 frame;         // jitter x, y (target pixels), game time, quality (1 enhanced, 2 ultra)
    float4 sun;           // world direction towards the sun (xyz), disc strength (0 = no disc)
    float4 sun_col;       // sun radiance (rgb), Mie glare strength
    float4 haze;          // extinction per world unit at the reference height, 1 / scale height, reference height (floor y), max opacity
    float4 haze_tint;     // per-channel extinction ratio (rgb), aerial start distance (world units)
    float4 backdrop;      // backdrop distance start, end (world units), filter radius (target pixels), dither amplitude (levels)
    float4 cloud;         // enabled, slab top y, slab bottom y, coverage
    float4 cloud_col;     // lit cloud colour (rgb), density
    float4 window;        // 3D window in target pixels: x0, y0, x1, y1
    float4 flags;         // outdoor (1), empty pixels: 0.5 = above the horizon only, 1 = everywhere, strength of the backdrop filter, cloud drift speed
    float4 fogm;          // authored mood colour of the fog (rgb), its share where the level's own far art is measured
    float4 fogp;          // ground-fog share of the haze, 1 / ground scale height, bank noise amount, volumetric fog far plane (0 = none)
    float4 hcl;           // high clouds: enabled, base y, top y, coverage
    float4 hcl2;          // density per world unit, drift speed, shadow strength on far art, 1 / feature size
    float4 body;          // 0 sun / 1 moon, disc cos (inner), disc cos (outer), halo strength
    float4 body2;         // body colour (rgb), moon phase
    float4 dbg;           // test hook: elevation offset of the sky rays (panorama view); 1 = the sky pixels read the half-resolution clouds; -, -
    float4 edge;          // horizon blend: fade strength of far surfaces next to empty pixels, fill of empty pixels, fade reach (target pixels), deepening below the horizon
    float4 land;          // distant land beyond the map: ground tint (rgb, relative to the horizon colour), plane height below the floor (reference depths)
    float4 ridge;         // horizon ridges: silhouette tint (rgb, relative to the horizon colour), height of the tallest layer (radians of elevation)
    float4 landp;         // land kind (0 off, 1 dunes, 2 sea, 3 cloud sea, 4 hills, 5 ash plain, 6 peaks), pattern scale (per reference depth), visibility (reference depths), snow on the peaks
    float4 edge2;         // x: surround mode (levels whose own table fog is the art: forest, town and battlefield scenes): far surfaces at the map edge fade into the colour the empty pixels beyond them show, not into a synthetic horizon; y: strength of the cloud sheet under the sky decks (0 = off), z / w: its top / bottom depth below the floor (world units)
    float4 focusw;        // world x, z of the players' centroid, 1 when known, -
    float4 storm;         // light through broken cloud (rgb), overcast strength
    float4 strike;        // world azimuth (xz), pulse, seed shared by return strokes
};
// A camera-independent scene scale for the sky decks: the measured floor-to-cloud-sea depth is about 4.4 player view depths on every
// deck (K3 119.6 / 27, K4 138.9 / 32), so D / 4.4 is the reference depth a gameplay camera has, whatever the camera actually frames
// (a raised or pulled-back camera inflates 1 / screen.w, the view depth of the players)
float sky_deck_ref() { return land.w / (4.4 * screen.w); }
// sky radiance by elevation, measured from the level's own far art (CSSkyMeasure): entry k at mu = sign(x) x^2,
// x = k / 7.5 - 1 (mu = sin elevation); entry 16 = (open-sky fraction, far fraction, frames measured, -)
StructuredBuffer<float4> skylut : register(t2);

// direction of target pixel p (pixel centre) in view space, z = 1
float3 sky_view_dir(float2 p) {
    const float2 g = float2((p.x - frame.x) * screen.x * rtsize.z, 384.0 - (p.y - frame.y) * 384.0 * rtsize.w);
    return float3((g.x - viewp.z) / viewp.x, (g.y - viewp.w) / viewp.y, 1.0);
}
float3 sky_to_world_dir(float3 v) { return normalize(float3(dot(v2w[0].xyz, v), dot(v2w[1].xyz, v), dot(v2w[2].xyz, v))); }
float3 sky_camera() { return float3(v2w[0].w, v2w[1].w, v2w[2].w); }

// sky radiance of a world direction: the elevation table (analytic single scattering tinted to the level, built on the
// host) plus the Mie forward lobe around the sun and the disc
float3 sky_lut(float mu) {
    if (skylut[16].z < 0.5) {            // nothing measured (no far art in this level): the authored mood colour, deeper towards the zenith
        const float t = sqrt(saturate(mu));
        return lerp(fogm.rgb * 1.25, fogm.rgb * float3(0.55, 0.72, 1.05), t) * (mu < 0.0 ? 0.9 : 1.0);
    }
    const float x = sign(mu) * sqrt(abs(mu));             // inverse of mu = sign(x) x^2
    const float f = clamp((x + 1.0) * 7.5, 0.0, 15.0);
    const int i = min((int)f, 14);
    return lerp(skylut[i].rgb, skylut[i + 1].rgb, f - i);
}
float sky_hash3(float3 p) { p = frac(p * 0.1031); p += dot(p, p.zyx + 31.32); return frac((p.x + p.y) * p.z); }
// Four sky_hash3 at once (lane k hashes (x[k], y[k], z[k])) with the same arithmetic per lane, so the values are the same. The
// noise functions call it instead of inlining eight / four scalar hashes: the scalar copies were a third of PSSkyAerial and FXC's
// compile time grows much faster than the shader's size.
float4 sky_hash3x4(float4 x, float4 y, float4 z) {
    x = frac(x * 0.1031); y = frac(y * 0.1031); z = frac(z * 0.1031);
    const float4 d = float4(dot(float3(x.x, y.x, z.x), float3(z.x, y.x, x.x) + 31.32), dot(float3(x.y, y.y, z.y), float3(z.y, y.y, x.y) + 31.32),
                            dot(float3(x.z, y.z, z.z), float3(z.z, y.z, x.z) + 31.32), dot(float3(x.w, y.w, z.w), float3(z.w, y.w, x.w) + 31.32));
    x += d; y += d; z += d;
    return frac((x + y) * z);
}
float sky_vnoise(float3 p) {
    const float3 i = floor(p), f = p - i, u = f * f * (3.0 - 2.0 * f);
    // corners (0,0,0) (1,0,0) (0,1,0) (1,1,0) in h0, the same at z + 1 in h1
    const float4 cx = i.x + float4(0, 1, 0, 1), cy = i.y + float4(0, 0, 1, 1);
    const float4 h0 = sky_hash3x4(cx, cy, i.z), h1 = sky_hash3x4(cx, cy, i.z + 1.0);
    return lerp(lerp(lerp(h0.x, h0.y, u.x), lerp(h0.z, h0.w, u.x), u.y),
                lerp(lerp(h1.x, h1.y, u.x), lerp(h1.z, h1.w, u.x), u.y), u.z);
}
float sky_mie_phase(float c, float g) {                   // Cornette-Shanks, normalised so that the peak is finite
    const float g2 = g * g;
    return 1.5 * (1.0 - g2) / (2.0 + g2) * (1.0 + c * c) / pow(abs(1.0 + g2 - 2.0 * g * c), 1.5) * 0.0796;
}
// ray of a sky pixel. Test hook (GDL_SCENE_SKY_PANORAMA = v, dbg.x): the view is turned so that the sun / moon sits at the centre of
// the picture, then lifted by v - 1 (panorama captures of the authored sky; the gameplay camera looks down)
float3 sky_ray(float2 p) {
    float3 d = sky_to_world_dir(sky_view_dir(p));
#ifndef SKY_PANORAMA
    return d;   // dbg.x is 0 unless GDL_SCENE_SKY_PANORAMA is set, which also defines SKY_PANORAMA (scene_sky.h)
#else
    if (dbg.x == 0.0) return d;
    const float3 dc = normalize(float3(v2w[0].z, v2w[1].z, v2w[2].z));
    float sn, cn;
    sincos(atan2(sun.x, sun.z) - atan2(dc.x, dc.z), sn, cn);                    // yaw: the centre ray's heading becomes the sun's
    d = float3(cn * d.x + sn * d.z, d.y, cn * d.z - sn * d.x);
    const float3 fw = normalize(float3(sun.x, 0.0, sun.z));
    const float delta = asin(sun.y) - asin(dc.y) + (dbg.x - 1.0);               // pitch: the centre ray's elevation becomes the sun's
    float ds, dcn;
    sincos(delta, ds, dcn);
    const float h = dot(d, fw);
    const float3 side = float3(d.x - fw.x * h, 0.0, d.z - fw.z * h);
    return normalize(side + fw * (h * dcn - d.y * ds) + float3(0.0, h * ds + d.y * dcn, 0.0));
#endif
}
// The authored sun or moon of the realm (body.x: 0 sun, 1 moon) in the direction of the game light: soft disc with a limb, a
// corona (sun) or a wide cold halo (moon); the moon carries faint maria and a phase.
float3 sky_body(float3 d, float cs) {
    const float disc = smoothstep(body.z, body.y, cs);
    float3 col;
    if (body.x > 0.5) {
        const float3 cu = cross(sun.xyz, float3(0, 1, 0));
        const float3 u = dot(cu, cu) > 1e-10 ? normalize(cu) : float3(1, 0, 0), v = cross(sun.xyz, u);   // a moon straight overhead: no NaN
        const float rad = max(sqrt(1.0 - body.y * body.y), 1e-4);
        const float2 p = float2(dot(d, u), dot(d, v)) / rad;
        const float maria = sky_vnoise(float3(p * 2.3, 1.7)) * 0.6 + sky_vnoise(float3(p * 5.1, 4.2)) * 0.4;
        const float lit = smoothstep(-1.05, -1.05 + 2.3 * body2.w, p.x) ;
        col = body2.rgb * (0.78 + 0.22 * smoothstep(0.35, 0.7, maria)) * (0.22 + 0.78 * lit) * disc;
        col += body2.rgb * body.w * pow(saturate(cs), 160.0) * 0.30;                  // cold halo
    } else {
        col = body2.rgb * (disc + pow(saturate(cs), 900.0) * 0.35 * body.w);
    }
    return col;
}
float3 sky_colour(float3 d, bool with_disc) {
    float3 c = sky_lut(d.y);
#ifdef SKY_PANORAMA
    const float open = 1.0;
#else
    const float open = saturate(skylut[16].x * 2.0);          // glare only where the level shows far art
#endif
    if (open > 0.0 && (sun.w > 0.0 || sun_col.w > 0.0)) {
        const float cs = dot(d, sun.xyz);
        const float above = saturate(d.y * 8.0 + 0.6);
        const float3 tint = lerp(sun_col.rgb, sky_lut(0.05) * 2.0, 0.35);
        // Forward scattering of the aerosol (Mie, g 0.76) around the body: the lobe is evaluated at no less than the body's own angular
        // radius (it is flat across the disc instead of rising to the phase function's singular peak) and its amplitude follows the
        // light scattered by a thin atmosphere (a few percent of the sky), the same in every realm (the realm scales it through sun_col.w).
        // It is added in screen-blend form, sky + glare * (1 - sky): it can brighten a dark sky and never pushes a bright one past white.
        const float csl = min(cs, body.z);
        const float3 glare = tint * sun_col.w * open * (sky_mie_phase(csl, 0.76) * 0.055 + sky_mie_phase(csl, 0.35) * 0.02) * above;
        c += glare * (1.0 - saturate(c));
        if (with_disc && sun.w > 0.0) c += sky_body(d, cs) * sun.w * open * above;
    }
    return c;
}

// aerial perspective and height fog of a surface at view position vp: rgb = in-scattered light, a = transmittance (grey average).
// Two exponential layers integrated analytically along the ray, from the end of the playfield (haze_tint.w) on:
//   * a tall aerial-perspective layer (scale height 2.5 reference depths, bluer extinction): distant scenery fades to its horizon
//   * a low ground-fog layer (fogp.y = 1 / scale height, grey, drifting bank noise): valleys, pits and the void under a deck fill
//     up; handed to the volumetric fog (fogp.w = its far plane) so the two never stack
// The in-scatter is the sky radiance of the ray's own direction lifted towards the lit band of the backdrop, mixed with the
// authored mood colour of the realm (all of it where nothing is measured), plus forward scattering of the sun or moon.
float sky_layer_od(float h0, float dy, float len, float k) {
    const float dh = dy * len * k;
    const float rel = abs(dh) > 1e-3 ? (1.0 - exp(-dh)) / dh : 1.0 - 0.5 * dh;
    // below the floor the density grows at most 4.5 times (1.5 scale heights): the void under a sky deck is hazier, not opaque
    return exp(-max(h0 * k, -1.5)) * len * max(rel, 0.0);
}
float4 sky_aerial_dw(float3 vp, float3 dw, float dist, out float3 transmittance) {
    const float len = max(dist - haze_tint.w, 0.0);                       // no haze inside the playfield
    if (len <= 0.0 || haze.x <= 0.0 || haze.w <= 0.0) { transmittance = 1.0; return float4(0, 0, 0, 1); }
    const float3 cam = sky_camera();
    const float3 d = dw / max(dist, 1e-4);
    const float h0 = (cam.y + d.y * min(dist, haze_tint.w)) - haze.z;      // height where the haze starts, above the floor
    // screen.w = 1 / ref
    const float fw0 = len / (len + 2.0 / screen.w);
    const float far_weight = fw0 * fw0;                                    // squared: the edge of the arena stays clear, the far backdrop takes the haze
    const float odA = (1.0 - fogp.x) * sky_layer_od(h0, d.y, len, 0.4 * screen.w);
    float odG = fogp.x * sky_layer_od(h0, d.y, len, haze.y);
    if (fogp.z > 0.0) {                                                    // banks: world-space noise at the middle of the fogged path, drifting slowly
        const float3 pm = cam + d * (haze_tint.w + 0.5 * len);
        const float n = sky_vnoise(float3(pm.x, pm.y * 1.7, pm.z) * (1.3 * screen.w) + float3(frame.z * 0.035, 0.0, frame.z * 0.02));
        odG *= lerp(1.0 - fogp.z, 1.0 + fogp.z, n);
    }
    if (fogp.w > 0.0) odG *= smoothstep(0.35 * fogp.w, 0.95 * fogp.w, vp.z);   // the froxel volume owns the near field
    const float3 od = haze.x * far_weight * (odA * haze_tint.rgb + odG);
    transmittance = exp(-od);
    const float3 opacity = min(1.0 - transmittance, haze.www);
    transmittance = 1.0 - opacity;
    // in-scatter: the art colour of the ray's own elevation lifted towards the brightest band of the level's backdrop (the lit
    // horizon: scattered light is brighter than the surfaces it veils, so distance never reads as a grey or dark veil)
    const float3 band = skylut[17].rgb;
    const float meas = skylut[16].z > 0.5 ? saturate(skylut[16].x * 2.5) : 0.0;   // how much far art the table was measured from
    const float3 sky_c = sky_colour(d, false);
    const float3 art = max(lerp(sky_c, band, 0.55) * 1.08, sky_c);
    float3 base = lerp(art, fogm.rgb, lerp(1.0, fogm.w, meas));
    base += sun_col.rgb * sun_col.w * sky_mie_phase(min(dot(d, sun.xyz), body.z), 0.7) * 0.18;      // forward scattering of the sun / moon in the fog
    return float4(base * opacity, dot(transmittance, 1.0 / 3.0));
}
float4 sky_aerial(float3 vp, out float3 transmittance) {
    const float3 dw = float3(dot(v2w[0].xyz, vp), dot(v2w[1].xyz, vp), dot(v2w[2].xyz, vp));
    return sky_aerial_dw(vp, dw, length(dw), transmittance);
}
// The colour the world ends in: what the far surfaces fade into at the edge of a map and what the empty pixels beyond it show. The
// in-scatter colour of sky_aerial (art colour of the ray's elevation lifted to the lit band, mixed with the authored mood), a
// touch deeper below the horizon, blending into the real sky colour above it.
float3 sky_horizon(float3 d) {
    const float3 band = skylut[17].rgb;
    const float meas = skylut[16].z > 0.5 ? saturate(skylut[16].x * 2.5) : 0.0;
    const float3 sky_c = sky_colour(float3(d.x, max(d.y, 0.0), d.z), false);
    const float3 art = max(lerp(sky_c, band, 0.30), sky_c * 0.85);
    float3 h = lerp(art, fogm.rgb, lerp(1.0, fogm.w, meas));
    h = lerp(h, h * float3(0.85, 0.95, 1.15) * edge.w, smoothstep(0.0, 0.8, -d.y));   // deeper and cooler towards the nadir
    return lerp(h, sky_colour(d, false), smoothstep(0.02, 0.30, d.y));
}
float sky_fbm2(float2 p, int oct) {
    float s = 0.0, a = 0.5, n = 0.0;
    // [loop], not [unroll]: sky_void calls this a dozen times and the unrolled copies made PSSkyAerial take minutes to compile
    [loop] for (int i = 0; i < min(oct, 5); ++i) { s += a * sky_vnoise(float3(p, 3.7 * i)); n += a; p = float2(p.x * 1.62 + p.y * 1.18, p.y * 1.62 - p.x * 1.18); a *= 0.5; }
    return s / n;
}
// ---- The world below the sky decks (land kind 3, docs/NEXTGEN_OPTIONS_horizon.md "world below"). One function paints both the empty
// pixels and (PSSkyAerial, dbg.w) the stretched cloud-sea cards under the decks, so the two meet exactly: a ray-marched cumulus sea
// at the measured void height (domed billows, sun-lit tops, cool self-shadowed flanks, silver rims against the sun, slow drift)
// whose breaks open onto a whole country far below (seas with sun glints, coasts, patchwork fields, forests, rivers, snowy
// ranges, the clouds' own shadows), under deep aerial perspective, fading into the horizon. All light is relative to the
// horizon colour of the realm, so a moonlit purple night stays a night.
float sky_vn2(float2 p) {
    const float2 i = floor(p), f = p - i, u = f * f * (3.0 - 2.0 * f);
    const float4 h = sky_hash3x4(i.x + float4(0, 1, 0, 1), i.y + float4(0, 0, 1, 1), 0.0);   // corners (0,0) (1,0) (0,1) (1,1)
    return lerp(lerp(h.x, h.y, u.x), lerp(h.z, h.w, u.x), u.y);
}
float wb_fbm(float2 p, int oct) {
    float s = 0.0, a = 0.5, n = 0.0;
    [loop] for (int i = 0; i < oct; ++i) { s += a * sky_vn2(p); n += a; p = float2(p.x * 1.73 + p.y * 1.02, p.y * 1.73 - p.x * 1.02) + 7.31; a *= 0.5; }
    return s / n;
}
// The two mask planes end here. The following 128 x 128 entries hold
// neighbouring pairs of cloud seeds. Animation moves the sample, not the seeds.
uint wb_cell_base() {
    const uint w = (uint)rtsize.x, h = (uint)rtsize.y;
    return 19u + ((w + 63u) >> 6) * ((h + 63u) >> 6) + 2u * ((w + 127u) >> 7) * h;
}
float2 wb_seed(float2 c) {
    return float2(sky_hash3(float3(c, 1.3)), sky_hash3(float3(c, 5.7)));
}
// billow cells: 1 - distance to the nearest of one jittered point per cell (inverted Worley): round domes with creases between
float wb_cell(float2 p) {
    const float2 i = floor(p), f = p - i;
    float d = 8.0;
    // Six table loads replace eighteen hashes per march sample. Outside
    // this region (including distant free cameras), keep the analytic field.
    [branch] if (all(abs(i) <= 63.0) && i.y < 63.0) {
        const uint base = wb_cell_base() + (uint)(i.y + 64.0) * 128u + (uint)(i.x + 64.0);
        [unroll] for (int y = -1; y <= 1; ++y) {
            const uint row = base + y * 128;
            const float4 pair = skylut[row - 1u];
            const float2 a = float2(-1, y) + pair.xy * 0.8 + 0.1 - f;
            const float2 b = float2(0, y) + pair.zw * 0.8 + 0.1 - f;
            const float2 c = float2(1, y) + skylut[row].zw * 0.8 + 0.1 - f;
            d = min(d, min(dot(a, a), min(dot(b, b), dot(c, c))));
        }
        return 1.0 - sqrt(d);
    }
    [unroll] for (int oy = -1; oy <= 1; ++oy)
        [unroll] for (int ox = -1; ox <= 1; ++ox) {
            const float2 o = float2(ox, oy);
            const float2 c = i + o;
            const float2 r = o + wb_seed(c) * 0.8 + 0.1 - f;
            d = min(d, dot(r, r));
        }
    return 1.0 - sqrt(d);
}
// cloud height fraction at pattern position q (<= 0: a break in the clouds). Domain-warped fbm masses (a very low frequency
// field opens wide clear lanes and closes dense banks), scalloped and domed by two scales of billow cells (cumulus tops).
float wb_cloud(float2 q, int oct) {
    q += float2(frame.z, frame.z * 0.37) * 0.010;
    const float2 w = float2(sky_vn2(q * 0.29 + 1.7), sky_vn2(q * 0.29 + 8.3)) - 0.5;
    const float n = wb_fbm(q + w * 1.7, min(oct, 3));
    const float th = lerp(0.62, 0.44, smoothstep(0.20, 0.80, sky_vn2(q * 0.07 + 3.3)));
    const float2 qc = q + w * 0.9;
    float b = wb_cell(qc * 1.6);
    if (oct > 2) b = b * 0.62 + wb_cell(qc * 3.9 + 7.7) * 0.38;
    return (n - th) / 0.20 * 0.75 + (b - 0.45) * 1.6;
}
static float wb_jit = 0.5;   // per-pixel sample offset of the cloud-sea march (set by PSSkyAerial)
float wb_top(float h) { const float x = saturate(h); return x * (2.0 - x); }   // rounded domes, finite flank slope
float3 sky_world_below(float3 d, float3 cam, float3 hz, float3 h0, float pa) {
    const float ref = 1.0 / screen.w;
    const float Hc = 0.55 * ref;                              // billow height
    const float yt = haze.z - land.w * ref + 0.25 * Hc;       // tops just above the measured void surface
    const float yb = yt - Hc;
    const float sc = landp.y * screen.w;                      // cloud pattern cells per world unit
    const float3 L = normalize(float3(sun.x, max(sun.y, 0.15), sun.z));
    const float3 band = max(skylut[16].z > 0.5 ? skylut[17].rgb : h0, h0);
    const float3 sunh = sun_col.rgb / max(max(sun_col.r, max(sun_col.g, sun_col.b)), 1e-3);
    // the level's own cloud colour: the measured far art below the horizon (the painted cloud-sea cards) at this elevation
    const float3 art = lerp(h0, sky_lut(clamp(d.y, -0.9, -0.03)), skylut[16].z > 0.5 ? 0.75 : 0.0);
    const float tb = (yb - cam.y) / d.y;
    const float foot = tb * pa * sc / max(-d.y, 0.04);       // cloud pattern cells per pixel
    const int oct = foot < 0.06 ? 4 : (foot < 0.25 ? 3 : 2);
    // ---- the cloud sea FIRST: skip the expensive procedural ground terrain below when clouds are opaque (T < 0.01),
    // and skip the 9-step cloud march completely at the far horizon (foot >= 1.2) where sub-pixel billows average out.
    const float far_blend = smoothstep(0.25, 1.2, foot);
    float T = 1.0, tf = -1.0;
    float3 C = 0.0;
    if (far_blend < 0.999) {
        const float tm = (yb + 0.55 * Hc - cam.y) / d.y;
        const float2 qh = (cam.xz + d.xz * tm) * sc * 0.12 + float2(frame.z * 0.004, 0.0);
        const float3 drift = lerp(float3(1.16, 0.98, 0.84), float3(0.90, 0.95, 1.10), smoothstep(0.30, 0.70, sky_vn2(qh)));   // warm and cool patches
        const float3 lit = max(art * 2.0, band * 1.25) * lerp(1.0, sunh, 0.70) * drift * land.rgb;
        const float3 shd = art * float3(0.50, 0.53, 0.80) * 0.48 * land.rgb;
        const float fwd = saturate(sky_mie_phase(dot(d, L), 0.65) * 4.0);
        const int NS = frame.w > 1.5 ? 9 : 6;
        const float inv_NS = 1.0 / (float)NS;
        const float step_ext = 1.0 - exp(-4.5 * inv_NS);
        const float jit = lerp(0.5, wb_jit, 1.0 - smoothstep(0.50, 0.80, -d.y));
        const float2 sun_step = L.xz * (0.45 * Hc / L.y) * sc;
        const int oct_shd = min(oct, 2);
        [loop] for (int i = 0; i < NS; ++i) {
            const float f = 1.0 - (i + jit) * inv_NS;                 // sample level: 1 = the highest tops, 0 = the base
            const float t = (yb + Hc * f - cam.y) / d.y;
            if (t <= 0.0) continue;
            const float2 qpos = (cam.xz + d.xz * t) * sc;
            const float top = wb_top(wb_cloud(qpos, oct));
            // a puff, not a column: thin clouds sit high (their base rises as their top falls), so flanks round off instead of streaking
            const float a = smoothstep(f - 0.14 - 0.6 * inv_NS, f + 0.14, top) * smoothstep(-0.05, 0.20, f - 0.55 * (1.0 - top)) * step_ext;
            if (a < 0.004) continue;
            const float tops = wb_top(wb_cloud(qpos + sun_step, oct_shd));
            const float slope = saturate(0.55 + (top - tops) * 2.2);
            const float occ = saturate((tops - (top + 0.30)) / 0.30);
            const float light = slope * (1.0 - 0.55 * occ);
            float3 c = lerp(shd, lit, saturate(0.80 * light + 0.20 * f)) * lerp(0.55, 1.0, saturate(f * 1.3));
            c += lit * fwd * (1.0 - smoothstep(0.0, 0.25, top)) * 0.55 * (1.0 - occ);          // silver lining on thin edges
            c = min(c, max(band * 1.6, art * 2.0));
            C += T * a * c;
            T *= 1.0 - a;
            if (tf < 0.0) tf = t;
            if (T < 0.02) break;
        }
    }
    // ---- the country far below, seen through the breaks (computed only when visible through the cloud layer or far blend)
    float3 ground = 0.0;
    if (T > 0.015 || far_blend > 0.001) {
        const float G = 6.0 * ref;
        const float tg = (yb - G - cam.y) / d.y;
        const float3 pg = cam + d * tg;
        const float gs = 0.20 * screen.w;                         // ground pattern cells per world unit (one = 5 reference depths)
        const float2 g = pg.xz * gs;
        const float gf = tg * pa * gs / max(-d.y, 0.04);          // ground cells per pixel
        const int go = gf < 0.02 ? 5 : (gf < 0.08 ? 4 : 3);
        const float det = 1.0 - smoothstep(0.08, 0.30, gf);       // fields and hedgerows (a third of a cell) fade before they alias
        const float cont = wb_fbm(g * 0.16 + 41.0, go);
        const float sea = 1.0 - smoothstep(0.425, 0.435, cont);
        const float el = saturate((cont - 0.43) / 0.22);
        const float rid0 = 1.0 - abs(2.0 * wb_fbm(g * 0.5 + 13.0, go) - 1.0);
        const float mtn = smoothstep(0.30, 0.85, el) * rid0 * rid0;
        const float2 ls = normalize(L.xz + 1e-5) * 0.05;
        const float rid1 = 1.0 - abs(2.0 * wb_fbm((g + ls) * 0.5 + 13.0, go) - 1.0);
        const float relief = 1.0 + clamp((mtn - smoothstep(0.30, 0.85, el) * rid1 * rid1) * 9.0, -0.45, 0.45);
        const float2 fq = g * 3.0 + (float2(sky_vn2(g * 0.9), sky_vn2(g * 0.9 + 5.0)) - 0.5) * 1.3;
        const float hs = sky_hash3(float3(floor(fq), 7.0));
        float3 field = hs < 0.30 ? float3(0.30, 0.42, 0.15) : (hs < 0.55 ? float3(0.55, 0.52, 0.24) : (hs < 0.78 ? float3(0.44, 0.35, 0.21) : float3(0.22, 0.34, 0.13)));
        const float2 ff = abs(frac(fq) - 0.5);
        field *= 1.0 - 0.38 * smoothstep(0.42, 0.49, max(ff.x, ff.y)) * det;      // hedgerows and lanes
        field = lerp(float3(0.36, 0.40, 0.19), field, det);
        const float forest = smoothstep(0.50, 0.60, wb_fbm(g * 1.3 + 3.0, max(go - 1, 2)));
        float3 alb = lerp(field, float3(0.10, 0.19, 0.08), forest);
        alb = lerp(alb, float3(0.72, 0.66, 0.48), (1.0 - smoothstep(0.0, 0.02, cont - 0.43)) * (1.0 - sea));   // beaches
        alb = lerp(alb, float3(0.36, 0.34, 0.32), smoothstep(0.08, 0.35, mtn));                                // rock
        alb = lerp(alb, float3(0.92, 0.94, 0.98), smoothstep(0.38, 0.55, mtn));                                // snow
        const float rw = 0.007 + gf * 0.012;                                                                    // rivers: never thinner than a pixel
        const float river = (1.0 - smoothstep(rw * 0.6, rw, abs(wb_fbm(g * 0.42 + 77.0, go) - 0.5))) * (1.0 - smoothstep(0.2, 0.6, el)) * (0.007 / rw);
        const float csh = smoothstep(-0.15, 0.35, wb_cloud((pg.xz + L.xz * ((yb + 0.5 * Hc - pg.y) / L.y)) * sc, 2));   // cloud shadows on the ground
        const float3 lg = lerp(h0 * 0.50, max(h0 * 1.15, band) * lerp(1.0, sunh, 0.3), saturate(L.y) * (1.0 - 0.6 * csh));
        ground = alb * lg * 2.3 * relief;
        // water: deep sea, lighter shallows, sky reflection and the sun's glitter
        const float3 rd = reflect(d, float3(0, 1, 0));
        float3 water = lerp(float3(0.04, 0.12, 0.20), float3(0.10, 0.30, 0.32), smoothstep(0.37, 0.43, cont)) * lg * 1.9;
        water = lerp(water, h0 * 0.9, 0.25 + 0.35 * pow(1.0 - saturate(-d.y), 4.0));
        water += max(h0 * 1.2, band) * lerp(1.0, sunh, 0.5) * pow(saturate(dot(rd, L)), 90.0) * 3.0 * (1.0 - csh);
        ground = lerp(ground, water, max(sea, saturate(river)));
        // miles of air between the clouds and the ground: bluish, never black
        const float3 air = lerp(h0, h0 * float3(0.80, 0.90, 1.12), 0.6) * 1.02;
        ground = lerp(ground, air, 0.08 + 0.42 * (1.0 - exp(-tg * screen.w / max(landp.z * 2.0, 1.0))));
    }
    float3 col = C + T * ground;
    col = lerp(col, lerp(ground, art * 1.15 * land.rgb, 0.85), far_blend);  // sub-pixel billows: their average
    // the sea of cloud runs into the horizon
    const float fog = 1.0 - exp(-max((tf > 0.0 ? tf : tb) - haze_tint.w, 0.0) * screen.w / max(landp.z, 0.5));
    return lerp(col, lerp(h0, hz, 0.25), fog);
}
// ---- The cloud sheet under the sky decks (edge2.y, docs/NEXTGEN_OPTIONS_horizon.md "fifth pass"): a soft, sun-lit layer of drifting
// cloud a little below the decks (edge2.z..edge2.w under the walking floor), between them and the cloud sea far below, so the deck
// edges fall away into cloud instead of straight down to a far, flat sea. It is part of the picture of the world below: it lies over
// the empty pixels and the replaced cloud-sea cards only (sky_void_sheet), never over a deck, a hull, a hero, an enemy or a pickup,
// so the playfield stays exactly as readable as before. Two planes (top and base of the layer) of one wind-stretched, domain-warped
// pattern give it parallax and thickness; the light comes from the pattern a step towards the sun (shaded lee, bright windward
// tops), the base is cooler, thin edges get a silver rim against the sun. It thins near the camera (no wall of cloud right under
// the deck edge), fades into the cloud sea with distance and drifts with the wind.
// Returns rgb = in-scattered light, a = transmittance.
// cloud cover at pattern position q; w (domain warp) and lanes (wide clear lanes and denser banks) are low-frequency fields
// evaluated once per pixel and shared by the samples of the sheet, which lie close together in the pattern
float sk_dens(float2 q, float2 w, float lanes, int oct) { return smoothstep(0.47, 0.70, wb_fbm(q + w * 1.1, oct) + 0.34 * (lanes - 0.5)); }
float4 sky_deck_sheet(float3 d, float3 cam) {
    if (edge2.y <= 0.0 || d.y > -0.004) return float4(0, 0, 0, 1);
    const float ref = 1.0 / screen.w;
    const float yt = haze.z - edge2.z, yb = haze.z - edge2.w;
    if (cam.y <= yt) return float4(0, 0, 0, 1);
    const float t0 = (yt - cam.y) / d.y, t1 = (yb - cam.y) / d.y;
    const float3 L = normalize(float3(sun.x, max(sun.y, 0.15), sun.z));
    // pattern cells per world unit: from the players' view depth as in gameplay, capped at 1.25 times the gameplay scale (sky_deck_ref) so
    // raised cameras do not blow the pattern up (gameplay views keep ref below the cap: their pattern is unchanged)
    const float sc = 1.25 / ((focusw.z > 0.5 && land.w > 0.0) ? min(ref, 1.25 * sky_deck_ref()) : ref);
    const float2 wind = float2(1.0, 0.37) * 0.045 * frame.z;     // drift: the slab's direction (sky_cloud_density), in cells
    const float2x2 st = float2x2(0.92, 0.39, -0.26, 0.61);       // stretched along the wind
    const float pa = 384.0 * rtsize.w / max(viewp.y, 1.0);
    const float foot = t0 * pa * sc / max(-d.y, 0.05);           // pattern cells per pixel
    // thin near the camera (no wall of cloud right under the deck edge), fade into the cloud sea far away, thin over sub-pixel detail
    const float fade = smoothstep(0.3 * ref, 1.1 * ref, t0) * (1.0 - smoothstep(6.0 * ref, 11.0 * ref, t0)) * lerp(1.0, 0.6, smoothstep(0.3, 1.0, foot));
    if (fade * edge2.y < 0.005) return float4(0, 0, 0, 1);
    // fixed octave counts: a count chosen by footprint would draw seams where it changes (sub-pixel detail thins via `fade`)
    const float2 qt = mul(st, (cam.xz + d.xz * t0) * sc) + wind;
    const float2 qb = mul(st, (cam.xz + d.xz * t1) * sc) + wind * 1.12;
    const float2 w = float2(sky_vn2(qt * 0.31 + 2.1), sky_vn2(qt * 0.31 + 9.4)) - 0.5;
    const float lanes = sky_vn2(qt * 0.09 + 5.7);
    const float dt = sk_dens(qt, w, lanes, 3);
    const float db = sk_dens(qb, w, lanes, 2);                   // the same clouds at their base: parallax gives them depth
    const float at = saturate(edge2.y * fade * dt * 0.68);
    const float ab = saturate(edge2.y * fade * max(db, dt * 0.5) * 0.45) * (1.0 - at);
    if (at + ab < 0.003) return float4(0, 0, 0, 1);
    const float ds = sk_dens(qt + mul(st, normalize(L.xz + 1e-5)) * 0.30, w, lanes, 1);   // a step towards the sun (the broad masses light it)
    // colours: the bright band of the level's far art (as the cloud sea), lit by the realm's sun; shade is cool and never black
    const float3 band = skylut[17].rgb;
    const float3 art = skylut[16].z > 0.5 ? lerp(band, sky_lut(clamp(d.y, -0.9, -0.03)), 0.5) : band;
    const float3 sunh = sun_col.rgb / max(max(sun_col.r, max(sun_col.g, sun_col.b)), 1e-3);
    const float3 lit = max(art * 2.1, band * 1.5) * lerp(1.0, sunh, 0.65) * land.rgb;
    const float3 shd = lit * float3(0.66, 0.70, 0.86) * 0.72;
    const float light = saturate(0.60 + (dt - ds) * 2.2);
    float3 ct = lerp(shd, lit, light);
    ct += lit * saturate(sky_mie_phase(dot(d, L), 0.65) * 4.0) * (1.0 - smoothstep(0.10, 0.55, dt)) * 0.40;   // silver rim on thin edges
    float3 cb = lerp(shd, lit, 0.30 * light) * 0.92;             // the base: in the layer's own shade
    // aerial perspective: far parts of the sheet take the horizon's colour (as the sea under it)
    const float hz = 1.0 - exp(-max(t0 - haze_tint.w, 0.0) * screen.w / max(landp.z * 0.6, 0.5));
    const float3 cap = max(band * 1.7, art * 2.2);
    ct = min(lerp(ct, band * 1.1, hz), cap);
    cb = min(lerp(cb, band * 1.1, hz), cap);
    return float4(ct * at + cb * ab, 1.0 - at - ab);             // ab already carries the top's transmittance
}
// the world below seen along d (sky_void's colour v) with the deck sheet in front of it
float3 sky_void_sheet(float3 v, float3 d) {
    const float4 sh = sky_deck_sheet(d, sky_camera());
    return v * sh.a + sh.rgb;
}
// What lies beyond the map (docs/NEXTGEN_OPTIONS_horizon.md, third pass): the world does not end in a flat gradient. Below the
// horizon a land plane (dunes, sea, cloud sea, hills, ash plain or a misty valley) continues the ground under aerial perspective;
// on the horizon three layers of ridge silhouettes (far, hazy and low to near, darker and taller) break the line. All colours are
// relative to the horizon colour of the ray, so the land follows each level's mood (a dusk town, a red-lit mountain night).
// cover = how much of the pixel the land or a ridge covers (the high clouds stay behind them).
float3 sky_void(float3 d, out float cover) {
    const float3 hz = sky_horizon(d);
    float3 col = lerp(hz, sky_colour(d, false), smoothstep(0.02, 0.30, d.y));
    cover = 0.0;
    const int kind = (int)(landp.x + 0.5);
    if (kind <= 0) return col;
    const float ref = 1.0 / screen.w;
    const float3 cam = sky_camera();
    const float pa = 384.0 * rtsize.w / max(viewp.y, 1.0);                  // angle of one target pixel (radians)
    const float el = asin(clamp(d.y, -1.0, 1.0));
    // ---- land plane
    const float py = haze.z - land.w * ref;
    // one horizon evaluation shared by both land branches (each sky_horizon inlines two sky_colour; FXC compile time)
    float3 h0 = hz;
    if (d.y < -1e-4 && cam.y > py) h0 = sky_horizon(normalize(float3(d.x, 0.0, d.z) + 1e-6));
    if (kind == 3 && d.y < -1e-4 && cam.y > py) {
        col = lerp(hz, sky_world_below(d, cam, hz, h0, pa), smoothstep(0.0, 6.0 * pa, -el));
        cover = smoothstep(0.0, 6.0 * pa, -el);
    } else if (d.y < -1e-4 && cam.y > py) {
        const float t = (py - cam.y) / d.y;
        const float2 p = (cam.xz + d.xz * t) * (landp.y * screen.w);
        const float foot = t * pa * landp.y * screen.w / max(-d.y, 0.05);    // pattern cells per pixel: detail fades before it aliases
        const int oct = foot < 0.05 ? 5 : (foot < 0.2 ? 4 : (foot < 0.6 ? 3 : 2));
        const float detail = 1.0 - smoothstep(0.4, 2.5, foot);
        float n = sky_fbm2(p, oct);
        // h0 (above): the land is lit like the horizon, not the darkened nadir
        const float3 hf = lerp(h0, hz, 0.35);                                     // a little of the nadir depth stays in the near land
        float3 g = h0 * land.rgb;
        if (kind == 1) {        // dunes: long crests across the wind, lit side and shaded lee
            const float cr = sin(p.x * 2.1 + p.y * 0.7 + n * 5.0);
            g *= 0.86 + 0.24 * lerp(0.5, cr * 0.5 + 0.5, detail) + 0.12 * (n - 0.5);
        } else if (kind == 2) { // sea: wind-stretched swell, brighter crests towards the horizon
            const float sw = sky_fbm2(float2(p.x * 3.0, p.y * 0.8), oct);
            g *= 0.78 + 0.35 * lerp(0.5, sw, detail) + 0.25 * smoothstep(0.62, 0.8, sw) * detail;
        } else if (kind == 3) { // cloud sea: soft billows with shadowed valleys
            const float b = smoothstep(0.30, 0.75, n);
            g *= lerp(0.72, 1.12, lerp(0.6, b, detail));
        } else if (kind == 4) { // hills: fields and woods
            const float w = smoothstep(0.48, 0.58, sky_fbm2(p * 0.5 + 9.1, max(oct - 1, 2)));
            g *= lerp(float3(1.08, 1.02, 0.82), float3(0.62, 0.70, 0.60), w * detail) * (0.80 + 0.4 * lerp(0.5, n, detail));
        } else if (kind == 5) { // ash plain: dark scorched ground, smouldering patches
            g *= 0.72 + 0.4 * lerp(0.5, n, detail);
            g += hz * float3(0.35, 0.10, 0.02) * smoothstep(0.66, 0.78, n) * detail;
        } else {                // misty valley floor far below: rock and snow fields under the mist
            g *= lerp(0.84, 1.08, lerp(0.5, smoothstep(0.30, 0.75, sky_fbm2(p * 0.45, max(oct - 1, 2))), detail));
        }
        // aerial perspective from the end of the playfield on (haze_tint.w, as sky_aerial), and a mild hue drift of the ground
        g *= lerp(float3(1.07, 1.0, 0.88), float3(0.92, 1.0, 1.08), lerp(0.5, sky_fbm2(p * 0.23 + 17.0, 3), detail));
        const float fog = 1.0 - exp(-max(t - haze_tint.w, 0.0) * screen.w / max(landp.z, 0.5));
        col = lerp(g * lerp(1.0, hf / max(h0, 1e-3), 0.5 * (1.0 - fog)), h0, fog);
        cover = smoothstep(0.0, 6.0 * pa, -el);
        col = lerp(hz, col, cover);
    }
    // ---- ridges: three layers far to near, periodic in azimuth
    if (ridge.w > 0.0 && el > -0.08 && el < ridge.w * 1.2) {
        const float2 ca = normalize(d.xz + 1e-6);
        const bool sharp = kind == 5 || kind == 6 || kind == 2;
        [loop] for (int L = 0; L < 3; ++L) {
            const float f = 3.0 + 3.5 * L;
            const float2 q = ca * f + float2(11.3 * L, 5.1 * L);
            float r = sky_fbm2(q, 4);
            if (sharp) r = 1.0 - abs(2.0 * sky_fbm2(q * 0.8 + 2.0, 4) - 1.0) * 0.6 - 0.4 * (1.0 - r);   // ridged: jagged crests
            else if (kind == 3) r = smoothstep(0.35, 0.9, r);                                           // cloud towers: rare, rounded
            const float hgt = ridge.w * (0.45 + 0.30 * L) * saturate(r * 1.25 - 0.15) - 0.01 * L;
            const float m = smoothstep(hgt + pa, hgt - pa, el);
            if (m <= 0.0) continue;
            const float haze_l = 0.70 - 0.25 * L;                                // the far layer is almost the horizon colour
            float3 rc = lerp(hz * ridge.rgb, hz, haze_l);
            rc = lerp(rc, hz, 0.45 * smoothstep(hgt, -0.01, el) * (1.0 - 0.3 * L));   // mist at the foot
            if (landp.w > 0.0) rc = lerp(rc, max(hz * 1.15, rc), landp.w * smoothstep(0.55, 0.85, r) * smoothstep(hgt * 0.55, hgt * 0.85, el) * (1.0 - haze_l * 0.6));
            col = lerp(col, rc, m);
            cover = max(cover, m);
        }
    }
    return col;
}
)HLSL";

// Backdrop upscaling (sky_quality enhanced / ultra): spliced into the scene shader by SceneRenderer::sky_backdrop_source()
// (scene_sky.inl) in front of fog_factor(); the arcade shader text itself is untouched and, with the option off, the shader
// is not modified at all. The far, magnified art (sky domes, cloud seas, dune cards, their light maps) is sampled with a
// Catmull-Rom filter (five bilinear taps) in place of plain bilinear, which removes the diamond-shaped blocks of 64 x 64
// textures stretched over hundreds of pixels; ultra adds a mild, edge-limited detail boost. The weight rises with the
// pixel's distance from the camera (bloom.y .. bloom.z = 3 .. 5 scene depths, as the sky pass's backdrop filter) and
// falls to nothing where a texel is smaller than a pixel (minified), so near art and 2D layers keep the plain sample.
inline const char* const kSkyBackdropHlsl = R"HLSL(
float4 sample_tex_far(Texture2D t, float2 uv, float2 dx, float2 dy, bool cs, bool ct, VsOut i) {
    const float4 base = sample_tex(t, uv, dx, dy, cs, ct);
    if (bloom.z <= bloom.y || (flags & F_SCREEN)) return base;
    float w = smoothstep(bloom.y, bloom.z, length(i.vp.xyz));
    if (w <= 0.0) return base;
    uint tw, th;
    t.GetDimensions(tw, th);
    const float2 tsz = float2(tw, th);
    const float foot = max(length(dx * tsz), length(dy * tsz));         // texels per pixel
    w *= 1.0 - smoothstep(0.55, 1.0, foot);
    if (w <= 0.0) return base;
    const float2 pos = uv * tsz;
    const float2 c = floor(pos - 0.5) + 0.5, f = pos - c;
    const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);
    const float2 w12 = w1 + w2, o12 = w2 / max(w12, 1e-4);
    const float2 t0 = (c - 1.0) / tsz, t3 = (c + 2.0) / tsz, t12 = (c + o12) / tsz;
    const float4 cc = sample_tex(t, t12, dx, dy, cs, ct);
    const float4 cl = sample_tex(t, float2(t0.x, t12.y), dx, dy, cs, ct), cr = sample_tex(t, float2(t3.x, t12.y), dx, dy, cs, ct);
    const float4 cu = sample_tex(t, float2(t12.x, t0.y), dx, dy, cs, ct), cd = sample_tex(t, float2(t12.x, t3.y), dx, dy, cs, ct);
    const float wl = w0.x * w12.y, wr = w3.x * w12.y, wu = w12.x * w0.y, wd = w12.x * w3.y, wc = w12.x * w12.y;
    float4 r = (cc * wc + cl * wl + cr * wr + cu * wu + cd * wd) / (wc + wl + wr + wu + wd);
    const float4 lo = min(min(cl, cr), min(min(cu, cd), cc)), hi = max(max(cl, cr), max(max(cu, cd), cc));
#if SKY_BACKDROP_ULTRA
    // mild detail synthesis: the high-pass of the interpolation (centre against its four neighbours) added back at 30 percent
    // where it is moderate (a texel's own edge), limited by the neighbourhood range below (no halo, no ringing)
    const float4 hp = cc - (cl + cr + cu + cd) * 0.25;
    r += hp * 0.30 * (1.0 - smoothstep(0.10, 0.35, abs(dot(hp.rgb, float3(0.3333, 0.3333, 0.3333)))));
#endif
    r = clamp(r, lo, hi);
    return lerp(base, r, w);
}
)HLSL";

inline const char* const kSkyPassHlsl = R"HLSL(
#ifdef SKY_MS
Texture2DMS<float> depth_tex : register(t1);
float scene_depth(int2 p) { return depth_tex.Load(p, 0); }
#else
Texture2D<float> depth_tex : register(t1);
float scene_depth(int2 p) { return depth_tex.Load(int3(p, 0)); }
#endif
Texture2D colour_tex : register(t0);

float4 VSSky(uint id : SV_VertexID) : SV_Position {
    const float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

// interleaved gradient noise (Jimenez 2014), animated by the frame time so that a temporal upscaler averages it out
float sky_noise(float2 p) { return frac(52.9829189 * frac(dot(p + frac(frame.z * 7.31) * 64.0, float2(0.06711056, 0.00583715)))); }
float sky_dither(float2 p) { return (sky_noise(p) + sky_noise(p + 17.31) - 1.0) / 255.0; }   // triangular, +-1 level

bool in_window(float2 p) { return p.x >= window.x && p.x < window.z && p.y >= window.y && p.y < window.w; }

float4 PSSkyBackground(float4 pos : SV_Position) : SV_Target0 {
    if (!in_window(pos.xy) || skylut[16].x < 0.02 || skylut[16].z < 0.5) discard;   // no open sky measured: keep the clear colour
    const float3 d = sky_to_world_dir(sky_view_dir(pos.xy));
    float3 c = sky_colour(d, true);
    c += sky_dither(pos.xy) * backdrop.w;
    return float4(c, 1.0);
}

// ---- cloud layer (ultra, open-air levels): a slab of drifting cumulus between the deck and the cloud sea far below
// slab: from below the deck (cloud.y) down to just above the measured void surface (skylut[17].w, world y of the far art
// beneath the playfield); absent when that surface is not well below the deck (a lake or ground, not a void)
float cloud_bottom() { return lerp(skylut[17].w, cloud.y, 0.15); }
bool cloud_slab() { return cloud.x > 0.5 && skylut[16].w > 0.5 && cloud.y - skylut[17].w > cloud.z; }
float sky_cloud_density(float3 p) {
    const float3 q = p * 0.045 + float3(frame.z * flags.w, 0.0, frame.z * flags.w * 0.37);
    const float n = sky_vnoise(q) * 0.64 + sky_vnoise(q * 2.03 + 3.1) * 0.36;      // two octaves: the march is the cost of ultra
    const float h = saturate((p.y - cloud_bottom()) / max(cloud.y - cloud_bottom(), 1e-3));
    const float profile = saturate(h * 4.0) * saturate((1.0 - h) * 2.5);   // rounded base, softer top
    return smoothstep(0.0, 0.32, n - (1.0 - cloud.w)) * profile;   // distinct cumulus, clear gaps
}
// returns rgb = in-scattered cloud light, a = transmittance through the slab, up to `limit` world units along d
float4 sky_clouds(float3 cam, float3 d, float limit, float2 px, int steps) {
    if (!cloud_slab() || d.y > -0.02) return float4(0, 0, 0, 1);
    const float t0 = max((cloud.y - cam.y) / d.y, 0.0);
    const float t1 = min((cloud_bottom() - cam.y) / d.y, limit);
    if (t1 <= t0) return float4(0, 0, 0, 1);
    const float dt = (t1 - t0) / steps;
    float t = t0 + dt * sky_noise(px);
    float tr = 1.0;
    float3 acc = 0;
    [loop] for (int s = 0; s < steps && tr > 0.02; ++s, t += dt) {
        const float3 p = cam + d * t;
        const float rho = sky_cloud_density(p);
        if (rho > 0.003) {
            const float h = saturate((p.y - cloud_bottom()) / max(cloud.y - cloud_bottom(), 1e-3));
            const float lit = lerp(0.62, 1.30, h) * (1.0 - exp(-rho * 6.0) * 0.35);    // sunlit tops, powder darkening
            const float a = 1.0 - exp(-rho * cloud_col.w * dt);
            acc += tr * a * cloud_col.rgb * lerp(skylut[17].rgb * 1.6, 1.0, 0.25) * lit;   // lit like the level's bright band
            tr *= 1.0 - a;
        }
    }
    return float4(acc, tr);
}

// ---- high cloud layer (open-air realms): a drifting cumulus slab above the playfield. Seen in the sky above the horizon
// (the gameplay camera looks down, so mostly in intros and cut-scenes, and with the background sky option everywhere), and as
// moving cloud shadows on the far backdrop art on every open realm. Ultra marches it (half resolution, temporally accumulated,
// below); enhanced only casts the shadows.
float sky_hcloud_density(float3 p) {
    const float3 q = float3(p.x, p.y * 1.6, p.z) * hcl2.w + float3(frame.z * hcl2.y, 0.0, frame.z * hcl2.y * 0.43);
    const float n = sky_vnoise(q) * 0.55 + sky_vnoise(q * 2.07 + 3.7) * 0.30 + sky_vnoise(q * 4.31 + 8.1) * 0.15;
    const float h = saturate((p.y - hcl.y) / max(hcl.z - hcl.y, 1e-3));
    const float profile = saturate(h * 5.0) * saturate((1.0 - h) * 2.2);          // flat-ish base, rounded top
    return smoothstep(0.0, 0.30, n - (1.0 - hcl.w)) * profile;
}
float sky_hdist(float3 d) { return ((hcl.y + hcl.z) * 0.5 - sky_camera().y) / max(d.y, 1e-3); }   // distance to the middle of the layer
float4 sky_hclouds(float3 cam, float3 d, float2 px, int steps) {
    if (hcl.x < 0.5 || d.y < 0.03) return float4(0, 0, 0, 1);
    const float t0 = max((hcl.y - cam.y) / d.y, 0.0);
    const float t1 = max((hcl.z - cam.y) / d.y, t0);
    if (t1 <= t0) return float4(0, 0, 0, 1);
    const float dt = (t1 - t0) / steps;
    float t = t0 + dt * sky_noise(px);
    float tr = 1.0;
    float3 acc = 0;
    const float cs = dot(d, sun.xyz);
    const float3 amb = sky_lut(0.5) * 1.1 + skylut[17].rgb * 0.22;
    // silver lining towards the sun: the forward lobe clamped at the body's radius and normalised to its peak, so the lit rim of a cloud
    // brightens by at most 35 percent over the plain sunlit cloud and the sun's own corona never washes the cloud structure out
    const float lobe = sky_mie_phase(min(cs, body.z), 0.72) / max(sky_mie_phase(body.z, 0.72), 1e-3);
    const float phase = 0.85 + 0.30 * lobe;
    const float thick = hcl.z - hcl.y;
    [loop] for (int s = 0; s < steps && tr > 0.02; ++s, t += dt) {
        const float3 p = cam + d * t;
        const float rho = sky_hcloud_density(p);
        if (rho > 0.003) {
            const float h = saturate((p.y - hcl.y) / max(thick, 1e-3));
            const float occ = sky_hcloud_density(p + sun.xyz * thick * 0.45);       // one sample towards the sun
            const float a = 1.0 - exp(-rho * hcl2.x * dt);
            // Dense storm cores absorb direct light. The high, optically thin edges keep the realm's sun or moon colour.
            const float3 ambient = lerp(amb, storm.rgb * (0.32 + 0.45 * h), storm.w);
            const float beam = exp(-occ * 2.6 - storm.w * (1.9 * rho + 0.60));
            acc += tr * a * (ambient * (0.62 + 0.30 * h) + sun_col.rgb * beam * phase * 0.90 * lerp(0.35, 1.0, saturate(sun.w)));
            tr *= 1.0 - a;
        }
    }
    const float fade = exp(-t0 * screen.w / 9.0);                                   // towards the horizon the clouds melt into the sky
    return float4(acc * fade, lerp(1.0, tr, fade));
}

// ---- half-resolution cloud march (ultra, sky realm). Sample (x, y) of the half-resolution target looks at full-resolution
// pixel (2x + ox, 2y + oy), (ox, oy) cycling through the four positions of a 2 x 2 block; the ray's step offset changes with
// the game time as well, so a few frames cover every pixel and every step phase. cl_a = rgb in-scatter + transmittance,
// cl_b = (distance to the surface, cloud shadow / detail factor of the surface beneath).
Texture2D<float4> cl_a : register(t3);
Texture2D<float2> cl_b : register(t4);
Texture2D<float4> cl_ha : register(t5);
Texture2D<float2> cl_hb : register(t6);
RWTexture2D<float4> cl_out_a : register(u1);
RWTexture2D<float2> cl_out_b : register(u2);
cbuffer SkyCloudCB : register(b2) {
    float4 pw2v[3];       // previous frame: view = dot(row.xyz, world) + row.w
    float4 pviewp;        // previous xscale, yscale, xcenter, ycenter
    float4 pmisc;         // previous jitter x, y; weight of the new sample (1 = no history); -
    float4 hsize;         // half-resolution width, height, -, -
    float4 cmisc;         // sample offset in the 2 x 2 block (x, y); steps of the march; -
};
int2 cloud_pixel(int2 h) { return min(h * 2 + int2(cmisc.xy), int2(rtsize.xy) - 1); }

// bilateral upsample: the four nearest half-resolution samples weighted bilinearly and by agreement of their surface distance
// with this pixel's (a near silhouette against the cloud sea never takes the sea's clouds)
float4 sky_cloud_up(float2 pc, float dist, out float2 sh) {
    const int2 hs = (int2(rtsize.xy) + 1) / 2;
    const float2 hf = pc * 0.5 - 0.5;
    const int2 i0 = (int2)floor(hf);
    const float2 f = hf - i0;
    float4 acc = 0; float sacc = 0, ws = 0;
    [unroll] for (int k = 0; k < 4; ++k) {
        const int2 q = clamp(i0 + int2(k & 1, k >> 1), int2(0, 0), hs - 1);
        const float wb = ((k & 1) ? f.x : 1.0 - f.x) * ((k >> 1) ? f.y : 1.0 - f.y);
        const float4 a = cl_a.Load(int3(q, 0));
        const float2 b = cl_b.Load(int3(q, 0));
        const float zw = b.x > 0.0 ? exp(-abs(b.x - dist) / (0.04 * dist + 0.25)) : 0.0;
        const float w = wb * (1e-3 + zw);
        acc += a * w; sacc += b.y * w; ws += w;
    }
    sh = float2(0, sacc / ws);
    return acc / ws;
}

// March (checkerboard: texels with (x + y) & 1 == cmisc.w are marched this frame, the others only record their surface distance).
// A marched texel looks at full-resolution pixel (2x + ox, 2y + oy); (ox, oy) and the parity change every frame, so the four
// pixels of a 2 x 2 block and every ray step phase are visited within a few frames. cl_a.a < 0 marks a texel not marched.
[numthreads(8, 8, 1)]
void CSCloudMarch(uint3 id : SV_DispatchThreadID) {
    if (id.x >= (uint)hsize.x || id.y >= (uint)hsize.y) return;
    const int2 px = cloud_pixel(int2(id.xy));
    const float2 pc = float2(px) + 0.5;
    const bool live = (((id.x + id.y) & 1u) == (uint)cmisc.w);
    float4 cl = live ? float4(0, 0, 0, 1) : float4(0, 0, 0, -1);
    float2 ds = float2(0, 1);
    if (in_window(pc)) {
        const float dz = scene_depth(px);
#ifdef SKY_PANORAMA
        const bool empty = true;
#else
        const bool empty = dz <= 0.0;
#endif
        if (empty) {
            // sky pixel: the high cloud layer, where this realm draws sky (above the horizon, or everywhere with the background option)
            if (hcl.x > 0.5 && flags.y >= 0.25) {
                const float3 d = sky_ray(pc);
                if (d.y > 0.03) {
                    ds.x = sky_hdist(d);
                    if (live) cl = sky_hclouds(sky_camera(), d, pc, (int)cmisc.z);
                }
            }
        } else if (cloud_slab()) {
            const float3 vp = sky_view_dir(pc) * (screen.z / dz);
            const float3 dw = float3(dot(v2w[0].xyz, vp), dot(v2w[1].xyz, vp), dot(v2w[2].xyz, vp));
            const float dist = length(dw);
            ds.x = dist;
            if (live) {
                const float3 cam = sky_camera();
                cl = sky_clouds(cam, dw / max(dist, 1e-4), dist, pc, (int)cmisc.z);
                const float under = saturate((cloud_bottom() - (cam.y + dw.y)) / max(cloud.y - cloud_bottom(), 1e-3) * 4.0 + 1.0);
                if (under > 0.0) {
                    const float3 ps = cam + dw;
                    const float mid = 0.5 * (cloud.y + cloud_bottom());
                    const float3 pcl = ps + sun.xyz * ((mid - ps.y) / max(sun.y, 0.2));
                    const float occ = sky_cloud_density(pcl);
                    const float3 q = ps * (2.4 * screen.w) + float3(frame.z * flags.w * 6.0, 0.0, frame.z * flags.w * 2.2);
                    const float detail = sky_vnoise(q) * 0.6 + sky_vnoise(q * 2.7 + 5.3) * 0.4;
                    ds.y = lerp(1.0, (1.0 - 0.38 * occ) * (0.86 + 0.14 * detail), under);
                }
            }
        }
    }
    cl_out_a[id.xy] = cl;
    cl_out_b[id.xy] = ds;
}

// temporal resolve: a marched texel is blended into the history reprojected through the surface position it saw (previous
// camera); a texel not marched this frame takes the history alone. The history is clamped to the range of the marched
// texels around (3 x 3, so no ghost where the clouds change); with no history a hole takes the mean of its marched neighbours.
[numthreads(8, 8, 1)]
void CSCloudResolve(uint3 id : SV_DispatchThreadID) {
    if (id.x >= (uint)hsize.x || id.y >= (uint)hsize.y) return;
    const int2 h = int2(id.xy), hs = int2(hsize.xy);
    const float4 c = cl_a.Load(int3(h, 0));
    const float2 d = cl_b.Load(int3(h, 0));
    if (d.x <= 0.0) { cl_out_a[id.xy] = float4(0, 0, 0, 1); cl_out_b[id.xy] = float2(0, 1); return; }   // no surface under the slab here
    const bool live = c.a >= 0.0;
    float4 mn = 1e6, mx = -1e6, sum = 0;
    float ssum = 0, cnt = 0, smn = 1e6, smx = -1e6;
    [unroll] for (int y = -1; y <= 1; ++y) [unroll] for (int x = -1; x <= 1; ++x) {
        const int2 q = clamp(h + int2(x, y), int2(0, 0), hs - 1);
        const float4 n = cl_a.Load(int3(q, 0));
        if (n.a < 0.0) continue;
        const float2 m = cl_b.Load(int3(q, 0));
        if (m.x <= 0.0) continue;
        mn = min(mn, n); mx = max(mx, n); sum += n; ssum += m.y; ++cnt;
        smn = min(smn, m.y); smx = max(smx, m.y);
    }
    float4 outc = live ? c : (cnt > 0 ? sum / cnt : float4(0, 0, 0, 1));
    float shade = live ? d.y : (cnt > 0 ? ssum / cnt : 1.0);
    if (pmisc.z < 1.0 && cnt > 0) {
        const float2 pc = float2(cloud_pixel(h)) + 0.5;
        const float3 S = sky_camera() + sky_to_world_dir(sky_view_dir(pc)) * d.x;
        const float3 v = float3(dot(pw2v[0].xyz, S) + pw2v[0].w, dot(pw2v[1].xyz, S) + pw2v[1].w, dot(pw2v[2].xyz, S) + pw2v[2].w);
        if (v.z > screen.z) {
            const float2 g = float2(v.x / v.z * pviewp.x + pviewp.z, v.y / v.z * pviewp.y + pviewp.w);
            const float2 pp = float2(g.x / (screen.x * rtsize.z) + pmisc.x, (384.0 - g.y) / (384.0 * rtsize.w) + pmisc.y);
            const float2 hp = pp * 0.5 - 0.5;
            if (hp.x > -0.5 && hp.y > -0.5 && hp.x < hsize.x - 0.5 && hp.y < hsize.y - 0.5) {
                const int2 i0 = (int2)floor(hp);
                const float2 f = hp - i0;
                const int2 q00 = clamp(i0, int2(0, 0), hs - 1), q10 = clamp(i0 + int2(1, 0), int2(0, 0), hs - 1);
                const int2 q01 = clamp(i0 + int2(0, 1), int2(0, 0), hs - 1), q11 = clamp(i0 + int2(1, 1), int2(0, 0), hs - 1);
                const float4 ha = lerp(lerp(cl_ha.Load(int3(q00, 0)), cl_ha.Load(int3(q10, 0)), f.x), lerp(cl_ha.Load(int3(q01, 0)), cl_ha.Load(int3(q11, 0)), f.x), f.y);
                const float hb = lerp(lerp(cl_hb.Load(int3(q00, 0)).y, cl_hb.Load(int3(q10, 0)).y, f.x), lerp(cl_hb.Load(int3(q01, 0)).y, cl_hb.Load(int3(q11, 0)).y, f.x), f.y);
                const float4 hist = clamp(ha, mn - 0.004, mx + 0.004);
                const float hshade = clamp(hb, smn - 0.01, smx + 0.01);
                outc = live ? lerp(hist, c, pmisc.z) : hist;
                shade = live ? lerp(hshade, d.y, pmisc.z) : hshade;
            }
        }
    }
    cl_out_a[id.xy] = outc;
    cl_out_b[id.xy] = float2(d.x, shade);
}

// Each aerial entry point (below) runs in two halves around one evaluation of sky_void, the colour beyond the map (it is large:
// inlined into one shader for the empty pixels and again for the map edges it made FXC take minutes). The first half chooses
// the ray (and whether the colour is needed), the second half uses the colour.
// Empty pixels, first half: the ray, the sky alpha and the horizon fill.
void sky_aerial_empty_begin(float4 pos, int2 px, out float3 d, out float a, out float fill) {
        // nothing opaque here: the sky of the level on open realms, once measured. Drawn after the opaque scene, not after
        // the clear: art blended over the clear colour before this point (K1's lake and treeline fringe) keeps the arcade's
        // black behind it; translucent draws that follow blend over the sky. By default only above the horizon (flags.y = 0.5:
        // no art is painted there, so no black clear colour is part of the picture); the background sky option fills every empty pixel.
        d = sky_ray(pos.xy);
        fill = 0.0;
#ifdef SKY_PANORAMA
        a = 1.0;
#else
        a = (flags.y < 0.25 || skylut[16].x < 0.02 || skylut[16].z < 0.5) ? 0.0 : (flags.y > 0.75 ? 1.0 : smoothstep(0.0, 0.12, d.y));
        if (edge.y > 0.0) {   // horizon fill: empty pixels that are the clear colour (translucent art already drawn here is kept)
            const float3 c0 = colour_tex.Load(int3(px, 0)).rgb;
            fill = edge.y * (1.0 - smoothstep(0.015, 0.09, dot(c0, float3(0.2126, 0.7152, 0.0722))));
            // the anti-aliased rim of a surface (its colour mixed with the black clear colour) belongs to the surface, not to the art: it takes the fill too, or it stays as a dark hairline along the edge
            if (fill < edge.y) {
                const int2 lo = int2(window.xy), hi = int2(window.zw) - 1;
                const float nbd = max(max(scene_depth(clamp(px + int2(1, 0), lo, hi)), scene_depth(clamp(px - int2(1, 0), lo, hi))),
                                      max(scene_depth(clamp(px + int2(0, 1), lo, hi)), scene_depth(clamp(px - int2(0, 1), lo, hi))));
                if (nbd > 0.0 || scene_depth(px) > 0.0) fill = edge.y;
            }
        }
        if (a <= 0.0 && fill <= 0.0) discard;
#endif
}
// Linear interpolation between displaced knots gives the bolt sharp turns. Evaluate four scales together.
float storm_channel(float t) {
    const float4 p = t * float4(4, 11, 29, 73);
    const float4 i = floor(p), z = float4(1, 3, 7, 13);
    const float4 knots = lerp(sky_hash3x4(i, strike.wwww, z), sky_hash3x4(i + 1.0, strike.wwww, z), frac(p));
    return dot(knots - 0.5, float4(0.110, 0.051, 0.024, 0.011));
}
float storm_lightning(float3 d, float veil) {
    const float facing = dot(d.xz, strike.xy);
    const float x = dot(d.xz, float2(-strike.y, strike.x));
    const float t = (0.48 - d.y) / 0.46;
    const float glow = (0.05 + 0.35 * exp2(-12.0 * (x * x + (d.y - 0.26) * (d.y - 0.26))) * saturate(facing)) * (0.5 + veil);
    if (facing < 0.65 || abs(x) > 0.36 || t <= 0.0 || t >= 1.0) return glow;
    const float stem = x - storm_channel(t);
    // Fork from two exact points along the original path, with independent turns and fading tips.
    const float left = t - 0.29, right = t - 0.54;
    const float fl = x - storm_channel(0.29) + left * 0.46 - (storm_channel(left + 2.0) - storm_channel(2.0)) * 0.50;
    const float fr = x - storm_channel(0.54) - right * 0.58 - (storm_channel(right + 4.0) - storm_channel(4.0)) * 0.45;
    const float px = max(384.0 * rtsize.w / max(viewp.y, 1.0), 0.0007);
    const float width = 0.00085 + px;
    const float2 fork = 1.0 - smoothstep(0.0, width, abs(float2(fl, fr)));
    const float2 tip = saturate(float2(1.0 - left * 2.0, 1.0 - right * 3.0)) * step(0.0, float2(left, right));
    const float core = 1.0 - smoothstep(0.0, width * 1.45, abs(stem));
    const float bolts = 1.65 * core + dot(fork, tip) + 0.50 * exp2(-abs(stem) * 92.0);
    return glow + bolts * (1.0 - veil * 0.80) * smoothstep(0.0, 0.22, t) * smoothstep(0.0, 0.20, 1.0 - t);
}
// Fast, ragged scud under the slow high layer. A curved projection bounds the frequency at the horizon.
// Apply the flash after temporal reconstruction so neither the glow nor the forks leave a history trail.
float3 storm_sky(float3 d, float3 sky) {
    const float2 q = d.xz * (1.48 / (d.y + 0.24)) + float2(0.079, 0.034) * frame.z;
    const float2 warp = float2(sky_vn2(q * 0.63), sky_vn2(q * 0.63 + 4.7)) - 0.5;
    const float2 p = q + warp * 1.15;
    const float n = wb_fbm(p, frame.w > 1.5 ? 5 : 3);
    const float veil = smoothstep(0.32, 0.72, n);
    const float rim = saturate((n - sky_vn2(p + sun.xz * 0.16)) * 2.6) * (1.0 - veil);
    const float3 shadow = storm.rgb * (0.42 - 0.28 * veil) + sun_col.rgb * rim * 0.24;
    const float3 breaks = sky * 0.69 + storm.rgb * 0.20;
    float3 col = lerp(breaks, shadow, veil * 0.86);
    if (strike.z > 0.001) col += float3(0.63, 0.76, 1.0) * strike.z * storm_lightning(d, veil);
    return lerp(sky, col, storm.w * smoothstep(0.0, 0.13, d.y));
}
// Empty pixels, second half: v, lc = sky_void(d) when fill > 0.
float4 sky_aerial_empty_end(float4 pos, float3 d, float a, float fill, float3 v, float lc) {
        float3 c = sky_colour(d, true) + sky_dither(pos.xy) * backdrop.w;
        float land_cover = 0.0;
#ifndef SKY_PANORAMA
        if (fill > 0.0) {
            c = lerp(lerp(sky_horizon(d), c, smoothstep(0.02, 0.30, d.y)), v, lc) + sky_dither(pos.xy) * backdrop.w;
            a = max(a, fill);
            land_cover = lc * fill;
        }
#endif
        float4 cl = float4(0, 0, 0, 1);
        if (hcl.x > 0.5 && d.y > 0.03) {
#ifdef SKY_CLOUD_HALF
            if (dbg.y > 0.5) { float2 cs; cl = sky_cloud_up(pos.xy, sky_hdist(d), cs); }
#else
            if (frame.w > 1.5) cl = sky_hclouds(sky_camera(), d, pos.xy, 5);
#endif
        }
#ifndef SKY_PANORAMA
        cl = lerp(cl, float4(0, 0, 0, 1), land_cover);   // ridges stand in front of the high cloud layer
#endif
        float3 sky = c * cl.a + cl.rgb;
        if (storm.w > 0.0 && d.y > 0.0 && land_cover < 1.0)
            sky = lerp(sky, storm_sky(d, sky), 1.0 - land_cover);
        return float4(sky * a, a);
}
// The map-edge fade looks for the empty pixels beyond the end of the world. A gap between two of the arcade's polygons (a hairline or
// a wedge a few pixels wide with surface on both sides; the arcade showed it in its black clear colour) is not that: counted as void,
// every surface pixel whose sparse probe happened to land on it faded towards the horizon colour, which drew evenly spaced bright
// lines parallel to the gap and stacked wedges along it (the mountain cliffs, worst near the camera). A tap is void only when it is
// empty and not closed in by surface four pixels away on both sides along one of the four screen axes.
// The test is asked up to 72 times per surface pixel by the edge searches below, at taps scattered over a disc hundreds of pixels
// wide; nine depth reads per tap were most of the cost of the aerial pass at a map edge. Its answer is a function of the depth
// buffer and the window only, so it is worked out once per frame for every pixel, as one bit each, by CSSkyVoidBits and
// CSSkyVoidOpen (below; SkyPass::aerial runs them whenever edge.x > 0, the only case that asks) into the sky table behind the
// void tiles, and read back here: bit (x & 31) of word ((x >> 5) & 3) of the float4 at (x >> 7) of the pixel's row. First the
// rows of surface bits (in the window and depth > 0), then the rows of open-void bits. q is inside the window (every caller
// clamps it), where "not a surface bit" is exactly "scene_depth(q) > 0.0 is false".
uint sky_mask_stride() { return (uint(rtsize.x) + 127u) >> 7; }                                               // float4 per row
uint sky_mask_base() { return 19u + ((uint(rtsize.x) + 63u) >> 6) * ((uint(rtsize.y) + 63u) >> 6); }         // after the void tiles
bool sky_open_void(int2 q) {
    const uint4 w = asuint(skylut[sky_mask_base() + (uint(rtsize.y) + (uint)q.y) * sky_mask_stride() + ((uint)q.x >> 7)]);
    const uint c = ((uint)q.x >> 5) & 3u;
    return (((c == 0u ? w.x : (c == 1u ? w.y : (c == 2u ? w.z : w.w))) >> ((uint)q.x & 31u)) & 1u) != 0u;
}
// map-edge fade (sky_aerial_surface_begin): precomputed (cos(ang), sin(ang)) * rad vectors rotated by one per-pixel 2x2 sincos
static const float2 kSkyEdgePre[8] = {
    float2(0.95, 0.0), float2(0.67175142, 0.67175147), float2(0.0, 0.95), float2(-0.67175152, 0.67175137),
    float2(-0.5, 0.0), float2(-0.35355333, -0.35355346), float2(0.0, -0.5), float2(0.35355348, -0.35355330)};
static const float2 kSkyEdgeDisc[32] = {
    float2(0.125, 0.0), float2(-0.15964504, 0.14624794), float2(0.024436216, -0.27843827), float2(0.20122226, 0.26245876),
    float2(-0.36926756, -0.065318187), float2(0.34980243, -0.22251575), float2(-0.117002, 0.43524192), float2(-0.22313574, -0.42963408),
    float2(0.48411516, 0.17679795), float2(-0.50364105, 0.20789586), float2(0.24278814, -0.51882456), float2(0.17941456, 0.57200124),
    float2(-0.54075712, -0.31337955), float2(0.63436947, -0.13946461), float2(-0.38714562, 0.55067529), float2(-0.089439963, -0.6901996),
    float2(0.54907198, 0.462758), float2(-0.73887846, 0.030555318), float2(0.53895484, -0.53633262), float2(-0.036057745, 0.77979154),
    float2(-0.5128179, -0.61452649), float2(0.81235966, 0.10930133), float2(-0.68831033, 0.47890907), float2(0.18808549, -0.83606151),
    float2(0.43503381, 0.75919074), float2(-0.85044861, -0.27131561), float2(0.82610211, -0.3816809), float2(-0.35788752, 0.85515585),
    float2(-0.31940807, -0.88803349), float2(0.84990902, 0.44668743), float2(-0.94403442, 0.24884535), float2(0.53659504, -0.83453027)};
// Surfaces, first half: aerial perspective, backdrop filter, clouds, and the weights of the replaced cloud-sea card (wb_r) and
// the map-edge fade (ef) with the ray (vray) whose colour beyond the map they take.
void sky_aerial_surface_begin(float4 pos, int2 px, float dz, out float4 air, out float w, out float4 cl, out float3 src, out float keep,
                              out float wb_r, out float ef, out float3 vray, out float2 vpix) {
    const float3 vd = sky_view_dir(pos.xy);
    const float z = screen.z / dz;
    const float3 vp = vd * z;
    const float3 dw = float3(dot(v2w[0].xyz, vp), dot(v2w[1].xyz, vp), dot(v2w[2].xyz, vp));
    const float dist = length(dw);
    const uint void_tw = (uint(rtsize.x) + 63u) >> 6;
    const float void_d = edge.x > 0.0 ? skylut[19u + ((uint)px.y >> 6) * void_tw + ((uint)px.x >> 6)].z : 1e9;
    const bool can_cloud = frame.w > 1.5 && cloud_slab();
    const bool can_deck_wb = dbg.w > 0.0 && landp.x > 2.5 && landp.x < 3.5;
#ifndef SKY_DEBUG_VIEW
    // Playfield fast discard: when no cloud slab / deck replacement applies and this pixel is closer than every active
    // haze, backdrop, high-cloud-shadow and nearby-void edge threshold, the pass has zero effect (keeps colour_tex untouched).
    if (!can_cloud && !can_deck_wb) {
        const float ref = 1.0 / screen.w;
        float d_min = 1e30;
        if (haze.x > 0.0 && haze.w > 0.0) d_min = min(d_min, haze_tint.w);
        if (flags.z > 0.0 || (hcl.x > 0.5 && hcl2.z > 0.0)) d_min = min(d_min, backdrop.x);
        if (edge.x > 0.0 && void_d <= edge.z * (edge2.x > 0.5 ? 1.2 : 1.8) + 2.0) {
            if (edge2.x <= 0.5) d_min = min(d_min, backdrop.x * 0.8);
            if ((landp.x > 0.5 && landp.x < 2.5) || landp.x > 3.5 || edge2.x > 0.5) d_min = min(d_min, 0.9 * ref);
            if (dbg.z > 0.0) d_min = min(d_min, 1.1 * ref);
        }
        if (dist <= d_min) discard;
    }
#endif
    float3 T;
    air = sky_aerial_dw(vp, dw, dist, T);
    float3 c0 = 0;
    bool has_c0 = false;
    {
        // haze never darkens or bleaches a surface much: in-scatter of another brightness fades out
        const float op = 1.0 - air.a;
        if (op > 1e-5) {
            c0 = colour_tex.Load(int3(px, 0)).rgb;
            has_c0 = true;
            const float3 h = air.rgb / max(op, 1e-4);
            const float lh = dot(h, float3(0.2126, 0.7152, 0.0722)), lc = dot(c0, float3(0.2126, 0.7152, 0.0722));
            // symmetric: full haze only where its brightness matches the surface; dark painted silhouettes (treelines, the dark
            // base of a sky dome) and bright highlights keep their value and only take the hue, so the art's structure survives
            const float s = lerp(1.0, min(lh, lc) / max(max(lh, lc), 1e-3), 0.85);
            air = float4(air.rgb * s, 1.0 - op * s);
        }
    }
    // ---- backdrop: far, magnified art (sky domes, cloud seas, terrain cards): edge-aware smoothing of its blocky
    // bilinear magnification and 8-bit banding. Joint bilateral on colour (range) and depth (so that a near silhouette
    // never bleeds into the far art).
    const float wb = smoothstep(backdrop.x, backdrop.y, dist) * flags.z;
    float3 filtered = 0;
    w = 0.0;
    if (wb > 0.01) {
        if (!has_c0) c0 = colour_tex.Load(int3(px, 0)).rgb;
        const int r = frame.w > 1.5 ? 2 : 1;
        const float step = max(backdrop.z * 0.5 / r, 1.0);   // texture detail at the target's own scale is kept
        float3 sum = 0;
        float ws = 0;
        [unroll] for (int y = -2; y <= 2; ++y) [unroll] for (int x = -2; x <= 2; ++x) {
            if (abs(x) > r || abs(y) > r || (r > 1 && abs(x) + abs(y) > 2)) continue;   // ultra: 13 taps (diamond), not 25
            const int2 q = clamp(px + int2(round(float2(x, y) * step)), int2(window.xy), int2(window.zw) - 1);
            const float3 c = colour_tex.Load(int3(q, 0)).rgb;
            const float qd = scene_depth(q);
            const float3 dc = c - c0;
            // range sigma about 3.6 levels: removes 8-bit banding and the faint bilinear magnification steps of stretched art,
            // keeps every real edge and texture contrast (stars, treelines, ripples, cloud rims)
            const float range = exp(-dot(dc, dc) * 4000.0);
            const float near = qd > 0.0 ? saturate(1.0 - abs(screen.z / qd - z) / (z * 0.12)) : 1.0;
            const float spatial = exp(-(x * x + y * y) / (r * r + 0.5));
            const float k = range * near * spatial;
            sum += c * k;
            ws += k;
        }
        filtered = sum / max(ws, 1e-5);
        w = wb;
    }
    // ---- clouds between the camera and far surfaces below the playfield (ultra)
    const float3 cam = sky_camera();
    cl = float4(0, 0, 0, 1);
    // only over a void: the surface lies below the slab (a cloud sea or the ground far beneath a deck), never over ground,
    // lake or deck that the slab would cut through
    const float under = cloud_slab() ? saturate((cloud_bottom() - (cam.y + dw.y)) / max(cloud.y - cloud_bottom(), 1e-3) * 4.0 + 1.0) : 0.0;
    float shade = 1.0;                                       // cloud shadow and drifting detail on the void surface
    // the slab itself covers whatever lies below its top along the ray (a hull, a mast or the cloud sea); the void test only
    // decides the shadow and detail painted on the surface beneath
    #ifdef SKY_CLOUD_HALF
    // half-resolution march, temporally accumulated and reprojected (CSCloudMarch / CSCloudResolve), joint-bilateral upsampled
    if (frame.w > 1.5 && cloud_slab()) { float2 cs; cl = sky_cloud_up(pos.xy, dist, cs); shade = cs.y; }
    if (false) {
#else
    if (frame.w > 1.5 && cloud_slab()) cl = sky_clouds(cam, dw / max(dist, 1e-4), dist, pos.xy, 6);
    if (frame.w > 1.5 && under > 0.0) {
#endif
        // the slab's shadow on the surface beneath: one density sample where the sun ray through the surface point crosses
        // the middle of the slab
        const float3 ps = cam + dw;
        const float mid = 0.5 * (cloud.y + cloud_bottom());
        const float3 pc = ps + sun.xyz * ((mid - ps.y) / max(sun.y, 0.2));
        const float occ = sky_cloud_density(pc);
        // fine detail on the stretched cloud-sea art: two drifting octaves at a few world units, luminance only
        const float3 q = ps * (2.4 * screen.w) + float3(frame.z * flags.w * 6.0, 0.0, frame.z * flags.w * 2.2);
        const float detail = sky_vnoise(q) * 0.6 + sky_vnoise(q * 2.7 + 5.3) * 0.4;
        shade = lerp(1.0, (1.0 - 0.38 * occ) * (0.86 + 0.14 * detail), under);   // at most 1: the blend clamps alpha
    }
    // moving cloud shadows of the high layer on the far backdrop art (every open realm; the layer itself is the march of the sky pixels)
    if (hcl.x > 0.5 && hcl2.z > 0.0) {
        const float fw = smoothstep(backdrop.x, backdrop.y, dist);
        if (fw > 0.0) {
            const float3 ps = cam + dw;
            const float3 pcl = ps + sun.xyz * ((0.5 * (hcl.y + hcl.z) - ps.y) / max(sun.y, 0.2));
            shade *= 1.0 - hcl2.z * fw * saturate(sky_hcloud_density(pcl) * 1.4);
        }
    }
    // C' = (((1 - w) C + w F) * shade * T * cl.a + air * cl.a + cl.rgb      (air: in-scatter between the clouds and the
    // surface is approximated by the whole path's in-scatter)
    const float tg = air.a * cl.a * shade;
    src = (filtered * w * air.a * shade + air.rgb) * cl.a + cl.rgb;
    keep = (1.0 - w) * tg;
    // the colour beyond the map is evaluated once per pixel (sky_void is large): the card replacement and the edge / wall fades
    // below only choose the ray it is seen along
    wb_r = 0.0;
    vray = 0.0;
    vpix = 0.0;   // surround mode (edge2.x): the empty pixel whose colour the edge fades into
    bool ray_pix = false;
    if (dbg.w > 0.0 && landp.x > 2.5 && landp.x < 3.5) {
        // sky decks: the stretched cloud-sea cards far below the decks become the world below (sky_world_below), the same
        // picture the empty pixels show along the same ray, so the cards and the void meet without a seam. Only surfaces
        // near the measured void height; decks, hulls and props hanging under them keep their art. The ultra cloud slab
        // between the deck and the sea still drifts in front of it.
        const float ref = 1.0 / screen.w;
        const float sy = cam.y + dw.y;
        // deep surfaces (well below the walking floor), or moderately deep and far (the rising rim of the cloud bowl); hulls and
        // drums hanging just under a nearby deck keep their art
        const float D = land.w * ref;                                  // floor to measured cloud-sea surface
        const float deep = 1.0 - smoothstep(haze.z - min(1.4 * ref, 0.6 * D), haze.z - min(1.0 * ref, 0.45 * D), sy);
        const float rim = (1.0 - smoothstep(haze.z - 0.45 * ref, haze.z - 0.2 * ref, sy)) * smoothstep(3.0 * ref, 4.5 * ref, dist);
        float r = dbg.w * max(deep, rim) * smoothstep(0.8 * ref, 1.4 * ref, dist);
        // Raised and pulled-back cameras (title / cut-scene views, the free camera): the view depth of the players grows far beyond the
        // gameplay scale and the thresholds above grow with it, so the painted cards deep down near the cloud sea kept their art (hard
        // card edges in the world below). There the deep test also runs at the gameplay scale (sky_deck_ref), only for surfaces more than
        // 0.6..0.75 floor-to-cloud-sea depths below the floor (well under every hull bottom: hulls, keels and hanging props keep their art)
        // and measured horizontally from the players. It fades in only once the reference depth is 1.25..1.6 times the gameplay scale, so
        // gameplay views are exactly as before. The dark scalloped ring itself is a deferred card drawn after this pass (sky_skips_object).
        const float rg = sky_deck_ref();
        const float raised = (focusw.z > 0.5 && land.w > 0.0) ? smoothstep(1.25, 1.6, ref / max(rg, 1e-3)) : 0.0;
        if (raised > 0.0) {
            const float hd = length(cam.xz + dw.xz - focusw.xy);
            const float deep2 = 1.0 - smoothstep(haze.z - 0.75 * D, haze.z - 0.6 * D, sy);
            r = max(r, dbg.w * raised * deep2 * smoothstep(0.8 * rg, 1.4 * rg, hd));
        }
        if (r > 0.0) { wb_r = r; vray = dw / max(dist, 1e-4); }
    }
    ef = 0.0;
    if (edge.x > 0.0) {
        // map edge: a far surface that borders empty pixels dissolves into the horizon colour. The share of empty pixels around it
        // (24 taps on a Vogel disc of reach edge.z, weighted towards the pixel, fixed per-pixel rotation) says how close the edge
        // is; near and mid scenery (inside 3 to 5 player depths) never takes part.
        // surround mode: only the wall dissolve below (its weight falls continuously to zero with the distance to the void);
        // the disc fade decides by a pre-test, and against the level's own black or fog that cut-off shows as a hard block
        float fw = edge2.x > 0.5 ? 0.0 : smoothstep(backdrop.x * 0.8, backdrop.y, dist);
        float rs = 1.0;
        float wall = 0.0;
        if ((landp.x > 0.5 && landp.x < 2.5) || landp.x > 3.5 || edge2.x > 0.5) {
            // painted backdrop walls (skyline rings, panorama cards) stand at the end of the map: their top edge is a
            // straight line against the sky and their ends cut off. They are thin on screen, so the disc fade below would veil them
            // evenly; instead each wall pixel finds the nearest void along the four screen axes and dissolves over a short band there.
            const float ref = 1.0 / screen.w;
            wall = smoothstep(0.9 * ref, 1.8 * ref, dist);   // any far surface: wall tops, card ends, the underside of a far ring
        }
        if (dbg.z > 0.0) {
            // ground cards (a water square, a dune disc, the ground plane): surfaces at or below the walking floor end the world
            // too, from closer than the backdrop. Raised surfaces (decks, islands) keep their crisp silhouettes.
            const float ref = 1.0 / screen.w;
            const float below = 1.0 - smoothstep(0.05 * ref, 0.45 * ref, (cam.y + dw.y) - haze.z);
            const float gw = dbg.z * below * smoothstep(1.1 * ref, 2.2 * ref, dist);
            fw = max(fw, gw);
            rs = max(rs, 1.0 + 0.8 * gw);   // a ground card dissolves over a longer run than a far wall
        }
        if (fw > 0.0 && void_d > edge.z * rs + 2.0) fw = 0.0;
        if (fw > 0.0) {
            const float rot_f = frac(52.9829189 * frac(dot(pos.xy, float2(0.06711056, 0.00583715))));
            const float rot = rot_f * 6.2831853;
            float sr, cr;
            sincos(rot, sr, cr);
            const float scale = edge.z * rs;
            const int2 lo = int2(window.xy), hi = int2(window.zw) - 1;
            // cheap pre-test: 8 taps on two rings; a pixel with no empty tap is nowhere near the edge and skips the 32 below
            bool near_void = false;
            [unroll] for (int j = 0; j < 8; ++j) {
                const float2 d = kSkyEdgePre[j];
                const float2 dir = float2(d.x * cr - d.y * sr, d.x * sr + d.y * cr);
                const int2 q = clamp(px + int2(round(dir * scale)), lo, hi);
                near_void = near_void || sky_open_void(q);
            }
            if (near_void) {
                float sv = 0.0, sw = 0.0;
                float2 cen = 0.0;
                // a loop (32 unrolled copies cost FXC compile time); kSkyEdgeDisc holds precomputed (cos, sin) * sqrt(t) rotated by (cr, sr)
                [loop] for (int i = 0; i < 32; ++i) {
                    const float t = (i + 0.5) / 32.0;
                    const float2 d = kSkyEdgeDisc[i];
                    const float2 dir = float2(d.x * cr - d.y * sr, d.x * sr + d.y * cr);
                    const int2 q = clamp(px + int2(round(dir * scale)), lo, hi);
                    const float wt = 1.0 - 0.75 * t;
                    const float ev = sky_open_void(q) ? wt : 0.0;
                    sv += ev;
                    cen += float2(q) * ev;
                    sw += wt;
                }
                ef = edge.x * fw * smoothstep(0.03, 0.45, sv / sw);
                // the colour the void shows beyond this edge: what lies beyond the map along the ray through the centre of the empty
                // taps (over a replaced cloud-sea card: the pixel's own ray, the world below runs on unbroken)
                if (ef > 0.0 && wb_r <= 0.0) { vpix = cen / max(sv, 1e-4); ray_pix = true; }
            }
        }
        const float wall_r = edge.z * (edge2.x > 0.5 ? 1.2 : 0.55);   // surround mode: card tops melt into the level's own fog / sky over a longer run
        if (wall > 0.0 && void_d <= wall_r + 2.0) {
            const float R = wall_r;
            float best = R;
            float2 bp = float2(px);
            const int2 lo = int2(window.xy), hi = int2(window.zw) - 1;
            [loop] for (int a = 0; a < 4; ++a) {   // a loop: four unrolled copies cost FXC compile time (same values)
                const float2 dir = a == 0 ? float2(0, -1) : (a == 1 ? float2(-1, 0) : (a == 2 ? float2(1, 0) : float2(0, 1)));
                float hit = -1.0;
                [unroll] for (int s = 1; s <= 8; ++s) {
                    if (hit < 0.0 && sky_open_void(clamp(px + int2(round(dir * (R * s / 8.0))), lo, hi))) hit = s;
                }
                if (hit > 0.0) {
                    float a0 = R * (hit - 1.0) / 8.0, a1 = R * hit / 8.0;   // refine the crossing: 3 bisections
                    [unroll] for (int b = 0; b < 3; ++b) {
                        const float m = 0.5 * (a0 + a1);
                        if (scene_depth(clamp(px + int2(round(dir * m)), lo, hi)) <= 0.0) a1 = m; else a0 = m;
                    }
                    if (a1 < best) { best = a1; bp = float2(px) + dir * (a1 + 2.0); }
                }
            }
            const float ew = edge.x * wall * pow(saturate(1.0 - best / R), 1.6);
            if (ew > ef && wb_r <= 0.0) { vpix = bp; ray_pix = true; ef = ew; }
        }
    }
    if (ray_pix) vray = sky_ray(vpix + 0.5);   // the edge's ray: through the empty pixel it fades into (one sky_ray for both searches)
}
// the second half needs sky_void(vray) only here (the surround mode takes the empty pixel's own colour)
bool sky_aerial_surface_void(float wb_r, float ef) { return (wb_r > 0.0 || ef > 0.0) && !(edge2.x > 0.5 && wb_r <= 0.0); }
// Surfaces, second half: v = sky_void(vray) when sky_aerial_surface_void.
float4 sky_aerial_surface_end(float4 pos, float4 air, float w, float4 cl, float3 src, float keep, float wb_r, float ef, float2 vpix, float3 v) {
    if (wb_r > 0.0 || ef > 0.0) {
        // surround mode: what the empty pixels beyond the edge show (fog or clear colour, the level's own art); else the world beyond the map
        const float3 vc = edge2.x > 0.5 && wb_r <= 0.0 ? colour_tex.Load(int3(clamp(int2(vpix), int2(window.xy), int2(window.zw) - 1), 0)).rgb : v;
        if (wb_r > 0.0) {
            src = src * (1.0 - wb_r) + (vc * cl.a + cl.rgb) * wb_r;
            keep *= 1.0 - wb_r;
        }
        if (ef > 0.0) {
            src = src * (1.0 - ef) + vc * ef;
            keep *= 1.0 - ef;
        }
    }
    if (keep > 0.9985 && max(src.r, max(src.g, src.b)) < 0.0015) discard;
    src += sky_dither(pos.xy) * backdrop.w * saturate((1.0 - keep) * 8.0);
#ifdef SKY_DEBUG_VIEW
    return float4(1.0 - air.a, w, 1.0 - cl.a, 1.0);   // r haze opacity, g backdrop filter weight, b cloud opacity
#endif
    return float4(src, 1.0 - keep);
}

// The aerial pass is two draws with the same blend. The read-only reverse-Z test assigns each sample to exactly one of them
// (zero is sky, positive is surface), and both read the colour copy, never the target, so the picture is the one
// a single shader with both branches draws. As one shader (with sky_void inlined once or twice) FXC took minutes: its compile
// time grows much faster than the shader's size. The two halves compile in a few seconds, side by side.
bool sky_aerial_empty(float dz) {
#ifdef SKY_PANORAMA
    return true;
#else
    return dz <= 0.0;
#endif
}
#ifndef SKY_PANORAMA
// A hairline or wedge-shaped gap between two of the arcade's polygons (T-junctions and slivers of the world meshes, which the arcade
// showed in its black clear colour) is not a view of the world's end: with surface pixels on both sides along one screen axis within
// four pixels it takes the colour of those surfaces, not the horizon fill. The fill had turned such gaps on the mountain cliffs into
// bright, evenly spaced blue-white lines and stacked wedges.
bool sky_crack(int2 px, out float3 colour) {
    const int2 lo = int2(window.xy), hi = int2(window.zw) - 1;
    const int2 axes[4] = {int2(1, 0), int2(0, 1), int2(1, 1), int2(1, -1)};
    [unroll] for (int k = 0; k < 4; ++k) {
        int fa = 0, fb = 0;
        [unroll] for (int s = 1; s <= 4; ++s) {
            const int2 qa = px + axes[k] * s, qb = px - axes[k] * s;
            if (fa == 0 && all(qa >= lo) && all(qa <= hi) && scene_depth(qa) > 0.0) fa = s;
            if (fb == 0 && all(qb >= lo) && all(qb <= hi) && scene_depth(qb) > 0.0) fb = s;
        }
        if (fa > 0 && fb > 0) {
            const int2 pa = px + axes[k] * fa, pb = px - axes[k] * fb;
#ifdef SKY_MS
            // A shallow silhouette can have covered sample zero on both sides.
            // Resolved colours there contain the black clear and would draw a
            // dark line across the uncovered samples. Only bridge solid banks.
            uint width, height, samples;
            depth_tex.GetDimensions(width, height, samples);
            bool solid = true;
            [loop] for (uint i = 1; i < samples; ++i)
                solid = solid && depth_tex.Load(pa, i) > 0.0 && depth_tex.Load(pb, i) > 0.0;
            if (!solid) continue;
#endif
            const float3 ca = colour_tex.Load(int3(pa, 0)).rgb, cb = colour_tex.Load(int3(pb, 0)).rgb;
            colour = (ca * fb + cb * fa) / float(fa + fb);     // the nearer side weighs more
            return true;
        }
    }
    colour = 0.0;
    return false;
}
#endif
float4 PSSkyAerialEmpty(float4 pos : SV_Position) : SV_Target0 {
    if (!in_window(pos.xy)) discard;
    const int2 px = int2(pos.xy);
#ifndef SKY_MS
    if (!sky_aerial_empty(scene_depth(px))) discard;
#endif
#ifndef SKY_PANORAMA
    if (edge.y > 0.0) {                                 // only where the horizon fill would paint the gap (lake levels keep their black art)
        float3 crack;
        if (sky_crack(px, crack)) return float4(crack, 1.0);
    }
#endif
    wb_jit = sky_noise(pos.xy);
    float3 d;
    float a, fill;
    sky_aerial_empty_begin(pos, px, d, a, fill);
    float lc = 0.0;
    float3 v = 0.0;
#ifndef SKY_PANORAMA
    if (fill > 0.0) v = sky_void_sheet(sky_void(d, lc), d);
#endif
    return sky_aerial_empty_end(pos, d, a, fill, v, lc);
}
float4 PSSkyAerialSurface(float4 pos : SV_Position) : SV_Target0 {
#ifdef SKY_PANORAMA
    discard;                                            // every pixel is empty (PSSkyAerialEmpty)
    return 0.0;
#else
    if (!in_window(pos.xy)) discard;
    const int2 px = int2(pos.xy);
    float dz = scene_depth(px);
#ifdef SKY_MS
    // Sample zero can miss a silhouette. Shade once from a covered sample and let
    // the read-only DSV restrict the blend to the surface's actual coverage.
    if (dz <= 0.0) {
        uint width, height, samples;
        depth_tex.GetDimensions(width, height, samples);
        [loop] for (uint i = 1; i < samples && dz <= 0.0; ++i) dz = depth_tex.Load(px, i);
    }
#endif
    if (sky_aerial_empty(dz)) discard;
    float4 air, cl;
    float3 src, vray;
    float2 vpix;
    float w, keep, wb_r, ef;
    sky_aerial_surface_begin(pos, px, dz, air, w, cl, src, keep, wb_r, ef, vray, vpix);
    float lc = 0.0;
    float3 v = 0.0;
    if (sky_aerial_surface_void(wb_r, ef)) {
        wb_jit = sky_noise(pos.xy);
        v = sky_void_sheet(sky_void(vray, lc), vray);
    }
    return sky_aerial_surface_end(pos, air, w, cl, src, keep, wb_r, ef, vpix, v);
#endif
}

// ---- sky table: the far art of the frame binned by elevation (a 96 x 54 grid over the 3D window), averaged, the gaps
// filled the way single scattering shapes a sky (towards the zenith: deeper and bluer; below the lowest sample: the
// horizon), then blended into the persistent table (u0)
RWStructuredBuffer<float4> skyout : register(u0);
cbuffer SkyReset : register(b1) { uint sky_reset; };
groupshared uint g_sum[16][4];        // r, g, b (x 1023), count
groupshared uint g_lit[4];            // luminance-squared weighted r, g, b and weight (x 4095): the lit band of the backdrop
groupshared uint g_stat[6];           // samples with geometry, far samples, far samples above the horizon, far samples below, their height sum
[numthreads(256, 1, 1)]
void CSSkyMeasure(uint tid : SV_GroupIndex, uint3 gid : SV_GroupID) {
    if (gid.x != 0u) {
        const uint k = (gid.x - 1u) * 256u + tid;
        const float2 c = float2(k & 127u, k >> 7) - 64.0;
        skyout[wb_cell_base() + k] = float4(wb_seed(c), wb_seed(c + float2(1, 0)));
        return;
    }
    if (tid < 16) { g_sum[tid][0] = 0; g_sum[tid][1] = 0; g_sum[tid][2] = 0; g_sum[tid][3] = 0; }
    if (tid < 4) g_lit[tid] = 0;
    if (tid < 6) g_stat[tid] = 0;
    GroupMemoryBarrierWithGroupSync();
    const uint gw = 96, gh = 54;
    uint l_stat0 = 0, l_stat1 = 0, l_stat2 = 0, l_stat3 = 0, l_stat5 = 0;
    int l_stat4 = 0;
    uint l_lit0 = 0, l_lit1 = 0, l_lit2 = 0, l_lit3 = 0;
    uint cur_bin = 16u, b_r = 0, b_g = 0, b_b = 0, b_n = 0;
    for (uint s = tid; s < gw * gh; s += 256) {
        const float2 uv = (float2(s % gw, s / gw) + 0.5) / float2(gw, gh);
        const float2 p = lerp(window.xy, window.zw, uv);
        const int2 px = int2(p);
        const float dz = scene_depth(px);
        if (dz <= 0.0) {
            if (sky_ray(p).y > 0.02) ++l_stat5;      // empty pixel above the horizon: the sky is on screen
            continue;
        }
        ++l_stat0;
        const float3 vp = sky_view_dir(p) * (screen.z / dz);
        const float3 dw = float3(dot(v2w[0].xyz, vp), dot(v2w[1].xyz, vp), dot(v2w[2].xyz, vp));
        const float dist = length(dw);
        if (dist < backdrop.x) continue;
        ++l_stat1;
        const float mu = dw.y / dist;
        if (mu > 0.02) ++l_stat2;
        if (mu < -0.1) {                                     // far art below the horizon: height of the void surface (x 4, signed)
            ++l_stat3;
            l_stat4 += (int)clamp((sky_camera().y + dw.y) * 4.0, -2.0e6, 2.0e6);
        }
        const float x = sign(mu) * sqrt(abs(mu));
        const uint bin = (uint)clamp(round((x + 1.0) * 7.5), 0.0, 15.0);
        const float3 c = saturate(colour_tex.Load(int3(px, 0)).rgb);
        const uint cr = (uint)(c.r * 1023.0 + 0.5), cg = (uint)(c.g * 1023.0 + 0.5), cb = (uint)(c.b * 1023.0 + 0.5);
        if (bin == cur_bin) {
            b_r += cr; b_g += cg; b_b += cb; ++b_n;
        } else {
            if (b_n != 0u) {
                InterlockedAdd(g_sum[cur_bin][0], b_r);
                InterlockedAdd(g_sum[cur_bin][1], b_g);
                InterlockedAdd(g_sum[cur_bin][2], b_b);
                InterlockedAdd(g_sum[cur_bin][3], b_n);
            }
            cur_bin = bin; b_r = cr; b_g = cg; b_b = cb; b_n = 1u;
        }
        const float l = dot(c, float3(0.2126, 0.7152, 0.0722));
        const float wl = l * l;
        l_lit0 += (uint)(c.r * wl * 4095.0 + 0.5);
        l_lit1 += (uint)(c.g * wl * 4095.0 + 0.5);
        l_lit2 += (uint)(c.b * wl * 4095.0 + 0.5);
        l_lit3 += (uint)(wl * 4095.0 + 0.5);
    }
    if (b_n != 0u) {
        InterlockedAdd(g_sum[cur_bin][0], b_r);
        InterlockedAdd(g_sum[cur_bin][1], b_g);
        InterlockedAdd(g_sum[cur_bin][2], b_b);
        InterlockedAdd(g_sum[cur_bin][3], b_n);
    }
    if (l_stat0 != 0u) InterlockedAdd(g_stat[0], l_stat0);
    if (l_stat1 != 0u) InterlockedAdd(g_stat[1], l_stat1);
    if (l_stat2 != 0u) InterlockedAdd(g_stat[2], l_stat2);
    if (l_stat3 != 0u) { InterlockedAdd(g_stat[3], l_stat3); InterlockedAdd(g_stat[4], asuint(l_stat4)); }
    if (l_stat5 != 0u) InterlockedAdd(g_stat[5], l_stat5);
    if (l_lit3 != 0u) {
        InterlockedAdd(g_lit[0], l_lit0);
        InterlockedAdd(g_lit[1], l_lit1);
        InterlockedAdd(g_lit[2], l_lit2);
        InterlockedAdd(g_lit[3], l_lit3);
    }
    GroupMemoryBarrierWithGroupSync();
    if (tid != 0) return;
    skyout[18] = float4(g_stat[5] / (float)(gw * gh), 0, 0, 0);   // share of the view that is empty sky above the horizon (CPU: runs the cloud march)
    float4 t[16];
    int lo = 99, hi = -1;
    [unroll] for (int k = 0; k < 16; ++k) {
        const uint n = g_sum[k][3];
        t[k] = n >= 4 ? float4(float3(g_sum[k][0], g_sum[k][1], g_sum[k][2]) / (1023.0 * n), 1.0) : float4(0, 0, 0, 0);
        if (n >= 4) { lo = min(lo, k); hi = max(hi, k); }
    }
    const float total = max((float)g_stat[0], 1.0);
    // open: how much of the frame is far backdrop art (the steep game camera rarely looks above the horizon: K1's sky ring
    // lies below it, so elevation cannot tell sky from ground); far samples above the horizon count double
    float4 stat = float4(saturate((g_stat[1] + 2.0 * g_stat[2]) / total), g_stat[1] / total, 1.0, 0.0);
    if (hi < 0) {
        // nothing far in this frame: keep the table, let the statistics decay
        const float4 old = skyout[16];
        skyout[16] = sky_reset ? float4(0, 0, 0, 0) : float4(old.xy * 0.9, old.z, old.w);
        return;
    }
    // gaps between samples: linear between the neighbours
    [loop] for (int k = lo + 1; k < hi; ++k) if (t[k].w == 0.0) {
        int a = k - 1, b = k + 1;
        while (t[b].w == 0.0) ++b;
        t[k] = float4(lerp(t[a].rgb, t[b].rgb, float(k - a) / float(b - a)), 0.5);
    }
    // above the highest sample: towards the zenith the sky deepens (shorter path, less multiple scattering, bluer)
    [loop] for (int k = hi + 1; k < 16; ++k) t[k] = float4(t[k - 1].rgb * float3(0.94, 0.965, 1.0), 0.5);
    // below the lowest sample: the horizon colour, a little darker (ground haze)
    [loop] for (int k = lo - 1; k >= 0; --k) t[k] = float4(t[k + 1].rgb * 0.97, 0.5);
    // 1-2-1 smoothing across bins (sampling noise of the grid)
    float4 u[16];
    [unroll] for (int k = 0; k < 16; ++k) u[k] = (t[max(k - 1, 0)] + 2.0 * t[k] + t[min(k + 1, 15)]) * 0.25;
    const bool rst = sky_reset || !(skyout[16].z >= 0.5);
    [unroll] for (int k = 0; k < 16; ++k) skyout[k] = float4(rst ? u[k].rgb : lerp(skyout[k].rgb, u[k].rgb, 0.12), 1.0);
    const bool had_void = !rst && skyout[16].w >= 0.5 && isfinite(skyout[17].w);
    // lit band of the backdrop: the luminance-squared weighted mean of the far art (its glowing horizon, sunlit cloud tops,
    // bright dunes): the colour that scattered light takes, brighter than the art average
    const float3 band = g_lit[3] > 0 ? float3(g_lit[0], g_lit[1], g_lit[2]) / (float)g_lit[3] : u[8].rgb;
    // void surface height (world y): the mean height of the far art below the horizon; .w of entry 16 says it is known
    const bool has_void = g_stat[3] >= 32;
    const float void_y = has_void ? (float)asint(g_stat[4]) / (4.0 * g_stat[3]) : (had_void ? skyout[17].w : 0.0);
    const float out_void_y = (had_void && has_void) ? lerp(skyout[17].w, void_y, 0.12) : void_y;
    skyout[16] = float4(rst ? stat.xy : lerp(skyout[16].xy, stat.xy, 0.12), 1.0, (has_void || had_void) ? 1.0 : 0.0);
    skyout[17] = float4(rst ? band : lerp(skyout[17].rgb, band, 0.12), out_void_y);
}

// ---- coarse 64x64 empty-pixel tile distance (skyout[19..]): lets PSSkyAerialSurface skip all edge-void depth taps
// wherever no empty pixel (depth <= 0 inside window) exists within reach. Exact conservative lower bound in pixels.
groupshared uint g_void_any;
[numthreads(16, 16, 1)]
void CSSkyVoidScan(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID, uint gidx : SV_GroupIndex) {
    if (gidx == 0) g_void_any = 0;
    GroupMemoryBarrierWithGroupSync();
    const int2 lo = int2(window.xy), hi = int2(window.zw) - 1;
    const int2 base = int2(gid.xy) * 64 + int2(gtid.xy);
    bool found = false;
    [unroll] for (int oy = 0; oy < 64; oy += 16) {
        [unroll] for (int ox = 0; ox < 64; ox += 16) {
            const int2 p = base + int2(ox, oy);
            if (all(p >= lo) && all(p <= hi) && scene_depth(p) <= 0.0) { found = true; break; }
        }
        if (found) break;
    }
    if (found) InterlockedOr(g_void_any, 1u);
    GroupMemoryBarrierWithGroupSync();
    if (gidx == 0) {
        const uint tw = (uint(rtsize.x) + 63u) >> 6;
        skyout[19u + gid.y * tw + gid.x] = float4(g_void_any != 0u ? 1.0 : 0.0, 1e6, 1e9, 0.0);
    }
}
[numthreads(8, 8, 1)]
void CSSkyVoidDist(uint3 id : SV_DispatchThreadID) {
    const uint tw = (uint(rtsize.x) + 63u) >> 6, th = (uint(rtsize.y) + 63u) >> 6;
    if (id.x >= tw || id.y >= th) return;
    const int rtiles = (int)ceil(edge.z * 1.8 / 64.0) + 2;
    const uint idx = 19u + id.y * tw + id.x;
    if (sky_reset == 0u) {
        const int x0 = max(0, (int)id.x - rtiles), x1 = min((int)tw - 1, (int)id.x + rtiles);
        float best_dx = 1e6;
        const uint row = 19u + id.y * tw;
        [loop] for (int ex = x0; ex <= x1; ++ex) {
            if (skyout[row + (uint)ex].x > 0.5) best_dx = min(best_dx, abs((float)ex - (float)id.x));
        }
        skyout[idx].y = best_dx;
    } else {
        const int y0 = max(0, (int)id.y - rtiles), y1 = min((int)th - 1, (int)id.y + rtiles);
        float best2 = 1e18;
        [loop] for (int ey = y0; ey <= y1; ++ey) {
            const float dx = skyout[19u + (uint)ey * tw + id.x].y;
            if (dx < 1e5) {
                const float ax = max(dx - 1.0, 0.0);
                const float ay = max(abs((float)ey - (float)id.y) - 1.0, 0.0);
                best2 = min(best2, ax * ax + ay * ay);
            }
        }
        skyout[idx].z = best2 < 1e17 ? sqrt(best2) * 64.0 : 1e9;
    }
}
// Pack a 128 x 8 tile. Each lane classifies eight adjacent pixels. Keep all
// lanes at the barrier even on a partial bottom row or a split-screen pane.
groupshared uint g_surface[128];
[numthreads(16, 8, 1)]
void CSSkyVoidBits(uint3 gid : SV_GroupID, uint3 tid : SV_GroupThreadID, uint index : SV_GroupIndex) {
    const int y = (int)(gid.y * 8u + tid.y);
    const int x0 = (int)(gid.x * 128u + tid.x * 8u);
    uint b = 0u;
    if (y >= int(window.y) && y < int(window.w)) {
        [unroll] for (int i = 0; i < 8; ++i) {
            const int x = x0 + i;
            if (x >= int(window.x) && x < int(window.z) && scene_depth(int2(x, y)) > 0.0) b |= 1u << i;
        }
    }
    g_surface[index] = b << ((tid.x & 3u) * 8u);
    GroupMemoryBarrierWithGroupSync();
    if (tid.x == 0 && y < int(rtsize.y)) {
        uint4 bits = 0u;
        [unroll] for (uint j = 0; j < 4; ++j) {
            const uint base = index + j * 4u;
            bits[j] = g_surface[base] | g_surface[base+1] | g_surface[base+2] | g_surface[base+3];
        }
        skyout[sky_mask_base() + (uint)y * sky_mask_stride() + gid.x] = asfloat(bits);
    }
}
// Open bits: empty, and not closed in by surface on both sides along one of the four screen axes (4, 0), (0, 4), (3, 3), (3, -3).
// Cache the 16 x 10 tile of uint4 surface bitmasks (8 rows + 4 halo each side, 8 elements + 1 halo each side) in groupshared
// so every thread reads from shared memory instead of issuing 60 global buffer loads.
groupshared uint4 g_void_tile[16][10];
uint sky_tile_word(uint ry, uint tx, uint c) {
    const uint4 w = g_void_tile[ry][tx];
    return c == 0u ? w.x : (c == 1u ? w.y : (c == 2u ? w.z : w.w));
}
uint sky_tile_shift(uint ry, uint tx, uint c, int n) {
    const uint cur = sky_tile_word(ry, tx, c);
    if (n > 0) {
        const uint nxt = c < 3u ? sky_tile_word(ry, tx, c + 1u) : g_void_tile[ry][tx + 1u].x;
        return (cur >> (uint)n) | (nxt << (uint)(32 - n));
    }
    const uint prv = c > 0u ? sky_tile_word(ry, tx, c - 1u) : g_void_tile[ry][tx - 1u].w;
    return (cur << (uint)(-n)) | (prv >> (uint)(32 + n));
}
[numthreads(8, 8, 1)]
void CSSkyVoidOpen(uint3 id : SV_DispatchThreadID, uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID, uint gidx : SV_GroupIndex) {
    const uint me = sky_mask_stride();
    const uint base = sky_mask_base();
    const int gx0 = (int)(gid.x * 8u) - 1;
    const int gy0 = (int)(gid.y * 8u) - 4;
    const int h_lim = (int)rtsize.y;
    for (uint k = gidx; k < 160u; k += 64u) {
        const uint ry = k / 10u, rx = k % 10u;
        const int x = gx0 + (int)rx, y = gy0 + (int)ry;
        g_void_tile[ry][rx] = (x >= 0 && x < (int)me && y >= 0 && y < h_lim) ? asuint(skyout[base + (uint)y * me + (uint)x]) : uint4(0u, 0u, 0u, 0u);
    }
    GroupMemoryBarrierWithGroupSync();
    const int y = (int)id.y;
    if (id.x >= me || y < int(window.y) || y > int(window.w) - 1) return;
    const uint ry = gtid.y + 4u, tx = gtid.x + 1u;
    uint open[4] = {0u, 0u, 0u, 0u};
    [unroll] for (uint c = 0u; c < 4u; ++c) {
        const uint closed = (sky_tile_shift(ry, tx, c, 4) & sky_tile_shift(ry, tx, c, -4))
                          | (sky_tile_word(ry + 4u, tx, c) & sky_tile_word(ry - 4u, tx, c))
                          | (sky_tile_shift(ry + 3u, tx, c, 3) & sky_tile_shift(ry - 3u, tx, c, -3))
                          | (sky_tile_shift(ry - 3u, tx, c, 3) & sky_tile_shift(ry + 3u, tx, c, -3));
        open[c] = ~(sky_tile_word(ry, tx, c) | closed);
    }
    skyout[base + (uint(rtsize.y) + id.y) * me + id.x] = asfloat(uint4(open[0], open[1], open[2], open[3]));
}
)HLSL";
