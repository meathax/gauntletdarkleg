#include "bigint_multadd.h"
#include "bigint_alloc.h"
/* Preserve the original pair of wrapping 32-bit halfword products. */
static gaddr multadd(gaddr reent,gaddr block,uint32_t multiplier,uint32_t carry,int variant)
{
    uint32_t words=GVAR(uint32_t,block+0x10),i=0;
    do {
        gaddr p=block+0x18+4*i;
        uint32_t word=GVAR(uint32_t,p);
        uint32_t low=(word&0xFFFFu)*multiplier+carry;
        uint32_t high=(word>>16)*multiplier+(low>>16);
        GVAR(uint32_t,p)=(high<<16)+(low&0xFFFFu);
        carry=high>>16;
        ++i;
    } while((int32_t)i<(int32_t)words);
    if(carry) {
        if((int32_t)words>=GVAR(int32_t,block+8)) {
            uint32_t k=GVAR(uint32_t,block+4)+1;
            gaddr next=variant?gdl_balloc_b(reent,k):gdl_balloc_a(reent,k);
            gdl_call_i4(0x800CD7F4u,next+0xC,block+0xC,(GVAR(uint32_t,block+0x10)<<2)+8,0);
            gdl_call_i4(variant?0x8011FC98u:0x8011A6D4u,reent,block,0,0);
            block=next;
        }
        GVAR(uint32_t,block+0x18+(words<<2))=carry;
        GVAR(uint32_t,block+0x10)=words+1;
    }
    return block;
}
gaddr gdl_multadd_a(gaddr r,gaddr b,uint32_t m,uint32_t c){ GDL_SAVED_OWN(0x001F0000u);return multadd(r,b,m,c,0);}
gaddr gdl_multadd_b(gaddr r,gaddr b,uint32_t m,uint32_t c){ GDL_SAVED_OWN(0x001F0000u);return multadd(r,b,m,c,1);}
