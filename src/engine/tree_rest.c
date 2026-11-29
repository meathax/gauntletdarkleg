/* MB renderer, module mb_tree, part 7 (wave 1): the 2D blit drawing routines, the blit-list node walker, the frame
 * timer helper and the statistics overlay.  See mb_tree.h. */
#include <string.h>
#include "gdl_fp.h"
#include "mb_core.h"
#include "mb_assets.h"
#include "mb_tree.h"
#include "mb_psys.h"
#include "math/gdl_fpx.h"

#define NODE(a) GPTR(MBNode, a)
#define BLIT(a) GPTR(MBBlit, a)

#define G_SCREEN_W 0x8021D1F0u    /* int: frame-buffer width (512) */
#define G_SCREEN_H 0x8021D1F8u    /* int: frame-buffer height (384) */
#define G_MB_CUR_TEXTURE 0x8021D1A4u /* gaddr: texture record set last by MBSetTexture */
#define G_MB_CLIP_STATE 0x80244F10u  /* tile viewport: +8 tile_x, +C tile_y, +10 tiles * width, +14 row * height */
#define G_MB_VIEWS_TABLE 0x8024AF60u /* MBView[4] */
#define G_MB_DEBUG_STATS_ON 0x8021D1FCu /* u32: non-zero = MBDebugStats prints */
#define G_MB_FRAME_STATS_ADDR 0x8024B440u /* MBFrameStats: +4 frame ticks, +8 draw ticks, +C overhead ticks */
#define G_CPU_HZ_ADDR 0x8021D300u /* s32: 250000000 */

#define FN_GR_COMBINE_E798 0x800FE798u   /* Glide 0x800FE798 (function, factor, local, other, invert on the stack) */
#define FN_GR_DEPTH_FUNCTION 0x800FF8A0u /* grDepthBufferFunction(function) */
#define FN_GR_DEPTH_MASK 0x800FFA10u     /* grDepthMask(enable) */
#define FN_GDBG_106D94_ 0x80106D94u      /* gdbg_80106d94(5) */
#define FN_GR_CONSTANT_COLOR_VALUE_ 0x800FF668u /* grConstantColorValue(color) */
#define FN_MESSAGE_SCREEN_ 0x800C3F74u   /* game_services_800c3f74(a, b, format, arg, stack ...): text on the debug screen */
#define S_DEBUG_STATS_1 0x80133830u      /* format of the first statistics line */
#define S_DEBUG_STATS_2 0x80133880u      /* format of the second statistics line */

/* 0x800AA630
 * Make view number index of the four (stride 0x138) the current view. */
void MBSetCurrentView(int32_t index)
{
    GVAR(gaddr, G_MB_CUR_VIEW) = G_MB_VIEWS_TABLE + (uint32_t)index * 0x138u;
}

/* 0x800AE2A4
 * Set the 16-bit text parameter at G_MB_TEXT_S16_224; returns the old value. */
int16_t mb_tree_800ae2a4(int16_t value)
{
    int16_t old = GVAR(int16_t, G_MB_TEXT_S16_224);

    GVAR(int16_t, G_MB_TEXT_S16_224) = value;
    return old;
}

/* 0x800AAFF0
 * Per-frame timer bookkeeping: counts the frame, reads the 24-bit hardware timer (first word of the Voodoo statistics
 * copy) and adds the ticks since the previous read, modulo 2^24, to the running sum of MBFrameTicksAverage. */
void MBDrawFrame_helper_aff0(void)
{
    gaddr out = gdl_guest_alloca(32); /* the original's local at sp+16: the callee stores five words */
    int32_t now, delta;

    GVAR(int32_t, G_MB_TICK_FRAMES) += 1;
    gdl_call_i4(FN_READ_TIMER, out, 0, 0, 0);
    now = GVAR(int32_t, out);
    delta = now - GVAR(int32_t, G_MB_TICK_LAST);
    if (delta < 0)
        delta += 0x1000000;
    GVAR(int32_t, G_MB_TICK_LAST) = now;
    GVAR(int32_t, G_MB_TICK_SUM) += delta;
}

/* 0x800AD520
 * Anchor a blit to the bottom of the screen (on) or back to its design-space position (off): the y coordinate moves
 * by the screen height minus 384 and flag 4 (pixel coordinates) records the state.  Both directions do nothing when
 * the flag already has the requested value. */
void MBBlitAnchorBottom(gaddr blit, int32_t on)
{
    MBBlit *b = BLIT(blit);

    if (on != 0) {
        if (!(b->flags & 4)) {
            uint32_t h = (uint16_t)GVAR(uint16_t, G_SCREEN_H) - 384u;

            b->y = (int16_t)((uint16_t)b->y + h);
            b->flags = (uint16_t)(b->flags | 4);
        }
    } else if (b->flags & 4) {
        uint32_t a = (uint32_t)(uint16_t)GVAR(uint16_t, G_SCREEN_H) - (uint16_t)b->y;

        b->y = (int16_t)(384u - a);
        b->flags = (uint16_t)(b->flags & 0xFFFBu);
    }
}

static inline float u2f(uint32_t x) { return (float)(double)x; } /* unsigned to single through double, as the original */

/* 0x800ACBFC
 * Draw one 2D blit: build the four vertices of its rectangle in G_MB_XFORM_VERTS (x, y in pixels, u, v scaled by the
 * texture's aspect, 1/z as w), clip the rectangle to the screen in x and y, and emit two triangles.
 * hidden-and-colour state: alpha from the blit's transparency, flags 2 / 8 flip the texture rectangle, 0x10 puts the
 * origin at the bottom, 0x4 means pixel coordinates (no scaling to the screen), 0x20 selects the second combine mode. */
void MBDrawBlit(gaddr blit_addr)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    FX_DECL(fx);
    MBBlit *b = BLIT(blit_addr);
    gaddr tex = MBTextureRecord((int32_t)b->texture);
    const MBTexture *t = GPTR(const MBTexture, tex);
    uint32_t tw = t->width, th = t->height;
    float f2, f3, f20, f21, f22, f23, f4, fw, fh, wz;
    int32_t ww, wh, ypos;
    uint32_t alpha;
    float *v;
    const uint32_t *clip = GPTR(const uint32_t, G_MB_CLIP_STATE);
    gdl_guest_regs r;
    int i;

    if (t->flags & 1) {
        tw <<= 1;
        th <<= 1;
    }
    fw = FX_CVT_S_W(fx, 0x800ACC5Cu, (int32_t)tw);
    fh = FX_CVT_S_W(fx, 0x800ACC64u, (int32_t)th);
    f2 = FX_DIV(fx, 0x800ACC68u, fw, fh);
    f3 = 1.0f;
    if (FX_LT(fx, 0x800ACC74u, 1.0f, f2)) {
        f3 = FX_DIV(fx, 0x800ACC80u, 1.0f, f2);
        f2 = 1.0f;
    }
    /* texture rectangle: floats at +14 .. +20 are u0, v0, u1, v1 times 256; the second product of each pair is at one
     * PC for both branches (a delay slot) */
    {
        float a;

        if (b->flags & 2) {
            a = FX_MUL(fx, 0x800ACCA4u, b->tex_rect[3], 256.0f);
            f22 = FX_MUL(fx, 0x800ACCA8u, a, f2);
            a = FX_MUL(fx, 0x800ACCB4u, b->tex_rect[2], 256.0f);
        } else {
            a = FX_MUL(fx, 0x800ACCC4u, b->tex_rect[2], 256.0f);
            f22 = FX_MUL(fx, 0x800ACCC8u, a, f2);
            a = FX_MUL(fx, 0x800ACCD0u, b->tex_rect[3], 256.0f);
        }
        f23 = FX_MUL(fx, 0x800ACCE0u, a, f2);
        if (b->flags & 8) {
            a = FX_MUL(fx, 0x800ACCF0u, b->tex_rect[1], 256.0f);
            f20 = FX_MUL(fx, 0x800ACCF4u, a, f3);
            a = FX_MUL(fx, 0x800ACD00u, b->tex_rect[0], 256.0f);
        } else {
            a = FX_MUL(fx, 0x800ACD10u, b->tex_rect[0], 256.0f);
            f20 = FX_MUL(fx, 0x800ACD14u, a, f3);
            a = FX_MUL(fx, 0x800ACD1Cu, b->tex_rect[1], 256.0f);
        }
        f21 = FX_MUL(fx, 0x800ACD20u, a, f3);
    }
    alpha = 255u - b->transparency;

    memset(&r, 0, sizeof r);
    if (b->flags & 0x20) {
        r.a[0] = 0; r.a[1] = 8; r.a[2] = 1; r.a[3] = 2; r.stack[0] = 1;
    } else {
        r.a[0] = 3; r.a[1] = 1; r.a[2] = 1; r.a[3] = 1; r.stack[0] = 0;
    }
    r.stack_words = 1;
    FX_SYNC(fx);
    gdl_guest_call(FN_GR_COMBINE_E798, &r);
    gdl_call_i4(FN_GDBG_106D94_, 5, 0, 0, 0);
    gdl_call_i4(FN_GR_CONSTANT_COLOR_VALUE_, b->colour[0] | (alpha << 24), 0, 0, 0);
    MBDrawBlitNop();
    if (tex != GVAR(gaddr, G_MB_CUR_TEXTURE))
        MBSetTexture(tex);

    ww = b->width;
    wh = b->height;
    if (ww < 0)
        ww = (ww == -1) ? (int32_t)tw : (int32_t)t->width;
    if (wh < 0)
        wh = (wh == -1) ? (int32_t)th : (int32_t)t->height;
    ypos = b->y;
    ypos = (ypos < 0) ? ypos + 383 : 383 - ypos;
    f4 = FX_CVT_S_W(fx, 0x800ACE00u, ypos);
    if (b->flags & 4) {
        f3 = 1.0f;
        f2 = 1.0f;
    } else {
        f3 = FX_MUL(fx, 0x800ACE38u, FX_CVT_S_W(fx, 0x800ACE28u, GVAR(int32_t, G_SCREEN_W)), 0.001953125f); /* 1 / 512 */
        f2 = FX_DIV(fx, 0x800ACE4Cu, FX_CVT_S_W(fx, 0x800ACE48u, GVAR(int32_t, G_SCREEN_H)), 384.0f);
    }
    {
        float ytop = FX_MUL(fx, 0x800ACE54u, f4, f2), ybot, x;

        v = GPTR(float, GVAR(gaddr, G_MB_XFORM_VERTS));
        x = FX_MUL(fx, 0x800ACE68u, FX_CVT_S_W(fx, 0x800ACE64u, (int32_t)b->x), f3);
        v[3] = f22; v[4] = f20; v[1] = ytop; v[0] = x;
        x = FX_MUL(fx, 0x800ACE8Cu, FX_CVT_S_W(fx, 0x800ACE88u, (int32_t)b->x + ww), f3);
        v[11] = ytop; v[13] = f23; v[14] = f20; v[10] = x;
        if (b->flags & 0x10) {
            ybot = FX_SUB(fx, 0x800ACEBCu, ytop, FX_CVT_S_W(fx, 0x800ACEB4u, wh));
        } else {
            ybot = FX_SUB(fx, 0x800ACEC8u, f4, FX_CVT_S_W(fx, 0x800ACEC4u, wh));
            ybot = FX_MUL(fx, 0x800ACECCu, ybot, f2);
        }
        x = FX_MUL(fx, 0x800ACEE4u, FX_CVT_S_W(fx, 0x800ACEE0u, (int32_t)b->x), f3);
        v[21] = ybot; v[23] = f22; v[24] = f21; v[20] = x;
        x = FX_MUL(fx, 0x800ACF08u, FX_CVT_S_W(fx, 0x800ACF04u, (int32_t)b->x + ww), f3);
        v[31] = ybot; v[33] = f23; v[34] = f21; v[30] = x;
    }

    wz = FX_EQ(fx, 0x800ACF24u, b->z, 0.0f) ? 1.0f : FX_DIV(fx, 0x800ACF3Cu, 1.0f, b->z);
    wz = FX_MUL(fx, 0x800ACF70u, wz, GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW))->wscale);
    for (i = 0; i < 4; i++, v += 10) {
        float fa, fb;

        if (clip[2] != 0) {
            float t1 = FX_CVT_S_W(fx, 0x800ACF84u, (int32_t)clip[3]);
            float t2 = FX_CVT_S_W(fx, 0x800ACF90u, (int32_t)clip[5]);

            v[1] = FX_MSUB(fx, 0x800ACF94u, v[1], t1, t2);
            t1 = FX_CVT_S_W(fx, 0x800ACFA0u, (int32_t)clip[2]);
            t2 = FX_CVT_S_W(fx, 0x800ACFACu, (int32_t)clip[4]);
            v[0] = FX_MSUB(fx, 0x800ACFB0u, v[0], t1, t2);
        }
        fa = FX_MUL(fx, 0x800ACFBCu, v[3], wz);
        fb = FX_MUL(fx, 0x800ACFCCu, v[4], wz);
        v[5] = wz;
        v[2] = 255.0f;
        v[3] = fa;
        v[4] = fb;
    }

    v = GPTR(float, GVAR(gaddr, G_MB_XFORM_VERTS));
    if (!FX_LE(fx, 0x800ACFF8u, v[10], v[0]) && !FX_LE(fx, 0x800AD00Cu, v[1], v[21])) {
        float t, d;
        gaddr base = GVAR(gaddr, G_MB_XFORM_VERTS);

        if (FX_LT(fx, 0x800AD01Cu, v[0], 0.0f)) {
            d = FX_SUB(fx, 0x800AD028u, v[10], v[0]);
            t = FX_DIV(fx, 0x800AD030u, FX_NEG(v[0]), d);
            FX_SYNC(fx);
            MBBlitVertexLerp(v, v + 10, t);
            MBBlitVertexLerp(v + 20, v + 30, t);
        }
        if (FX_LT(fx, 0x800AD05Cu, v[1], 0.0f)) {
            d = FX_SUB(fx, 0x800AD06Cu, v[21], v[1]);
            t = FX_DIV(fx, 0x800AD074u, FX_NEG(v[1]), d);
            FX_SYNC(fx);
            MBBlitVertexLerp(v, v + 20, t);
            MBBlitVertexLerp(v + 10, v + 30, t);
        }
        {
            float w = FX_CVT_S_W(fx, 0x800AD0A8u, GVAR(int32_t, G_SCREEN_W));

            if (FX_LE(fx, 0x800AD0ACu, w, v[10])) {
                t = FX_SUB(fx, 0x800AD0B8u, w, v[10]);
                d = FX_SUB(fx, 0x800AD0C0u, v[10], v[0]);
                t = FX_DIV(fx, 0x800AD0C4u, t, d);
                FX_SYNC(fx);
                MBBlitVertexLerp(v + 10, v, t);
                MBBlitVertexLerp(v + 30, v + 20, t);
            }
        }
        {
            float h = FX_CVT_S_W(fx, 0x800AD0F8u, GVAR(int32_t, G_SCREEN_H));

            if (FX_LE(fx, 0x800AD0FCu, h, v[21])) {
                t = FX_SUB(fx, 0x800AD108u, h, v[21]);
                d = FX_SUB(fx, 0x800AD110u, v[21], v[1]);
                t = FX_DIV(fx, 0x800AD114u, t, d);
                FX_SYNC(fx);
                MBBlitVertexLerp(v + 20, v, t);
                MBBlitVertexLerp(v + 30, v + 10, t);
            }
        }
        FX_SYNC(fx);
        MBEmitTriangle(base + 80, base + 40, base);
        MBEmitTriangle(base + 40, base + 80, base + 120);
    }
    FX_SYNC(fx);
}

/* 0x800AD18C
 * Draw a billboard node's single blit: project the quad corners (offsets from the node's view-space position,
 * matrix + 36) to the screen, store the resulting rectangle, depth z and alpha in the blit, apply the node's depth
 * flags (0x40 depth function always, 0x80 depth mask off), draw it with MBDrawBlit and restore the view's depth
 * state.  The CP0 Count ticks spent are added to the blit statistics.  Nothing is drawn behind the camera
 * (view z under 1) or when the rectangle is larger than 1024 pixels or entirely off screen. */
void MBDrawBillboardBlit(gaddr node_addr, gaddr matrix_addr)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    const MBNode *node = NODE(node_addr);
    const float *m = GPTR(const float, matrix_addr);
    MBBlit *b;
    uint32_t t0 = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
    uint32_t nflags = node->flags;
    float offset[3];
    int16_t out[4];
    int32_t x, y, w, h;
    float a;

    b = BLIT(node->payload);
    if (m[11] < 1.0f)
        return;
    offset[0] = (-b->unit_34) * b->half_3c;
    offset[1] = b->unit_38 * b->half_40;
    offset[2] = 0.0f;
    MBProjectOffset(m + 9, offset, out);
    offset[0] = b->unit_34 * (1.0f - b->half_3c);
    offset[1] = (-b->unit_38) * (1.0f - b->half_40);
    x = out[0];
    y = out[1];
    MBProjectOffset(m + 9, offset, out);
    w = out[0] - x;
    h = y - out[1];
    if (w >= 1025 || h >= 1025 || w < 0 || h < 0 || x >= 512 || x + w < 0 || y >= 384 || y + h < 0)
        return;
    a = 255.0f - (float)(uint32_t)b->transparency;
    a = a * (255.0f - (float)(int32_t)node->transparency);
    a = a / 255.0f;
    a = 255.0f - a;
    b->x = (int16_t)x;
    b->transparency = (uint8_t)(int32_t)a; /* original: values of 2^31 and over are unreachable here (a is in -32768..32767) */
    b->width = (int16_t)w;
    b->height = (int16_t)h;
    b->y = (int16_t)y;
    b->z = m[11];
    b->flags = (uint16_t)(b->flags | 4);
    if (nflags & 0x40)
        gdl_call_i4(FN_GR_DEPTH_FUNCTION, 7, 0, 0, 0);
    if (nflags & 0x80)
        gdl_call_i4(FN_GR_DEPTH_MASK, 0, 0, 0, 0);
    MBDrawBlit(node->payload);
    if (nflags & 0x40)
        gdl_call_i4(FN_GR_DEPTH_FUNCTION, GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW))->depth_func, 0, 0, 0);
    if (nflags & 0x80)
        gdl_call_i4(FN_GR_DEPTH_MASK, 1, 0, 0, 0);
    GVAR(uint32_t, G_MB_STAT_BLIT_TICKS) += gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0) - t0;
}

/* 0x800AD598
 * Scene walk, node type 9: draw every visible blit of the node's list, polling the Voodoo FIFO throttle every 128
 * entries (a non-zero answer abandons the frame: returns 1).  Adds the CP0 Count ticks to the blit tick statistic. */
int32_t MBNodeBlitList(gaddr node_addr)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t t0 = gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0);
    gaddr blit = NODE(node_addr)->payload;
    uint32_t i = 0;

    for (; blit != 0; blit = BLIT(blit)->next, i++) {
        if ((i & 0x7F) == 0 && gdl_call_i4(FN_MB_FIFO_THROTTLE_WAIT, 0, 0, 0, 0) != 0)
            return 1;
        if ((int8_t)BLIT(blit)->hidden == 0) {
            GVAR(uint32_t, G_MB_STAT_BLITS) += 1;
            MBDrawBlit(blit);
        }
    }
    GVAR(uint32_t, G_MB_STAT_BLIT_TICKS) += gdl_call_i4(FN_READ_CP0_COUNT, 0, 0, 0, 0) - t0;
    return 0;
}

static uint32_t clamp_stat(int32_t v, int32_t hi)
{
    return (uint32_t)(v < -99 ? -99 : (v > hi ? hi : v));
}

/* percentage of a count in the frame's draw ticks (plus one): count * 100 / (ticks + 1) with the unsigned conversions
 * of the original */
static float stat_pct(uint32_t count, uint32_t ticks)
{
    return (u2f(count) * 100.0f) / (u2f(ticks) + 1.0f);
}

/* 0x800AB0A0
 * The renderer statistics overlay: clamp the per-frame counters, and when the overlay flag (G_MB_DEBUG_STATS_ON) is
 * set print two lines through the debug screen (counters and, as percentages of the frame's draw ticks, the share of
 * each stage); the counters are cleared afterwards in every case. */
void MBDebugStats(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const uint32_t *st = GPTR(const uint32_t, G_MB_STATS);
    uint32_t c0 = clamp_stat((int32_t)st[0], 9999);
    uint32_t c5 = clamp_stat((int32_t)st[5], 9999);
    uint32_t sum = clamp_stat((int32_t)(st[1] + st[4] + st[3]), 99999);

    if (GVAR(uint32_t, G_MB_DEBUG_STATS_ON) != 0) {
        const uint32_t *fs = GPTR(const uint32_t, G_MB_FRAME_STATS_ADDR);
        uint32_t frame_ticks = fs[1], draw_ticks = fs[2], over_ticks = fs[3];
        float rate = (float)(int32_t)sum * (float)GVAR(int32_t, G_CPU_HZ_ADDR);
        float denom = u2f(draw_ticks) + u2f(draw_ticks);
        gdl_guest_regs r;
        const uint32_t *s2 = GPTR(const uint32_t, G_MB_STATS + 0x30);

        denom = denom * 1000.0f + 1.0f;
        rate = rate / denom;
        memset(&r, 0, sizeof r);
        r.a[0] = 1; r.a[1] = 46; r.a[2] = S_DEBUG_STATS_1; r.a[3] = gdl_fbits(rate);
        r.stack[0] = c0; r.stack[1] = c5; r.stack[2] = sum; r.stack[3] = st[4]; r.stack[4] = st[3];
        r.stack[5] = gdl_fbits((u2f(over_ticks) * 100.0f) / (u2f(frame_ticks) + 1.0f));
        r.stack[6] = gdl_fbits((u2f(draw_ticks) * 100.0f) / (u2f(frame_ticks) + 1.0f));
        r.stack_words = 7;
        gdl_guest_call(FN_MESSAGE_SCREEN_, &r);

        memset(&r, 0, sizeof r);
        r.a[0] = 1; r.a[1] = 47; r.a[2] = S_DEBUG_STATS_2;
        r.a[3] = gdl_fbits(stat_pct(s2[9], draw_ticks));
        r.stack[0] = gdl_fbits(stat_pct(s2[0], draw_ticks));
        r.stack[1] = gdl_fbits(stat_pct(s2[1], draw_ticks));
        r.stack[2] = gdl_fbits(stat_pct(s2[3] + s2[5], draw_ticks));
        r.stack[3] = gdl_fbits(stat_pct(s2[4] - s2[5], draw_ticks));
        r.stack[4] = gdl_fbits(stat_pct(s2[11], draw_ticks));
        r.stack[5] = gdl_fbits(stat_pct(s2[8] + s2[7], draw_ticks));
        r.stack_words = 6;
        gdl_guest_call(FN_MESSAGE_SCREEN_, &r);
    }
    MBResetStats();
}

#define G_MB_FONT_OBJECTS 0x80204330u /* gaddr[16]: font objects made by MBFontAdd */
#define G_MB_FONT_SPACES  0x80204380u /* int[16]: the space width of each font */
#define S_FONT_TABLE_FULL 0x80133A1Cu /* FatalError text of a full font table */

/* 0x800ADC0C
 * Register a font from a font file record.  Record words: +0 name of the font texture, +4 line height, +8 table of
 * 16-byte glyph entries (code, x, width, y; ends at a zero code, at most glyph_count entries).  The glyph table
 * becomes a 12-byte font object (line height, glyph array, array size) whose array is indexed by character code
 * (40 bytes per code: a copy of the font's blit, texture index advanced by entry index / divisor, the glyph's
 * pixel size and its texture rectangle).  The font texture is found by name, a blit is made to copy from and freed
 * again.  Returns the font number (0..15), or -1 when the texture or the blit is missing. */
int32_t MBFontAdd(gaddr font, int32_t space_width, int32_t glyph_count, int32_t divisor)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr out = gdl_guest_alloca(16);
    int32_t id = MBOX_FindTextureMode(GVAR(gaddr, font), out, 1);
    gaddr blit = MBAddBlit(0, (uint32_t)id, 0, 0, -1, -1);
    gaddr name = GVAR(gaddr, out), table, obj, array;
    int32_t max_code = 0, i, size;

    if (name == 0 || blit == 0)
        return -1;
    table = GVAR(gaddr, font + 8);
    for (i = 0; i < glyph_count; i++) {
        int32_t code = GVAR(int32_t, table + (uint32_t)i * 16u);

        if (code == 0)
            break;
        if (max_code < code)
            max_code = code;
    }
    max_code += 1;
    obj = gdl_call_i4(FN_MALLOC, 12, 0, 0, 0);
    gdl_call_i4(FN_MEMSET, obj, 0, 12, 0);
    size = (int32_t)((uint32_t)max_code * 40u);
    array = gdl_call_i4(FN_MALLOC, (uint32_t)size, 0, 0, 0);
    GVAR(gaddr, obj + 4) = array;
    gdl_call_i4(FN_MEMSET, array, 0, (uint32_t)size, 0);
    GVAR(int32_t, obj + 8) = max_code;
    GVAR(uint32_t, obj) = GVAR(uint32_t, font + 4);
    table = GVAR(gaddr, font + 8);
    for (i = 0; i < glyph_count; i++) {
        gaddr g = table + (uint32_t)i * 16u;
        int32_t code = GVAR(int32_t, g);
        gaddr rec;
        int32_t q = (divisor != 0) ? i / divisor : 0;
        uint32_t k;

        if (code == 0)
            break;
        rec = array + (uint32_t)code * 40u;
        for (k = 0; k < 32; k += 4)
            GVAR(uint32_t, rec + k) = GVAR(uint32_t, blit + k);
        GVAR(uint32_t, rec + 32) = GVAR(uint32_t, blit + 32);
        GVAR(uint32_t, rec + 36) = GVAR(uint32_t, blit + 36);
        GVAR(int32_t, rec) = GVAR(int32_t, rec) + q;
        GVAR(uint16_t, rec + 12) = (uint16_t)GVAR(uint16_t, g + 4);
        GVAR(uint16_t, rec + 14) = (uint16_t)GVAR(uint16_t, font + 4);
        GVAR(float, rec + 28) = (float)GVAR(int32_t, g + 8) / (float)(int32_t)GVAR(uint16_t, name + 32);
        GVAR(float, rec + 32) = (float)(GVAR(int32_t, g + 8) + GVAR(int32_t, g + 4)) / (float)(int32_t)GVAR(uint16_t, name + 32);
        GVAR(float, rec + 20) = (float)GVAR(int32_t, g + 12) / (float)(int32_t)GVAR(uint16_t, name + 34);
        GVAR(float, rec + 24) = (float)(GVAR(int32_t, g + 12) + GVAR(int32_t, font + 4)) / (float)(int32_t)GVAR(uint16_t, name + 34);
    }
    MBFreeBlit(blit);
    if (GVAR(int32_t, G_MB_TEXT_204037C) < 0)
        GVAR(int32_t, G_MB_TEXT_204037C) = GVAR(int32_t, G_MB_TEXT_FONT_CUR);
    {
        int32_t cur = GVAR(int32_t, G_MB_TEXT_FONT_CUR);

        /* the order matters: with a full table (cur 16) the object slot is G_MB_TEXT_FONT_CUR itself (an original bug),
         * which then holds the object pointer */
        GVAR(int32_t, G_MB_FONT_SPACES + (uint32_t)cur * 4u) = space_width;
        GVAR(int32_t, G_MB_TEXT_FONT_CUR) = cur + 1;
        GVAR(gaddr, G_MB_FONT_OBJECTS + (uint32_t)cur * 4u) = obj;
        if (cur + 1 >= 16)
            gdl_call_i4(FN_FATAL_ERROR, S_FONT_TABLE_FULL, 0, 0, 0);
    }
    return GVAR(int32_t, G_MB_TEXT_FONT_CUR) - 1;
}
