#include "sort_recursive_guest.h"
#include "sort_pivot_guest.h"
#include "sort_partition_guest.h"
/* 8011B75C: preserve pivot selection, partition and both recursive ranges. */
uint32_t gdl_sort_recursive_guest(gaddr base,uint32_t first,uint32_t last,uint32_t size,gaddr compare)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gdl_guest_frame(0x30);
    uint32_t pivot=gdl_sort_pivot_guest(base,first,last,size,compare),result=UINT32_MAX;
    if(pivot!=UINT32_MAX){
        uint32_t split=gdl_sort_partition_guest(base,first,last,pivot,size,compare);
        gdl_sort_recursive_guest(base,first,split-1u,size,compare);
        result=gdl_sort_recursive_guest(base,split,last,size,compare);
    }
    gdl_guest_frame_release();return result;
}
