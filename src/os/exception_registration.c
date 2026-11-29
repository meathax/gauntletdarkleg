#include <stdint.h>
#include "gdl_guest.h"
#define EXCEPTION_SET_STATUS 0x800111C8u
#define EXCEPTION_HANDLER_TABLE 0x8014F584u
typedef struct exception_live_args { uint64_t a0,a1,a2,a3; } exception_live_args;
static uint64_t exception_sx32(uint32_t v) { return (uint64_t)(int64_t)(int32_t)v; }
static uint64_t exception_register_core(uint64_t vector,uint64_t handler,uint64_t entry_a3,uint64_t entry_r2,exception_live_args *live)
{
    const gaddr frame=gdl_guest_frame(0x28u);
    uint64_t a0=vector,a1=handler,a2=vector,a3=entry_a3,result=0u;
    if(vector<56u) {
        const uint32_t row=EXCEPTION_HANDLER_TABLE+(uint32_t)vector*12u;
        const uint32_t storage_word_before=GVAR(uint32_t,row);
        gdl_guest_regs regs={0};
        regs.a64[0]=0x7F00u; regs.a64[1]=handler; regs.a64[2]=a2; regs.a64[3]=a3;
        regs.a64_mask=15u; regs.capture_a64=1u;
        gaddr callback=0u;
        gdl_guest_call_at(EXCEPTION_SET_STATUS,&regs,entry_r2,0x800F7B08u,frame);
        const uint64_t saved_status=regs.v0_64;
        a0=regs.a64[0]; a1=regs.a64[1]; a2=regs.a64[2]; a3=regs.a64[3];
        /* Load after OSSetSR so a live status hook replacement is honored. */
        callback=(gaddr)GVAR(uint32_t,row+4u);
        uint64_t callback_r2=saved_status;
        if(callback!=0u) {
            regs.a64[0]=exception_sx32(row);
            regs.a64[1]=handler;
            regs.a64[2]=a2; regs.a64[3]=a3;
            regs.a64_mask=15u; regs.capture_a64=1u;
            gdl_guest_call_at(callback,&regs,saved_status,0x800F7B20u,frame);
            callback_r2=regs.v0_64;
            result=callback_r2;
            a0=regs.a64[0]; a1=regs.a64[1]; a2=regs.a64[2]; a3=regs.a64[3];
        }
        /* This copy is delayed; the value was snapshotted before OSSetSR. */
        const gaddr storage=(gaddr)storage_word_before;
        if(storage!=0u) {
            if(result==0u) result=exception_sx32(GVAR(uint32_t,storage));
            GVAR(uint32_t,storage)=(uint32_t)handler;
        }
        regs.a64[0]=saved_status; regs.a64[1]=a1; regs.a64[2]=a2; regs.a64[3]=a3;
        regs.a64_mask=15u; regs.capture_a64=1u;
        gdl_guest_call_at(EXCEPTION_SET_STATUS,&regs,callback_r2,0x800F7B44u,frame);
        a0=regs.a64[0]; a1=regs.a64[1]; a2=regs.a64[2]; a3=regs.a64[3];
    }
    if(live) { live->a0=a0; live->a1=a1; live->a2=a2; live->a3=a3; }
    gdl_guest_frame_release();
    return result;
}
static void exception_publish_live(const exception_live_args *live)
{
    gdl_guest_gpr_out_set(4u,live->a0); gdl_guest_gpr_out_set(5u,live->a1);
    gdl_guest_gpr_out_set(6u,live->a2); gdl_guest_gpr_out_set(7u,live->a3);
}
/* 0x800F7AAC: register one handler in the 56-row exception table. */
uint64_t os_exception_register_handler(uint64_t vector,uint64_t handler,uint64_t entry_a2,uint64_t entry_a3)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    (void)entry_a2; /* raw code replaces a2 with a0 before any call */
    exception_live_args live={vector,handler,vector,entry_a3};
    const uint64_t result=exception_register_core(vector,handler,entry_a3,gdl_guest_entry_r2(),&live);
    exception_publish_live(&live);
    return result;
}
/* 0x800F81F0: install the boot exception handlers in raw call order. */
uint64_t os_exception_install_boot_handlers(uint64_t entry_a0,uint64_t entry_a1,uint64_t entry_a2,uint64_t entry_a3)
{
    static const uint32_t vectors[8]={2u,11u,12u,13u,14u,15u,40u,47u};
    static const uint32_t handlers[8]={
        0x800DD828u,0x800F7BF4u,0x800F7D34u,0x800F7DC4u,
        0x800F7E20u,0x800F7E88u,0x800F8078u,0x800F7F04u
    };
    exception_live_args live={entry_a0,entry_a1,entry_a2,entry_a3};
    uint64_t result=0u;
    uint64_t entry_r2=gdl_guest_entry_r2();
    (void)gdl_guest_frame(0x18u);
    for(unsigned i=0;i<8u;++i)
    {
        result=exception_register_core(vectors[i],exception_sx32(handlers[i]),live.a3,entry_r2,&live);
        entry_r2=result;
    }
    exception_publish_live(&live);
    gdl_guest_frame_release();
    return result;
}
