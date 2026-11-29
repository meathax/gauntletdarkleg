/* Module mb_debug (0x800AE304 .. 0x800B3110), part 1: the text queue flush, the font helpers, the model part lookup
 * and the two routines that install the mesh walkers.  These run in normal play (MBFlushText is the last step of
 * every drawn frame); the debug pages are in mb_debug_pages.c. */
#include <string.h>
#include <math.h>
#include <xmmintrin.h>
#include "gdl_fp.h"
#include "engine/mb_tree.h"
#include "debug_a.h"

/* A queued text (G_MB_TEXT_QUEUE entry, 0x2C bytes, written by MBDrawTextQueue): x +00 (int), y +04 (int), the
 * integer text parameter as float +08, string +0C (gaddr), scales +10..+1C (x base, x, y base, y), font +20,
 * colour +24, u16 +28 (low byte copied into the blit), flags +2A (bit 0x40: drawn in the second pass). */
#define TXT_X      0x00
#define TXT_Y      0x04
#define TXT_PARAM  0x08
#define TXT_STRING 0x0C
#define TXT_XBASE  0x10
#define TXT_XSCALE 0x14
#define TXT_YBASE  0x18
#define TXT_FONT   0x20
#define TXT_COLOUR 0x24
#define TXT_B28    0x28
#define TXT_FLAGS  0x2A

/* A glyph is a 0x28-byte MBBlit template: u16 x +08, y +0A, width +0C, height +0E, float +10 (the text parameter),
 * byte +05 and u16 +06 (replaced from the queue entry), colour +24. */
#define BLIT_BYTES 0x28u

#define F32_AT(a) DBG_F32(a)

/* 0x800AE304
 * Draw the queued texts.  The queue is walked once for the texts without flag 0x40; when one with the flag is seen
 * a second pass draws those (on top).  A string is drawn glyph by glyph: the glyph template of each character is
 * copied, positioned at the pen (x, y), scaled and drawn with MBDrawBlit; the pen then moves right by the glyph
 * width times the text's x scale; a glyph of width 0 that is a space moves it by the font's space width instead,
 * a character outside the font is skipped.  Afterwards the queue and the string pool are marked empty (their sizes
 * are kept for 0x800AE5AC) and the CP0 Count ticks of the flush are stored.  When the font is marked changed the
 * flag is cleared and nothing is drawn this frame. */
void MBFlushText(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t t0, t1;
    int32_t pass;
    gaddr blit;
    uint32_t pool, count;

    if (DBG_I32(G_MB_TEXT_FONT_DIRTY) != 0) {
        DBG_I32(G_MB_TEXT_FONT_DIRTY) = 0;
        return;
    }
    t0 = gdl_call_i4(FN_DBG_CP0_COUNT, 0, 0, 0, 0);
    blit = gdl_guest_alloca(BLIT_BYTES);
    pass = 2;
    for (;;) {
        if (DBG_I32(G_MB_TEXT_COUNT) > 0) {
            int32_t index = 0;
            gaddr e = G_MB_TEXT_QUEUE;
            do {
                int draw;
                if (GVAR(uint16_t, e + TXT_FLAGS) & 0x40) {
                    if (pass == 0) {
                        draw = 1;
                    } else {
                        pass = 1;
                        draw = 0;
                    }
                } else {
                    draw = pass != 0;
                }
                if (draw) {
                    int32_t pen = DBG_I32(e + TXT_X);
                    int32_t y = DBG_I32(e + TXT_Y);
                    gaddr text = DBG_U32(e + TXT_STRING);
                    uint32_t font = DBG_U32(e + TXT_FONT);
                    gaddr font_rec = DBG_U32(G_DBG_FONTS + font * 4u);
                    uint32_t space_addr = G_DBG_FONT_SPACE + font * 4u;
                    const uint8_t *s = GPTR(const uint8_t, text);

                    while (*s != 0) {
                        uint32_t ch = *s;
                        if (!((int32_t)ch < DBG_I32(font_rec + 8))) {
                            s++;
                        } else {
                            gaddr glyph = DBG_U32(font_rec + 4) + ch * 40u;
                            float width;
                            memcpy(GPTR(void, blit), GPTR(void, glyph), BLIT_BYTES);
                            width = (float)GVAR(int16_t, blit + 0x0C);
                            if (width == 0.0f) {
                                s++;
                                if (ch == 0x20) {
                                    float scale = F32_AT(e + TXT_XSCALE);
                                    float space = (float)DBG_I32(space_addr);
                                    pen = (int32_t)((float)pen + space * scale);
                                }
                            } else {
                                float h;
                                DBG_U32(blit + 0x10) = DBG_U32(e + TXT_PARAM);
                                GVAR(int16_t, blit + 0x0A) = (int16_t)y;
                                GVAR(int16_t, blit + 0x08) = (int16_t)pen;
                                GVAR(int16_t, blit + 0x0C) = (int16_t)(int32_t)(width * F32_AT(e + TXT_XBASE));
                                h = (float)GVAR(int16_t, blit + 0x0E);
                                GVAR(int16_t, blit + 0x0E) = (int16_t)(int32_t)(h * F32_AT(e + TXT_YBASE));
                                DBG_U32(blit + 0x24) = DBG_U32(e + TXT_COLOUR);
                                GVAR(uint8_t, blit + 0x05) = GVAR(uint8_t, e + TXT_B28);
                                GVAR(uint16_t, blit + 0x06) = GVAR(uint16_t, e + TXT_FLAGS);
                                gdl_call_i4(FN_MB_DRAW_BLIT, blit, 0, 0, 0);
                                pen = (int32_t)((float)pen + width * F32_AT(e + TXT_XSCALE));
                                s++;
                            }
                        }
                    }
                }
                index++;
                e += 0x2Cu;
            } while (index < DBG_I32(G_MB_TEXT_COUNT));
        }
        pass--;
        if (pass != 0)
            break;
    }
    pool = DBG_U32(G_MB_TEXT_POOL_USED);
    count = DBG_U32(G_MB_TEXT_COUNT);
    DBG_U32(G_MB_TEXT_COUNT) = 0;
    DBG_U32(G_MB_TEXT_POOL_USED) = 0;
    DBG_U32(G_DBG_TEXT_POOL_SAVED) = pool;
    DBG_U32(G_DBG_TEXT_COUNT_SAVED) = count;
    t1 = gdl_call_i4(FN_DBG_CP0_COUNT, 0, 0, 0, 0);
    DBG_U32(G_DBG_FLUSH_TICKS) = t1 - t0;
}

/* 0x800AE5AC
 * Bring the queue back: when the queue and the string pool are both empty (after a flush), restore the sizes MBFlushText
 * saved, so that the texts stay in the pool for MBScreenDump. */
void MBTextQueueRestore(void)
{
    if (DBG_U32(G_MB_TEXT_POOL_USED) == 0 && DBG_U32(G_MB_TEXT_COUNT) == 0) {
        uint32_t pool = DBG_U32(G_DBG_TEXT_POOL_SAVED);
        uint32_t count = DBG_U32(G_DBG_TEXT_COUNT_SAVED);
        DBG_U32(G_MB_TEXT_POOL_USED) = pool;
        DBG_U32(G_MB_TEXT_COUNT) = count;
    }
}

/* 0x800AE5E4
 * Width in pixels of a string in the current font at the current x scale: the sum over its characters of the glyph
 * width (s16 at +0x0C of its template) times the scale, truncated per character; a space whose glyph has width 0
 * counts as the font's space width.  A negative current font is reset to 0 first. */
/* Precise FP of MBTextWidth (CVT.S.W / MUL.S / TRUNC.W.S at 0x800AE654..5C for the glyph width and 0x800AE678..80
 * for the space width): each is reported with its causes (CVT Inexact; MUL V/Z/O, a NaN operand Invalid; TRUNC Invalid
 * for NaN or beyond int32, 0x7FFFFFFF when not trapped, Inexact for a dropped fraction).  Before an enabled cause
 * traps, the original's registers there are published: V0 = glyph width, A0 = space-width slot address, A1 = the
 * character, A2 = its address, A3 = the total so far, T0 = glyph table, T1 = 0x20, low word of f0. */
typedef struct { int32_t width, total; uint32_t ch; gaddr at, glyphs, space; uint32_t f0; } MbTextWidthBank;
static void mbtw_report(const MbTextWidthBank *k, uint32_t causes, uint32_t pc)
{
    const uint32_t e = gdl_guest_fcr31_read32();
    const uint32_t enabled = (((e >> 11) & 1u) ? GDL_FP_INVALID : 0u) | (((e >> 10) & 1u) ? GDL_FP_DIVZERO : 0u) |
                             (((e >> 9) & 1u) ? GDL_FP_OVERFLOW : 0u);
    if (causes & enabled) {
        gdl_guest_gpr_out_set(2u, (uint64_t)(int64_t)k->width);
        gdl_guest_gpr_out_set(4u, (uint64_t)(int64_t)(int32_t)k->space);
        gdl_guest_gpr_out_set(5u, k->ch);
        gdl_guest_gpr_out_set(6u, (uint64_t)(int64_t)(int32_t)k->at);
        gdl_guest_gpr_out_set(7u, (uint64_t)(int64_t)k->total);
        gdl_guest_gpr_out_set(8u, (uint64_t)(int64_t)(int32_t)k->glyphs);
        gdl_guest_gpr_out_set(9u, 0x20u);
        gdl_guest_fpr_out_set(0u, (gdl_guest_fpr_read64(0u) & UINT64_C(0xFFFFFFFF00000000)) | k->f0);
    }
    gdl_guest_fp_instruction(causes, pc);
}
/* CVT.S.W, MUL.S by the scale, TRUNC.W.S at pc, pc + 4, pc + 8 */
static int32_t mbtw_scaled(MbTextWidthBank *k, int32_t value, float scale, uint32_t pc)
{
    uint32_t causes = 0u;
    unsigned csr = _mm_getcsr();
    _mm_setcsr(csr & ~0x3Fu);
    volatile int32_t vi = value;
    float f = (float)vi;
    causes = (_mm_getcsr() & 0x20u) ? GDL_FP_INEXACT : 0u;
    _mm_setcsr(csr);
    k->f0 = gdl_fbits(f);
    mbtw_report(k, causes, pc);

    csr = _mm_getcsr();
    _mm_setcsr(csr & ~0x3Fu);
    volatile float vf = f, vs = scale;
    const float p = vf * vs;
    const unsigned flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(csr);
    const int nan = (gdl_fbits(f) & 0x7FFFFFFFu) > 0x7F800000u || (gdl_fbits(scale) & 0x7FFFFFFFu) > 0x7F800000u;
    causes = ((flags & 0x01u) || nan ? GDL_FP_INVALID : 0u) | ((flags & 0x08u) ? GDL_FP_OVERFLOW : 0u) |
             ((flags & 0x04u) ? GDL_FP_DIVZERO : 0u);
    mbtw_report(k, causes, pc + 4u);
    k->f0 = gdl_fbits(p);

    const double t = trunc((double)p);
    if (p != p || t >= 2147483648.0 || t < -2147483648.0) {
        mbtw_report(k, GDL_FP_INVALID, pc + 8u);
        return 0x7FFFFFFF;
    }
    mbtw_report(k, t != (double)p ? GDL_FP_INEXACT : 0u, pc + 8u);
    return (int32_t)t;
}

int32_t MBTextWidth(const char *str)
{
    int32_t total = 0;
    const uint8_t *s = (const uint8_t *)str;
    float scale;
    MbTextWidthBank k;

    if (DBG_I32(G_MB_TEXT_204037C) < 0)
        DBG_I32(G_MB_TEXT_204037C) = 0;
    if (*s == 0)
        return 0;
    scale = F32_AT(G_MB_TEXT_XSCALE);
    do {
        int32_t font = DBG_I32(G_MB_TEXT_204037C);
        gaddr font_rec = DBG_U32(G_DBG_FONTS + (uint32_t)font * 4u);
        gaddr glyphs = DBG_U32(font_rec + 4);
        uint32_t ch = *s;
        k.width = GVAR(int16_t, glyphs + ch * 40u + 12);
        k.total = total; k.ch = ch; k.at = gdl_guest(s); k.glyphs = glyphs;
        k.space = G_DBG_FONT_SPACE + (uint32_t)font * 4u;
        int32_t px = mbtw_scaled(&k, k.width, scale, 0x800AE654u);
        s++;
        k.at = gdl_guest(s);
        if (px == 0 && ch == 0x20)
            px = mbtw_scaled(&k, DBG_I32(G_DBG_FONT_SPACE + (uint32_t)font * 4u), scale, 0x800AE678u);
        total += px;
    } while (*s != 0);
    return total;
}

/* 0x800AE69C
 * Height of a font (the first word of its record); a negative slot means the current font (G_MB_TEXT_204037C, used
 * as it is). */
int32_t MBFontHeight(int32_t slot)
{
    if (slot < 0) {
        slot = DBG_I32(G_MB_TEXT_204037C);
    }
    return DBG_I32(DBG_U32(G_DBG_FONTS + (uint32_t)slot * 4u));
}

/* 0x800AED64
 * Address of the part record with id `part` of model `model` (36 bytes each, the id is the s16 at +0x1E), or -1 when
 * the model or part number is out of range or the model has no parts, 0 when no part carries the id.  The table of
 * records is the first word of the model's info record (G_MB_MODEL_INFO, 0x30 bytes, +4 = number of records); the
 * part count is the word at +100 of the model's data block.  When the two counts are equal the part number indexes
 * the table directly; otherwise the table is searched backwards from its last record. */
uint32_t MBModelPartById(int32_t model, int32_t part)
{
    gaddr base, info, table;
    int32_t count, info_count;

    if (!(model < DBG_I32(G_DBG_MODEL_COUNT)) || model < 0 || part < 0)
        return 0xFFFFFFFFu;
    base = DBG_U32(G_DBG_MODEL_BASE + (uint32_t)model * 4u);
    count = DBG_I32(base + 100);
    if (count < part)
        return 0xFFFFFFFFu;
    info = G_DBG_MODEL_INFO + (uint32_t)model * 48u;
    info_count = DBG_I32(info + 4);
    if (!(info_count > 0))
        return 0xFFFFFFFFu;
    table = DBG_U32(info + 0);
    if (count == info_count)
        return table + (uint32_t)part * 36u;
    {
        gaddr end = table + (uint32_t)info_count * 36u;
        gaddr p;

        if (end == table)
            return 0;
        for (p = end - 36u;; p -= 36u) {
            if (GVAR(int16_t, p + 30) == (int16_t)part)
                return p;
            if (p == table)
                return 0;
        }
    }
}

/* 0x800B00AC
 * Install the C mesh walkers (type-7 walker 0x800B6998, its clipping walker 0x800B6BFC and the clipper 0x800BA818);
 * the pace line then prints 'C' and the debug float is 1.0. */
void MBDebugUseCWalkers(void)
{
    DBG_U32(G_DBG_MESH_FN7_CLIP) = 0x800B6BFCu;
    DBG_U32(G_DBG_MESH_FN7) = 0x800B6998u;
    DBG_U32(G_DBG_MESH_CLIP_TRI) = 0x800BA818u;
    GVAR(uint8_t, G_DBG_PACE_CHAR) = 'C';
    DBG_U32(G_DBG_MESH_FLAG) = 0x3F800000u;
}

/* 0x800B00FC
 * Install the assembly mesh walkers (0x800C3718, 0x800C2A08, 0x800C1AC0); the pace line prints 'A' and the debug
 * float is 0. */
void MBDebugUseAsmWalkers(void)
{
    DBG_U32(G_DBG_MESH_FLAG) = 0;
    DBG_U32(G_DBG_MESH_FN7_CLIP) = 0x800C2A08u;
    DBG_U32(G_DBG_MESH_FN7) = 0x800C3718u;
    DBG_U32(G_DBG_MESH_CLIP_TRI) = 0x800C1AC0u;
    GVAR(uint8_t, G_DBG_PACE_CHAR) = 'A';
}

/* 0x800B0B8C, 0x800B0B94, 0x800B0B9C, 0x800B0BA4: empty routines (debug hooks of the renderer pages that do nothing in
 * the release build). */
void stub_mb_debug_800b0b8c(void) {}
void stub_mb_debug_800b0b94(void) {}
void stub_mb_debug_800b0b9c(void) {}
void stub_mb_debug_800b0ba4(void) {}
