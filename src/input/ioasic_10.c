#include "input/ioasic.h"
#ifdef GDL_NATIVE_AUDIO_INPUT
#include "native_audio_input.h"
#include "native_save_kernel.h"
#endif

#define FN_DCS_FIFO_WRITE 0x800D4B38u
#define FN_DCS_STOP       0x800D67D8u

static void dcs_send(gaddr packet, uint32_t count)
{
#ifdef GDL_NATIVE_AUDIO_INPUT
    if (gdl_native_services_enabled())
        (void)gdl_native_dcs_submit(GPTR(const uint16_t, packet), count, 0, 0);
    else
#endif
        (void)gdl_call_i4(FN_DCS_FIFO_WRITE, packet, count, 0u, 0u);
}

/* 0x800D3268: send the DCS startup packets selected by the signed state word. */
void ioasic_800d3268(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);
    uint16_t *packet = GPTR(uint16_t, frame + 0x10u);

    packet[0] = 0x55AEu;
    packet[1] = 0x3F00u;
    dcs_send(frame + 0x10u, 2u);
    int32_t level = IA_I32(0x8020E270u);
    if (level != 0) {
        packet[0] = 0x55E0u;
        packet[1] = 0;
        packet[2] = 0;
        dcs_send(frame + 0x10u, 3u);
        level = IA_I32(0x8020E270u);
        if (level > 2) {
            packet[0] = 0x55E3u;
            packet[1] = 0;
            dcs_send(frame + 0x10u, 2u);
            level = IA_I32(0x8020E270u);
        }
        if (level > 3) {
            packet[0] = 0x55E4u;
            packet[1] = 0;
            dcs_send(frame + 0x10u, 2u);
        }
    }
    if ((IA_U16(0x8020FCF0u) & 1u) != 0) {
#ifdef GDL_NATIVE_AUDIO_INPUT
        if (gdl_native_services_enabled()) {
            if (gdl_native_dcs_reset(true))
                (void)gdl_native_dcs_reset(false);
        } else {
#endif
            (void)gdl_call_i4(FN_DCS_STOP, 0u, 0u, 0u, 0u);
#ifdef GDL_NATIVE_AUDIO_INPUT
        }
#endif
    }
    gdl_guest_frame_release();
}
