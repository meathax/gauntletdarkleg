#include "ungetc_guest.h"
/* 8011E524: retain stream transition order and byte-sized return value. */
uint32_t gdl_ungetc_guest(uint32_t character,gaddr stream)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if(character==UINT32_MAX)return UINT32_MAX;
    if(!GVAR(gaddr,stream+0x54))GVAR(gaddr,stream+0x54)=GVAR(gaddr,0x8021D2B4u);
    gaddr reent=GVAR(gaddr,stream+0x54);
    if(!GVAR(uint32_t,reent+0x5C))gdl_call_i4(0x8011926Cu,reent,0,0,0);
    uint32_t flags=GVAR(uint16_t,stream+0xC);
    GVAR(uint16_t,stream+0xC)=(uint16_t)(flags&0xFFDF);
    if(!(flags&4)){
        if(!(flags&0x10))return UINT32_MAX;
        if(flags&8){
            if(gdl_call_i4(0x80118D84u,stream,0,0,0))return UINT32_MAX;
            flags=GVAR(uint16_t,stream+0xC);
            GVAR(uint32_t,stream+8)=0;GVAR(uint32_t,stream+0x18)=0;
            GVAR(uint16_t,stream+0xC)=(uint16_t)(flags&0xFFF7);
        }
        GVAR(uint16_t,stream+0xC)|=4;
    }
    character&=0xFF;
    if(GVAR(gaddr,stream+0x30)){
        if((int32_t)GVAR(uint32_t,stream+4)>=(int32_t)GVAR(uint32_t,stream+0x34))
            if(gdl_call_i4(0x8011E440u,stream,0,0,0))return UINT32_MAX;
        gaddr pointer=GVAR(gaddr,stream);GVAR(gaddr,stream)=pointer-1;
        GVAR(uint8_t,pointer-1)=(uint8_t)character;
        GVAR(uint32_t,stream+4)=GVAR(uint32_t,stream+4)+1u;
    }else{
        gaddr base=GVAR(gaddr,stream+0x10),pointer=GVAR(gaddr,stream);
        if(base && base<pointer && GVAR(uint8_t,pointer-1)==character){
            GVAR(gaddr,stream)=pointer-1;GVAR(uint32_t,stream+4)=GVAR(uint32_t,stream+4)+1u;
        }else{
            uint32_t count=GVAR(uint32_t,stream+4);
            GVAR(gaddr,stream+0x30)=stream+0x40;GVAR(uint32_t,stream+0x34)=3;
            GVAR(gaddr,stream)=stream+0x42;GVAR(uint8_t,stream+0x42)=(uint8_t)character;
            GVAR(uint32_t,stream+4)=1;GVAR(uint32_t,stream+0x3C)=count;GVAR(gaddr,stream+0x38)=pointer;
        }
    }
    return character;
}
