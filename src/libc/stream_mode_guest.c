#include "stream_mode_guest.h"
/* 8011E040: stream flags and OS open flags use the original distinct masks. */
uint32_t gdl_stream_mode_guest(gaddr reent,gaddr mode,gaddr open_flags)
{
    uint32_t flags,access,extra;
    switch(GVAR(int8_t,mode)){
    case 'r':flags=4;access=0;extra=0;break;
    case 'w':flags=8;access=1;extra=0x600;break;
    case 'a':flags=0x118;access=2;extra=0x208;break;
    default:GVAR(uint32_t,reent)=0x16;return 0;
    }
    if(GVAR(int8_t,mode+1)=='+' || GVAR(int8_t,mode+2)=='+'){flags|=0x10;access=2;}
    if(flags&0x10) flags&=~0xCu;
    GVAR(uint32_t,open_flags)=access|extra;
    return flags;
}
