/* Transfer-completion callback installed by DcsReadComplete at 0x800D5388. */
#include "audio/dcs_read_transfer.h"
#include "engine/gdl_engine.h"

#define W32(a) GVAR(uint32_t, (a))
#define H16(a) GVAR(uint16_t, (a))

enum {
    DTR_GLOBAL_LAST_TIMER = 0x8020E24Cu,
    DTR_GLOBAL_TIMER_STATE = 0x8020E250u,
    DTR_GLOBAL_CHECKSUM = 0x8020E28Cu
};

static uint64_t dtr_signext32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t dtr_call0(gaddr function)
{
    gdl_guest_regs regs = { 0 };
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint64_t dtr_call1(gaddr function, uint64_t a0)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a64[0] = a0;
    regs.a64_mask = 1u;
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint64_t dtr_call3(gaddr function, uint64_t a0, uint32_t a1, uint32_t a2)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a64[0] = a0;
    regs.a[1] = a1;
    regs.a64[1] = a1;
    regs.a[2] = a2;
    regs.a64[2] = a2;
    regs.a64_mask = 7u;
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint64_t dtr_error(uint64_t previous, uint32_t status, uint32_t code)
{
    return dtr_call3(DCS_READ_TRANSFER_ASYNC_ERROR, previous, status, code);
}

static uint64_t dtr_body(uint64_t transaction64)
{
    const gaddr transaction = (gaddr)transaction64;

    /* MIPS64 ADDIU sign-extends the low-word sum; dirty a0 high bits are discarded. */
    (void)dtr_call1(DCS_READ_TRANSFER_TIMER_STOP,
                    dtr_signext32((uint32_t)transaction64 + 0x14u));

    const uint32_t timer_state = W32(DTR_GLOBAL_TIMER_STATE);
    const uint16_t status = H16(transaction + 0x30u);
    const uint64_t previous64 = dtr_signext32(W32(transaction + 0x5Cu));
    W32(DTR_GLOBAL_LAST_TIMER) = timer_state;

    if (status != 1u || H16(transaction + 0x2Cu) != H16(DTR_GLOBAL_CHECKSUM)) {
        const uint32_t error_status = status == 3u ? 3u : 2u;
        (void)dtr_call1(DCS_READ_TRANSFER_FREE, transaction64);
        return dtr_error(previous64, error_status, DCS_READ_TRANSFER_STATUS_ERROR);
    }

    (void)dtr_call1(DCS_READ_TRANSFER_FREE, transaction64);
    const uint64_t allocation64 = dtr_call0(DCS_READ_TRANSFER_ALLOC);
    if (allocation64 == 0u)
        return dtr_error(previous64, 2u, DCS_READ_TRANSFER_ALLOC_ERROR);

    const gaddr entry = (gaddr)allocation64;
    const gaddr previous = (gaddr)previous64;
    H16(entry + 0x40u) = 0x55E9u;
    W32(entry + 0x24u) = 0x7D00u;
    W32(entry + 0x1Cu) = DCS_READ_TRANSFER_TIMEOUT_CALLBACK;
    W32(entry + 0x38u) = status;
    W32(entry + 0x28u) = status;
    H16(entry + 0x2Eu) = status;
    W32(entry + 0x20u) = entry;
    W32(entry + 0x0Cu) = DCS_READ_TRANSFER_NEXT_CALLBACK;
    W32(entry + 0x10u) = entry;

    /* Raw loads previous+0x24 before storing +0x5c; +0x58 is the Post JAL delay slot. */
    const uint32_t previous_reply = W32(previous + 0x24u);
    W32(entry + 0x5Cu) = (uint32_t)previous64;
    W32(entry + 0x58u) = previous_reply;
    return dtr_call1(DCS_READ_TRANSFER_POST, allocation64);
}

/* 0x800D5680: finish a read transfer and queue its final acknowledgement. */
uint64_t DcsReadCompleteTransferCallback(uint64_t transaction)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);
    const uint64_t result = dtr_body(transaction);
    gdl_guest_frame_release();
    return result;
}
