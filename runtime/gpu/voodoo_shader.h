// SPDX-License-Identifier: BSD-3-Clause
// Voodoo2 "ubershader": evaluates the pixel pipeline from raw register values.
// The arithmetic is a port of MAME 0.289 voodoo_render.cpp (copyright Aaron
// Giles, BSD-3-Clause): rasterizer(), fetch_texel(), combine_texture(),
// combine_color(), apply_fogging(), alpha_blend() source/destination factors.
#pragma once

namespace gdl::gpu {
inline const char voodoo_shader_source[] = R"HLSL(
cbuffer Draw : register(b0) {
    uint g_fbzcp, g_fogmode, g_alphamode, g_fbzmode;
    uint g_texmode0, g_texmode1, g_tlod0, g_tlod1;
    uint g_tdetail0, g_tdetail1, g_color0, g_color1;
    uint g_fogcolor, g_zacolor, g_chromakey, g_chromarange;
    uint g_stipple, g_flags, g_yorigin, g_scale;
    float g_rt_w, g_rt_h, g_ymul, g_yadd;
    uint g_wmask0, g_hmask0, g_wmask1, g_hmask1;
    float g_two32, g_inv_two32, g_inv_two24, g_256;
    uint g_miplevel0, g_miplevel1, g_reserved0, g_reserved1;   // first stored mip level of each bound texture
    uint4 g_fog[16];   // 64 entries: blend | delta << 8
};
// g_flags
static const uint FLAG_TEX0 = 1, FLAG_TEX1 = 2, FLAG_TMU_CONFIG = 4, FLAG_RAW = 8, FLAG_EXACT = 16, FLAG_FILL = 32, FLAG_FLOAT_DEPTH = 64;

Texture2D<float4> g_tex0 : register(t0);
Texture2D<float4> g_tex1 : register(t1);
Texture2D<float4> g_dst : register(t2);    // exact mode: copy of the colour target under this triangle

struct VSIn {
    float2 pos : POSITION;
    uint tri : TRIANGLE;
};
struct PSIn {
    float4 pos : SV_Position;
    nointerpolation uint tri : TRIANGLE;
};
// Per-triangle plane equations (TriPlanes in voodoo_state.h), 61 ints.
ByteAddressBuffer g_tris : register(t3);
int tri_word(uint tri, uint n) { return asint(g_tris.Load(tri * 244u + n * 4u)); }

PSIn vs_main(VSIn i) {
    PSIn o;
    float y = i.pos.y * g_ymul + g_yadd;
    o.pos = float4(i.pos.x / g_rt_w * 2.0 - 1.0, 1.0 - y / g_rt_h * 2.0, 0.5, 1.0);
    o.tri = i.tri;
    return o;
}

// Double-precision constants are taken from the constant buffer: fxc folded
// double literals/static consts such as 4294967296.0 to zero in this shader.
#define TWO32 double(g_two32)
#define INV_TWO32 double(g_inv_two32)
#define INV_TWO24 double(g_inv_two24)
#define D256 double(g_256)
static const int dither4x4[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
static const int dither2x2[16] = { 8, 10, 8, 10, 11, 9, 11, 9, 8, 10, 8, 10, 11, 9, 11, 9 };
static const int log2_table[128] = {
      0,  2,  5,  8, 11, 14, 16, 19, 22, 25, 27, 30, 33, 35, 38, 40,
     43, 46, 48, 51, 53, 56, 58, 61, 63, 65, 68, 70, 73, 75, 77, 80,
     82, 84, 87, 89, 91, 93, 96, 98,100,102,104,106,109,111,113,115,
    117,119,121,123,125,127,129,132,134,136,138,140,141,143,145,147,
    149,151,153,155,157,159,161,162,164,166,168,170,172,173,175,177,
    179,181,182,184,186,188,189,191,193,194,196,198,200,201,203,205,
    206,208,209,211,213,214,216,218,219,221,222,224,225,227,229,230,
    232,233,235,236,238,239,241,242,244,245,247,248,250,251,253,254 };

uint bits(uint v, uint start, uint count) { return (v >> start) & ((1u << count) - 1u); }
bool bit(uint v, uint n) { return ((v >> n) & 1u) != 0u; }
int4 unpack_argb(uint c) { return int4(int((c >> 16) & 255u), int((c >> 8) & 255u), int(c & 255u), int(c >> 24)); } // returns r,g,b,a

// Iterated colour, alpha and depth are 32-bit integers that wrap in the
// software rasteriser (start + dy*ddy + dx*ddx in s32). A value inside the s32
// range converts as before; outside it (a setup gradient that overflowed, see
// docs/voodoo_setup_overflow_20261109.md) the low 32 bits are kept.
int wrap32(double v) {
    double limit = double(g_two32 * 0.5f);   // 2^31 (no double literals: fxc folds them to zero)
    if (v >= -limit && v < limit) return int(v);
    double q = double(int(v * INV_TWO32));
    double r = v - q * TWO32;            // (-2^32, 2^32), fraction kept
    if (r < double(0)) r += TWO32;
    if (r >= TWO32) r -= TWO32;
    return int(uint(r));
}

// log2 of a positive real as 24.8 (fast_log2 with the fixed-point bias already removed)
// value is a 32.32 fixed-point number held in a double. The exponent and the
// top seven mantissa bits are taken from its single-precision image (asuint on
// a double did not return usable bits on the test GPU); rounding to float can
// only disturb them when the next 17 mantissa bits are all ones.
int fast_log2(double value) {
    if (value < 0.0) return 0;
    float f = float(value * INV_TWO32);
    uint ival = asuint(f) >> 16;                // 8-bit exponent, top 7 mantissa bits
    int e = int((ival >> 7) & 255u) - 127;
    return (e << 8) | log2_table[ival & 127u];
}

// pseudo floating point of the iterated 1/W (compute_wfloat); w is the 32.32 iterator
int compute_wfloat(double w) {
    if (w < 0.0) return 0;
    if (w >= TWO32) return 0;
    uint w32 = uint(w);
    if (w32 == 0u) return 0xffff;
    int e = 31 - int(firstbithigh(w32));
    if (e >= 16) return 0xffff;
    uint mant = (w32 >> uint(19 - e)) & 0x1fffu;
    return int(((uint(e) << 12) | (mant ^ 0x1fffu)) + 1u);
}

int clamped_z(int iterz) {
    int iz = iterz >> 12;
    if (bit(g_fbzcp, 28)) return clamp(iz, 0, 0xffff);
    uint r = uint(iz) & 0xfffffu;
    if (r == 0xfffffu) return 0;
    if (r == 0x10000u) return 0xffff;
    return int(r & 0xffffu);
}
int clamped_w(double w) {
    int iw = int(w * INV_TWO32);
    if (w < 0.0) iw -= 1;
    if (bit(g_fbzcp, 28)) return clamp(iw, 0, 0xff);
    uint r = uint(iw) & 0xffffu;
    if (r == 0xffffu) return 0;
    if (r == 0x100u) return 0xff;
    return int(r & 0xffu);
}
int4 clamped_argb(int4 iter) {
    int4 i = iter >> 12;
    if (bit(g_fbzcp, 28)) return clamp(i, 0, 255);
    i &= 0xfff;
    int4 r = i & 0xff;
    r = (i == 0xfff) ? int4(0, 0, 0, 0) : r;
    r = (i == 0x100) ? int4(255, 255, 255, 255) : r;
    return r;
}

int4 load_texel(Texture2D<float4> tex, int s, int t, int lod, int level0) {
    return int4(tex.Load(int3(s, t, lod - level0)) * 255.0 + 0.5);
}

// fetch_texel: returns r,g,b,a; lod receives the final 24.8 LOD
int4 fetch_texel(Texture2D<float4> tex, uint texmode, uint tlod, double is, double it, double iw, int lodbase, uint wmask, uint hmask, int level0, int2 pix, out int lod) {
    int s, t;
    lod = lodbase;
    if (bit(texmode, 0)) {
        double recip = D256 / iw;
        s = int(is * recip);
        t = int(it * recip);
        lod -= fast_log2(iw);
    } else {
        s = int(is * INV_TWO24);
        t = int(it * INV_TWO24);
    }
    if (bit(texmode, 3) && iw < 0.0) { s = 0; t = 0; }
    int lodmin = int(bits(tlod, 0, 6)) << 6;
    int lodmax = int(bits(tlod, 6, 6)) << 6;
    int lodbias = ((int(bits(tlod, 12, 6)) << 26) >> 24) << 4;   // s8(bias << 2) << 4
    uint lodmask = 0x1ffu;
    if (bit(tlod, 19)) lodmask = bit(tlod, 18) ? 0x0aau : 0x155u;
    lod += lodbias;
    if (bit(texmode, 4)) lod += dither4x4[(pix.y & 3) * 4 + (pix.x & 3)] << 4;
    lod = clamp(lod, lodmin, lodmax);
    int ilod = lod >> 8;
    ilod += int((~lodmask >> uint(ilod)) & 1u);
    ilod = min(ilod, 8);
    int smax = int(wmask >> uint(ilod));
    int tmax = int(hmask >> uint(ilod));
    bool point_sampled = (lod == lodmin) ? !bit(texmode, 2) : !bit(texmode, 1);
    if (point_sampled) {
        s >>= (ilod + 8);
        t >>= (ilod + 8);
        if (bit(texmode, 6)) s = clamp(s, 0, smax);
        if (bit(texmode, 7)) t = clamp(t, 0, tmax);
        s &= smax; t &= tmax;
        return load_texel(tex, s, t, ilod, level0);
    }
    s >>= ilod; t >>= ilod;
    s -= 0x80; t -= 0x80;
    int sfrac = s & 0xff, tfrac = t & 0xff;   // Voodoo2 bilinear mask (0xf0 on Voodoo1)
    s >>= 8; t >>= 8;
    int s1 = s + 1, t1 = t + 1;
    if (bit(texmode, 6)) {
        if (s < 0) { s = 0; s1 = 0; }
        else if (s >= smax) { s = smax; s1 = smax; }
    }
    s &= smax; s1 &= smax;
    if (bit(texmode, 7)) {
        if (t < 0) { t = 0; t1 = 0; }
        else if (t >= tmax) { t = tmax; t1 = tmax; }
    }
    t &= tmax; t1 &= tmax;
    int4 c00 = load_texel(tex, s, t, ilod, level0), c01 = load_texel(tex, s1, t, ilod, level0);
    int4 c10 = load_texel(tex, s, t1, ilod, level0), c11 = load_texel(tex, s1, t1, ilod, level0);
    int4 c0x = c00 * (256 - sfrac) + c01 * sfrac;
    int4 c1x = c10 * (256 - sfrac) + c11 * sfrac;
    return ((c0x >> 1) * (256 - tfrac) + (c1x >> 1) * tfrac) >> 15;
}

int4 combine_texture(uint texmode, uint tdetail, int4 c_local, int4 c_other, int lod) {
    int4 blend_color = int4(bit(texmode, 12) ? int3(0, 0, 0) : c_other.rgb, bit(texmode, 21) ? 0 : c_other.a);
    if (bit(texmode, 13)) blend_color.rgb -= c_local.rgb;
    if (bit(texmode, 22)) blend_color.a -= c_local.a;
    int detailbias = ((int(bits(tdetail, 8, 6)) << 26) >> 24) << 6;
    int detailmax = int(bits(tdetail, 0, 8));
    int detailscale = int(bits(tdetail, 14, 3));
    int detail = 0;
    if (detailbias > lod) detail = min(((detailbias - lod) << detailscale) >> 8, detailmax) & 0xff;
    int4 factor = int4(0, 0, 0, 0);
    uint msel = bits(texmode, 14, 3);
    if (msel == 1u) factor.rgb = c_local.rgb;
    else if (msel == 2u) factor.rgb = c_other.aaa;
    else if (msel == 3u) factor.rgb = c_local.aaa;
    else if (msel == 4u) factor.rgb = int3(detail, detail, detail);
    else if (msel == 5u) factor.rgb = int3(lod & 0xff, lod & 0xff, lod & 0xff);
    uint amsel = bits(texmode, 23, 3);
    if (amsel == 1u || amsel == 3u) factor.a = c_local.a;
    else if (amsel == 2u) factor.a = c_other.a;
    else if (amsel == 4u) factor.a = detail;
    else if (amsel == 5u) factor.a = lod & 0xff;
    if (!bit(texmode, 17)) factor.rgb ^= 0xff;
    if (!bit(texmode, 26)) factor.a ^= 0xff;
    factor += 1;
    int4 add_val = int4(0, 0, 0, 0);
    uint addsel = bits(texmode, 18, 2);
    if (addsel == 1u) add_val.rgb = c_local.rgb;
    else if (addsel == 2u) add_val.rgb = c_local.aaa;
    if (bits(texmode, 27, 2) != 0u) add_val.a = c_local.a;
    int4 result = clamp(((blend_color * factor) >> 8) + add_val, 0, 255);
    if (bit(texmode, 20)) result.rgb ^= 0xff;
    if (bit(texmode, 29)) result.a ^= 0xff;
    return result;
}

bool chroma_pass(int3 color) {
    int3 key = unpack_argb(g_chromakey).rgb;
    if (!bit(g_chromarange, 28)) return any(color != key);
    int3 high = unpack_argb(g_chromarange).rgb;
    uint results = (color.b >= key.b && color.b <= high.b) ? 1u : 0u;
    results ^= bits(g_chromarange, 24, 1);
    results <<= 1;
    results |= (color.g >= key.g && color.g <= high.g) ? 1u : 0u;
    results ^= bits(g_chromarange, 25, 1);
    results <<= 1;
    results |= (color.r >= key.r && color.r <= high.r) ? 1u : 0u;
    results ^= bits(g_chromarange, 26, 1);
    if (bit(g_chromarange, 27)) return results == 0u;
    return results != 7u;
}

// Exact mode: the framebuffer content after the dithered RGB565 store, expanded to 8 bits.
float3 store565(int3 c, int px, int row) {
    int r5, g6, b5;
    if (((g_fbzmode >> 8) & 1u) != 0u) {
        int index = (row & 3) * 4 + (px & 3);
        int d = (((g_fbzmode >> 11) & 1u) != 0u) ? dither2x2[index] : dither4x4[index];
        r5 = ((c.r << 1) - (c.r >> 4) + (c.r >> 7) + d) >> 4;
        g6 = ((c.g << 2) - (c.g >> 4) + (c.g >> 6) + d) >> 4;
        b5 = ((c.b << 1) - (c.b >> 4) + (c.b >> 7) + d) >> 4;
    } else { r5 = c.r >> 3; g6 = c.g >> 2; b5 = c.b >> 3; }
    r5 &= 31; g6 &= 63; b5 &= 31;
    return float3(float((r5 << 3) | (r5 >> 2)), float((g6 << 2) | (g6 >> 4)), float((b5 << 3) | (b5 >> 2))) / 255.0;
}

struct PSOut {
    float4 color : SV_Target0;   // rgb (premultiplied by the source factor when blending), a = dither tag
    float4 factor : SV_Target1;  // destination blend factor
    float depth : SV_Depth;
};

PSOut ps_main(PSIn i) {
    PSOut o;
    o.factor = float4(0, 0, 0, 0);
    // 1x pixel coordinates in framebuffer space
    int px = int(floor(i.pos.x / float(g_scale)));
    int rt_row = int(floor(i.pos.y / float(g_scale)));
    int scry = int(g_rt_h) - 1 - rt_row;
    int2 pix = int2(px, scry);
    float tag = float((bit(g_fbzmode, 8) ? 1u : 0u) | (bit(g_fbzmode, 11) ? 2u : 0u)) / 255.0;

    bool exact = (g_flags & FLAG_EXACT) != 0u;
    // Iterators: plane equations evaluated at this sample, relative to vertex A's pixel.
    float2 p1 = i.pos.xy / float(g_scale);
    double dx = double(p1.x - 0.5 - float(tri_word(i.tri, uint(0))));
    double dy = double((p1.y - g_yadd) * g_ymul - 0.5 - float(tri_word(i.tri, uint(1))));
    int4 iter_argb;
    iter_argb.r = wrap32(double(tri_word(i.tri, uint(2))) + dy * double(tri_word(i.tri, uint(4))) + dx * double(tri_word(i.tri, uint(3))));
    iter_argb.g = wrap32(double(tri_word(i.tri, uint(5))) + dy * double(tri_word(i.tri, uint(7))) + dx * double(tri_word(i.tri, uint(6))));
    iter_argb.b = wrap32(double(tri_word(i.tri, uint(8))) + dy * double(tri_word(i.tri, uint(10))) + dx * double(tri_word(i.tri, uint(9))));
    iter_argb.a = wrap32(double(tri_word(i.tri, uint(11))) + dy * double(tri_word(i.tri, uint(13))) + dx * double(tri_word(i.tri, uint(12))));
    int iterz = wrap32(double(tri_word(i.tri, uint(14))) + dy * double(tri_word(i.tri, uint(16))) + dx * double(tri_word(i.tri, uint(15))));
    double plane[7];
    for (int k = 0; k < 7; k++) {
        int base = 19 + k * 6;
        double start = double(tri_word(i.tri, uint(base + 1))) * TWO32 + double(uint(tri_word(i.tri, uint(base))));
        double ddx = double(tri_word(i.tri, uint(base + 3))) * TWO32 + double(uint(tri_word(i.tri, uint(base + 2))));
        double ddy = double(tri_word(i.tri, uint(base + 5))) * TWO32 + double(uint(tri_word(i.tri, uint(base + 4))));
        plane[k] = start + dy * ddy + dx * ddx;
    }
    double iterw = plane[0];
    int2 lodbase = int2(tri_word(i.tri, uint(17)), tri_word(i.tri, uint(18)));
#ifdef DEBUG_VIEW
    {
        float3 dbg = float3(0, 0, 0);
        if (DEBUG_VIEW == 1) dbg = float3(frac(float(dx) / 64.0), frac(float(dy) / 64.0), 0);
        if (DEBUG_VIEW == 2) dbg = float3(float(plane[0] * INV_TWO32), float(plane[3] * INV_TWO32), 0);
        if (DEBUG_VIEW == 3) dbg = float3(frac(float(plane[1] * INV_TWO32) / 256.0), frac(float(plane[2] * INV_TWO32) / 256.0), 0);
        if (DEBUG_VIEW == 4) { double r = D256 / plane[3]; dbg = float3(frac(float(int(plane[1] * r)) / 65536.0), frac(float(int(plane[2] * r)) / 65536.0), 0); }
        if (DEBUG_VIEW == 5) dbg = float3(float(iter_argb.a >> 12) / 255.0, float(lodbase.x) / 2048.0 + 0.5, 0);
        if ((g_flags & (FLAG_RAW | FLAG_FILL)) == 0u) { o.color = float4(dbg, 0); o.depth = 0.0; return o; }
    }
#endif
    if ((g_flags & FLAG_FILL) != 0u) {
        // fastfill (exact mode): dithered color1; the reference indexes the dither row by the unflipped y
        int row = (((g_fbzmode >> 17) & 1u) != 0u) ? int(g_yorigin) - scry : scry;
        o.color = float4(store565(unpack_argb(g_color1).rgb, px, row), 0.0);
        o.depth = float(g_zacolor & 0xffffu) / 65535.0;
        return o;
    }
    if ((g_flags & FLAG_RAW) != 0u) {
        // raw linear-framebuffer pixel: colour straight from the vertex
        int3 rawc = iter_argb.rgb >> 12;
        o.color = float4(float3(rawc) / 255.0, tag);
        if (exact) o.color = float4(store565(rawc, px, scry), 0.0);
        o.depth = float(iterz >> 12) / 65535.0;
        return o;
    }

    // stipple (pattern mode only; rotate mode depends on scan order)
    if (bit(g_fbzmode, 2) && bit(g_fbzmode, 12)) {
        uint index = uint(((scry & 3) << 3) | (~px & 7));
        if (!bit(g_stipple, index)) discard;
    }

    int wfloat = compute_wfloat(iterw);
    int depthval;
    if (bit(g_fbzmode, 3)) {
        if (!bit(g_fbzmode, 21)) depthval = wfloat;
        else {
            // depth_float_select: pseudo-float of iterated Z
            if ((uint(iterz) & 0xf0000000u) != 0u) depthval = 0;
            else if ((uint(iterz) & 0x0ffff000u) == 0u) depthval = 0xffff;
            else {
                int e = 31 - int(firstbithigh(uint(iterz))) - 4;
                depthval = int(((uint(e) << 12) | ((uint(iterz) >> uint(15 - e)) ^ 0x1fffu)) + 1u);
            }
        }
    } else depthval = clamped_z(iterz);
    int bias = (int(g_zacolor) << 16) >> 16;
    if (bit(g_fbzmode, 16)) depthval = clamp(depthval + bias, 0, 0xffff);
    o.depth = float(depthval) / 65535.0;
    if ((g_flags & FLAG_FLOAT_DEPTH) != 0u && bit(g_fbzmode, 3) && !bit(g_fbzmode, 21) && wfloat > 0 && wfloat < 0xffff) {
        // Float depth for internal resolutions above 1x: the continuous form of the
        // W pseudo-float, exponent * 4096 + 4096 - mantissa (the hardware value is
        // its ceiling), plus the same bias, so ordering and bias units are those of
        // the 16-bit buffer but neighbouring surfaces no longer share a depth step.
        // (No double constants here: fxc folds them to zero, see TWO32.)
        uint wi = uint(iterw);
        int e = 31 - int(firstbithigh(wi));
        float normalised = float(iterw * double(exp2(float(e - 31))));   // [1, 2)
        float d = float(e * 4096 + 4096) - (normalised - 1.0) * 4096.0;
        if (bit(g_fbzmode, 16)) d += float(bias);
        o.depth = clamp(d, 0.0, 65535.0) / 65535.0;
    }

    // texture pipeline: TMU1 first, then TMU0 combines with its result
    int4 texel = int4(0, 0, 0, 0);
    if ((g_flags & FLAG_TEX1) != 0u) {
        int lod1;
        int4 t1 = fetch_texel(g_tex1, g_texmode1, g_tlod1, plane[4], plane[5], plane[6], lodbase.y, g_wmask1, g_hmask1, int(g_miplevel1), pix, lod1);
        texel = combine_texture(g_texmode1, g_tdetail1, t1, texel, lod1);
    }
    if ((g_flags & FLAG_TEX0) != 0u) {
        if ((g_flags & FLAG_TMU_CONFIG) == 0u) {
            int lod0;
            int4 t0 = fetch_texel(g_tex0, g_texmode0, g_tlod0, plane[1], plane[2], plane[3], lodbase.x, g_wmask0, g_hmask0, int(g_miplevel0), pix, lod0);
            texel = combine_texture(g_texmode0, g_tdetail0, t0, texel, lod0);
        } else texel = int4(0, 0x08, 0x11, 0);   // TMU configuration word (not used by the game)
    }

    // colour path
    int4 iter = clamped_argb(iter_argb);
    int4 col0 = unpack_argb(g_color0), col1 = unpack_argb(g_color1);
    int4 c_other;
    uint rgbsel = bits(g_fbzcp, 0, 2);
    if (rgbsel == 0u) c_other.rgb = iter.rgb;
    else if (rgbsel == 1u) c_other.rgb = texel.rgb;
    else if (rgbsel == 2u) c_other.rgb = col1.rgb;
    else c_other.rgb = int3(0, 0, 0);
    if (bit(g_fbzmode, 1) && !chroma_pass(c_other.rgb)) discard;
    uint asel = bits(g_fbzcp, 2, 2);
    if (asel == 0u) c_other.a = iter.a;
    else if (asel == 1u) c_other.a = texel.a;
    else if (asel == 2u) c_other.a = col1.a;
    else c_other.a = 0;
    if (bit(g_fbzmode, 13) && (c_other.a & 1) == 0) discard;
    int4 c_local;
    if (!bit(g_fbzcp, 7)) c_local.rgb = bit(g_fbzcp, 4) ? col0.rgb : iter.rgb;
    else c_local.rgb = ((texel.a & 0x80) != 0) ? col0.rgb : iter.rgb;
    uint alsel = bits(g_fbzcp, 5, 2);
    if (alsel == 0u) c_local.a = iter.a;
    else if (alsel == 1u) c_local.a = col0.a;
    else if (alsel == 2u) c_local.a = (clamped_z(iterz) >> 8) & 0xff;
    else c_local.a = clamped_w(iterw) & 0xff;

    int4 blend_color = int4(bit(g_fbzcp, 8) ? int3(0, 0, 0) : c_other.rgb, bit(g_fbzcp, 17) ? 0 : c_other.a);
    if (bit(g_fbzcp, 9)) blend_color.rgb -= c_local.rgb;
    if (bit(g_fbzcp, 18)) blend_color.a -= c_local.a;
    int4 factor = int4(0, 0, 0, 0);
    uint msel = bits(g_fbzcp, 10, 3);
    if (msel == 1u) factor.rgb = c_local.rgb;
    else if (msel == 2u) factor.rgb = c_other.aaa;
    else if (msel == 3u) factor.rgb = c_local.aaa;
    else if (msel == 4u) factor.rgb = texel.aaa;
    else if (msel == 5u) factor.rgb = texel.rgb;
    uint amsel = bits(g_fbzcp, 19, 3);
    if (amsel == 1u || amsel == 3u) factor.a = c_local.a;
    else if (amsel == 2u) factor.a = c_other.a;
    else if (amsel == 4u) factor.a = texel.a;
    if (!bit(g_fbzcp, 13)) factor.rgb ^= 0xff;
    if (!bit(g_fbzcp, 22)) factor.a ^= 0xff;
    int4 add_val = int4(0, 0, 0, 0);
    uint addsel = bits(g_fbzcp, 14, 2);
    if (addsel == 1u) add_val.rgb = c_local.rgb;
    else if (addsel == 2u) add_val.rgb = c_local.aaa;
    if (bits(g_fbzcp, 23, 2) != 0u) add_val.a = c_local.a;
    factor += 1;
    int4 color = clamp(((blend_color * factor) >> 8) + add_val, 0, 255);
    if (bit(g_fbzcp, 25)) color.a ^= 0xff;
    if (bit(g_fbzcp, 16)) color.rgb ^= 0xff;

    // alpha test
    if (bit(g_alphamode, 0)) {
        int ref = int(g_alphamode >> 24);
        uint fn = bits(g_alphamode, 1, 3);
        bool keep = true;
        if (fn == 0u) keep = false;
        else if (fn == 1u) keep = color.a < ref;
        else if (fn == 2u) keep = color.a == ref;
        else if (fn == 3u) keep = color.a <= ref;
        else if (fn == 4u) keep = color.a > ref;
        else if (fn == 5u) keep = color.a != ref;
        else if (fn == 6u) keep = color.a >= ref;
        if (!keep) discard;
    }

    // fog
    int3 prefog = color.rgb;
    if (bit(g_fogmode, 0)) {
        int3 fogc = unpack_argb(g_fogcolor).rgb;
        if (bit(g_fogmode, 5)) {
            if (!bit(g_fogmode, 2)) fogc = clamp(fogc + color.rgb, 0, 255);
        } else {
            if (bit(g_fogmode, 1)) fogc = int3(0, 0, 0);
            if (!bit(g_fogmode, 2)) fogc -= color.rgb;
            int fogblend = 0;
            uint zsel = bits(g_fogmode, 3, 2);
            if (zsel == 0u) {
                int fog_depth = wfloat;
                if (bit(g_fbzmode, 16)) fog_depth = clamp(fog_depth + bias, 0, 0xffff);
                uint entry = g_fog[uint(fog_depth >> 12)][uint(fog_depth >> 10) & 3u];
                int delta = int((entry >> 8) & 255u);
                int deltaval = (delta & 0xfc) * ((fog_depth >> 2) & 0xff);   // Voodoo2 fog delta mask
                if (bit(g_fogmode, 7) && (delta & 2) != 0) deltaval = -deltaval;
                deltaval >>= 6;
                if (bit(g_fogmode, 6)) deltaval += dither4x4[(scry & 3) * 4 + (px & 3)];
                deltaval >>= 4;
                fogblend = int(entry & 255u) + deltaval;
            } else if (zsel == 1u) {
                fogblend = iter_argb.a << 8;   // raw iterator, as the reference
            } else if (zsel == 2u) fogblend = clamped_z(iterz) >> 8;
            else fogblend = clamped_w(iterw);
            fogblend++;
            fogblend = (fogblend << 16) >> 16;
            fogc = clamp((fogc * fogblend) >> 8, 0, 255);
            if (!bit(g_fogmode, 2)) fogc = clamp(fogc + color.rgb, 0, 255);
        }
        color.rgb = fogc;
    }

    if (exact) {
        // Bit-exact path: read the stored RGB565 destination and blend in integers (alpha_blend).
        if (bit(g_alphamode, 4)) {
            int3 dst = int3(g_dst.Load(int3(int2(i.pos.xy), 0)).rgb * 255.0 + 0.5);
            if (bit(g_fbzmode, 19) && bit(g_fbzmode, 8)) {
                int index = (scry & 3) * 4 + (px & 3);
                int dith = (15 - (bit(g_fbzmode, 11) ? dither2x2[index] : dither4x4[index])) >> 1;
                dst += int3(dith, dith >> 1, dith);
            }
            int esa = color.a;
            const int eda = 0xff;
            uint esf = bits(g_alphamode, 8, 4), edf = bits(g_alphamode, 12, 4);
            int3 ss = int3(0, 0, 0), ds = int3(0, 0, 0);
            if (esf == 1u) ss = int3(esa + 1, esa + 1, esa + 1);
            else if (esf == 2u) ss = dst + 1;
            else if (esf == 3u) ss = int3(eda + 1, eda + 1, eda + 1);
            else if (esf == 4u) ss = int3(256, 256, 256);
            else if (esf == 5u) ss = int3(0x100 - esa, 0x100 - esa, 0x100 - esa);
            else if (esf == 6u) ss = 0x100 - dst;
            else if (esf == 7u) ss = int3(0x100 - eda, 0x100 - eda, 0x100 - eda);
            else if (esf == 15u) { int eta = min(esa, 0x100 - eda) + 1; ss = int3(eta, eta, eta); }
            if (edf == 1u) ds = int3(esa + 1, esa + 1, esa + 1);
            else if (edf == 2u) ds = color.rgb + 1;
            else if (edf == 3u) ds = int3(eda + 1, eda + 1, eda + 1);
            else if (edf == 4u) ds = int3(256, 256, 256);
            else if (edf == 5u) ds = int3(0x100 - esa, 0x100 - esa, 0x100 - esa);
            else if (edf == 6u) ds = 0x100 - color.rgb;
            else if (edf == 7u) ds = int3(0x100 - eda, 0x100 - eda, 0x100 - eda);
            else if (edf == 15u) ds = prefog + 1;
            color.rgb = clamp((color.rgb * ss + dst * ds) >> 8, 0, 255);
        }
        o.color = float4(store565(color.rgb, px, scry), 0.0);
        return o;
    }
    if (!bit(g_alphamode, 4)) {
        o.color = float4(float3(color.rgb) / 255.0, tag);
        return o;
    }
    // Alpha blending. Destination alpha is constant 0xff (no alpha planes).
    // Source factors that do not read the destination are applied here in
    // integers; the output merger adds dest * factor (dual-source blending).
    int sa = color.a;
    const int da = 0xff;
    uint sf = bits(g_alphamode, 8, 4), df = bits(g_alphamode, 12, 4);
    int3 src_scale = int3(0, 0, 0);
    if (sf == 1u) src_scale = int3(sa + 1, sa + 1, sa + 1);
    else if (sf == 3u) src_scale = int3(da + 1, da + 1, da + 1);
    else if (sf == 4u) src_scale = int3(256, 256, 256);
    else if (sf == 5u) src_scale = int3(0x100 - sa, 0x100 - sa, 0x100 - sa);
    else if (sf == 7u) src_scale = int3(0x100 - da, 0x100 - da, 0x100 - da);
    else if (sf == 15u) { int ta = min(sa, 0x100 - da) + 1; src_scale = int3(ta, ta, ta); }
    int3 dst_scale = int3(0, 0, 0);
    if (df == 1u) dst_scale = int3(sa + 1, sa + 1, sa + 1);
    else if (df == 2u) dst_scale = color.rgb + 1;
    else if (df == 3u) dst_scale = int3(da + 1, da + 1, da + 1);
    else if (df == 4u) dst_scale = int3(256, 256, 256);
    else if (df == 5u) dst_scale = int3(0x100 - sa, 0x100 - sa, 0x100 - sa);
    else if (df == 6u) dst_scale = 0x100 - color.rgb;
    else if (df == 7u) dst_scale = int3(0x100 - da, 0x100 - da, 0x100 - da);
    else if (df == 15u) dst_scale = prefog + 1;
    // alpha_dither_subtract: the hardware adds (15 - dither) >> 1 to the destination it
    // reads back. The destination term is linear, so that addend moves into the source side.
    int3 dsub = int3(0, 0, 0);
    if (bit(g_fbzmode, 19) && bit(g_fbzmode, 8)) {
        int index = (scry & 3) * 4 + (px & 3);
        int dith = (15 - (bit(g_fbzmode, 11) ? dither2x2[index] : dither4x4[index])) >> 1;
        dsub = int3(dith, dith >> 1, dith);
    }
    if (sf == 6u) {
        // src * (256 - dst): needs the merger's inverse-destination factor
        o.factor = float4(float3(dst_scale) / 256.0, 0.0);
        o.color = float4(float3(color.rgb) / 255.0, tag);
        return o;
    }
    // result = (src*ss + (dst+k)*ds) >> 8, with ss = dst+k+1 for the destination-colour factor:
    //        = [src*ss' + k*ds] / 256 + dst * [ds (+ src)] / 256
    int3 a_term = color.rgb * src_scale + dsub * dst_scale;
    int3 b_term = dst_scale;
    if (sf == 2u) { a_term += color.rgb; b_term += color.rgb; }   // see docs/gpu_renderer.md: no subtract term here
    o.factor = float4(float3(min(b_term, 256)) / 256.0, 0.0);
    // the reference truncates; the output merger rounds to nearest
    o.color = float4(max(float3(a_term) / 256.0 - 0.498, 0.0) / 255.0, tag);
    return o;
}
)HLSL";

// Scanout pass: what the DAC shows for rows of the front buffer. Applies the
// RGB565 store (with the dither the last write selected, from the tag in
// alpha) and the CLUT tables, and flips the target into display row order.
inline const char scanout_shader_source[] = R"HLSL(
cbuffer Latch : register(b0) {
    uint4 g_clut[8];    // 128 bytes: red[32], green[64], blue[32]
    uint g_flags;       // bit0 blank, bit1 CLUT valid
    uint g_yorigin, g_scale, g_height;
};
Texture2D<float4> g_src : register(t0);
static const int dither4x4[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
static const int dither2x2[16] = { 8, 10, 8, 10, 11, 9, 11, 9, 8, 10, 8, 10, 11, 9, 11, 9 };
float4 vs_scanout(uint id : SV_VertexID) : SV_Position {
    float2 p = float2(float((id << 1) & 2u), float(id & 2u));
    return float4(p * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.5, 1.0);
}
uint clut(uint i) { return (g_clut[i >> 4][(i >> 2) & 3u] >> (8u * (i & 3u))) & 255u; }
float4 ps_scanout(float4 pos : SV_Position) : SV_Target {
    if ((g_flags & 1u) != 0u) return float4(0.0, 0.0, 0.0, 1.0);
    int2 p = int2(pos.xy);
    float4 c = g_src.Load(int3(p.x, int(g_height * g_scale) - 1 - p.y, 0));
    int3 v = int3(c.rgb * 255.0 + 0.5);
    uint tag = uint(c.a * 255.0 + 0.5);
    int px = p.x / int(g_scale), row = p.y / int(g_scale);
    int r5, g6, b5;
    if ((tag & 1u) != 0u) {
        int drow = ((tag & 4u) != 0u) ? int(g_yorigin) - row : row;
        int index = (drow & 3) * 4 + (px & 3);
        int d = ((tag & 2u) != 0u) ? dither2x2[index] : dither4x4[index];
        r5 = ((v.r << 1) - (v.r >> 4) + (v.r >> 7) + d) >> 4;
        g6 = ((v.g << 2) - (v.g >> 4) + (v.g >> 6) + d) >> 4;
        b5 = ((v.b << 1) - (v.b >> 4) + (v.b >> 7) + d) >> 4;
    } else { r5 = v.r >> 3; g6 = v.g >> 2; b5 = v.b >> 3; }
    r5 &= 31; g6 &= 63; b5 &= 31;
    uint3 o;
    if ((g_flags & 2u) != 0u) o = uint3(clut(uint(r5)), clut(32u + uint(g6)), clut(96u + uint(b5)));
    else o = uint3(uint((r5 << 3) | (r5 >> 2)), uint((g6 << 2) | (g6 >> 4)), uint((b5 << 3) | (b5 >> 2)));
    return float4(float3(o) / 255.0, 1.0);
}
)HLSL";
}
