#include "bigint_helpers.h"
/* The linked single/double conversion libraries contain identical copies. */
static uint32_t leading_zero_bits(uint32_t value)
{
    if(value==0) return 32;
    uint32_t count=0;
    while((value & 0x80000000u)==0) { value<<=1; count++; }
    return count;
}
uint32_t gdl_hi0bits_a(uint32_t value){return leading_zero_bits(value);}
uint32_t gdl_hi0bits_b(uint32_t value){return leading_zero_bits(value);}
static int32_t compare_bigints(gaddr a,gaddr b)
{
    uint32_t words_a=GVAR(uint32_t,a+0x10),words_b=GVAR(uint32_t,b+0x10);
    uint32_t difference=words_a-words_b;
    if(difference) return (int32_t)difference;
    gaddr first=a+0x18;
    gaddr pa=first+(words_b<<2)-4u,pb=b+0x18+(words_b<<2)-4u;
    /* The original performs a read before testing the lower bound. This
     * intentionally preserves its header-word comparison for zero counts. */
    for(;;) {
        uint32_t va=GVAR(uint32_t,pa),vb=GVAR(uint32_t,pb);
        if(va!=vb) return va<vb ? -1 : 1;
        if(!(first<pa)) return 0;
        pa-=4;pb-=4;
    }
}
int32_t gdl_bigint_cmp_a(gaddr a,gaddr b){return compare_bigints(a,b);}
int32_t gdl_bigint_cmp_b(gaddr a,gaddr b){return compare_bigints(a,b);}
