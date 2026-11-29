// HLSL for gdl_upscale_test (compiled at start with D3DCompile, shader model 5.1).
#pragma once

static const char* kSceneHlsl = R"HLSL(
#pragma pack_matrix(row_major)
cbuffer Frame : register(b0) {
    float4x4 gViewProjJ;     // jittered projection * view
    float4x4 gViewProj;      // projection * view, no jitter
    float4x4 gPrevViewProj;  // projection * previous view, no jitter
    float4x4 gViewRot;       // world to view rotation
    float4x4 gPrevViewRot;
    float4 gRenderSize;      // w, h, 1/w, 1/h
    float4 gProj;            // sx, sy, near, 0
    float4 gJitterNdc;       // jitter in NDC (x, y), 0, 0
    float4 gMisc;            // mask scale, class id written by alpha-tested draws (debug), 0, 0
};
cbuffer Draw : register(b1) {
    float4x4 gModel;
    float4x4 gPrevModel;
    float4 gDrawParams;      // x alpha reference, y 1 = alpha to coverage, z unused, w unused
};
Texture2D gTex : register(t0);
SamplerState gAniso : register(s0);

struct VSIn { float3 pos : POSITION; float3 prevPos : PREVPOS; float2 uv : TEXCOORD0; float4 color : COLOR0; };
struct VSOut {
    float4 pos : SV_Position;
    float4 cur : TEXCOORD1;
    float4 prev : TEXCOORD2;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
};
struct PSOut { float4 color : SV_Target0; float2 mv : SV_Target1; float mask : SV_Target2; };

VSOut VSMain(VSIn i) {
    VSOut o;
    float4 world = mul(gModel, float4(i.pos, 1.0));
    o.pos = mul(gViewProjJ, world);
    o.cur = mul(gViewProj, world);
    o.prev = mul(gPrevViewProj, mul(gPrevModel, float4(i.prevPos, 1.0)));
    o.uv = i.uv;
    o.color = i.color;
    return o;
}

float2 motion(VSOut i) {
    float2 c = i.cur.xy / i.cur.w;
    float2 p = i.prev.xy / i.prev.w;
    // pixels at render resolution, previous minus current, +x right, +y down
    return (p - c) * float2(0.5 * gRenderSize.x, -0.5 * gRenderSize.y);
}

PSOut PSOpaque(VSOut i) {
    PSOut o;
    float4 t = gTex.Sample(gAniso, i.uv);
    o.color = float4(t.rgb * i.color.rgb, 1.0);
    o.mv = motion(i);
    o.mask = 0.0;
    return o;
}

PSOut PSCutout(VSOut i) {
    PSOut o;
    float4 t = gTex.Sample(gAniso, i.uv);
    float a = t.a * i.color.a;
    if (gDrawParams.y > 0.5) {
        // alpha to coverage: sharpen the alpha edge to about one pixel
        a = saturate((a - gDrawParams.x) / max(fwidth(a), 1e-4) + 0.5);
    } else {
        clip(a - gDrawParams.x);
        a = 1.0;
    }
    o.color = float4(t.rgb * i.color.rgb, a);
    o.mv = motion(i);
    o.mask = gMisc.y;
    return o;
}

PSOut PSBlend(VSOut i) {
    PSOut o;
    float4 t = gTex.Sample(gAniso, i.uv);
    float a = t.a * i.color.a;
    clip(a - 1.0 / 255.0);
    o.color = float4(t.rgb * i.color.rgb, a);
    o.mv = motion(i);
    o.mask = saturate(a * gMisc.x);
    return o;
}

// ---- sky: full-screen triangle at the far plane ----
struct SkyOut { float4 pos : SV_Position; };
SkyOut VSSky(uint id : SV_VertexID) {
    SkyOut o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
    return o;
}
PSOut PSSky(SkyOut i) {
    PSOut o;
    float2 ndc = float2(i.pos.x * gRenderSize.z * 2.0 - 1.0, 1.0 - i.pos.y * gRenderSize.w * 2.0) - gJitterNdc.xy;
    float3 dv = float3(ndc.x / gProj.x, ndc.y / gProj.y, 1.0);
    float3 dw = mul(transpose((float3x3)gViewRot), dv);
    float3 dp = mul((float3x3)gPrevViewRot, dw);
    float2 pn = float2(dp.x * gProj.x, dp.y * gProj.y) / dp.z;
    float h = normalize(dw).y;
    float3 top = float3(0.20, 0.33, 0.55), hor = float3(0.62, 0.70, 0.78), low = float3(0.10, 0.11, 0.14);
    float3 c = h > 0.0 ? lerp(hor, top, saturate(h * 2.0)) : lerp(hor, low, saturate(-h * 4.0));
    o.color = float4(c, 1.0);
    o.mv = (pn - ndc) * float2(0.5 * gRenderSize.x, -0.5 * gRenderSize.y);
    o.mask = 0.0;
    return o;
}
)HLSL";

static const char* kPostHlsl = R"HLSL(
cbuffer Post : register(b0) {
    float4 gA;   // x weight / sharpness, y debug mode, z mv scale, w unused
    float4 gSrc; // source w, h, 1/w, 1/h
    float4 gDst; // target w, h, 1/w, 1/h
    float4 gB;   // x time, y frame, z unused, w unused
};
Texture2D gT0 : register(t0);
Texture2D gT1 : register(t1);
Texture2D gT2 : register(t2);
Texture2D gT3 : register(t3);
SamplerState gLinear : register(s0);
SamplerState gPoint : register(s1);

struct VOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VOut VSFull(uint id : SV_VertexID) {
    VOut o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.pos = float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    o.uv = p;
    return o;
}

float4 PSBlit(VOut i) : SV_Target0 {
    return float4(gT0.SampleLevel(gLinear, i.uv, 0).rgb * gA.x, gA.x);
}

// Final: optional RCAS-style sharpening, clamp to 0..1.
float4 PSFinal(VOut i) : SV_Target0 {
    int2 p = int2(i.pos.xy);
    float3 e = gT0.Load(int3(p, 0)).rgb;
    if (gA.x > 0.0) {
        float3 b = gT0.Load(int3(p + int2(0, -1), 0)).rgb;
        float3 d = gT0.Load(int3(p + int2(-1, 0), 0)).rgb;
        float3 f = gT0.Load(int3(p + int2(1, 0), 0)).rgb;
        float3 h = gT0.Load(int3(p + int2(0, 1), 0)).rgb;
        float3 mn4 = min(min(b, d), min(f, h));
        float3 mx4 = max(max(b, d), max(f, h));
        float3 hitMin = mn4 / (4.0 * mx4 + 1e-5);
        float3 hitMax = (1.0 - mx4) / (4.0 * mn4 - 4.0 - 1e-5);
        float3 lobeRGB = max(-hitMin, hitMax);
        float lobe = max(-0.1875, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * gA.x;
        e = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);
    }
    return float4(saturate(e), 1.0);
}

// Debug views of the upscaler inputs (render resolution, nearest).
float4 PSDebug(VOut i) : SV_Target0 {
    if (gA.y < 1.5) {
        float2 mv = gT1.SampleLevel(gPoint, i.uv, 0).rg * gA.z;
        return float4(saturate(0.5 + mv.x), saturate(0.5 + mv.y), 0.5, 1.0);
    } else if (gA.y < 2.5) {
        float d = gT2.SampleLevel(gPoint, i.uv, 0).r;
        float v = pow(saturate(d * 20.0), 0.5);
        return float4(v, v, v, 1.0);
    }
    if (gA.y > 4.5) {
        // motion vector check: previous frame fetched through the vectors (mode 5) or at the same pixel (mode 6)
        float3 cur = gT0.SampleLevel(gPoint, i.uv, 0).rgb;
        float2 mv = gA.y < 5.5 ? gT1.SampleLevel(gPoint, i.uv, 0).rg * gSrc.zw : float2(0.0, 0.0);
        float3 prev = gT3.SampleLevel(gLinear, i.uv + mv, 0).rgb;
        return float4(saturate(abs(cur - prev) * 4.0), 1.0);
    }
    float m = gT3.SampleLevel(gPoint, i.uv, 0).r;
    if (gA.y > 3.5) return float4(m, m, m, 1.0);
    float3 c = gT0.SampleLevel(gPoint, i.uv, 0).rgb;
    return float4(lerp(c * 0.35, float3(1.0, 0.1, 0.9), m), 1.0);
}

// Synthetic HUD drawn at output resolution, premultiplied alpha. gT0 = a game texture.
float4 PSUi(VOut i) : SV_Target0 {
    float2 p = i.pos.xy;
    float2 s = gDst.xy;
    float4 o = float4(0, 0, 0, 0);
    float u = s.y / 1080.0;   // layout unit
    // bottom panel, half transparent
    if (p.y > s.y - 110.0 * u) {
        o = float4(0.02, 0.02, 0.05, 0.55);
        float2 q = float2(p.x, p.y - (s.y - 110.0 * u)) / u;
        for (int k = 0; k < 4; ++k) {
            float x0 = 40.0 + k * 470.0;
            float2 r = q - float2(x0, 15.0);
            if (r.x >= 0.0 && r.x < 80.0 && r.y >= 0.0 && r.y < 80.0) {
                float4 t = gT0.SampleLevel(gPoint, r / 80.0, 0);
                o = float4(t.rgb, 1.0);
            }
            float2 hb = q - float2(x0 + 95.0, 25.0);
            if (hb.x >= 0.0 && hb.x < 300.0 && hb.y >= 0.0 && hb.y < 18.0) {
                float fill = 0.35 + 0.15 * k;
                o = hb.x < 300.0 * fill ? float4(0.85, 0.12 + 0.2 * k, 0.1, 1.0) : float4(0.15, 0.15, 0.15, 1.0);
            }
            float2 tx = q - float2(x0 + 95.0, 58.0);
            if (tx.x >= 0.0 && tx.x < 220.0 && tx.y >= 0.0 && tx.y < 22.0) {
                // text-like pattern with one-unit strokes
                float2 c = floor(tx / 2.0);
                float glyph = fmod(floor(c.x / 5.0) * 7.0 + 3.0, 5.0);
                float on = (fmod(c.x, 5.0) < 4.0) && (fmod(c.y + glyph, 3.0) < 1.5 || fmod(c.x, 5.0) < 1.0) ? 1.0 : 0.0;
                if (on > 0.5) o = float4(1.0, 0.95, 0.7, 1.0);
            }
        }
    }
    // top right: thin outline box and stripes (one pixel features)
    float2 tr = p - float2(s.x - 330.0 * u, 30.0 * u);
    if (tr.x >= 0.0 && tr.x < 300.0 * u && tr.y >= 0.0 && tr.y < 60.0 * u) {
        float2 c = floor(tr);
        bool edge = c.x < 2.0 || c.y < 2.0 || c.x >= floor(300.0 * u) - 2.0 || c.y >= floor(60.0 * u) - 2.0;
        bool stripe = fmod(c.x, 6.0) < 2.0 && c.y > 12.0 * u && c.y < 48.0 * u;
        if (edge || stripe) o = float4(1, 1, 1, 1);
    }
    return o;
}

float4 PSComposite(VOut i) : SV_Target0 {
    int3 p = int3(i.pos.xy, 0);
    float3 h = gT0.Load(p).rgb;
    float4 ui = gT1.Load(p);
    float3 c = ui.rgb + (1.0 - ui.a) * h;
    if (gA.x > 0.0) c = pow(saturate(c), gA.x);     // output gamma for frames delivered before the DAC table
    return float4(c, 1.0);
}

float4 PSCopy(VOut i) : SV_Target0 {
    return gT0.SampleLevel(gLinear, i.uv, 0);
}
)HLSL";
