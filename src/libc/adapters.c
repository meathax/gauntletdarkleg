/* Small recovered newlib adapters; addresses retained where type names are uncertain. */
#include "adapters.h"
uint32_t gdl_8011b80c(uint32_t a,uint32_t n,uint32_t b,uint32_t c)
{
    gaddr frame=gdl_guest_frame(0x20);
    gdl_guest_regs regs={{a,0,n-1u,b}};
    regs.stack[0]=c;regs.stack_words=1;
    gdl_guest_call(0x8011b75cu,&regs);
    gdl_guest_frame_release();
    return regs.v0;
}
uint32_t gdl_8011b838(uint32_t a,uint32_t b,uint32_t c,uint32_t d)
{return gdl_call_i4(0x80118d84u,a,b,c,d);}
uint32_t gdl_vfprintf(gaddr stream,gaddr format,gaddr args)
{return gdl_call_i4(0x8011c8a0u,GVAR(uint32_t,stream+0x54),stream,format,args);}
static gaddr small_integer(gaddr allocator,gaddr reent,uint32_t value)
{
    gaddr block=gdl_call_i4(allocator,reent,1,0,0);
    GVAR(uint32_t,block+0x18)=value;
    GVAR(uint32_t,block+0x10)=1;
    return block;
}
gaddr gdl_i2b_a(gaddr reent,uint32_t value){ GDL_SAVED_OWN(0x00010000u);return small_integer(0x8011a614u,reent,value);}
gaddr gdl_i2b_b(gaddr reent,uint32_t value){ GDL_SAVED_OWN(0x00010000u);return small_integer(0x8011fbd8u,reent,value);}
