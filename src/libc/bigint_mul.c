#include "bigint_mul.h"
#include "bigint_alloc.h"
#include "gdl_guest.h"
static gaddr multiply_bigints(gaddr reent,gaddr a,gaddr b,int variant)
{
    if(GVAR(int32_t,a+0x10)<GVAR(int32_t,b+0x10)){gaddr tmp=a;a=b;b=tmp;}
    uint32_t na=GVAR(uint32_t,a+0x10),nb=GVAR(uint32_t,b+0x10),words=na+nb;
    uint32_t k=GVAR(uint32_t,a+4);
    if(GVAR(int32_t,a+8)<(int32_t)words)++k;
    gaddr result=variant?gdl_balloc_b(reent,k):gdl_balloc_a(reent,k);
    /* The clear loop: the first SW is at +0x84 of the routine, the others are the BNE-likely delay slot at +0x94
       (8011AB34 / 8011AB44, variant b 801200F8 / 80120108).  A null result faults there as in the original. */
    const gaddr entry=variant?0x80120074u:0x8011AAB0u;
    for(uint32_t i=0;i<words;++i)
        gdl_guest_store32_checked(entry+(i?0x94u:0x84u),result+0x18+4*i,0u);
    /* The original accumulates low and high halfwords separately. Each
       product plus destination plus carry fits exactly in uint32_t. */
    for(uint32_t j=0;j<2*nb;++j){
        uint32_t factor=GVAR(uint16_t,b+0x18+2*j);
        if(!factor)continue;
        uint32_t carry=0;
        for(uint32_t i=0;i<2*na;++i){
            gaddr dst=result+0x18+2*(i+j);
            uint32_t sum=GVAR(uint16_t,a+0x18+2*i)*factor+GVAR(uint16_t,dst)+carry;
            GVAR(uint16_t,dst)=(uint16_t)sum;
            carry=sum>>16;
        }
        GVAR(uint16_t,result+0x18+2*(2*na+j))=(uint16_t)carry;
    }
    while((int32_t)words>0&&!GVAR(uint32_t,result+0x14+4*words))--words;
    GVAR(uint32_t,result+0x10)=words;
    return result;
}
gaddr gdl_bigint_mul_a(gaddr r,gaddr a,gaddr b){ GDL_SAVED_OWN(0x001F0000u);return multiply_bigints(r,a,b,0);}
gaddr gdl_bigint_mul_b(gaddr r,gaddr a,gaddr b){ GDL_SAVED_OWN(0x001F0000u);return multiply_bigints(r,a,b,1);}
