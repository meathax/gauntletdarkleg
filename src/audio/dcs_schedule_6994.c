/* 0x800D6994: start the shared timer when a DCS slot is occupied, otherwise close the prepared QIO. */
#include "audio/dcs_schedule_6994.h"

#include "gdl_guest.h"

#define W(a) GVAR(uint32_t, (a))

enum {
    DCS6994_TIMER_START = 0x8020E470u,
    DCS6994_FIFO_MODE = 0x8020FCF0u,
    DCS6994_TIMER_SLOTS = 0x8020FDC0u,
    DCS6994_TIMER_CALLBACK = 0x800D6994u,
    DCS6994_TIMER_START_FN = 0x800C918Cu,
    DCS6994_QIO_CLOSE_FN = 0x800E92D4u,
    DCS6994_QIO_CALLBACK = 0x800D6A24u
};

static uint64_t dcs6994_call1(uint32_t fn, uint32_t arg)
{
    gdl_guest_regs regs = { 0 };

    regs.a[0] = arg;
    regs.a64[0] = (uint64_t)(int64_t)(int32_t)arg;
    regs.a64_mask = 1u;
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint64_t dcs6994_body(void)
{
    for (uint32_t slot = 0u; slot < 3u; ++slot) {
        const gaddr entry = DCS6994_TIMER_SLOTS + slot * 0x84u;
        if (W(entry + 4u) != 0u) {
            W(DCS6994_TIMER_START + 8u) = DCS6994_TIMER_CALLBACK;
            W(DCS6994_TIMER_START + 0xCu) = 0u;
            W(DCS6994_TIMER_START + 0x10u) = 0x2000u;
            return dcs6994_call1(DCS6994_TIMER_START_FN, DCS6994_TIMER_START);
        }
    }

    const gaddr state = DCS6994_FIFO_MODE;
    const gaddr qio = state + 0x5Cu;
    W(state + 0x10u) = 0u;
    const uint32_t input_context = W(state + 0x18u);
    W(qio + 0x1Cu) = DCS6994_QIO_CALLBACK;
    W(qio + 0x20u) = state;
    W(qio + 0x0Cu) = input_context;
    return dcs6994_call1(DCS6994_QIO_CLOSE_FN, qio);
}

uint64_t DcsSchedule6994(void)
{
    (void)gdl_guest_frame(0x18u);
    const uint64_t result = dcs6994_body();
    gdl_guest_frame_release();
    return result;
}
