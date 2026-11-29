#include "seek_buffer_guest.h"
/* 801194BC: seek using an aligned stream buffer and descriptor size. */
int32_t gdl_seek_buffer_guest(gaddr s,uint32_t offset,uint32_t origin)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x68u);
    int32_t result=-1;
    uint32_t position,aligned,remainder,mask;
    int32_t status=0;
    if((int32_t)gdl_call_i4(0x800EB610u,(uint32_t)(int32_t)GVAR(int16_t,s+14),frame+0x10u,0,0)<0)goto done;
    if(origin==1) {
        position=gdl_call_i4(GVAR(gaddr,s+0x28),GVAR(gaddr,s+0x1C),0,1,0);
        if(position==UINT32_MAX)goto done;
        uint16_t flags=GVAR(uint16_t,s+12);
        if(flags&4u)position-=GVAR(uint32_t,s+4);
        else if(flags&8u)position-=GVAR(uint32_t,s+8);
        else if(position)position-=GVAR(uint32_t,s+0x14);
        position+=offset;
    } else if(origin==2)position=offset+GVAR(uint32_t,frame+0x20);
    else if(origin==0)position=offset;
    else goto done;
    if((GVAR(uint16_t,s+12)&8u)&&(int32_t)gdl_call_i4(0x80118D84u,s,0,0,0)<0)goto done;
    uint32_t size=GVAR(uint32_t,frame+0x20);
    if((int32_t)size<(int32_t)position)position=size;
    mask=GVAR(uint32_t,s+0x14)-1u;aligned=position&~mask;
    if((int32_t)gdl_call_i4(GVAR(gaddr,s+0x28),GVAR(gaddr,s+0x1C),aligned,0,0)<0) {
        GVAR(uint16_t,s+12)&=0xEFFFu;goto done;
    }
    GVAR(uint32_t,s+0x50)=aligned;
    remainder=mask&position;
    if(remainder) {
        GVAR(uint16_t,s+12)=(GVAR(uint16_t,s+12)&0xFFF7u)|4u;
        if((int32_t)gdl_call_i4(0x8011B854u,s,0,0,0)<0)goto done;
        GVAR(uint32_t,s+0x50)=aligned;
        status=(int32_t)gdl_call_i4(GVAR(gaddr,s+0x28),GVAR(gaddr,s+0x1C),aligned,0,0);
        GVAR(uint32_t,s+8)=GVAR(uint32_t,s+0x14)-remainder;
        GVAR(uint32_t,s+4)=GVAR(uint32_t,s+0x14)-remainder;
        GVAR(gaddr,s)=GVAR(gaddr,s+0x10)+remainder;
    } else {
        GVAR(uint32_t,s+8)=0;GVAR(uint32_t,s+4)=0;
        GVAR(gaddr,s)=GVAR(gaddr,s+0x10);
    }
    GVAR(uint16_t,s+12)=(GVAR(uint16_t,s+12)|0x1000u)&0xFFD3u;
    if(status>=0)result=(int32_t)position;
done:
    gdl_guest_frame_release();return result;
}
