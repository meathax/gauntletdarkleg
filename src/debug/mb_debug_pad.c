/* Module mb_debug, part 2: the debug controller word and the pages of the renderer debug display. */
#include "gdl_fp.h"
#include "debug_a.h"

#define G_DBG_PAD_BITS   0x8015742Cu /* u32: buttons of the debug controller (read by MBDebugPageControl) */
#define G_DBG_PAD_ENABLE 0x80157430u /* u32: non-zero while the debug controller is read */

/* 0x800AE6C8
 * Pack the 31 debug switch words of GameMainLoop into the controller bit word G_DBG_PAD_BITS and store the last
 * word as the enable flag.  sw[0..3] are the four register arguments, sw[4..30] the stack words (the original takes
 * them as 31 parameters); each non-zero word sets one bit, bit 0 = sw[0] up to 0x1000 = sw[12]; sw[13] sets
 * 0x20000000, sw[14..17] 0x2000..0x10000, sw[18] both 0x20000 and 0x40000, sw[19] is unused, sw[20..28]
 * 0x80000..0x8000000 and sw[29] 0x10000000 (stored in a second write, as the original does). */
void MBDebugPadPack(const uint32_t sw[31])
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t pad = sw[0] != 0;

    if (sw[1]) pad |= 0x2u;
    if (sw[2]) pad |= 0x4u;
    if (sw[3]) pad |= 0x8u;
    if (sw[4]) pad |= 0x10u;
    if (sw[5]) pad |= 0x20u;
    if (sw[6]) pad |= 0x40u;
    if (sw[7]) pad |= 0x80u;
    if (sw[8]) pad |= 0x100u;
    if (sw[9]) pad |= 0x200u;
    if (sw[10]) pad |= 0x400u;
    if (sw[11]) pad |= 0x800u;
    if (sw[12]) pad |= 0x1000u;
    if (sw[13]) pad |= 0x20000000u;
    if (sw[14]) pad |= 0x2000u;
    if (sw[15]) pad |= 0x4000u;
    if (sw[16]) pad |= 0x8000u;
    if (sw[17]) pad |= 0x10000u;
    if (sw[18]) pad |= 0x20000u;
    if (sw[18]) pad |= 0x40000u;
    if (sw[20]) pad |= 0x80000u;
    if (sw[21]) pad |= 0x100000u;
    if (sw[22]) pad |= 0x200000u;
    if (sw[23]) pad |= 0x400000u;
    if (sw[24]) pad |= 0x800000u;
    if (sw[25]) pad |= 0x1000000u;
    if (sw[26]) pad |= 0x2000000u;
    if (sw[27]) pad |= 0x4000000u;
    if (sw[28]) pad |= 0x8000000u;
    DBG_U32(G_DBG_PAD_BITS) = pad;
    if (sw[29])
        DBG_U32(G_DBG_PAD_BITS) = pad | 0x10000000u;
    DBG_U32(G_DBG_PAD_ENABLE) = sw[30];
}

/* ---- fog / vertex debug pages: the state block at 0x80157640 and the tables behind the pages ---- */
#define G_DBG_PAGE_VALUE    0x801576F4u /* float: value shown and edited on the current page */
#define G_DBG_PAGE_NEW      0x801576CCu /* float: page requested */
#define G_DBG_PAGE_LAST     0x80157D88u /* int: page whose value is held in the fields below */
#define G_DBG_PAGE_STATE    0x80157640u /* page state block (see MBDebugFogPageStep) */
#define G_DBG_PAGE_RECORDS  0x80157BF8u /* 10 records of 40 bytes, one per page */
#define G_DBG_FOG_STEP      0x80157BD4u /* int: fog parameter 0 */
#define G_DBG_FOG_R         0x80157BD8u /* int: red */
#define G_DBG_FOG_G         0x80157BDCu /* int: green */
#define G_DBG_FOG_B         0x80157BE0u /* int: blue */
#define G_DBG_FOG_NEAR      0x80157BE4u /* int */
#define G_DBG_FOG_FAR       0x80157BE8u /* int */
#define G_DBG_FOG_FLOAT0    0x80157BECu /* float */
#define G_DBG_FOG_FLOAT1    0x80157BF0u /* float */
#define G_DBG_FOG_FLOAT2    0x80157BF4u /* float */
#define FN_MB_SET_FOG       0x800ABF68u /* MBSetFog(color, a1, f, f, stack: three floats) */

/* 0x800B0498
 * Store the page value into the field of the current page (pages 0..9: the int fields step, red+green+blue, red ... or the
 * float fields) and apply the fog: MBSetFog(red<<16 | green<<8 | blue, step, near, far, 0.1 * float1, 0.1 * float2,
 * 0.01 * float0). */
void mb_debug_800b0498(void)
{
    uint32_t page = (uint32_t)(int32_t)DBG_F32(G_DBG_PAGE_NEW);
    float v = DBG_F32(G_DBG_PAGE_VALUE);
    gdl_guest_regs r = { { 0 } };
    float f1, f2, f0;

    if (page < 10u) {
        switch (page) {
        case 0: DBG_I32(G_DBG_FOG_STEP) = (int32_t)v; break;
        case 1: DBG_F32(G_DBG_FOG_FLOAT0) = v; break;
        case 2: {
            int32_t n = (int32_t)v;

            DBG_I32(G_DBG_FOG_R) = n;
            DBG_I32(G_DBG_FOG_G) = n;
            DBG_I32(G_DBG_FOG_B) = n;
            break;
        }
        case 3: DBG_I32(G_DBG_FOG_NEAR) = (int32_t)v; break;
        case 4: DBG_I32(G_DBG_FOG_FAR) = (int32_t)v; break;
        case 5: DBG_F32(G_DBG_FOG_FLOAT1) = v; break;
        case 6: DBG_F32(G_DBG_FOG_FLOAT2) = v; break;
        case 7: DBG_I32(G_DBG_FOG_R) = (int32_t)v; break;
        case 8: DBG_I32(G_DBG_FOG_G) = (int32_t)v; break;
        default: DBG_I32(G_DBG_FOG_B) = (int32_t)v; break;
        }
    }
    f1 = DBG_F32(G_DBG_FOG_FLOAT1) * gdl_bits_float(0x3DCCCCCDu);
    f2 = DBG_F32(G_DBG_FOG_FLOAT2) * gdl_bits_float(0x3DCCCCCDu);
    f0 = DBG_F32(G_DBG_FOG_FLOAT0) * gdl_bits_float(0x3C23D70Au);
    r.a[0] = ((uint32_t)DBG_I32(G_DBG_FOG_R) << 16) | ((uint32_t)DBG_I32(G_DBG_FOG_G) << 8) | (uint32_t)DBG_I32(G_DBG_FOG_B);
    r.a[1] = DBG_U32(G_DBG_FOG_STEP);
    r.a[2] = gdl_fbits((float)DBG_I32(G_DBG_FOG_NEAR));
    r.a[3] = gdl_fbits((float)DBG_I32(G_DBG_FOG_FAR));
    r.stack[0] = gdl_fbits(f1);
    r.stack[1] = gdl_fbits(f2);
    r.stack[2] = gdl_fbits(f0);
    r.stack_words = 3;
    gdl_guest_call(FN_MB_SET_FOG, &r);
}

/* 0x800B0144
 * Page change of the fog display: when the requested page differs from the page last shown, keep the edited value
 * in the field of the old page, load the 40-byte record of the new page into the state block (+0xA0..+0xB0, +0xBC, +0xC0,
 * +0xC4) and set the page value from the new page's field (some pages also set a limit: +1 or -1 of the edited value). */
void mb_debug_800b0144(void)
{
    int32_t last = DBG_I32(G_DBG_PAGE_LAST);
    uint32_t page, rec;

    if ((float)last == DBG_F32(G_DBG_PAGE_NEW))
        return;
    if ((uint32_t)last < 10u) {
        float v = DBG_F32(G_DBG_PAGE_VALUE);

        switch (last) {
        case 0: DBG_I32(G_DBG_FOG_STEP) = (int32_t)v; break;
        case 1: DBG_F32(G_DBG_FOG_FLOAT0) = v; break;
        case 2: {
            int32_t n = (int32_t)v;

            DBG_I32(G_DBG_FOG_R) = n;
            DBG_I32(G_DBG_FOG_G) = n;
            DBG_I32(G_DBG_FOG_B) = n;
            break;
        }
        case 3: DBG_I32(G_DBG_FOG_NEAR) = (int32_t)v; break;
        case 4: DBG_I32(G_DBG_FOG_FAR) = (int32_t)v; break;
        case 5: DBG_F32(G_DBG_FOG_FLOAT1) = v; break;
        case 6: DBG_F32(G_DBG_FOG_FLOAT2) = v; break;
        case 7: DBG_I32(G_DBG_FOG_R) = (int32_t)v; break;
        case 8: DBG_I32(G_DBG_FOG_G) = (int32_t)v; break;
        default: DBG_I32(G_DBG_FOG_B) = (int32_t)v; break;
        }
    }
    page = (uint32_t)(int32_t)DBG_F32(G_DBG_PAGE_STATE + 0x8C);
    rec = G_DBG_PAGE_RECORDS + page * 40u;
    DBG_U32(G_DBG_PAGE_STATE + 0xA0) = DBG_U32(rec + 0);
    DBG_U32(G_DBG_PAGE_STATE + 0xA4) = DBG_U32(rec + 4);
    DBG_U32(G_DBG_PAGE_STATE + 0xA8) = DBG_U32(rec + 8);
    DBG_U32(G_DBG_PAGE_STATE + 0xAC) = DBG_U32(rec + 12);
    DBG_U32(G_DBG_PAGE_STATE + 0xB0) = DBG_U32(rec + 16);
    DBG_U32(G_DBG_PAGE_STATE + 0xBC) = DBG_U32(rec + 28);
    DBG_U32(G_DBG_PAGE_STATE + 0xC0) = DBG_U32(rec + 32);
    {
        uint32_t last_word = DBG_U32(rec + 36);

        DBG_U32(G_DBG_PAGE_LAST) = page;
        DBG_U32(G_DBG_PAGE_STATE + 0xC4) = last_word;
    }
    if (!(page < 10u))
        return;
    switch (page) {
    case 0: DBG_F32(G_DBG_PAGE_VALUE) = (float)DBG_I32(G_DBG_FOG_STEP); break;
    case 1: DBG_F32(G_DBG_PAGE_VALUE) = DBG_F32(G_DBG_FOG_FLOAT0); break;
    case 2: {
        int32_t third = (DBG_I32(G_DBG_FOG_R) + DBG_I32(G_DBG_FOG_G) + DBG_I32(G_DBG_FOG_B)) / 3;

        DBG_F32(G_DBG_PAGE_VALUE) = (float)third;
        break;
    }
    case 3: {
        int32_t n = DBG_I32(G_DBG_FOG_NEAR);

        DBG_F32(G_DBG_PAGE_VALUE) = (float)n;
        DBG_F32(0x80157CB4u) = (float)(n + 1);
        break;
    }
    case 4: {
        int32_t n = DBG_I32(G_DBG_FOG_FAR);

        DBG_F32(G_DBG_PAGE_VALUE) = (float)n;
        DBG_F32(0x80157C90u) = (float)(n - 1);
        break;
    }
    case 5: {
        float v = DBG_F32(G_DBG_FOG_FLOAT1);

        DBG_F32(G_DBG_PAGE_VALUE) = v;
        DBG_F32(0x80157D04u) = v + 1.0f;
        break;
    }
    case 6: {
        float v = DBG_F32(G_DBG_FOG_FLOAT2);

        DBG_F32(G_DBG_PAGE_VALUE) = v;
        DBG_F32(0x80157CE0u) = v - 1.0f;
        break;
    }
    case 7: DBG_F32(G_DBG_PAGE_VALUE) = (float)DBG_I32(G_DBG_FOG_R); break;
    case 8: DBG_F32(G_DBG_PAGE_VALUE) = (float)DBG_I32(G_DBG_FOG_G); break;
    default: DBG_F32(G_DBG_PAGE_VALUE) = (float)DBG_I32(G_DBG_FOG_B); break;
    }
}

/* ---- the vertex marker pages ---- */
#define G_DBG_ASM_CTX     0x80157E84u /* gaddr: assembly mesh context: the 3x4 view matrix at +0x4C .. +0x78 */
#define G_DBG_CUR_VIEW    0x8021D1F4u /* gaddr: current view (clip distance +0x5C, viewport scale and offset +0x120 .. +0x134) */
#define G_DBG_MARKER      0x80157AC8u /* marker state block */

/* 0x800B12CC
 * Reset the marker state: indices +0x2C, +0x30, +0x34 and +0x48 to -1, +0x44 to 1, +0x78 to 0, and (when +4 is set and
 * +0x10 is clear) +0x38, +0x3C, +0x40 to -1. */
void mb_debug_800b12cc(void)
{
    uint32_t s = G_DBG_MARKER;
    int32_t flag = DBG_I32(s + 4);

    DBG_I32(s + 0x2C) = -1;
    DBG_I32(s + 0x30) = -1;
    DBG_I32(s + 0x34) = -1;
    DBG_I32(s + 0x44) = 1;
    DBG_I32(s + 0x48) = -1;
    DBG_I32(s + 0x78) = 0;
    if (flag != 0 && DBG_I32(s + 0x10) == 0) {
        DBG_I32(s + 0x38) = -1;
        DBG_I32(s + 0x3C) = -1;
        DBG_I32(s + 0x40) = -1;
    }
}

/* 0x800B131C
 * Project the point (x, y, z) through the 3x4 matrix of the assembly mesh context and the viewport of the current view:
 * screen x and y (offset + scale * coordinate / depth) and 1/depth scaled.  Returns 1 when the point is nearer than a fifth
 * of the view's clip distance or off the +-2040 screen square, otherwise 0 (with the depth value clamped to 0..65535). */
int32_t mb_debug_800b131c(float *out_x, float *out_y, float *out_w, float x, float y, float z)
{
    gaddr m = DBG_U32(G_DBG_ASM_CTX), view;
    float f0, f1, f2, f3, f4, f5, f6, f7 = x, near_limit;

    f5 = y;
    f6 = z;
    f0 = DBG_F32(m + 0x60) * f5;
    f2 = DBG_F32(m + 0x58) * f5;
    f1 = f0 + DBG_F32(m + 0x54) * f7;
    f3 = f1 + DBG_F32(m + 0x6C) * f6;
    f0 = f2 + DBG_F32(m + 0x4C) * f7;
    f4 = f0 + DBG_F32(m + 0x64) * f6;
    f0 = DBG_F32(m + 0x5C) * f5;
    f3 = f3 + DBG_F32(m + 0x78);
    f4 = f4 + DBG_F32(m + 0x70);
    f1 = f0 + DBG_F32(m + 0x50) * f7;
    f0 = f1 + DBG_F32(m + 0x68) * f6;
    f6 = f0 + DBG_F32(m + 0x74);
    if (f3 == 0.0f)
        f5 = gdl_bits_float(0x477FFF00u);
    else
        f5 = 1.0f / f3;
    view = DBG_U32(G_DBG_CUR_VIEW);
    near_limit = DBG_F32(view + 0x5C) * gdl_bits_float(0x3E4CCCCDu);
    if (f3 < near_limit)
        return 1;
    f0 = f4 * f5;
    *out_x = DBG_F32(view + 0x120) + f0 * DBG_F32(view + 0x12C);
    view = DBG_U32(G_DBG_CUR_VIEW);
    f0 = f6 * f5;
    *out_y = DBG_F32(view + 0x124) + f0 * DBG_F32(view + 0x130);
    view = DBG_U32(G_DBG_CUR_VIEW);
    f0 = f5 * DBG_F32(view + 0x134);
    *out_w = f0;
    f3 = gdl_bits_float(0x44FF0000u);
    f2 = gdl_bits_float(0xC4FF0000u);
    f1 = *out_x;
    if (f3 < f1)
        return 1;
    if (f1 < f2)
        return 1;
    f1 = *out_y;
    if (f3 < f1)
        return 1;
    if (f1 < f2)
        return 1;
    f1 = gdl_bits_float(0x477FFF00u);
    if (f1 < f0)
        *out_w = f1;
    f0 = *out_w;
    f1 = 0.0f;
    if (f0 < f1)
        *out_w = f1;
    return 0;
}

#define FN_GR_COLOR_COMBINE  0x800FF360u /* grColorCombine(function, factor, local, other, invert) */
#define FN_GR_ALPHA_COMBINE  0x800FE798u /* grAlphaCombine(function, factor, local, other, invert) */
#define FN_GR_CONSTANT_COLOR 0x800FF668u /* grConstantColorValue(color) */
#define G_DBG_MARKER_COLOR_SEL 0x801577E4u /* float: marker colour mode (0..10) */
#define G_DBG_PAGE_NUMBER  0x80157BBCu /* int: debug page, > 0 while a page is shown */

/* Glide call with five arguments (the fifth on the stack) */
static void glide5(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t stack0)
{
    gdl_guest_regs r = { { a0, a1, a2, a3 } };

    r.stack[0] = stack0;
    r.stack_words = 1;
    gdl_guest_call(fn, &r);
}

/* 0x800B1084
 * Apply the marker colour mode of the debug marker page (G_DBG_MARKER+0x18 = lock, +4 = marker on, +0x1C = alpha on, the
 * glide state record at +0xE4 and its backup at +0xE8): the mode (0..10, a float at 0x801577E4) chooses a constant colour
 * (modes 1 and 6..10: 0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFF00, 0xFFFF00FF, 0xFF00FFFF) and whether the marker is
 * flagged (the return value; modes 2..5 depend on +4 and +0x1C).  A colour other than the default with the marker on
 * switches the colour combine to constant colour (the record keeps the combine words) and sets the constant colour;
 * otherwise, with a debug page shown, the saved colour combine, alpha combine and constant colour are restored and, with the
 * marker on, the 84-byte glide record is copied to its backup.  Returns the flag. */
int32_t mb_debug_800b1084(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t s = G_DBG_MARKER, color = 1;
    int32_t flag = 0;

    if (DBG_I32(s + 0x18) != 0) {
        flag = 1;
    } else {
        uint32_t mode = (uint32_t)(int32_t)DBG_F32(G_DBG_MARKER_COLOR_SEL);

        if (mode < 11u) {
            switch (mode) {
            case 0: break;
            case 1: color = 0xFFFF0000u; break;
            case 2: flag = DBG_U32(s + 4) == 0; break;
            case 3: flag = DBG_I32(s + 4); break;
            case 4:
                flag = 0;
                if (DBG_I32(s + 0x1C) != 0)
                    flag = DBG_U32(s + 4) == 0;
                break;
            case 5:
                flag = 0;
                if (DBG_I32(s + 0x1C) == 0)
                    flag = DBG_U32(s + 4) == 0;
                break;
            case 6: color = 0xFF00FF00u; break;
            case 7: color = 0xFF0000FFu; break;
            case 8: color = 0xFFFFFF00u; break;
            case 9: color = 0xFFFF00FFu; break;
            default: color = 0xFF00FFFFu; break;
            }
        }
    }
    if (color != 1u && DBG_U32(s + 4) != 0) {
        DBG_U32(DBG_U32(s + 0xE4) + 4) = 1;
        glide5(FN_GR_COLOR_COMBINE, 1, 8, 1, 1, 0);
        gdl_call_i4(FN_GR_CONSTANT_COLOR, color, 0, 0, 0);
    } else {
        if (DBG_I32(G_DBG_PAGE_NUMBER) > 0) {
            gaddr rec = DBG_U32(s + 0xE4);

            if (DBG_U32(rec + 4) != 0) {
                DBG_U32(DBG_U32(s + 0xE4) + 4) = 0;
                rec = DBG_U32(s + 0xE4);
                glide5(FN_GR_COLOR_COMBINE, DBG_U32(rec + 8), DBG_U32(rec + 12), DBG_U32(rec + 16), DBG_U32(rec + 20), DBG_U32(rec + 0x18));
                gdl_call_i4(FN_GR_CONSTANT_COLOR, DBG_U32(DBG_U32(s + 0xE4) + 0x34), 0, 0, 0);
            }
        }
        if (DBG_U32(DBG_U32(s + 0xE4) + 0x1C) != 0) {
            gaddr rec;

            DBG_U32(DBG_U32(s + 0xE4) + 0x1C) = 0;
            rec = DBG_U32(s + 0xE4);
            glide5(FN_GR_ALPHA_COMBINE, DBG_U32(rec + 0x20), DBG_U32(rec + 0x24), DBG_U32(rec + 0x28), DBG_U32(rec + 0x2C), DBG_U32(rec + 0x30));
            gdl_call_i4(FN_GR_CONSTANT_COLOR, DBG_U32(DBG_U32(s + 0xE4) + 0x34), 0, 0, 0);
        }
    }
    if (DBG_U32(s + 4) != 0) {
        gaddr src = DBG_U32(s + 0xE4), dst = DBG_U32(s + 0xE8);
        uint32_t i;

        for (i = 0; i < 80u; i += 4u)
            DBG_U32(dst + i) = DBG_U32(src + i);
        DBG_U32(dst + 80u) = DBG_U32(src + 80u);
        stub_mb_debug_800b0b9c();
    }
    return flag;
}

/* ---- the model viewer page state (block at 0x80157640) ---- */
#define G_DBG_MODEL_PAGE   0x80157640u /* page state block: +0x3C stop flag, +0x1CC model, +0x1F4 part, +0x294 record index,
                                        * +0x2A4 record pointer, +0x2BC/+0x2E4 record numbers, +0x31C/+0x36C/+0x35C texts and mode */
#define G_DBG_OBJECT_TABLES 0x8024A760u /* {gaddr records, int count} per model; records of 24 bytes (key s16 at +20) */

static const uint32_t part_kind_text[19] = {
    0x801347B4u, 0x801347A8u, 0x80134798u, 0x80134788u, 0x80134778u, 0x80134764u, 0x80134744u, 0x80134734u, 0x8013467Cu, 0x8013471Cu,
    0x80134704u, 0x801346C4u, 0x80134754u, 0x8013468Cu, 0x801346ECu, 0x801346DCu, 0x801346B4u, 0x8013469Cu, 0x80134670u,
};

/* 0x800AE8C0
 * Per-frame bookkeeping of the model viewer page.  With the stop flag (+0x3C) positive the flag and the debug page are
 * cleared and nothing else happens.  Otherwise the model number (+0x1CC, a float) is limited to the models loaded, its name
 * pointer (+0x1DC; a 'none' text for -1) and the number of parts (+0x200 = count - 1; 10000 for -1) are derived, the part number
 * (+0x1F4) is limited to the count and the object record of that part (the last record whose key is not above the part
 * number, from the 24-byte records of G_DBG_OBJECT_TABLES) is looked up: its pointer, the part's offset from its key and the
 * part's +0x8C word go into +0x2A4, +0x2E4 and +0x2BC.  The kind word of the part record (flag 8 of +0x10, kind +0x28) selects
 * the kind text at +0x36C (with the number in +0x35C), and the marker block's index fields (+0x38, +0x3C, +0x40) are copied into the
 * page and cleared. */
void mb_debug_800ae8c0(void)
{
    uint32_t s = G_DBG_MODEL_PAGE, m = G_DBG_MARKER;
    int32_t model, parts, part, found;
    float f0, f1;

    if (0.0f < DBG_F32(s + 0x3C)) {
        DBG_F32(s + 0x3C) = 0.0f;
        DBG_U32(G_DBG_PAGE_NUMBER) = 0;
        return;
    }
    f0 = DBG_F32(s + 0x1CC);
    f1 = (float)(DBG_I32(G_DBG_MODEL_COUNT) - 1);
    DBG_F32(s + 0x1D8) = f1;
    if (f1 < f0)
        DBG_F32(s + 0x1CC) = f1;
    model = (int32_t)DBG_F32(s + 0x1CC);
    DBG_U32(s + 0x1DC) = model == -1 ? 0x80134648u : G_DBG_MODEL_NAMES + (uint32_t)model * 48u;
    parts = model == -1 ? 10000 : DBG_I32(DBG_U32(G_DBG_MODEL_BASE + (uint32_t)model * 4u) + 96);
    DBG_F32(s + 0x200) = (float)(parts - 1);
    f0 = DBG_F32(s + 0x1F4);
    f1 = (float)parts;
    if (f1 < f0)
        DBG_F32(s + 0x1F4) = f1;
    part = (int32_t)DBG_F32(s + 0x1F4);
    found = -1;
    if (part == -1) {
        DBG_U32(s + 0x2A4) = 0x80134658u;
        DBG_F32(s + 0x2E4) = -1.0f;
        DBG_F32(s + 0x2BC) = -1.0f;
    } else if (model == -1 || DBG_I32(G_DBG_OBJECT_TABLES + (uint32_t)model * 8u + 4) == 0) {
        DBG_U32(s + 0x2A4) = 0x80134668u;
        DBG_F32(s + 0x2E4) = -1.0f;
        DBG_F32(s + 0x2BC) = -1.0f;
    } else {
        gaddr entry = G_DBG_OBJECT_TABLES + (uint32_t)model * 8u;
        int32_t count = DBG_I32(entry + 4), i = 0;
        gaddr rec = DBG_U32(entry);
        uint32_t base;

        found = 0;
        if (count > 0) {
            for (;;) {
                int16_t key = GVAR(int16_t, rec + 20);

                if (part == key) {
                    break;
                }
                if (part < key) {
                    found = i - 1;
                    goto located;
                }
                i++;
                if (!(i < count)) {
                    found = i - 1;
                    goto located;
                }
                rec += 24u;
            }
            found = i;
        } else {
            found = -1;
        }
    located:
        DBG_U32(s + 0x2A4) = DBG_U32(entry) + (uint32_t)found * 24u;
        DBG_F32(s + 0x2E4) = (float)(part - GVAR(int16_t, DBG_U32(entry) + (uint32_t)found * 24u + 20));
        base = DBG_U32(G_DBG_MODEL_BASE + (uint32_t)(int32_t)DBG_F32(s + 0x1CC) * 4u);
        DBG_F32(s + 0x2BC) = (float)DBG_I32(base + (uint32_t)part * 140u + 0x8C);
    }
    DBG_F32(s + 0x294) = (float)found;
    if (model == -1 || part == -1) {
        DBG_U32(s + 0x36C) = 0x8013466Cu;
        DBG_F32(s + 0x35C) = -1.0f;
    } else {
        gaddr rec = DBG_U32(G_DBG_MODEL_BASE + (uint32_t)model * 4u) + 104u + (uint32_t)part * 140u;

        if (!(DBG_U32(rec + 16) & 8u)) {
            DBG_U32(s + 0x36C) = 0x801347C4u;
            DBG_F32(s + 0x35C) = -1.0f;
        } else {
            uint32_t kind = DBG_U32(rec + 40);

            DBG_F32(s + 0x35C) = (float)(int32_t)kind;
            DBG_U32(s + 0x36C) = kind < 19u ? part_kind_text[kind] : 0x8013467Cu;
        }
    }
    if (DBG_U32(s + 0x31C) == 0)
        DBG_U32(s + 0x31C) = 0x8013466Cu;
    f0 = DBG_F32(s + 0x21C);
    f1 = (float)DBG_I32(m + 0x38);
    DBG_F32(s + 0x228) = f1;
    if (f1 < f0)
        DBG_F32(s + 0x21C) = f1;
    DBG_F32(s + 0x30C) = (float)DBG_I32(m + 0x3C);
    DBG_F32(s + 0x334) = (float)DBG_I32(m + 0x40);
    DBG_U32(s + 0x384) = 0;
    DBG_U32(s + 0x3AC) = 0;
    DBG_U32(s + 0x3D4) = 0;
    DBG_I32(m + 0x38) = -1;
}
