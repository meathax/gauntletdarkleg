#include "ulp_double.h"
#include <stdint.h>
/* 80120688: build the original exponent-derived spacing bit pattern. All
 * inputs are bit-inspected, including zero, subnormals, infinity and NaNs. */
double gdl_ulp_double(double value)
{
    uint64_t bits;
    __builtin_memcpy(&bits,&value,8);
    int32_t exponent_delta=(int32_t)(((uint32_t)(bits>>32)&0x7FF00000u)-0x03400000u);
    uint32_t high=0,low=0;
    if(exponent_delta>0) high=(uint32_t)exponent_delta;
    else {
        unsigned shift=(unsigned)(-exponent_delta)>>20;
        if(shift<20) high=0x00080000u>>shift;
        else {shift-=20;low=shift<31?1u<<(31-shift):1u;}
    }
    bits=((uint64_t)high<<32)|low;
    __builtin_memcpy(&value,&bits,8);
    return value;
}
