#include "ioasic_priv.h"
#ifdef GDL_NATIVE_AUDIO_INPUT
#include "native_audio_input.h"
#include "native_save_kernel.h"
#endif

#define FN_DCS_STATUS_READ 0x800CAF68u
#define FN_DCS_FIFO_WRITE  0x800D4B38u

static uint32_t dcs_status_read(uint32_t a1, uint32_t a2, uint32_t a3)
{
    return gdl_call_i4(FN_DCS_STATUS_READ, 0x4Au, a1, a2, a3);
}

/* 0x800D308C: send one of the two board-identification packets. */
int32_t ioasic_800d308c(int32_t mode, uint32_t a1, uint32_t a2, uint32_t a3)
{
    gaddr frame = gdl_guest_frame(0x20u);
    uint16_t *packet = GPTR(uint16_t, frame + 0x10u);

    if (mode == 0) {
        packet[0] = 0x55B1u;
        packet[1] = 0xAA55u;
    } else if (mode == 1) {
        packet[0] = 0x55B2u;
        packet[1] = 0xBB44u;
    } else {
        gdl_guest_frame_release();
        return -1;
    }

    (void)a1;
    uint32_t result = ioasic_800d3224(frame + 0x10u, 2u, a2, a3);
    gdl_guest_frame_release();
    return result != 0 ? 0 : -2;
}

/* 0x800D30E8: select, clamp, and send an 8-bit DCS command value. */
uint32_t ioasic_800d30e8(uint32_t value, uint32_t a1, uint32_t a2, uint32_t a3)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20u);

    if (value == 0xFFFFFFFFu) {
        value = dcs_status_read(a1, a2, a3) & 0xFFu;
    } else if (value == 0xFFFFFFFEu) {
        value = (uint32_t)((int32_t)dcs_status_read(a1, a2, a3) >> 8) & 0xFFu;
    } else if ((int32_t)value < 0) {
        value = 0;
    } else if (value >= 0x100u) {
        value = 0xFFu;
    }

    uint16_t command = (uint16_t)((value << 8) | ((~value) & 0xFFu));
    uint16_t *packet = GPTR(uint16_t, frame + 0x10u);
    packet[0] = 0x55AAu;
    packet[1] = command;
    (void)ioasic_800d3224(frame + 0x10u, 2u, a2, a3);
    gdl_guest_frame_release();
    return (command >> 8) & 0xFFu;
}

/* 0x800D3188: echo the low status byte and report whether the send succeeded. */
int32_t ioasic_800d3188(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    gaddr frame = gdl_guest_frame(0x20u);
    uint32_t value = dcs_status_read(a1, a2, a3) & 0xFFu;
    uint16_t *packet = GPTR(uint16_t, frame + 0x10u);
    packet[0] = 0x55AAu;
    packet[1] = (uint16_t)((value << 8) | ((~value) & 0xFFu));
    uint32_t result = ioasic_800d3224(frame + 0x10u, 2u, a2, a3);
    gdl_guest_frame_release();
    (void)a0;
    return result == 0;
}

/* 0x800D31D4: echo the high status byte and report whether the send succeeded. */
int32_t ioasic_800d31d4(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    gaddr frame = gdl_guest_frame(0x20u);
    uint32_t value = (uint32_t)((int32_t)dcs_status_read(a1, a2, a3) >> 8) & 0xFFu;
    uint16_t *packet = GPTR(uint16_t, frame + 0x10u);
    packet[0] = 0x55AAu;
    packet[1] = (uint16_t)((value << 8) | ((~value) & 0xFFu));
    uint32_t result = ioasic_800d3224(frame + 0x10u, 2u, a2, a3);
    gdl_guest_frame_release();
    (void)a0;
    return result == 0;
}

/* 0x800D3224: forward the FIFO buffer and count, forcing the helper's third argument to zero. */
uint32_t ioasic_800d3224(gaddr words, uint32_t count, uint32_t a2, uint32_t a3)
{
#ifdef GDL_NATIVE_AUDIO_INPUT
    if (gdl_native_services_enabled()) {
        (void)a2;
        (void)a3;
        return gdl_native_dcs_submit(GPTR(const uint16_t, words), count, 0, 0)
            ? count : 0u;
    }
#endif
    gdl_guest_frame(0x18u);
    uint32_t result = gdl_call_i4(FN_DCS_FIFO_WRITE, words, count, 0u, a3);
    gdl_guest_frame_release();
    (void)a2;
    return result;
}

#ifdef GDL_NATIVE_AUDIO_INPUT
static void ioasic_native_reply(uint16_t status, uint16_t reply, void *opaque)
{
    gaddr record = (gaddr)(uintptr_t)opaque;
    IA_U16(record + 0x18u) = reply;
    IA_U32(record + 0x14u) = status == 0u ? 1u : status;
}
#endif

/* 0x800D3240: optionally forward the packet without changing any argument registers. */
uint32_t ioasic_800d3240(gaddr words, uint32_t count, uint32_t enabled, uint32_t a3)
{
#ifdef GDL_NATIVE_AUDIO_INPUT
    if (gdl_native_services_enabled()) {
        (void)a3;
        if (enabled == 0)
            return 0;
        IA_U32(enabled + 0x0Cu) = enabled;
        IA_U32(enabled + 0x14u) = 0;
        IA_U16(enabled + 0x18u) = 0;
        return gdl_native_dcs_submit(GPTR(const uint16_t, words), count,
                                     ioasic_native_reply,
                                     (void *)(uintptr_t)enabled) ? count : 0u;
    }
#endif
    gdl_guest_frame(0x18u);
    if (enabled == 0) {
        gdl_guest_frame_release();
        return 0;
    }
    uint32_t result = gdl_call_i4(FN_DCS_FIFO_WRITE, words, count, enabled, a3);
    gdl_guest_frame_release();
    return result;
}
