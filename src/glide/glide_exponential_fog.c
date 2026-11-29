#include "glide_exponential_fog.h"
#include "glide_fog_table.h"
#include "gdl_guest_fp_ops.h"

/* Precise FP (gdl_guest_fp_ops.h): every FP instruction is reported at its raw PC in instruction order; expf
 * (0x80115888) and GlideFogTableIndexToW report their own events.  pc[] holds the PCs of one routine:
 * Exp 0x80106FC4, Exp2 0x801070E8 (which squares the exponent once more). */
enum { PC_MUL_LAST, PC_SQR_LAST, PC_SUB_LAST, PC_DIV_SCALE, PC_MUL, PC_SQR, PC_SUB, PC_MUL_SCALE, PC_LT_ONE,
       PC_LE_ZERO, PC_MUL_255, PC_LE_2_31, PC_TRUNC, PC_SUB_2_31, PC_TRUNC_HIGH, PC_COUNT };
static const uint32_t exp_pcs[PC_COUNT] = {
    0x80107000u, 0u, 0x80107020u, 0x80107038u, 0x80107044u, 0u, 0x80107050u, 0x80107054u, 0x80107058u,
    0x8010706Cu, 0x80107074u, 0x80107078u, 0x80107084u, 0x80107094u, 0x80107098u };
static const uint32_t exp2_pcs[PC_COUNT] = {
    0x80107124u, 0x80107128u, 0x80107148u, 0x80107160u, 0x8010716Cu, 0x80107170u, 0x8010717Cu, 0x80107180u,
    0x80107184u, 0x80107198u, 0x801071A0u, 0x801071A4u, 0x801071B0u, 0x801071C0u, 0x801071C4u };

/* exp(-(density * w)) or exp(-(density * w)^2), the MUL.S (and squaring MUL.S) at the given PCs */
static float fog_exp(float density, int index, int squared, uint32_t mul_pc, uint32_t sqr_pc)
{
    float exponent = gfp_mul(density, GlideFogTableIndexToW(index), mul_pc);
    if (squared) exponent = gfp_mul(exponent, exponent, sqr_pc);
    return gdl_call_f1(0x80115888u, gfp_neg(exponent));        /* NEG.S in the delay slot */
}

static uint32_t generate_exponential_fog(gaddr table, float density, int squared, const uint32_t *pc)
{
    gdl_guest_frame(0x50);
    const float two31 = 2147483648.0f;
    float last = gfp_sub(1.0f, fog_exp(density, 63, squared, pc[PC_MUL_LAST], pc[PC_SQR_LAST]), pc[PC_SUB_LAST]);
    float scale = gfp_div(1.0f, last, pc[PC_DIV_SCALE]);
    for (int i = 0; i < 64; ++i) {
        float amount = gfp_sub(1.0f, fog_exp(density, i, squared, pc[PC_MUL], pc[PC_SQR]), pc[PC_SUB]);
        amount = gfp_mul(amount, scale, pc[PC_MUL_SCALE]);
        if (gfp_lt(1.0f, amount, pc[PC_LT_ONE])) amount = 1.0f;
        else if (!gfp_le(0.0f, amount, pc[PC_LE_ZERO])) amount = 0.0f;
        amount = gfp_mul(amount, 255.0f, pc[PC_MUL_255]);
        uint32_t value;
        if (gfp_le(two31, amount, pc[PC_LE_2_31]))              /* never: the clamp keeps amount in [0, 255] */
            value = (uint32_t)gfp_trunc_w(gfp_sub(amount, two31, pc[PC_SUB_2_31]), pc[PC_TRUNC_HIGH]) | 0x80000000u;
        else
            value = (uint32_t)gfp_trunc_w(amount, pc[PC_TRUNC]);
        GVAR(uint8_t, table + (unsigned)i) = (uint8_t)value;
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x80106FC4 and 0x801070E8. Both tables normalize against the last entry. */
uint32_t GlideFogGenerateExp(gaddr table, float density)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    return generate_exponential_fog(table, density, 0, exp_pcs);
}
uint32_t GlideFogGenerateExp2(gaddr table, float density)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    return generate_exponential_fog(table, density, 1, exp2_pcs);
}
