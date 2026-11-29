#include "bigint_to_float.h"
#include "bigint_helpers.h"
/* Both linked variants construct the same 64-bit pattern. The original
 * single variant loads only its low word into f0; retain that distinction. */
static uint64_t bigint_bits(gaddr input,gaddr exponent,int second,uint64_t *a2_output)
{
    gaddr first=input+0x18u;
    gaddr cursor=first+(GVAR(uint32_t,input+0x10u)<<2)-4u;
    uint32_t top=GVAR(uint32_t,cursor);
    uint32_t leading=second?gdl_hi0bits_b(top):gdl_hi0bits_a(top);
    GVAR(uint32_t,exponent)=32u-leading;
    uint32_t high,low;
    if(leading<11) {
        high=0x3FF00000u|(top>>(11-leading));
        uint32_t next=first<cursor?GVAR(uint32_t,cursor-4u):0;
        low=(top<<(leading+21))|(next>>(11-leading));
    } else {
        uint32_t next=0;
        if(first<cursor){cursor-=4;next=GVAR(uint32_t,cursor);}
        if(a2_output)*a2_output=(uint64_t)(int64_t)(int32_t)next;
        unsigned shift=leading-11;
        if(shift) {
            high=0x3FF00000u|(top<<shift)|(next>>(32-shift));
            uint32_t third=first<cursor?GVAR(uint32_t,cursor-4u):0;
            low=(next<<shift)|(third>>(32-shift));
        } else {high=0x3FF00000u|top;low=next;}
    }
    return ((uint64_t)high<<32)|low;
}
float gdl_bigint_to_float_word(gaddr input,gaddr exponent)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t saved[5];
    for(unsigned k=0;k<4u;++k)saved[k]=(uint32_t)gdl_guest_gpr_read64(16u+k);
    saved[4]=(uint32_t)gdl_guest_gpr_read64(31u);
    gaddr frame=gdl_guest_frame(0x30u);
    GVAR(uint32_t,frame+0x18u)=saved[0];
    GVAR(uint32_t,frame+0x1Cu)=saved[1];
    GVAR(uint32_t,frame+0x20u)=saved[2];
    GVAR(uint32_t,frame+0x24u)=saved[3];
    GVAR(uint32_t,frame+0x28u)=saved[4];
    uint64_t a2=gdl_guest_gpr_read64(6u),a3=gdl_guest_gpr_read64(7u);
    uint64_t packed=bigint_bits(input,exponent,0,&a2);
    uint32_t bits=(uint32_t)packed;float result;
    GVAR(uint32_t,frame+0x10u)=bits;
    GVAR(uint32_t,frame+0x14u)=(uint32_t)(packed>>32);
    gdl_guest_gpr_out_set(6u,a2);
    gdl_guest_gpr_out_set(7u,a3);
    for(unsigned k=0;k<4u;++k)
        gdl_guest_gpr_out_set(16u+k,(uint64_t)(int64_t)(int32_t)saved[k]);
    gdl_guest_gpr_out_set(29u,(uint64_t)(int64_t)(int32_t)(frame+0x30u));
    gdl_guest_gpr_out_set(31u,(uint64_t)(int64_t)(int32_t)saved[4]);
    gdl_guest_frame_release();
    __builtin_memcpy(&result,&bits,4);return result;
}
double gdl_bigint_to_double(gaddr input,gaddr exponent)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint64_t bits=bigint_bits(input,exponent,1,0);double result;
    __builtin_memcpy(&result,&bits,8);return result;
}
