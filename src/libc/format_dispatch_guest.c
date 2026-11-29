#include "format_dispatch_guest.h"
/* 80118B70..80118C64: dispatch the low-byte format code, retaining raw FP bits. */
gaddr gdl_format_dispatch_guest_state(uint32_t context,gaddr buffer,uint32_t bits,uint32_t precision,uint32_t unused,uint32_t format,uint32_t flags,uint64_t caller_s3,uint64_t caller_ra)
{
    gdl_guest_frame(0x28u);
    gaddr frame=gdl_guest_stack_save();
    GVAR(uint32_t,frame+0x20u)=(uint32_t)gdl_guest_gpr_read64(16u);
    GVAR(uint32_t,frame+0x24u)=(uint32_t)caller_ra;
    uint32_t code=(uint8_t)format;
    gaddr target=0;
    gdl_guest_regs r={0};
    r.a[0]=context;r.a[1]=buffer;r.a[2]=bits;r.a[3]=precision;
    r.stack[0]=(uint32_t)(int32_t)(int8_t)format;r.stack[1]=flags;r.stack_words=2;
    if(code=='F'||code=='f') {
        target=0x801182A8u;
        r.stack[1]=precision?1u:flags;r.stack[2]=3;r.stack_words=3;
    } else if(code=='G'||code=='g') {
        target=0x801188E4u;r.a[1]=bits;r.a[2]=precision?precision:1u;r.a[3]=buffer;
    } else if(code=='E'||code=='e') target=0x80118434u;
    if(target) {
        /* Raw 80118B70 does MTC1 a2,f0 and saves its incoming S0 before
           replacing S0 with A1 (the output buffer) at 80118B78. */
        gdl_guest_fpr_write32(0u,bits);
        r.use_s0_64=1u;r.s0_64=buffer;
        if(target==0x801188E4u) {
            r.use_s2_64=1u;r.s2_64=(uint64_t)(int64_t)(int32_t)precision;
            r.use_s3_64=1u;r.s3_64=caller_s3;
            r.use_s4_64=1u;r.s4_64=(uint64_t)(int64_t)(int32_t)unused;
            /* The G/g arm calls 801188E4 at 80118C24.  Recreate its raw
               callback SP, return PC, and hidden V0 after sign extension. */
            r.use_callsite=1u;
            r.callsite_pc=0x80118C2Cu;
            r.callsite_sp=gdl_guest_stack_save();
            r.entry_r2=(uint64_t)(int64_t)(int32_t)(int8_t)format;
        }
        gdl_guest_call(target,&r);
    }
    gdl_guest_frame_release();return buffer;
}
gaddr gdl_format_dispatch_guest(uint32_t context,gaddr buffer,uint32_t bits,uint32_t precision,uint32_t unused,uint32_t format,uint32_t flags)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    return gdl_format_dispatch_guest_state(context,buffer,bits,precision,unused,format,flags,
                                           gdl_guest_gpr_read64(19u),
                                           gdl_guest_gpr_read64(31u));
}
