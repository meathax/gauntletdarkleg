/* 0x8011D09C: formatted stream scanner, full original extent through 0x8011DBB8.
 * Guest stack layout and original conversion/stream ordering are retained.
 */
#include "gdl_guest.h"
#define W(a) GVAR(uint32_t,(a))
#define B(a) GVAR(uint8_t,(a))
#define SB(a) GVAR(int8_t,(a))
static int refill(gaddr stream) { return (int32_t)gdl_call_i4(0x8011B854u,stream,0,0,0); }
static void pushback(int32_t ch,gaddr stream) { (void)gdl_call_i4(0x8011E524u,(uint32_t)ch,stream,0,0); }
static uint32_t classify(int32_t ch) { return B(0x80150D41u+(uint32_t)ch); }
static gaddr next_arg(gaddr *args) { *args=(*args+3u)&~3u;gaddr p=W(*args);*args+=4u;return p; }
static int64_t word_value(uint32_t x) { return (int64_t)(int32_t)x; }
static void consume(gaddr stream) { uint32_t n=W(stream+4),p=W(stream);W(stream+4)=n-1u;W(stream)=p+1u; }

int32_t gdl_scan_guest(gaddr stream,gaddr format,gaddr args)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x2B8u),set=frame+0x10u,buffer=frame+0x110u;
    uint32_t consumed=0,flags=0,width=0,base=0;int kind=0;int32_t ch,result;
    W(frame+0x270)=format;W(frame+0x274)=0;W(frame+0x278)=0;
    for (;;) {
        gaddr fmt=W(frame+0x270);ch=SB(fmt);W(frame+0x270)=fmt+1u;
        if(!ch)goto matched;
        if(classify(ch)&8u) {
            for(;;) {
                if((int32_t)W(stream+4)<=0 && refill(stream))goto matched;
                if(!(classify(B(W(stream)))&8u))break;
                ++consumed;consume(stream);
            }
            continue;
        }
        if(ch!='%')goto literal;
        flags=0;width=0;
        for(;;) {
            fmt=W(frame+0x270);ch=SB(fmt);W(frame+0x270)=fmt+1u;
            if(ch==0)goto eof;
            if(ch=='%')goto literal;
            if(ch=='*'){flags|=8u;continue;}
            if(ch=='l'){flags|=1u;continue;}
            if(ch=='L'){flags|=2u;continue;}
            if(ch=='h'){flags|=4u;continue;}
            if(ch>='0'&&ch<='9'){width=width*10u+(uint32_t)ch-'0';continue;}
            switch(ch) {
            case 'i':kind=3;base=0;W(frame+0x278)=0x8011C3F0u;break;
            case 'O':flags|=1u; /* fall through */
            case 'o':kind=3;base=8;W(frame+0x278)=0x8011C658u;break;
            case 'u':kind=3;base=10;W(frame+0x278)=0x8011C658u;break;
            case 'p':flags|=0x10u; /* fall through */
            case 'X':case 'x':flags|=0x100u;kind=3;base=16;W(frame+0x278)=0x8011C658u;break;
            case 'E':case 'G':case 'e':case 'f':case 'g':kind=4;break;
            case 's':kind=2;break;
            case '[':W(frame+0x270)=gdl_call_i4(0x8011DBB8u,set,W(frame+0x270),0,0);flags|=0x20u;kind=1;break;
            case 'c':flags|=0x20u;kind=0;break;
            case 'n':
                if(!(flags&8u)){gaddr dst=next_arg(&args);if(flags&4u)GVAR(uint16_t,dst)=(uint16_t)consumed;else W(dst)=consumed;}
                goto next_format;
            case 'D':flags|=1u; /* fall through */
            case 'd':kind=3;base=10;W(frame+0x278)=0x8011C3F0u;break;
            default:if(classify(ch)&1u)flags|=1u;kind=3;base=10;W(frame+0x278)=0x8011C3F0u;break;
            }
            break;
        }
        if((int32_t)W(stream+4)<=0 && refill(stream))goto input_failure;
        if(!(flags&0x20u)) {
            while(classify(B(W(stream)))&8u) {
                ++consumed;uint32_t left=W(stream+4)-1u;W(stream+4)=left;
                if((int32_t)left>0)W(stream)=W(stream)+1u;
                else if(refill(stream))goto input_failure;
            }
        }
        if(kind==0) {
            if(!width)width=1;
            if(flags&8u) {
                uint32_t copied=0;
                for(;;) {
                    uint32_t available=W(stream+4);
                    if((uint64_t)word_value(available)>=(uint64_t)word_value(width)) {
                        copied+=width;uint32_t p=W(stream);W(stream+4)=available-width;W(stream)=p+width;consumed+=copied;break;
                    }
                    copied+=available;width-=available;W(stream)=W(stream)+available;
                    if(refill(stream)){consumed+=copied;if(!copied)goto input_failure;break;}
                }
            } else {
                gaddr dst=next_arg(&args);uint32_t copied=gdl_call_i4(0x8011E148u,dst,1u,width,stream);
                if(!copied)goto input_failure;consumed+=copied;W(frame+0x274)++;
            }
            continue;
        }
        if(kind==1 || kind==2) {
            if(!width)width=UINT32_MAX;
            uint32_t copied=0;gaddr dst=0,initial=0;
            if(!(flags&8u))initial=dst=next_arg(&args);
            for(;;) {
                uint8_t value=B(W(stream));int allowed=kind==1 ? SB(set+value)!=0 : !(classify(value)&8u);
                if(!allowed)break;
                --width;
                uint32_t left=W(stream+4)-1u,p=W(stream);W(stream+4)=left;
                if(!(flags&8u))B(dst++)=B(p);
                W(stream)=p+1u;++copied;
                if(!width)break;
                if((int32_t)W(stream+4)<=0 && refill(stream)) {
                    if(kind==1 && !copied)goto input_failure;
                    break;
                }
            }
            if(kind==1 && !copied)goto matched;
            if(!(flags&8u)){B(dst)=0;W(frame+0x274)++;copied=dst-initial;}
            consumed+=copied;continue;
        }
        /* Integer/float token acquisition is bounded by the original 349-byte buffer. */
        width-=1u;
        if((uint64_t)word_value(width)>=0x15Du)width=0x15Cu;
        width+=1u;flags|=kind==3?0x2C0u:0x3C0u;
        gaddr token_end=buffer;
        while(width) {
            uint8_t value=B(W(stream));int accept=0;
            if(kind==3) {
                if(value=='0') {
                    if(!base){base=8;flags|=0x100u;}
                    if(flags&0x200u)flags&=~0x2C0u;else flags&=~0x1C0u;
                    accept=1;
                } else if(value>='1'&&value<='7') {
                    base=(uint32_t)(int32_t)GVAR(int16_t,0x80151968u+base*2u);flags&=~0x1C0u;accept=1;
                } else if(value=='8'||value=='9') {
                    base=(uint32_t)(int32_t)GVAR(int16_t,0x80151968u+base*2u);
                    if((int32_t)base>=9){flags&=~0x1C0u;accept=1;}
                } else if((value>='A'&&value<='F')||(value>='a'&&value<='f')) {
                    if((int32_t)base>=11){flags&=~0x1C0u;accept=1;}
                } else if(value=='+'||value=='-') {
                    if(flags&0x40u){flags&=~0x40u;accept=1;}
                } else if(value=='x'||value=='X') {
                    if((flags&0x100u)&&token_end==buffer+1u){base=16;flags&=~0x100u;accept=1;}
                }
            } else {
                if(value>='0'&&value<='9'){flags&=~0xC0u;accept=1;}
                else if(value=='+'||value=='-'){if(flags&0x40u){flags&=~0x40u;accept=1;}}
                else if(value=='.'){if(flags&0x100u){flags&=~0x140u;accept=1;}}
                else if(value=='e'||value=='E'){if((flags&0x280u)==0x200u){flags=(flags&~0x300u)|0xC0u;accept=1;}}
            }
            if(!accept)break;
            B(token_end++)=value;
            uint32_t left=W(stream+4)-1u;W(stream+4)=left;
            if((int32_t)left>0)W(stream)=W(stream)+1u;
            else if(refill(stream))break;
            --width;
        }
        if(kind==3) {
            if(flags&0x80u){if(token_end>buffer)pushback(SB(token_end-1u),stream);goto matched;}
            int32_t last=SB(token_end-1u);
            if(last=='x'||last=='X'){--token_end;pushback(last,stream);}
            if(!(flags&8u)) {
                B(token_end)=0;uint32_t value=gdl_call_i4(W(frame+0x278),buffer,0,base,0);gaddr dst=next_arg(&args);
                if(!(flags&0x10u)&&(flags&4u))GVAR(uint16_t,dst)=(uint16_t)value;else W(dst)=value;
                W(frame+0x274)++;
            }
        } else {
            if(flags&0x80u) {
                if(flags&0x200u){while(token_end>buffer)pushback(SB(--token_end),stream);goto matched;}
                int32_t last=SB(--token_end);
                if(last!='e'&&last!='E'){pushback(last,stream);last=SB(--token_end);}
                pushback(last,stream);
            }
            if(!(flags&8u)) {
                B(token_end)=0;gdl_guest_regs call={{buffer,0,0,0}};gdl_guest_call(0x8011DDF8u,&call);
                gaddr dst=next_arg(&args);
                if(!(flags&1u)&&(flags&2u))GVAR(double,dst)=(double)gdl_bits_float(call.f0);else W(dst)=call.f0;
                W(frame+0x274)++;
            }
        }
        consumed+=token_end-buffer;
next_format:
        continue;
literal:
        if((int32_t)W(stream+4)<=0 && refill(stream))goto input_failure;
        ++consumed;
        if((int32_t)B(W(stream))!=ch)goto matched;
        consume(stream);
    }
input_failure:
    if(W(frame+0x274))goto matched;
eof:
    result=-1;goto done;
matched:
    result=(int32_t)W(frame+0x274);
done:
    gdl_guest_frame_release();return result;
}
