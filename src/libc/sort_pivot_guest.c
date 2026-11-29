#include "sort_pivot_guest.h"
/* 8011B4E4: first unequal comparison selects either endpoint. */
uint32_t gdl_sort_pivot_guest(gaddr base,uint32_t first,uint32_t last,uint32_t size,gaddr compare)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    uint32_t index=first+1u;
    gaddr anchor=base+first*size, cursor=anchor;
    while((int32_t)index<=(int32_t)last){
        cursor+=size;
        int32_t order=(int32_t)gdl_call_i4(compare,cursor,anchor,0,0);
        if(order>0) return index;
        if(order<0) return first;
        ++index;
    }
    return UINT32_MAX;
}
