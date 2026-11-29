#include "bigint_digits.h"
#include "bigint_alloc.h"
#include "bigint_multadd.h"
static gaddr digits(gaddr reent,gaddr text,int32_t before,int32_t total,uint32_t initial,int variant)
{
    int32_t groups=(int32_t)((uint32_t)total+8u)/9;
    uint32_t capacity=1,k=0;
    while((int32_t)capacity<groups){capacity<<=1;++k;}
    gaddr block=variant?gdl_balloc_b(reent,k):gdl_balloc_a(reent,k);
    GVAR(uint32_t,block+0x18)=initial;
    GVAR(uint32_t,block+0x10)=1;
    int32_t i=9;
    if(before>=10) {
        text+=9;
        do {
            uint32_t digit=(uint32_t)(int32_t)GVAR(int8_t,text++)-0x30u;
            block=variant?gdl_multadd_b(reent,block,10,digit):gdl_multadd_a(reent,block,10,digit);
            ++i;
        } while(i<before);
        ++text;
    } else text+=10;
    while(i<total) {
        uint32_t digit=(uint32_t)(int32_t)GVAR(int8_t,text++)-0x30u;
        block=variant?gdl_multadd_b(reent,block,10,digit):gdl_multadd_a(reent,block,10,digit);
        ++i;
    }
    return block;
}
gaddr gdl_s2b_a(gaddr r,gaddr s,int32_t b,int32_t n,uint32_t y){ GDL_SAVED_OWN(0x001F0000u);return digits(r,s,b,n,y,0);}
gaddr gdl_s2b_b(gaddr r,gaddr s,int32_t b,int32_t n,uint32_t y){ GDL_SAVED_OWN(0x001F0000u);return digits(r,s,b,n,y,1);}
