/* Boot-time arena initialization and formatted operator-text callbacks. */
#include "os/heap_extra.h"
#define U32(a) GVAR(uint32_t,(a))
#define S8(a) GVAR(int8_t,(a))

/* 0x800CDA18  A fatal heap setup error stops at a debugger BREAK. It never returns. */
_Noreturn void HeapFatal(gaddr message) { (void)message; __builtin_trap(); }

/* 0x800CE5F4  Initialize five pools from the configuration template, allocate
 * arena records, and assign at most one pool the remaining boot memory.
 * An already initialized heap keeps its allocations and resets each arena. */
void HeapInit(void) {
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x40);
    U32(frame+0x10)=0xffffffffu;
    uint32_t sr=gdl_call_i4(FN_OS_SETSR,0x7f00,0,0,0);
    if(U32(G_HEAP_BREAK)==0) {
        OsStackSize(0);
        for(uint32_t i=0;i<5;i++) {
            gaddr cfg=0x8013E674u+i*16, pool=G_HEAP_POOLS+i*0x1c;
            U32(pool)=U32(cfg);
            int32_t size=(int32_t)OsConfigValue(U32(cfg+8),U32(cfg+12));
            gaddr arena=OsStackSize(0x314);
            U32(arena+0x88)=pool;U32(arena+0x90)=0;U32(arena+0x8c)=0;
            if((uint32_t)(U32(pool)-2)<2) U32(arena+0x8c)=1;
            U32(pool+4)=arena;U32(U32(cfg+4))=arena;
            if(size<0) {
                if((int32_t)U32(frame+0x10)>=0) HeapFatal(0x8013E744u);
                U32(frame+0x10)=i;
            } else if(size!=0) {
                U32(pool+8)=OsStackSize(size);U32(pool+0xc)=(uint32_t)size;
            }
        }
        if((int32_t)U32(frame+0x10)>=0) {
            uint32_t stack=OsConfigValue(0x8013E72Cu,0x10000);
            uint32_t end=OsConfigValue(0x8013E738u,frame+0x10)-stack-0x100;
            uint32_t size=(end-OsStackSize(0))&~7u;
            gaddr pool=G_HEAP_POOLS+U32(frame+0x10)*0x1c;
            U32(pool+8)=OsStackSize((int32_t)size);U32(pool+0xc)=size;
            if(U32(pool+8)==0) HeapFatal(0x8013E764u);
        }
    }
    for(uint32_t i=0;i<5;i++) {
        gaddr arena=U32(G_HEAP_POOLS+i*0x1c+4);
        if(arena) OsArenaReset(arena);
    }
    U32(G_REENT_PTR)=U32(0x8021D2B0u);
    gdl_call_i4(FN_OS_SETSR,sr,0,0,0);
    gdl_guest_frame_release();
}

/* 0x800CE9BC  Formatter output callback. A segment exactly matching
 * %%HEX%% changes the text color. Otherwise render (unless measuring), then
 * advance the state's x coordinate by the segment's measured width. */
int32_t OsTextSegment(gaddr state,gaddr text,int32_t length) {
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x90);
    if(length>=5 && S8(text)=='%' && S8(text+1)=='%') {
        uint32_t value=gdl_call_i4(0x8011C3F0u,text+2,frame+0x68,16,0);
        gaddr end=U32(frame+0x68);
        if(end>text+2 && end-text+2==(uint32_t)length && S8(end)=='%' && S8(end+1)=='%') {
            U32(state+8)=value;gdl_guest_frame_release();return 0;
        }
    }
    uint32_t count=(uint32_t)length<81u?(uint32_t)length:80u;
    OsMemcpy(GPTR(void,frame+0x10),GPTR(void,text),(int32_t)count);
    GVAR(uint8_t,frame+0x10+count)=0;
    if(U32(state+0xc)==0)
        gdl_call_i4(0x800DF8A8u,U32(state+4),U32(state),frame+0x10,U32(state+8));
    uint32_t width=gdl_call_i4(0x800DF5C8u,frame+0x10,U32(state+8),0,0);
    U32(state+4)+=width;
    gdl_guest_frame_release();return length;
}

/* 0x800CEAF0  Format operator text at (x,y), centering when x is negative.
 * args points to the original o32 variadic words. The first pass only measures. */
int32_t OsTextFormat(int32_t x,int32_t y,int32_t color,gaddr format,gaddr args) {
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame=gdl_guest_frame(0x40);
    U32(frame+0x1c)=(uint32_t)x;U32(frame+0x20)=(uint32_t)color;
    gdl_guest_regs call={0};
    call.a[0]=0x800CE9BCu;call.a[1]=frame+0x18;call.a[2]=0;call.a[3]=format;
    call.stack[0]=args;call.stack_words=1;
    if(x<0) {
        U32(frame+0x24)=1;U32(frame+0x1c)=0;
        gdl_guest_call(0x800F9900u,&call);
        int32_t centered=(int32_t)(U32(0x8021D324u)-U32(frame+0x1c))/2;
        U32(frame+0x1c)=centered<0?0:(uint32_t)centered;
        U32(frame+0x20)=(uint32_t)color;
    }
    U32(frame+0x18)=(uint32_t)y;U32(frame+0x24)=0;
    call.a[0]=0x800CE9BCu;call.a[1]=frame+0x18;call.a[2]=0;call.a[3]=format;call.stack[0]=args;
    gdl_guest_call(0x800F9900u,&call);
    gdl_guest_frame_release();return (int32_t)call.v0;
}

/* 0x800CD7D0: one right-shifting LFSR step with a caller-provided tap mask. */
uint32_t OsLfsrStep(gaddr state) {
    uint32_t old=U32(state);
    uint32_t next=old>>1;
    if(old&1u) next^=U32(state+4);
    U32(state)=next;
    return next;
}

/* 0x800CE2E8: default-arena synchronized free wrapper. */
void OsFreeDefaultR(gaddr ptr) {
    OsFreeR(U32(G_REENT_PTR),ptr);
}
