/* Particle systems, part 3 (0x800BC8E0 .. 0x800BD65C, 0x800BE368 .. 0x800BE4A4): creating a system, filling it from a
 * parameter block, the two canned effects (a burst and a spray) and the stack of "current" parent nodes.  See mb_psys.h. */
#include "gdl_fp.h"
#include "mb_psys.h"
#include "math/gdl_math.h"
#include "guest_fp_ops.h"   /* FP instructions reported at their raw PCs (precise FP traps) */

#define PSYS_OF(node) GVAR(uint32_t, (node) + 0x14)

/* Names of the two default particle textures, looked up the first time a system is made. */
#define FN_PSYS_TEXTURE_NAME_A 0x80135A50u
#define FN_PSYS_TEXTURE_NAME_B 0x80135A5Cu

/* 0x800BC8E0 mb_psys_Particle2Xp_c8e0: a new 0x128-byte system record, from the particle heap (pool 0, tagged with its
 * id) or from the game heap, cleared and given its defaults: attack and sustain 300 ticks, phase split 20 and second
 * phase 10 ticks, cone -1, axis (0, 1, 0), emission rates 1.0, speed 0.0575 (0x3D75C28F) and every parameter set to
 * the default of its table entry.  Looks up the two default textures when they are not known yet.  Returns 0 when the
 * heap is full. */
gaddr mb_psys_Particle2Xp_c8e0(int64_t pool)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t id = GVAR(uint32_t, G_PSYS_NEXT_ID) + 1;
    GVAR(uint32_t, G_PSYS_NEXT_ID) = id;
    gaddr psys;
    if (pool == 0) {
        psys = mb_psys_800bb9cc(0x128, id);
    } else {
        psys = gdl_call_i4(FN_MALLOC, 0x128, 0, 0, 0);
        GVAR(uint16_t, G_PSYS_HEAP) = (uint16_t)(GVAR(uint16_t, G_PSYS_HEAP) + 0x128);
    }
    if (psys == 0) return 0;

    gdl_call_i4(FN_MEMSET, psys, 0, 0x128, 0);
    mb_psys_800bbbf4(psys);
    id = GVAR(uint32_t, G_PSYS_NEXT_ID);
    float one = gdl_bits_float(0x3F800000u);
    GVAR(uint16_t, psys + 0x3A) = 300;
    GVAR(uint16_t, psys + 0x3C) = 300;
    GVAR(uint8_t, psys + 0x60) = 20;
    GVAR(uint32_t, psys + 0x44) = 0;
    GVAR(uint32_t, psys + 0x4C) = 0;
    GVAR(uint32_t, psys + 0x50) = 0;
    GVAR(uint32_t, psys + 0x54) = 0;
    GVAR(uint32_t, psys + 0x58) = 0;
    GVAR(uint32_t, psys + 0xC4) = 0;
    GVAR(uint8_t, psys + 0x61) = 10;
    GVAR(uint32_t, psys + 0) = id;
    GVAR(float, psys + 0x48) = one;
    GVAR(uint32_t, psys + 0x40) = 0xBF800000u;
    GVAR(float, psys + 0xC8) = one;
    GVAR(float, psys + 0xCC) = one;
    GVAR(float, psys + 0xD0) = one;
    GVAR(float, psys + 0xD4) = one;
    GVAR(uint32_t, psys + 0x80) = 0x3D75C28Fu;
    for (int k = 0; k < 5; k++) {
        gaddr info = G_PSYS_PARM_TABLE + k * 16;
        GVAR(float, psys + 0xD8 + k * 16) = GVAR(float, info + 0xC);
        GVAR(float, psys + 0xDC + k * 16) = GVAR(float, info + 0xC);
        GVAR(float, psys + 0xE0 + k * 16) = GVAR(float, info + 0xC);
        GVAR(float, psys + 0xE4 + k * 16) = GVAR(float, info + 0xC);
    }
    if (GVAR(uint32_t, G_PSYS_TEX_DEFAULT_A) == 0 || GVAR(uint32_t, G_PSYS_TEX_DEFAULT_B) == 0) {
        int32_t a = MBOX_FindTextureQuiet(FN_PSYS_TEXTURE_NAME_A, 0);
        int32_t b = MBOX_FindTextureQuiet(FN_PSYS_TEXTURE_NAME_B, 0);
        if (a == 0) {
            GVAR(uint32_t, G_PSYS_TEX_DEFAULT_A) = 0;
            GVAR(uint32_t, G_PSYS_TEX_DEFAULT_B) = GVAR(uint32_t, G_MB_MODEL_TEXTURES);
        } else {
            GVAR(uint32_t, G_PSYS_TEX_DEFAULT_B) = GVAR(uint32_t, G_MB_MODEL_TEXTURES + (a >> 16) * 4) + ((uint32_t)a & 0xFFFFu) * 0x50;
            GVAR(uint32_t, G_PSYS_TEX_DEFAULT_A) = GVAR(uint32_t, G_MB_MODEL_TEXTURES + (b >> 16) * 4) + ((uint32_t)b & 0xFFFFu) * 0x50;
        }
    }
    GVAR(uint32_t, psys + 0x84) = 0;
    return psys;
}

/* 0x800BCAE0: a particle-system node under `parent` with a new system record (pool: 0 = particle heap).  `mode` picks
 * the draw-order bits of the flags: 0 none, -1 0x80, -2 0x40, anything else 0xC0.  Returns the node or 0. */
gaddr mb_psys_800bcae0(gaddr matrix, gaddr parent, int64_t pool, int64_t mode)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    if (GVAR(int32_t, G_PSYS_NO_CREATE) == -1) return 0;
    gaddr node = MBNewNode(parent, matrix, MB_NODE_PSYS);
    if (node == 0) return 0;
    gaddr psys = mb_psys_Particle2Xp_c8e0(pool);
    if (psys == 0) {
        GVAR(uint32_t, node + 0x14) = 0;
        MBRemoveNode(node, 0);
        return 0;
    }
    GVAR(uint32_t, node + 0x14) = psys;
    GVAR(uint32_t, psys + PSYS_NODE_BACK) = node;
    if (mode != 0) {
        if (mode == -1) GVAR(uint16_t, psys + 0x2C) |= 0x80;
        else if (mode == -2) GVAR(uint16_t, psys + 0x2C) |= 0x40;
        else GVAR(uint16_t, psys + 0x2C) |= 0xC0;
    }
    GVAR(uint8_t, psys + 0x37) = 0;
    GVAR(uint32_t, psys + 0x88) = GVAR(uint32_t, G_PSYS_TICK);
    return node;
}

/* 0x800BCBD0: the same for game code: no parent = the world layer (or layer 0 with flag 0x2000); the flags go to the
 * node (+4). */
gaddr mb_psys_800bcbd0(gaddr matrix, gaddr parent, uint32_t flags, int64_t mode)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (parent == 0) {
        if ((flags & 0x2000u) == 0) parent = GVAR(uint32_t, G_MB_LAYER_WORLD);
        else parent = GVAR(uint32_t, G_MB_LAYER_0);
    }
    gaddr node = mb_psys_800bcae0(matrix, parent, 0, mode);
    if (node == 0) return 0;
    GVAR(uint32_t, node + 4) = flags;
    return node;
}

/* 0x800BCC28: builds a system under `parent` (or the block's own parent, bit 3 of its flags) and sets everything the
 * block names.  The block (also the static ones at 0x80158B04 and 0x80158BEC):
 *   +04..+0F signed bytes: +4 draw-order mode (0 none, -1 clear bits 6 and 7, 2 bit 7, 3 bit 6, other bits 6+7),
 *            +5 capacity from the record, +6 looping, +9 colour factor bit 4, +A bit 5, +B/+C/+D/+E/+F node flags
 *            0x800000 / 0x40000000 / 0x800 / 0x40 / 0x80
 *   +24 flags of the fields to apply (below), +28 capacity, +2C and +30 table sizes, +34 parent,
 *   +3C/+40 attack and sustain, +44/+48 phase lengths, +58 axis, +64 cone angle, +68 vector, +74 rates (+80 the fourth),
 *   +88 gravity (degrees), +8C, +90 speed, +94 texture name, +BC name pointer, +C0 texture id, +C4 texture record,
 *   +C8..+D7 the colour bytes (four per parameter: blue, green, red, alpha), +D8/+DC size, +E0/+E4 size slopes.
 * Returns the node or 0. */
gaddr mb_psys_800bcc28(gaddr matrix, gaddr parent, uint32_t unused, gaddr blk)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t flags = GVAR(uint32_t, blk + 0x24);
    if (flags & 8) parent = GVAR(uint32_t, blk + 0x34);
    if (parent == 0) return 0;
    gaddr node = mb_psys_800bcae0(matrix, parent, 0, 1);
    if (node == 0) return 0;
    gaddr psys = PSYS_OF(node);
    if (GVAR(uint32_t, blk + 0x24) & 1) GVAR(uint16_t, psys + 0x2E) = GVAR(uint16_t, blk + 0x28);
    if (GVAR(uint32_t, blk + 0x24) & 2) GVAR(uint16_t, psys + 0x30) = GVAR(uint16_t, blk + 0x2C);
    if (GVAR(uint32_t, blk + 0x24) & 4) GVAR(uint16_t, psys + 0x32) = GVAR(uint16_t, blk + 0x30);
    if (GVAR(uint32_t, blk + 0x24) & 0x20) mb_psys_800bc1ec(node, GVAR(float, blk + 0x3C), GVAR(float, blk + 0x40));
    if (GVAR(uint32_t, blk + 0x24) & 0x40) mb_psys_800bc36c(node, GVAR(float, blk + 0x44), GVAR(float, blk + 0x48));
    if (GVAR(uint32_t, blk + 0x24) & 0x100) mb_psys_800bc63c(node, GVAR(float, blk + 0x58), GVAR(float, blk + 0x5C), GVAR(float, blk + 0x60));
    if (GVAR(uint32_t, blk + 0x24) & 0x200) mb_psys_800bc704(node, GVAR(float, blk + 0x64));
    if (GVAR(uint32_t, blk + 0x24) & 0x400) mb_psys_800bc5a0(node, GVAR(float, blk + 0x68), GVAR(float, blk + 0x6C), GVAR(float, blk + 0x70));
    if (GVAR(uint32_t, blk + 0x24) & 0x800)
        mb_psys_800bc52c(node, GVAR(float, blk + 0x74), GVAR(float, blk + 0x78), GVAR(float, blk + 0x7C), GVAR(float, blk + 0x80));
    if (GVAR(uint32_t, blk + 0x24) & 0x1000) GVAR(float, psys + 0x90) = gfp_mul(GVAR(float, blk + 0x88), gdl_bits_float(0xBD11A2B4u), 0x800BCDB8u);
    if (GVAR(uint32_t, blk + 0x24) & 0x2000) GVAR(float, psys + 0x94) = gfp_neg(GVAR(float, blk + 0x8C));
    if (GVAR(uint32_t, blk + 0x24) & 0x4000) mb_psys_800bc5ec(node, GVAR(float, blk + 0x90));
    if (GVAR(uint32_t, blk + 0x24) & 0x8000) mb_psys_800bc8a8(node, blk + 0x94);
    if (GVAR(uint32_t, blk + 0x24) & 0x10000) mb_psys_800bc8a8(node, GVAR(uint32_t, blk + 0xBC));
    if (GVAR(uint32_t, blk + 0x24) & 0x20000) mb_psys_800bc870(node, GVAR(uint32_t, blk + 0xC0));
    if (GVAR(uint32_t, blk + 0x24) & 0x40000) GVAR(uint32_t, PSYS_OF(node) + 0x84) = GVAR(uint32_t, blk + 0xC4);
    if (GVAR(uint32_t, blk + 0x24) & 0x80000) {
        /* The bytes are converted as unsigned words: CVT.D.W, 2^32 added to a negative word (never for a byte: those ADD.D
         * are not reached), CVT.S.D; then * 1/255.  The four conversions of a parameter are interleaved as in the original;
         * pc[p]: the FP instructions of parameter p in the original's order (every one reported at its raw PC). */
        static const uint32_t pc[4][12] = {
            { 0x800BD0D4u, 0x800BD0ECu, 0x800BD0F4u, 0x800BD0FCu, 0x800BD114u, 0x800BD11Cu, 0x800BD124u, 0x800BD138u, 0x800BD13Cu, 0x800BD14Cu, 0x800BD168u, 0x800BD16Cu },
            { 0x800BD018u, 0x800BD030u, 0x800BD038u, 0x800BD040u, 0x800BD058u, 0x800BD060u, 0x800BD068u, 0x800BD07Cu, 0x800BD080u, 0x800BD090u, 0x800BD0ACu, 0x800BD0B0u },
            { 0x800BCF5Cu, 0x800BCF74u, 0x800BCF7Cu, 0x800BCF84u, 0x800BCF9Cu, 0x800BCFA4u, 0x800BCFACu, 0x800BCFC0u, 0x800BCFC4u, 0x800BCFD4u, 0x800BCFF0u, 0x800BCFF4u },
            { 0x800BCE8Cu, 0x800BCE94u, 0x800BCEC0u, 0x800BCEC8u, 0x800BCEE0u, 0x800BCEE8u, 0x800BCEF0u, 0x800BCF04u, 0x800BCF08u, 0x800BCF18u, 0x800BCF34u, 0x800BCF38u },
        };
        float k = gdl_bits_float(0x3B808081u); /* 1/255 */
        for (int p = 3; p >= 0; p--) {
            const uint32_t *q = pc[p];
            double d;
            float v0, v1, v2, v3;
            d = gfp_cvt_d_w((int32_t)GVAR(uint8_t, blk + 0xC8 + p), q[0]);
            v0 = gfp_cvt_s_d(d, q[1]);
            d = gfp_cvt_d_w((int32_t)GVAR(uint8_t, blk + 0xCC + p), q[2]);
            v0 = gfp_mul(v0, k, q[3]);
            v1 = gfp_cvt_s_d(d, q[4]);
            d = gfp_cvt_d_w((int32_t)GVAR(uint8_t, blk + 0xD0 + p), q[5]);
            v1 = gfp_mul(v1, k, q[6]);
            v2 = gfp_cvt_s_d(d, q[7]);
            v2 = gfp_mul(v2, k, q[8]);
            d = gfp_cvt_d_w((int32_t)GVAR(uint8_t, blk + 0xD4 + p), q[9]);
            v3 = gfp_cvt_s_d(d, q[10]);
            v3 = gfp_mul(v3, k, q[11]);
            MBPsysSetPParm(node, (uint32_t)p, v0, v1, v2, v3);
        }
    }
    if (GVAR(uint32_t, blk + 0x24) & 0x100000)
        MBPsysSetPParm(node, 4, GVAR(float, blk + 0xD8), GVAR(float, blk + 0xDC), GVAR(float, blk + 0xE0), GVAR(float, blk + 0xE4));
    switch ((int8_t)GVAR(uint8_t, blk + 4)) {
    case 0: break;
    case -1: GVAR(uint16_t, psys + 0x2C) &= 0xFF3Fu; break;
    case 2: GVAR(uint16_t, psys + 0x2C) |= 0x80; break;
    case 3: GVAR(uint16_t, psys + 0x2C) |= 0x40; break;
    default: GVAR(uint16_t, psys + 0x2C) |= 0xC0; break;
    }
    if ((int8_t)GVAR(uint8_t, blk + 5) > 0) mb_psys_800bc4e4(node, GVAR(uint16_t, psys + 0x2E));
    if ((int8_t)GVAR(uint8_t, blk + 6) > 0) mb_psys_800bc4a0(node);
    if ((int8_t)GVAR(uint8_t, blk + 9) > 0) GVAR(uint16_t, psys + 0x2C) |= 0x10;
    if ((int8_t)GVAR(uint8_t, blk + 10) > 0) GVAR(uint16_t, psys + 0x2C) |= 0x20;
    if ((int8_t)GVAR(uint8_t, blk + 11) > 0) GVAR(uint32_t, node + 4) |= 0x800000u;
    if ((int8_t)GVAR(uint8_t, blk + 12) > 0) GVAR(uint32_t, node + 4) |= 0x40000000u;
    if ((int8_t)GVAR(uint8_t, blk + 13) > 0) GVAR(uint32_t, node + 4) |= 0x800u;
    if ((int8_t)GVAR(uint8_t, blk + 14) > 0) GVAR(uint32_t, node + 4) |= 0x40u;
    if ((int8_t)GVAR(uint8_t, blk + 15) > 0) GVAR(uint32_t, node + 4) |= 0x80u;
    return node;
}

#define G_PSYS_BLOCK_SPRAY 0x80158B04u /* parameter block of the first canned effect (mb_psys_800bd328) */
#define G_PSYS_BLOCK_SMOKE 0x80158BECu /* parameter block of the second one (mb_psys_800bd434) */

/* 0x800BD328: canned effect 1 (a burst of coloured particles): size (the number is the size per 1.25), delay in seconds,
 * count (0 = 100 particles), three colour words, three floats.  Returns the node. */
gaddr mb_psys_800bd328(gaddr matrix, gaddr parent, float size, float delay, uint32_t count,
                       uint32_t colours_a, uint32_t colours_b, uint32_t colours_c, float p0, float p1, float p2)
{
    gaddr blk = G_PSYS_BLOCK_SPRAY;
    const float speed = gfp_div(size, gdl_bits_float(0x3FA00000u), 0x800BD360u);   /* divided before the block is written */
    GVAR(uint8_t, blk + 9) = 0;
    GVAR(uint8_t, blk + 10) = 0;
    GVAR(float, blk + 0xD8) = p0;
    GVAR(float, blk + 0xE4) = p2;
    GVAR(uint32_t, blk + 0xC8) = colours_a;
    GVAR(uint32_t, blk + 0xCC) = colours_b;
    GVAR(uint32_t, blk + 0xD0) = colours_b;
    GVAR(uint32_t, blk + 0xD4) = colours_c;
    GVAR(float, blk + 0xDC) = p1;
    GVAR(float, blk + 0xE0) = p1;
    GVAR(float, blk + 0x90) = speed;
    GVAR(uint32_t, blk + 0x28) = count != 0 ? count : 100;
    gaddr node = mb_psys_800bcc28(matrix, parent, 0, blk);
    if (node != 0) {
        float t = gfp_mul(delay, 30.0f, 0x800BD3E0u);
        gaddr psys = PSYS_OF(node);
        if (gfp_le(gdl_bits_float(0x4F000000u), t, 0x800BD3F0u))
            GVAR(uint16_t, psys + 0x38) = (uint16_t)((uint32_t)gfp_trunc_w(gfp_sub(t, gdl_bits_float(0x4F000000u), 0x800BD3F8u), 0x800BD410u) | 0x80000000u);
        else GVAR(uint16_t, psys + 0x38) = (uint16_t)gfp_trunc_w(t, 0x800BD3FCu);
    }
    return node;
}

/* 0x800BD434: canned effect 2 (a plume along an axis, 0x80158BEC): lifetime `life` (0 = 10 s), width, rate, axis vector (0 =
 * straight down).  Returns the node. */
gaddr mb_psys_800bd434(gaddr matrix, gaddr parent, float life, float width, float rate, gaddr axis)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr blk = G_PSYS_BLOCK_SMOKE;
    if (psys_f32_le(rate, 0.0f)) {
        GVAR(uint32_t, blk + 0x44) = 0x3E99999Au;
        GVAR(uint32_t, blk + 0x48) = 0x3E19999Au;
    } else {
        GVAR(float, blk + 0x44) = rate * gdl_bits_float(0x3E4CCCCDu);
        GVAR(float, blk + 0x48) = rate * gdl_bits_float(0x3DCCCCCDu);
    }
    float half = width * gdl_bits_float(0x3F000000u);
    if (half <= 0.0f) {
        float d = gdl_bits_float(0x3E051EB8u);
        GVAR(float, blk + 0x68) = d;
        GVAR(float, blk + 0x6C) = d;
        GVAR(float, blk + 0x70) = d;
    } else {
        GVAR(float, blk + 0x68) = half;
        GVAR(float, blk + 0x6C) = half;
        GVAR(float, blk + 0x70) = half;
    }
    if (psys_f32_le(life, 0.0f)) {
        GVAR(uint32_t, blk + 0x3C) = 0x41200000u;
        GVAR(uint32_t, blk + 0x40) = 0x3F800000u;
    } else {
        GVAR(float, blk + 0x3C) = life;
        GVAR(float, blk + 0x40) = life * gdl_bits_float(0x3DCCCCCDu);
    }
    if (axis != 0) {
        float y = GVAR(float, axis + 4);
        float sq = y * y;
        float x = GVAR(float, axis), z = GVAR(float, axis + 8);
        sq = sq + x * x;
        float len2 = sq + z * z;
        if (len2 == 0.0f) {
            z = 0.0f;
            y = gdl_bits_float(0xBF800000u);
            x = z;
        } else if (len2 < gdl_bits_float(0x3F70A3D7u) || gdl_bits_float(0x3F87AE14u) < len2) {
            float r = InvSqrtLookup(len2);
            x = x * r;
            y = y * r;
            z = z * r;
        }
        GVAR(float, blk + 0x58) = x;
        GVAR(float, blk + 0x5C) = y;
        GVAR(float, blk + 0x60) = z;
    } else {
        GVAR(uint32_t, blk + 0x58) = 0;
        GVAR(uint32_t, blk + 0x60) = 0;
        GVAR(uint32_t, blk + 0x5C) = 0xBF800000u;
    }
    return mb_psys_800bcc28(matrix, parent, 0, blk);
}

#define G_PSYS_STACK 0x8020C060u /* gaddr[100]: the particle-parent stack */
#define G_PSYS_STACK_COUNT 0x80158CD8u /* s32 */
#define G_PSYS_STACK_DIRTY 0x80157F68u /* u32 */

/* 0x800BE368: the stack of parent nodes new systems of the canned effects are attached to: push (remove 0; a full
 * stack overwrites the first entry), remove every copy of `node` (remove != 0) or just read; returns the top (0 when
 * empty). */
gaddr mb_psys_800be368(gaddr node, int64_t remove)
{
    int32_t n = GVAR(int32_t, G_PSYS_STACK_COUNT);
    if (node != 0) {
        if (remove == 0) {
            if (n < 100) {
                GVAR(uint32_t, G_PSYS_STACK + n * 4) = node;
                GVAR(int32_t, G_PSYS_STACK_COUNT) = n + 1;
            } else {
                GVAR(uint32_t, G_PSYS_STACK) = node;
            }
            GVAR(uint32_t, G_PSYS_STACK_DIRTY) = 1;
        } else {
            int32_t kept = 0;
            for (int32_t i = 0; i < n; i++) {
                GVAR(uint32_t, G_PSYS_STACK + kept * 4) = GVAR(uint32_t, G_PSYS_STACK + i * 4);
                if (GVAR(uint32_t, G_PSYS_STACK + i * 4) == node) kept -= 1;
                kept += 1;
            }
            GVAR(int32_t, G_PSYS_STACK_COUNT) = kept;
        }
    }
    n = GVAR(int32_t, G_PSYS_STACK_COUNT);
    if (n < 1) return 0;
    return GVAR(uint32_t, G_PSYS_STACK + (n - 1) * 4);
}

/* 0x800BE448: creates the node of the pending effect block under the top of the stack; the result is kept at 0x80157F38. */
void MBPsysFrameTick_helper_e448(gaddr blk)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr parent = GVAR(uint32_t, 0x80157F34u);
    if (parent == 0) parent = mb_psys_800be368(0, 0);
    GVAR(uint32_t, 0x80157F38u) = mb_psys_800bcc28(0, parent, 0, blk);
}

/* 0x800BBDCC: runs the effect requested through the globals at 0x80158AC8 (mode 1: the burst, 2: the plume) under the
 * top of the stack; the node is kept at 0x80158AF8 and the request cleared. */
void MBPsysFrameTick_helper_bdcc(void)
{
    uint32_t mode = GVAR(uint32_t, 0x80158AC8u);
    if (mode == 1) {
        gaddr top = mb_psys_800be368(0, 0);
        GVAR(uint32_t, 0x80158AF8u) = mb_psys_800bd328(0, top, GVAR(float, 0x80158ACCu), GVAR(float, 0x80158AD0u),
                                                       GVAR(uint32_t, 0x80158AD4u), GVAR(uint32_t, 0x80158AD8u), GVAR(uint32_t, 0x80158ADCu),
                                                       GVAR(uint32_t, 0x80158AE0u), GVAR(float, 0x80158AE4u), GVAR(float, 0x80158AE8u), GVAR(float, 0x80158AECu));
    } else if (mode == 2) {
        gaddr top = mb_psys_800be368(0, 0);
        GVAR(uint32_t, 0x80158AF8u) = mb_psys_800bd434(0, top, 10.0f, GVAR(float, 0x80158AF0u), GVAR(float, 0x80158AF4u), 0);
    } else {
        GVAR(uint32_t, 0x80158AC8u) = 0;
        return;
    }
    GVAR(uint32_t, 0x80158AC8u) = 0;
}
