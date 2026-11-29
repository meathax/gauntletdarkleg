#include "glide_fog_table.h"
#include "gdl_guest_fp_ops.h"

/* Precise FP (gdl_guest_fp_ops.h): the game runs with the V/Z/O/U traps enabled, so every FP instruction of the
 * original is reported at its raw PC in instruction order; the libm children (powf 0x8011654C, expf 0x80115888)
 * are guest code and report their own events. */

/* 0x80106F68. Each group of four fog entries spans a power of two: 2^((index >> 2) + 3) / (8 - (index & 3)). */
float GlideFogTableIndexToW(int32_t index)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    float exponent = gfp_cvt_s_w(index >> 2, 0x80106F84u);
    exponent = gfp_add(exponent, 3.0f, 0x80106F98u);          /* in the delay slot of the powf call */
    float numerator = gdl_call_f2(0x8011654Cu, 2.0f, exponent);
    float denominator = gfp_cvt_s_w(8 - (index & 3), 0x80106FACu);
    float w = gfp_div(numerator, denominator, 0x80106FB0u);
    gdl_guest_frame_release();
    return w;
}

/* 0x80107214. The unsigned-byte conversion follows clamping to [0, 1]. */
uint32_t GlideFogGenerateLinear(gaddr table, float start, float end)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gdl_guest_frame(0x58);
    const float max_w = gdl_bits_float(0x477fff00u);           /* 65535.0 */
    const float two31 = 2147483648.0f;

    for (unsigned i = 0; i < 64; ++i) {
        float w = GlideFogTableIndexToW((int32_t)i);
        if (!gfp_le(w, max_w, 0x80107288u)) w = max_w;          /* C.LE.S + MOVF.S */
        float fog = gfp_sub(w, start, 0x80107290u);
        float range = gfp_sub(end, start, 0x80107294u);
        fog = gfp_div(fog, range, 0x80107298u);
        if (gfp_lt(1.0f, fog, 0x8010729Cu)) fog = 1.0f;
        else if (!gfp_le(0.0f, fog, 0x801072B0u)) fog = 0.0f;
        fog = gfp_mul(fog, 255.0f, 0x801072B8u);
        uint32_t value;
        if (gfp_le(two31, fog, 0x801072BCu))                     /* never: the clamp keeps fog in [0, 255] */
            value = (uint32_t)gfp_trunc_w(gfp_sub(fog, two31, 0x801072D8u), 0x801072DCu) | 0x80000000u;
        else
            value = (uint32_t)gfp_trunc_w(fog, 0x801072C8u);
        GVAR(uint8_t, table + i) = (uint8_t)value;
    }
    gdl_guest_frame_release();
    return 0;
}
