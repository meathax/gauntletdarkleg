#include "fraction_digits_guest.h"
#include "gdl_fp.h"
/* 80118624..8011879C: original single-word conversion wrapper. */
gaddr gdl_fraction_digits_guest(uint32_t bits,uint32_t precision,gaddr decimal,gaddr sign,gaddr buffer)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x50u);
    if(!buffer){
        gaddr context=GVAR(gaddr,0x8021D2B4u);
        if((int32_t)precision>=(int32_t)GVAR(uint32_t,context+0x78u)){
            gdl_guest_regs a={0};a.a[0]=context;a.a[1]=GVAR(gaddr,context+0x7Cu);a.a[2]=precision+1u;
            gdl_guest_call(0x800CE140u,&a);
            if(!a.v0){gdl_guest_frame_release();return 0;}
            context=GVAR(gaddr,0x8021D2B4u);
            GVAR(uint32_t,context+0x78u)=precision+1u;
            GVAR(gaddr,context+0x7Cu)=a.v0;
        }
        context=GVAR(gaddr,0x8021D2B4u);
        buffer=GVAR(gaddr,context+0x7Cu);
    }
    float value;__builtin_memcpy(&value,&bits,4);
    uint32_t mode=3;
    if(value<1.0f && value>-1.0f)mode=2;
    gaddr result=buffer;
    gdl_guest_regs d={0};d.a[0]=GVAR(gaddr,0x8021D2B4u);d.a[1]=bits;d.a[2]=mode;d.a[3]=precision;
    d.stack[0]=decimal;d.stack[1]=sign;d.stack[2]=frame+0x20u;d.stack_words=3;
    gdl_guest_call(0x8011DE44u,&d);
    gaddr input=d.v0;uint32_t count=0;
    while(input<GVAR(gaddr,frame+0x20u)){
        uint8_t value=GVAR(uint8_t,input);input++;count++;
        GVAR(uint8_t,buffer)=value;buffer++;
    }
    while((int32_t)count<(int32_t)precision){GVAR(uint8_t,buffer)='0';count++;buffer++;}
    GVAR(uint8_t,buffer)=0;
    gdl_guest_frame_release();return result;
}
