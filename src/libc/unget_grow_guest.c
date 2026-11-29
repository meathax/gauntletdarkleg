#include "unget_grow_guest.h"
/* 8011E440: grow the three-byte inline or existing heap pushback buffer. */
uint32_t gdl_unget_grow_guest(gaddr stream)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr old=GVAR(gaddr,stream+0x30),buffer;
    if(old==stream+0x40){
        buffer=gdl_call_i4(0x800CE120u,GVAR(uint32_t,stream+0x54),0x400,0,0);
        if(!buffer) return UINT32_MAX;
        GVAR(gaddr,stream+0x30)=buffer;
        GVAR(uint32_t,stream+0x34)=0x400;
        for(int i=2;i>=0;--i)GVAR(uint8_t,buffer+0x3FDu+(uint32_t)i)=GVAR(uint8_t,stream+0x40u+(uint32_t)i);
        GVAR(gaddr,stream)=buffer+0x3FD;
    }else{
        uint32_t size=GVAR(uint32_t,stream+0x34),doubled=size<<1;
        buffer=gdl_call_i4(0x800CE140u,GVAR(uint32_t,stream+0x54),old,doubled,0);
        if(!buffer) return UINT32_MAX;
        gdl_call_i4(0x800CD7F4u,buffer+size,buffer,size,0);
        GVAR(gaddr,stream)=buffer+size;
        GVAR(gaddr,stream+0x30)=buffer;
        GVAR(uint32_t,stream+0x34)=doubled;
    }
    return 0;
}
