#include "sort_partition_guest.h"
#include "sort_swap_guest.h"
/* 8011B644: move the pivot with swapped records, then scan both ends. */
uint32_t gdl_sort_partition_guest(gaddr base,uint32_t first,uint32_t last,uint32_t pivot,uint32_t size,gaddr compare)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gdl_guest_frame(0x38);
    do {
        gdl_sort_swap_guest(base,first,last,size);
        if(pivot==first) pivot=last;
        else if(pivot==last) pivot=first;
        gaddr cursor=base+first*size,anchor=base+pivot*size;
        while((int32_t)gdl_call_i4(compare,cursor,anchor,0,0)<0){++first;cursor+=size;}
        cursor=base+last*size;anchor=base+pivot*size;
        while((int32_t)gdl_call_i4(compare,cursor,anchor,0,0)>=0){--last;cursor-=size;}
    }while((int32_t)last>=(int32_t)first);
    gdl_guest_frame_release();return first;
}
