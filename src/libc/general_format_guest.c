#include "general_format_guest.h"
#include "gdl_fp.h"
#include "gdl_libc.h"
static gaddr general_format_return(gaddr result,uint32_t saved_f20)
{
    gdl_guest_fpr_write32(20u,saved_f20);
    gdl_guest_frame_release();
    return result;
}
/* 801188E4..80118B70: choose scientific or decimal formatting. */
gaddr gdl_general_format_guest(gaddr context, uint32_t bits, uint32_t precision,
                               gaddr buffer, uint32_t format, uint32_t flags)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    union { uint32_t u; float f; } value = {bits}, threshold = {0x38D1B717u};
    gaddr start = buffer;
    uint32_t magnitude=bits&0x7FFFFFFFu;
    int is_nan=(magnitude&0x7F800000u)==0x7F800000u && (magnitude&0x007FFFFFu)!=0;
    /* Match the raw prologue through 0x80118920 before its signaling compare. */
    const uint64_t saved_f20=gdl_guest_fpr_read64(20u);
    const uint64_t saved_s0=gdl_guest_gpr_read64(16u);
    const uint64_t saved_s1=gdl_guest_gpr_read64(17u);
    const uint64_t saved_s2=gdl_guest_gpr_read64(18u);
    const uint64_t saved_s3=gdl_guest_gpr_read64(19u);
    const uint64_t saved_s4=gdl_guest_gpr_read64(20u);
    const uint64_t saved_s5=gdl_guest_gpr_read64(21u);
    gaddr frame = gdl_guest_frame(0x58u);
    GVAR(uint64_t,frame+0x50u)=saved_f20;                 /* SDC1 f20,0x50(sp) */
    gdl_guest_fpr_write32(20u,bits);                      /* MTC1 a1,f20 */
    gdl_guest_fpr_write32(0u,0u);                         /* MTC1 zero,f0 */
    GVAR(uint32_t,frame+0x40u)=(uint32_t)saved_s4;       /* SW s4,0x40(sp) */
    const uint32_t live_s4=GVAR(uint32_t,frame+0x68u);   /* LW s4,0x68(sp) */
    GVAR(uint32_t,frame+0x44u)=(uint32_t)saved_s5;       /* SW s5,0x44(sp) */
    const uint32_t live_s5=GVAR(uint32_t,frame+0x6Cu);   /* LW s5,0x6c(sp) */
    GVAR(uint32_t,frame+0x3Cu)=(uint32_t)saved_s3;       /* SW s3,0x3c(sp) */
    GVAR(uint32_t,frame+0x34u)=(uint32_t)saved_s1;       /* SW s1,0x34(sp) */
    GVAR(uint32_t,frame+0x30u)=(uint32_t)saved_s0;       /* SW s0,0x30(sp) */
    GVAR(uint32_t,frame+0x38u)=(uint32_t)saved_s2;       /* SW s2,0x38(sp) */
    gdl_guest_gpr_out_set(16u,gdl_guest_gpr_read64(7u));
    gdl_guest_gpr_out_set(17u,gdl_guest_gpr_read64(6u));
    gdl_guest_gpr_out_set(18u,gdl_guest_gpr_read64(7u));
    gdl_guest_gpr_out_set(19u,gdl_guest_gpr_read64(4u));
    gdl_guest_gpr_out_set(20u,(uint64_t)(int64_t)(int32_t)live_s4);
    gdl_guest_gpr_out_set(21u,(uint64_t)(int64_t)(int32_t)live_s5);
    gdl_guest_gpr_out_set(29u,(uint64_t)(int64_t)(int32_t)frame);
    gdl_guest_fpr_out_set(0u,gdl_guest_fpr_read64(0u));
    gdl_guest_fpr_out_set(20u,gdl_guest_fpr_read64(20u));
    /* The RA save at 0x80118930 is the branch delay slot after this event. */
    gdl_guest_fp_instruction(is_nan?GDL_FP_INVALID:0u,0x80118924u);
    if (value.f < 0.0f) value.f = -value.f;
    if (value.f == 0.0f) {
        GVAR(uint8_t,buffer)='0'; GVAR(uint8_t,buffer+1u)=0;
        return general_format_return(start,(uint32_t)saved_f20);
    }
    int scientific = value.f <= threshold.f;
    if (!scientific) {
        gdl_guest_regs power = {0}; power.a[0] = precision;
        gdl_guest_call(0x8011B494u, &power);
        union { uint32_t u; float f; } limit = {power.f0};
        scientific = limit.f <= value.f;
    }
    if (scientific) {
        gdl_guest_regs exp = {0};
        exp.a[0]=context; exp.a[1]=buffer; exp.a[2]=value.u; exp.a[3]=precision-1u;
        exp.stack[0]=(uint32_t)(int32_t)(int8_t)format; exp.stack[1]=flags; exp.stack_words=2;
        gdl_guest_call(0x80118434u,&exp);
        return general_format_return(start,(uint32_t)saved_f20);
    }
    gdl_guest_regs convert = {0};
    convert.a[0]=context; convert.a[1]=value.u;
    convert.a[2]=value.f<1.0f?3u:2u; convert.a[3]=precision;
    convert.stack[0]=frame+0x20u; convert.stack[1]=frame+0x24u;
    convert.stack[2]=frame+0x28u; convert.stack_words=3;
    gdl_guest_call(0x8011DE44u,&convert);
    gaddr input=convert.v0;
    if (GVAR(uint32_t,frame+0x20u)==9999u) {
        gaddr result=gdl_guest(gdl_strcpy(GPTR(char,buffer),GPTR(char,input)));
        return general_format_return(result,(uint32_t)saved_f20);
    }
    while (GVAR(uint8_t,input)!=0 && (int32_t)GVAR(uint32_t,frame+0x20u)>0) {
        uint8_t byte=GVAR(uint8_t,input); input++;
        GVAR(uint8_t,buffer)=byte; buffer++; precision--;
        GVAR(uint32_t,frame+0x20u)--;
    }
    while ((int32_t)GVAR(uint32_t,frame+0x20u)>0 && (int32_t)precision>0) {
        GVAR(uint8_t,buffer)='0'; buffer++; precision--;
        GVAR(uint32_t,frame+0x20u)--;
    }
    if (!flags && GVAR(uint8_t,input)==0) {
        GVAR(uint8_t,buffer)=0; return general_format_return(start,(uint32_t)saved_f20);
    }
    if (buffer==start) {GVAR(uint8_t,buffer)='0'; buffer++;}
    GVAR(uint8_t,buffer)='.'; buffer++;
    while ((int32_t)GVAR(uint32_t,frame+0x20u)<0 && (int32_t)precision>0) {
        GVAR(uint8_t,buffer)='0'; buffer++; precision--;
        GVAR(uint32_t,frame+0x20u)++;
    }
    while (GVAR(uint8_t,input)!=0 && (int32_t)precision>0) {
        uint8_t byte=GVAR(uint8_t,input); input++;
        GVAR(uint8_t,buffer)=byte; buffer++; precision--;
    }
    if (flags) while ((int32_t)precision>0) {
        GVAR(uint8_t,buffer)='0'; buffer++; precision--;
    }
    GVAR(uint8_t,buffer)=0;
    return general_format_return(start,(uint32_t)saved_f20);
}
