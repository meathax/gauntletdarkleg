#pragma once
// HLSL of the explosions (docs/scene_render.md, "Explosions"); compiled by explosion_fx.h behind kFxShader, whose constants and
// helpers it uses (projection, scene depth, fog, lights). Entry points: VSCard / PSCard / PSCardMask (the filmed fire and smoke),
// VSPuff / PSPuff / PSPuffMask (what a burning piece leaves behind it), VSSpark / PSSpark / PSSparkMask, VSDust / PSDust (dust the pressure wave lifts off the ground), VSFlash / PSFlash.
// Everything is premultiplied: colour adds, alpha covers.

namespace gdl::scene_render {

inline const char* const kBlastShader = R"HLSL(
struct Card {                     // one film on a card that faces the viewer
    float4 c;                     // view-space centre, half size (world units)
    float4 ax;                    // card right in view space; +1, or -1 for a mirrored film
    float4 ay;                    // card up in view space; opacity
    float4 a, b;                  // the film frame before and after now: card centre above the frame's centre, half size (world units), cell, motion
    float4 k;                     // how far between the two, film, seed, hue (0 petrol, 1 acid, 2 cold)
    float4 smoke;                 // colour, cover
    float4 heat;                  // gain of the fire, texel level of detail, fireball radius, 1: detail noise
    float4 cool;                  // brightness below which it no longer glows, light of the fire on its soot, lit side of the smoke, its shadow side
};
struct Blast {                    // the rest of a blast, in world space
    float4 pos;                   // where it went off, fireball radius
    float4 prm;                   // age (s), height of the ground (-1e9 unknown), hue, blade of the shutter (s)
    float4 spark;                 // speed, life, size, brightness
    float4 dust;                  // radius of the front, its width, strength, height
    float4 flash;                 // strength, radius, -, -
    uint4 seed;
};
struct Puff {                     // a lick of flame or a wisp of smoke behind a burning piece, in view space
    float4 p;                     // centre, radius
    float4 k;                     // heat 1 .. 0 (then smoke), cover, seed, hue
    float4 v;                     // the way it is drawn out, -
};
StructuredBuffer<Card> cards : register(t6);
StructuredBuffer<Blast> blasts : register(t7);
Texture2DArray<float2> film_fire : register(t8);
Texture2DArray<float4> film_light : register(t9);
Texture2DArray<float2> film_back : register(t10);
Texture2DArray<float2> film_motion : register(t11);
StructuredBuffer<Puff> puffs : register(t12);
SamplerState film_smp : register(s5);
cbuffer Which : register(b2) { uint4 which; };     // blast, cells across a film sheet, first puff

// ---------------------------------------------------------------- burning gas
// how the fire of a film looks: x = brightness of the film, 0 .. 1.9
float3 blast_ramp(float x, float hue) {
    static const float at[8] = {0.0, 0.08, 0.22, 0.42, 0.65, 0.90, 1.25, 1.70};
    static const float3 petrol[8] = {float3(0, 0, 0), float3(0.10, 0.012, 0.002), float3(0.42, 0.060, 0.008), float3(0.86, 0.230, 0.025),
                                     float3(1.0, 0.480, 0.075), float3(1.0, 0.720, 0.230), float3(1.0, 0.900, 0.560), float3(1.0, 0.965, 0.800)};
    static const float3 acid[8] = {float3(0, 0, 0), float3(0.010, 0.050, 0.004), float3(0.040, 0.230, 0.018), float3(0.130, 0.520, 0.045),
                                   float3(0.330, 0.800, 0.100), float3(0.620, 0.970, 0.260), float3(0.840, 1.0, 0.560), float3(0.950, 1.0, 0.820)};
    static const float3 cold[8] = {float3(0, 0, 0), float3(0.006, 0.020, 0.080), float3(0.020, 0.090, 0.340), float3(0.060, 0.280, 0.760),
                                   float3(0.190, 0.560, 1.0), float3(0.450, 0.800, 1.0), float3(0.740, 0.930, 1.0), float3(0.920, 0.985, 1.0)};
    float3 c = 0;
    [unroll] for (int i = 1; i < 8; ++i) {
        const float t = saturate((x - at[i - 1]) / (at[i] - at[i - 1]));
        const float3 p = hue < 0.5 ? petrol[i] - petrol[i - 1] : hue < 1.5 ? acid[i] - acid[i - 1] : cold[i] - cold[i - 1];
        c += p * t;
    }
    return c;
}

struct CVs {
    float4 pos : SV_Position;
    float2 q : TEXCOORD0;
    nointerpolation uint id : TEXCOORD1;
    nointerpolation float key : TEXCOORD2;      // share of the key light that reaches the cloud
};
static const float2 card_oct[8] = {float2(-1, -0.6), float2(-0.6, -1), float2(0.6, -1), float2(1, -0.6), float2(1, 0.6), float2(0.6, 1), float2(-0.6, 1), float2(-1, 0.6)};

CVs VSCard(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    CVs o;
    const Card c = cards[iid];
    const uint t = vid / 3u, v = vid % 3u;
    o.q = card_oct[v == 0u ? 0u : t + v];
    float3 p = c.c.xyz + c.ax.xyz * (o.q.x * c.c.w) + c.ay.xyz * (o.q.y * c.c.w);
    o.pos = fx_project(p);
    o.id = iid;
    o.key = key_visibility(c.c.xyz, c.heat.z);
    return o;
}

float3 film_at(float2 p, float cell, float slice, float margin) {
    const float2 u = clamp(float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5), margin, 1.0 - margin);
    const float grid = float(which.y);
    return float3((float2(fmod(cell, grid), floor(cell / grid)) + u) / grid, slice);
}
float film_in(float2 p) { return max(abs(p.x), abs(p.y)) < 1.0 ? 1.0 : 0.0; }

// light from direction d (card axes, towards the light) on the smoke: which side it comes from decides which film is read
float film_lit(float3 d, float4 l, float back) {
    const float3 w = d * d;
    // no film for light from below: the sides and the front stand in for it
    return w.x * (d.x > 0.0 ? l.y : l.x) + w.y * (d.y > 0.0 ? l.z : 0.5 * min(l.x, l.y) + 0.3 * l.w) + w.z * (d.z > 0.0 ? l.w : back);
}

float4 card_color(CVs i) {
    const Card c = cards[i.id];
    const float f = c.k.x, slice = c.k.y, lod = c.heat.y;
    const float3 P = c.c.xyz + c.ax.xyz * (i.q.x * c.c.w) + c.ay.xyz * (i.q.y * c.c.w);
    // The place on the card in world units, then in each frame's own cell: the frames differ in size and height, the cloud does not
    const float2 w = float2(i.q.x * c.ax.w, i.q.y) * c.c.w;
    const float2 qa = float2(w.x, w.y + c.a.x) / c.a.y, qb = float2(w.x, w.y + c.b.x) / c.b.y;
    const float2 mv = (film_motion.SampleLevel(film_smp, film_at(qa, c.a.z, slice, 0.004), max(lod - 2.0, 0.0)) * 2.0 - 1.0) * c.a.w;
    float2 pa = qa - mv * f, pb = qb + mv * ((1.0 - f) * c.a.y / c.b.y);
    // finer than the film: the picture is pulled about a little by a noise that travels with the gas
    float2 d1 = 0;
    float lanes = 1.0;                          // 0 in the lanes of soot that run through the fire
    [branch] if (c.heat.w > 0.5) {
        const float s = 9.0 / c.heat.z;
        const float2 na = (w - mv * (f * c.a.y)) * s + c.k.z * 37.0, nb = (w + mv * ((1.0 - f) * c.a.y)) * s + c.k.z * 37.0;
        const float2 ga = float2(vnoise(na * 2.3), vnoise(na * 2.3 + 19.7)) + 0.55 * float2(vnoise(na * 5.1 + 3.1), vnoise(na * 5.1 + 41.3));
        const float2 gb = float2(vnoise(nb * 2.3), vnoise(nb * 2.3 + 19.7)) + 0.55 * float2(vnoise(nb * 5.1 + 3.1), vnoise(nb * 5.1 + 41.3));
        d1 = (lerp(ga, gb, f) - 0.775) * (0.020 * c.heat.z);
        const float r1 = lerp(abs(2.0 * vnoise(na * 1.15 + ga * 0.55) - 1.0), abs(2.0 * vnoise(nb * 1.15 + gb * 0.55) - 1.0), f);
        const float r2 = lerp(abs(2.0 * vnoise(na * 2.7 + ga * 1.1 + 7.7) - 1.0), abs(2.0 * vnoise(nb * 2.7 + gb * 1.1 + 7.7) - 1.0), f);
        const float r3 = lerp(vnoise(na * 6.5 + ga * 0.55), vnoise(nb * 6.5 + gb * 0.55), f);
        lanes = 0.55 * smoothstep(0.0, 0.42, r1) + 0.30 * smoothstep(0.0, 0.5, r2) + 0.15 * r3;
    }
    pa += d1 / c.a.y; pb += d1 / c.b.y;
    const float ia = film_in(pa), ib = film_in(pb);
    const float2 fa = film_fire.SampleLevel(film_smp, film_at(pa, c.a.z, slice, 0.003), lod) * ia;
    const float2 fb = film_fire.SampleLevel(film_smp, film_at(pb, c.b.z, slice, 0.003), lod) * ib;
    float a = lerp(fa.x, fb.x, f);
    float e = lerp(exp2(5.0 * fa.y) - 1.0, exp2(5.0 * fb.y) - 1.0, f) * (1.0 / 16.0);
    if (max(a, e) < 0.004) discard;
    [branch] if (c.heat.w > 0.5) { e *= lerp(0.30, 1.28, lanes); a = saturate(a - (1.0 - lanes) * 1.1 * a * (1.0 - a)); }
    // the outside cools first, and only the heart is ever white
    const float outer = smoothstep(0.10, 0.75, length(lerp(pa, pb, f)));
    e = max(e * c.heat.x * lerp(1.0, 0.62, outer) - c.cool.x * (0.7 + 0.6 * outer), 0.0);
    // what the fire inside throws on the soot round it
    float3 inner = 0;
    [branch] if (c.cool.y > 0.02) {
        const float ga = film_fire.SampleLevel(film_smp, film_at(pa, c.a.z, slice, 0.02), lod + 4.0).y * ia, gb = film_fire.SampleLevel(film_smp, film_at(pb, c.b.z, slice, 0.02), lod + 4.0).y * ib;
        inner = blast_ramp(max(lerp(exp2(5.0 * ga) - 1.0, exp2(5.0 * gb) - 1.0, f) * (1.0 / 16.0) * c.heat.x - 0.5 * c.cool.x, 0.0), c.k.w) * c.cool.y;
    }
    const float lod2 = max(lod - 1.0, 0.0);
    const float4 lit = lerp(film_light.SampleLevel(film_smp, film_at(pa, c.a.z, slice, 0.005), lod2), film_light.SampleLevel(film_smp, film_at(pb, c.b.z, slice, 0.005), lod2), f);
    const float2 bk = lerp(film_back.SampleLevel(film_smp, film_at(pa, c.a.z, slice, 0.005), lod2), film_back.SampleLevel(film_smp, film_at(pb, c.b.z, slice, 0.005), lod2), f);

    // where the gas begins along this line of sight; what stands in front of it hides it, what stands in it is hidden in part
    const float R = c.heat.z, deep = (bk.y * 2.0 - 1.0) * 1.3 * lerp(c.a.y, c.b.y, f);
    const float zq = max(P.z * (1.0 - deep / max(length(P), 1e-3)), scr.z);
    const float gap = scene_z_pixel(uint2(i.pos.xy)) - zq;
    float soft = saturate(gap / (0.30 * R) + 0.10);
    soft *= soft * (3.0 - 2.0 * soft);
    a *= soft * c.ay.w; e *= soft * c.ay.w;
    if (max(a, e) < 0.004) discard;
    a = saturate(1.0 - pow(max(1.0 - a, 0.004), c.smoke.w));  // the film cannot tell thick from thicker: thinning must open that too

    // smoke under the light of the scene
    const float3 n = cross(c.ax.xyz, c.ay.xyz) * -1.0;      // towards the viewer
    const float3 sun = -normalize(light.xyz + 1e-6);
    const float key = shadeg.x * light.w * (1.0 / 255.0) * amb.w * i.key;
    // contrast: a thick cloud is dark on the side away from the light, whatever the room's own light is
    const float4 lc = lit * sqrt(lit) * c.cool.z;
    const float bc = bk.x * sqrt(bk.x) * c.cool.z;
    float3 L = amb.rgb * (0.55 * lc.z + 0.25 * lc.w + 0.25 * (lc.x + lc.y) + 0.12 * c.cool.w);
    L += float3(1.0, 0.96, 0.9) * (1.6 * key * film_lit(float3(dot(sun, c.ax.xyz) * c.ax.w, dot(sun, c.ay.xyz), dot(sun, n)), lc, bc));
    const float3 G = P * (zq / max(P.z, 1e-3));
    [loop] for (uint k = 0; k < 16u; ++k) {
        const float4 pr = lights[k * 2], ci = lights[k * 2 + 1];
        if (pr.w <= 0.0) break;
        const float3 d = pr.xyz - G;
        const float dist = length(d);
        float att = saturate(1.0 - dist / pr.w);
        att *= att * smoothstep(0.8 * R, 1.7 * R, length(pr.xyz - c.c.xyz));      // the blast's own light is in the film already
        if (att < 0.002) continue;
        const float3 u = d / max(dist, 1e-3);
        const float3 tone = lerp(dot(ci.rgb, float3(0.35, 0.45, 0.20)).xxx, ci.rgb, 0.45);       // soot is grey: a coloured lamp hardly dyes it
        L += tone * (ci.w * att * 0.9 * film_lit(float3(dot(u, c.ax.xyz) * c.ax.w, dot(u, c.ay.xyz), dot(u, n)), lc, bc));
    }
    L += storm.z * float3(0.3, 0.4, 0.55) + inner;
    L *= 1.0 / (1.0 + 0.55 * max(L.r, max(L.g, L.b)));       // soot stays dark next to a lamp, and keeps its shape
    const float3 fire = blast_ramp(e, c.k.w);
    const float fog = fog_amount(max(zq, 1.0));
    float3 col = c.smoke.rgb * L * (a * (1.0 - 0.8 * max(fire.r, max(fire.g, fire.b))));
    col = lerp(col, fogc.rgb * a, fog) + fire * (1.0 - fog);
    return float4(col, a);
}
float4 PSCard(CVs i) : SV_Target0 { return card_color(i); }
float4 PSCardMask(CVs i) : SV_Target0 {
    const float4 c = card_color(i);
    return float4(saturate(max(c.a * 1.5, max(c.r, max(c.g, c.b)))), 0, 0, 0);
}

// ---------------------------------------------------------------- sparks and burning crumbs
// Thrown with v against the air (k per second) and the pull of the ground (g): the way after s seconds
float3 fly(float3 v, float k, float g, float s) {
    const float e = (1.0 - exp(-k * s)) / k;
    return float3(v.x * e, (v.y + g / k) * e - g / k * s, v.z * e);
}
float3 fly_speed(float3 v, float k, float g, float s) {
    const float e = exp(-k * s);
    return float3(v.x * e, (v.y + g / k) * e - g / k, v.z * e);
}
// when it is `drop` under its start again; `far` when it is not by then
float fly_lands(float3 v, float k, float g, float drop, float far) {
    if (fly(v, k, g, far).y > -drop) return far * 1.001;
    float lo = 0.0, hi = far;
    [unroll] for (int i = 0; i < 9; ++i) { const float m = 0.5 * (lo + hi); if (fly(v, k, g, m).y > -drop) lo = m; else hi = m; }
    // the way up crosses no floor, so the first crossing is the only one
    return hi;
}
struct SVs {
    float4 pos : SV_Position;
    float2 q : TEXCOORD0;                       // across and along (to the head), in half widths
    float z : TEXCOORD1;
    nointerpolation float4 col : TEXCOORD2;
};
static const float2 spark_quad[6] = {float2(-1, -1), float2(-1, 1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(1, -1)};

struct Track { float3 p0, v0, p1, v1, p2; float k, g, t1, t2; };
float3 track_at(Track t, float s) {
    if (s < t.t1) return t.p0 + fly(t.v0, t.k, t.g, s);
    if (s < t.t1 + t.t2) return t.p1 + fly(t.v1, t.k, t.g, s - t.t1);
    return t.p2;
}

SVs VSSpark(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    SVs o;
    o.pos = float4(2, 2, 2, 1); o.q = 0; o.z = 1; o.col = 0;
    const Blast b = blasts[which.x];
    uint s = b.seed.x ^ (iid * 2654435761u + 977u);
    [unroll] for (int warm = 0; warm < 2; ++warm) s = pcg(s);
    const float R = b.pos.w, r0 = rnd(s), r1 = rnd(s), r2 = rnd(s), r3 = rnd(s), r4 = rnd(s), r5 = rnd(s);
    const bool crumb = r0 > 0.80;               // a burning piece, not a spark
    float life = b.spark.y * (crumb ? 0.75 + 1.05 * r1 : 0.16 + 0.80 * r1 * r1);
    const float start = crumb ? 0.0 : 0.05 * r2 * r2;
    const float age = b.prm.x - start;
    if (age <= 0.0 || age >= life) return o;
    // Most follow one of a few jets, the rest go anywhere above the ground
    float3 dir;
    {
        const float a = 6.2831853 * r3, up = lerp(0.02, 0.98, pow(r4, 1.35));
        dir = float3(cos(a) * sqrt(1.0 - up * up), up, sin(a) * sqrt(1.0 - up * up));
        if (r5 < 0.62) {
            uint js = pcg(b.seed.x * 31u + uint(r5 * 12.0) * 7919u);
            const float ja = 6.2831853 * rnd(js), ju = 0.10 + 0.75 * rnd(js), jr = 0.10 + 0.16 * rnd(js);
            dir = normalize(float3(cos(ja) * sqrt(1.0 - ju * ju), ju, sin(ja) * sqrt(1.0 - ju * ju)) + (dir * 2.0 - float3(0, 1, 0)) * jr);
        }
    }
    const float push = rnd(s);
    Track t;
    t.k = crumb ? 0.9 + 0.7 * r2 : 4.4 + 3.4 * r2;
    t.g = crumb ? 19.0 : 13.0;
    const float speed = b.spark.x * (crumb ? 6.0 + 12.0 * push : 20.0 + 78.0 * push * push);      // the fastest run ahead of the fire
    t.v0 = dir * speed;
    t.p0 = b.pos.xyz + dir * (R * (0.10 + 0.22 * rnd(s)));
    const bool floored = b.prm.y > -1.0e8;
    if (floored) t.p0.y = max(t.p0.y, b.prm.y + 0.10);
    t.t1 = life * 1.01; t.t2 = 0.0; t.p1 = t.p0; t.v1 = 0; t.p2 = t.p0;
    if (floored) {
        t.t1 = fly_lands(t.v0, t.k, t.g, t.p0.y - b.prm.y - 0.03, life);
        if (t.t1 < life) {
            t.p1 = t.p0 + fly(t.v0, t.k, t.g, t.t1);
            const float3 vi = fly_speed(t.v0, t.k, t.g, t.t1);
            const float turn = (rnd(s) - 0.5) * 1.5, keep = 0.30 + 0.35 * rnd(s);
            t.v1 = float3(vi.x * cos(turn) - vi.z * sin(turn), 0, vi.x * sin(turn) + vi.z * cos(turn)) * keep;
            t.v1.y = max(-vi.y * (0.22 + 0.30 * rnd(s)), 0.4);
            t.t2 = fly_lands(t.v1, t.k, t.g, 0.0005, 1.2);
            t.p2 = t.p1 + fly(t.v1, t.k, t.g, t.t2);
            t.p2.y = t.p1.y;
        }
    }
    // the streak: where it was while the shutter was open; never round the corner of a bounce
    const float arc = age < t.t1 ? 0.0 : age < t.t1 + t.t2 ? t.t1 : t.t1 + t.t2;
    const float3 now = to_view(track_at(t, age)), was = to_view(track_at(t, max(age - b.prm.w, arc)));
    if (now.z < scr.z * 1.5 || was.z < scr.z * 1.5) return o;
    const float px = abs(vproj.y) * (tgt.y / scr.y);          // pixels a unit is high at distance 1
    const float u = age / life;
    const float thick = frac(r4 * 7.31 + r2 * 3.7);           // many thin ones, a few thick
    const float size = b.spark.z * (crumb ? 0.026 + 0.060 * thick * thick : 0.011 + 0.024 * thick * thick * thick) * (1.0 - 0.45 * u);
    const float2 q = spark_quad[vid];
    const float3 v = q.y > 0.0 ? now : was;
    const float wide = max(size, 0.75 * v.z / px);            // never thinner than a pixel and a half: it gets fainter instead
    float2 along = now.xy / now.z - was.xy / was.z;
    const float len = length(along);
    along = len > 1e-6 ? along / len : float2(0, 1);
    const float3 p = v + float3((along * q.y + float2(-along.y, along.x) * q.x) * wide, 0);
    o.pos = fx_project(p);
    const float reach = 0.5 * len * v.z / wide;               // half the stroke without its round ends, in half widths
    o.q = float2(q.x, q.y * (reach + 1.0)); o.z = v.z;
    // white hot, then yellow, then a red point that goes out
    const float cool = pow(1.0 - u, crumb ? 0.8 : 1.25);
    const float wink = crumb ? 0.80 + 0.20 * sin(age * (23.0 + 30.0 * r2) + 40.0 * r3) : 0.75 + 0.25 * sin(age * (60.0 + 90.0 * r2) + 40.0 * r3);
    float3 col = blast_ramp(0.16 + (crumb ? 1.0 : 1.45) * cool, b.prm.z);
    // a streak spreads the light of its point along its length
    const float spread = lerp(1.0, saturate(2.2 * wide / max(len * v.z + wide, 1e-4)), 0.45);
    o.col = float4(col * (b.spark.w * wink * spread * min(1.0, size / wide * 1.35) * smoothstep(0.0, 0.12, 1.0 - u)), reach);
    return o;
}
float4 spark_color(SVs i) {
    const float gap = scene_z_pixel(uint2(i.pos.xy)) - i.z;
    if (gap < -0.02) discard;
    const float reach = i.col.w, past = max(abs(i.q.y) - reach, 0.0), d2 = i.q.x * i.q.x + past * past;
    if (d2 >= 1.0) discard;
    const float body = (1.0 - d2) * (1.0 - d2) * (1.0 + 0.9 * (1.0 - d2));
    const float head = saturate((i.q.y / (reach + 1.0)) * 0.5 + 0.5);          // the tail is the dimmer end
    return float4(i.col.rgb * (body * lerp(0.22, 1.0, head * head) * (1.0 - fog_amount(max(i.z, 1.0)))), 0);
}
float4 PSSpark(SVs i) : SV_Target0 { return spark_color(i); }
float4 PSSparkMask(SVs i) : SV_Target0 { const float4 c = spark_color(i); return float4(saturate(max(c.r, max(c.g, c.b))), 0, 0, 0); }

// ---------------------------------------------------------------- burning pieces
struct LickVs { float4 pos : SV_Position; float2 q : TEXCOORD0; float z : TEXCOORD1; nointerpolation float4 k : TEXCOORD2; nointerpolation float r : TEXCOORD3; };
LickVs VSPuff(uint vid : SV_VertexID, uint iid : SV_InstanceID) {
    LickVs o;
    const Puff p = puffs[which.z + iid];
    const float len = length(p.v.xy);
    const float2 along = len > 1e-4 ? p.v.xy / len : float2(0, 1);
    o.q = quad_pos[vid]; o.k = p.k; o.r = p.p.w; o.z = p.p.z;
    const float2 d = along * (o.q.y * (p.p.w + len)) + float2(along.y, -along.x) * (o.q.x * p.p.w);
    o.pos = p.p.z < scr.z * 1.5 ? float4(2, 2, 2, 1) : fx_project(p.p.xyz + float3(d, 0));
    return o;
}
float4 puff_color(LickVs i) {
    const float L2 = dot(i.q, i.q);
    if (L2 >= 1.0) discard;
    const float2 w = i.q * float2(1.5, 1.0) + i.k.z * 61.0;
    const float n = 0.62 * vnoise(w * 1.7) + 0.38 * vnoise(w * 4.3 + 7.7);
    const float heat = saturate(i.k.x);
    // the lick closes in from its rim as it burns out
    const float body = saturate((1.0 - L2) * 1.35 - n * lerp(1.25, 0.70, heat));
    const float soft = saturate((scene_z_pixel(uint2(i.pos.xy)) - i.z) / (i.r * 0.7) + 0.35);
    const float a = saturate(body * 2.2) * i.k.y * soft;
    if (a < 0.004) discard;
    const float3 fire = blast_ramp(body * 1.5 * heat * heat + 0.35 * body * heat, i.k.w) * soft;
    const float3 smoke = float3(0.075, 0.068, 0.062) * min(amb.rgb * 1.3 + 0.12, 1.0);
    const float fog = fog_amount(max(i.z, 1.0));
    return float4(lerp(smoke * a, fogc.rgb * a, fog) + fire * (1.0 - fog), a);
}
float4 PSPuff(LickVs i) : SV_Target0 { return puff_color(i); }
float4 PSPuffMask(LickVs i) : SV_Target0 { const float4 c = puff_color(i); return float4(saturate(max(c.a, max(c.r, c.g))), 0, 0, 0); }

// ---------------------------------------------------------------- dust off the ground
// A flat box round the front of the pressure wave. The picture's depth says where the ground is, so the ring climbs steps and
// breaks at an edge; two thin sheets above it give the dust a little height.
struct DVs2 { float4 pos : SV_Position; };
DVs2 VSDust(uint vid : SV_VertexID) {
    DVs2 o;
    const Blast b = blasts[which.x];
    const uint c = cube_idx[vid];
    const float3 s = float3((c & 1u) ? 1.0 : -1.0, (c & 4u) ? 1.0 : 0.0, (c & 2u) ? 1.0 : -1.0);
    const float reach = b.dust.x + 2.0 * b.dust.y;
    float3 v = to_view(float3(b.pos.x + s.x * reach, b.prm.y - 1.2 + s.y * (1.2 + b.dust.w * 2.0), b.pos.z + s.z * reach));
    v.z = max(v.z, scr.z * 0.5);
    o.pos = fx_project(v);
    return o;
}
float4 PSDust(DVs2 i) : SV_Target0 {
    const Blast b = blasts[which.x];
    const float3 up = upv.xyz, xx = dir_to_view(float3(1, 0, 0)), zz = dir_to_view(float3(0, 0, 1));
    const float3 c = to_view(float3(b.pos.x, b.prm.y, b.pos.z)), scene = decal_view_pos(int2(i.pos.xy));
    float a = 0.0;
    float3 at = scene;
    [unroll] for (int k = 0; k < 3; ++k) {
        const float h = b.dust.w * (0.15 + 0.55 * float(k));
        const float3 ray = scene / max(length(scene), 1e-3);
        const float down = dot(ray, up);
        if (abs(down) < 0.03) continue;
        const float s = (dot(c, up) + h) / down;
        // the sheet, or the ground itself where it stands higher
        const float3 p = s > 0.0 && s < length(scene) ? ray * s : scene;
        const float3 rel = p - c;
        const float lift = dot(scene - c, up);
        if (lift > 1.4 || lift < -1.0) continue;
        const float2 g = float2(dot(rel, xx), dot(rel, zz));
        const float r = length(g), ang = atan2(g.y, g.x);
        // torn into tongues that point away from the blast
        const float n = vnoise(float2(ang * 9.0 + b.seed.y % 97u, r * 0.55)) * 0.6 + vnoise(float2(ang * 31.0 + b.seed.y % 89u, r * 1.3)) * 0.4;
        const float x = (r - b.dust.x - (n - 0.5) * b.dust.y * 1.6) / b.dust.y;
        const float body = x > 0.0 ? saturate(1.0 - x) : exp(-x * x * 0.55);
        a += body * smoothstep(0.22, 0.75, n) * (k == 0 ? 0.55 : k == 1 ? 0.40 : 0.22);
        if (k == 1) at = p;
    }
    a = saturate(a) * b.dust.z;
    if (a < 0.004) discard;
    const float3 L = min(lighting(at, up, 0.6, 1.0), 1.0);
    const float3 col = lerp(float3(0.36, 0.31, 0.25) * L, fogc.rgb, fog_amount(max(at.z, 1.0)));
    return float4(col * a, a);
}

// ---------------------------------------------------------------- the first instant
struct FVs { float4 pos : SV_Position; float2 q : TEXCOORD0; float z : TEXCOORD1; };
FVs VSFlash(uint vid : SV_VertexID) {
    FVs o;
    const Blast b = blasts[which.x];
    const float3 v = to_view(b.pos.xyz);
    o.q = quad_pos[vid]; o.z = v.z;
    o.pos = v.z < scr.z * 2.0 ? float4(2, 2, 2, 1) : fx_project(v + float3(o.q * b.flash.y, 0));
    return o;
}
float4 PSFlash(FVs i) : SV_Target0 {
    const Blast b = blasts[which.x];
    const float r2 = dot(i.q, i.q);
    if (r2 >= 1.0) discard;
    const float soft = saturate((scene_z_pixel(uint2(i.pos.xy)) - i.z) / b.pos.w + 1.0);
    // ragged: some gouts reach further than the rest
    const float r = sqrt(r2);
    const float2 way = i.q / max(r, 1e-4) * 2.6 + (b.seed.y & 255u) * 0.37;
    const float far_ = 0.62 * vnoise(way) + 0.38 * vnoise(way * 2.9 + 5.3), x = r2 * lerp(2.6, 0.55, far_);
    const float heart = exp(-34.0 * x), glow = (1.15 * heart + 0.20 * exp(-6.0 * r2)) * (1.0 - r2) * b.flash.x * soft;
    return float4(blast_ramp(0.55 + 0.85 * heart, b.prm.z) * glow * (1.0 - fog_amount(max(i.z, 1.0))), 0);
}
)HLSL";

} // namespace gdl::scene_render
