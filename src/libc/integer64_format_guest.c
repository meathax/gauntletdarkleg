#include "gdl_guest.h"
/* Private candidate: 0x80117C90, full 696-byte body through 0x80117F48.
 * The original writes backward into the last 127 bytes and returns the first
 * digit. Signed formats emit the magnitude only; sign handling is the caller's.
 */
gaddr gdl_integer64_format_guest(gaddr buffer,uint32_t unused,uint32_t low,
                                uint32_t high,uint32_t format)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    (void)unused;
    GVAR(uint8_t,buffer+127u)=0;
    int32_t index=126;
    int8_t spec=(int8_t)format;
    uint64_t number=((uint64_t)high<<32)|low;
    uint32_t radix;gaddr digits=0x80150E48u;
    switch(spec) {
    case 'd':case 'i':
        radix=10;
        if(high&0x80000000u)number=UINT64_C(0)-number;
        break;
    case 'u':radix=10;break;
    case 'o':radix=8;break;
    case 'X':digits=0x80150E60u; /* fall through */
    case 'x':radix=16;break;
    default:return buffer+127u;
    }
    do {
        uint32_t digit=(uint32_t)(number%radix);
        GVAR(uint8_t,buffer+(uint32_t)index)=GVAR(uint8_t,digits+digit);
        --index;number/=radix;
    }while(number && index>=0);
    return buffer+(uint32_t)(index+1);
}
