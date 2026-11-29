/* Module mb_debug (0x800AE304 .. 0x800B3110), part 7 (wave 2 round 3): the per-frame step of the renderer debug page
 * (0x800B26D8 .. 0x800B3680; the list entry ends at 0x800B3110, the rest is a fragment of module mb_draw: the switch
 * cases of this function).  The page follows the draw of the model: every call steps the page state (cell +72), moves the
 * recorded vertices from the three walk buffers into the display buffers when a node is complete, draws the marker lines
 * (0x800B14A0) and the texture map (0x800B1828), and finally sets the Glide colour / alpha combine units, the constant
 * colour and (for two modes) a register packet in the command FIFO according to the view of the page (the floats at
 * 0x80157744, 0x8015776C, 0x801577E4).  The Glide state that the walkers set is restored at the end of the draw
 * (the default case) from the record that the page keeps at +228.
 *
 * Parameters: *finished is set to 1 when the draw of the page is complete, *zero is cleared, `quick` selects a variant
 * of the colour of view 10. */
#include "gdl_fp.h"
#include "debug_a.h"

#define MB_PAGE       0x80157AC8u /* table of pointers (and some values) of the debug page */
#define PG(off) DBG_U32(MB_PAGE + (off))
#define FN_MARKER     0x800B14A0u /* mb_debug_800b14a0(mode): marker line */
#define FN_PAGEMAP    0x800B1828u /* mb_debug_800b1828(index): texture map */
#define FN_MAKE_ROOM  0x80105CF0u /* _grCommandTransportMakeRoom(bytes, file, line) */
#define STR_MB_FILE   0x801352CCu /* "MB" */
#define FN_GR_ALPHA_COMBINE 0x800FE798u
#define FN_GR_COLOR_COMBINE 0x800FF360u
#define FN_GR_CONSTANT_COLOR 0x800FF668u
#define G_CUR_GC      0x8025821Cu /* the Glide context */
#define GC_FIFO_PTR   884u
#define GC_FIFO_ROOM  892u

static void glide5(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t arg4)
{
    gdl_guest_regs r = { { 0 } };

    r.a[0] = a0; r.a[1] = a1; r.a[2] = a2; r.a[3] = a3;
    r.stack[0] = arg4;
    r.stack_words = 1;
    gdl_guest_call(fn, &r);
}

#define Q() DBG_U32(MB_PAGE + 228) /* the Glide state record of the page */

static void colour_combine(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e) { glide5(FN_GR_COLOR_COMBINE, a, b, c, d, e); }
static void alpha_combine(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e) { glide5(FN_GR_ALPHA_COMBINE, a, b, c, d, e); }
static void constant_colour(uint32_t c) { gdl_call_i4(FN_GR_CONSTANT_COLOR, c, 0, 0, 0); }

/* a two-word register packet (header, value) at the FIFO pointer of the Glide context */
static void fifo_packet(gaddr gc, uint32_t header, uint32_t value)
{
    gaddr p;

    if (DBG_I32(gc + GC_FIFO_ROOM) < 8) gdl_call_i4(FN_MAKE_ROOM, 8, STR_MB_FILE, 0, 0);
    p = DBG_U32(gc + GC_FIFO_PTR);
    DBG_U32(p) = header;
    DBG_U32(p + 4) = value;
    DBG_U32(gc + GC_FIFO_PTR) = p + 8;
    DBG_U32(gc + GC_FIFO_ROOM) = DBG_U32(gc + GC_FIFO_ROOM) - 8;
}

/* copy of `blocks` 16-byte blocks and one word (the original's unrolled loop: four words are read, then four written) */
static void copy_record(gaddr dst, gaddr src, unsigned blocks)
{
    unsigned i;

    for (i = 0; i < blocks; i++, src += 16, dst += 16) {
        uint32_t t0 = DBG_U32(src), t1 = DBG_U32(src + 4), t2 = DBG_U32(src + 8), t3 = DBG_U32(src + 12);

        DBG_U32(dst) = t0; DBG_U32(dst + 4) = t1; DBG_U32(dst + 8) = t2; DBG_U32(dst + 12) = t3;
    }
    DBG_U32(dst) = DBG_U32(src);
}

/* the colour of the view with the three palettes selected by the counter at +52 (modulo 3): 0 green, 1 cyan, else blue */
static uint32_t palette_colour(int32_t n)
{
    int32_t r = n % 3;
    uint32_t c = 0xFF0000FFu;

    if (r == 0) c = 0xFF00FF00u;
    if ((r ^ 1) == 0) c = 0xFF00FFFFu;
    return c;
}

/* the end of the draw states 2, 5 and 7: once the recording is complete (and nothing is pending) the map (0x800B1828) is
 * drawn.  `index` is the map's argument (0 or 1). */
static void maybe_map(uint32_t index, int32_t s7)
{
    uint32_t st;

    if (PG(20) != 0) {
        if (PG(44) != 0) return;
    } else if (s7 == 0) {
        return;
    }
    st = DBG_U32(MB_PAGE + 72);
    if (st != 0 && st != 8) return;
    if (PG(16) != 0) return;
    if (PG(4) == 0) return;
    gdl_call_i4(FN_PAGEMAP, index, 0, 0, 0);
}

/* 0x800B26D8 */
void mb_debug_800b26d8(int32_t *finished, int32_t *zero, int32_t unused, int32_t quick)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr fr = gdl_guest_frame(104);
    gaddr gc = DBG_U32(G_CUR_GC);
    int32_t s7 = 0, fp = 0, sel, view_mode, view;
    uint32_t colour = 0;

    (void)unused;
    stub_mb_debug_800b0ba4();
    PG(108) = PG(108) + 1;
    *zero = 0;

    /* the state of the page (+72) and the counters it moves */
    switch (PG(72)) {
    case 5:
        PG(48) = PG(48) + 1;
        PG(52) = 0xFFFFFFFFu;
        /* fall through: a state 5 also counts like the default */
    default:
    case 0: case 2: case 6: case 7: case 8: {
        uint32_t c44 = PG(44), c52 = PG(52);

        PG(72) = 0;
        PG(44) = c44 + 1;
        PG(52) = c52 + 1;
        break;
    }
    case 3:
        DBG_U32(0x80157DA4u) = 1;
        PG(72) = 4;
        PG(52) = 0xFFFFFFFEu;
        break;
    case 4:
        PG(72) = 5;
        PG(52) = 0xFFFFFFFFu;
        break;
    case 1: {
        uint32_t c48 = PG(48), c44 = PG(44);

        DBG_U32(0x80157DA4u) = 0;
        PG(72) = 8;
        PG(52) = 0;
        PG(48) = c48 + 1;
        PG(44) = c44 + 1;
        break;
    }
    }

    /* the current vertex record gets the status byte when it is the one of this draw */
    {
        gaddr rec = PG(172);

        if (DBG_I32(rec + 8) == (int32_t)(PG(108) - 1u)) GVAR(uint8_t, rec + 13) = (uint8_t)PG(52);
    }

    if (PG(20) != 0 || PG(16) != 0 || PG(12) != 0) {
        /* a pending command: forget the marks and keep the largest counter */
        int32_t c44, c56;

        stub_mb_debug_800b0ba4();
        PG(60) = 0xFFFFFFFFu;
        PG(64) = 0xFFFFFFFFu;
        PG(112) = 0xFFFFFFFFu;
        DBG_U32(0x8015795Cu) = 0x8013466Cu;
        c44 = (int32_t)PG(44);
        c56 = (int32_t)PG(56);
        PG(56) = (uint32_t)(c44 < c56 ? c56 : c44);
    } else if (PG(4) != 0) {
        uint32_t st = DBG_U32(MB_PAGE + 72);

        if (st == 0 || st == 8) {
            stub_mb_debug_800b0ba4();
            PG(56) = PG(44);
            if ((float)(int32_t)PG(44) == DBG_F32(0x8015785Cu)) {
                uint32_t a = PG(48), b = PG(52);

                PG(112) = PG(108) - 2u;
                PG(60) = a;
                PG(64) = b;
                /* the label of the page: "NEW" or "CONT" */
                DBG_U32(0x8015795Cu) = DBG_U32(0x80157DA4u) ? 0x801352C0u : 0x801352C4u;
            }
        }
    }

    /* s7: the frame is the last one of the recording */
    if (PG(20) != 0) {
        s7 = 1;
    } else if (PG(4) != 0) {
        int again = 1;

        if ((float)(int32_t)PG(44) == DBG_F32(0x8015785Cu)) {
            uint32_t st = DBG_U32(MB_PAGE + 72);

            if (st == 0 || st == 8) { s7 = 1; again = 0; }
        }
        if (again && DBG_I32(0x80157BC0u) == 13) {
            float f1 = DBG_F32(0x8015785Cu), f2 = (float)(int32_t)PG(44);

            if (f1 <= f2) {
                float f0 = f1 + (float)(int32_t)(PG(76) - 1u);

                if (!(f0 < f2)) s7 = 1;
            }
        }
    }

    /* the recording is complete: the three walk buffers go to the display buffers */
    if (s7) {
        uint32_t st = DBG_U32(MB_PAGE + 72);

        if ((st == 0 || st == 8) && PG(68) != 0) {
            stub_mb_debug_800b0b94();
            PG(68) = 0;
            copy_record(PG(136), PG(124), 2);
            copy_record(PG(140), PG(128), 2);
            copy_record(PG(144), PG(132), 2);
            copy_record(PG(160), PG(148), 4);
            copy_record(PG(164), PG(152), 4);
            copy_record(PG(168), PG(156), 4);
            copy_record(PG(208), PG(172), 2);
            copy_record(PG(212), PG(176), 2);
            copy_record(PG(216), PG(180), 2);
            copy_record(PG(224), PG(220), 2);
            DBG_U32(0x80157BC8u) = 0;
        }
    }

    if (PG(24) != 0) {
        *finished = 1;
        gdl_guest_frame_release();
        return;
    }

    /* the markers of the recorded points */
    if (DBG_F32(0x801577BCu) == gdl_bits_float(0x3F800000u) && PG(120) != 0) {
        if (PG(20) != 0) {
            gdl_call_i4(FN_MARKER, 1, 0, 0, 0);
        } else if (PG(4) != 0) {
            int32_t n = (int32_t)PG(112);
            int in_range = 0;

            if (n >= 0) {
                n = (int32_t)PG(108) - n;
                if (n >= 0 && n < 3) in_range = 1;
            }
            if (in_range) {
                gaddr ctx, tbl;
                int32_t k;

                gdl_call_i4(FN_MARKER, (uint32_t)(n + 1), 0, 0, 0);
                k = (int32_t)(PG(108) - PG(112));
                ctx = DBG_U32(0x80157E84u);
                tbl = PG(236) + DBG_U32(ctx + 132) * 12u;
                DBG_U32(fr + 24 + (uint32_t)k * 12u) = DBG_U32(tbl);
                k = (int32_t)(PG(108) - PG(112));
                DBG_U32(fr + 24 + (uint32_t)k * 12u + 4) = DBG_U32(PG(236) + DBG_U32(ctx + 132) * 12u + 4);
                k = (int32_t)(PG(108) - PG(112));
                DBG_U32(fr + 24 + (uint32_t)k * 12u + 8) = DBG_U32(PG(236) + DBG_U32(ctx + 132) * 12u + 8);
            } else { /* find the point among the three recorded ones */
                gaddr ctx = DBG_U32(0x80157E84u), p, q = fr + 24;
                int32_t i;

                p = PG(236) + DBG_U32(ctx + 132) * 12u;
                for (i = 0; i < 3; i++, q += 12) {
                    if (DBG_F32(q) != DBG_F32(p)) continue;
                    if (DBG_F32(q + 4) != DBG_F32(p + 4)) continue;
                    if (DBG_F32(q + 8) != DBG_F32(p + 8)) continue;
                    gdl_call_i4(FN_MARKER, 0, 0, 0, 0);
                    break;
                }
            }
        }
    }

    /* the view: what the display changes in the draw state */
    view = (int32_t)DBG_F32(0x801577E4u);
    if ((uint32_t)view < 11u) {
        switch (view) {
        case 1: fp = 1; colour = 0xFFFF0000u; break;
        case 2:
            if (!s7) { *finished = 1; gdl_guest_frame_release(); return; }
            break;
        case 3:
            if (s7) { *finished = 1; gdl_guest_frame_release(); return; }
            break;
        case 4:
            if (!s7 && PG(28) != 0) { *finished = 1; gdl_guest_frame_release(); return; }
            break;
        case 5:
            if (!s7 && PG(28) == 0) { *finished = 1; gdl_guest_frame_release(); return; }
            break;
        case 6: fp = 1; colour = 0xFF00FF00u; break;
        case 7: fp = 1; colour = 0xFF0000FFu; break;
        case 8: fp = 1; colour = 0xFFFFFF00u; break;
        case 9: fp = 1; colour = 0xFFFF00FFu; break;
        case 10: fp = 1; colour = 0xFF00FFFFu; break;
        default: break;
        }
    }

    /* the selected state: sel is the page's cell at 0x80157744, cleared by the conditions of the mode at 0x8015776C */
    sel = (int32_t)DBG_F32(0x80157744u);
    view_mode = (int32_t)DBG_F32(0x8015776Cu);
    if (view_mode == 1) { if (PG(0) == 0) sel = 0; }
    else if (view_mode == 2) { if (PG(4) == 0) sel = 0; }
    else if (view_mode == 3) { if (s7 == 0) sel = 0; }

    if ((uint32_t)sel < 16u) {
        switch (sel) {
        case 1: case 2: {
            /* the draw state of an inactive / recording node */
            if (PG(40) == 7) {
                gaddr gc2 = gc;

                DBG_I32(Q() + 4) = 1;
                colour_combine(3, 8, 1, 1, 0);
                constant_colour(0xFFFFFFFFu);
                fifo_packet(gc2, 0x9604u, 0x80000009u);
                DBG_I32(Q() + 56) = 1;
            } else {
                DBG_I32(Q() + 4) = 1;
                colour_combine(1, 8, 1, 1, 0);
                constant_colour(0xFFFFFFFFu);
            }
            if (sel == 2 && PG(40) == 7) maybe_map(1, s7);
            goto common_tail;
        }
        case 3:
            DBG_I32(Q() + 4) = 1;
            colour_combine(1, 8, 1, 1, 0);
            constant_colour(DBG_U32(Q() + 52));
            goto common_tail;
        case 4: case 5:
            if (DBG_U32(Q() + 60) == 0x80000009u) {
                DBG_I32(Q() + 28) = 1;
                alpha_combine(3, 8, 0, 2, 0);
                DBG_I32(Q() + 4) = 1;
                colour_combine(3, 8, 1, 2, 0);
                constant_colour(0xFF000000u);
                goto common_tail;
            }
            DBG_I32(Q() + 4) = 1;
            colour_combine(3, 8, 1, 1, 0);
            constant_colour(0xFFFFFFFFu);
            fifo_packet(gc, 0x9604u, (DBG_U32(Q() + 60) & 0xFFFu) | 0x8C241009u);
            DBG_I32(Q() + 56) = 1;
            if (sel != 5) goto common_tail;
            maybe_map(0, s7);
            goto common_tail;
        case 6: case 7:
            if (DBG_U32(Q() + 72) == 0x80000009u && DBG_I32(PG(220) + 16) != -2) {
                DBG_I32(Q() + 28) = 1;
                alpha_combine(3, 8, 0, 2, 0);
                DBG_I32(Q() + 4) = 1;
                colour_combine(3, 8, 1, 2, 0);
                constant_colour(0xFF000000u);
                goto common_tail;
            }
            DBG_I32(Q() + 4) = 1;
            colour_combine(3, 8, 1, 1, 0);
            constant_colour(0xFFFFFFFFu);
            fifo_packet(gc, 0x9604u, 0x80000009u);
            DBG_I32(Q() + 56) = 1;
            if (sel != 7) goto common_tail;
            maybe_map(1, s7);
            goto common_tail;
        case 10:
            colour = palette_colour((int32_t)PG(52));
            if (quick != 0) {
                colour = 0xFFFF0000u;
                if (PG(44) & 1u) colour = 0xFFFFFF00u;
            }
            DBG_I32(Q() + 4) = 1;
            colour_combine(1, 8, 1, 1, 0);
            constant_colour(colour);
            goto common_tail;
        case 11: {
            int32_t n = (int32_t)PG(52);

            colour = palette_colour(n);
            if (DBG_U32(MB_PAGE + 72) == 8) colour = 0xFFFF00FFu;
            else if (n == 0) colour = 0xFFFF0000u;
            else if ((n ^ 1) == 0) colour = 0xFFFFFF00u;
            DBG_I32(Q() + 4) = 1;
            colour_combine(1, 8, 1, 1, 0);
            constant_colour(colour);
            goto common_tail;
        }
        case 12: case 13: case 14: case 15:
            DBG_I32(Q() + 4) = 1;
            colour_combine(1, 8, 1, 1, 0);
            constant_colour(0xFFFFFFFFu);
            goto common_tail;
        default:
            break;
        }
    }

    /* the default: give the Glide state back as the walkers left it */
    if (DBG_I32(0x80157BBCu) > 0 && DBG_U32(Q() + 4) != 0) {
        DBG_U32(Q() + 4) = 0;
        colour_combine(DBG_U32(Q() + 8), DBG_U32(Q() + 12), DBG_U32(Q() + 16), DBG_U32(Q() + 20), DBG_U32(Q() + 24));
        constant_colour(DBG_U32(Q() + 52));
    }
    if (DBG_U32(Q() + 28) != 0) {
        DBG_U32(Q() + 28) = 0;
        alpha_combine(DBG_U32(Q() + 32), DBG_U32(Q() + 36), DBG_U32(Q() + 40), DBG_U32(Q() + 44), DBG_U32(Q() + 48));
        constant_colour(DBG_U32(Q() + 52));
    }

common_tail:
    if (s7 != 0 && fp != 0) {
        DBG_I32(Q() + 4) = 1;
        colour_combine(1, 8, 1, 1, 0);
        constant_colour(colour);
    }
    {
        float f = DBG_F32(0x80157794u);

        if (f == gdl_bits_float(0x3F800000u) || f == gdl_bits_float(0x40A00000u)) {
            DBG_I32(Q() + 28) = 1;
            alpha_combine(3, 0, 0, 2, 1);
        }
    }
    gdl_guest_frame_release();
}
