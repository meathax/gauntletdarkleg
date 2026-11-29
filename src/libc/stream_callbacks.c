/* Original FILE read/write/seek/close adapters8011BB00..8011BC6C. */
#include "stream_callbacks.h"
static uint32_t stream_fd(gaddr s) {return (uint32_t)(int32_t)GVAR(int16_t,s+0x0e);}
int32_t gdl_sread(gaddr s,gaddr buffer,uint32_t count)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t result=(int32_t)gdl_call_i4(0x8011DFA8u,GVAR(gaddr,s+0x54),stream_fd(s),buffer,count);
    if(result>=0) GVAR(uint32_t,s+0x50)+=(uint32_t)result;
    else GVAR(uint16_t,s+0x0c)&=0xefffu;
    return result;
}
int32_t gdl_swrite(gaddr s,gaddr buffer,uint32_t count)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    if(GVAR(uint16_t,s+0x0c)&0x100)
        gdl_call_i4(0x8011DF5Cu,GVAR(gaddr,s+0x54),stream_fd(s),0,2);
    gaddr reent=GVAR(gaddr,s+0x54);
    uint32_t fd=stream_fd(s);
    GVAR(uint16_t,s+0x0c)&=0xefffu;
    return (int32_t)gdl_call_i4(0x8011DFF4u,reent,fd,buffer,count);
}
int32_t gdl_sseek(gaddr s,int32_t offset,int32_t whence)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t result=(int32_t)gdl_call_i4(0x8011DF5Cu,GVAR(gaddr,s+0x54),stream_fd(s),(uint32_t)offset,(uint32_t)whence);
    if(result==-1) GVAR(uint16_t,s+0x0c)&=0xefffu;
    else {
        GVAR(uint32_t,s+0x50)=(uint32_t)result;
        GVAR(uint16_t,s+0x0c)|=0x1000u;
    }
    return result;
}
int32_t gdl_sclose(gaddr s)
{
    return (int32_t)gdl_call_i4(0x8011DF18u,GVAR(gaddr,s+0x54),stream_fd(s),0,0);
}
