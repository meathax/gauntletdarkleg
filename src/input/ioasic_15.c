#include "input/ioasic.h"
#ifdef GDL_NATIVE_AUDIO_INPUT
#include "native_audio_input.h"
#include "native_save_kernel.h"
#endif

#define FN_IOASIC_READY_CHECK 0x800DAA20u
#define FN_IOASIC_DRIVER_STATUS 0x800DACC8u
#define FN_IOASIC_DCS_STOP 0x800D67D8u

int64_t ioasic_800d38a4(void)
{
    int64_t ready = (int64_t)(int32_t)gdl_call_i4(FN_IOASIC_READY_CHECK, 0u, 0u, 0u, 0u);

    if (ready != -1)
        return (int64_t)-1;
    int64_t driver = (int64_t)(int32_t)gdl_call_i4(FN_IOASIC_DRIVER_STATUS, 0u, 0u, 0u, 0u);
    if (driver != 0)
        return (int64_t)-1;
    if ((IA_U16(0x8020FCF0u) & 1u) == 0u)
        return (int64_t)-2;

    IA_U16(0x8020FCF0u) |= 8u;
#ifdef GDL_NATIVE_AUDIO_INPUT
    if (gdl_native_services_enabled()) {
        if (gdl_native_dcs_reset(true))
            (void)gdl_native_dcs_reset(false);
    } else {
#endif
        (void)gdl_call_i4(FN_IOASIC_DCS_STOP, 0u, 0u, 0u, 0u);
#ifdef GDL_NATIVE_AUDIO_INPUT
    }
#endif
    return 0;
}
