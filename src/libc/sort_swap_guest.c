#include "sort_swap_guest.h"
/* 8011B59C: preserve the original dynamically sized guest stack temporary. */
uint32_t gdl_sort_swap_guest(gaddr base,uint32_t first,uint32_t second,uint32_t size)
{
    GDL_SAVED_OWN(0x400F0000u); /* raw SW/LW: s0 s1 s2 s3 fp (saved_width_own.py) */
    uint32_t rounded=(size+7u)&~7u;
    gaddr frame=gdl_guest_frame(0x28u+rounded),temp=frame+0x10u;
    gaddr left=base+first*size,right=base+second*size;
    gdl_call_i4(0x800CD7F4u,temp,left,size,0);
    gdl_call_i4(0x800CD7F4u,left,right,size,0);
    uint32_t result=gdl_call_i4(0x800CD7F4u,right,temp,size,0);
    gdl_guest_frame_release();return result;
}
