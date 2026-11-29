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
//                    so every MSAA sample keeps its own coverage.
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
};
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
float sky_vnoise(float3 p) {
    const float3 i = floor(p), f = p - i, u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(lerp(sky_hash3(i), sky_hash3(i + float3(1, 0, 0)), u.x), lerp(sky_hash3(i + float3(0, 1, 0)), sky_hash3(i + float3(1, 1, 0)), u.x), u.y),
                lerp(lerp(sky_hash3(i + float3(0, 0, 1)), sky_hash3(i + float3(1, 0, 1)), u.x), lerp(sky_hash3(i + float3(0, 1, 1)), sky_hash3(i + float3(1, 1, 1)), u.x), u.y), u.z);
}
float sky_mie_phase(float c, float g) {                   // Cornette-Shanks, normalised so that the peak is finite
    const float g2 = g * g;
    return 1.5 * (1.0 - g2) / (2.0 + g2) * (1.0 + c * c) / pow(abs(1.0 + g2 - 2.0 * g * c), 1.5) * 0.0796;
}
// ray of a sky pixel. Test hook (GDL_SCENE_SKY_PANORAMA = v, dbg.x): the view is turned so that the sun / moon sits at the centre of
// the picture, then lifted by v - 1 (panorama captures of the authored sky; the gameplay camera looks down)
float3 sky_ray(float2 p) {
    float3 d = sky_to_world_dir(sky_view_dir(p));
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
}
// The authored sun or moon of the realm (body.x: 0 sun, 1 moon) in the direction of the game light: soft disc with a limb, a
// corona (sun) or a wide cold halo (moon); the moon carries faint maria and a phase.
float3 sky_body(float3 d, float cs) {
    const float disc = smoothstep(body.z, body.y, cs);
    float3 col;
    if (body.x > 0.5) {
        const float3 u = normalize(cross(sun.xyz, float3(0, 1, 0))), v = cross(sun.xyz, u);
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
float4 sky_aerial(float3 vp, out float3 transmittance) {
    const float3 cam = sky_camera();
    const float3 dw = float3(dot(v2w[0].xyz, vp), dot(v2w[1].xyz, vp), dot(v2w[2].xyz, vp));
    const float dist = length(dw);
    const float3 d = dw / max(dist, 1e-4);
    const float len = max(dist - haze_tint.w, 0.0);                       // no haze inside the playfield
    const float h0 = (cam.y + d.y * min(dist, haze_tint.w)) - haze.z;      // height where the haze starts, above the floor
    // screen.w = 1 / ref
    const float fw0 = len / (len + 2.0 / screen.w);
    const float far_weight = fw0 * fw0;                                    // squared: the edge of the arena stays clear, the far backdrop takes the haze
    const float odA = (1.0 - fogp.x) * sky_layer_od(h0, d.y, len, 0.4 * screen.w);
    float odG = fogp.x * sky_layer_od(h0, d.y, len, haze.y);
    if (len > 0.0) {
        if (fogp.z > 0.0) {                                                // banks: world-space noise at the middle of the fogged path, drifting slowly
            const float3 pm = cam + d * (haze_tint.w + 0.5 * len);
            const float n = sky_vnoise(float3(pm.x, pm.y * 1.7, pm.z) * (1.3 * screen.w) + float3(frame.z * 0.035, 0.0, frame.z * 0.02));
            odG *= lerp(1.0 - fogp.z, 1.0 + fogp.z, n);
        }
        if (fogp.w > 0.0) odG *= smoothstep(0.35 * fogp.w, 0.95 * fogp.w, vp.z);   // the froxel volume owns the near field
    }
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
            acc += tr * a * (amb * (0.62 + 0.30 * h) + sun_col.rgb * exp(-occ * 2.6) * phase * 0.90 * lerp(0.35, 1.0, saturate(sun.w)));   // sun.w: how much sunlight the realm lets through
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

float4 PSSkyAerial(float4 pos : SV_Position) : SV_Target0 {
    if (!in_window(pos.xy)) discard;
    const int2 px = int2(pos.xy);
    const float dz = scene_depth(px);
#ifdef SKY_PANORAMA
    if (true) {
#else
    if (dz <= 0.0) {
#endif
        // nothing opaque here: the sky of the level on open realms, once measured. Drawn after the opaque scene, not after
        // the clear: art blended over the clear colour before this point (K1's lake and treeline fringe) keeps the arcade's
        // black behind it; translucent draws that follow blend over the sky. By default only above the horizon (flags.y = 0.5:
        // no art is painted there, so no black clear colour is part of the picture); the background sky option fills every empty pixel.
        const float3 d = sky_ray(pos.xy);
#ifdef SKY_PANORAMA
        const float a = 1.0;
#else
        if (flags.y < 0.25 || skylut[16].x < 0.02 || skylut[16].z < 0.5) discard;
        const float a = flags.y > 0.75 ? 1.0 : smoothstep(0.0, 0.12, d.y);
        if (a <= 0.0) discard;
#endif
        float3 c = sky_colour(d, true) + sky_dither(pos.xy) * backdrop.w;
        float4 cl = float4(0, 0, 0, 1);
        if (hcl.x > 0.5 && d.y > 0.03) {
#ifdef SKY_CLOUD_HALF
            if (dbg.y > 0.5) { float2 cs; cl = sky_cloud_up(pos.xy, sky_hdist(d), cs); }
#else
            if (frame.w > 1.5) cl = sky_hclouds(sky_camera(), d, pos.xy, 5);
#endif
        }
        return float4((c * cl.a + cl.rgb) * a, a);
    }
    const float3 vd = sky_view_dir(pos.xy);
    const float z = screen.z / dz;
    const float3 vp = vd * z;
    float3 T;
    float4 air = sky_aerial(vp, T);
    {
        // haze never darkens or bleaches a surface much: in-scatter of another brightness fades out
        const float3 c0 = colour_tex.Load(int3(px, 0)).rgb;
        const float op = 1.0 - air.a;
        const float3 h = air.rgb / max(op, 1e-4);
        const float lh = dot(h, float3(0.2126, 0.7152, 0.0722)), lc = dot(c0, float3(0.2126, 0.7152, 0.0722));
        // symmetric: full haze only where its brightness matches the surface; dark painted silhouettes (treelines, the dark
        // base of a sky dome) and bright highlights keep their value and only take the hue, so the art's structure survives
        const float s = lerp(1.0, min(lh, lc) / max(max(lh, lc), 1e-3), 0.85);
        air = float4(air.rgb * s, 1.0 - op * s);
    }
    const float3 dw = float3(dot(v2w[0].xyz, vp), dot(v2w[1].xyz, vp), dot(v2w[2].xyz, vp));
    const float dist = length(dw);
    // ---- backdrop: far, magnified art (sky domes, cloud seas, terrain cards): edge-aware smoothing of its blocky
    // bilinear magnification and 8-bit banding. Joint bilateral on colour (range) and depth (so that a near silhouette
    // never bleeds into the far art).
    const float wb = smoothstep(backdrop.x, backdrop.y, dist) * flags.z;
    float3 filtered = 0;
    float w = 0.0;
    if (wb > 0.01) {
        const float3 c0 = colour_tex.Load(int3(px, 0)).rgb;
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
    float4 cl = float4(0, 0, 0, 1);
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
    float3 src = (filtered * w * air.a * shade + air.rgb) * cl.a + cl.rgb;
    const float keep = (1.0 - w) * tg;
    if (keep > 0.9985 && max(src.r, max(src.g, src.b)) < 0.0015) discard;
    src += sky_dither(pos.xy) * backdrop.w * saturate((1.0 - keep) * 8.0);
#ifdef SKY_DEBUG_VIEW
    return float4(1.0 - air.a, w, 1.0 - cl.a, 1.0);   // r haze opacity, g backdrop filter weight, b cloud opacity
#endif
    return float4(src, 1.0 - keep);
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
void CSSkyMeasure(uint tid : SV_GroupIndex) {
    if (tid < 16) { g_sum[tid][0] = 0; g_sum[tid][1] = 0; g_sum[tid][2] = 0; g_sum[tid][3] = 0; }
    if (tid < 4) g_lit[tid] = 0;
    if (tid < 6) g_stat[tid] = 0;
    GroupMemoryBarrierWithGroupSync();
    const uint gw = 96, gh = 54;
    for (uint s = tid; s < gw * gh; s += 256) {
        const float2 uv = (float2(s % gw, s / gw) + 0.5) / float2(gw, gh);
        const float2 p = lerp(window.xy, window.zw, uv);
        const int2 px = int2(p);
        const float dz = scene_depth(px);
        if (dz <= 0.0) {
            if (sky_ray(p).y > 0.02) InterlockedAdd(g_stat[5], 1);      // empty pixel above the horizon: the sky is on screen
            continue;
        }
        InterlockedAdd(g_stat[0], 1);
        const float3 vp = sky_view_dir(p) * (screen.z / dz);
        const float3 dw = float3(dot(v2w[0].xyz, vp), dot(v2w[1].xyz, vp), dot(v2w[2].xyz, vp));
        const float dist = length(dw);
        if (dist < backdrop.x) continue;
        InterlockedAdd(g_stat[1], 1);
        const float mu = dw.y / dist;
        if (mu > 0.02) InterlockedAdd(g_stat[2], 1);
        if (mu < -0.1) {                                     // far art below the horizon: height of the void surface (x 4, signed)
            InterlockedAdd(g_stat[3], 1);
            InterlockedAdd(g_stat[4], asuint((int)clamp((sky_camera().y + dw.y) * 4.0, -2.0e6, 2.0e6)));
        }
        const float x = sign(mu) * sqrt(abs(mu));
        const uint bin = (uint)clamp(round((x + 1.0) * 7.5), 0.0, 15.0);
        const float3 c = saturate(colour_tex.Load(int3(px, 0)).rgb);
        InterlockedAdd(g_sum[bin][0], (uint)(c.r * 1023.0 + 0.5));
        InterlockedAdd(g_sum[bin][1], (uint)(c.g * 1023.0 + 0.5));
        InterlockedAdd(g_sum[bin][2], (uint)(c.b * 1023.0 + 0.5));
        InterlockedAdd(g_sum[bin][3], 1);
        const float l = dot(c, float3(0.2126, 0.7152, 0.0722));
        const float wl = l * l;
        InterlockedAdd(g_lit[0], (uint)(c.r * wl * 4095.0 + 0.5));
        InterlockedAdd(g_lit[1], (uint)(c.g * wl * 4095.0 + 0.5));
        InterlockedAdd(g_lit[2], (uint)(c.b * wl * 4095.0 + 0.5));
        InterlockedAdd(g_lit[3], (uint)(wl * 4095.0 + 0.5));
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
    const float a = sky_reset || skyout[16].z < 0.5 ? 1.0 : 0.12;
    [unroll] for (int k = 0; k < 16; ++k) skyout[k] = float4(lerp(skyout[k].rgb, u[k].rgb, a), 1.0);
    const float had_void = skyout[16].w;
    skyout[16] = float4(lerp(skyout[16].xy, stat.xy, a), 1.0, had_void);
    // lit band of the backdrop: the luminance-squared weighted mean of the far art (its glowing horizon, sunlit cloud tops,
    // bright dunes): the colour that scattered light takes, brighter than the art average
    const float3 band = g_lit[3] > 0 ? float3(g_lit[0], g_lit[1], g_lit[2]) / (float)g_lit[3] : u[8].rgb;
    // void surface height (world y): the mean height of the far art below the horizon; .w of entry 16 says it is known
    const bool has_void = g_stat[3] >= 32;
    const float void_y = has_void ? (float)asint(g_stat[4]) / (4.0 * g_stat[3]) : skyout[17].w;
    skyout[17] = float4(lerp(skyout[17].rgb, band, a), had_void > 0.5 || !has_void ? lerp(skyout[17].w, void_y, a) : void_y);
    skyout[16].w = (has_void || had_void > 0.5) ? 1.0 : 0.0;
}
)HLSL";
