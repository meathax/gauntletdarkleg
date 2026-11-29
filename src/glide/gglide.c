/* Glide 2.x "gglide.c": the state-setting entry points (blend, depth, fog, clip, combine, buffer swap ...).
 * Each one updates the shadow of a Voodoo register in the current GC and appends the register write to the
 * command FIFO (see glide.h).  Argument names follow the public Glide 2.4 API. */
#include "gdl_fp.h"
#include "glide_api.h"
#ifdef GDL_NATIVE_RENDERER
#include "native_renderer.h"
#include <stdlib.h>
#endif
#include <string.h>

/* ---- globals of the Glide root (0x80258210, one GC pointer + per-board data) ---- */
#define G_GR_ROOT 0x80258210u         /* base of the root structure; boards are 0x31424 bytes apart from here */
#define G_GR_SHUTDOWN_FLAG 0x80258224u /* cleared by grGlideShutdown */
#define G_GR_INITIALIZED 0x80258238u  /* non-zero once grGlideInit ran */
#define G_GR_SWAP_WAIT 0x80258264u    /* non-zero: grBufferSwap first calls the vertical-retrace wait routine */
#define G_GR_SWAP_INTERVAL 0x80258268u /* >= 0: forces the swap interval */
#define G_GR_HW_TYPE 0x80258274u      /* 1 = the board type whose dither-subtract bit is left alone (grDitherMode) */
#define G_GR_SWAP_COUNT 0x80258290u   /* number of buffer swaps issued (printed by the shutdown statistics) */
#define G_GR_NUM_BOARDS 0x802582CCu   /* number of boards */
#define GR_BOARD_STRIDE 0x31424u

#define FN_GR_SST_SELECT 0x80105510u  /* grSstSelect(board) */
#define FN_GR_SST_WIN_CLOSE 0x80102184u /* grSstWinClose (module gsst) */
#define FN_GR_SHUTDOWN_STATS 0x80104248u /* statistics printout of the shutdown (module gu_misc) */
#define FN_SST_CLOSE_B 0x8010DB10u    /* two driver calls on the board's handle during shutdown (called with (handle, 0)) */
#define FN_SST_CLOSE_A 0x8010CDB8u    /* ... and (handle) */
#define FN_GR_SWAP_WAIT 0x8010642Cu   /* 8-byte routine called before a swap while G_GR_SWAP_WAIT is set */
#define FN_GR_UPDATE_STATE 0x80100378u /* recompute the derived state words of the GC (module glfb) */
#define FN_GR_UPDATE_PARAM_INDEX 0x801004A0u
#define FN_GR_SWIZZLE_COLOR 0x80104574u /* _grSwizzleColor(uint32_t *color): colour format conversion in place */

#define SRC(line) STR_GGLIDE_C, (line)

/* Bridges kept until the callee is C. */
extern void glfb_80100378(void); /* 0x80100378 (module glfb) */
extern void _grUpdateParamIndex(uint32_t index, int32_t flag);
extern void _grSwizzleColor(uint32_t *color);
extern uint32_t grBufferNumPending(void);
extern void grFogMode(uint32_t mode);
extern void grDepthBufferMode(int32_t mode);
extern void grDepthBiasLevel(uint32_t level);
extern void grChromakeyMode(int32_t mode);
extern void grAlphaTestFunction(int32_t function);
extern void grAlphaBlendFunction(int32_t rgb_sf, int32_t rgb_df, int32_t alpha_sf, int32_t alpha_df);
extern void _grSliOriginClear(void);

#define FN_GR_SST_STATUS 0x801023D0u /* grSstStatus: reads the status register of the board; a model in the harness */
static uint32_t sst_status(void)
{
    return gdl_call_i4(FN_GR_SST_STATUS, 0, 0, 0, 0);
}

/* 0x800FE6A4 grAlphaBlendFunction(rgb_sf, rgb_df, alpha_sf, alpha_df): alphaMode bits 8..23, blend-enable bit 4
 * (clear only when the function is the identity: source ONE, destination ZERO for colour and alpha). */
void grAlphaBlendFunction(int32_t rgb_sf, int32_t rgb_df, int32_t alpha_sf, int32_t alpha_df)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t mode = GC(gc, GC_ALPHAMODE);
    if (alpha_sf != 4 && alpha_sf != 0)
        alpha_sf = 4;
    if (alpha_df != 4 && alpha_df != 0)
        alpha_df = 0;
    if (rgb_sf != 4 || rgb_df != 0 || alpha_sf != 4 || alpha_df != 0)
        mode |= 0x10;
    else
        mode &= ~0x10u;
    mode = (mode & 0xFF0000FFu) | ((uint32_t)rgb_sf << 8) | ((uint32_t)rgb_df << 12) | ((uint32_t)alpha_sf << 16) |
           ((uint32_t)alpha_df << 20);
    GC(gc, GC_ALPHAMODE) = mode;
    gr_fifo_put1(gc, PKT_ALPHAMODE, mode, SRC(0xA5));
}

/* 0x800FE798 grAlphaCombine(function, factor, local, other, invert): fbzColorPath alpha bits.  Switching the
 * "alpha input needed" bit 27 flushes the pipeline with a NOP command (twice: once before, once within the
 * size check of the register packet, as in the original). */
void grAlphaCombine(uint32_t function, uint32_t factor, int32_t local, int32_t other, int32_t invert)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t old = GC(gc, GC_FBZCOLORPATH);
    uint32_t path = old & 0xF401FF93u;
    uint32_t bits;
    int32_t flushed, bytes;

    if (!(factor & 8))
        path |= 0x400000;
    path |= (factor & 7) << 19 | (uint32_t)local << 5 | (uint32_t)other << 2;
    GC(gc, 0x2FC) = ((factor & 7) == 4 || other == 1);
    GC(gc, 0x2F8) = (local == 0 || other == 0);
    if (invert != 0)
        path |= 0x2000000;
    switch (function) {
    case 0: bits = 0x20000; break;
    case 1: case 2: bits = 0x1020000; break;
    case 4: case 5: bits = 0x1000000; break;
    case 6: bits = 0x40000; break;
    case 7: case 8: bits = 0x1040000; break;
    case 9: case 0x10: bits = 0x1060000; break;
    default: bits = 0; break;
    }
    path |= bits;
    if (GC(gc, 0x304) != 0 || GC(gc, 0x2FC) != 0)
        path |= 0x8000000;
    flushed = ((old & 0x8000000u) != (path & 0x8000000u));
    GC(gc, GC_FBZCOLORPATH) = path;
    if (flushed)
        gr_fifo_put1(gc, PKT_NOP, 0, SRC(0x11C));
    bytes = (flushed + 1) * 4;
    bytes += flushed ? 8 : 4;
    if (GCI(gc, GC_FIFO_ROOM) < bytes)
        gdl_call_i4(FN_GR_MAKE_ROOM, (uint32_t)bytes, STR_GGLIDE_C, 0x122, 0);
    if (flushed) {
        gaddr fifo = GC(gc, GC_FIFO_PTR);
        gdl_hw_write32(fifo, PKT_NOP);
        gdl_hw_write32(fifo + 4u, 0);
        gr_fifo_commit(gc, 8);
    }
    {
        gaddr fifo = GC(gc, GC_FIFO_PTR);
        gdl_hw_write32(fifo, PKT_FBZCOLORPATH);
        gdl_hw_write32(fifo + 4u, path);
        gr_fifo_commit(gc, 8);
    }
    GC(gc, GC_FBZCOLORPATH) = path;
    glfb_80100378();
}

/* 0x800FE9B8 grAlphaControlsITRGBLighting(enable): fbzColorPath bit 7. */
void grAlphaControlsITRGBLighting(int32_t enable)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t path = GC(gc, GC_FBZCOLORPATH);
    path = enable == 0 ? path & 0xFFFFFF7Fu : path | 0x80;
    GC(gc, GC_FBZCOLORPATH) = path;
    gr_fifo_put1(gc, PKT_FBZCOLORPATH, path, SRC(0x14B));
}

/* 0x800FEA4C grAlphaTestFunction(function): alphaMode bits 0..3; GR_CMP_ALWAYS (7) disables the test. */
void grAlphaTestFunction(int32_t function)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t mode = GC(gc, GC_ALPHAMODE) & 0xFFFFFFF0u;
    if (function != 7)
        mode |= 1 | (uint32_t)function << 1;
    GC(gc, GC_ALPHAMODE) = mode;
    gr_fifo_put1(gc, PKT_ALPHAMODE, mode, SRC(0x163));
}

/* 0x800FEAE8 grAlphaTestReferenceValue(value): alphaMode bits 24..31. */
void grAlphaTestReferenceValue(int32_t value)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t mode = GC(gc, GC_ALPHAMODE) & 0xFFFFFFu | (uint32_t)value << 24;
    GC(gc, GC_ALPHAMODE) = mode;
    gr_fifo_put1(gc, PKT_ALPHAMODE, mode, SRC(0x17A));
}

/* 0x800FEB7C grBufferClear(color, alpha, depth): a fast-fill clear.  The colour is converted to the board format;
 * while a clear is wanted the constant colour 1 and zaColor are loaded with the clear values, the fast-fill command
 * (0x208264 packet: zaColor, fastfillCMD... see gglide.c line 601) issued and the registers restored. */
void grBufferClear(uint32_t color, int32_t alpha, uint32_t depth)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t za_old = GC(gc, GC_ZACOLOR);
    uint32_t fbz = GC(gc, GC_FBZMODE);
    uint32_t color1 = GC(gc, GC_COLOR1);
    uint32_t color_needed = (fbz >> 9) & 1; /* fbzMode bit 9: RGB buffer write enabled */
    int32_t depth_needed = 0;
    uint32_t za = za_old;

    if (color_needed)
        _grSwizzleColor(&color);
    if (fbz & 0x400) { /* depth buffer write enabled */
        if (fbz & 0x40000) {
            za = (za_old & 0xFFFFFFu) | (uint32_t)alpha << 24;
            depth_needed = 1;
        } else if (fbz & 0x10) {
            za = (za_old & 0xFFFF0000u) | (depth & 0xFFFFu);
            depth_needed = 1;
        }
    }
    if (color_needed || depth_needed) {
        gaddr fifo;
        if (GCI(gc, GC_FIFO_ROOM) < 0xC)
            gdl_call_i4(FN_GR_MAKE_ROOM, 0xC, STR_GGLIDE_C, 0x259, 0);
        fifo = GC(gc, GC_FIFO_PTR);
        gdl_hw_write32(fifo, 0x208264u);
        gdl_hw_write32(fifo + 4u, za);
        gdl_hw_write32(fifo + 8u, color);
        gr_fifo_commit(gc, 12);
        if (GCI(gc, GC_FIFO_ROOM) < 0x10)
            gdl_call_i4(FN_GR_MAKE_ROOM, 0x10, STR_GGLIDE_C, 0x260, 0);
        fifo = GC(gc, GC_FIFO_PTR);
        gdl_hw_write32(fifo, 0x104824Cu);
        gdl_hw_write32(fifo + 4u, 1);
        gdl_hw_write32(fifo + 8u, za_old);
        gdl_hw_write32(fifo + 12u, color1);
        gr_fifo_commit(gc, 16);
    }
}

/* 0x800FED4C _grSliOriginClear: after a swap in SLI mode, re-clear the origin: clip rectangle and fbzMode with the
 * origin bit, a fast fill, then everything restored. */
void _grSliOriginClear(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr fifo;
    int32_t room;

    if (GCI(gc, GC_FIFO_ROOM) < 0x10)
        gdl_call_i4(FN_GR_MAKE_ROOM, 0x10, STR_GGLIDE_C, 0x293, 0);
    fifo = GC(gc, GC_FIFO_PTR);
    gdl_hw_write32(fifo, 0x8018234u);
    gdl_hw_write32(fifo + 4u, GC(gc, 0x33C));
    gdl_hw_write32(fifo + 8u, 1);
    gdl_hw_write32(fifo + 12u, 0);
    gr_fifo_commit(gc, 16);
    if (GCI(gc, GC_FIFO_ROOM) < 0xC)
        gdl_call_i4(FN_GR_MAKE_ROOM, 0xC, STR_GGLIDE_C, 0x29C, 0);
    fifo = GC(gc, GC_FIFO_PTR);
    gdl_hw_write32(fifo, 0x108224u);
    gdl_hw_write32(fifo + 4u, GC(gc, GC_FBZMODE) & 0xFFFDFFFFu | 0x200u);
    gdl_hw_write32(fifo + 8u, 1);
    gr_fifo_commit(gc, 12);
    if (GCI(gc, GC_FIFO_ROOM) < 8)
        gdl_call_i4(FN_GR_MAKE_ROOM, 8, STR_GGLIDE_C, 0x2A7, 0);
    fifo = GC(gc, GC_FIFO_PTR);
    gdl_hw_write32(fifo, PKT_FBZMODE);
    gdl_hw_write32(fifo + 4u, GC(gc, GC_FBZMODE));
    gr_fifo_commit(gc, 8);
    room = GCI(gc, GC_FIFO_ROOM);
    if (room < 0x10)
        gdl_call_i4(FN_GR_MAKE_ROOM, 0x10, STR_GGLIDE_C, 0x2AB, 0);
    fifo = GC(gc, GC_FIFO_PTR);
    gdl_hw_write32(fifo, 0x8018234u);
    gdl_hw_write32(fifo + 4u, GC(gc, GC_CLIP_LR));
    gdl_hw_write32(fifo + 8u, GC(gc, GC_CLIP_BT));
    gdl_hw_write32(fifo + 12u, GC(gc, GC_COLOR1));
    gr_fifo_commit(gc, 16);
    GCI(gc, 0x394) -= 1;
}

/* 0x800FEF34 grBufferSwap(interval): wait until at most 6 swaps are pending, write the swap command both directly
 * to the FBI register (0x128: bit 0 = wait for retrace, the interval - 1 above it) and to the FIFO, finish an SLI
 * origin clear when one is armed, and count the swap.  Does nothing in single-buffer mode (GC+0x390). */
void grBufferSwap(int32_t interval)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
#ifdef GDL_NATIVE_RENDERER
    if (gdl_native_renderer_enabled()) {
        static uint64_t sequence;
        if (!gdl_native_renderer_swap((uint32_t)interval, ++sequence))
            abort();
        return;
    }
#endif
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr fbi = GC(gc, GC_FBI);
    uint32_t cmd, wait;

    if (GC(gc, 0x390) == 0) {
        if (GVAR(uint32_t, G_GR_SWAP_WAIT) != 0)
            gdl_call_i4(FN_GR_SWAP_WAIT, 0, 0, 0, 0);
        if (GVAR(int32_t, G_GR_SWAP_INTERVAL) >= 0)
            interval = GVAR(int32_t, G_GR_SWAP_INTERVAL);
        while ((int32_t)grBufferNumPending() > 6)
            ;
        wait = interval > 0;
        if (interval > 0)
            interval -= 1;
        cmd = (uint32_t)interval << 1 | wait;
        gdl_hw_write32(fbi + 0x128u, cmd);
        gr_fifo_put1(gc, PKT_SWAPBUFFER, cmd, SRC(0x2FC));
        if (GC(gc, 0x394) != 0)
            _grSliOriginClear();
        sst_status();
        GVAR(int32_t, G_GR_SWAP_COUNT) += 1;
    }
}

/* 0x800FF04C grBufferNumPending: swaps still queued, status bits 28..30. */
uint32_t grBufferNumPending(void)
{
    return sst_status() >> 28 & 7;
}

/* 0x800FF070 grChromakeyMode(mode): fbzMode bit 1 (GR_CHROMAKEY_ENABLE = 1). */
void grChromakeyMode(int32_t mode)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t fbz = mode == 1 ? GC(gc, GC_FBZMODE) | 2 : GC(gc, GC_FBZMODE) & 0xFFFFFFFDu;
    GC(gc, GC_FBZMODE) = fbz;
    gr_fifo_put1(gc, PKT_FBZMODE, fbz, SRC(0x359));
}

/* 0x800FF108 grChromakeyValue(color): the key colour in the board's colour format. */
void grChromakeyValue(uint32_t color)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    _grSwizzleColor(&color);
    GC(gc, GC_CHROMAKEY) = color;
    gr_fifo_put1(gc, PKT_CHROMAKEY, color, SRC(0x36C));
}

/* 0x800FF190 _grClipNormalizeAndGenerateRegValues: clamp the rectangle to the board's screen size (GC+0x33C /
 * +0x340) and pack clipLeftRight / clipBottomTop (low coordinate in the upper half). */
void _grClipNormalizeAndGenerateRegValues(uint32_t minx, uint32_t miny, uint32_t maxx, uint32_t maxy, uint32_t *lr,
                                          uint32_t *bt)
{
    gaddr gc = GVAR(gaddr, G_GR_GC);
    if (GC(gc, 0x33C) < maxx)
        maxx = GC(gc, 0x33C);
    if (maxx < minx)
        minx = maxx;
    if (GC(gc, 0x340) < maxy)
        maxy = GC(gc, 0x340);
    if (maxy < miny)
        miny = maxy;
    *lr = minx << 16 | maxx;
    *bt = miny << 16 | maxy;
}

/* unsigned 32-bit integer -> float the way the original converts it: through a double, plus 2^32 when negative */
static float gr_u32_to_float(int32_t v)
{
    double d = (double)v;
    if (v < 0)
        d = d + 4294967296.0;
    return (float)d;
}

/* 0x800FF1E4 grClipWindow(minx, miny, maxx, maxy): clip registers and the float copies (+0x32C..+0x338). */
void grClipWindow(int32_t minx, int32_t miny, int32_t maxx, int32_t maxy)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr fifo_gc;
    gaddr fifo;
    uint32_t lr, bt;

    _grClipNormalizeAndGenerateRegValues((uint32_t)minx, (uint32_t)miny, (uint32_t)maxx, (uint32_t)maxy, &lr, &bt);
    if (GCI(gc, GC_FIFO_ROOM) < 12)
        gdl_call_i4(FN_GR_MAKE_ROOM, 12, STR_GGLIDE_C, 0x3B0, 0);
    fifo_gc = GVAR(gaddr, G_GR_GC);
    fifo = GC(fifo_gc, GC_FIFO_PTR);
    gdl_hw_write32(fifo, 0x18234u);
    gdl_hw_write32(fifo + 4u, lr);
    gdl_hw_write32(fifo + 8u, bt);
    GC(fifo_gc, GC_FIFO_PTR) = fifo + 12u;
    GCI(fifo_gc, GC_FIFO_ROOM) = (int32_t)((uint32_t)GCI(fifo_gc, GC_FIFO_ROOM) - 12u);
    GC(gc, GC_CLIP_LR) = lr;
    GC(gc, GC_CLIP_BT) = bt;
    GVAR(float, gc + 0x32C) = gr_u32_to_float(minx);
    GVAR(float, gc + 0x334) = gr_u32_to_float(maxx);
    GVAR(float, gc + 0x330) = gr_u32_to_float(miny);
    GVAR(float, gc + 0x338) = gr_u32_to_float(maxy);
}

/* 0x800FF360 grColorCombine(function, factor, local, other, invert): fbzColorPath colour bits, the same flush
 * protocol as grAlphaCombine. */
void grColorCombine(uint32_t function, uint32_t factor, int32_t local, uint32_t other, int32_t invert)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t old = GC(gc, GC_FBZCOLORPATH);
    uint32_t base = old & 0xF7FE00ECu;
    uint32_t path = base | 0x4000000;
    int32_t flushed, bytes;

    if (!(factor & 8))
        path = base | 0x4002000;
    path = path | (factor & 7) << 10 | (uint32_t)local << 4 | other;
    GC(gc, 0x304) = ((factor & 7) == 4 || other == 1);
    GC(gc, 0x300) = (local == 0 || other == 0);
    if (invert != 0)
        path |= 0x10000;
    switch (function) {
    case 0: path |= 0x100; break;
    case 1: path |= 0x4100; break;
    case 2: path |= 0x8100; break;
    case 4: path |= 0x4000; break;
    case 5: path |= 0x8000; break;
    case 6: path |= 0x200; break;
    case 7: path |= 0x4200; break;
    case 8: path |= 0x8200; break;
    case 9: path |= 0x4300; break;
    case 0x10: path |= 0x8300; break;
    default: break;
    }
    if (GC(gc, 0x304) != 0 || GC(gc, 0x2FC) != 0)
        path |= 0x8000000;
    flushed = ((old & 0x8000000u) != (path & 0x8000000u));
    GC(gc, GC_FBZCOLORPATH) = path;
    if (flushed)
        gr_fifo_put1(gc, PKT_NOP, 0, SRC(0x444));
    bytes = (flushed + 1) * 4;
    bytes += flushed ? 8 : 4;
    if (GCI(gc, GC_FIFO_ROOM) < bytes)
        gdl_call_i4(FN_GR_MAKE_ROOM, (uint32_t)bytes, STR_GGLIDE_C, 0x44A, 0);
    if (flushed) {
        gaddr fifo = GC(gc, GC_FIFO_PTR);
        gdl_hw_write32(fifo, PKT_NOP);
        gdl_hw_write32(fifo + 4u, 0);
        gr_fifo_commit(gc, 8);
    }
    {
        gaddr fifo = GC(gc, GC_FIFO_PTR);
        gdl_hw_write32(fifo, PKT_FBZCOLORPATH);
        gdl_hw_write32(fifo + 4u, path);
        gr_fifo_commit(gc, 8);
    }
    glfb_80100378();
}

/* 0x800FF598 grColorMask(rgb, alpha): fbzMode bit 9 (RGB write) and, unless the depth buffer is in alpha mode or
 * the board is type 3, bits 10 and 18 (alpha write). */
void grColorMask(int32_t rgb, int32_t alpha)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t fbz = rgb == 0 ? GC(gc, GC_FBZMODE) & 0xFFFFFDFFu : GC(gc, GC_FBZMODE) | 0x200;
    if ((fbz & 0x10) == 0) {
        if (GC(gc, 0x31C) == 3) {
            GC(gc, GC_FBZMODE) = fbz;
        } else {
            fbz = alpha == 0 ? fbz & 0xFFFBFBFFu : fbz | 0x40400;
            GC(gc, GC_FBZMODE) = fbz;
        }
    } else {
        GC(gc, GC_FBZMODE) = fbz;
    }
    gr_fifo_put1(gc, PKT_FBZMODE, fbz, SRC(0x482));
}

/* 0x800FF668 grConstantColorValue(color): colour 0 and 1 (in the board format), one 3-word packet. */
void grConstantColorValue(uint32_t color)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr fifo_gc;
    _grSwizzleColor(&color);
    if (GCI(gc, GC_FIFO_ROOM) < 12)
        gdl_call_i4(FN_GR_MAKE_ROOM, 12u, STR_GGLIDE_C, 0x494u, 0u);
    fifo_gc = GVAR(gaddr, G_GR_GC);
    const gaddr fifo = GC(fifo_gc, GC_FIFO_PTR);
    gdl_hw_write32(fifo, 0x1828Cu);
    gdl_hw_write32(fifo + 4u, color);
    gdl_hw_write32(fifo + 8u, color);
    gr_fifo_commit(fifo_gc, 12);
    GC(gc, GC_COLOR0) = color;
    GC(gc, GC_COLOR1) = color;
}

static uint32_t gr_f32_bits(float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

/* 0x800FF718 grConstantColorValue4(a, r, g, b): the four floats for the ITRGB lighting constants; the last three
 * are sent as a 4-word packet when GC+0x308 is set. */
void grConstantColorValue4(float a, float r, float g, float b)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    int32_t send = GCI(gc, 0x308);
    GVAR(float, gc + 0x344) = a;
    GVAR(float, gc + 0x348) = r;
    GVAR(float, gc + 0x34C) = g;
    GVAR(float, gc + 0x350) = b;
    if (send != 0) {
        gaddr fifo = gr_fifo_reserve_bus(gc, 16, SRC(0x4B3));
        gdl_hw_write32(fifo, 0x38144u);
        gdl_hw_write32(fifo + 4u, gr_f32_bits(r));
        gdl_hw_write32(fifo + 8u, gr_f32_bits(g));
        gdl_hw_write32(fifo + 12u, gr_f32_bits(b));
        gr_fifo_commit(gc, 16);
    }
}

/* 0x800FF7E4 grCullMode(mode) */
void grCullMode(int32_t mode)
{
    gaddr gc = GVAR(gaddr, G_GR_GC);
    GC(gc, GC_CULL_MODE) = (uint32_t)mode;
    _grUpdateParamIndex(GC(gc, 0x35C), mode);
}

/* 0x800FF810 grDepthBiasLevel(level): the low half of zaColor. */
void grDepthBiasLevel(uint32_t level)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t za = GC(gc, GC_ZACOLOR) & 0xFFFF0000u | (level & 0xFFFF);
    GC(gc, GC_ZACOLOR) = za;
    gr_fifo_put1(gc, PKT_ZACOLOR, za, SRC(0x4E7));
}

/* 0x800FF8A0 grDepthBufferFunction(function): fbzMode bits 5..7.  (The FIFO write comes before the shadow is
 * updated.) */
void grDepthBufferFunction(int32_t function)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t fbz = GC(gc, GC_FBZMODE) & 0xFFFFFF1Fu | (uint32_t)function << 5;
    gr_fifo_put1(gc, PKT_FBZMODE, fbz, SRC(0x4FD));
    GC(gc, GC_FBZMODE) = fbz;
}

/* 0x800FF930 grDepthBufferMode(mode): GR_DEPTHBUFFER_DISABLE 0, ZBUFFER 1, WBUFFER 2, ZBUFFER_COMPARE_TO_BIAS 3,
 * WBUFFER_COMPARE_TO_BIAS 4: fbzMode bits 3, 4, 16, 20. */
void grDepthBufferMode(int32_t mode)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t fbz = GC(gc, GC_FBZMODE) & 0xFFEEFFE7u;
    switch (mode) {
    case 1: fbz |= 0x10010; break;
    case 2: fbz |= 0x10018; break;
    case 3: fbz |= 0x100010; break;
    case 4: fbz |= 0x100018; break;
    default: break;
    }
    GC(gc, GC_FBZMODE) = fbz;
    gr_fifo_put1(gc, PKT_FBZMODE, fbz, SRC(0x537));
    glfb_80100378();
}

/* 0x800FFA10 grDepthMask(enable): fbzMode bit 10. */
void grDepthMask(int32_t enable)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t fbz = enable == 0 ? GC(gc, GC_FBZMODE) & 0xFFFFFBFFu : GC(gc, GC_FBZMODE) | 0x400;
    GC(gc, GC_FBZMODE) = fbz;
    gr_fifo_put1(gc, PKT_FBZMODE, fbz, SRC(0x56B));
}

/* 0x800FFAA4 grDisableAllEffects: every effect off (blend identity, no alpha test, no chroma key, no depth bias,
 * no depth buffer, no fog). */
void grDisableAllEffects(void)
{
    grAlphaBlendFunction(4, 0, 4, 0);
    grAlphaTestFunction(7);
    grChromakeyMode(0);
    grDepthBiasLevel(0);
    grDepthBufferMode(0);
    grFogMode(0);
}

/* 0x800FFAF4 grDitherMode(mode): GR_DITHER_DISABLE 0, 2x2 1, 4x4 2: fbzMode bits 8, 11, 19 (bit 19, the dither
 * subtraction, is kept on the one board type that has it fixed). */
void grDitherMode(int32_t mode)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t keep = GVAR(int32_t, G_GR_HW_TYPE) == 1 ? 0xFFFFF6FFu : 0xFFF7F6FFu;
    uint32_t fbz = GC(gc, GC_FBZMODE) & keep;
    if (mode == 1)
        fbz |= 0x900;
    else if (mode == 2)
        fbz |= 0x80100;
    GC(gc, GC_FBZMODE) = fbz;
    gr_fifo_put1(gc, PKT_FBZMODE, fbz, SRC(0x5A0));
}

/* 0x800FFBD0 grFogMode(mode): bits 0..7 of the mode select (GR_FOG_DISABLE 0, WITH_TABLE 1, WITH_ITERATED_ALPHA 2,
 * WITH_ITERATED_Z 3) plus the modifier flags 0x100 (add) and 0x200 (mult); always ORs in 0xC0. */
void grFogMode(uint32_t mode)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t sel = mode & 0xFF;
    uint32_t fog = GC(gc, GC_FOGMODE) & 0xFFFFFFC0u;
    if (sel == 1)
        fog |= 9;
    else if (sel > 1) {
        if (sel == 2)
            fog |= 1;
        else if (sel == 3)
            fog |= 0x11;
    }
    if (mode & 0x100)
        fog |= 4;
    if (mode & 0x200)
        fog |= 2;
    GC(gc, GC_FOGMODE) = fog | 0xC0;
    gr_fifo_put1(gc, 0x10211u, fog | 0xC0, SRC(0x5D6));
    glfb_80100378();
}

/* 0x800FFCC0 grFogColorValue(color) */
void grFogColorValue(uint32_t color)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    _grSwizzleColor(&color);
    GC(gc, GC_FOGCOLOR) = color;
    gr_fifo_put1(gc, 0x10259u, color, SRC(0x5EC));
}

/* 0x800FFD48 grFogTable(table): 64 one-byte fog values become 32 register words, each holding two consecutive
 * entries and the (x4) difference to the next one (the last word has no next entry); one 33-word packet to the
 * fog table registers (0x2C0). */
void grFogTable(const uint8_t *table)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t reg = 0x2C0;
    int32_t base = 0;
    do {
        gaddr fifo = gr_fifo_reserve_bus(gc, 0x84, SRC(0x602));
        const uint8_t *e = table;
        int32_t k;
        gdl_hw_write32(fifo, reg | 0x208001u);
        for (k = 0; k < 0x20; k++) {
            uint32_t lo = e[0];
            uint32_t hi = e[1];
            uint32_t next = hi;
            if (base + k != 0x1F)
                next = e[2];
            gdl_hw_write32(fifo + 4u * (uint32_t)(k + 1),
                           hi << 24 | ((next - hi) * 4 & 0xFF) << 16 | lo << 8 | ((hi - lo) * 4 & 0xFF));
            e += 2;
        }
        table = e;
        reg += 0x100;
        gr_fifo_commit(gc, 0x84);
        base += 0x20;
    } while (base < 0x20);
}

/* 0x800FFE84 grGlideShutdown: close every board and release its driver handles, print the statistics. */
void grGlideShutdown(void)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr board;
    int32_t i;

    GVAR(uint32_t, G_GR_SHUTDOWN_FLAG) = 0;
    if (GVAR(uint32_t, G_GR_INITIALIZED) != 0) {
        board = G_GR_ROOT;
        for (i = 0; i < GVAR(int32_t, G_GR_NUM_BOARDS); i++) {
            gdl_call_i4(FN_GR_SST_SELECT, (uint32_t)i, 0, 0, 0);
            gdl_call_i4(FN_GR_SST_WIN_CLOSE, 0, 0, 0, 0);
            GVAR(uint32_t, board + 0x31504) = 0;
            GVAR(uint32_t, board + 0x31500) = 0;
            board += GR_BOARD_STRIDE;
        }
        board = G_GR_ROOT;
        for (i = 0; i < GVAR(int32_t, G_GR_NUM_BOARDS); i++) {
            gdl_call_i4(FN_SST_CLOSE_B, GVAR(uint32_t, board + 0xE4), 0, 0, 0);
            gdl_call_i4(FN_SST_CLOSE_A, GVAR(uint32_t, board + 0xE4), 0, 0, 0);
            board += GR_BOARD_STRIDE;
        }
        gdl_call_i4(FN_GR_SHUTDOWN_STATS, 0, 0, 0, 0);
        GC(gc, 0x3DC) = 0xFF;
        GC(gc, 0x3E0) = 0xFF;
    }
}

/* 0x800FFF8C _grFlushCommonStateRegs: re-send the common state registers (fbzColorPath .. chromaKey: 10 words
 * from GC+0x260 under one header, then colour 0 / colour 1 and the word before them from GC+0x28C). */
void _grFlushCommonStateRegs(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr fifo = gr_fifo_reserve_bus(gc, 0x3C, SRC(0x67C));
    int32_t k;
    gdl_hw_write32(fifo, 0xE3F820Cu);
    for (k = 0; k < 10; k++)
        gdl_hw_write32(fifo + 4u * (uint32_t)(1 + k), GC(gc, 0x260 + 4 * k));
    gr_fifo_commit(gc, 0x2C);
    gc = GVAR(gaddr, G_GR_GC);
    fifo = GC(gc, GC_FIFO_PTR);
    gdl_hw_write32(fifo, 0x38284u);
    gdl_hw_write32(fifo + 4u, GC(gc, 0x28C));
    gdl_hw_write32(fifo + 8u, GC(gc, 0x290));
    gdl_hw_write32(fifo + 12u, GC(gc, 0x294));
    gr_fifo_commit(gc, 0x10);
}

/* 0x801000D0 grGlideSetState(state): load a saved state block (0x42 words copied to GC+0x24C), re-send the common
 * registers and the per-TMU texture registers. */
void grGlideSetState(const uint32_t *state)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t *dst;
    int32_t k, t, ntmu;

    if (((GC(gc, GC_FBZCOLORPATH) ^ state[5]) >> 27 & 1) != 0)
        gr_fifo_put1(gc, PKT_NOP, 0, SRC(0x6B2));
    dst = GPTR(uint32_t, gc + 0x24C);
    for (k = 0; k < 0x40; k++)
        dst[k] = state[k];
    dst[0x40] = state[0x40];
    dst[0x41] = state[0x41];
    _grFlushCommonStateRegs();
    ntmu = GCI(gc, 1000);
    if (GCI(gc, GC_FIFO_ROOM) < ntmu << 5) {
        gdl_call_i4(FN_GR_MAKE_ROOM, (uint32_t)(ntmu << 5), STR_GGLIDE_C, 0x6BE, 0);
        ntmu = GCI(gc, 1000);
    }
    if (0 < ntmu) {
        t = 0;
        do {
            gaddr fifo = GC(gc, GC_FIFO_PTR);
            gdl_hw_write32(fifo, (2u << (t & 0x1F)) << 11 | 0x3F8604u);
            for (k = 0; k < 7; k++)
                gdl_hw_write32(fifo + 4u * (uint32_t)(1 + k), GC(gc, 0x298 + 0x30 * t + 4 * k));
            gr_fifo_commit(gc, 0x20);
            t++;
        } while (t < GCI(gc, 1000));
    }
    glfb_80100378();
}

/* 0x801002A4 grRenderBuffer(buffer): fbzMode bit 14 (back buffer).  The room check comes first. */
void grRenderBuffer(int32_t buffer)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);
    gaddr fifo;
    uint32_t fbz;
    if (GCI(gc, GC_FIFO_ROOM) < 8)
        gdl_call_i4(FN_GR_MAKE_ROOM, 8, STR_GGLIDE_C, 0x6F1, 0);
    fbz = GC(gc, GC_FBZMODE) & 0xFFFF3FFFu;
    if (buffer != 0)
        fbz |= 0x4000;
    fifo = GC(gc, GC_FIFO_PTR);
    gdl_hw_write32(fifo, PKT_FBZMODE);
    gdl_hw_write32(fifo + 4u, fbz);
    gr_fifo_commit(gc, 8);
    GC(gc, GC_FBZMODE) = fbz;
}

/* 0x8010033C grCheckForRoom(n): request n+4 bytes when signed FIFO room is short. */
void grCheckForRoom(int32_t n)
{
    gaddr gc = GVAR(gaddr, G_GR_GC);
    uint32_t required = (uint32_t)n + 4u;
    if (GCI(gc, GC_FIFO_ROOM) < (int32_t)required)
        gdl_call_i4(FN_GR_MAKE_ROOM, required, 0x8014FF98u, 0x736u, 0u);
}

/* 0x80102184 grSstWinClose: release the active context and restore saved board state. */
void FUN_80102184(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr gc = GVAR(gaddr, G_GR_GC);

    if (gc != 0u && GC(gc, 0x3141Cu) != 0u) {
        gdl_guest_regs notify = { { GC(gc, 0u), 0x01000000u, 1u, 0u } };
        gdl_guest_call(0x800FB8E4u, &notify);

        gdl_guest_regs select = { { GC(gc, 4u), 0u, 0u, 0u } };
        gdl_guest_call(0x800FB934u, &select);

        gdl_guest_regs reset = { { GC(gc, 4u), 0u, 0u, 0u } };
        reset.stack[0] = 0u;
        reset.stack[1] = 0u;
        reset.stack_words = 2u;
        gdl_guest_call(0x800FCB24u, &reset);

        gdl_guest_regs refresh = { { GC(gc, 4u), 0u, 0u, 0u } };
        gdl_guest_call(0x800FB934u, &refresh);

        gdl_guest_regs close_board = { { GC(gc, 0u), 0u, 0u, 0u } };
        gdl_guest_call(0x8010DB10u, &close_board);

        gdl_guest_regs close_handle = { { GC(gc, 4u), 0u, 0u, 0u } };
        gdl_guest_call(0x8010CDB8u, &close_handle);

        GC(gc, 0x31420u) = 0u;
        if (GC(gc, 0x3F4u) != 0u)
            GC(gc, 0x62844u) = 0u;

        if (GC(gc, 0x3F8u) != 0u) {
            uint32_t saved;
            saved = GC(gc, 0u);
            GC(gc, 0u) = GC(gc, 0x31424u);
            GC(gc, 0x31424u) = saved;
            saved = GC(gc, 4u);
            GC(gc, 4u) = GC(gc, 0x31428u);
            GC(gc, 0x31428u) = saved;
            saved = GC(gc, 8u);
            GC(gc, 8u) = GC(gc, 0x3142Cu);
            GC(gc, 0x3142Cu) = saved;
            saved = GC(gc, 0xCu);
            GC(gc, 0xCu) = GC(gc, 0x31430u);
            GC(gc, 0x31430u) = saved;

            if (GC(gc, 0x3F4u) == 0u) {
                GC(gc, 0x3F8u) = 0u;
            } else {
                GC(gc, 0x10u) = GC(gc, 0x31424u);
                GC(gc, 0x31434u) = 0u;
                GC(gc, 0x3F8u) = 0u;
            }
        }
    }

    GC(gc, 0x3141Cu) = 0u;
}

#define FN_GR_STATS_PRINT 0x801067E4u /* severity-filtered Glide statistics formatter */

static void gr_shutdown_stats_emit(uint32_t format, uint32_t arg0, uint32_t arg1,
                                   uint32_t stack_arg0)
{
    gdl_guest_regs args = {0};
    args.a[0] = 0x50u;
    args.a[1] = format;
    args.a[2] = arg0;
    args.a[3] = arg1;
    args.stack[0] = stack_arg0;
    gdl_guest_call(FN_GR_STATS_PRINT, &args);
}

static uint32_t gr_shutdown_stats_u32_ratio_bits(uint32_t numerator, uint32_t denominator)
{
    union { float value; uint32_t bits; } result;
    result.value = (float)numerator / (float)denominator;
    return result.bits;
}

/* 0x80104248: print the Glide shutdown counters without changing their state. */
void FUN_80104248(void)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    uint32_t entry_swaps = GVAR(uint32_t, 0x80258290u);
    uint32_t divisor = (int32_t)entry_swaps > 0 ? entry_swaps : 1u;

    gr_shutdown_stats_emit(0x801501DCu, GVAR(uint32_t, 0x8025828Cu), 0u, 0u);
    gr_shutdown_stats_emit(0x80150218u, GVAR(uint32_t, 0x8025829Cu),
                           GVAR(uint32_t, 0x802582A0u), 0u);
    gr_shutdown_stats_emit(0x80150250u, GVAR(uint32_t, 0x80258290u),
                           GVAR(uint32_t, 0x8025829Cu) / divisor,
                           GVAR(uint32_t, 0x802582A0u) / divisor);
    gr_shutdown_stats_emit(0x8015028Cu, GVAR(uint32_t, 0x80258294u),
                           GVAR(uint32_t, 0x80258294u) / divisor, 0u);
    gr_shutdown_stats_emit(0x801502C4u, GVAR(uint32_t, 0x80258298u),
                           GVAR(uint32_t, 0x80258298u) / divisor, 0u);
    gr_shutdown_stats_emit(0x801502FCu, GVAR(uint32_t, 0x802582A4u),
                           GVAR(uint32_t, 0x802582A8u), 0u);
    gr_shutdown_stats_emit(0x80150334u, GVAR(uint32_t, 0x802582ACu),
                           GVAR(uint32_t, 0x802582B0u), 0u);
    gr_shutdown_stats_emit(0x8015036Cu, GVAR(uint32_t, 0x802582B4u),
                           GVAR(uint32_t, 0x802582B8u), 0u);
    gr_shutdown_stats_emit(0x801503A4u, 0u, 0u, 0u);
    gr_shutdown_stats_emit(0x801503B4u, GVAR(uint32_t, 0x802582BCu), 0u, 0u);
    if (GVAR(uint32_t, 0x802582BCu) != 0u)
        gr_shutdown_stats_emit(0x801503C4u,
                               gr_shutdown_stats_u32_ratio_bits(GVAR(uint32_t, 0x802582C0u),
                                                               GVAR(uint32_t, 0x802582BCu)),
                               0u, 0u);

    gr_shutdown_stats_emit(0x801503DCu, GVAR(uint32_t, 0x802582C4u), 0u, 0u);
    if (GVAR(uint32_t, 0x802582C4u) != 0u)
        gr_shutdown_stats_emit(0x801503ECu,
                               gr_shutdown_stats_u32_ratio_bits(GVAR(uint32_t, 0x802582C8u),
                                                               GVAR(uint32_t, 0x802582C4u)),
                               0u, 0u);
}
