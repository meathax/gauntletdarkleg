/* Shading constants and clear colour of the MB renderer.  Callers give levels
 * in the range 0..1; the renderer keeps them scaled to 0..255. */
#include "gdl_fp.h"
#include "mb_core.h"
#include "guest_fp_ops.h"   /* every FP instruction is reported at its raw PC (precise FP traps) */

/* 0x800A6078  Scale applied to the light sum of lit vertices. */
void MBSetShadeLitScale(float v) { GVAR(float, G_SHADE_LIT_SCALE) = gfp_mul(v, 255.0f, 0x800A6080u); }

/* 0x800A6090  Offset (ambient level) added for lit vertices. */
void MBSetShadeLitOffset(float v) { GVAR(float, G_SHADE_LIT_OFFSET) = gfp_mul(v, 255.0f, 0x800A6098u); }

/* 0x800A60A8  Scale applied to the stored colour of pre-lit vertices. */
void MBSetShadePrelitScale(float v) { GVAR(float, G_SHADE_PRELIT_SCALE) = gfp_mul(v, 255.0f, 0x800A60B0u); }

/* 0x800A60C0  Offset added for pre-lit vertices. */
void MBSetShadePrelitOffset(float v) { GVAR(float, G_SHADE_PRELIT_OFFSET) = gfp_mul(v, 255.0f, 0x800A60C8u); }

/* 0x800A617C
 * Set one of the two terms of the flat shade level (which == 0: first term,
 * otherwise the second) and recompute the level, (A + B) * 255, as
 * A * 255 + B * 255. */
void MBSetShadeFlatTerm(int32_t which, float v)
{
    float b;

    if (which == 0)
        GVAR(float, G_SHADE_FLAT_A) = v;
    else
        GVAR(float, G_SHADE_FLAT_B) = v;
    b = gfp_mul(GVAR(float, G_SHADE_FLAT_B), 255.0f, 0x800A61A8u);
    GVAR(float, G_SHADE_FLAT) = gfp_madd(GVAR(float, G_SHADE_FLAT_A), 255.0f, b, 0x800A61B8u);   /* madd.s: A * 255 + b */
}

/* 0x800A60D8  First term of the flat shade level. */
void MBSetShadeFlatA(float v) { MBSetShadeFlatTerm(0, v); }

/* 0x800A60F8  Second term of the flat shade level. */
void MBSetShadeFlatB(float v) { MBSetShadeFlatTerm(1, v); }

/* 0x800A6118  Grey level of colour 1 for light-mapped surfaces. */
void MBSetType7Color1(float v) { GVAR(float, G_TYPE7_COLOR1) = gfp_mul(v, 255.0f, 0x800A6120u); }

/* 0x800A6130  Grey level of colour 0 for light-mapped surfaces. */
void MBSetType7Color0(float v) { GVAR(float, G_TYPE7_COLOR0) = gfp_mul(v, 255.0f, 0x800A6138u); }

/* 0x800A6148  Ninth shading constant (no reader identified yet). */
void MBSetShade4EBC(float v) { GVAR(float, G_SHADE_4EBC) = gfp_mul(v, 255.0f, 0x800A6150u); }

/* 0x800A6160
 * Colour the frame buffer is cleared to.  The components are not masked: a
 * value above 255 spills into the next component, as in the original. */
void MBSetClearColor(uint32_t r, uint32_t g, uint32_t b) { GVAR(uint32_t, G_MB_CLEAR_COLOR) = (r << 16) | (g << 8) | b; }

/* 0x800A61C4  Ambient level of lit geometry (same as MBSetShadeLitOffset). */
void MBSetAmbient(float v) { MBSetShadeLitOffset(v); }

/* 0x800A61E0  Ambient level of pre-lit geometry (same as MBSetShadePrelitOffset). */
void MBSetPrelitAmbient(float v) { MBSetShadePrelitOffset(v); }
