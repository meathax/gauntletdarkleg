#include "div_pair_guest.h"
/* 8011E30C: signed division after the original wrapped abs helper. */
gaddr gdl_div_pair_guest(gaddr output,uint32_t numerator,uint32_t denominator)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t quotient,remainder;
    if(denominator){
        int32_t a=(int32_t)gdl_call_i4(0x80117AECu,numerator,0,0,0);
        int32_t b=(int32_t)gdl_call_i4(0x80117AECu,denominator,0,0,0);
        quotient=(uint32_t)((int64_t)a/b);
        a=(int32_t)gdl_call_i4(0x80117AECu,numerator,0,0,0);
        b=(int32_t)gdl_call_i4(0x80117AECu,denominator,0,0,0);
        remainder=(uint32_t)((int64_t)a%b);
        if(((int32_t)numerator<0 && (int32_t)denominator>0)||((int32_t)numerator>=0 && (int32_t)denominator<0))quotient=0u-quotient;
        if((int32_t)numerator<0)remainder=0u-remainder;
    }else{
        quotient=(int32_t)numerator<0?0x80000000u:0x7FFFFFFFu;remainder=0;
    }
    GVAR(uint32_t,output)=quotient;GVAR(uint32_t,output+4)=remainder;return output;
}
