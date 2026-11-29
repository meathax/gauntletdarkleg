#include "input/ioasic.h"
#ifdef GDL_NATIVE_AUDIO_INPUT
#include "native_audio_input.h"
#include "native_save_kernel.h"
#endif

#define FN_IOASIC_QUEUE_INSTALL 0x800D66D4u
#define FN_IOASIC_DCS_FIFO      0x800D4B38u
#define FN_IOASIC_QUEUE_START   0x800D5E98u

#define IA_DCS_FLAGS            0x8020FCF0u
#define IA_DCS_QUEUE_SLOTS      0x8020FD08u
#define IA_DCS_REQUEST          0x8020FD48u
#define IA_DCS_REQUEST_NUMBER   0x8020E298u
#define IA_DCS_QUEUE_NODES      0x8020FDC0u

int64_t ioasic_800d3704(uint32_t command, uint32_t enabled, uint32_t mode,
                        gaddr request)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t slot = -1;
    uint32_t request_number;

    if ((IA_U16(IA_DCS_FLAGS) & 1u) != 0u)
        return (int64_t)-1;

    for (int32_t i = 0; i < 8; ++i) {
        if (IA_I32(IA_DCS_QUEUE_SLOTS + (uint32_t)i * 4u) != -1) {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return (int64_t)-2;
    if (request == 0u)
        return (int64_t)-3;

    IA_U16(IA_DCS_FLAGS + 2u) = (uint16_t)mode;
    IA_U16(IA_DCS_FLAGS + 4u) = mode == 0u ? 0x100u : 0x200u;
    IA_U16(IA_DCS_FLAGS + 6u) = 0u;
    IA_U16(IA_DCS_FLAGS) = (uint16_t)((enabled != 0u ? 4u : 0u) | 1u);

    request_number = IA_U32(IA_DCS_REQUEST_NUMBER) + 1u;
    if (request_number == 0u)
        request_number = 1u;
    IA_U32(IA_DCS_REQUEST_NUMBER) = request_number;

    GPTR(uint32_t, request + 0x0Cu)[0] = request;
    GPTR(uint32_t, request + 0x14u)[0] = 0u;
    GPTR(uint16_t, request + 0x18u)[0] = 0u;
    GPTR(uint32_t, request + 0x08u)[0] = GPTR(uint32_t, request + 0x1Cu)[0];
    GPTR(uint32_t, request + 0x10u)[0] = request_number;
    IA_U32(IA_DCS_REQUEST) = request;

    for (uint32_t i = 0; i < 3u; ++i) {
        uint32_t node = IA_DCS_QUEUE_NODES + i * 0x84u;
        IA_U32(node + 0x24u) = 0u;
        IA_U32(node + 0x30u) = 0x800D677Cu;
        IA_U32(node + 0x34u) = node;
        (void)gdl_call_i4(FN_IOASIC_QUEUE_INSTALL, node, 0u, 0u, 0u);
    }

    gaddr frame = gdl_guest_frame(0x30u);
    uint16_t *packet = GPTR(uint16_t, frame + 0x10u);
    packet[0] = 0x55B3u;
    packet[1] = (uint16_t)(command & 0xFFu);
#ifdef GDL_NATIVE_AUDIO_INPUT
    if (gdl_native_services_enabled())
        (void)gdl_native_dcs_submit(packet, 2u, 0, 0);
    else
#endif
        (void)gdl_call_i4(FN_IOASIC_DCS_FIFO, frame + 0x10u, 2u, 0u, 0u);
    packet[0] = 0x55D6u;
#ifdef GDL_NATIVE_AUDIO_INPUT
    if (gdl_native_services_enabled())
        (void)gdl_native_dcs_submit(packet, 1u, 0, 0);
    else
#endif
        (void)gdl_call_i4(FN_IOASIC_DCS_FIFO, frame + 0x10u, 1u, 0u, 0u);
    packet[0] = 0x55E7u;
#ifdef GDL_NATIVE_AUDIO_INPUT
    if (gdl_native_services_enabled())
        (void)gdl_native_dcs_submit(packet, 1u, 0, 0);
    else
#endif
        (void)gdl_call_i4(FN_IOASIC_DCS_FIFO, frame + 0x10u, 1u, 0u, 0u);
    (void)gdl_call_i4(FN_IOASIC_QUEUE_START, 0u, 0u, 0u, 0u);
    gdl_guest_frame_release();
    return 0;
}
