#include "gdl_guest.h"
#define W(a) GVAR(uint32_t,(a))
#define H(a) GVAR(uint16_t,(a))
static uint64_t sx(uint32_t x){return (uint64_t)(int64_t)(int32_t)x;}
static uint64_t invoke(gaddr fn,uint64_t a,uint64_t b,uint64_t c)
{
    gdl_guest_regs r={0};r.a64_mask=7;r.a64[0]=a;r.a64[1]=b;r.a64[2]=c;
    r.a[0]=(uint32_t)a;r.a[1]=(uint32_t)b;r.a[2]=(uint32_t)c;
    gdl_guest_call(fn,&r);return r.v0_64;
}
static void copy_bytes(gaddr dst,gaddr src,uint64_t count)
{(void)invoke(0x8011A590u,sx(dst),sx(src),count);}
static uint64_t flush(gaddr f){return invoke(0x80118D84u,sx(f),0,0);}
static uint64_t write_callback(gaddr f,gaddr data,uint64_t count)
{return invoke(W(f+0x24),sx(W(f+0x1C)),sx(data),count);}
/* Private recovery of 80119BB4..8011A08C: scatter/gather stream output. */
uint32_t gdl_stream_writev_guest(uint64_t file_arg,uint64_t vector_arg)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    if(!file_arg||!vector_arg)return UINT32_MAX;
    gaddr f=(gaddr)file_arg,uio=(gaddr)vector_arg;
    uint32_t saved=(uint32_t)(int32_t)(int16_t)H(f+0xC),flags=H(f+0xC);
    if(saved&4){W(W(f+0x54))=0x1D;return UINT32_MAX;}
    if(!W(uio+8))return 0;
    if(!(flags&8)||!W(f+0x10))if(invoke(0x8011DCE4u,sx(f),0,0))return UINT32_MAX;
    flags=H(f+0xC);gaddr vectors=W(uio),data=0;uint64_t remaining=0,step=0;
    if(flags&2){
        do{
            if(!remaining){do{data=W(vectors);remaining=sx(W(vectors+4));vectors+=8;}while(!remaining);}
            step=write_callback(f,data,remaining<0x401?remaining:0x400);
            if((int64_t)step<=0)goto error;
            data+=(uint32_t)step;remaining=sx((uint32_t)remaining-(uint32_t)step);
            W(uio+8)-=(uint32_t)step;
        }while(W(uio+8));
    }else if(!(flags&1)){
        do{
            if(!remaining){do{data=W(vectors);remaining=sx(W(vectors+4));vectors+=8;}while(!remaining);}
            flags=H(f+0xC);step=sx(W(f+8));
            if(flags&0x200){
                if(remaining<step)step=remaining;
                copy_bytes(W(f),data,step);
                uint32_t space=W(f+8)-(uint32_t)step,ptr=W(f)+(uint32_t)step;
                step=remaining;W(f+8)=space;W(f)=ptr;
            }else if(sx(W(f+0x10))<sx(W(f))&&step<remaining){
                copy_bytes(W(f),data,step);
                uint32_t ptr=W(f)+(uint32_t)step;flags=H(f+0xC);W(f)=ptr;H(f+0xC)=(uint16_t)(flags|8);
                if(flush(f))goto error;
                if(saved&0x10){W(f+8)=0;saved&=~8u;}else W(f+8)=W(f+0x14);
                W(f)=W(f+0x10);
            }else{
                step=sx(W(f+0x14));
                if(remaining>=step){
                    if(saved&0x10){H(f+0xC)|=8;if(flush(f))goto error;saved&=~8u;W(f+8)=0;}
                    else W(f+8)=(uint32_t)step;
                    uint64_t count=remaining&sx(0u-(uint32_t)step);
                    gaddr cookie=W(f+0x1C),base=W(f+0x10),callback=W(f+0x24);W(f)=base;
                    step=invoke(callback,sx(cookie),sx(data),count);
                    if((int64_t)step<=0)goto error;
                    W(f+0x50)+=(uint32_t)step;
                }else{
                    if((saved&0x10)&&W(f)==W(f+0x10)){
                        uint32_t aligned=W(f+0x50)&(0u-(uint32_t)step);
                        flags=H(f+0xC);W(f+0x50)=aligned;H(f+0xC)=(uint16_t)((flags|4)&~8u);
                        invoke(0x8011B854u,sx(f),0,0);
                        gaddr cookie=W(f+0x1C),callback=W(f+0x28);W(f+0x50)=aligned;
                        invoke(callback,sx(cookie),sx(aligned),0);
                        flags=H(f+0xC);uint32_t space=W(f+0x14);W(f+4)=0;H(f+0xC)=(uint16_t)(flags&0xFFFB);W(f+8)=space;
                    }
                    step=remaining;saved|=8;copy_bytes(W(f),data,step);
                    uint32_t space=W(f+8)-(uint32_t)step,ptr=W(f)+(uint32_t)step;W(f+8)=space;W(f)=ptr;
                }
            }
            data+=(uint32_t)step;remaining=sx((uint32_t)remaining-(uint32_t)step);
            uint32_t total=W(uio+8)-(uint32_t)step;W(uio+8)=total;
            if((int32_t)total<=0)break;
        }while(1);
    }else{
        int scanned=0;uint64_t line=0;
        do{
            if(!remaining){scanned=0;do{data=W(vectors);remaining=sx(W(vectors+4));vectors+=8;}while(!remaining);}
            if(!scanned){uint64_t found=invoke(0x8011A560u,sx(data),10,remaining);line=found?sx((uint32_t)found-(data-1u)):sx((uint32_t)remaining+1);scanned=1;}
            uint64_t limit=remaining<line?remaining:line;
            uint32_t space=W(f+8),size=W(f+0x14),ptr=W(f),base=W(f+0x10);
            step=sx(space+size);
            if(sx(base)<sx(ptr)&&(int64_t)step<(int64_t)limit){
                copy_bytes(ptr,data,step);W(f)+=(uint32_t)step;
                if(flush(f))goto error;
                line=sx((uint32_t)line-(uint32_t)step);
            }else{
                step=sx(W(f+0x14));
                if((int64_t)limit>=(int64_t)step){
                    step=write_callback(f,data,step);line=sx((uint32_t)line-(uint32_t)step);
                    if((int64_t)step<=0)goto error;
                }else{
                    step=limit;copy_bytes(W(f),data,step);
                    uint32_t left=W(f+8)-(uint32_t)step,next=W(f)+(uint32_t)step;W(f+8)=left;W(f)=next;
                    line=sx((uint32_t)line-(uint32_t)step);
                }
            }
            if(!line){if(flush(f))goto error;scanned=0;}
            data+=(uint32_t)step;remaining=sx((uint32_t)remaining-(uint32_t)step);W(uio+8)-=(uint32_t)step;
        }while(W(uio+8));
    }
    flags=H(f+0xC);if(flags&0x10)H(f+0xC)=(uint16_t)(flags|(saved&8));return 0;
error:
    H(f+0xC)|=0x40;return UINT32_MAX;
}
