#include "input/ioasic.h"
#ifdef GDL_NATIVE_AUDIO_INPUT
#include "native_audio_input.h"
#include "native_save_kernel.h"

static void ioasic_diagnostic_complete(uint16_t status, uint16_t reply, void *opaque)
{
    gaddr record = (gaddr)(uintptr_t)opaque;
    IA_U16(record + 0x18u) = reply;
    IA_U32(record + 0x14u) = status == 0u ? 1u : status;
}
#endif

#define FN_IOASIC_DCS_DIAGNOSTIC 0x800D4168u

/* 0x800D3DF0: verify the DCS response with one-hot and complemented patterns. */
uint32_t ioasic_800d3df0(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50u);
    uint16_t *packet = GPTR(uint16_t, frame + 0x10u);
    uint32_t result = 0u;

    packet[0] = 0x008Au;
    IA_U32(frame + 0x34u) = 0u;

    for (uint32_t i = 0u; i < 16u; ++i) {
        packet[1] = (uint16_t)(1u << i);
#ifdef GDL_NATIVE_AUDIO_INPUT
        if (gdl_native_services_enabled()) {
            IA_U32(frame + 0x2Cu) = 0u;
            if (!gdl_native_dcs_submit(packet, 2u, ioasic_diagnostic_complete,
                                       (void *)(uintptr_t)(frame + 0x18u))) {
                result = 1u;
                break;
            }
        } else {
#endif
            (void)gdl_call_i4(FN_IOASIC_DCS_DIAGNOSTIC,
                              frame + 0x10u, 2u, frame + 0x18u, 0u);
#ifdef GDL_NATIVE_AUDIO_INPUT
        }
#endif
        while (IA_U32(frame + 0x2Cu) == 0u) {
            gdl_guest_idle();
        }
        if (IA_U32(frame + 0x2Cu) != 1u) {
            result = 1u;
            break;
        }
        if (IA_U16(frame + 0x30u) != (uint16_t)~packet[1]) {
            result = 1u;
            break;
        }
    }

    for (uint32_t i = 0u; i < 16u && result == 0u; ++i) {
        const uint16_t bit = (uint16_t)(1u << i);
        packet[1] = (uint16_t)~bit;
#ifdef GDL_NATIVE_AUDIO_INPUT
        if (gdl_native_services_enabled()) {
            IA_U32(frame + 0x2Cu) = 0u;
            if (!gdl_native_dcs_submit(packet, 2u, ioasic_diagnostic_complete,
                                       (void *)(uintptr_t)(frame + 0x18u))) {
                result = 1u;
                break;
            }
        } else {
#endif
            (void)gdl_call_i4(FN_IOASIC_DCS_DIAGNOSTIC,
                              frame + 0x10u, 2u, frame + 0x18u, 0u);
#ifdef GDL_NATIVE_AUDIO_INPUT
        }
#endif
        while (IA_U32(frame + 0x2Cu) == 0u) {
            gdl_guest_idle();
        }
        if (IA_U32(frame + 0x2Cu) != 1u) {
            result = 1u;
            break;
        }
        if (IA_U16(frame + 0x30u) != (uint16_t)~packet[1]) {
            result = 1u;
            break;
        }
    }

    gdl_guest_frame_release();
    return result;
}
