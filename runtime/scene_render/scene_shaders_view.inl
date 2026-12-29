R"HLSL(
// ---- the hands of the first person (scene_viewmodel.inl, docs/viewmodels.md). This text goes into the heroes' shader before hero_lit,
// whose hooks HERO_* it fills, so the hands are lit by the same code and in the same colours as the figure the others see.
// view_look, rows: 0 dye (0 none: blue, 1 yellow, 2 red, 3 green), lamps, seconds, units of the world in one of the eye's
//                  1 light of the tip or the fuse: place, reach      2 its colour, strength
//                  3 blade at the guard, speed of the swing 0..1     4 blade at the point, where the glint is 0..1
//                  5 rim, contact, strength of the lamps, gain of what glows
//                  6 how many capsules: loose ones, right arm, left arm; -      7, 8 balls around the arms
//                  9.. lamps: place (units of the world, seen from the eye), range; colour, energy
//                  21.. capsules: end, radius; end, radius
Buffer<float4> view_look : register(t3);
static const uint kLamps = 9u, kCapsules = 21u;

float4 view_map(float4 map) {                     // the player's colour on what is his (`dyed` in tools/hero_studio/remaster/assemble.py)
    const uint who = uint(view_look[0].x + 0.5);
    const float3 c = map.rgb;
    [branch] if (who == 0u || map.a < 0.004) return float4(c, 1.0);
    const float3 tone = who == 1u ? float3(1.0, 0.74, 0.06) : who == 2u ? float3(0.86, 0.035, 0.05) : float3(0.05, 0.60, 0.09);
    const float top = max(c.r, max(c.g, c.b)), low = min(c.r, min(c.g, c.b));
    const float pale = pow(saturate(low / max(top, 0.02)), 1.4);
    const float level = pow(clamp(top / 0.86, 0.0, 1.2), who == 1u ? 0.85 : 1.0) * (who == 1u ? 1.18 : 0.98);
    return float4(lerp(c, saturate(tone * level * (1.0 - pale) + top * pale), map.a), 1.0);
}

// How much of the light around reaches a place between fingers, grip and forearm: every bone is a capsule that hides a part of the sky.
float view_hidden(float3 p, float3 n, uint first, uint count) {
    float open = 1.0;
    [loop] for (uint k = 0u; k < count; ++k) {
        const float4 a = view_look[kCapsules + 2u * (first + k)], b = view_look[kCapsules + 2u * (first + k) + 1u];
        const float3 ab = b.xyz - a.xyz, ap = p - a.xyz;
        const float t = saturate(dot(ap, ab) / max(dot(ab, ab), 1e-9)), r = lerp(a.w, b.w, t);
        const float3 d = ab * t - ap;
        const float l2 = max(dot(d, d), 1e-9), far_ = r * r / l2, share = min(far_, 1.0 / max(far_, 1e-6));     // inside it: its own skin, hardly
        open *= 1.0 - saturate(dot(n, d) * rsqrt(l2)) * share;
    }
    return open;
}
float view_contact(float3 p, float3 n) {
    const uint3 count = uint3(view_look[6].xyz + 0.5);
    float open = view_hidden(p, n, 0u, count.x);
    uint first = count.x;
    [loop] for (uint k = 0u; k < 2u; ++k) {
        const float4 ball = view_look[7u + k];
        const uint n_ = k == 0u ? count.y : count.z;
        const float3 d = p - ball.xyz;
        [branch] if (dot(d, d) < ball.w * ball.w) open *= view_hidden(p, n, first, n_);
        first += n_;
    }
    return lerp(1.0, max(open, 0.06), view_look[5].y);
}

struct ViewMatter { float3 P, N, S, V, matter, f0; float rough, metal, open, shade, nv, level; };
float3 view_lamp(ViewMatter m, float3 way, float3 colour, float wrap) {        // way: unit
    const float nl = dot(m.N, way), nh = saturate(dot(m.N, normalize(way + m.V)));
    const float3 F = fresnel(m.f0, saturate(dot(normalize(way + m.V), m.V)));
    return colour * (m.matter * saturate((nl + wrap) / (1.0 + wrap)) * m.open + F * ggx(nh, saturate(nl), m.nv, max(m.rough, 0.16)) * saturate(nl) * lerp(m.open, 1.0, 0.4));
}
float3 view_light(ViewMatter m) {
    float3 lit = 0.0;
    const float4 head = view_look[0], how = view_look[5];
    const uint lamps = uint(head.y + 0.5);
    // torches, fires and spells of the level. The hands are drawn small and near: measured in the world they are `head.w` times as far.
    [loop] for (uint k = 0u; k < lamps; ++k) {
        const float4 at = view_look[kLamps + 2u * k], c = view_look[kLamps + 2u * k + 1u];
        const float3 d = at.xyz - m.P * head.w;
        const float l2 = dot(d, d), q = saturate(1.0 - l2 / (at.w * at.w));
        [branch] if (q > 0.0) lit += view_lamp(m, d * rsqrt(max(l2, 1e-6)), c.rgb * (c.w * q * q / (1.0 + 6.0 * l2 / (at.w * at.w)) * how.z), 0.30);
    }
    const float4 tip = view_look[1], glow = view_look[2];
    [branch] if (glow.w > 0.0) {                  // the crystal, the spell in the palm or the fuse shines on hand and shaft
        const float3 d = tip.xyz - m.P;
        const float l2 = dot(d, d), q = l2 / (tip.w * tip.w);
        lit += view_lamp(m, d * rsqrt(max(l2, 1e-8)), glow.rgb * (glow.w / (1.0 + 7.0 * q + 9.0 * q * q)), 0.45);
    }
    // a thin edge of the cold air above, so that the hands stand out in a dark place too
    const float edge = 1.0 - saturate(dot(m.S, m.V)), e3 = edge * edge * edge;
    const float above = saturate(0.45 + 0.55 * dot(m.S, normalize(float3(0.42, 0.80, 0.42))));
    lit += how.x * e3 * above * m.open * lerp(m.matter + m.f0, float3(0.42, 0.50, 0.62), 0.35) * lerp(1.0, 0.20, smoothstep(0.08, 0.40, m.level));
    // a swung blade catches the light: a gleam that runs from the guard to the point
    const float4 a = view_look[3], b = view_look[4];
    [branch] if (a.w > 0.01 && m.metal > 0.15) {
        const float3 ab = b.xyz - a.xyz;
        const float t = dot(m.P - a.xyz, ab) / max(dot(ab, ab), 1e-8), x = (t - b.w) / 0.13;
        const float in_blade = smoothstep(-0.06, 0.04, t);
        lit += kKey * (a.w * m.metal * in_blade * (exp(-x * x) * 0.85 + 0.10) * lerp(0.35, 1.0, pow(saturate(1.0 - m.rough), 1.5)) * lerp(0.5, 1.0, m.shade));
    }
    return lit;
}
// The heroes keep their colours everywhere, as the arcade had it. The hands fill a third of the picture and have to stand in the room: a dark
// place dims them a little more and tints them a little more than the figure.
float3 view_room(float level, float3 hue) { return lerp(1.0, hue, 0.22) * lerp(0.68, 0.92, smoothstep(0.03, 0.30, level)); }
// Steel right before the eye. The heroes' shader treats it as half matt, which is right for a figure of 200 pixels and chalk up close. Here it
// mirrors: the dark ground and horizon, light from above, and a soft strip of the key light that runs over it when the weapon turns.
float3 view_steel(ViewMatter m, float3 paint, float3 key, float3 fill, float3 L) {
    const float3 R = reflect(-m.V, m.N);
    const float tall = dot(R, world_y.xyz), blur = clamp(m.rough, 0.12, 0.8);
    const float wide = 0.10 + 0.45 * blur;
    const float from = lerp(0.30, 1.0, smoothstep(-0.10 - wide, 0.10 + wide, tall)) * (1.0 + 0.55 * smoothstep(0.62 - wide, 0.72 + wide, tall));
    const float strip = smoothstep(0.90 - wide * 0.9, 0.97 + wide * 0.03, dot(R, L));
    const float edge = pow(1.0 - m.nv, 4.0);
    const float3 body = lerp(paint * 1.25, 0.55, edge * 0.6);
    const float3 air = hero_air(R, blur) * fill;
    return body * (air * from * 0.62 + key * strip * lerp(0.95, 0.45, blur) * m.shade) * lerp(m.open, 1.0, 0.15);
}
float3 view_glow(float3 c, float3 paint, float share, float3 n, float3 v) {    // crystals, runes, the end of the fuse: in the display's space
    const float beat = 1.0 + 0.10 * sin(view_look[0].z * 3.1) + 0.05 * sin(view_look[0].z * 7.7);
    const float inside = 0.72 + 0.55 * pow(saturate(dot(n, v)), 2.0);          // deeper stone shines more
    return lerp(c, max(c * 0.6, paint * (inside * beat)) + paint * paint * 0.45 * view_look[5].w, share * saturate(view_look[5].w));
}
// Skin and cloth in full light end below the brightness at which the picture's glow is strong: a hand that fills the screen would shine like a
// lamp. Steel, crystals and sparks may go over it.
float3 view_calm(float3 c, float share) {
    const float top = max(c.r, max(c.g, c.b)), over = max(top - 0.64, 0.0);
    return c * lerp(1.0, (min(top, 0.64) + 0.16 * (1.0 - exp(-over / 0.16))) / max(top, 1e-4), share);
}
#define HERO_MATTER(m) 24u
#define HERO_MAP(x) view_map(x)
#define HERO_CONTACT { const float near_ = view_contact(P, S); ao *= near_; shade *= lerp(1.0, near_, 0.35); }
#define HERO_LIGHT { ViewMatter q; q.P = P; q.N = N; q.S = S; q.V = V; q.matter = albedo * (1.0 - metal); q.f0 = f0; q.rough = rough; \
                     q.metal = metal; q.open = ao2; q.shade = shade; q.nv = nv; q.level = level; \
                     const float steel_ = smoothstep(0.12, 0.40, metal); if (steel_ > 0.0) lit = lerp(lit, view_steel(q, albedo, key, fill, L), steel_); \
                     lit += view_light(q); lit *= view_room(level, hue) * lerp(lerp(1.0, 0.74, smoothstep(0.10, 0.45, level)), 1.0, steel_); }
#define HERO_GLOW { c = view_calm(c, 1.0 - smoothstep(0.12, 0.40, metal)); const float own_ = tex1.Sample(s_ww, i.uv).a * (which == 4u ? 1.0 : 0.0); \
                    if (own_ > 0.01) { c = view_glow(c, map.rgb * i.lmg, own_, N, V); glow = max(glow, own_); } }
)HLSL"
