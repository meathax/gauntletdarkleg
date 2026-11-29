#include "bigint_shift.h"
#include "bigint_alloc.h"
static gaddr shift_bigint(gaddr reent,gaddr old,int32_t shift,int variant)
{
    int32_t padding=shift>>5;
    uint32_t size=(uint32_t)padding+GVAR(uint32_t,old+0x10)+1;
    uint32_t k=GVAR(uint32_t,old+4),capacity=GVAR(uint32_t,old+8);
    while((int32_t)capacity<(int32_t)size){capacity<<=1;++k;}
    gaddr result=variant?gdl_balloc_b(reent,k):gdl_balloc_a(reent,k);
    /* Every store into the result is the original's SW (offsets from the routine: 8011ADA8 / variant b 8012036C), so a
       null result faults at the same instruction. */
    const gaddr entry=variant?0x8012036Cu:0x8011ADA8u;
    gaddr dst=result+0x18;
    for(int32_t i=0;i<padding;++i){gdl_guest_store32_checked(entry+0x74u,dst,0u);dst+=4;}
    gaddr src=old+0x18,end=src+(GVAR(uint32_t,old+0x10)<<2);
    uint32_t bits=(uint32_t)shift&31u;
    if(bits) {
        uint32_t carry=0;
        do {
            gdl_guest_store32_checked(entry+0xB8u,dst,(GVAR(uint32_t,src)<<bits)|carry);
            carry=GVAR(uint32_t,src)>>(32-bits);
            src+=4;dst+=4;
        } while(src<end);
        /* The original delay slot stores the carry even when it is zero. */
        gdl_guest_store32_checked(entry+0xD8u,dst,carry);
        if(carry)++size;
    } else {
        do {gdl_guest_store32_checked(entry+0xECu,dst,GVAR(uint32_t,src));src+=4;dst+=4;}while(src<end);
    }
    gdl_guest_store32_checked(entry+0x10Cu,result+0x10,size-1);
    gdl_call_i4(variant?0x8011FC98u:0x8011A6D4u,reent,old,0,0);
    return result;
}
gaddr gdl_lshift_a(gaddr r,gaddr b,int32_t s){ GDL_SAVED_OWN(0x003F0000u);return shift_bigint(r,b,s,0);}
gaddr gdl_lshift_b(gaddr r,gaddr b,int32_t s){ GDL_SAVED_OWN(0x003F0000u);return shift_bigint(r,b,s,1);}
