/* 0x800D6A24: consume a queued DCS input and either continue QIO close or finish the reply. */
#include "audio/dcs_qio_callback_6a24.h"

#include "gdl_guest.h"

#define W32(a) GVAR(uint32_t, (a))
#define H16(a) GVAR(uint16_t, (a))

enum {
    DCS6A24_Q2_HEAD = 0x8020FCE8u,
    DCS6A24_Q2_TAIL = 0x8020FCECu,
    DCS6A24_GLOBAL_FCE0 = 0x8020FCE0u,
    DCS6A24_GLOBAL_FCE4 = 0x8020FCE4u,
    DCS6A24_QIO_CLOSE = 0x800E92D4u,
    DCS6A24_AST = 0x800DAA2Cu
};

static uint64_t dcs6a24_call1(uint32_t fn, uint64_t a0)
{
    gdl_guest_regs regs = { 0 };

    regs.a[0] = (uint32_t)a0;
    regs.a64[0] = a0;
    regs.a64_mask = 1u;
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint64_t dcs6a24_call2(uint32_t fn, uint64_t a0, uint64_t a1)
{
    gdl_guest_regs regs = { 0 };

    regs.a[0] = (uint32_t)a0;
    regs.a[1] = (uint32_t)a1;
    regs.a64[0] = a0;
    regs.a64[1] = a1;
    regs.a64_mask = 3u;
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint64_t dcs6a24_body(uint64_t qio_context64)
{
    const gaddr qio = (gaddr)qio_context64;
    gaddr state = W32(qio + 0x20u);
    const int32_t index = (int32_t)W32(state + 0x10u);
    /* Raw caches both pointers before the store; index 25 aliases QIO+0x20 and index 16 aliases state+0x58. */
    const gaddr reply = W32(state + 0x58u);

    W32(state + (gaddr)(uint32_t)index * 4u + 0x18u) = UINT32_MAX;
    W32(state + 0x10u) = (uint32_t)(index + 1);

    while ((int32_t)W32(state + 0x10u) < (int32_t)W32(state + 0x0Cu)) {
        const int32_t next = (int32_t)W32(state + 0x10u);
        const uint32_t entry = W32(state + (gaddr)(uint32_t)next * 4u + 0x18u);

        if ((int32_t)entry >= 0) {
            W32(qio + 0x0Cu) = entry;
            return dcs6a24_call1(DCS6A24_QIO_CLOSE, qio_context64);
        }

        W32(state + 0x10u) = (uint32_t)(next + 1);
    }

    W32(DCS6A24_GLOBAL_FCE4) = 0u;
    W32(DCS6A24_GLOBAL_FCE0) = 0u;
    W32(DCS6A24_Q2_TAIL) = 0u;
    W32(DCS6A24_Q2_HEAD) = 0u;
    W32(state + 0x0Cu) = 0u;
    W32(state + 0x10u) = 0u;
    H16(state + 0x06u) = 0u;
    W32(state + 0x14u) = 0u;

    const uint16_t count = H16(reply + 0x18u);
    const uint32_t callback = W32(reply + 0x1Cu);
    W32(reply + 0x14u) = count == 0u ? 1u : 2u;

    uint64_t result = count;
    if (callback != 0u) {
        result = dcs6a24_call2(DCS6A24_AST, 0u,
                               (uint64_t)(int64_t)(int32_t)reply);
    }

    H16(state) = 0u;
    return result;
}

uint64_t DcsQioCallback6A24(uint64_t qio_context64)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)gdl_guest_frame(0x18u);
    const uint64_t result = dcs6a24_body(qio_context64);
    gdl_guest_frame_release();
    return result;
}
