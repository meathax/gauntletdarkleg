#include "write_prepare_guest.h"
/* 8011DCE4: switch an update stream into writing and establish buffer counts. */
uint32_t gdl_write_prepare_guest(gaddr stream)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if(!GVAR(gaddr,stream+0x54))GVAR(gaddr,stream+0x54)=GVAR(gaddr,0x8021D2B4u);
    gaddr reent=GVAR(gaddr,stream+0x54);
    if(!GVAR(uint32_t,reent+0x5C))gdl_call_i4(0x8011926Cu,reent,0,0,0);
    uint32_t flags=GVAR(uint16_t,stream+0xC);
    if(!(flags&8)){
        if(!(flags&0x10))return UINT32_MAX;
        if(flags&4){
            gaddr pushed=GVAR(gaddr,stream+0x30);
            if(pushed){
                if(pushed!=stream+0x40)gdl_call_i4(0x800CE160u,GVAR(gaddr,stream+0x54),pushed,0,0);
                GVAR(gaddr,stream+0x30)=0;
            }
            flags=GVAR(uint16_t,stream+0xC);gaddr base=GVAR(gaddr,stream+0x10);
            GVAR(uint32_t,stream+4)=0;GVAR(uint16_t,stream+0xC)=(uint16_t)(flags&0xFFDB);GVAR(gaddr,stream)=base;
        }
        GVAR(uint16_t,stream+0xC)|=8;
    }
    if(!GVAR(gaddr,stream+0x10))gdl_call_i4(0x8011A3FCu,stream,0,0,0);
    flags=GVAR(uint16_t,stream+0xC);
    if(flags&1){GVAR(uint32_t,stream+8)=0;GVAR(uint32_t,stream+0x18)=0u-GVAR(uint32_t,stream+0x14);}
    else if(!(flags&0x10))GVAR(uint32_t,stream+8)=flags&2?0:GVAR(uint32_t,stream+0x14);
    return 0;
}
