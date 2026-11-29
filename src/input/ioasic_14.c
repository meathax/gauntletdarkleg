#include "input/ioasic.h"
#ifdef GDL_NATIVE_AUDIO_INPUT
#include "native_audio_input.h"
#include "native_save_kernel.h"
#endif

#define FN_IOASIC_DCS_FIFO_WRITE 0x800D4B38u

/* 0x800D390C: send command 0x55B3 with the low byte of the value. */
void ioasic_800d390c(uint32_t value)
{
    gaddr frame = gdl_guest_frame(0x20u);
    uint16_t *packet = GPTR(uint16_t, frame + 0x10u);

    packet[0] = 0x55B3u;
    packet[1] = (uint16_t)(value & 0xFFu);
#ifdef GDL_NATIVE_AUDIO_INPUT
    if (gdl_native_services_enabled())
        (void)gdl_native_dcs_submit(packet, 2u, 0, 0);
    else
#endif
        (void)gdl_call_i4(FN_IOASIC_DCS_FIFO_WRITE, frame + 0x10u, 2u, 0u, 0u);
    gdl_guest_frame_release();
}
