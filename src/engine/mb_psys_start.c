/* Particle systems, part 6 (0x800BE4EC .. 0x800BE990, 0x800BF3C8): debug draw modes, the extent of a particle quad, the
 * preparation of a system before it draws for the first time.  See mb_psys.h. */
#include <string.h>
#include "gdl_fp.h"
#include "mb_psys.h"

#define FN_GR_COLOR_COMBINE 0x800FE798u      /* Glide: colour combine (4 arguments and one on the stack) */
#define FN_GR_ALPHA_COMBINE 0x800FF360u      /* Glide: alpha combine */
#define FN_GR_CONSTANT_COLOR 0x800FF668u     /* Glide: constant colour */
#define G_PSYS_DEBUG_FLAGS 0x80157F2Cu       /* u32: debug draw modes of the particle systems, bits 0..2 select the combine mode, 4 / 5 / 6 more */

/* 0x800BE4EC MBPsysDebugFlags: sets the combine functions of the debug draw mode in 0x80157F2C (bits 0..2: 1..6 pick one of six
 * colour/alpha combine settings and the constant colour 0xFFFF0000 or -1; other values leave the combine alone), then
 * depth function 7 (bit 4), depth mask off (bit 5) and the alpha blend function (4, 0, 4, 0) (bit 6).  Returns 0x8000C0. */
int32_t MBPsysDebugFlags(void)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    uint32_t a0 = 0, a1 = 0, a2 = 0, a3 = 0;   /* first call */
    uint32_t b0 = 0, b1 = 0, b2 = 0, b3 = 0;   /* second call */
    uint32_t constant = 0;
    int apply = 0;
    gdl_guest_frame(56);

    switch (GVAR(uint32_t, G_PSYS_DEBUG_FLAGS) & 7) {
    case 1: a0 = 1; a1 = 0; a2 = 1; a3 = 2; b0 = 1; b1 = 0; b2 = 1; b3 = 2; constant = 0xFFFF0000u; apply = 1; break;
    case 2: a0 = 3; a1 = 8; a2 = 1; a3 = 1; b0 = 3; b1 = 8; b2 = 1; b3 = 1; constant = 0xFFFF0000u; apply = 1; break;
    case 3: a0 = 1; a1 = 0; a2 = 1; a3 = 2; b0 = 3; b1 = 8; b2 = 1; b3 = 1; constant = 0xFFFF0000u; apply = 1; break;
    case 4: a0 = 1; a1 = 0; a2 = 1; a3 = 2; b0 = 1; b1 = 0; b2 = 0; b3 = 2; constant = 0xFFFF0000u; apply = 1; break;
    case 5: a0 = 1; a1 = 0; a2 = 1; a3 = 2; b0 = 3; b1 = 3; b2 = 0; b3 = 2; constant = 0xFFFFFFFFu; apply = 1; break;
    case 6: a0 = 1; a1 = 0; a2 = 1; a3 = 2; b0 = 3; b1 = 4; b2 = 1; b3 = 2; constant = 0xFFFFFFFFu; apply = 1; break;
    default: break;
    }
    if (apply) {
        gdl_guest_regs r;
        memset(&r, 0, sizeof r);
        r.a[0] = a0; r.a[1] = a1; r.a[2] = a2; r.a[3] = a3; r.stack[0] = 0; r.stack_words = 1;
        gdl_guest_call(FN_GR_COLOR_COMBINE, &r);
        memset(&r, 0, sizeof r);
        r.a[0] = b0; r.a[1] = b1; r.a[2] = b2; r.a[3] = b3; r.stack[0] = 0; r.stack_words = 1;
        gdl_guest_call(FN_GR_ALPHA_COMBINE, &r);
        memset(&r, 0, sizeof r);
        r.a[0] = constant; r.stack_words = 0;
        gdl_guest_call(FN_GR_CONSTANT_COLOR, &r);
    }
    if (GVAR(uint32_t, G_PSYS_DEBUG_FLAGS) & 0x10) gdl_call_i4(FN_GR_DEPTH_BUFFER_FUNCTION, 7, 0, 0, 0);
    if (GVAR(uint32_t, G_PSYS_DEBUG_FLAGS) & 0x20) gdl_call_i4(FN_GR_DEPTH_MASK, 0, 0, 0, 0);
    if (GVAR(uint32_t, G_PSYS_DEBUG_FLAGS) & 0x40) gdl_call_i4(FN_GR_ALPHA_BLEND_FUNCTION, 4, 0, 4, 0);
    gdl_guest_frame_release();
    return 0x8000C0;
}

/* 0x800BE930: one coordinate of the corner of a particle quad.  `mode` 1: base + size*a is the new base and the extent runs
 * the other way (-size*b); 2: size*a; any other: size*b; the result is base + extent * 0.5 in every case. */
float MBNewPsys_helper_e930(float base, float size, float a, float b, int32_t mode)
{
    float half = gdl_bits_float(0x3F000000u);
    if (mode == 1) {
        base = base + size * a;
        size = -size;
        return base + (size * b) * half;
    }
    if (mode < 2) return base + (size * b) * half;
    if (mode == 2) return base + (size * a) * half;
    return base + (size * b) * half;
}

/* 0x800BE700: prepares a system for drawing: attack and sustain turned into per-tick slopes of the rates (+0xC8 .. +0xD4), the
 * largest of the four size ceilings halved into the cull distance (+0xA0), and the two-phase parameters (+0xD8 ..) turned from
 * "value at the start and the end" into the value and slope the draw evaluates; the default texture when none is set. */
void mb_psys_800be700(gaddr psys)
{
    if (GVAR(uint16_t, psys + 0x3A) == 0) GVAR(uint16_t, psys + 0x3A) = 1;
    float inv_sustain;
    if (GVAR(uint16_t, psys + 0x3C) == 0) inv_sustain = 0.0f;
    else inv_sustain = 1.0f / (float)(int32_t)GVAR(uint16_t, psys + 0x3C);
    float attack = (float)(int32_t)GVAR(uint16_t, psys + 0x3A);
    float inv_attack = 1.0f / attack;
    float r0 = GVAR(float, psys + 0xC8), r1 = GVAR(float, psys + 0xCC);
    float r2 = GVAR(float, psys + 0xD0), r3 = GVAR(float, psys + 0xD4);
    float tail = attack * inv_sustain;
    GVAR(float, psys + 0xCC) = (r1 - r0) * inv_attack;
    if (inv_sustain == 0.0f) {
        GVAR(uint32_t, psys + 0xD4) = 0;
    } else {
        GVAR(float, psys + 0xD0) = r2 + (r2 - r3) * tail;
        GVAR(float, psys + 0xD4) = (r3 - r2) * inv_sustain;
    }
    float m = GVAR(float, psys + 0x118), v;
    v = GVAR(float, psys + 0x11C);
    if (!psys_f32_le(v, m)) m = v;
    v = GVAR(float, psys + 0x120);
    if (!psys_f32_le(v, m)) m = v;
    v = GVAR(float, psys + 0x124);
    if (!psys_f32_le(v, m)) m = v;
    GVAR(float, psys + 0xA0) = m * gdl_bits_float(0x3F000000u);

    if (GVAR(uint8_t, psys + 0x60) == 0) GVAR(uint8_t, psys + 0x60) = 1;
    float inv_len;
    if (GVAR(uint8_t, psys + 0x61) == 0) inv_len = 0.0f;
    else inv_len = 1.0f / (float)(int32_t)GVAR(uint8_t, psys + 0x61);
    float split = (float)(int32_t)GVAR(uint8_t, psys + 0x60);
    float inv_split = 1.0f / split;
    float tail2 = split * inv_len;
    /* the five parameters, last to first: {value1, slope1, value2, slope2} -> {value1, (end1 - value1) / split, ...} */
    for (int k = 4; k >= 0; k--) {
        gaddr p = psys + 0xD8 + k * 16;
        float v1 = GVAR(float, p), e1 = GVAR(float, p + 4), v2 = GVAR(float, p + 8), e2 = GVAR(float, p + 12);
        if (inv_split == 0.0f) {
            GVAR(float, p) = v1;
            GVAR(uint32_t, p + 4) = 0;
        } else if (psys_f32_eq(v1, e1)) {
            GVAR(float, p) = v1;
            GVAR(uint32_t, p + 4) = 0;
        } else {
            GVAR(float, p) = v1;
            GVAR(float, p + 4) = (e1 - v1) * inv_split;
        }
        if (inv_len == 0.0f) {
            GVAR(float, p + 8) = v2;
            GVAR(uint32_t, p + 12) = 0;
        } else if (psys_f32_eq(v2, e2)) {
            GVAR(float, p + 8) = v2;
            GVAR(uint32_t, p + 12) = 0;
        } else {
            GVAR(float, p + 8) = v2 + (v2 - e2) * tail2;
            GVAR(float, p + 12) = (e2 - v2) * inv_len;
        }
    }
    if (GVAR(uint32_t, psys + 0x84) == 0) {
        GVAR(uint32_t, psys + 0x84) = GVAR(uint32_t, G_PSYS_TEX_DEFAULT_B);
        gaddr node = GVAR(uint32_t, psys + PSYS_NODE_BACK);
        if ((GVAR(uint32_t, node + 4) & 0x800000u) && GVAR(uint32_t, G_PSYS_TEX_DEFAULT_A) != 0)
            GVAR(uint32_t, psys + 0x84) = GVAR(uint32_t, G_PSYS_TEX_DEFAULT_A);
        if (GVAR(uint32_t, psys + 0x84) == 0) {
            GVAR(uint32_t, psys + 0x84) = GVAR(uint32_t, G_MB_MODEL_TEXTURES);
            GVAR(uint16_t, psys + 0x2C) |= 0x30;
        }
    }
}

/* 0x800BF3C8
 * Start a system: prepare it (mb_psys_800be700), size and allocate it (MBNewPsys), then reset the running state: the
 * emission position (+0x70) and the two counters (+0x78, +0x7A) and the pending count (+0x7C), the ring cursor (+0x74)
 * at the last entry of the ring (+0x08, capacity +0x2E entries of two bytes) and the start time 30.0 (+0x98). */
void MBPsysStart(gaddr psys)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr ring;
    uint32_t capacity;

    mb_psys_800be700(psys);
    MBNewPsys(psys);
    capacity = GVAR(uint16_t, psys + 0x2E);
    ring = GVAR(gaddr, psys + 8);
    GVAR(uint32_t, psys + 0x70) = 0;
    GVAR(uint16_t, psys + 0x78) = 0;
    GVAR(uint16_t, psys + 0x7A) = 0;
    GVAR(uint32_t, psys + 0x7C) = 0;
    GVAR(gaddr, psys + 0x74) = ring + (capacity << 1) - 2;
    GVAR(float, psys + 0x98) = gdl_bits_float(0x41F00000u);
}
