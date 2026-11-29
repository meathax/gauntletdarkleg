#include "put.h"
/* 80119434: write exactly the low byte, but return the full original int. */
int32_t gdl_fputc(int32_t value,gaddr stream)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x38);
    GVAR(gaddr,frame+0x20)=frame+0x28;
    GVAR(uint8_t,frame+0x28)=(uint8_t)value;
    GVAR(uint32_t,frame+0x24)=1;
    GVAR(gaddr,frame+0x10)=frame+0x20;
    GVAR(uint32_t,frame+0x14)=1;
    GVAR(uint32_t,frame+0x18)=1;
    uint32_t result=gdl_call_i4(0x80119BB4u,stream,frame+0x10,0,0);
    gdl_guest_frame_release();
    return result ? -1 : value;
}
/* 8011E0FC: submit a single vector containing the string, excluding its NUL. */
int32_t gdl_fputs(gaddr text,gaddr stream)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x30);
    GVAR(gaddr,frame+0x20)=text;
    uint32_t length=gdl_call_i4(0x8011C110u,text,0,0,0);
    GVAR(uint32_t,frame+0x18)=length;
    GVAR(uint32_t,frame+0x24)=length;
    GVAR(gaddr,frame+0x10)=frame+0x20;
    GVAR(uint32_t,frame+0x14)=1;
    uint32_t result=gdl_call_i4(0x80119BB4u,stream,frame+0x10,0,0);
    gdl_guest_frame_release();
    return (int32_t)result;
}
