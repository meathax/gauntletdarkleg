#include "fclose_guest.h"
#include "gdl_newlib.h"
#define W(a) GVAR(uint32_t,(a))
#define H(a) GVAR(uint16_t,(a))
/* 80118C74: close the callback and release each independently owned buffer. */
int32_t gdl_fclose_guest(gaddr stream)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if(!stream) return 0;
    if(!W(stream+0x54)) W(stream+0x54)=W(G_IMPURE_PTR);
    gaddr reent=W(stream+0x54);
    if(!W(reent+0x5C)) gdl_call_i4(0x8011926Cu,reent,0,0,0);
    if(!H(stream+0xC)) return 0;
    int32_t status=0;
    if(H(stream+0xC)&8u) status=(int32_t)gdl_call_i4(0x80118D84u,stream,0,0,0);
    gaddr close=W(stream+0x2C);
    if(close && (int32_t)gdl_call_i4(close,W(stream+0x1C),0,0,0)<0) status=-1;
    if(H(stream+0xC)&0x80u) gdl_call_i4(0x800CE160u,W(stream+0x54),W(stream+0x10),0,0);
    gaddr unget=W(stream+0x30);
    if(unget){
        if(unget!=stream+0x40) gdl_call_i4(0x800CE160u,W(stream+0x54),unget,0,0);
        W(stream+0x30)=0;
    }
    gaddr line=W(stream+0x44);
    if(line){
        gdl_call_i4(0x800CE160u,W(stream+0x54),line,0,0);
        W(stream+0x44)=0;
    }
    H(stream+0xC)=0;
    return status;
}
