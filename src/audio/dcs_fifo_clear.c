#include "audio/dcs_fifo_clear.h"

#include "audio/dcs_post.h"
#include "audio/dcs_service_send.h"
#include "gdl_guest.h"

#include <stdint.h>

uint64_t DcsFifoClear(uint64_t count_arg, uint64_t entry_v0_64)
{
    const uint32_t count = (uint32_t)(count_arg & UINT64_C(0xFFFF));
    if (count == 0u) return entry_v0_64;

    const uint32_t limit = GVAR(uint16_t, DCS_FIFO_SIZE);
    if (count >= limit) return 0u;

    uint32_t index = 0u;
    do {
        gdl_hw_write16(DCS_PORT_DATA, 0u);
        if (GVAR(uint16_t, DCS_FIFO_MODE) == 0u)
            gdl_hw_write16(DCS_PORT_DATA, 0u);
        ++index;
    } while (index < count);
    return 0u;
}
