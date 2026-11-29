#include "bsearch_guest.h"
/* 80117B40: preserve the original final comparison and wrapped address math. */
gaddr gdl_bsearch_guest(gaddr key,gaddr base,uint32_t count,uint32_t size,gaddr compare)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    if(!count || !size) return 0;
    gaddr end=base+count*size;
    for(;;){
        uint32_t half=count>>1;
        gaddr middle=base+half*size;
        int32_t order=(int32_t)gdl_call_i4(compare,key,middle,0,0);
        if(order<0) count=half;
        else {
            base=middle+size;
            if(order==0) return middle;
            count=half-((count&1u)==0);
        }
        if(!count) break;
    }
    if(base<end && gdl_call_i4(compare,key,base,0,0)==0) return base;
    return 0;
}
