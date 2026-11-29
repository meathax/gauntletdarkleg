#include "fflush_guest.h"
#include "gdl_newlib.h"
#define W(a) GVAR(uint32_t,(a))
#define H(a) GVAR(uint16_t,(a))
int32_t gdl_fflush_guest(gaddr stream)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x68);
    int32_t result=0;
    if(!stream){result=(int32_t)gdl_call_i4(0x8011A08Cu,W(G_IMPURE_PTR),0x80118D84u,0,0);goto done;}
    if(!W(stream+0x54)) W(stream+0x54)=W(G_IMPURE_PTR);
    gaddr reent=W(stream+0x54);
    if(!W(reent+0x5C)) gdl_call_i4(0x8011926Cu,reent,0,0,0);
    uint32_t flags=H(stream+0xC);
    if(flags&0x10u){
        if((flags&8u) && W(stream+0x10)<W(stream)){
            gaddr buffer=W(stream+0x10);
            if((int32_t)gdl_call_i4(0x800EB610u,(uint32_t)(int32_t)GVAR(int16_t,stream+0xE),frame+0x10,0,0)<0){result=-1;goto done;}
            uint32_t offset=W(stream+0x50);
            if(offset) offset&=0u-W(stream+0x14);
            int32_t position=(int32_t)gdl_call_i4(W(stream+0x28),W(stream+0x1C),offset,0,0);
            if(position<0){result=-1;goto done;}
            uint32_t amount=W(stream+0x14),pending=W(stream)-buffer;
            W(stream+0x50)=(uint32_t)position;
            uint32_t file_size=W(frame+0x20);
            if((int32_t)file_size<(int32_t)((uint32_t)position+amount)){
                amount=file_size-(uint32_t)position;
                if((int32_t)amount<(int32_t)pending) amount=pending;
            }
            int32_t written=(int32_t)gdl_call_i4(W(stream+0x24),W(stream+0x1C),buffer,amount,0);
            if(written<0){result=-1;goto done;}
            uint32_t new_offset=W(stream+0x50)+(uint32_t)written;
            uint32_t size=W(stream+0x14);
            H(stream+0xC)=H(stream+0xC)|0x1000u;
            W(stream+0x50)=new_offset;
            if((new_offset&(size-1u))==0){
                gaddr base=W(stream+0x10);W(stream+4)=0;W(stream+8)=0;W(stream)=base;
            }else{
                W(stream+8)=size-(uint32_t)written;
                size=W(stream+0x14);gaddr base=W(stream+0x10);
                W(stream+4)=size-(uint32_t)written;W(stream)=base+(uint32_t)written;
            }
        }
        H(stream+0xC)=H(stream+0xC)&0xFFD3u;
    }else if(flags&8u){
        gaddr buffer=W(stream+0x10),start=buffer;
        if(!buffer) goto done;
        uint32_t pending=W(stream)-buffer;
        W(stream)=buffer;
        W(stream+8)=(flags&3u)?0:W(stream+0x14);
        uint32_t position=gdl_call_i4(W(stream+0x28),W(stream+0x1C),0,1,0);
        while((int32_t)pending>0){
            int32_t written=(int32_t)gdl_call_i4(W(stream+0x24),W(stream+0x1C),buffer,pending,0);
            pending-=(uint32_t)written;
            if(written<=0){H(stream+0xC)=H(stream+0xC)|0x40u;result=-1;goto done;}
            buffer+=(uint32_t)written;
        }
        gaddr base=W(stream+0x10);uint32_t space=W(stream+8),written=buffer-start;
        W(stream)=base;
        if(space && written!=space){
            W(stream+8)=space-written;W(stream)=base+written;
            if(position!=0xFFFFFFFFu) gdl_call_i4(W(stream+0x28),W(stream+0x1C),position,0,0);
        }
    }
done:
    gdl_guest_frame_release();return result;
}
