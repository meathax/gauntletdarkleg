#include "varargs_adapters.h"
static int32_t guest_format(gaddr target,gaddr stream,gaddr format,uint32_t first,uint32_t second)
{
    gaddr frame=gdl_guest_frame(0x18);
    GVAR(gaddr,frame+0x1C)=format;
    GVAR(uint32_t,frame+0x20)=first;
    GVAR(uint32_t,frame+0x24)=second;
    uint32_t result=gdl_call_i4(target,stream,format,frame+0x20,0);
    gdl_guest_frame_release();
    return (int32_t)result;
}
int32_t gdl_fprintf_guest(gaddr f,gaddr fmt,uint32_t a,uint32_t b){return guest_format(0x8011C870u,f,fmt,a,b);}
int32_t gdl_fscanf_guest(gaddr f,gaddr fmt,uint32_t a,uint32_t b){return guest_format(0x8011D09Cu,f,fmt,a,b);}
