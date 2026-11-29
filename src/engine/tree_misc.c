/* MB renderer: screen size, frame statistics, fog helpers and the text
 * drawing parameters. */
#include "gdl_fp.h"
#include "math/gdl_fpx.h"
#include "mb_tree.h"

/* int f(int) returning a float in f0 */
static inline uint32_t gdl_call_i4_f0(gaddr fn, uint32_t a0)
{
    gdl_guest_regs r = { { a0, 0, 0, 0 } };
    gdl_guest_call(fn, &r);
    return r.f0;
}

#define G_SCREEN_W 0x8021D1F0u /* int: frame-buffer width */
#define G_SCREEN_H 0x8021D1F8u /* int: frame-buffer height */

/* 0x800AA558 */
void MBSetScreenSize(int32_t width, int32_t height)
{
    GVAR(int32_t, G_SCREEN_W) = width;
    GVAR(int32_t, G_SCREEN_H) = height;
}

/* 0x800AB050
 * Average number of timer ticks per frame since the last reset, divided by
 * divisor; 0 when no frame has been counted.  With reset the counters are
 * cleared (only when there was something to report). */
float MBFrameTicksAverage(int32_t reset, int32_t divisor)
{
    int32_t frames = GVAR(int32_t, G_MB_TICK_FRAMES);
    float average;

    if (frames == 0)
        return 0.0f;
    FX_DECL(fx);
    const float sum = FX_CVT_S_W(fx, 0x800AB078u, GVAR(int32_t, G_MB_TICK_SUM));
    const float count = FX_CVT_S_W(fx, 0x800AB084u, (int32_t)((uint32_t)divisor * (uint32_t)frames));
    average = FX_DIV(fx, 0x800AB08Cu, sum, count);
    if (reset) {
        GVAR(int32_t, G_MB_TICK_FRAMES) = 0;
        GVAR(int32_t, G_MB_TICK_SUM) = 0;
    }
    FX_RETURN(fx, average);
}

/* 0x800AB550
 * Clear the 24 per-frame counters. */
void MBResetStats(void)
{
    uint32_t *stats = GPTR(uint32_t, G_MB_STATS);
    int i;

    for (i = 0; i < 24; i++)
        stats[i] = 0;
}

/* 0x800ABEEC
 * Fog density curve.  t is the position 0..1 along the fog range.
 * mode 1: constant one half; mode 2: linear; mode 3: exponential with rate k,
 * normalised to 1 at t = 1; anything else: 0. */
float MBFogCurve(float t, int32_t mode, float k)
{
    if (mode == 1)
        return 0.5f;
    if (mode == 2)
        return t;
    if (mode == 3) {
        FX_DECL(fx);
        const float kt = FX_MUL(fx, 0x800ABF3Cu, k, t);
        FX_SYNC(fx);
        float a = gdl_call_f1(FN_EXP, kt);
        float b = gdl_call_f1(FN_EXP, k);
        FX_RETURN(fx, FX_DIV(fx, 0x800ABF50u, a, b));
    }
    return 0.0f;
}

/* 0x800ABF68
 * Build the 64-entry fog table and switch table fog on.  A table entry is
 * the fog density (0..255) at the W its index stands for: `near_density` up
 * to W = start, `far_density` from W = end on, and in between the curve
 * selected by mode (MBFogCurve) scaled between the two. */
void MBSetFog(uint32_t colour, int32_t mode, float near_density, float far_density, float start, float end, float k)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint8_t *table = GPTR(uint8_t, G_MB_FOG_TABLE);
    int i;

    gdl_guest_frame(0x50); /* the original's frame */

    for (i = 0; i < 64; i++) {
        float w = gdl_bits_float(gdl_call_i4_f0(FN_FOG_TABLE_INDEX_TO_W, (uint32_t)i));
        if (w <= start) {
            table[i] = (uint8_t)(int32_t)near_density;
        } else if (end <= w) {
            table[i] = (uint8_t)(int32_t)far_density;
        } else {
            float t = (w - start) / (end - start);
            float c = MBFogCurve(t, mode, k);
            table[i] = (uint8_t)(int32_t)(c * (far_density - near_density) + near_density);
        }
    }
    gdl_call_i4(FN_GR_FOG_COLOR_VALUE, colour, 0, 0, 0);
    gdl_call_i4(FN_GR_FOG_MODE, 2, 0, 0, 0);
    gdl_call_i4(FN_GR_FOG_TABLE, G_MB_FOG_TABLE, 0, 0, 0);
    GVAR(int32_t, G_MB_FOG_STATE) = 2;
    GVAR(uint32_t, G_MB_FOG_COLOUR) = colour;
    gdl_guest_frame_release();
}

/* 0x800AC098
 * Restore the default fog (density 0 everywhere) once after something
 * requested it. */
void MBFogResetIfRequested(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (GVAR(int32_t, G_MB_FOG_RESET_REQUEST) != 0) {
        gdl_guest_frame(0x28); /* the original's frame: MBSetFog's guest callees run at its stack pointer */
        MBSetFog(0, 0, 0.0f, 0.0f, 0.0f, 52428.0f, 1.0f);
        gdl_guest_frame_release();
        GVAR(int32_t, G_MB_FOG_RESET_REQUEST) = 0;
    }
}

/* ---- text drawing parameters ---- */

/* 0x800ADAB8
 * Default text parameters: white, scale 1. */
void mb_tree_800adab8(void)
{
    GVAR(int32_t, G_MB_TEXT_COUNT) = 0;
    GVAR(int32_t, G_MB_TEXT_POOL_USED) = 0;
    GVAR(int32_t, G_MB_TEXT_204037C) = -1;
    GVAR(int16_t, G_MB_TEXT_S16_224) = 0;
    GVAR(int16_t, G_MB_TEXT_S16_218) = 0;
    GVAR(int32_t, G_MB_TEXT_INT_21C) = 1;
    GVAR(uint32_t, G_MB_TEXT_COLOUR) = 0xFFFFFF;
    GVAR(float, G_MB_TEXT_YSCALE_BASE) = 1.0f;
    GVAR(float, G_MB_TEXT_XSCALE_BASE) = 1.0f;
    GVAR(float, G_MB_TEXT_YSCALE) = 1.0f;
    GVAR(float, G_MB_TEXT_XSCALE) = 1.0f;
}

/* 0x800ADB2C
 * Return to the saved font and to the default text parameters. */
void mb_tree_800adb2c(void)
{
    int32_t saved = GVAR(int32_t, G_MB_TEXT_FONT_SAVED);

    if (GVAR(int32_t, G_MB_TEXT_FONT_CUR) != saved) {
        GVAR(int32_t, G_MB_TEXT_FONT_CUR) = saved;
        GVAR(int32_t, G_MB_TEXT_FONT_DIRTY) = 1;
    }
    mb_tree_800adab8();
}

/* 0x800ADB6C
 * Remember the font in use as the one to return to. */
void mb_tree_800adb6c(void)
{
    GVAR(int32_t, G_MB_TEXT_FONT_SAVED) = GVAR(int32_t, G_MB_TEXT_FONT_CUR);
}

/* 0x800ADB80
 * Font 0 and default text parameters. */
void mb_tree_800adb80(void)
{
    GVAR(int32_t, G_MB_TEXT_FONT_SAVED) = 0;
    GVAR(int32_t, G_MB_TEXT_FONT_CUR) = 0;
    GVAR(int32_t, G_MB_TEXT_COUNT) = 0;
    GVAR(int32_t, G_MB_TEXT_POOL_USED) = 0;
    GVAR(int32_t, G_MB_TEXT_204037C) = -1;
    GVAR(int32_t, G_MB_TEXT_FONT_DIRTY) = 1;
    GVAR(int16_t, G_MB_TEXT_S16_224) = 0;
    GVAR(int16_t, G_MB_TEXT_S16_218) = 0;
    GVAR(int32_t, G_MB_TEXT_INT_21C) = 1;
    GVAR(uint32_t, G_MB_TEXT_COLOUR) = 0xFFFFFF;
    GVAR(float, G_MB_TEXT_YSCALE_BASE) = 1.0f;
    GVAR(float, G_MB_TEXT_XSCALE_BASE) = 1.0f;
    GVAR(float, G_MB_TEXT_YSCALE) = 1.0f;
    GVAR(float, G_MB_TEXT_XSCALE) = 1.0f;
}

/* 0x800AE23C
 * Set the text scale and its base value; a component that is not positive
 * is left alone. */
void mb_tree_800ae23c(float xscale, float yscale)
{
    FX_DECL(fx);
    if (FX_LT(fx, 0x800AE240u, 0.0f, xscale)) {
        GVAR(float, G_MB_TEXT_XSCALE_BASE) = xscale;
        GVAR(float, G_MB_TEXT_XSCALE) = xscale;
    }
    if (FX_LT(fx, 0x800AE258u, 0.0f, yscale)) {
        GVAR(float, G_MB_TEXT_YSCALE_BASE) = yscale;
        GVAR(float, G_MB_TEXT_YSCALE) = yscale;
    }
    FX_SYNC(fx);
}

/* 0x800AE278
 * Set the text scale only. */
void mb_tree_800ae278(float xscale, float yscale)
{
    FX_DECL(fx);
    if (FX_LT(fx, 0x800AE27Cu, 0.0f, xscale))
        GVAR(float, G_MB_TEXT_XSCALE) = xscale;
    if (FX_LT(fx, 0x800AE28Cu, 0.0f, yscale))
        GVAR(float, G_MB_TEXT_YSCALE) = yscale;
    FX_SYNC(fx);
}

/* 0x800AE2B4: set the 16-bit text parameter at G_MB_TEXT_S16_218; returns the old value. */
int16_t mb_tree_800ae2b4(int16_t value)
{
    int16_t old = GVAR(int16_t, G_MB_TEXT_S16_218);

    GVAR(int16_t, G_MB_TEXT_S16_218) = value;
    return old;
}

/* 0x800AE2C4: set the integer text parameter at G_MB_TEXT_INT_21C from a
 * float (truncated); returns the old value as a float. */
float mb_tree_800ae2c4(float value)
{
    int32_t old = GVAR(int32_t, G_MB_TEXT_INT_21C);

    FX_DECL(fx);
    GVAR(int32_t, G_MB_TEXT_INT_21C) = FX_TRUNC_W(fx, 0x800AE2CCu, value);
    FX_RETURN(fx, FX_CVT_S_W(fx, 0x800AE2D8u, old));
}

/* 0x800AE2E4: set the text colour; returns the old one. */
uint32_t mb_tree_800ae2e4(uint32_t colour)
{
    uint32_t old = GVAR(uint32_t, G_MB_TEXT_COLOUR);

    GVAR(uint32_t, G_MB_TEXT_COLOUR) = colour;
    return old;
}

/* 0x800AE2F4: set the text parameter at G_MB_TEXT_204037C; returns the old value. */
uint32_t mb_tree_800ae2f4(uint32_t value)
{
    uint32_t old = GVAR(uint32_t, G_MB_TEXT_204037C);

    GVAR(uint32_t, G_MB_TEXT_204037C) = value;
    return old;
}
