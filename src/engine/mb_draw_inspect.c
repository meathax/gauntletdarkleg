/* MB renderer, mesh stream inspector: MBMeshInspect (0x800B4484).  It walks the stream of one part of a model (the handle
 * is (model << 16) | part) item by item and answers one query about it, writing the answer as one to three floats at
 * `out` and returning a status.  The world particle code uses it to find named points of a model.
 *
 * Arguments: out (float[3]), mesh handle, query (0..21), `strip` (a3), `vert` (arg 5, stack +0x10) and `item` (arg 6, stack +0x14);
 * the last three select what is counted: a3 the strip number, arg5 a vertex number inside that strip, arg6 an index that
 * counts the strip's triangles or vertices.  Return values: 0 answered, 1 not found (the stream is exhausted or the selector
 * is beyond it), 2 the part holds no stream (flags & 0x28), 3 the handle is outside the model table, 4 the mesh type is not a
 * float stream, 5 the query needs vertex data this type does not have, 7 the vertex has no such data, 8 bad query / selector.
 *
 * Queries: 0 mesh type, 1 vertex number, 2 vertex number in strip, 3 triangle number in strip (0..2), 4 / 5 triangle number
 * (overall / in the strip), 6 strip number, 7 / 18 position, 8 / 19 normal, 9 shade byte of the vertex, 10 / 20 uv, 11 / 21 second uv,
 * 12 / 13 / 14 the three header bytes, 15 / 16 the texture items as (a, b, 1000 * c + d), 17 strip flags (winding), >= 22 nothing.
 * The queries 7, 8, 10 and 11 call themselves with 18 .. 21 and a vertex selector when the vertex carries an index instead
 * of data.  Mesh types 2, 3, 5, 7, 12, 13, 15 are float streams (flag and item layout as the walkers 0x800B60A4 ...); the
 * indexed types 9, 10, 11, 14 only answer query 0 (types 10, 11, 14 first point the aux cursors of the mesh context at
 * their two side streams). */
#include "gdl_fp.h"
#include "mb_draw.h"

#define G_MODEL_COUNT_I 0x8021D1E8u   /* u32: models loaded */
#define G_MODEL_TABLE_I 0x80247F30u   /* gaddr[]: model data block per model */

#define U8I(a) GVAR(uint8_t, (a))
#define U16I(a) GVAR(uint16_t, (a))
#define U32I(a) GVAR(uint32_t, (a))
#define F32I(a) GVAR(float, (a))

static void put_float(gaddr out, int index, float v) { F32I(out + 4u * (uint32_t)index) = v; }

int32_t MBMeshInspect(gaddr out, uint32_t mesh, int32_t query, int32_t strip, int32_t arg4, int32_t arg5)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t t3 = arg5, t4 = arg4;               /* selector registers (negative values are clamped to 0) */
    int32_t t5 = -1;                            /* vertex selector for the queries 18 .. 21 */
    int32_t t6 = 0, a1 = -1;                    /* texture item bytes */
    int32_t vert_no = -1, strip_vert = -1, strip_no = -1, tri_a = -1, tri_b = -1, tri_c = -1;  /* t7 t8 t9 s1 s3 s4 */
    int32_t winding = 0;                        /* fp: the strip runs in the other direction */
    uint32_t b1 = 0, b2 = 0;                    /* s2, s0: header bytes 1 and 2 of the item */
    int32_t has_aux_a = 0, has_aux_b = 0, two_uv = 0, no_shade = 0;   /* sp+96, sp+100, s6, s7 */
    int32_t b3 = 0, no_uv = 0, no_pos = 0;      /* sp+84, sp+92, sp+88 */
    int32_t found_pos = 0, found_shade = 0, found_uv = 0, found_uv2 = 0;
    float pos[3] = { 0, 0, 0 }, shade[3] = { 0, 0, 0 }, uv[2] = { 0, 0 }, uv2[2] = { 0, 0 };
    int32_t sel76 = -1, sel80 = -1;
    uint32_t strip_word = 0;
    int32_t saved_hdr = -1;
    float vshade = 0.0f;                        /* f1 */
    int32_t type, rc;
    uint32_t rec, cur;

    put_float(out, 0, 0.0f); put_float(out, 1, 0.0f); put_float(out, 2, 0.0f);
    {
        int32_t model = (int32_t)mesh >> 16;
        uint32_t part = mesh & 0xFFFFu;
        uint32_t base;
        if ((int32_t)U32I(G_MODEL_COUNT_I) < model) return 3;
        base = U32I(G_MODEL_TABLE_I + 4u * (uint32_t)model);
        if ((int32_t)U32I(base + 96) < (int32_t)part) return 3;
        rec = base + 116u + 140u * part;
        if ((U32I(rec + 4) & 0x28u) == 0) return 2;
        if (strip < 0) strip = 0;
        if (t4 < 0) t4 = 0;
        if (t3 < 0) t3 = 0;
        type = (int32_t)U32I(rec + 28);
        cur = rec + U32I(rec + 20);
        if (t4 != 0 && !(t3 < 3)) return 1;
    }

    /* what the mesh type carries */
    switch (type) {
    case 2: case 3: case 15: has_aux_b = 1; break;
    case 5: case 12: case 13: has_aux_a = 1; break;
    case 7: two_uv = 1; break;
    case 9: break;
    case 10: case 14: case 11: {
        gaddr ctx = U32I(G_MB_ASM_CTX);
        U32I(ctx + 16) = rec + U32I(rec + 12);
        U32I(ctx + 20) = rec + U32I(rec + 16);
        if (type == 11) has_aux_a = 1; else has_aux_b = 1;
        break;
    }
    default: return 4;
    }

    /* the query decides which selectors a scan has to honour */
    switch (query) {
    case 0: put_float(out, 0, (float)type); return 0;
    case 1: case 4: case 6:
        if (t3 == 0 && t4 == 0) t3 = (strip != 0) ? 0 : -1;
        break;
    case 2: case 5:
        if (t3 == 0) t3 = (t4 != 0) ? 0 : -2;
        break;
    case 8:
        if (!has_aux_b && !has_aux_a && !two_uv) return 5;
        break;
    case 9:
        if (!has_aux_a && !two_uv) return 5;
        break;
    case 11:
        if (!two_uv) return 5;
        break;
    case 15: case 16: case 17:
        if (t4 != 0) t3 = 2;
        break;
    case 18: case 19: case 20: case 21:
        t5 = t4; t4 = 0;
        break;
    default: break;
    }

    for (;;) {
        int32_t hdr, kind;
        /* only the float stream types go on */
        if (!(type == 2 || type == 3 || type == 5 || type == 7 || type == 12 || type == 13 || type == 15)) return 4;

        if (saved_hdr != -1) { hdr = saved_hdr; saved_hdr = -1; }
        else {
            hdr = (int32_t)U8I(cur); b1 = U8I(cur + 1); b2 = U8I(cur + 2); b3 = (int32_t)U8I(cur + 3);
            cur += 4;
            no_uv = hdr & 4; no_shade = hdr & 8; no_pos = hdr & 0x10;
        }
        switch (hdr & 0xE0) {
        case 0x00: kind = 1; break;
        case 0x20: kind = 2; break;
        case 0x40: kind = 4; break;
        case 0x60: kind = 3; break;
        case 0x80: kind = 5; break;
        case 0xC0: kind = 7; break;
        case 0xA0: kind = 6; break;
        default: kind = 8; break;
        }
        if (kind >= 2 && kind <= 5) {
            saved_hdr = hdr & ~0xE0;
            strip_word = U32I(cur + 4);
            cur += 8;
            if (two_uv) { cur += 12; a1 = -2; }
        } else if (kind == 7) {
            a1 = (int32_t)b2; t6 = (int32_t)b1;
            sel76 = (int32_t)U16I(cur + 2); sel80 = (int32_t)U16I(cur);
            cur += 4;
        } else if (kind == 6) {
            a1 = -1; sel80 = -1; t6 = 0;
            sel76 = (int32_t)(U32I(cur - 4) >> 8);
        } else if (kind == 1) {
            if (!no_pos) {
                if (t5 < 0 || t5 == b3) {
                    pos[0] = F32I(cur); pos[1] = F32I(cur + 4); pos[2] = F32I(cur + 8); found_pos = 1;
                }
                cur += 12;
            }
            if (!no_shade) {
                if (has_aux_a) vshade = (float)(int32_t)b2;
                if (has_aux_b) {
                    if (t5 < 0 || t5 == (int32_t)b2) {
                        shade[0] = F32I(cur); shade[1] = F32I(cur + 4); shade[2] = F32I(cur + 8); found_shade = 1;
                    }
                    cur += 12;
                }
                if (two_uv) {
                    if (t5 < 0 || t5 == (int32_t)b2) {
                        uv2[0] = (float)(int32_t)U16I(cur); uv2[1] = (float)(int32_t)U16I(cur + 2); found_uv2 = 1;
                    }
                    cur += 4;
                }
            }
            if (!no_uv) {
                if (two_uv) {
                    if (t5 < 0 || t5 == (int32_t)b1) {
                        uv[0] = (float)(int32_t)U16I(cur); uv[1] = (float)(int32_t)U16I(cur + 2); found_uv = 1;
                    }
                    cur += 4;
                } else {
                    if (t5 < 0 || t5 == (int32_t)b1) {
                        uv[0] = F32I(cur); uv[1] = F32I(cur + 4); found_uv = 1;
                    }
                    cur += 8;
                }
            }
        }

        if (kind != 1) {
            if (t3 == -2 && strip == strip_no) {
                if (query == 2) { put_float(out, 0, (float)(strip_vert + 1)); return 0; }
                if (query == 5) { put_float(out, 0, (float)(tri_b + 1)); return 0; }
                return 8;
            }
            if (kind >= 9) return 8;
        }

        switch (kind) {
        case 2: case 4: winding = 0; tri_c = 0; goto strip_start;
        case 3: case 5: winding = 1; tri_c = tri_c + winding;
        strip_start:
            strip_vert = -1; tri_b = 0; tri_a += 1; strip_no += 1;
            continue;
        case 6: case 7: continue;
        case 8:
            if (t3 != -1) return 1;
            if (query == 4) { put_float(out, 0, (float)(tri_a + 1)); return 0; }
            if (query < 5) {
                if (query == 1) { put_float(out, 0, (float)(vert_no + 1)); return 0; }
                return 8;
            }
            if (query == 6) { put_float(out, 0, (float)(strip_no + 1)); return 0; }
            return 8;
        default: break;
        }

        /* a vertex */
        {
            int32_t v1, t1, t2;
            strip_vert += 1; vert_no += 1;
            if (strip_vert >= 3 || (winding != 0 && strip_vert > 0)) { tri_a++; tri_b++; tri_c++; }
            t2 = 2;
            if (winding == 0 && !(1 < strip_vert)) t2 = strip_vert;
            if (strip != 0) { v1 = tri_b; t1 = strip_vert; } else { v1 = tri_a; t1 = vert_no; }
            if (t4 != 0) t1 = t2;
            if (t3 < 0) continue;
            if (strip != 0) {
                if (strip_no < strip) continue;
                if (strip < strip_no) return 1;
            }
            if (t4 != 0) {
                if (v1 < t4) continue;
                if (t4 < v1) return 1;
            }
            if (t3 != 0) {
                if (t1 < t3) continue;
                if (t3 < t1) {
                    if (!(t3 < 2)) return 1;
                    if (t4 == 0) return 8;
                    vert_no = vert_no - (t1 - t3);
                    return MBMeshInspect(out, mesh, query, 0, 0, vert_no);
                }
            }
            if (query >= 22) return 0;
            switch (query) {
            case 0: put_float(out, 0, (float)type); return 0;
            case 1: put_float(out, 0, (float)vert_no); return 0;
            case 2: put_float(out, 0, (float)strip_vert); return 0;
            case 3: put_float(out, 0, (float)t2); return 0;
            case 4: put_float(out, 0, (float)tri_a); return 0;
            case 5: put_float(out, 0, (float)tri_b); return 0;
            case 6: put_float(out, 0, (float)strip_no); return 0;
            case 7:
                if (no_pos) return MBMeshInspect(out, mesh, 18, 0, b3, vert_no);
                /* fall through */
            case 18:
                if (!found_pos) return 7;
                put_float(out, 0, pos[0]); put_float(out, 1, pos[1]); put_float(out, 2, pos[2]);
                return 0;
            case 8:
                if (no_shade) return MBMeshInspect(out, mesh, 19, 0, (int32_t)b2, vert_no);
                /* fall through */
            case 19:
                if (!found_shade) return 7;
                put_float(out, 0, shade[0]); put_float(out, 1, shade[1]); put_float(out, 2, shade[2]);
                return 0;
            case 9: put_float(out, 0, vshade); return 0;
            case 10:
                if (no_uv) return MBMeshInspect(out, mesh, 20, 0, (int32_t)b1, vert_no);
                /* fall through */
            case 20:
                if (!found_uv) return 7;
                put_float(out, 0, uv[0]); put_float(out, 1, uv[1]);
                return 0;
            case 11:
                if (no_shade) return MBMeshInspect(out, mesh, 21, 0, (int32_t)b2, vert_no);
                /* fall through */
            case 21:
                if (!found_uv2) return 7;
                put_float(out, 0, uv2[0]); put_float(out, 1, uv2[1]);
                return 0;
            case 12: put_float(out, 0, (float)b3); return 0;
            case 13: put_float(out, 0, (float)(int32_t)b2); return 0;
            case 14: put_float(out, 0, (float)(int32_t)b1); return 0;
            case 15: case 16: {
                if (!(-1 < t6)) t6 = 0;
                if (!(t6 < 256)) t6 = 255;
                if (a1 < 0) t6 = -t6;
                put_float(out, 0, (float)sel76);
                put_float(out, 1, (float)sel80);
                put_float(out, 2, (float)(a1 * 1000 + t6));
                return 0;
            }
            case 17: {
                int32_t w = 2;
                if (!(strip_word & 0x800000u)) w = 0;
                if (strip_word & 0x1000000u) w ^= 1;
                if (tri_c & 1) w ^= 1;
                put_float(out, 0, (float)w);
                return 0;
            }
            default: return 0;
            }
        }
    }
    (void)rc;
}
