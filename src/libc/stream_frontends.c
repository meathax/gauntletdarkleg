#include "stream_frontends.h"
uint32_t gdl_time_adapter(gaddr input)
{
    gaddr frame=gdl_guest_frame(0x20);
    GVAR(uint32_t,frame+0x10)=GVAR(uint32_t,input);
    uint32_t result=gdl_call_i4(0x8011A1C8u,frame+0x10,0,0,0);
    gdl_guest_frame_release();
    return result;
}
static void home_args(gaddr frame,gaddr format,uint32_t first,uint32_t second)
{
    GVAR(gaddr,frame+0x74)=format;
    GVAR(uint32_t,frame+0x78)=first;
    GVAR(uint32_t,frame+0x7C)=second;
}
int32_t gdl_sprintf_guest(gaddr output,gaddr format,uint32_t first,uint32_t second)
{
    gaddr frame=gdl_guest_frame(0x70);
    home_args(frame,format,first,second);
    GVAR(gaddr,frame+0x10)=output;
    GVAR(gaddr,frame+0x20)=output;
    GVAR(uint16_t,frame+0x1C)=0x208;
    GVAR(uint32_t,frame+0x18)=0x7FFFFFFFu;
    GVAR(uint32_t,frame+0x24)=0x7FFFFFFFu;
    GVAR(uint32_t,frame+0x64)=GVAR(uint32_t,0x8021D2B4u);
    uint32_t result=gdl_call_i4(0x8011C870u,frame+0x10,format,frame+0x78,0);
    GVAR(uint8_t,GVAR(gaddr,frame+0x10))=0;
    gdl_guest_frame_release();
    return (int32_t)result;
}
int32_t gdl_sscanf_guest(gaddr input,gaddr format,uint32_t first,uint32_t second)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x70);
    home_args(frame,format,first,second);
    GVAR(uint16_t,frame+0x1C)=4;
    GVAR(gaddr,frame+0x10)=input;
    GVAR(gaddr,frame+0x20)=input;
    uint32_t length=gdl_call_i4(0x8011C110u,input,format,first,second);
    GVAR(uint32_t,frame+0x14)=length;
    GVAR(uint32_t,frame+0x24)=length;
    GVAR(gaddr,frame+0x30)=0x8011BA80u;
    GVAR(uint32_t,frame+0x40)=0;
    GVAR(uint32_t,frame+0x54)=0;
    GVAR(uint32_t,frame+0x64)=GVAR(uint32_t,0x8021D2B4u);
    uint32_t result=gdl_call_i4(0x8011D09Cu,frame+0x10,format,frame+0x78,0);
    gdl_guest_frame_release();
    return (int32_t)result;
}
