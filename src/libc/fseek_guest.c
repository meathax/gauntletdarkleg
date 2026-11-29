#include "gdl_guest.h"
#define W(a) GVAR(uint32_t,(a))
#define H(a) GVAR(uint16_t,(a))
static uint64_t sx(uint32_t x){return (uint64_t)(int64_t)(int32_t)x;}
static uint64_t seek_call(gaddr fn,uint64_t a,uint64_t b,uint64_t c)
{
    gdl_guest_regs r={0};r.a64_mask=7;r.a64[0]=a;r.a64[1]=b;r.a64[2]=c;
    r.a[0]=(uint32_t)a;r.a[1]=(uint32_t)b;r.a[2]=(uint32_t)c;
    gdl_guest_call(fn,&r);return r.v0_64;
}
static void discard_pushback(gaddr f)
{
    gaddr p=W(f+0x30);
    if(p){if(p!=f+0x40)seek_call(0x800CE160u,sx(W(f+0x54)),sx(p),0);W(f+0x30)=0;}
}
/* 0x801196B4..0x80119B6C: seek a guest stream, preserving buffered and
 * callback paths. Qualification: dc_libc/fseek_20261114. */
uint32_t gdl_fseek_guest(gaddr f,uint64_t offset,uint64_t whence)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x78),reent,callback;
    uint64_t position=0,target=0,span=0;uint32_t result=0xffffffffu,flags;
    int have_position=0;
    if(!W(f+0x54))W(f+0x54)=W(0x8021D2B4u);
    reent=W(f+0x54);
    if(!W(reent+0x5C))seek_call(0x8011926Cu,sx(reent),0,0);
    if((W(f+0x0C)&0x108)==0x108)seek_call(0x80118D84u,sx(f),0,0);
    callback=W(f+0x28);reent=W(f+0x54);
    if(!callback){W(reent)=0x1D;goto done;}
    if(whence==1){
        if(H(f+0x0C)&0x1000)position=sx(W(f+0x50));
        else {position=seek_call(callback,sx(W(f+0x1C)),0,1);if(position==UINT64_MAX)goto done;}
        flags=H(f+0x0C);
        if(flags&0x10){
            if(flags&4)position=sx((uint32_t)position-W(f+4));
            else if(flags&8)position=sx((uint32_t)position-W(f+8));
            else position=sx((uint32_t)position-W(f+0x14));
        }else if(flags&4){
            position=sx((uint32_t)position-W(f+4));
            if(W(f+0x30))position=sx((uint32_t)position-W(f+0x3C));
        }else if((flags&8)&&W(f))position=sx((uint32_t)position+W(f)-W(f+0x10));
        offset=sx((uint32_t)offset+(uint32_t)position);whence=0;have_position=1;
    }else if(whence!=0&&whence!=2){W(reent)=0x16;goto done;}
    if(!W(f+0x10))seek_call(0x8011A3FCu,sx(f),0,0);
    flags=H(f+0x0C);
    if(flags&0x10){result=(uint32_t)seek_call(0x801194BCu,sx(f),offset,whence);goto done;}
    if(flags&0x81A)goto fallback;
    if(!(flags&0x400)){
        if(callback!=0x8011BBDCu||(int16_t)H(f+0x0E)<0)goto unoptimizable;
        if(seek_call(0x80119B6Cu,sx(reent),(uint64_t)(int64_t)(int16_t)H(f+0x0E),sx(frame+0x10)))goto unoptimizable;
        if((W(frame+0x14)&0xF000)!=0x8000)goto unoptimizable;
        flags=H(f+0x0C);W(f+0x4C)=W(frame+0x3C);H(f+0x0C)=(uint16_t)(flags|0x400);
    }
    if(!whence)target=offset;
    else {
        if(seek_call(0x80119B6Cu,sx(reent),(uint64_t)(int64_t)(int16_t)H(f+0x0E),sx(frame+0x10)))goto fallback;
        target=sx(W(frame+0x20)+(uint32_t)offset);
    }
    if(!have_position){
        if(H(f+0x0C)&0x1000)position=sx(W(f+0x50));
        else {position=seek_call(callback,sx(W(f+0x1C)),0,1);if(position==UINT64_MAX)goto fallback;}
        position=sx((uint32_t)position-W(f+4));
        if(W(f+0x30))position=sx((uint32_t)position-W(f+0x3C));
    }
    if(W(f+0x30)){span=sx(W(f+0x38)-W(f+0x10));position=sx((uint32_t)position-(uint32_t)span);span=sx((uint32_t)span+W(f+0x3C));}
    else {span=sx(W(f)-W(f+0x10));position=sx((uint32_t)position-(uint32_t)span);span=sx((uint32_t)span+W(f+4));}
    if(!(H(f+0x0C)&0x2000)&&(int64_t)target>=(int64_t)position&&target<sx((uint32_t)position+(uint32_t)span)){
        uint32_t delta=(uint32_t)target-(uint32_t)position;
        W(f+4)=(uint32_t)span-delta;W(f)=W(f+0x10)+delta;
        discard_pushback(f);H(f+0x0C)&=0xFFDFu;result=0;goto done;
    }
    position=target&sx(0u-W(f+0x14));
    if(seek_call(callback,sx(W(f+0x1C)),position,0)==UINT64_MAX)goto fallback;
    W(f+4)=0;discard_pushback(f);span=sx((uint32_t)target-(uint32_t)position);H(f+0x0C)&=0xFFDFu;
    if(span){
        if(seek_call(0x8011B854u,sx(f),0,0))goto fallback;
        if(sx(W(f+4))<span)goto fallback;
        uint32_t ptr=W(f),count=W(f+4);W(f)=ptr+(uint32_t)span;W(f+4)=count-(uint32_t)span;
    }
    result=0;goto done;
unoptimizable:
    H(f+0x0C)|=0x800;
fallback:
    if(seek_call(0x80118D84u,sx(f),0,0))goto done;
    if(seek_call(callback,sx(W(f+0x1C)),offset,whence)==UINT64_MAX)goto done;
    discard_pushback(f);
    {uint32_t ptr=W(f+0x10);flags=H(f+0x0C);W(f+4)=0;W(f)=ptr;H(f+0x0C)=(uint16_t)(flags&0xFFDF);}
    result=0;
done:
    gdl_guest_frame_release();return result;
}
