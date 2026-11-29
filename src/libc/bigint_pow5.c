#include "bigint_pow5.h"
#include "bigint_multadd.h"
#include "bigint_mul.h"
#include "adapters.h"
static gaddr multiply_power5(gaddr reent,gaddr block,int32_t exponent,int variant)
{
    uint32_t low=(uint32_t)exponent&3u;
    if(low){
        gaddr table=variant?0x80151EF0u:0x801510CCu;
        uint32_t factor=GVAR(uint32_t,table+4*(low-1));
        block=variant?gdl_multadd_b(reent,block,factor,0):gdl_multadd_a(reent,block,factor,0);
    }
    exponent>>=2;
    if(!exponent)return block;
    gaddr power=GVAR(gaddr,reent+0x6C);
    if(!power){
        power=variant?gdl_i2b_b(reent,625):gdl_i2b_a(reent,625);
        GVAR(gaddr,reent+0x6C)=power;GVAR(gaddr,power)=0;
    }
    for(;;){
        if(exponent&1){
            gaddr next=variant?gdl_bigint_mul_b(reent,block,power):gdl_bigint_mul_a(reent,block,power);
            gdl_call_i4(variant?0x8011FC98u:0x8011A6D4u,reent,block,0,0);
            block=next;
        }
        exponent>>=1;
        if(!exponent)return block;
        gaddr next=GVAR(gaddr,power);
        if(!next){
            next=variant?gdl_bigint_mul_b(reent,power,power):gdl_bigint_mul_a(reent,power,power);
            GVAR(gaddr,power)=next;GVAR(gaddr,next)=0;
        }
        power=next;
    }
}
gaddr gdl_pow5mult_a(gaddr r,gaddr b,int32_t e){ GDL_SAVED_OWN(0x000F0000u);return multiply_power5(r,b,e,0);}
gaddr gdl_pow5mult_b(gaddr r,gaddr b,int32_t e){ GDL_SAVED_OWN(0x000F0000u);return multiply_power5(r,b,e,1);}
