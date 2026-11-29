/* Particle systems, part 4 (0x800BD65C .. 0x800BE368): world particle systems, the ones a level file places
 * (WORLDPSYS records of 0x138 bytes at 0x80157FCC): emitter direction from three named points of the model, and the
 * parameter record applied to a new system.  See mb_psys.h. */
#include <string.h>
#include "gdl_fp.h"
#include "mb_psys.h"
#include "mb_draw.h"
#include "math/gdl_math.h"

#define PSYS_OF(node) GVAR(uint32_t, (node) + 0x14)
#define S_WORLD_PARMS_BAD 0x80135AA0u   /* "setWorldParms: WORLDPSYS type is bad" */
#define S_NO_DIRECTION 0x80135A6Cu      /* "MBNewWorldPsys: could not find direction for PSY %s" (also used by the helper) */
#define S_PSYS_NAME_DEFAULT 0x80135AC8u /* "PSYS" */
#define S_NO_DIRECTION_NAME 0x80135AD0u

/* 0x800BD65C: the emitter direction of a world system from the model it is attached to: the normal of the triangle of
 * three marked points (kinds 7: points 0, 1 and 2; kind 0x11 tells whether the triangle is wound the other way: 1 or 3).
 * Writes the unit vector to `out` and returns 0, or reports the failure and writes (0, 1, 0), returning 1. */
int32_t MBNewWorldPsys_helper_d65c(gaddr out, int32_t node_id)
{
    /* SW s0..s3 at 0x800BD660..0x800BD678, LW at the one exit 0x800BD818..0x800BD828 (both return paths join there) */
    gdl_guest_saved_mark(0x000F0000u);
    gaddr frame = gdl_guest_frame(120);
    gaddr buf_a = frame + 56, buf_b = frame + 24, buf_c = frame + 40;
    int32_t failed;
    int flipped;
    failed = MBMeshInspect(buf_a, (uint32_t)node_id, 0x11, 0, 0, 2);
    {
        float kind = GVAR(float, buf_a);
        flipped = kind == 1.0f || kind == 3.0f;
    }
    {
        gaddr bufs[3] = { buf_b, buf_c, buf_a };
        for (int i = 0; i < 3; i++) {
            failed |= MBMeshInspect(bufs[i], (uint32_t)node_id, 7, 0, 0, i);
        }
    }
    if (failed == 0) {
        float p0x = GVAR(float, buf_b), p0y = GVAR(float, buf_b + 4), p0z = GVAR(float, buf_b + 8);
        float p1x = GVAR(float, buf_c), p1y = GVAR(float, buf_c + 4), p1z = GVAR(float, buf_c + 8);
        float p2x = GVAR(float, buf_a), p2y = GVAR(float, buf_a + 4), p2z = GVAR(float, buf_a + 8);
        float ax = p1x - p0x;
        float ay = p1y - p0y;
        float az = p1z - p0z;
        float bz = p2z - p0z;
        float bx = p2x - p0x;
        float by = p2y - p0y;
        float t_bz_ay = bz * ay;
        float t_bx_az = bx * az;
        float t_by_ax = by * ax;
        float ny = bz * ax - t_bx_az;                /* msub: product - subtrahend */
        float sq = ny * ny;
        float nx = by * az - t_bz_ay;
        float nz = bx * ay - t_by_ax;
        sq = sq + nx * nx;
        float len2 = sq + nz * nz;
        if (!(len2 < gdl_bits_float(0x3A83126Fu))) {
            float inv = InvSqrtLookup(len2);
            if (flipped) inv = -inv;
            GVAR(float, out) = nx * inv;
            GVAR(float, out + 4) = ny * inv;
            GVAR(float, out + 8) = nz * inv;
            gdl_guest_frame_release();
            return 0;
        }
    }
    gdl_call_i4(FN_DEBUG_PRINTF, S_NO_DIRECTION, (uint32_t)node_id, 0, 0);
    GVAR(uint32_t, out) = 0;
    GVAR(uint32_t, out + 8) = 0;
    GVAR(float, out + 4) = 1.0f;
    gdl_guest_frame_release();
    return 1;
}

/* the 8-bit parameter helper: byte `b` (0..255) as a fraction of 255 */
static inline float unit_byte(gaddr p) { return (float)GVAR(uint8_t, p) * gdl_bits_float(0x3B808081u); }

/* 0x800BD840 setWorldParms: applies a WORLDPSYS record to a new system (node `node`, record `psys`).  The record: +00 type
 * (at least 0x100), +04 id of the record it extends, +08 values and +0C masks for the bit flags, +10 the fields to
 * apply: 1 extends the parent record first, 2 capacity (+14), 4 / 8 table sizes (+18, +1C), 0x10 attack and sustain
 * (+20, +24), 0x20 phases (+28, +2C), 0x40 cone (+38), 0x80 axis (+60), 0x100 random offset (+6C), 0x200 four rates
 * (+78), 0x400 variation (+88), 0x800 gravity (+8C), 0x1000 +0x94 (+90), 0x2000 speed (+94), 0x4000 texture name (+40),
 * 0x8000 word +0x5C (+3C), 0x10000 colours 0..2 and 0x20000 colour 3 (bytes +98..+A7), 0x40000 size (+A8..+B4). */
void setWorldParms(gaddr node, gaddr psys, gaddr rec)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t fl;
    if (GVAR(uint32_t, rec) < 0x100u) {
        gdl_call_i4(FN_DEBUG_PRINTF, S_WORLD_PARMS_BAD, 0, 0, 0);
        return;
    }
    if ((GVAR(uint32_t, rec + 0x10) & 1) && GVAR(int32_t, 0x80157FD0u) != -1) {
        gaddr p = 0x80157FCCu;
        do {
            if (GVAR(uint32_t, p + 4) == GVAR(uint32_t, rec + 4)) {
                setWorldParms(node, psys, p);
                break;
            }
            p += 0x138;
        } while (GVAR(int32_t, p + 4) != -1);
    }
    fl = GVAR(uint32_t, rec + 0x10);
    if (fl & 2) GVAR(uint16_t, psys + 0x2E) = GVAR(uint16_t, rec + 0x14);
    if (GVAR(uint32_t, rec + 0x10) & 8) GVAR(uint16_t, psys + 0x32) = GVAR(uint16_t, rec + 0x1C);
    if (GVAR(uint32_t, rec + 0x10) & 4) GVAR(uint16_t, psys + 0x30) = GVAR(uint16_t, rec + 0x18);
    if (GVAR(uint32_t, rec + 0x10) & 0x10) {
        float a = GVAR(float, rec + 0x20), b;
        float t = a * 30.0f;
        if (t < 1.0f) GVAR(uint16_t, psys + 0x3A) = 1;
        else if (65535.0f < t) GVAR(uint16_t, psys + 0x3A) = 0xFFFF;
        else GVAR(uint16_t, psys + 0x3A) = (uint16_t)(int32_t)t;
        b = GVAR(float, rec + 0x24);
        t = b * 30.0f;
        if (t < 0.0f) GVAR(uint16_t, psys + 0x3C) = 0;
        else if (65535.0f < t) GVAR(uint16_t, psys + 0x3C) = 0xFFFF;
        else GVAR(uint16_t, psys + 0x3C) = (uint16_t)(int32_t)t;
        if (psys_f32_lt(a, 0.0f)) {
            GVAR(uint16_t, psys + 0x3A) = 0xFFFF;
            GVAR(uint16_t, psys + 0x2C) |= 2;
        } else if (psys_f32_lt(b, 0.0f)) {
            GVAR(uint16_t, psys + 0x3C) = 0xFFFF;
            GVAR(uint16_t, psys + 0x2C) |= 2;
        }
    }
    if (GVAR(uint32_t, rec + 0x10) & 0x20) {
        float t = GVAR(float, rec + 0x28) * 30.0f;
        if (t < 1.0f) GVAR(uint8_t, psys + 0x60) = 1;
        else if (255.0f < t) GVAR(uint8_t, psys + 0x60) = 0xFF;
        else GVAR(uint8_t, psys + 0x60) = (uint8_t)(int32_t)t;
        t = GVAR(float, rec + 0x2C) * 30.0f;
        if (t < 0.0f) GVAR(uint8_t, psys + 0x61) = 0;
        else if (255.0f < t) GVAR(uint8_t, psys + 0x61) = 0xFF;
        else GVAR(uint8_t, psys + 0x61) = (uint8_t)(int32_t)t;
    }
    if (GVAR(uint32_t, rec + 0x10) & 0x40) mb_psys_800bc688(psys, GVAR(float, rec + 0x38));
    if (GVAR(uint32_t, rec + 0x10) & 0x80) {
        GVAR(uint32_t, psys + 0x44) = GVAR(uint32_t, rec + 0x60);
        GVAR(uint32_t, psys + 0x48) = GVAR(uint32_t, rec + 0x64);
        GVAR(uint32_t, psys + 0x4C) = GVAR(uint32_t, rec + 0x68);
    }
    if (GVAR(uint32_t, rec + 0x10) & 0x100) {
        GVAR(uint32_t, psys + 0x50) = GVAR(uint32_t, rec + 0x6C);
        GVAR(uint32_t, psys + 0x54) = GVAR(uint32_t, rec + 0x70);
        GVAR(uint32_t, psys + 0x58) = GVAR(uint32_t, rec + 0x74);
    }
    if (GVAR(uint32_t, rec + 0x10) & 0x200) {
        float k = gdl_bits_float(PSYS_PER_30TH_BITS);
        GVAR(float, psys + 0xC8) = GVAR(float, rec + 0x78) * k;
        GVAR(float, psys + 0xCC) = GVAR(float, rec + 0x7C) * k;
        GVAR(float, psys + 0xD0) = GVAR(float, rec + 0x80) * k;
        GVAR(float, psys + 0xD4) = GVAR(float, rec + 0x84) * k;
    }
    if (GVAR(uint32_t, rec + 0x10) & 0x400) GVAR(float, psys + 0xC4) = GVAR(float, rec + 0x88) * gdl_bits_float(0x3C23D70Au);
    if (GVAR(uint32_t, rec + 0x10) & 0x800) GVAR(float, psys + 0x90) = GVAR(float, rec + 0x8C) * gdl_bits_float(0xBD11A2B4u);
    if (GVAR(uint32_t, rec + 0x10) & 0x1000) GVAR(float, psys + 0x94) = -GVAR(float, rec + 0x90);
    if (GVAR(uint32_t, rec + 0x10) & 0x2000) GVAR(float, psys + 0x80) = GVAR(float, rec + 0x94) * gdl_bits_float(PSYS_PER_30TH_BITS);
    if (GVAR(uint32_t, rec + 0x10) & 0x10000) {
        MBPsysSetPParm(node, 2, unit_byte(rec + 0x9A), unit_byte(rec + 0x9E), unit_byte(rec + 0xA2), unit_byte(rec + 0xA6));
        MBPsysSetPParm(node, 1, unit_byte(rec + 0x99), unit_byte(rec + 0x9D), unit_byte(rec + 0xA1), unit_byte(rec + 0xA5));
        MBPsysSetPParm(node, 0, unit_byte(rec + 0x98), unit_byte(rec + 0x9C), unit_byte(rec + 0xA0), unit_byte(rec + 0xA4));
    }
    if (GVAR(uint32_t, rec + 0x10) & 0x20000)
        MBPsysSetPParm(node, 3, unit_byte(rec + 0x9B), unit_byte(rec + 0x9F), unit_byte(rec + 0xA3), unit_byte(rec + 0xA7));
    if (GVAR(uint32_t, rec + 0x10) & 0x40000)
        MBPsysSetPParm(node, 4, GVAR(float, rec + 0xA8), GVAR(float, rec + 0xAC), GVAR(float, rec + 0xB0), GVAR(float, rec + 0xB4));
    if (GVAR(uint32_t, rec + 0x10) & 0x4000) mb_psys_800bc8a8(node, rec + 0x40);
    if (GVAR(uint32_t, rec + 0x10) & 0x8000) GVAR(uint32_t, psys + 0x5C) = GVAR(uint32_t, rec + 0x3C);
    if ((GVAR(uint32_t, rec + 8) & 8) && (GVAR(uint32_t, psys + 0x90) & 0x7FFFFFFFu) == 0)
        GVAR(uint32_t, psys + 0x90) = 0xBD11A2B4u;
    if ((GVAR(uint32_t, rec + 8) & 0x10) && (GVAR(uint32_t, psys + 0x94) & 0x7FFFFFFFu) == 0)
        GVAR(uint32_t, psys + 0x94) = 0xBF800000u;

    uint32_t flags = GVAR(uint16_t, psys + 0x2C);
    uint32_t masks = GVAR(uint32_t, rec + 0xC), vals = GVAR(uint32_t, rec + 8);
    if (masks & 1) {
        flags &= 0xFF3Fu;
        if (vals & 1) flags |= 0xC0;
    }
    if (masks & 2) flags = ((vals >> 1) & 1) | (flags & ~1u);
    if (masks & 4) {
        flags &= ~2u;
        if (vals & 4) flags |= 2;
    }
    if (masks & 0x40) {
        flags &= ~0x20u;
        if (vals & 0x40) flags |= 0x20;
    }
    if (masks & 0x20) {
        flags &= ~0x10u;
        if (vals & 0x20) flags |= 0x10;
    }
    GVAR(uint16_t, psys + 0x2C) = (uint16_t)flags;

    uint32_t nf = GVAR(uint32_t, node + 4);
    masks = GVAR(uint32_t, rec + 0xC);
    vals = GVAR(uint32_t, rec + 8);
    if (masks & 0x80) {
        nf &= 0xFF7FFFFFu;
        if (vals & 0x80) nf |= 0x800000u;
    }
    if (masks & 0x100) {
        nf &= 0xBFFFFFFFu;
        if (vals & 0x100) nf |= 0x40000000u;
    }
    if (masks & 0x200) {
        nf &= ~0x800u;
        if (vals & 0x200) nf |= 0x800u;
    }
    if (masks & 0x400) {
        nf &= ~0x40u;
        if (vals & 0x400) nf |= 0x40u;
    }
    if (masks & 0x800) {
        nf &= ~0x80u;
        if (vals & 0x800) nf |= 0x80u;
    }
    GVAR(uint32_t, node + 4) = nf;
}

/* 0x800BE260 MBNewWorldPsys: a world particle system under `parent`: node, record, direction from the named model
 * part (`name`, or "PSYS" when none is given) and the parameters of `rec` (0 = none).  `mode` is the draw-order
 * mode of mb_psys_800bcae0.  Returns the node or 0. */
gaddr MBNewWorldPsys(gaddr matrix, gaddr parent, gaddr rec, int64_t mode, gaddr name)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr node = mb_psys_800bcae0(matrix, parent, 1, mode);
    if (node == 0) return 0;
    gaddr psys = PSYS_OF(node);
    int32_t id;
    int have_dir;

    if (name == 0 || GVAR(int8_t, name) == 0) {
        GVAR(uint32_t, psys + 4) = S_PSYS_NAME_DEFAULT;
        id = -1;
    } else {
        GVAR(uint32_t, psys + 4) = name;
        id = MBOX_FindObject(name, -1, -1, -1);
        if (id != -1) {
            if (MBNewWorldPsys_helper_d65c(psys + 0x44, id) != 0) id = -1;
        }
    }
    have_dir = id != -1;
    if (!have_dir) {
        gdl_call_i4(FN_DEBUG_PRINTF, S_NO_DIRECTION_NAME, GVAR(uint32_t, psys + 4), 0, 0);
        GVAR(uint32_t, psys + 0x44) = 0;
        GVAR(uint32_t, psys + 0x4C) = 0;
        GVAR(float, psys + 0x48) = 1.0f;
    }
    if (rec != 0) setWorldParms(node, psys, rec);
    GVAR(uint16_t, psys + 0x2C) |= 2;
    return node;
}
