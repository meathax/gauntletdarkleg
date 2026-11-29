/* Original reentrant I/O adapters8011DECC..8011E040. */
#include "reent_io.h"
static int32_t reent_io_call(gaddr fn,gaddr reent,uint32_t a,uint32_t b,uint32_t c)
{
    GVAR(uint32_t,0x8021D420u)=0;
    uint32_t result=gdl_call_i4(fn,a,b,c,0);
    uint32_t error=GVAR(uint32_t,0x8021D420u);
    if(error!=0) GVAR(uint32_t,reent)=error;
    return (int32_t)result;
}
int32_t gdl_open_r(gaddr reent,gaddr path,uint32_t flags,uint32_t mode)
{ GDL_SAVED_OWN(0x00030000u);return reent_io_call(0x800EAE60u,reent,path,flags,mode);}
int32_t gdl_close_r(gaddr reent,int32_t fd)
{ GDL_SAVED_OWN(0x00030000u);return reent_io_call(0x800EAF10u,reent,(uint32_t)fd,0,0);}
int32_t gdl_lseek_r(gaddr reent,int32_t fd,int32_t offset,int32_t whence)
{ GDL_SAVED_OWN(0x00030000u);return reent_io_call(0x800EAF94u,reent,(uint32_t)fd,(uint32_t)offset,(uint32_t)whence);}
int32_t gdl_read_r(gaddr reent,int32_t fd,gaddr buffer,uint32_t count)
{ GDL_SAVED_OWN(0x00030000u);return reent_io_call(0x800EB328u,reent,(uint32_t)fd,buffer,count);}
int32_t gdl_write_r(gaddr reent,int32_t fd,gaddr buffer,uint32_t count)
{ GDL_SAVED_OWN(0x00030000u);return reent_io_call(0x800EB3DCu,reent,(uint32_t)fd,buffer,count);}
