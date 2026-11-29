#include "bigint_diff.h"
#include "bigint_alloc.h"
#include "bigint_helpers.h"
static gaddr bigint_difference(gaddr reent,gaddr a,gaddr b,int variant)
{
    /* stores into a fresh result are the original's SW (8011AF48 / variant b 8012050C + offset): a null result faults */
    const gaddr entry=variant?0x8012050Cu:0x8011AF48u;
    int32_t order=variant?gdl_bigint_cmp_b(a,b):gdl_bigint_cmp_a(a,b);
    if(!order){
        gaddr result=variant?gdl_balloc_b(reent,0):gdl_balloc_a(reent,0);
        gdl_guest_store32_checked(entry+0x4Cu,result+0x10,1u);
        gdl_guest_store32_checked(entry+0x54u,result+0x18,0u);
        return result;
    }
    uint32_t sign=0;
    if(order<0){gaddr temp=a;a=b;b=temp;sign=1;}
    uint32_t k=GVAR(uint32_t,a+4);
    gaddr result=variant?gdl_balloc_b(reent,k):gdl_balloc_a(reent,k);
    gdl_guest_store32_checked(entry+0x90u,result+0xCu,sign);
    uint32_t words=GVAR(uint32_t,a+0x10);
    gaddr pa=a+0x18,pb=b+0x18,dst=result+0x18;
    gaddr ea=pa+(words<<2),eb=pb+(GVAR(uint32_t,b+0x10)<<2);
    uint32_t borrow=0;
    do {
        uint32_t x=GVAR(uint32_t,pa),y=GVAR(uint32_t,pb);pa+=4;pb+=4;
        uint32_t low=(x&0xFFFFu)-(y&0xFFFFu)+borrow;
        uint32_t high=(x>>16)-(y>>16)+(uint32_t)((int32_t)low>>16);
        borrow=(uint32_t)((int32_t)high>>16);
        GVAR(uint16_t,dst+2)=(uint16_t)high;
        GVAR(uint16_t,dst)=(uint16_t)low;dst+=4;
    }while(pb<eb);
    while(pa<ea){
        uint32_t x=GVAR(uint32_t,pa);pa+=4;
        uint32_t low=(x&0xFFFFu)+borrow;
        uint32_t high=(x>>16)+(uint32_t)((int32_t)low>>16);
        borrow=(uint32_t)((int32_t)high>>16);
        GVAR(uint16_t,dst+2)=(uint16_t)high;
        GVAR(uint16_t,dst)=(uint16_t)low;dst+=4;
    }
    dst-=4;
    while(!GVAR(uint32_t,dst)){dst-=4;--words;}
    GVAR(uint32_t,result+0x10)=words;
    return result;
}
gaddr gdl_bigint_diff_a(gaddr r,gaddr a,gaddr b){ GDL_SAVED_OWN(0x000F0000u);return bigint_difference(r,a,b,0);}
gaddr gdl_bigint_diff_b(gaddr r,gaddr a,gaddr b){ GDL_SAVED_OWN(0x000F0000u);return bigint_difference(r,a,b,1);}
