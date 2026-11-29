#include "alloc_link.h"
/* 80117C38: low-word multiplication is intentional, without overflow rejection. */
gaddr gdl_calloc_r(gaddr reent,uint32_t count,uint32_t size) {
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
 uint32_t bytes=count*size;
 gaddr p=gdl_call_i4(0x800CE120u,reent,bytes,0,0);
 if(p) gdl_call_i4(0x800CD8D0u,p,0,bytes,0);
 return p;
}
/* 80119B6C: reentrant adapter; retain numeric name pending QIO API identification. */
int32_t libc_80119b6c(gaddr reent,uint32_t a,uint32_t b) {
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
 GVAR(uint32_t,0x8021D420u)=0;
 uint32_t result=gdl_call_i4(0x800EB610u,a,b,0,0);
 uint32_t error=GVAR(uint32_t,0x8021D420u);
 if(error) GVAR(uint32_t,reent)=error;
 return (int32_t)result;
}
