/* Particle systems, part 2 (0x800BC05C .. 0x800BC8DC): attribute setters.  Each takes the node (MBNode.payload is the
 * system) and works only while the system has not started drawing (state 0 delay or 1 start); later it prints
 * "Setting PSYS attribute after draw begins" and does nothing.  See mb_psys.h. */
#include "gdl_fp.h"
#include "mb_psys.h"
#include "guest_fp_ops.h"   /* FP instructions reported at their raw PCs (precise FP traps) */

#define PSYS_OF(node) GVAR(uint32_t, (node) + 0x14)
#define STATE(psys) GVAR(uint8_t, (psys) + 0x37)
#define PSYS_PER_30TH 0x3D088889u /* float 1/30 (rounded as the game has it) */

/* 0x800BC05C: the complaint of every setter called too late; returns 1. */
int32_t mb_psys_SettingPsysAttribute_c05c(void)
{
    gdl_call_i4(FN_DEBUG_PRINTF, FN_PSYS_ATTR_AFTER_DRAW_MSG, 0, 0, 0);
    return 1;
}

/* 0x800BC080: ring capacity (+0x2E). */
void mb_psys_800bc080(gaddr node, uint32_t value)
{
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) < 2) GVAR(uint16_t, psys + 0x2E) = (uint16_t)value;
    else mb_psys_SettingPsysAttribute_c05c();
}

/* 0x800BC0B0: size of the second table (+0x32). */
void mb_psys_800bc0b0(gaddr node, uint32_t value)
{
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) < 2) GVAR(uint16_t, psys + 0x32) = (uint16_t)value;
    else mb_psys_SettingPsysAttribute_c05c();
}

/* 0x800BC0E0: size of the first table (+0x30). */
void mb_psys_800bc0e0(gaddr node, uint32_t value)
{
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) < 2) GVAR(uint16_t, psys + 0x30) = (uint16_t)value;
    else mb_psys_SettingPsysAttribute_c05c();
}

/* float -> unsigned the way the original converts it: values from 2^31 up go through x - 2^31 with bit 31 or-ed back.
 * Every FP instruction is reported at its raw PC (guest_fp_ops.h); pc: C.LE.S (2^31 <= x), SUB.S, TRUNC.W.S of the
 * normal path, TRUNC.W.S of the 2^31 path. */
static uint32_t float_to_u32(float x, const uint32_t pc[4])
{
    if (!gfp_le(2147483648.0f, x, pc[0]))
        return (uint32_t)gfp_trunc_w(x, pc[2]);
    return (uint32_t)gfp_trunc_w(gfp_sub(x, 2147483648.0f, pc[1]), pc[3]) | 0x80000000u;
}

/* A tick count: below lo is lo_value, above hi is hi_value, otherwise converted as above (after the hi test the 2^31 path
 * cannot be taken, but the original has it).  pc: C.LT.S (t < lo), C.LT.S (hi < t), then the four of float_to_u32. */
static uint32_t ticks_clamp(float t, float lo, uint32_t lo_value, float hi, uint32_t hi_value, const uint32_t pc[6])
{
    if (gfp_lt(t, lo, pc[0]))
        return lo_value;
    if (gfp_lt(hi, t, pc[1]))
        return hi_value;
    return float_to_u32(t, pc + 2);
}

/* 0x800BC110: delay before the first emission, seconds -> 1/30 s ticks (+0x38); not positive (or a NaN) = 0. */
void mb_psys_800bc110(gaddr node, float seconds)
{
    static const uint32_t conv[4] = { 0x800BC164u, 0x800BC16Cu, 0x800BC170u, 0x800BC184u };
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) < 2) {
        float t = gfp_mul(seconds, 30.0f, 0x800BC148u);
        if (gfp_lt(0.0f, t, 0x800BC150u)) GVAR(uint16_t, psys + 0x38) = (uint16_t)float_to_u32(t, conv);
        else GVAR(uint16_t, psys + 0x38) = 0;
    } else {
        mb_psys_SettingPsysAttribute_c05c();
    }
}

/* 0x800BC1EC: attack and sustain lengths in seconds (+0x3A, +0x3C ticks); a negative value means "forever" and sets
 * the looping bits of the flags; bit 0 of the flags is cleared. */
void mb_psys_800bc1ec(gaddr node, float attack, float sustain)
{
    static const uint32_t pc_attack[6] = { 0x800BC234u, 0x800BC254u, 0x800BC270u, 0x800BC278u, 0x800BC27Cu, 0x800BC290u };
    static const uint32_t pc_sustain[6] = { 0x800BC2B0u, 0x800BC2D0u, 0x800BC2ECu, 0x800BC2F4u, 0x800BC2F8u, 0x800BC30Cu };
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) >= 2) {
        mb_psys_SettingPsysAttribute_c05c();
        return;
    }
    float t = gfp_mul(attack, 30.0f, 0x800BC228u);
    GVAR(uint16_t, psys + 0x3A) = (uint16_t)ticks_clamp(t, 1.0f, 1, 65535.0f, 0xFFFF, pc_attack);
    t = gfp_mul(sustain, 30.0f, 0x800BC2A8u);
    GVAR(uint16_t, psys + 0x3C) = (uint16_t)ticks_clamp(t, 0.0f, 0, 65535.0f, 0xFFFF, pc_sustain);
    uint16_t flags = GVAR(uint16_t, psys + 0x2C) & 0xFFFEu;
    int forever_attack = gfp_lt(attack, 0.0f, 0x800BC328u);   /* compared before the flags are stored (delay slot) */
    GVAR(uint16_t, psys + 0x2C) = flags;
    if (forever_attack) {
        GVAR(uint16_t, psys + 0x3A) = 0xFFFF;
        GVAR(uint16_t, psys + 0x2C) = flags | 2;
    } else if (gfp_lt(sustain, 0.0f, 0x800BC344u)) {
        GVAR(uint16_t, psys + 0x3C) = 0xFFFF;
        GVAR(uint16_t, psys + 0x2C) = flags | 2;
    }
}

/* 0x800BC36C: the split age of the two parameter phases and the length of the second, seconds -> ticks, one byte
 * each (+0x60, +0x61). */
void mb_psys_800bc36c(gaddr node, float split, float second)
{
    static const uint32_t pc_split[6] = { 0x800BC3B4u, 0x800BC3D0u, 0x800BC3ECu, 0x800BC3F4u, 0x800BC3F8u, 0x800BC40Cu };
    static const uint32_t pc_second[6] = { 0x800BC42Cu, 0x800BC448u, 0x800BC464u, 0x800BC46Cu, 0x800BC470u, 0x800BC484u };
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) >= 2) {
        mb_psys_SettingPsysAttribute_c05c();
        return;
    }
    float t = gfp_mul(split, 30.0f, 0x800BC3A8u);
    GVAR(uint8_t, psys + 0x60) = (uint8_t)ticks_clamp(t, 1.0f, 1, 255.0f, 0xFF, pc_split);
    t = gfp_mul(second, 30.0f, 0x800BC424u);
    GVAR(uint8_t, psys + 0x61) = (uint8_t)ticks_clamp(t, 0.0f, 0, 255.0f, 0xFF, pc_second);
}

/* 0x800BC1A0: both of the above: (node, attack, sustain, split, second). */
void mb_psys_800bc1a0(gaddr node, float attack, float sustain, float split, float second)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    mb_psys_800bc1ec(node, attack, sustain);
    mb_psys_800bc36c(node, split, second);
}

/* 0x800BC4A0: looping bit 1 of the flags. */
void mb_psys_800bc4a0(gaddr node)
{
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) < 2) GVAR(uint16_t, psys + 0x2C) |= 2;
    else mb_psys_SettingPsysAttribute_c05c();
}

/* 0x800BC4E4: ring capacity, and bit 0 of the flags. */
void mb_psys_800bc4e4(gaddr node, uint32_t capacity)
{
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) < 2) {
        uint16_t flags = GVAR(uint16_t, psys + 0x2C);
        GVAR(uint16_t, psys + 0x2E) = (uint16_t)capacity;
        GVAR(uint16_t, psys + 0x2C) = flags | 1;
    } else {
        mb_psys_SettingPsysAttribute_c05c();
    }
}

/* 0x800BC52C: the four emission rates, per second -> per tick (+0xC8 .. +0xD4); the fourth is a stack argument. */
void mb_psys_800bc52c(gaddr node, float a, float b, float c, float d)
{
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) >= 2) {
        mb_psys_SettingPsysAttribute_c05c();
        return;
    }
    float k = gdl_bits_float(PSYS_PER_30TH);
    float fa = gfp_mul(a, k, 0x800BC570u), fb = gfp_mul(b, k, 0x800BC574u), fc = gfp_mul(c, k, 0x800BC578u);
    float fd = gfp_mul(d, k, 0x800BC580u);
    GVAR(float, psys + 0xC8) = fa;
    GVAR(float, psys + 0xCC) = fb;
    GVAR(float, psys + 0xD0) = fc;
    GVAR(float, psys + 0xD4) = fd;
}

/* 0x800BC5A0: vector at +0x50 (random direction offsets). */
void mb_psys_800bc5a0(gaddr node, float x, float y, float z)
{
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) >= 2) {
        mb_psys_SettingPsysAttribute_c05c();
        return;
    }
    GVAR(float, psys + 0x50) = x;
    GVAR(float, psys + 0x54) = y;
    GVAR(float, psys + 0x58) = z;
}

/* 0x800BC5EC: speed per second -> per tick (+0x80). */
void mb_psys_800bc5ec(gaddr node, float scale)
{
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) < 2) GVAR(float, psys + 0x80) = gfp_mul(scale, gdl_bits_float(PSYS_PER_30TH), 0x800BC628u);
    else mb_psys_SettingPsysAttribute_c05c();
}

/* 0x800BC63C: emitter axis (+0x44). */
void mb_psys_800bc63c(gaddr node, float x, float y, float z)
{
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) >= 2) {
        mb_psys_SettingPsysAttribute_c05c();
        return;
    }
    GVAR(float, psys + 0x44) = x;
    GVAR(float, psys + 0x48) = y;
    GVAR(float, psys + 0x4C) = z;
}

/* 0x800BC688: cone half-angle (+0x40) from degrees: under 1 = 0, from 1 to under 359 radians = x*pi/360 (a full
 * angle on the cone: half of it), otherwise (negative or 359 and over) -1 = no cone. */
void mb_psys_800bc688(gaddr psys, float degrees)
{
    if (gfp_lt(degrees, 0.0f, 0x800BC690u)) {
        GVAR(float, psys + 0x40) = gdl_bits_float(0xBF800000u);
    } else if (gfp_lt(degrees, 1.0f, 0x800BC6A4u)) {
        GVAR(float, psys + 0x40) = 0.0f;
    } else if (gfp_lt(degrees, gdl_bits_float(0x43B38000u), 0x800BC6C4u)) {
        float x = gfp_mul(degrees, gdl_bits_float(0x40490FDBu), 0x800BC6DCu);   /* * pi */
        GVAR(float, psys + 0x40) = gfp_div(x, gdl_bits_float(0x43B40000u), 0x800BC6E8u);   /* / 360 */
    } else {
        GVAR(float, psys + 0x40) = gdl_bits_float(0xBF800000u);
    }
}

/* 0x800BC704 */
void mb_psys_800bc704(gaddr node, float degrees)
{
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) < 2) mb_psys_800bc688(psys, degrees);
    else mb_psys_SettingPsysAttribute_c05c();
}

/* 0x800BC748 MBPsysSetPParm: sets the two phases of one of the five parameters (blue, green, red, alpha, size):
 * value and slope of each, scaled by the table entry and clamped to its limits.  c and d are stack arguments. */
void MBPsysSetPParm(gaddr node, uint32_t index, float a, float b, float c, float d)
{
    gaddr psys = PSYS_OF(node);
    if (STATE(psys) >= 2) {
        mb_psys_SettingPsysAttribute_c05c();
        return;
    }
    if (index >= 5) {
        gdl_call_i4(FN_DEBUG_PRINTF, FN_PSYS_PARM_TOO_BIG_MSG, index, 0, 0);
        return;
    }
    gaddr info = G_PSYS_PARM_TABLE + index * 16;
    float scale = GVAR(float, info), lo = GVAR(float, info + 4), hi = GVAR(float, info + 8);
    const float v[4] = { a, b, c, d };
    /* each value is scaled, compared and stored before the next one is scaled (every FP instruction at its raw PC) */
    static const uint32_t pc_mul[4] = { 0x800BC7A8u, 0x800BC7D8u, 0x800BC808u, 0x800BC838u };
    for (int i = 0; i < 4; i++) {
        float x = gfp_mul(v[i], scale, pc_mul[i]);
        gaddr dst = psys + index * 16 + 0xD8 + i * 4;
        if (gfp_lt(x, lo, pc_mul[i] + (i == 0 ? 0xCu : 8u))) GVAR(float, dst) = lo;
        else if (gfp_lt(hi, x, pc_mul[i] + (i == 0 ? 0x20u : 0x1Cu))) GVAR(float, dst) = hi;
        else GVAR(float, dst) = x;
    }
}

/* 0x800BC870: texture of the system from a texture id (model << 16 | index): the record in that model's array. */
void mb_psys_800bc870(gaddr node, uint32_t texture_id)
{
    gaddr tex = GVAR(uint32_t, G_MB_MODEL_TEXTURES + (texture_id >> 16) * 4) + (texture_id & 0xFFFFu) * 0x50;
    GVAR(uint32_t, PSYS_OF(node) + 0x84) = tex;
}

/* 0x800BC8A8: the same, from a texture name. */
void mb_psys_800bc8a8(gaddr node, gaddr texture_name)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t id = MBOX_FindTextureQuiet(texture_name, 0);
    mb_psys_800bc870(node, (uint32_t)id);
}
