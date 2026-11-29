#include "padded_output_guest.h"
static int32_t emit(uint32_t ch,gaddr stream) {
    return gdl_call_i4(0x80119434u,ch,stream,0,0);
}
/* 0x8011C68C: emit prefix, zero/space padding and a counted byte string. */
int32_t gdl_padded_output_guest(gaddr text,int64_t length,uint32_t flags,
                              int32_t zeros,int32_t padding,gaddr prefix,gaddr stream)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x38);
    GVAR(int32_t,frame+0x44)=zeros;
    int32_t result=-1;
    if(padding!=0 && !(flags&2u)) {
        if(prefix && (flags&0x40u))
            if(gdl_call_i4(0x8011E0FCu,prefix,stream,0,0)==-1)goto done;
        for(int32_t i=0;i<padding;i=(int32_t)((uint32_t)i+1u))
            if(emit((flags&0x40u)?'0':' ',stream)==-1)goto done;
        if(prefix && !(flags&0x40u))
            if(gdl_call_i4(0x8011E0FCu,prefix,stream,0,0)!=0)goto done;
    } else if(prefix) {
        if(gdl_call_i4(0x8011E0FCu,prefix,stream,0,0)!=0)goto done;
    }
    for(int32_t i=0;i<GVAR(int32_t,frame+0x44);i=(int32_t)((uint32_t)i+1u))
        if(emit('0',stream)==-1)goto done;
    for(int32_t i=0;(int64_t)i<length;i=(int32_t)((uint32_t)i+1u)) {
        int32_t ch=GVAR(int8_t,text);text+=1u;
        if(emit((uint32_t)ch,stream)==-1)goto done;
    }
    if(padding!=0 && (flags&2u))
        for(int32_t i=0;i<padding;i=(int32_t)((uint32_t)i+1u))
            if(emit(' ',stream)==-1)goto done;
    result=(int32_t)((uint32_t)length+(uint32_t)GVAR(int32_t,frame+0x44)+(uint32_t)padding);
    if(prefix)result=(int32_t)((uint32_t)result+(uint32_t)gdl_call_i4(0x8011C110u,prefix,0,0,0));
done:
    gdl_guest_frame_release();
    return result;
}
