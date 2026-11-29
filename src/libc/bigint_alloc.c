#include "bigint_alloc.h"
static gaddr allocate_bigint(gaddr reent,uint32_t k)
{
    if(!GVAR(gaddr,reent+0x70)) {
        gaddr table=gdl_call_i4(0x80117C38u,reent,4,16,0);
        GVAR(gaddr,reent+0x70)=table;
        if(!table) return 0;
    }
    gaddr table=GVAR(gaddr,reent+0x70),slot=table+(k<<2);
    gaddr block=GVAR(gaddr,slot);
    if(block) GVAR(gaddr,slot)=GVAR(gaddr,block);
    else {
        uint32_t capacity=1u<<(k&31u);
        block=gdl_call_i4(0x80117C38u,reent,capacity+0x1Bu,4,0);
        if(!block) return 0;
        GVAR(uint32_t,block+4)=k;
        GVAR(uint32_t,block+8)=capacity;
        table=GVAR(gaddr,reent+0x70);
        GVAR(gaddr,block+0x14)=GVAR(gaddr,table+0x3C);
        GVAR(gaddr,table+0x3C)=block;
    }
    GVAR(uint32_t,block+0x10)=0;
    GVAR(uint32_t,block+0xC)=0;
    return block;
}
gaddr gdl_balloc_a(gaddr reent,uint32_t k){ GDL_SAVED_OWN(0x00070000u);return allocate_bigint(reent,k);}
gaddr gdl_balloc_b(gaddr reent,uint32_t k){ GDL_SAVED_OWN(0x00070000u);return allocate_bigint(reent,k);}
static uint32_t remove_low_zero_bits(gaddr word)
{
    uint32_t value=GVAR(uint32_t,word);
    if(!value) return 32;
    uint32_t count=0;
    while((value&1u)==0) { value>>=1;count++; }
    if(count) GVAR(uint32_t,word)=value;
    return count;
}
uint32_t gdl_lo0bits_a(gaddr word){return remove_low_zero_bits(word);}
uint32_t gdl_lo0bits_b(gaddr word){return remove_low_zero_bits(word);}
