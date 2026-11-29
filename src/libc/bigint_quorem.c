#include "bigint_quorem.h"
#include "bigint_helpers.h"
/* 8011E81C: subtract an estimated quotient times b, then one corrective b. */
static void subtract_product(gaddr a,gaddr b,gaddr last,uint32_t quotient)
{
    uint32_t carry=0,borrow=0;
    do {
        uint32_t word=GVAR(uint32_t,b),av=GVAR(uint32_t,a);
        uint32_t low=(word&0xFFFFu)*quotient+carry;
        uint32_t high=(word>>16)*quotient+(low>>16);
        carry=high>>16;
        low=(av&0xFFFFu)-(low&0xFFFFu)+borrow;
        borrow=(uint32_t)((int32_t)low>>16);
        high=(av>>16)-(high&0xFFFFu)+borrow;
        borrow=(uint32_t)((int32_t)high>>16);
        GVAR(uint16_t,a+2)=(uint16_t)high;
        GVAR(uint16_t,a)=(uint16_t)low;
        b+=4;a+=4;
    } while(b<=last);
}
static void trim_result(gaddr a,gaddr top,uint32_t *count)
{
    if(GVAR(uint32_t,top)!=0)return;
    for(;;) {
        top-=4;
        if(!(a+0x18u<top))break;
        if(GVAR(uint32_t,top)!=0)break;
        --*count;
    }
    GVAR(uint32_t,a+0x10)=*count;
}
uint32_t gdl_bigint_quorem_a(gaddr a,gaddr b)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t count=GVAR(uint32_t,b+0x10);
    if((int32_t)GVAR(uint32_t,a+0x10)<(int32_t)count)return 0;
    --count;
    gaddr top=a+0x18u+(count<<2),last=b+0x18u+(count<<2);
    uint32_t divisor=GVAR(uint32_t,last)+1u;
    if(divisor==0)__builtin_trap();
    uint32_t quotient=GVAR(uint32_t,top)/divisor;
    if(quotient) {
        subtract_product(a+0x18u,b+0x18u,last,quotient);
        trim_result(a,top,&count);
    }
    if(gdl_bigint_cmp_a(a,b)>=0) {
        ++quotient;
        subtract_product(a+0x18u,b+0x18u,last,1u);
        trim_result(a,a+0x18u+(count<<2),&count);
    }
    return quotient;
}
