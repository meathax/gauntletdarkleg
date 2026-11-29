#include "float_format_guest.h"
/* 8011DE44: widen the incoming float in its exact guest stack slot. */
uint32_t gdl_float_format_guest(uint32_t context,uint32_t bits,uint32_t a2,uint32_t a3,uint32_t a4,uint32_t a5,uint32_t a6)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x48);
    GVAR(uint32_t,frame+0x20)=bits;
    gdl_call_i4(0x8011DE30u,frame+0x20,0,0,0);
    gdl_guest_regs regs={0};
    regs.a[0]=context;regs.a[1]=frame+0x20;regs.a[2]=a2;regs.a[3]=a3;
    regs.stack[0]=a4;regs.stack[1]=a5;regs.stack[2]=a6;regs.stack_words=3;
    gdl_guest_call(0x8011EA20u,&regs);
    gdl_guest_frame_release();return regs.v0;
}
