#include "pow10_float.h"
#include "gdl_guest.h"
/* 8011B494: the original table branch is signed and also accepts negative
 * indices. Retain 32-bit address wrap and one rounded single multiply/step. */
float gdl_pow10_float(int32_t exponent)
{
    if(exponent<24) {
        uint32_t bits=GVAR(uint32_t,0x801510D8u+((uint32_t)exponent<<2));
        float result;__builtin_memcpy(&result,&bits,4);return result;
    }
    float result=1.0f;
    do {--exponent;result=result*10.0f;} while(exponent>0);
    return result;
}
