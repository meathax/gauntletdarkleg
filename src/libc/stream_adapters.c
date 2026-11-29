#include "stream_adapters.h"
#include "gdl_libc.h"
/* 8011A120: preserve wrapped byte count and original division fault on a
 * failed zero-size write, rather than silently changing the return value. */
uint32_t gdl_fwrite(gaddr data,uint32_t size,uint32_t count,gaddr stream)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x38);
    uint32_t bytes=size*count;
    GVAR(gaddr,frame+0x20)=data;
    GVAR(uint32_t,frame+0x24)=bytes;
    GVAR(gaddr,frame+0x10)=frame+0x20;
    GVAR(uint32_t,frame+0x14)=1;
    GVAR(uint32_t,frame+0x18)=bytes;
    uint32_t result=gdl_call_i4(0x80119BB4u,stream,frame+0x10,0,0);
    if(result) {
        uint32_t transferred=bytes-GVAR(uint32_t,frame+0x18);
        if(!size) __builtin_trap();
        count=transferred/size;
    }
    gdl_guest_frame_release();
    return count;
}
/* 8011DC94: construct the target's string-backed FILE and terminate its
 * final write pointer, including when the formatter reports an error. */
int32_t gdl_vsprintf(gaddr out,gaddr format,gaddr args)
{
    gaddr frame=gdl_guest_frame(0x70),stream=frame+0x10;
    GVAR(gaddr,stream)=out;
    GVAR(gaddr,stream+0x10)=out;
    GVAR(uint16_t,stream+0xC)=0x208;
    GVAR(uint32_t,stream+8)=0x7FFFFFFFu;
    GVAR(uint32_t,stream+0x14)=0x7FFFFFFFu;
    GVAR(gaddr,stream+0x54)=GVAR(gaddr,G_IMPURE_PTR);
    uint32_t result=gdl_call_i4(0x8011C870u,stream,format,args,0);
    GVAR(uint8_t,GVAR(gaddr,stream))=0;
    gdl_guest_frame_release();
    return (int32_t)result;
}
/* 8011BDC4: linked-library tail alias. */
int32_t strcmp_8011bdc4(gaddr a,gaddr b){return gdl_strcmp(GPTR(char,a),GPTR(char,b));}
