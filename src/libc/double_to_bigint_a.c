#include "double_to_bigint_a.h"
#include "bigint_alloc.h"
#include "bigint_helpers.h"
/* 8011E6A4: decode the raw double representation without FP arithmetic. */
gaddr gdl_double_to_bigint_a(gaddr reent,uint32_t low,uint32_t high,gaddr exponent_out,gaddr bits_out)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x38);
    GVAR(uint32_t,frame+0x40)=low;
    GVAR(uint32_t,frame+0x44)=high;
    gaddr block=gdl_balloc_a(reent,1);
    high=GVAR(uint32_t,frame+0x44);
    uint32_t mantissa=high&0xFFFFFu, exponent=(high&0x7FFFFFFFu)>>20;
    GVAR(uint32_t,frame+0x14)=mantissa;
    GVAR(uint32_t,frame+0x44)=high&0x7FFFFFFFu;
    if(exponent) GVAR(uint32_t,frame+0x14)=mantissa|0x100000u;
    low=GVAR(uint32_t,frame+0x40);
    GVAR(uint32_t,frame+0x10)=low;
    uint32_t shift,count;
    if(low){
        shift=gdl_lo0bits_a(frame+0x10);
        if(shift){
            mantissa=GVAR(uint32_t,frame+0x14);
            GVAR(uint32_t,block+0x18)=GVAR(uint32_t,frame+0x10)|(mantissa<<(32-shift));
            GVAR(uint32_t,frame+0x14)=mantissa>>shift;
        }else GVAR(uint32_t,block+0x18)=GVAR(uint32_t,frame+0x10);
        mantissa=GVAR(uint32_t,frame+0x14);
        GVAR(uint32_t,block+0x1C)=mantissa;
        count=mantissa?2:1;
        GVAR(uint32_t,block+0x10)=count;
    }else{
        shift=gdl_lo0bits_a(frame+0x14)+32;
        mantissa=GVAR(uint32_t,frame+0x14);
        count=1;
        GVAR(uint32_t,block+0x10)=count;
        GVAR(uint32_t,block+0x18)=mantissa;
    }
    if(exponent){
        GVAR(uint32_t,exponent_out)=exponent+shift-1075u;
        GVAR(uint32_t,bits_out)=53u-shift;
    }else{
        GVAR(uint32_t,exponent_out)=shift-1074u;
        uint32_t last=GVAR(uint32_t,block+0x18+4*count-4);
        GVAR(uint32_t,bits_out)=32*count-gdl_hi0bits_a(last);
    }
    gdl_guest_frame_release();
    return block;
}
