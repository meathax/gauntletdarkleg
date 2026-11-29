#include "ulp_single_guest.h"
#include "gdl_guest.h"
/* 8011B0C4: this original single-precision variant still reads the upper
 * double word from caller home-space BEFORE spilling f12. Preserve that
 * observed stack dependency rather than replacing it with a standard ulpf. */
float gdl_ulp_single_guest(float value)
{
    gaddr frame=gdl_guest_frame(8);
    uint32_t input_bits;
    __builtin_memcpy(&input_bits,&value,4);
    uint32_t upper=GVAR(uint32_t,frame+12);
    GVAR(uint32_t,frame+8)=input_bits;
    int32_t delta=(int32_t)((upper&0x7FF00000u)-0x03400000u);
    uint32_t low=0;
    if(delta<=0) {
        unsigned shift=(unsigned)(-delta)>>20;
        if(shift>=20) {shift-=20;low=shift<31?1u<<(31-shift):1u;}
    }
    gdl_guest_frame_release();
    __builtin_memcpy(&value,&low,4);
    return value;
}
