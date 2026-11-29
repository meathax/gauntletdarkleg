#include "fixed_format_guest.h"
#include "gdl_libc.h"
/* 801182A8..80118434: decimal placement and padding after guest conversion. */
void gdl_fixed_format_guest(gaddr context,gaddr buffer,uint32_t bits,uint32_t precision,uint32_t format,uint32_t flags,uint32_t mode)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    (void)format;
    gaddr frame=gdl_guest_frame(0x40u);
    gdl_guest_regs r={0};r.a[0]=context;r.a[1]=bits;r.a[2]=mode;r.a[3]=precision;
    r.stack[0]=frame+0x20u;r.stack[1]=frame+0x24u;r.stack[2]=frame+0x28u;r.stack_words=3;
    gdl_guest_call(0x8011DE44u,&r);
    gaddr input=r.v0,start=input;
    if(GVAR(uint32_t,frame+0x20u)==9999u){
        gdl_strcpy(GPTR(char,buffer),GPTR(char,input));
        gdl_guest_frame_release();return;
    }
    while(GVAR(uint8_t,input)!=0 && (int32_t)GVAR(uint32_t,frame+0x20u)>0){
        uint8_t value=GVAR(uint8_t,input);input++;
        GVAR(uint8_t,buffer)=value;buffer++;
        GVAR(uint32_t,frame+0x20u)--;
    }
    while((int32_t)GVAR(uint32_t,frame+0x20u)>0){
        GVAR(uint8_t,buffer)='0';buffer++;GVAR(uint32_t,frame+0x20u)--;
    }
    if(!flags && GVAR(uint8_t,input)==0){GVAR(uint8_t,buffer)=0;gdl_guest_frame_release();return;}
    if(input==start){GVAR(uint8_t,buffer)='0';buffer++;}
    GVAR(uint8_t,buffer)='.';buffer++;
    while((int32_t)GVAR(uint32_t,frame+0x20u)<0 && (int32_t)precision>0){
        GVAR(uint8_t,buffer)='0';buffer++;precision--;GVAR(uint32_t,frame+0x20u)++;
    }
    while(GVAR(uint8_t,input)!=0){
        uint32_t prior=precision;precision--;
        if((int32_t)prior<=0)break;
        uint8_t value=GVAR(uint8_t,input);input++;GVAR(uint8_t,buffer)=value;buffer++;
    }
    /* The original exits immediately on a nonempty input with no precision. */
    if(GVAR(uint8_t,input)==0){
        while((int32_t)precision>0){GVAR(uint8_t,buffer)='0';precision--;buffer++;}
    }
    GVAR(uint8_t,buffer)=0;gdl_guest_frame_release();
}
