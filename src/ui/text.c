/* Fonts and message text: loading the fonts and the message file, and the
 * string drawers of module text (0x8004BE5C .. 0x8004CE88).  See text.h for
 * the file layout and the variable-argument convention. */
#include "gdl_fp.h"
#include "game/precise_fp.h"
#include "text.h"
#include "engine/mb_tree.h"
#include "math/gdl_math.h"
#include "libc/gdl_libc.h"
#include "game/frame_misc.h" /* G_PLAYERS */

static inline float from_bits(uint32_t u) { return gdl_bits_float(u); }

static TextMessage *message(int32_t msg) { return GPTR(TextMessage, GVAR(gaddr, G_TEXT_MESSAGES) + (uint32_t)msg * 0x14u); }
static TextFont *text_font(int32_t index) { return GPTR(TextFont, GVAR(gaddr, G_TEXT_FONTS) + (uint32_t)index * 0x14u); }
static uint32_t text_fp_enabled(uint32_t causes); /* the precise FP helpers (see TextFontHeight) */
static int32_t text_offset(int32_t index) { return GPTR(int32_t, GVAR(gaddr, G_TEXT_OFFSETS))[index]; }

/* ---- guest routines ---- */
static gaddr file_load(gaddr dir, gaddr name) { return gdl_call_i4(FN_FILE_LOAD, dir, name, 0, 0); }
static uint32_t debug_printf2(gaddr fmt, uint32_t a1, uint32_t a2) { return gdl_call_i4(FN_DEBUG_PRINTF_T, fmt, a1, a2, 0); }
/* vsprintf(buf, fmt, args): args is the guest address of the first variable argument word */
static int32_t vsprintf_guest(gaddr buf, gaddr fmt, gaddr args) { return (int32_t)gdl_call_i4(FN_VSPRINTF, buf, fmt, args, 0); }

/* 0x8004BE5C  Load font file "<name>.fnt" into font slot `slot` and register it
 * with the renderer.  The file comes from /d0/fonts_lr when the display is
 * low-resolution and the slot has such a version, otherwise from /d0/fonts.
 * Slots 10 and 11 (kanji10a/b) have 256 glyphs of divisor 210, slot 12
 * (kanji20a) 256 of divisor 100, the others 128 of divisor 128. */
void FontLoad(int32_t slot, gaddr name, int32_t space_width)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xA8);
    gaddr file_name = frame + 0x10; /* char[0x80] */
    gaddr dir, font;

    gdl_call_i4(FN_SPRINTF, file_name, STR_FNT_FORMAT, name, 0);
    if (GVAR(int32_t, G_LOWRES) != 0 && GPTR(int32_t, G_FONT_HAS_LOWRES)[slot] != 0)
        dir = STR_FONTS_LR;
    else
        dir = STR_FONTS;
    font = file_load(dir, file_name);
    /* the file starts with three words: name, (unused here), address of the glyph table that follows */
    GPTR(uint32_t, font)[2] = font + 0xC;
    GPTR(uint32_t, font)[0] = name;
    if ((uint32_t)(slot - 10) < 2)
        gdl_call_i4(FN_MB_FONT_ADD, font, (uint32_t)space_width, 0x100, 0xD2);
    else if (slot == 12)
        gdl_call_i4(FN_MB_FONT_ADD, font, (uint32_t)space_width, 0x100, 100);
    else
        gdl_call_i4(FN_MB_FONT_ADD, font, (uint32_t)space_width, 0x80, 0x80);
    GPTR(gaddr, G_FONTS)[slot] = font;
    gdl_guest_frame_release();
}

/* 0x8004BF64  Reset the renderer's text state, load the message file and the
 * thirteen named fonts. */
void FontLoadAll(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t i;

    mb_tree_800adb80();
    TextLoadStrings();
    GVAR(uint32_t, G_TEXT_SHADOW_COLOUR) = 0;
    for (i = 0; i < TEXT_FONT_COUNT; i++) {
        int32_t width = GPTR(int32_t, G_FONT_SPACE_WIDTH)[i];
        gaddr name = GPTR(gaddr, G_FONT_NAMES)[i];
        FontLoad((int32_t)i, name, width);
    }
    GVAR(int32_t, G_FONTS_LOADED) = 1;
    mb_tree_800adab8();
}

/* 0x8004BFE8  Load a font into the extra slot 13. */
void FontLoadExtra(gaddr name, int32_t space_width)
{
    FontLoad(13, name, space_width);
}

/* 0x8004C010  Colour of the drop shadows (TEXT_SHADOW). */
void TextSetShadowColour(uint32_t colour)
{
    GVAR(uint32_t, G_TEXT_SHADOW_COLOUR) = colour;
}

/* 0x8004C01C  Queue `text` at (x, y) in font slot (font & 0xFF) with the given
 * colour, width scale and height factor (height scale = aspect * scale).
 * TEXT_VCENTRE in a positive y centres the text on y.  TEXT_SHADOW first
 * queues a shadow 2 pixels up-left, 1.18 times wider and higher, in the
 * shadow colour.  Low-resolution fonts on a low-resolution display are drawn
 * with renderer parameter 0x10 (restored afterwards).  Returns what the text
 * queue returns. */
/* Precise FP of TextDraw: MUL.S 0x8004C0A8 (yscale), MUL.S 0x8004C10C (shadow scale) and C.EQ.S 0x8004C17C are
 * reported with their V/Z/O causes (a NaN operand is Invalid).  The trap bank (also live across the TextFontHeight
 * call): S0 = y (the queue result at the C.EQ.S), S1 = font, S2 = font slot (font & 0x200 after the colour call),
 * S3 = saved renderer mode, S4 = text, S5 = x, S6 = colour, low word of f20 = scale. */
typedef struct {
    int32_t s0;
    uint32_t font, s2;
    int32_t s3;
    gaddr text;
    int32_t x;
    uint32_t colour;
    float scale;
} TextDrawBank;
static void text_draw_publish(const TextDrawBank *k)
{
    gdl_guest_gpr_out_set(16u, (uint64_t)(int64_t)k->s0);
    gdl_guest_gpr_out_set(17u, (uint64_t)(int64_t)(int32_t)k->font);
    gdl_guest_gpr_out_set(18u, (uint64_t)(int64_t)(int32_t)k->s2);
    gdl_guest_gpr_out_set(19u, (uint64_t)(int64_t)k->s3);
    gdl_guest_gpr_out_set(20u, (uint64_t)(int64_t)(int32_t)k->text);
    gdl_guest_gpr_out_set(21u, (uint64_t)(int64_t)k->x);
    gdl_guest_gpr_out_set(22u, (uint64_t)(int64_t)(int32_t)k->colour);
    gdl_guest_fpr_out_set(20u, (gdl_guest_fpr_read64(20u) & UINT64_C(0xFFFFFFFF00000000)) | gdl_fbits(k->scale));
}
static float text_draw_mul(const TextDrawBank *k, float a, float b, uint32_t pc)
{
    const unsigned csr = _mm_getcsr();
    _mm_setcsr(csr & ~0x3Fu);
    const float product = pfp_mul_op(a, b);
    const unsigned flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(csr);
    const uint32_t causes = pfp_causes_of(flags) | ((pfp_is_nan(a) || pfp_is_nan(b)) ? GDL_FP_INVALID : 0u);

    if (text_fp_enabled(causes))
        text_draw_publish(k);
    gdl_guest_fp_instruction(causes, pc);
    return product;
}

gaddr TextDraw(int32_t x, int32_t y, uint32_t font, uint32_t colour, float scale, float aspect, gaddr text)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    uint32_t slot = font & TEXT_FONT_MASK;
    int16_t saved_mode = 0;
    float yscale;
    gaddr queued;
    TextDrawBank k = { y, font, slot, 0, text, x, colour, scale };

    if (y > 0 && (y & TEXT_VCENTRE) != 0) {
        y &= ~(int32_t)TEXT_VCENTRE;
        k.s0 = y;
        text_draw_publish(&k); /* the bank if TextFontHeight traps */
        y -= TextFontHeight((int32_t)font, scale) / 2;
        k.s0 = y;
    }
    yscale = text_draw_mul(&k, aspect, scale, 0x8004C0A8u);
    if (GVAR(int32_t, G_LOWRES) != 0 && GPTR(int32_t, G_FONT_HAS_LOWRES)[slot] != 0)
        font |= TEXT_LOWRES_MODE;
    mb_tree_800ae2f4(slot);
    k.font = font;
    k.s2 = font & TEXT_LOWRES_MODE;
    if (font & TEXT_LOWRES_MODE)
        saved_mode = mb_tree_800ae2b4(0x10);
    k.s3 = saved_mode;
    if (font & TEXT_SHADOW) {
        mb_tree_800ae2e4(GVAR(uint32_t, G_TEXT_SHADOW_COLOUR));
        float shadow = text_draw_mul(&k, scale, from_bits(0x3F970A3Du), 0x8004C10Cu); /* 1.18 */
        mb_tree_800ae23c(shadow, shadow);
        mb_tree_800ae278(yscale, scale);
        MBDrawTextQueue(x - 2, y - 2, text);
    }
    mb_tree_800ae2e4(colour);
    mb_tree_800ae23c(scale, scale);
    mb_tree_800ae278(yscale, scale);
    queued = MBDrawTextQueue(x, y, text);
    if (font & TEXT_LOWRES_MODE)
        mb_tree_800ae2b4(saved_mode);
    k.s0 = (int32_t)queued;
    {   /* C.EQ.S yscale, 1.0 */
        const int nan = pfp_is_nan(yscale);
        if (text_fp_enabled(nan ? GDL_FP_INVALID : 0u))
            text_draw_publish(&k);
        gdl_guest_fp_instruction(nan ? GDL_FP_INVALID : 0u, 0x8004C17Cu);
        gdl_guest_fcc_write(0u, (uint32_t)(!nan && yscale == 1.0f));
    }
    if (yscale != 1.0f)
        mb_tree_800ae278(1.0f, 1.0f);
    return queued;
}

/* 0x8004C1C4  printf to the print buffer and draw it at scale 1.  The printf
 * arguments follow fmt in the caller's stack argument area. */
gaddr TextPrintf(int32_t x, int32_t y, uint32_t font, uint32_t colour, gaddr fmt)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38);
    gaddr queued;

    vsprintf_guest(G_TEXT_PRINT_BUF, fmt, frame + 0x38 + 0x14);
    queued = TextDraw(x, y, font, colour, 1.0f, 1.0f, G_TEXT_PRINT_BUF);
    gdl_guest_frame_release();
    return queued;
}

/* 0x8004C250  TextPrintf with a scale (height factor 1). */
gaddr TextPrintfScaled(int32_t x, int32_t y, uint32_t font, uint32_t colour, float scale, gaddr fmt)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    gaddr queued;

    vsprintf_guest(G_TEXT_PRINT_BUF, fmt, frame + 0x40 + 0x18);
    queued = TextDraw(x, y, font, colour, scale, 1.0f, G_TEXT_PRINT_BUF);
    gdl_guest_frame_release();
    return queued;
}

/* 0x8004C2E8  Width in pixels of `text` in font slot (font & 0xFF) at the
 * given width scale.  Selects the font for the measurement and restores the
 * previous one when it differs (the width scale is left set). */
int32_t TextStringWidth(gaddr text, uint32_t font, float scale)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t slot = font & TEXT_FONT_MASK;
    uint32_t previous = mb_tree_800ae2f4(slot);
    int32_t width;

    mb_tree_800ae23c(scale, 0.0f);
    width = (int32_t)gdl_call_i4(FN_TEXT_PIXEL_WIDTH, text, 0, 0, 0);
    if (previous != slot)
        mb_tree_800ae2f4(previous);
    return width;
}

/* 0x8004C35C  Height in pixels of a font (slot < 0: the current one) at the
 * given scale, truncated. */
/* Precise FP contract (agent p9b_misc, 2026-11-18): CVT.S.W 0x8004C378, MUL.S 0x8004C37C and TRUNC.W.S 0x8004C388 are
 * reported at their raw PCs with their V/Z/O causes (a NaN operand is Invalid; a product that is NaN or outside int32
 * makes the truncation Invalid, result 0x7FFFFFFF when the trap is masked).  Before an enabled cause traps, the
 * registers the original holds there are published: V0 (the height), f0 and, at the MUL.S, f20 = scale (the caller's
 * f20 is restored by LDC1 before the TRUNC.W.S). */
static uint32_t text_fp_enabled(uint32_t causes)
{
    const uint32_t e = gdl_guest_fcr31_read32();
    return causes & ((((e >> 11) & 1u) ? GDL_FP_INVALID : 0u) | (((e >> 10) & 1u) ? GDL_FP_DIVZERO : 0u) |
                     (((e >> 9) & 1u) ? GDL_FP_OVERFLOW : 0u));
}
static void text_height_publish(int32_t height, float f0, const float *f20)
{
    gdl_guest_gpr_out_set(2u, (uint64_t)(int64_t)height);
    gdl_guest_fpr_out_set(0u, (gdl_guest_fpr_read64(0u) & UINT64_C(0xFFFFFFFF00000000)) | gdl_fbits(f0));
    if (f20) /* MTC1 a1, f20 */
        gdl_guest_fpr_out_set(20u, (gdl_guest_fpr_read64(20u) & UINT64_C(0xFFFFFFFF00000000)) | gdl_fbits(*f20));
    else     /* LDC1 has restored the caller's f20 */
        gdl_guest_fpr_out_set(20u, gdl_guest_fpr_read64(20u));
}

int32_t TextFontHeight(int32_t font, float scale)
{
    const int32_t height = (int32_t)gdl_call_i4(FN_FONT_HEIGHT, (uint32_t)font, 0, 0, 0);
    const float fh = (float)height;
    gdl_guest_fp_instruction(0u, 0x8004C378u);                  /* CVT.S.W: Inexact only */

    const unsigned csr = _mm_getcsr();
    _mm_setcsr(csr & ~0x3Fu);
    const float product = pfp_mul_op(fh, scale);
    const unsigned flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(csr);
    uint32_t causes = pfp_causes_of(flags) | (pfp_is_nan(scale) ? GDL_FP_INVALID : 0u);
    if (text_fp_enabled(causes))
        text_height_publish(height, fh, &scale);
    gdl_guest_fp_instruction(causes, 0x8004C37Cu);              /* MUL.S */

    const int invalid = product != product || product >= 2147483648.0f || product < -2147483648.0f;
    causes = invalid ? GDL_FP_INVALID : 0u;
    if (text_fp_enabled(causes))
        text_height_publish(height, product, 0);
    gdl_guest_fp_instruction(causes, 0x8004C388u);              /* TRUNC.W.S */
    return invalid ? 0x7FFFFFFF : (int32_t)product;
}

/* 0x8004C398  Load fonts and messages and clear a text field of the four
 * player records. */
void TextInit(void)
{
    int32_t p;

    FontLoadAll();
    for (p = 3; p >= 0; p--)
        GVAR(int32_t, G_PLAYERS + (uint32_t)p * 0x964u + PLAYER_TEXT_960) = 0;
}

/* 0x8004C3D4  Load the message file of the current language, bind its six
 * blocks and give each font named in it the slot of the font of that name
 * (slot 0 when no font has the name). */
void TextLoadStrings(void)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t i;
    uint32_t k;
    gaddr file;

    if (GVAR(int32_t, G_TEXT_LANGUAGE) == 1)
        file = file_load(STR_TEXT_DIR, STR_JAPANESE_ROM);
    else
        file = file_load(STR_TEXT_DIR, STR_ENGLISH_ROM);
    ResDirBind(G_TEXT_RESDIR, file);
    GVAR(gaddr, G_TEXT_FONTS) = ResDirGet(G_TEXT_RESDIR, TEXT_KEY_FONT, G_TEXT_FONT_COUNT);
    GVAR(gaddr, G_TEXT_DATA) = ResDirGet(G_TEXT_RESDIR, TEXT_KEY_TEXT, G_TEXT_DATA_SIZE);
    GVAR(gaddr, G_TEXT_OFFSETS) = ResDirGet(G_TEXT_RESDIR, TEXT_KEY_TOFF, G_TEXT_TOFF_COUNT);
    GVAR(gaddr, G_TEXT_MESSAGES) = ResDirGet(G_TEXT_RESDIR, TEXT_KEY_STRS, G_TEXT_MESSAGE_COUNT);
    GVAR(gaddr, G_TEXT_LIST_MSGS) = ResDirGet(G_TEXT_RESDIR, TEXT_KEY_LOFF, G_TEXT_LOFF_COUNT);
    GVAR(gaddr, G_TEXT_LISTS) = ResDirGet(G_TEXT_RESDIR, TEXT_KEY_LIST, G_TEXT_LIST_COUNT);
    /* the table address and the count are read from memory again at every use */
    for (i = 0; i < GVAR(int32_t, G_TEXT_FONT_COUNT); i++) {
        text_font(i)->slot = 0;
        for (k = 0; k < TEXT_FONT_COUNT; k++) {
            if (gdl_strcmp(text_font(i)->name, GPTR(const char, GPTR(gaddr, G_FONT_NAMES)[k])) == 0) {
                text_font(i)->slot = (int32_t)k;
                break;
            }
        }
    }
}

/* 0x8004C5A0  Address of string `line` of message `msg`, or 0 when the
 * message has no such line (line >= its line count; a negative line is not
 * checked).  When font_out is not 0 and the message names a font, its slot
 * is stored there. */
gaddr TextGetString(int32_t msg, int32_t line, gaddr font_out)
{
    TextMessage *m = message(msg);
    int32_t offset;

    if (!(line < m->lines))
        return 0;
    offset = text_offset(m->first + line);
    if (font_out != 0 && m->font >= 0)
        GVAR(int32_t, font_out) = text_font(m->font)->slot;
    return GVAR(gaddr, G_TEXT_DATA) + (uint32_t)offset;
}

/* 0x8004C628  Message number at position `index` of list `list`, or -1 past
 * its end (a negative index is not checked). */
int32_t TextListGet(int32_t list, int32_t index)
{
    TextList *l = GPTR(TextList, GVAR(gaddr, G_TEXT_LISTS) + (uint32_t)list * 8u);

    if (index < l->count)
        return GPTR(int32_t, GVAR(gaddr, G_TEXT_LIST_MSGS))[l->first + index];
    return -1;
}

/* 0x8004C670  TextGetString of the message at position `index` of list
 * `list`; 0 past the end of the list. */
gaddr TextListGetString(int32_t list, int32_t index, int32_t line, gaddr font_out)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t msg = TextListGet(list, index);

    if (msg < 0)
        return 0;
    return TextGetString(msg, line, font_out);
}

/* 0x8004C6C0  Scale of a message. */
float TextMessageScale(int32_t msg)
{
    return message(msg)->scale;
}

/* 0x8004C6E4  Set the global message scale, keeping the previous value for
 * TextPopScale (one level).  Returns the previous value. */
float TextPushScale(float scale)
{
    float previous = GVAR(float, G_TEXT_SCALE);

    GVAR(float, G_TEXT_SCALE) = scale;
    GVAR(float, G_TEXT_SCALE_SAVED) = previous;
    return previous;
}

/* 0x8004C6FC  Return the global message scale to the value before the last
 * TextPushScale.  Returns that value. */
float TextPopScale(void)
{
    float scale = GVAR(float, G_TEXT_SCALE_SAVED);

    GVAR(float, G_TEXT_SCALE) = scale;
    return scale;
}

/* Font of a message drawer: the caller's font unless it is negative, or a
 * small font (below 10) while the message wants a large one (the kanji fonts
 * 10..12). */
static int32_t message_font(int32_t font, int32_t message_slot)
{
    if (font < 0 || (font < 10 && message_slot >= 10))
        return message_slot;
    return font;
}

/* 0x8004C710  Format line `line` of message `msg` with the printf arguments
 * that follow and draw it with the message's scale.  font < 0 uses the
 * message font (see message_font).  Prints an error and returns 0 when the
 * message has no such line. */
gaddr DrawStringText(int32_t x, int32_t y, int32_t font, uint32_t colour, int32_t msg, int32_t line)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x58);
    gaddr message_slot = frame + 0x20; /* int32: set by TextGetString only when the message names a font */
    gaddr text = TextGetString(msg, line, message_slot);
    float scale, aspect;
    gaddr queued;

    if (text == 0) {
        debug_printf2(STR_DST_ERROR, (uint32_t)msg, (uint32_t)line);
        gdl_guest_frame_release();
        return 0;
    }
    vsprintf_guest(G_TEXT_PRINT_BUF, text, frame + 0x58 + 0x18);
    scale = message(msg)->scale * GVAR(float, G_TEXT_SCALE);
    aspect = message(msg)->aspect;
    /* Original bug kept: when the message names no font, message_slot was
     * never written and this reads whatever the stack held there. */
    if (font < 0)
        font = GVAR(int32_t, message_slot);
    else if (font < 10 && GVAR(int32_t, message_slot) >= 10)
        font = GVAR(int32_t, message_slot);
    if (y & TEXT_VCENTRE) {
        y &= ~(int32_t)TEXT_VCENTRE;
        y -= TextFontHeight(font, scale) / 2;
    }
    queued = TextDraw(x, y, (uint32_t)font, colour, scale, aspect, G_TEXT_PRINT_BUF);
    gdl_guest_frame_release();
    return queued;
}

/* 0x8004C86C  Draw every line of message `msg`, one under the other, `spacing`
 * pixels apart plus the font height.  TEXT_VCENTRE in y centres the block on
 * y.  Returns 0, or DebugPrintf's result when the message has no line. */
/* Precise FP of DrawStringTextMulti: the MUL.S 0x8004C908 (message scale * G_TEXT_SCALE) is reported with its V/Z/O
 * causes (a NaN operand is Invalid).  Its trap bank, also live across the precise TextFontHeight call that follows:
 * S0 = message record, S1 = 0, S2 = y, S3 = spacing, S4 = font, S5 = msg, S6 = colour, S7 = x; f0 = G_TEXT_SCALE
 * (low word; the MUL.S has not written f20, so the f20 lane is still the caller's; the test compares f0 only). */
static void text_multi_publish(gaddr m, int32_t x, int32_t y, int32_t spacing, int32_t font, uint32_t colour, int32_t msg)
{
    gdl_guest_gpr_out_set(16u, (uint64_t)(int64_t)(int32_t)m);
    gdl_guest_gpr_out_set(17u, 0u);
    gdl_guest_gpr_out_set(18u, (uint64_t)(int64_t)y);
    gdl_guest_gpr_out_set(19u, (uint64_t)(int64_t)spacing);
    gdl_guest_gpr_out_set(20u, (uint64_t)(int64_t)font);
    gdl_guest_gpr_out_set(21u, (uint64_t)(int64_t)msg);
    gdl_guest_gpr_out_set(22u, (uint64_t)(int64_t)(int32_t)colour);
    gdl_guest_gpr_out_set(23u, (uint64_t)(int64_t)x);
}
static float text_multi_scale(gaddr m, float message_scale, int32_t x, int32_t y, int32_t spacing, int32_t font,
                              uint32_t colour, int32_t msg)
{
    const float global = GVAR(float, G_TEXT_SCALE);
    const unsigned csr = _mm_getcsr();
    _mm_setcsr(csr & ~0x3Fu);
    const float product = pfp_mul_op(message_scale, global);
    const unsigned flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(csr);
    const uint32_t causes = pfp_causes_of(flags) | ((pfp_is_nan(message_scale) || pfp_is_nan(global)) ? GDL_FP_INVALID : 0u);

    if (text_fp_enabled(causes)) {
        text_multi_publish(m, x, y, spacing, font, colour, msg);
        gdl_guest_fpr_out_set(0u, (gdl_guest_fpr_read64(0u) & UINT64_C(0xFFFFFFFF00000000)) | gdl_fbits(global));
        gdl_guest_fpr_out_set(20u, gdl_guest_fpr_read64(20u));
    }
    gdl_guest_fp_instruction(causes, 0x8004C908u);
    return product;
}

uint32_t DrawStringTextMulti(int32_t x, int32_t y, int32_t spacing, int32_t font, uint32_t colour, int32_t msg)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x60);
    gaddr message_slot = frame + 0x20; /* int32 */
    TextMessage *m = message(msg);
    float scale, aspect;
    int32_t height, line, line_y;
    uint32_t result = 0;

    /* a negative font index reads before the table (not checked) */
    GVAR(int32_t, message_slot) = text_font(m->font)->slot;
    scale = text_multi_scale((GVAR(gaddr, G_TEXT_MESSAGES) + (uint32_t)msg * 0x14u), m->scale, x, y, spacing, font, colour, msg);
    aspect = m->aspect;
    font = message_font(font, GVAR(int32_t, message_slot));
    text_multi_publish((GVAR(gaddr, G_TEXT_MESSAGES) + (uint32_t)msg * 0x14u), x, y, spacing, font, colour, msg); /* the bank if TextFontHeight traps */
    height = TextFontHeight(font, scale);
    spacing += height;
    if (y & TEXT_VCENTRE) {
        y &= ~(int32_t)TEXT_VCENTRE;
        y -= (spacing * (m->lines - 1) + height) / 2;
    }
    line = 0;
    line_y = y;
    for (;;) {
        gaddr text = TextGetString(msg, line, message_slot);
        if (text == 0)
            break;
        TextDraw(x, line_y, (uint32_t)font, colour, scale, aspect, text);
        line_y += spacing;
        line++;
    }
    if (line == 0)
        result = debug_printf2(STR_DSTMULTI_ERROR, (uint32_t)msg, 0);
    gdl_guest_frame_release();
    return result;
}

/* 0x8004CA04  Like DrawStringTextMulti, but the lines (at most 8) are joined
 * with '\n', formatted together with the printf arguments that follow, and
 * split again, so arguments may continue across lines.  Returns 0.
 * Original bug kept: the error message reports the line number one too high. */
/* Precise FP of DrawStringTextMLines: the MUL.S 0x8004CA9C as in DrawStringTextMulti; its trap bank (also live
 * across the TextFontHeight call): S0 = message record, S2 = 0, S4 = y, S5 = font, S6 = spacing, S7 = msg, f0 =
 * G_TEXT_SCALE (low word), f20 the caller's (S1, S3 and FP still hold the caller's values: not part of the bank). */
static void text_mlines_publish(gaddr m, int32_t y, int32_t spacing, int32_t font, int32_t msg)
{
    gdl_guest_gpr_out_set(16u, (uint64_t)(int64_t)(int32_t)m);
    gdl_guest_gpr_out_set(18u, 0u);
    gdl_guest_gpr_out_set(20u, (uint64_t)(int64_t)y);
    gdl_guest_gpr_out_set(21u, (uint64_t)(int64_t)font);
    gdl_guest_gpr_out_set(22u, (uint64_t)(int64_t)spacing);
    gdl_guest_gpr_out_set(23u, (uint64_t)(int64_t)msg);
}

uint32_t DrawStringTextMLines(int32_t x, int32_t y, int32_t spacing, int32_t font, uint32_t colour, int32_t msg)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x78);
    TextMessage *m = message(msg);
    gaddr lines[TEXT_MLINES_MAX];
    float scale, aspect;
    int32_t height, count, next, i, written;
    gaddr p;

    {
        const gaddr rec = GVAR(gaddr, G_TEXT_MESSAGES) + (uint32_t)msg * 0x14u;
        const float global = GVAR(float, G_TEXT_SCALE);
        int32_t message_slot = text_font(m->font)->slot;
        const unsigned csr = _mm_getcsr();
        _mm_setcsr(csr & ~0x3Fu);
        scale = pfp_mul_op(m->scale, global);
        const unsigned flags = _mm_getcsr() & 0x3Fu;
        _mm_setcsr(csr);
        const uint32_t causes = pfp_causes_of(flags) | ((pfp_is_nan(m->scale) || pfp_is_nan(global)) ? GDL_FP_INVALID : 0u);
        if (text_fp_enabled(causes)) {
            text_mlines_publish(rec, y, spacing, font, msg);
            gdl_guest_fpr_out_set(0u, (gdl_guest_fpr_read64(0u) & UINT64_C(0xFFFFFFFF00000000)) | gdl_fbits(global));
            gdl_guest_fpr_out_set(20u, gdl_guest_fpr_read64(20u));
        }
        gdl_guest_fp_instruction(causes, 0x8004CA9Cu);       /* MUL.S */
        aspect = m->aspect;
        font = message_font(font, message_slot);
        text_mlines_publish(rec, y, spacing, font, msg);     /* the bank if TextFontHeight traps */
    }
    height = TextFontHeight(font, scale);
    spacing += height;
    if (y & TEXT_VCENTRE) {
        y &= ~(int32_t)TEXT_VCENTRE;
        y -= (spacing * (m->lines - 1) + height) / 2;
    }
    GVAR(char, G_TEXT_MLINES_SRC) = 0;
    count = 0;
    next = 0;
    if (m->lines > 0) {
        for (;;) {
            gaddr text;
            if (count == TEXT_MLINES_MAX)
                break;
            text = TextGetString(msg, next++, 0);
            if (text == 0) {
                if (count == 0)
                    debug_printf2(STR_DSTMLINES_ERROR, (uint32_t)msg, (uint32_t)next);
                break;
            }
            gdl_strcat(GPTR(char, G_TEXT_MLINES_SRC), GPTR(const char, text));
            gdl_strcat(GPTR(char, G_TEXT_MLINES_SRC), GPTR(const char, STR_NEWLINE));
            count++;
            if (!(count < m->lines))
                break;
        }
    }
    written = vsprintf_guest(G_TEXT_MLINES_BUF, G_TEXT_MLINES_SRC, frame + 0x78 + 0x18);
    p = G_TEXT_MLINES_BUF;
    for (i = 0; i < count; i++) {
        lines[i] = p;
        p = gdl_guest(gdl_strchr(GPTR(const char, p), '\n'));
        GVAR(char, p) = 0;
        p++;
    }
    for (i = 0; i < count; i++) {
        TextDraw(x, y, (uint32_t)font, colour, scale, aspect, lines[i]);
        y += spacing;
    }
    gdl_guest_frame_release();
    /* v0 of the original: 0 from the last loop test, or vsprintf's result when no line was
     * joined; the joined text is then empty, so that result is 0 as well */
    (void)written;
    return 0;
}

/* 0x8004CC68  Width in pixels of line `line` of message `msg` in its font
 * at scale (scale * message scale); 0 past the last line.  A negative line
 * gives the width of the widest line. */
int32_t TextMessageWidth(int32_t msg, int32_t line, float scale)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    TextMessage *m = message(msg);
    int32_t slot = text_font(m->font)->slot;
    float s = scale * m->scale;
    int32_t widest = 0;

    if (line >= 0) {
        if (line < m->lines)
            widest = TextStringWidth(GVAR(gaddr, G_TEXT_DATA) + (uint32_t)text_offset(m->first + line), (uint32_t)slot, s);
        return widest;
    }
    for (line = 0; line < m->lines; line++) {
        int32_t width = TextStringWidth(GVAR(gaddr, G_TEXT_DATA) + (uint32_t)text_offset(m->first + line), (uint32_t)slot, s);
        if (widest < width)
            widest = width;
    }
    return widest;
}

/* 0x8004CDA4  Height in pixels of line `line` of message `msg` (its font
 * height; 0 past the last line), or for a negative line the height of the
 * whole message drawn with `spacing` between lines. */
int32_t TextMessageHeight(int32_t msg, int32_t line, int32_t spacing, float scale)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    TextMessage *m = message(msg);
    int32_t slot = text_font(m->font)->slot;
    float s = scale * m->scale;
    int32_t height;

    if (line >= 0) {
        if (line < m->lines)
            return TextFontHeight(slot, s);
        return 0;
    }
    height = TextFontHeight(slot, s);
    spacing += height;
    return height + spacing * (m->lines - 1);
}

/* 0x8004CE64  Number of lines of a message. */
int32_t TextMessageLines(int32_t msg)
{
    return message(msg)->lines;
}
