#pragma once
// HLSL of the living slime spawners (scene_slime_spawner.h / .inl). Spliced in front of shade_pixel together with
// "#define GDL_SLIME_SPAWNER 1" (scene_slime_spawner.inl ssp_source); the hook in scene_shaders.h calls ssp_shade.
//
// Everything is anchored in world space relative to the generator (its base centre and radius from the mesh box) and
// animated by one steady clock (the game time, jit.z, plus sspawn_n.y as an offline offset). Speeds are constants:
// nothing is re-estimated per frame, so no pattern can jump (the retired goo shading placed its noise at an estimated
// flow speed x total time).
//
// Draw constants: rtpad1 bits 24..25 variant (1 goo bowl, 2 shell / pod, 3 goo mound), 26..27 level (3 whole .. 1
// cracked), 28 debug view, 29..31 activity 0..7 (spawn timer counting). summon_origin = base centre (world), w = radius;
// summon_up = seconds since the last spawn, charge 0..1, seconds since the last hit, world y of the top.
// Frame constants: sspawn_n.x floor glows, .y clock offset, .z debug; sspawn[2k] = world base xyz, w = radius;
// sspawn[2k + 1] = glow rgb x strength, w = health.

namespace gdl::scene_render {

inline const char* const kSlimeSpawnerHlsl = R"HLSL(
// ---- living slime spawners (scene_slime_spawner_shaders.h)
static float3 g_ssp_n = float3(0.0, 0.0, 1.0);   // goo normal of the generator for the ray-traced G-buffer (PSRT), weight g_ssp_k
static float g_ssp_k = 0.0;
float ssp_hash(float2 p) { p = frac(p * float2(0.1031, 0.1030)); p += dot(p, p.yx + 33.33); return frac((p.x + p.y) * p.x); }
float ssp_noise(float2 p) {
    const float2 i0 = floor(p), f = frac(p), u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(ssp_hash(i0), ssp_hash(i0 + float2(1, 0)), u.x), lerp(ssp_hash(i0 + float2(0, 1)), ssp_hash(i0 + float2(1, 1)), u.x), u.y);
}
float ssp_fbm(float2 p) { return ssp_noise(p) * 0.6 + ssp_noise(p * 2.13 + 5.7) * 0.4; }
float3 ssp_world(VsOut i) {
    return float3(world_x.w + dot(world_x.xyz, i.vp.xyz), world_y.w + dot(world_y.xyz, i.vp.xyz), world_z.w + dot(world_z.xyz, i.vp.xyz));
}
float3 ssp_to_world(float3 v) { return float3(dot(world_x.xyz, v), dot(world_y.xyz, v), dot(world_z.xyz, v)); }
float3 ssp_to_view(float3 w) { return world_x.xyz * w.x + world_y.xyz * w.y + world_z.xyz * w.z; }
float ssp_clock() { return jit.z + sspawn_n.y; }
// green goo in the painted texel (bright, green over red and blue)
float ssp_goo(float3 b) { return smoothstep(0.03, 0.15, b.g - max(b.r, b.b)) * smoothstep(0.10, 0.30, b.g); }
// Voronoi crack lines (F2 - F1) on a 2D domain: 1 on a crack, 0 away; cells whose hash is above `amount` stay closed.
float ssp_cracks(float2 p, float amount) {
    const float2 c0 = floor(p);
    float f1 = 9.0, f2 = 9.0, open1 = 0.0;
    [unroll] for (int y = -1; y <= 1; ++y) [unroll] for (int x = -1; x <= 1; ++x) {
        const float2 c = c0 + float2(x, y);
        const float2 q = c + float2(ssp_hash(c), ssp_hash(c + 17.3)) * 0.8 + 0.1;
        const float d = length(q - p);
        if (d < f1) { f2 = f1; f1 = d; open1 = ssp_hash(c + 41.1); } else if (d < f2) f2 = d;
    }
    return (1.0 - smoothstep(0.0, 0.07, f2 - f1)) * step(open1, amount);
}

// The generator itself. c: shaded colour, base: albedo (also the ray-traced G-buffer albedo), nrm: view normal.
float3 ssp_shade(VsOut i, float3 c, inout float3 base, float3 nrm) {
    const uint bits = rtpad1 >> 24u;
    const uint variant = bits & 3u;
    if (variant == 0u || (flags & (F_PARTICLE | F_HOST_GLOW | F_WATER | F_SCREEN | F_EXACT))) return c;
    const uint level = max((bits >> 2u) & 3u, 1u);
    const float active = float((bits >> 5u) & 7u) / 7.0;
    if ((bits & 16u) != 0u) return variant == 1u ? float3(1, 0.1, 0.1) : variant == 2u ? float3(0.1, 0.3, 1) : float3(1, 1, 0.1);
    const float t = ssp_clock();
    const float3 wp = ssp_world(i);
    const float3 org = summon_origin.xyz;
    const float R = summon_origin.w;
    const float top = summon_up.w;
    const float3 rel = wp - org;
    const float2 q = rel.xz / R;                              // generator plane, -1..1 across
    const float seed = ssp_hash(org.xz * 0.37 + 3.1);
    const float health = level >= 3u ? 1.0 : level == 2u ? 0.80 : 0.50;   // = slime_spawner_health
    const float damage = 1.0 - health;
    const float3 V = normalize(-i.vp.xyz);
    float3 n0 = nrm;
    if (dot(n0, V) < 0.0) n0 = -n0;
    const float3 wn = normalize(ssp_to_world(n0));
    const float3 L = normalize(-light.xyz);
    const float lit = 0.45 + 0.55 * saturate(light.w);
    const float fogk = fog_share(i);
    const float goo = ssp_goo(base);
    const float lum = dot(base, float3(0.2126, 0.7152, 0.0722));
    // the heartbeat towards a spawn, the slow breathing, the spawn and the hit
    const float ch = summon_up.y;
    const float beats = 6.0 * (ch + ch * ch * ch);
    const float pw = 0.5 + 0.5 * cos(6.28318531 * beats);
    const float pulse = active * pw * pw * pw * pw;
    const float br0 = 0.5 + 0.5 * sin(t * 1.15 + seed * 6.2831853);
    const float breath = br0 * br0;
    const float sa = summon_up.x;
    const float spawn = sa < 1.4 ? smoothstep(0.0, 0.12, sa) * (1.0 - smoothstep(0.3, 1.4, sa)) : 0.0;
    const float hit = summon_up.z < 0.9 ? 1.0 - summon_up.z / 0.9 : 0.0;
    const float3 green = float3(0.40, 1.00, 0.12);
    float emit = 0.0;
    float3 col = c;
    const float hgt = saturate((top - wp.y) / max(top - org.y, 0.05));   // 0 at the top, 1 at the base
    // its size on the screen: small at the play camera -> fewer, bigger bubbles, broader gloss and a stronger glow (readable cues)
    const float px = R / max(length(fwidth(wp)), 1e-4);
    const float small = 1.0 - smoothstep(14.0, 60.0, px);

    // cracks of a damaged spawner (more with each lost level), glowing faintly from the goo inside
    float crack = 0.0;
    if (damage > 0.3) {                                        // level 1: the last stage before it breaks
        float2 cd = abs(wn.y) > 0.7 ? q * 1.8 : float2(atan2(rel.z, rel.x) * 1.1, rel.y / R * 1.8);
        cd += (float2(ssp_noise(cd * 3.1), ssp_noise(cd * 3.1 + 9.0)) - 0.5) * 0.35;   // jagged, not polygon-straight
        crack = ssp_cracks(cd + seed * 9.0, 0.55) * (1.0 - goo * 0.6);
    }

    if (variant == 1u) {
        // ---- goo bowl: the up-facing goo is a liquid surface
        const float liquid = goo * smoothstep(0.55, 0.85, wn.y) * (1.0 - smoothstep(0.80, 1.05, length(q)));
        const float side = 1.0 - liquid;
        if (liquid > 0.01) {
            // slow currents: the pattern turns about the bowl centre and drifts at constant rates
            const float ang = t * 0.10 + seed * 6.2831853;
            const float2 qr = float2(q.x * cos(ang) - q.y * sin(ang), q.x * sin(ang) + q.y * cos(ang));
            const float2 warp = float2(ssp_noise(qr * 2.1 + 3.0 + t * 0.045), ssp_noise(qr * 2.1 - 4.0 - t * 0.038));
            const float2 cp = qr * 3.2 + warp * 1.3;
            const float cur = ssp_fbm(cp);
            const float e = 0.06;
            const float gx = ssp_fbm(cp + float2(e, 0)) - cur, gz = ssp_fbm(cp + float2(0, e)) - cur;
            // the spawn bulge: the middle swells and a ring runs out to the rim
            const float dc = length(q);
            const float bulge = spawn * exp(-dc * dc * 5.0);
            const float ring = spawn * exp(-(((dc - sa * 0.9) / 0.10) * ((dc - sa * 0.9) / 0.10)));
            float3 nw = normalize(float3(-gx * 5.0 * (0.6 + 0.4 * health) + q.x * (bulge * 1.6 + ring * 0.8), 1.0,
                                         -gz * 5.0 * (0.6 + 0.4 * health) + q.y * (bulge * 1.6 + ring * 0.8)));
            // bubbles: one per cell, rising, swelling and popping with a tiny spray ring
            const float2 bq = q * lerp(2.6, 1.6, small) + seed * 7.0;
            const float2 cell = floor(bq), f = frac(bq) - 0.5;
            const float h1 = ssp_hash(cell), h2 = ssp_hash(cell + 7.7), h3 = ssp_hash(cell + 3.3);
            const float period = 2.4 + 2.6 * h1;
            const float ph = frac(t / period + h2);
            const float2 bc = (float2(h2, h3) - 0.5) * 0.30;
            const float bd = length(f - bc);
            const float brad = (0.14 + 0.16 * h3) * (1.0 + 0.35 * small) * smoothstep(0.0, 0.85, ph) * step(0.25 + damage * 0.5 - small * 0.25, h1 + 0.25);
            float bubble = 0.0, spray = 0.0, bring = 0.0;
            if (ph < 0.88) {
                bubble = 1.0 - smoothstep(brad * 0.82, brad, bd);
                bring = bubble * smoothstep(brad * 0.55, brad * 0.9, bd);                  // the thin skin at its edge
                if (bubble > 0.0) {
                    const float2 bn = (f - bc) / max(brad, 1e-3);
                    nw = normalize(lerp(nw, float3(bn.x, sqrt(saturate(1.0 - dot(bn, bn))), bn.y), bubble));
                }
            } else {
                const float k = (ph - 0.88) / 0.12;
                const float rr = brad * (1.0 + 1.6 * k);
                const float ringd = abs(bd - rr);
                const float a = atan2(f.y - bc.y, f.x - bc.x);
                const float dots = step(0.55, ssp_hash(float2(floor(a * 2.0 + 13.0), cell.x + cell.y)));
                spray = (1.0 - smoothstep(0.0, 0.035, ringd)) * (1.0 - k) * (0.5 + 0.5 * dots);
            }
            const float3 nv = normalize(ssp_to_view(nw));
            // depth tint: the middle is deep (dark, murky), the edge shallow (bright); currents stir the murk
            const float deep = saturate(1.0 - dc / 0.62) * (0.65 + 0.35 * health);         // the goo fills about 0.6 of the box radius
            const float3 shallow = lerp(base, green * 0.85, 0.35) * 1.15;
            const float3 murk = float3(0.07, 0.20, 0.04) + base * 0.25;
            float3 liq = lerp(shallow, murk, saturate(deep * 1.05 - 0.1 + (cur - 0.5) * 0.9));
            liq *= lit * (0.85 + 0.3 * saturate(dot(nv, L)));
            // gloss: a sharp highlight and a fresnel sheen of the surroundings
            const float3 H = normalize(L + V);
            const float3 Hg = normalize(normalize(ssp_to_view(float3(0.0, 1.0, 0.0)) + V * 0.7) + V);   // a soft glint the play camera always sees
            const float spec = pow(saturate(dot(nv, H)), lerp(110.0, 40.0, small)) * lerp(2.2, 1.6, small) + pow(saturate(dot(nv, H)), 18.0) * 0.12 +
                               pow(saturate(dot(nv, Hg)), lerp(60.0, 22.0, small)) * (0.25 + 0.35 * small);
            const float fres = 0.04 + 0.96 * pow(1.0 - saturate(dot(nv, V)), 5.0);
            liq = lerp(liq, fogc.rgb * 0.5 + 0.25, fres * 0.45) + spec * float3(0.92, 1.0, 0.85) * saturate(light.w + 0.4);
            liq = lerp(liq, liq * 0.55, bring * 0.6) + float3(0.75, 1.0, 0.6) * (bubble * (0.10 + 0.25 * small) + spray * 0.9);
            // glow from within: breathing, heartbeat, the spawn bulge
            const float glow = ((0.10 + 0.22 * breath + 0.55 * pulse) * health + bulge * 1.4 + ring * 0.8 + hit * 0.6) * (1.0 + 0.8 * small);
            liq += green * glow * (1.0 - deep * 0.5) * 0.55;
            emit = max(emit, saturate(glow * 0.8) * liquid);
            col = lerp(col, liq, liquid);
            base = lerp(base, lerp(shallow, murk, deep * 0.8), liquid * 0.8);
            g_ssp_n = nv; g_ssp_k = liquid * (1.0 - fogk);
        }
        if (side > 0.01) {
            // goo over the rim: drips down the outside (fixed columns round the bowl), the bead in each running down
            // only the outer wall (normal pointing away from the bowl axis); the inner wall above the goo stays clean
            const float outer = smoothstep(0.05, 0.35, dot(normalize(wn.xz + 1e-4), normalize(rel.xz + 1e-4))) * smoothstep(0.45, 0.1, wn.y);
            const float a = atan2(rel.z, rel.x) / 6.2831853 + 0.5;
            const float colu = a * 7.0 + seed * 3.0;
            const float dcell = floor(colu);
            const float dh = ssp_hash(float2(dcell, seed * 31.0));
            const float dlen = (0.35 + 0.65 * ssp_hash(float2(dcell + 3.0, 5.0))) * (0.5 + 0.5 * health) + spawn * 0.6;
            const float along = saturate(hgt / max(dlen, 0.05));
            const float width = (0.16 + 0.10 * dh) * (1.0 - 0.45 * along) + 0.10 * (1.0 - smoothstep(0.0, 0.25, hgt));   // a lip of goo along the rim
            const float xoff = abs(frac(colu) - 0.5 + (ssp_noise(float2(hgt * 5.0, dcell)) - 0.5) * 0.08);
            const float stream = step(0.25, dh) * (1.0 - smoothstep(width * 0.7, width, xoff)) * (1.0 - smoothstep(dlen * 0.85, dlen, hgt)) * outer;
            const float tip = (1.0 - smoothstep(0.0, 0.08, abs(hgt - dlen * 0.9))) * step(0.25, dh) * (1.0 - smoothstep(width * 1.0, width * 1.5, xoff)) * outer;
            const float bead_at = frac(t * (0.07 + 0.05 * dh) + dh) * dlen;
            const float bead = exp(-(((hgt - bead_at) / 0.05) * ((hgt - bead_at) / 0.05))) * stream;
            const float drip = saturate(stream + tip * 0.8);
            // the stained outside: wet, darker and green near the rim
            const float stain = (1.0 - smoothstep(0.0, 0.55, hgt)) * (0.55 + 0.45 * ssp_noise(float2(a * 40.0, hgt * 6.0) + seed * 5.0)) * (1.0 - goo) * outer;
            col = lerp(col, col * float3(0.62, 0.78, 0.48), stain * 0.6 * side);
            base = lerp(base, base * float3(0.62, 0.78, 0.48), stain * 0.6 * side);
            const float3 H = normalize(L + V);
            const float sheen = pow(saturate(dot(n0, H)), 60.0) * 0.6;
            const float3 dripc = (float3(0.22, 0.62, 0.08) + green * (0.12 + 0.15 * breath) * health) * lit + sheen + bead * float3(0.5, 0.8, 0.4);
            col = lerp(col, dripc, drip * 0.9 * side) + stain * sheen * 0.4 * side;
            base = lerp(base, float3(0.25, 0.6, 0.1), drip * 0.8 * side);
            emit = max(emit, drip * 0.25 * health);
        }
    } else {
        // ---- shell / pod (2) and goo mound (3): wet waxy skin, goo pooled in cracks and green patches, breathing glow
        const float3 H = normalize(L + V);
        const float ndh = saturate(dot(n0, H));
        const float fres = pow(1.0 - saturate(dot(n0, V)), 4.0);
        const float patch_ = saturate(goo * 1.4);
        // goo pooled in the dark creases inside the green patches (and in the cracks)
        const float crease = patch_ * saturate(1.0 - lum * 1.7);
        const float pool = saturate(crease * 1.6 + crack * 0.7);
        // wax: the dark skin gets a broad soft sheen plus a sharp wet highlight
        const float wax = (1.0 - patch_);
        col *= lerp(1.0, 0.86, wax);
        col += (pow(ndh, 48.0) * 0.55 + pow(ndh, 8.0) * 0.06 + fres * 0.10) * float3(0.95, 1.0, 0.9) * lit * wax;
        // breathing: the green shows the glow from inside, a slow wave travelling over the shell (fixed in world space)
        const float wave = 0.5 + 0.5 * sin(t * 1.15 + seed * 6.2831853 - rel.y / R * 2.2 + ssp_noise(q * 2.0 + seed * 3.0) * 2.0);
        const float glow = (((0.10 + 0.40 * wave * wave) * (0.4 + 0.6 * breath) + 0.6 * pulse) * health + spawn * 1.2 + hit * 0.7) * (1.0 + 0.7 * small);
        const float3 goo_lit = lerp(base, green * 0.8, 0.30) * lit * 1.1;
        col = lerp(col, goo_lit, patch_ * 0.55);
        col += green * glow * (patch_ * 0.45 + pool * 0.55) * 0.55 + float3(0.75, 1.0, 0.6) * pow(ndh, 90.0) * 1.6 * pool;
        // the spawn: the pod swells with light at its crown and the goo spills over (a short wet trickle on the sides)
        if (spawn > 0.0) {
            const float crown = 1.0 - smoothstep(0.0, 0.5, hgt);
            const float a = atan2(rel.z, rel.x) / 6.2831853 + 0.5;
            const float colu = a * 9.0;
            const float dh = ssp_hash(float2(floor(colu), seed * 13.0));
            const float run = (1.0 - smoothstep(0.06, 0.12, abs(frac(colu) - 0.5))) * step(0.45, dh) *
                              (1.0 - smoothstep(sa * 0.9, sa * 0.9 + 0.08, hgt));
            col += green * crown * spawn * 0.5;
            col = lerp(col, float3(0.25, 0.7, 0.1) * lit + pow(ndh, 40.0) * 0.5, run * spawn * 0.85);
            emit = max(emit, (crown + run) * spawn * 0.6);
        }
        emit = max(emit, saturate(glow * (patch_ * 0.5 + pool * 0.6)));
        base = lerp(base, base * 0.9, wax * 0.5);
    }
    // cracks: dark lines with goo light seeping from inside (dimmer as the spawner fails)
    if (crack > 0.0) {
        col = lerp(col, float3(0.02, 0.03, 0.01), crack * 0.75) + green * crack * (0.25 + 0.35 * breath) * health;
        base = lerp(base, float3(0.03, 0.05, 0.02), crack * 0.6);
    }
    // a hit: the goo flashes and the skin goes wet
    col += green * hit * 0.35 * goo;
    col = lerp(col, c, fogk * fogk);                            // thick fog keeps far spawners as the arcade drew them (light fog: still readable)
    g_summon_emit = max(g_summon_emit, emit * (1.0 - fogk));
    return col;
}

// The floor round the spawners near the view: a wet, irregular green-stained patch and their soft green light.
float3 ssp_floor(VsOut i, float3 c, inout float3 base, float3 nrm) {
    const uint count = (uint)sspawn_n.x;
    if (count == 0u || (flags & (F_PARTICLE | F_HOST_GLOW | F_WATER | F_SCREEN | F_EXACT))) return c;
    const float3 wp = ssp_world(i);
    const float3 V = normalize(-i.vp.xyz);
    float3 n0 = nrm;
    if (dot(n0, V) < 0.0) n0 = -n0;
    const float up = dot(world_y.xyz, n0);
    const bool own = (rtpad1 >> 24u) != 0u;                // the spawner mesh itself: light only
    float3 light_sum = float3(0, 0, 0);
    float stain = 0.0;
    [loop] for (uint k = 0u; k < count; ++k) {
        const float4 g = sspawn[2u * k];
        const float3 d = wp - g.xyz;
        const float dh = length(d.xz) / g.w;
        if (dh > 3.0 || d.y < -g.w * 1.5 || d.y > g.w * 3.0) continue;
        const float4 gc = sspawn[2u * k + 1u];
        const float fall = saturate(1.0 - dh / 3.0);
        light_sum += gc.rgb * (fall * fall / (1.0 + dh * dh * 1.5)) * (0.35 + 0.65 * saturate(up));
        if (!own && up > 0.6 && abs(d.y) < g.w * 0.5) {
            const float wob = (ssp_noise(wp.xz * (1.6 / g.w) + g.xz) - 0.5) * 0.9 + (ssp_noise(wp.xz * (4.3 / g.w)) - 0.5) * 0.35;
            stain = max(stain, (1.0 - smoothstep(1.15, 1.75, dh + wob)) * (0.55 + 0.45 * gc.w));
        }
    }
    const float fogk = fog_share(i);
    if (stain > 0.0) {
        const float3 wet = float3(0.50, 0.66, 0.36);
        c = lerp(c, c * wet, stain * 0.7);
        base = lerp(base, base * wet, stain * 0.7);
        const float3 H = normalize(normalize(-light.xyz) + V);
        c += pow(saturate(dot(n0, H)), 70.0) * 0.45 * stain * float3(0.85, 1.0, 0.8) * (1.0 - fogk);
    }
    c += (base * 0.55 + 0.03) * light_sum * (1.0 - fogk);
    return c;
}
)HLSL";

} // namespace gdl::scene_render
