/* Module mb_debug (0x800AE304 .. 0x800B3110), part 5 (wave 2 round 3): the node inspector page of the renderer debug
 * pages (0x800AEE34).  The debug page keeps the node that the viewer selected (G_MB_PAGE + 0x50) and, below it, the cells
 * that the mesh walkers fill while the model is drawn: the vertex records with their texture-coordinate and lighting
 * modes, the current / camera matrices and the texture / sound-effect record of the current triangle.  The inspector
 * prints one of nine views (the float at 0x801578AC, 1..9) as text lines of the debug overlay (0x800C3F74). */
#include <stdarg.h>
#include "gdl_fp.h"
#include "debug_a.h"

#define MB_PAGE       0x80157AC8u /* table of pointers (and some values) of the debug page */
#define MB_LEVEL      0x80157BBCu /* int: debug level; the text is printed below level 6 */
#define MB_VIEW       0x801578ACu /* float: the view (1..9) */
#define MB_NODE_COUNT_MIN 0x80157884u /* float: smallest node count seen */
#define MB_NODE_BUF   0x801575DCu /* char[]: the text built by the node selection line */
#define MB_TCOORD_NAMES 0x8015754Cu /* char *[12]: names of the texture-coordinate modes */
#define MB_SFX_TABLE  0x801572D8u /* 24-byte records of the sound-effect types (+4 = the name) */
#define FN_MB_SPRINTF 0x8011BA20u
#define FN_MB_TEXT_LINE 0x800C3F74u
#define FN_MB_SERVICES 0x800C3F58u

/* cells of the page table (offsets from MB_PAGE) */
#define PG(off) DBG_U32(MB_PAGE + (off))
#define PG_NODE      0x50 /* the current node */
#define PG_NODE_FIRST 0x54 /* the first node that uses the object */
#define PG_NODE_PREV 0x58 /* the previous node (shown by the information view) */
#define PG_NODE_NO   0x5C /* ordinal of the current node (0 = all selected) */
#define PG_NODE_N    0x60 /* number of nodes that use the object */
#define PG_CAM_MATRIX 0x64
#define PG_CUR_MATRIX 0x68
#define PG_VALID     0x74 /* the walker has filled the data below for the current triangle */
#define PG_LIGHT     0xA0 /* three light records */
#define PG_TCOORD    0xD0 /* three texture-coordinate records */
#define PG_TEXSFX    0xE0 /* the texture / sound-effect record */

/* one line of the debug overlay: column 1, `row`, format, then `n` argument words (the first in a3, the rest on the stack) */
static void line(int32_t row, uint32_t fmt, unsigned n, ...)
{
    gdl_guest_regs r = { { 0 } };
    va_list ap;
    unsigned i;

    va_start(ap, n);
    r.a[0] = 1;
    r.a[1] = (uint32_t)row;
    r.a[2] = fmt;
    for (i = 0; i < n; i++) {
        uint32_t v = va_arg(ap, uint32_t);
        if (i == 0) r.a[3] = v;
        else r.stack[i - 1] = v;
    }
    va_end(ap);
    r.stack_words = n > 1 ? n - 1 : 0;
    gdl_guest_call(FN_MB_TEXT_LINE, &r);
}

static void services(uint32_t mask) { gdl_call_i4(FN_MB_SERVICES, mask, 0, 0, 0); }

/* sprintf(MB_NODE_BUF, fmt, a2, a3, stack...) */
static void sprint(uint32_t fmt, uint32_t a2, uint32_t a3, uint32_t s16, uint32_t s20)
{
    gdl_guest_regs r = { { MB_NODE_BUF, fmt, a2, a3 } };

    r.stack[0] = s16;
    r.stack[1] = s20;
    r.stack_words = 2;
    gdl_guest_call(FN_MB_SPRINTF, &r);
}

/* the name of a texture definition word: 0 and -1 have placeholder texts, anything else is a string pointer */
static uint32_t texdef_name(uint32_t def)
{
    if (def == 0) return 0x80134E24u; /* "--no texdef--" */
    if (def == 0xFFFFFFFFu) return 0x80134E10u; /* "--bad texture?--" */
    return def;
}

/* 0x800AEE34
 * The node inspector.  `row` is the first text row; the page is printed only while the debug level is below 6, but the
 * node selection (and the smallest node count) is updated in every case.  The 3x4 matrix of the matrix views is printed
 * last, in four rows. */
void mb_debug_800aee34(int32_t row)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    int32_t at = row + 1, i;
    uint32_t matrix = 0, node;
    int show, view;

    services(0x1000);
    show = DBG_I32(MB_LEVEL) < 6;

    node = PG(PG_NODE);
    if (node == 0) {
        int32_t n = (int32_t)PG(PG_NODE_N);

        if (n == 0) {
            sprint(0x801347D4u /* "No Nodes have this object" */, 0, 0, 0, 0);
        } else {
            float f = (float)n;
            int32_t ord;

            if (f < DBG_F32(MB_NODE_COUNT_MIN)) DBG_F32(MB_NODE_COUNT_MIN) = f;
            ord = (int32_t)PG(PG_NODE_NO);
            PG(PG_NODE) = PG(PG_NODE_FIRST);
            if (ord == 0) {
                sprint(0x80134818u /* "%d nodes visible, ALL selected" */, (uint32_t)n, 0, 0, 0);
            } else {
                uint32_t suffix = ord == 1 ? 0x80134814u /* "st" */ : ord == 2 ? 0x80134810u /* "nd" */
                                : ord == 3 ? 0x80134808u /* "rd" */ : 0x8013480Cu /* "th" */;
                sprint(0x801347F0u /* "%d%s of %d nodes (%08x)" */, (uint32_t)ord, suffix, PG(PG_NODE_N), PG(PG_NODE));
            }
        }
        node = PG(PG_NODE);
        if (node == 0) goto no_node;
    }
    if (DBG_F32(MB_NODE_COUNT_MIN) == gdl_bits_float(0)) {
no_node:
        if (show) line(at, 0x80134838u /* "no node for this object is selected (or none visible)" */, 0);
        return;
    }

    node = PG(PG_NODE);
    {
        uint32_t type = GVAR(uint8_t, node);

        if (type - 2u >= 2u) { /* not an object node (type 2 or 3) */
            if (show) line(at, 0x801348C4u /* "THIS IS NOT AN OBJECT NODE (type=%d)" */, 1, (uint32_t)(int32_t)(int8_t)type);
            return;
        }
    }
    if (show) {
        uint32_t idx;

        line(at++, 0x80134870u /* "object IDnum: %d (should match above)" */, 1, DBG_U32(DBG_U32(node + 20) + 36));
        idx = DBG_U32(PG(PG_NODE) + 16);
        line(at++, 0x80134898u /* "node->index : model[%d] object[%d] (%08x)" */, 3, idx >> 16, idx & 0xFFFFu, DBG_U32(PG(PG_NODE) + 16));
    }

    view = (int32_t)DBG_F32(MB_VIEW);
    switch (view) {
    case 8: /* current matrix */
        if (!show) break;
        line(row, 0x80134068u /* "Current Matrix" */, 0);
        matrix = PG(PG_CUR_MATRIX);
        break;
    case 7: /* camera matrix */
        if (!show) break;
        line(row, 0x801348ECu /* "Cammera Matrix" */, 0);
        matrix = PG(PG_CAM_MATRIX);
        break;
    case 6: /* the node's own matrix */
        if (!show) break;
        line(row, 0x801348FCu /* "MBNODE Matrix" */, 0);
        matrix = PG(PG_NODE) + 60;
        break;
    case 2: /* texture coordinates of the three vertices of the triangle: view 2 shows tmu0, view 3 tmu1 */
    case 3: {
        uint32_t tmu;
        int32_t v;

        if (!show) break;
        if (PG(PG_VALID) == 0) {
            line(at++, 0x8013490Cu /* "no valid tcoord data" */, 0);
            break;
        }
        tmu = DBG_F32(MB_VIEW) != gdl_bits_float(0x40000000u); /* 1 for view 3 */
        for (v = 0; v < 3; v++) {
            uint32_t rec, mode;

            services((v & 1) ? 7168 : 5120);
            rec = PG(PG_TCOORD + 4 * v);
            mode = DBG_U32(rec + 4 * tmu);
            if (mode == 0 || mode == 12) {
                line(at, 0x80134924u /* "???:[??] no tcoord data for this vert" */, 0);
                at += 2;
            } else if (mode < 12) {
                line(at++, 0x8013494Cu /* "%3d:[%2x] %-17s: S= %7.2f   T= %7.2f" */, 5, DBG_U32(rec + 8), DBG_U32(rec + 16),
                     DBG_U32(MB_TCOORD_NAMES + 4 * mode), DBG_U32(rec + 20 + 8 * tmu), DBG_U32(rec + 24 + 8 * tmu));
                if (GVAR(int8_t, rec + 12) != 0) /* the second texture unit repeats the first: say so (two rows either way) */
                    line(at, 0x80134974u /* "           tmu1 S&T duplicated from tmu0" */, 0);
                at++;
            }
        }
        break;
    }
    case 4: /* lighting of the three vertices */
        if (!show) break;
        if (PG(PG_VALID) == 0) {
            line(at++, 0x801349A0u /* "no valid light data" */, 0);
            break;
        }
        for (i = 0; i < 3; i++) {
            uint32_t L, type;

            services((i & 1) ? 7168 : 5120);
            L = PG(PG_LIGHT + 4 * i);
            type = DBG_U32(L);
            if (type >= 10) continue;
            switch (type) {
            case 0:
            case 9:
                line(at, 0x801349B4u /* "???:[??] no light data for this vert" */, 0);
                at += 3;
                break;
            case 1: /* new normal */
                line(at++, 0x801349DCu /* "%3d:[%2x] NEW NORM: %5.2f %5.2f %5.2f  amb: %7.2f" */, 6, DBG_U32(L + 4), DBG_U32(L + 52),
                     DBG_U32(L + 8), DBG_U32(L + 12), DBG_U32(L + 16), DBG_U32(L + 44));
                line(at++, 0x80134A10u /* "           LIGHT: %5.2f %5.2f %5.2f  inten: %7.2f" */, 4, DBG_U32(L + 20), DBG_U32(L + 24),
                     DBG_U32(L + 28), DBG_U32(L + 32));
                line(at++, 0x80134A44u /* "          DOT: %5.2f  LIGHT: %7.2f  SHADE: %7.2f" */, 3, DBG_U32(L + 36), DBG_U32(L + 40),
                     DBG_U32(L + 48));
                break;
            case 2: /* old normal: the normal itself is unknown */
                line(at++, 0x80134A78u /* "%3d:[%2x] OLD NORM: ????? ????? ?????  amb: %7.2f" */, 3, DBG_U32(L + 4), DBG_U32(L + 52),
                     DBG_U32(L + 44));
                line(at++, 0x80134A10u /* "           LIGHT: %5.2f %5.2f %5.2f  inten: %7.2f" */, 4, DBG_U32(L + 20), DBG_U32(L + 24),
                     DBG_U32(L + 28), DBG_U32(L + 32));
                line(at++, 0x80134AACu /* "          DOT: ?????  LIGHT: ???????  SHADE: %7.2f" */, 1, DBG_U32(L + 48));
                break;
            case 3: /* shade alpha */
                line(at++, 0x80134AE0u /* "%3d:[--] SHADEALPHA: %3d    amb=%7.2f" */, 3, DBG_U32(L + 4), DBG_U32(L + 52), DBG_U32(L + 44));
                line(at++, 0x80134B08u /* "           SHADE: %7.2f" */, 1, DBG_U32(L + 48));
                at++;
                break;
            case 4: /* fake shade alpha */
                line(at, 0x80134B20u /* "%3d:[--] FAKESHADEALPHA: 255" */, 1, DBG_U32(L + 4));
                at += 3;
                break;
            case 5:
            case 6: /* chrome */
                line(at++, 0x80134B40u /* "%3d:[%2x] CHROME N: %5.2f %5.2f %5.2f" */, 5, DBG_U32(L + 4), DBG_U32(L + 52), DBG_U32(L + 8),
                     DBG_U32(L + 12), DBG_U32(L + 16));
                line(at++, 0x80134B68u /* "           Sdot: %7.2f  Tdot: %7.2f  MAG: %7.2f" */, 3, DBG_U32(L + 20), DBG_U32(L + 24),
                     DBG_U32(L + 28));
                if (DBG_U32(L + 56) != 0)
                    line(at++, 0x80134B98u /* "          S: %7.2f  T:%7.2f  UNUSED - S&T DUP'd" */, 2, DBG_U32(L + 60), DBG_U32(L + 64));
                else
                    line(at++, 0x80134BC8u /* "          S: %7.2f  T:%7.2f" */, 2, DBG_U32(L + 60), DBG_U32(L + 64));
                break;
            case 7: /* chrome, old normal reused */
                line(at++, 0x80134BE4u /* "%3d:[%2x] CHROME - reuse old normal" */, 2, DBG_U32(L + 4), DBG_U32(L + 52));
                line(at++, 0x80134C08u /* "           Sdot: ???????  Tdot: ???????  MAG: ???????" */, 0);
                L = PG(PG_LIGHT + 4 * i);
                if (DBG_U32(L + 56) != 0)
                    line(at++, 0x80134B98u /* "          S: %7.2f  T:%7.2f  UNUSED - S&T DUP'd" */, 2, DBG_U32(L + 60), DBG_U32(L + 64));
                else
                    line(at++, 0x80134BC8u /* "          S: %7.2f  T:%7.2f" */, 2, DBG_U32(L + 60), DBG_U32(L + 64));
                break;
            case 8: /* second texture unit duplicated from the first */
                line(at, 0x80134C40u /* "%3d:[%2x] ST1 Duplicated from ST0" */, 2, DBG_U32(L + 4), DBG_U32(L + 52));
                at += 3;
                break;
            }
        }
        break;
    case 5: { /* node information */
        uint32_t n;

        if (!show) break;
        line(row, 0x80134C64u /* "MBNODE Information" */, 0);
        line(at++, 0x80134C78u /* "PREVIOUS NODE:0x%02x" */, 1, PG(PG_NODE_PREV));
        n = PG(PG_NODE);
        line(at++, 0x80134C90u /* "mbflags     : 0x%02x" */, 1, GVAR(uint8_t, n + 1));
        line(at++, 0x80134CA8u /* "flags       : 0x%08x" */, 1, DBG_U32(PG(PG_NODE) + 4));
        line(at++, 0x80134CC0u /* "alpha       : 0x%02x" */, 1, (uint32_t)(int32_t)GVAR(int16_t, PG(PG_NODE) + 2));
        n = PG(PG_NODE);
        line(at++, 0x80134CD8u /* "scale       : %7.2f %7.2f %7.2f" */, 3, DBG_U32(n + 48), DBG_U32(n + 52), DBG_U32(n + 56));
        line(at++, 0x80134CF8u /* "color       : 0x%08x" */, 1, DBG_U32(PG(PG_NODE) + 8));
        {
            uint32_t h = (uint32_t)(int32_t)GVAR(int16_t, PG(PG_NODE) + 12);
            line(at++, 0x80134D10u /* "zmod        : %d (0x%08x)" */, 2, h, h);
            h = (uint32_t)(int32_t)GVAR(int16_t, PG(PG_NODE) + 14);
            line(at++, 0x80134D2Cu /* "ambient_add : %d (0x%04x)" */, 2, h, h);
        }
        line(at++, 0x80134D48u /* "zsort_add   : %f" */, 1, DBG_U32(PG(PG_NODE) + 36));
        {
            uint32_t h = (uint32_t)(int32_t)GVAR(int16_t, PG(PG_NODE) + 44);
            line(at++, 0x80134D5Cu /* "texchangeidx: %d (0x%04x)" */, 2, h, h);
        }
        n = PG(PG_NODE);
        line(at++, 0x80134D78u /* "texaltidx   : %d (0x%04x)" */, 2, DBG_U32(n + 40), DBG_U32(n + 40));
        break;
    }
    case 1: { /* texture and sound effect of the current triangle */
        uint32_t rec, flags;

        if (!show) break;
        line(row, 0x80134D94u /* "Current obj's/tri's texture/sfx" */, 0);
        if (PG(PG_VALID) == 0) {
            line(at++, 0x80134DB4u /* "extra data not yet valid" */, 0);
            break;
        }
        rec = PG(PG_TEXSFX);
        flags = DBG_U32(rec);
        if (flags == 0) {
            line(at++, 0x80134DD0u /* "--could not find texture--" */, 0);
            break;
        }
        if (flags & 1) {
            uint32_t r2;

            if (!(flags & 4)) { /* resolve the texture definition once */
                uint32_t def = MBModelPartById((int32_t)DBG_U32(rec + 12), (int32_t)DBG_U32(rec + 4));

                DBG_U32(PG(PG_TEXSFX) + 8) = def;
                DBG_U32(PG(PG_TEXSFX)) |= 4;
            }
            r2 = PG(PG_TEXSFX);
            line(at++, 0x80134DECu /* "texture0: model %-2d tex %-3d(%s)" */, 3, DBG_U32(r2 + 12), DBG_U32(r2 + 4), texdef_name(DBG_U32(r2 + 8)));
        } else {
            line(at++, 0x80134E34u /* "texture0: --not specified--" */, 0);
        }
        rec = PG(PG_TEXSFX);
        if (DBG_U32(rec) & 2) {
            int32_t type = (int32_t)DBG_U32(rec + 16);
            uint32_t name;

            if (type == -1) name = 0x80134EACu; /* "RM_SFX_NONE" */
            else if (type == -4) name = 0x80134E9Cu; /* "RM_SFX_TEX1A0" */
            else if (type == -3) name = 0x80134E8Cu; /* "RM_SFX_TEX0A1" */
            else if (type == -2) name = 0x80134E7Cu; /* "RM_SFX_LIGHTMAP" */
            else if ((uint32_t)(type + 1) < 12u) name = DBG_U32(MB_SFX_TABLE + (uint32_t)type * 24u + 4u);
            else name = 0x80134E64u; /* "--UNKNOWN SFX TYPE--" */
            line(at++, 0x80134E50u /* "sfx type: %d (%s)" */, 2, (uint32_t)type, name);
            rec = PG(PG_TEXSFX);
            type = (int32_t)DBG_U32(rec + 16);
            if (type < 0) {
                if (type == -2) { /* light map: base address, mode and LOD */
                    line(at++, 0x80134EF4u /* "lightmap: base address= %08x" */, 1, DBG_U32(rec + 20));
                    rec = PG(PG_TEXSFX);
                    line(at++, 0x80134F14u /* "lightmap: tMode= %08x  tLOD=%08x" */, 2, DBG_U32(rec + 24), DBG_U32(rec + 28));
                }
            } else {
                uint32_t r2;

                if (!(DBG_U32(rec) & 8)) {
                    uint32_t def = MBModelPartById((int32_t)DBG_U32(rec + 32), (int32_t)DBG_U32(rec + 24));

                    DBG_U32(PG(PG_TEXSFX) + 28) = def;
                    DBG_U32(PG(PG_TEXSFX)) |= 8;
                }
                r2 = PG(PG_TEXSFX);
                line(at++, 0x80134EB8u /* "sfx tex : model %2d  tex %3d (%s)" */, 3, DBG_U32(r2 + 32), DBG_U32(r2 + 24), texdef_name(DBG_U32(r2 + 28)));
                r2 = PG(PG_TEXSFX);
                line(at++, 0x80134EDCu /* "sfx val : %3d (0x%02x)" */, 2, DBG_U32(r2 + 20), DBG_U32(r2 + 20));
            }
        } else {
            line(at++, 0x80134F38u /* "special effect: --not specified--" */, 0);
        }
        break;
    }
    default:
        break;
    }

    if (matrix) { /* the 3x4 matrix, three values per row */
        uint32_t fmt = 0x80134F5Cu; /* "    %8.3f  %8.3f  %8.3f\n" */

        line(at++, fmt, 3, DBG_U32(matrix + 0), DBG_U32(matrix + 4), DBG_U32(matrix + 8));
        line(at++, fmt, 3, DBG_U32(matrix + 12), DBG_U32(matrix + 16), DBG_U32(matrix + 20));
        line(at++, fmt, 3, DBG_U32(matrix + 24), DBG_U32(matrix + 28), DBG_U32(matrix + 32));
        line(at, fmt, 3, DBG_U32(matrix + 36), DBG_U32(matrix + 40), DBG_U32(matrix + 44));
    }
}
