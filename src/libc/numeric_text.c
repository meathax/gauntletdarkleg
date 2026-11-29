#include "numeric_text.h"
/* These helpers return a suffix of a 128-byte scratch buffer. Sign output is
 * the caller's responsibility. The 16-bit helper intentionally uses signed
 * division for every format, including unsigned-looking format letters. */
static gaddr numeric_suffix(gaddr buffer,uint32_t value,uint32_t format,int narrow)
{
    uint8_t spec=(uint8_t)format;
    GVAR(uint8_t,buffer+127)=0;
    unsigned base;
    int decimal=spec=='d' || spec=='i';
    if(decimal || spec=='u') base=10;
    else if(spec=='o') base=8;
    else if(spec=='x' || spec=='X') base=16;
    else return buffer+127;
    int pos=126;
    if(decimal) {
        int negative=narrow ? (int16_t)value<0 : (int32_t)value<0;
        if(negative) value=0u-value;
        if(!narrow && value==0x80000000u) {
            GVAR(uint8_t,buffer+(uint32_t)pos--)=GVAR(uint8_t,0x80150E50u);
            value=0x0CCCCCCCu;
        }
    }
    gaddr digits=spec=='X' ? 0x80150E60u : 0x80150E48u;
    do {
        int32_t remainder;
        if(narrow) {
            int32_t signed_value=(int16_t)value;
            remainder=signed_value%(int32_t)base;
            value=(uint32_t)(signed_value/(int32_t)base);
        } else {
            remainder=(int32_t)(value%base);
            value/=base;
        }
        GVAR(uint8_t,buffer+(uint32_t)pos--)=GVAR(uint8_t,digits+(uint32_t)remainder);
    } while(value!=0);
    return buffer+(uint32_t)(pos+1);
}
gaddr libc_80117f48(gaddr buffer,uint32_t value,uint32_t format){return numeric_suffix(buffer,value,format,0);}
gaddr libc_801180d4(gaddr buffer,uint32_t value,uint32_t format){return numeric_suffix(buffer,value,format,1);}
