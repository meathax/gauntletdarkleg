#include "fread_guest.h"
uint32_t gdl_fread_guest(gaddr dst,uint32_t size,uint32_t count,gaddr stream)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    uint32_t left=size*count,total=left,result=0;
    if(!left)return 0;
    (void)gdl_guest_frame(0x38u);
    if((int32_t)GVAR(uint32_t,stream+4)<0)GVAR(uint32_t,stream+4)=0;
    if(GVAR(uint16_t,stream+12)&8u){GVAR(uint32_t,GVAR(gaddr,stream+0x54))=29;result=UINT32_MAX;goto done;}
    for(;;){
        uint32_t available=GVAR(uint32_t,stream+4);
        if(available>=left){
            gdl_call_i4(0x800CD7F4u,dst,GVAR(gaddr,stream),left,0);
            GVAR(uint32_t,stream+4)-=left;
            uint16_t flags=GVAR(uint16_t,stream+12);
            gaddr ptr=GVAR(gaddr,stream);
            GVAR(uint16_t,stream+12)=(uint16_t)(flags|4u);
            GVAR(gaddr,stream)=ptr+left;
            result=count;goto done;
        }
        gdl_call_i4(0x800CD7F4u,dst,GVAR(gaddr,stream),available,0);
        dst+=available;left-=available;
        GVAR(gaddr,stream)+=available;
        if(gdl_call_i4(0x8011B854u,stream,0,0,0)!=0)break;
        uint32_t capacity=GVAR(uint32_t,stream+0x14);
        if(capacity==0)__builtin_trap();
        uint32_t whole=left-left%capacity;
        if((int32_t)capacity<(int32_t)whole){
            available=GVAR(uint32_t,stream+4);
            gdl_call_i4(0x800CD7F4u,dst,GVAR(gaddr,stream),available,0);
            dst+=available;left-=available;
            gaddr cookie=GVAR(gaddr,stream+0x1C),fn=GVAR(gaddr,stream+0x20);
            gaddr ptr=GVAR(gaddr,stream);
            GVAR(uint32_t,stream+4)=0;GVAR(gaddr,stream)=ptr+available;
            uint32_t got=gdl_call_i4(fn,cookie,dst,whole-available,0);
            dst+=got;
            if((int32_t)got<=0){GVAR(uint16_t,stream+12)|=got?0x40u:0x20u;break;}
            left-=got;
        }
    }
    result=(total-left)/size;
 done:
    gdl_guest_frame_release();return result;
}
