#include "game_file_read_callback.h"

static void report_read_error(gaddr state, uint32_t status, gaddr format)
{
    gdl_call_i4(0x800f1ddcu, status, 0x80256ff0u, 80, 0);
    gdl_call_i4(0x800c4784u, 0x80135dfcu, state ? state + 0x18 : 0x80135e0cu, 0, 0);
    gdl_call_i4(0x800c486cu, format, 0x80256ff0u, 0, 0);
}

/* 0x800C5908. Accumulate the completed byte count, notify the consumer, then
   submit the next chunk or hand the request to the close callback. */
uint64_t GameFileReadCallback(gaddr io)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20);
    GVAR(gaddr, frame + 0x20) = io;
    gaddr state = GVAR(gaddr, io + 0x20);
    GVAR(gaddr, frame + 0x14) = state;
    uint32_t status = GVAR(uint32_t, io + 0x14);
    GVAR(uint32_t, frame + 0x10) = status;
    if ((status & 0xff) && status != 0x300c)
        report_read_error(state, status, 0x80135ee0u);

    state = GVAR(gaddr, frame + 0x14);
    io = GVAR(gaddr, frame + 0x20);
    if (!state) __builtin_trap(); /* LW at 0x800C59C8 faults at guest address 0x10. */
    GVAR(uint32_t, state + 0x10) += GVAR(uint32_t, io + 0x18);
    gaddr hook = GVAR(gaddr, state + 4);
    if (hook) gdl_call_i4(hook, state, 0, 0, 0);

    state = GVAR(gaddr, frame + 0x14);
    if (GVAR(uint32_t, state + 0x14))
        GVAR(uint32_t, frame + 0x10) = 0x300c;
    status = GVAR(uint32_t, frame + 0x10);
    if (status != 0x300c) {
        io = GVAR(gaddr, frame + 0x20);
        status = gdl_call_i4(0x800e8a1cu, io, GVAR(gaddr, state + 8),
                             GVAR(uint32_t, state + 12), 0);
        GVAR(uint32_t, frame + 0x10) = status;
        if ((status & 0xff) && status != 0x300c)
            report_read_error(GVAR(gaddr, frame + 0x14), status, 0x80135eecu);
    }
    uint64_t result = (uint64_t)(int64_t)GVAR(int32_t, frame + 0x10);
    if (result) {
        io = GVAR(gaddr, frame + 0x20);
        GVAR(gaddr, io + 0x1c) = 0x800c5884u;
        gdl_guest_regs close = {0};
        close.a[0] = GVAR(gaddr, frame + 0x20);
        gdl_guest_call(0x800e92d4u, &close);
        result = close.v0_64;
        GVAR(uint32_t, frame + 0x10) = (uint32_t)result;
    }
    gdl_guest_frame_release();
    return result;
}
