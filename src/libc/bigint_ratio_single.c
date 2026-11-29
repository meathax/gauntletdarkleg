#include "bigint_ratio_single.h"
#include "gdl_fp.h"
#include <xmmintrin.h>

static uint64_t ratio_word(uint32_t x) { return (uint64_t)(int64_t)(int32_t)x; }

/* Keep the division out of line, as in the reference interpreter, so that
 * the captured host exception flags belong to this exact instruction. */
__attribute__((noinline)) static float ratio_divide(float a, float b) { return a / b; }

void gdl_bigint_ratio_single(uint64_t numerator, uint64_t denominator,
                             uint32_t *f0_bits, uint32_t *f1_bits)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint64_t entry_s0=gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1=gdl_guest_gpr_read64(17u);
    const uint64_t entry_s2=gdl_guest_gpr_read64(18u);
    const uint64_t entry_s3=gdl_guest_gpr_read64(19u);
    const uint64_t entry_ra=gdl_guest_gpr_read64(31u);
    gaddr frame=gdl_guest_frame(0x30u);
    GVAR(uint32_t,frame+0x20u)=(uint32_t)entry_s0;
    GVAR(uint32_t,frame+0x24u)=(uint32_t)entry_s1;
    GVAR(uint32_t,frame+0x28u)=(uint32_t)entry_ra;

    gdl_guest_regs child={0};
    child.a64_mask=15u;child.capture_a64=1u;
    for(unsigned k=0;k<4u;++k)child.a64[k]=gdl_guest_gpr_read64(4u+k);
    child.a64[0]=numerator;child.a64[1]=ratio_word(frame+0x10u);
    child.use_s0_64=1u;child.s0_64=numerator;
    child.use_s1_64=1u;child.s1_64=denominator;
    child.use_s2_64=1u;child.s2_64=entry_s2;
    child.use_s3_64=1u;child.s3_64=entry_s3;
    gdl_guest_call_at(0x8011B14Cu,&child,gdl_guest_entry_r2(),0x8011B414u,frame);
    GVAR(uint32_t,frame+0x18u)=child.f0; // Second JAL's delay-slot store.
    child.a64[0]=child.s1_64;child.a64[1]=ratio_word(frame+0x14u);
    gdl_guest_call_at(0x8011B14Cu,&child,child.v0_64,0x8011B424u,frame);
    GVAR(uint32_t,frame+0x1Cu)=child.f0;

    uint32_t exponent_den=GVAR(uint32_t,frame+0x14u);
    uint32_t difference=GVAR(uint32_t,frame+0x10u)-exponent_den;
    difference+=(GVAR(uint32_t,(gaddr)child.s0_64+0x10u)-
                 GVAR(uint32_t,(gaddr)child.s1_64+0x10u))<<5;
    uint32_t adjustment=difference<<20;
    gaddr selected=(int32_t)difference>0?frame+0x18u:frame+0x1Cu;
    uint32_t changed=GVAR(uint32_t,selected+4u);
    changed=(int32_t)difference>0?changed+adjustment:changed-adjustment;
    /* Literal original behavior: the positive path changes denominator bits;
     * the other path changes saved S0. This is not mathematical rescaling. */
    GVAR(uint32_t,selected+4u)=changed;
    *f1_bits=GVAR(uint32_t,frame+0x18u);
    *f0_bits=GVAR(uint32_t,frame+0x1Cu);

    gdl_guest_gpr_out_set(2u,ratio_word(selected));
    gdl_guest_gpr_out_set(3u,ratio_word(changed));
    gdl_guest_gpr_out_set(4u,ratio_word(adjustment));
    gdl_guest_gpr_out_set(5u,ratio_word(exponent_den));
    gdl_guest_gpr_out_set(6u,child.a64[2]);
    gdl_guest_gpr_out_set(7u,child.a64[3]);
    gdl_guest_gpr_out_set(16u,child.s0_64);
    gdl_guest_gpr_out_set(17u,child.s1_64);
    gdl_guest_gpr_out_set(18u,child.s2_64);
    gdl_guest_gpr_out_set(19u,child.s3_64);
    gdl_guest_gpr_out_set(29u,ratio_word(frame));
    gdl_guest_gpr_out_set(31u,ratio_word(0x8011B424u));
    float a,b,result;
    __builtin_memcpy(&a,f1_bits,4u);__builtin_memcpy(&b,f0_bits,4u);
    unsigned before=_mm_getcsr();_mm_setcsr(before&~0x3Du);
    result=ratio_divide(a,b);
    unsigned flags=_mm_getcsr()&0x3Du;
    _mm_setcsr(before|flags);
    uint32_t causes=0u;
    if(flags&0x01u)causes|=GDL_FP_INVALID;
    if(flags&0x04u)causes|=GDL_FP_DIVZERO;
    if(flags&0x08u)causes|=GDL_FP_OVERFLOW;
    if(flags&0x10u)causes|=GDL_FP_UNDERFLOW;
    if(flags&0x20u)causes|=GDL_FP_INEXACT;
    gdl_guest_fp_instruction(causes,0x8011B47Cu);
    __builtin_memcpy(f0_bits,&result,4u);
    gdl_guest_gpr_out_set(16u,ratio_word(GVAR(uint32_t,frame+0x20u)));
    gdl_guest_gpr_out_set(17u,ratio_word(GVAR(uint32_t,frame+0x24u)));
    gdl_guest_gpr_out_set(29u,ratio_word(frame+0x30u));
    gdl_guest_gpr_out_set(31u,ratio_word(GVAR(uint32_t,frame+0x28u)));
    gdl_guest_frame_release();
}
