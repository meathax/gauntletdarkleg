/* Recovered newlib stream pool, 80119028 and 801190D0..801192F8. */
#include "stream_pool.h"
#define W(a) GVAR(uint32_t,(a))
#define H(a) GVAR(int16_t,(a))
int32_t gdl_fileno(gaddr stream) {
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (!W(stream+0x54)) W(stream+0x54)=W(G_IMPURE_PTR);
    gaddr r=W(stream+0x54);
    if (!W(r+0x5c)) gdl_call_i4(0x8011926cu,r,0,0,0);
    return H(stream+0xe);
}
gaddr gdl_moreglue(gaddr reent,uint32_t count) {
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t bytes=count*0x58u;
    gaddr p=gdl_call_i4(0x800ce120u,reent,bytes+12u,0,0);
    if (!p) return 0;
    W(p)=0;W(p+4)=count;W(p+8)=p+12;
    gdl_call_i4(0x800cd8d0u,p+12,0,bytes,0);
    return p;
}
gaddr gdl_sfp(gaddr reent) {
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    if (!W(reent+0x5c)) gdl_call_i4(0x8011926cu,reent,0,0,0);
    gaddr node=reent+0x1fc;
    for (;;) {
        uint32_t n=W(node+4)-1u;
        gaddr stream=W(node+8);
        while ((int32_t)n>=0) {
            if (!H(stream+0xc)) {
                H(stream+0xc)=1;H(stream+0xe)=-1;
                static const unsigned clear[]={0,8,4,0x10,0x14,0x18,0x30,0x34,0x44,0x48};
                for(unsigned i=0;i<sizeof(clear)/sizeof(clear[0]);i++) W(stream+clear[i])=0;
                W(stream+0x54)=reent;
                return stream;
            }
            n--;stream+=0x58;
        }
        if (!W(node)) {
            W(node)=gdl_call_i4(0x801190d0u,reent,4,0,0);
            if (!W(node)) {W(reent)=12;return 0;}
        }
        node=W(node);
    }
}
uint32_t gdl_sinit(gaddr reent) {
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    W(reent+0x60)=0x80119228u;W(reent+0x5c)=1;
    gdl_call_i4(0x80119078u,reent+0x208,4,0,reent);
    gdl_call_i4(0x80119078u,reent+0x260,8,1,reent);
    gdl_call_i4(0x80119078u,reent+0x2b8,10,2,reent);
    W(reent+0x1fc)=0;W(reent+0x200)=3;W(reent+0x204)=reent+0x208;
    return 3;
}
