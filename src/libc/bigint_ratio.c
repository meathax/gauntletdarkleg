#include "bigint_ratio.h"
#include "bigint_to_float.h"
#include "fp_div_causes.h"
/* 801209BC: adjust the normalized mantissas using their limb-count and
 * leading-bit difference before the original single double division. */
double gdl_bigint_ratio(gaddr numerator,gaddr denominator)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x38);
    double a=gdl_bigint_to_double(numerator,frame+0x10);
    double b=gdl_bigint_to_double(denominator,frame+0x14);
    uint64_t abits,bbits;
    __builtin_memcpy(&abits,&a,8);__builtin_memcpy(&bbits,&b,8);
    uint32_t difference=GVAR(uint32_t,frame+0x10)-GVAR(uint32_t,frame+0x14);
    difference+=(GVAR(uint32_t,numerator+0x10)-GVAR(uint32_t,denominator+0x10))<<5;
    uint32_t adjustment=difference<<20;
    if((int32_t)difference>0) abits=(abits&0xFFFFFFFFull)|((uint64_t)((uint32_t)(abits>>32)+adjustment)<<32);
    else bbits=(bbits&0xFFFFFFFFull)|((uint64_t)((uint32_t)(bbits>>32)-adjustment)<<32);
    __builtin_memcpy(&a,&abits,8);__builtin_memcpy(&b,&bbits,8);
    double result=a/b;
    /* the DIV.D at 0x80120A44 is a precise FP instruction (strtod reports it through this routine in the decompiled-callee pass) */
    gdl_guest_fp_instruction(fpd_div_causes(a,b,result),0x80120A44u);
    gdl_guest_frame_release();
    return result;
}
