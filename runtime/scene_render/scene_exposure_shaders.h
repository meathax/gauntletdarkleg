#pragma once
// HLSL of the auto exposure option (`auto_exposure`, docs/NEXTGEN_OPTIONS_exposure.md). Compiled on its own by
// scene_exposure.h; nothing here is part of the scene shader, so the picture with the option off is untouched.
//
// Where the light is: the scene target is R8G8B8A8_UNORM and holds what the arcade frame buffer held, display-referred
// codes before the DAC table of the delivery. There is no scene-referred buffer anywhere in the renderer or the
// presenter. So this stage makes its own: code -> DAC table -> display value -> gamma 2.2 -> display-linear light (for
// the bright pass of the bloom with headroom given back to clipped highlights). Metering, exposure, the glow and the
// tone curve work on that light; the result goes back through the inverse of the same two steps into the 8-bit target, before the 2D
// draws (HUD, text, menus), which therefore never see any of it.

namespace gdl::scene_render {

inline const char kExposureHlsl[] = R"HLSL(
cbuffer ExposureCB : register(b0) {
    float4 xp_window;   // 3D window in target pixels: left, top, right, bottom
    float4 xp_size;     // target width, height, 1 / width, 1 / height
    float4 xp_meter;    // dt (s), 1 = adopt the metered exposure at once (cut, level load), low / high percentile
    float4 xp_range;    // lowest and highest exposure (stops), log2 of the key luminance, share that is compensated
    float4 xp_adapt;    // time constant (s) towards a brighter / a darker exposure, flash step (stops), flash hold (s)
    float4 xp_curve;    // toe strength, toe pivot (display-linear light), share of light above white that spills into the other channels,
                        // share of the glow withheld over light that is already bright (art-light2: painted halos)
    float4 xp_bloom;    // bloom strength (0 = none), threshold, half width of its knee, share of unsaturated light that glows
    float4 xp_misc;     // dither (8-bit steps), highlight headroom, manual bias (stops), weight of the picture's corners
    float4 xp_cinema;   // x: enhanced gameplay strength, zero for arcade
};
cbuffer ExposureMode : register(b1) {
    uint xp_unused;
    float2 xp_axis;     // blur pass: direction
    float xp_step;      // blur pass: scale of the tap spacing
};
Texture2D xp_colour : register(t0);              // the 3D picture so far, one sample per pixel, before the DAC table
Texture2D xp_glow : register(t1);                // blurred bright pass, a quarter of the size, exposed linear light
StructuredBuffer<uint> xp_state : register(t2);  // [0] exposure in stops (float bits), see CSExposureMeter
RWStructuredBuffer<uint> xp_state_rw : register(u0);
// per channel 256 entries each: [0..767] scene code -> display-linear light (DAC table of the delivery, then gamma 2.2),
// [768..1535] display value (0..255) -> scene code 0..1 (inverse of the DAC table)
StructuredBuffer<float> xp_table : register(t3);
SamplerState xp_linear : register(s0);

static const uint kXpMagic = 0x31505845u;        // "EXP1": the state was written by this pass

float xp_max3(float3 v) { return max(v.r, max(v.g, v.b)); }
float xp_min3(float3 v) { return min(v.r, min(v.g, v.b)); }

// ---- scene code <-> display-linear light (1 = display white). The two tables are built on the CPU from the DAC table of
// the delivery (gamma1() of the scene shader) and its exact inverse, so that a value that is not changed comes back as
// the code it was.
float xp_fwd1(int ch, int i) { return xp_table[ch * 256 + i]; }
float xp_inv1(int ch, int i) { return xp_table[768 + ch * 256 + i]; }
float xp_light1(float c, int ch) {               // a filtered code
    const float v = saturate(c) * 255.0, i = min(floor(v), 254.0);
    return lerp(xp_fwd1(ch, (int)i), xp_fwd1(ch, (int)i + 1), v - i);
}
float3 xp_light(float3 c) { return float3(xp_light1(c.r, 0), xp_light1(c.g, 1), xp_light1(c.b, 2)); }
float3 xp_light_exact(float3 c) {                // a code as stored (Load)
    const int3 i = int3(saturate(c) * 255.0 + 0.5);
    return float3(xp_fwd1(0, i.r), xp_fwd1(1, i.g), xp_fwd1(2, i.b));
}
// with headroom above white for what the 8-bit picture clipped: a colour at the top of its range was brighter than
// white by an unknown amount, so it is taken as up to (1 + xp_misc.y) times as bright (bright pass of the bloom only)
float3 xp_headroom(float3 l) {
    const float h = smoothstep(0.61, 1.0, xp_max3(l));
    return l * (1.0 + xp_misc.y * h * h);
}
float xp_code1(float l, int ch) {
    const float v = pow(saturate(l), 1.0 / 2.2) * 255.0, i = min(floor(v), 254.0);
    return lerp(xp_inv1(ch, (int)i), xp_inv1(ch, (int)i + 1), v - i);
}
float3 xp_encode(float3 l) { return float3(xp_code1(l.r, 0), xp_code1(l.g, 1), xp_code1(l.b, 2)); }
float xp_exposure() { return exp2(asfloat(xp_state[0])); }

// ---- tone curve on display-linear light
// The source is display-referred: its white is the brightest thing the art could paint. So exposure is not a plain
// factor (that would push every authored highlight into clipping) but the curve g(x) = e x / (1 + (e - 1) x): slope e at
// black, so shadows and mid-tones take the whole exposure, and g(1) = 1, a filmic shoulder for e > 1 and its mirror
// (deeper mid-tones under a kept white) for e < 1. Light above white (the glow) continues with the slope at white.
// e = 1 is the identity, exactly. Half of it acts per channel (a lifted colour moves a little towards white), half on
// the largest channel alone (the hue is kept). The toe x (1 - s exp(-x / t)) then deepens the darkest values only and
// is x itself a little above t (s = 0: no toe), and what the glow pushed above white spills into the other channels,
// so a strong glow turns white-hot instead of clipping to a flat primary.
float3 xp_gain3(float3 x, float e) {
    const float3 below = e * x / (1.0 + (e - 1.0) * min(x, 1.0)), above = 1.0 + (x - 1.0) / e;
    return float3(x.r <= 1.0 ? below.r : above.r, x.g <= 1.0 ? below.g : above.g, x.b <= 1.0 ? below.b : above.b);
}
float3 xp_tone(float3 x, float e) {
    const float m = xp_max3(x);
    float3 y = lerp(x * (xp_gain3(m.xxx, e).r / max(m, 1e-6)), xp_gain3(x, e), 0.5);
    y *= 1.0 - xp_curve.x * exp(-xp_max3(y) / max(xp_curve.y, 1e-4));
    const float3 over = max(y - 1.0, 0.0);
    return y + (over.r + over.g + over.b - over) * xp_curve.z;
}

// ---- bloom from real intensities: what exceeds display white after exposure glows, saturated light fully (fire,
// lava, runes, magic), white light by the share xp_bloom.w (snow and sunlit stone do not turn into fog). x: exposed
// light with the highlight headroom of xp_headroom.
float xp_bloom_weight(float3 x) {
    const float peak = xp_max3(x);
    const float saturation = (peak - xp_min3(x)) / max(peak, 1e-4);
    return smoothstep(xp_bloom.y - xp_bloom.z, xp_bloom.y + xp_bloom.z, peak) * lerp(xp_bloom.w, 1.0, smoothstep(0.20, 0.55, saturation));
}

float4 VSExposure(uint id : SV_VertexID) : SV_Position {
    const float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

// ---- metering and adaptation, one dispatch of one group
// A 64 x 40 grid over the 3D window (the HUD strip and the 2D layer are not in it; the 2D draws come after this pass),
// four bilinear taps per cell, weighted towards the centre of the playfield, into a histogram of log2 luminance over
// 12 stops below white. The metered value is the mean of the population between two percentiles of the pixels that
// are not black: the dark half (unlit corners, the void, the cleared HUD band) does not lift the exposure, and the
// brightest few per cent (a spell blast, a lava pool) do not pull it down.
// xp_state: [0] exposure now, [1] the exposure being approached, [2] seconds a sudden change has lasted, [3] metered
// log2 luminance, [4] metered target, [5] magic, [6] lit share of the grid, [7] frames since the last reset.
#define XP_BINS 64
#define XP_GRID_W 64
#define XP_GRID_H 40
#define XP_STOPS 12.0
groupshared uint g_hist[XP_BINS];
[numthreads(32, 20, 1)]
void CSExposureMeter(uint3 gtid : SV_GroupThreadID, uint tid : SV_GroupIndex) {
    if (tid < XP_BINS) g_hist[tid] = 0;
    GroupMemoryBarrierWithGroupSync();
    const float2 origin = xp_window.xy, span = xp_window.zw - xp_window.xy;
    [unroll] for (uint cy = 0; cy < 2; ++cy) {
        [unroll] for (uint cx = 0; cx < 2; ++cx) {
            const float2 cell = float2(gtid.x + cx * 32u, gtid.y + cy * 20u);
            float y = 0.0;
            [unroll] for (uint k = 0; k < 4; ++k) {
                const float2 o = float2((k & 1) ? 0.75 : 0.25, (k & 2) ? 0.75 : 0.25);
                const float2 p = origin + (cell + o) / float2(XP_GRID_W, XP_GRID_H) * span;
                y += dot(xp_light(xp_colour.SampleLevel(xp_linear, p * xp_size.zw, 0).rgb), float3(0.2126, 0.7152, 0.0722));
            }
            y *= 0.25;
            const float2 q = (cell + 0.5) / float2(XP_GRID_W, XP_GRID_H) * 2.0 - 1.0;
            const float weight = max(exp(-1.2 * dot(q, q)), xp_misc.w);
            const float stops = log2(max(y, 1e-6));
            const uint bin = stops <= -XP_STOPS ? 0u : (uint)clamp(1.0 + (stops + XP_STOPS) / XP_STOPS * (XP_BINS - 1), 1.0, XP_BINS - 1.0);
            InterlockedAdd(g_hist[bin], (uint)(weight * 255.0 + 0.5));
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (tid != 0) return;

    uint lit = 0;
    for (uint b = 1; b < XP_BINS; ++b) lit += g_hist[b];
    const uint all = lit + g_hist[0];
    const bool valid = xp_state_rw[5] == kXpMagic && xp_meter.y < 0.5;
    float ev = asfloat(xp_state_rw[0]), goal = asfloat(xp_state_rw[1]), held = asfloat(xp_state_rw[2]);
    float metered = valid ? asfloat(xp_state_rw[3]) : xp_range.z;
    const bool seen = lit * 50u >= all && lit > 0u;      // at least 2 % of the grid shows something
    if (seen) {
        const float lo = lit * xp_meter.z, hi = lit * xp_meter.w;
        float acc = 0.0, sum = 0.0, wsum = 0.0;
        for (uint i = 1; i < XP_BINS; ++i) {
            const float a0 = acc, a1 = acc + g_hist[i];
            const float part = max(min(a1, hi) - max(a0, lo), 0.0);
            sum += part * (-XP_STOPS + (i - 0.5) * XP_STOPS / (XP_BINS - 1));
            wsum += part;
            acc = a1;
        }
        metered = sum / max(wsum, 1e-3);
    }
    // [art-light] raw: the target before the ev_min / ev_max clamp. The effect guard judges the size of a jump on it: near a
    // limit the clamp shrank a 0.34-stop magic burst to 0.18, under the 0.3-stop step, so the exposure followed every burst
    // by up to 0.17 stops (lesson 65661). Whether a change brings the picture nearer to the exposure in use stays a test on
    // the clamped values (the exposure itself is clamped).
    float raw = xp_range.w * (xp_range.z - metered) + xp_misc.z;
    float target = clamp(raw, xp_range.x, xp_range.y);
    float goal_raw = asfloat(xp_state_rw[8]);
    if (!valid) {
        ev = goal = target;
        goal_raw = raw;
        held = 0.0;
    } else {
        if (!seen) { target = goal; raw = goal_raw; }     // a black picture (fade, loading): keep the exposure
        // A sudden change of the picture that is not a cut is an effect of the game (a spell blast, a screen flash, the
        // world dimmed for a second or two under a magic attack): it must last xp_adapt.w seconds before the exposure
        // follows it, or the picture would breathe against the effect. Slow changes are followed at once, and so is a
        // change that brings the target nearer to the exposure in use (the effect ending).
        if (abs(raw - goal_raw) > xp_adapt.z && abs(target - ev) >= abs(goal - ev)) {
            held += xp_meter.x;
            if (held >= xp_adapt.w) { goal = target; goal_raw = raw; held = 0.0; }
        } else {
            goal = target;
            goal_raw = raw;
            held = 0.0;
        }
        const float tau = goal > ev ? xp_adapt.x : xp_adapt.y;
        ev += (goal - ev) * (1.0 - exp(-xp_meter.x / max(tau, 1e-3)));
    }
    xp_state_rw[0] = asuint(ev);
    xp_state_rw[1] = asuint(goal);
    xp_state_rw[2] = asuint(held);
    xp_state_rw[8] = asuint(goal_raw);
    xp_state_rw[3] = asuint(metered);
    xp_state_rw[4] = asuint(target);
    xp_state_rw[6] = asuint(all ? (float)lit / (float)all : 0.0);
    xp_state_rw[7] = valid ? xp_state_rw[7] + 1u : 0u;
    xp_state_rw[5] = kXpMagic;
}

// ---- bright pass: 4 x 4 target pixels per texel (four bilinear taps, each the mean of a 2 x 2 block)
float4 PSExposureBright(float4 pos : SV_Position) : SV_Target0 {
    const float e = xp_exposure();
    const float2 base = pos.xy * 4.0 - 2.0;
    float3 s = 0;
    [unroll] for (uint k = 0; k < 4; ++k) {
        const float2 p = base + float2((k & 1) ? 3.0 : 1.0, (k & 2) ? 3.0 : 1.0);
        const float3 l = xp_headroom(xp_light(xp_colour.SampleLevel(xp_linear, p * xp_size.zw, 0).rgb));
        s += l * xp_bloom_weight(l * e);         // kept in unexposed light: the tone pass exposes it with the picture
    }
    return float4(min(s * 0.25, 16.0), 1.0);
}

// ---- separable blur of the glow: 13-tap Gaussian from 7 bilinear taps (sigma about 3 texels x xp_step); the passes
// after the first widen the spacing, so the glow keeps its size relative to the picture at 1440p and 4K
float4 PSExposureBlur(float4 pos : SV_Position) : SV_Target0 {
    static const float w[7] = {0.1964, 0.2969, 0.0945, 0.0104, 0.2969, 0.0945, 0.0104};
    static const float o[7] = {0.0, 1.4118, 3.2941, 5.1765, -1.4118, -3.2941, -5.1765};
    uint width, height;
    xp_glow.GetDimensions(width, height);
    const float2 size = float2(width, height);
    float3 s = 0;
    [unroll] for (uint k = 0; k < 7; ++k) s += w[k] * xp_glow.SampleLevel(xp_linear, (pos.xy + xp_axis * o[k] * xp_step) / size, 0).rgb;
    return float4(s / (0.1964 + 2.0 * (0.2969 + 0.0945 + 0.0104)), 1.0);
}

// ---- exposure, glow, tone curve, back to the code of the scene target
float xp_noise(float2 p) { return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715)))); }
// XP_MODE (compiled three times): 0 the result as scene code; a multisampled target reads the resolved copy here, so the
// samples of an edge take the change as 1 a ratio (blend: destination * source * 2) and 2 the glow as a difference
// (additive) instead of one value for all of them.
#ifndef XP_MODE
#define XP_MODE 0
#endif
// Work in display-linear light before the DAC inverse. Use the same curve
// for the resolved picture and both MSAA blend terms.
float3 xp_finish(float3 x, float e, float2 pixel) {
    float3 y = xp_tone(x, e);
    if (xp_cinema.x > 0.0) {
        const float peak = xp_max3(y);
        const float2 uv = (pixel - xp_window.xy) / max(xp_window.zw - xp_window.xy, 1.0);
        const float2 q = uv * 2.0 - 1.0;
        const float edge = smoothstep(0.22, 1.82, dot(q, q));
        const float shadows = 1.0 - smoothstep(0.035, 0.43, peak);
        const float warm = saturate((y.r - y.b) / max(peak, 0.01));
        // Preserve black, saturated magic and specular cores. Keep a little
        // steel blue in the shade and amber around practical light sources.
        const float neutral = min(y.r, min(y.g, y.b)) / max(peak, 0.01);
        const float3 split = float3(-0.28, -0.08, 0.24) * (neutral * shadows)
                           + float3(0.13, -0.045, -0.21) * (warm * (1.0 - shadows));
        y *= 1.0 + xp_cinema.x * (split - (0.41 * edge + 0.20 * shadows) * (1.0 - smoothstep(0.40, 0.96, peak)));
        // Smooth shoulder, scaled by peak channel to avoid hue changes.
        const float m = xp_max3(y);
        const float excess = max(m - 0.62, 0.0);
        y *= 1.0 - xp_cinema.x * (excess * excess / ((1.65 + excess) * max(m, 0.001)));
    }
    return xp_encode(y);
}
float4 PSExposureTone(float4 pos : SV_Position) : SV_Target0 {
    const float3 c = xp_colour.Load(int3(pos.xy, 0)).rgb;
    const float e = xp_exposure();
    const float3 x = xp_light_exact(c);
    float3 glow = 0;
    if (xp_bloom.x > 0.0) {
        glow = xp_glow.SampleLevel(xp_linear, pos.xy * xp_size.zw, 0).rgb * xp_bloom.x;
        // on the emitter itself most of it is withheld, so a field of lava keeps its texture
        glow *= 1.0 - 0.8 * xp_bloom_weight(xp_headroom(x) * e);
        // [art-light2] and over light that is already bright the share xp_curve.w: a torch or lamp card paints its own halo (a
        // fake bloom), and the glow stacked on it turned the flame into a glowing ball (forest-d3: halo 174 arcade, 238 with the
        // glow). The glow now spreads over the dark around the flame; the painted halo keeps about its arcade level.
        glow *= 1.0 - xp_curve.w * smoothstep(0.12, 0.55, xp_max3(x) * e);
    }
#if XP_MODE == 1
    return float4(saturate(xp_finish(x, e, pos.xy) / max(c, 0.5 / 255.0) * 0.5), 1.0);
#elif XP_MODE == 2
    return float4(max(xp_finish(x + glow, e, pos.xy) - xp_finish(x, e, pos.xy), 0.0), 0.0);
#else
    float3 lit = xp_finish(x + glow, e, pos.xy);
    // the 8-bit steps of the source are stretched where the exposure lifts or deepens: a fixed, screen-locked triangular
    // dither of under one step hides the banding that would show in smooth fog and sky (none at exposure 1)
    lit += (xp_noise(pos.xy) + xp_noise(pos.xy + 17.31) - 1.0) * xp_misc.x * saturate((max(e, 1.0 / e) - 1.0) * 3.0) / 255.0;
    return float4(lit, 1.0);
#endif
}
)HLSL";

} // namespace gdl::scene_render
