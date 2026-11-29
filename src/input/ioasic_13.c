#include "input/ioasic.h"

#define FN_ASYNC_REQUEST_START 0x800E90F8u

int64_t ioasic_800d3634(uint32_t request)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t slot;
    uint32_t start_status;
    uint32_t offset;

    if (request == 0u)
        return (int64_t)-1;

    slot = IA_I32(0x8020FCFCu);
    if (slot >= 8)
        return (int64_t)-2;

    IA_U32(0x8020FD5Cu) = 0u;
    IA_U32(0x8020FD68u) = 0u;
    IA_U32(0x8020E488u) = request;
    IA_U32(0x8020E48Cu) = 0u;
    IA_U32(0x8020E490u) = 0u;

    start_status = (uint32_t)gdl_call_i4(FN_ASYNC_REQUEST_START,
                                          0x8020FD4Cu, 0x8020E488u, 0u, 0u);
    if ((start_status & 0xFFu) != 0u)
        return (int64_t)-3;

    while (IA_U32(0x8020FD60u) == 0u) {
    }
    if ((IA_U8(0x8020FD60u) & 0xFFu) != 0u)
        return (int64_t)-4;

    offset = (uint32_t)slot << 2;
    IA_U32(0x8020FD08u + offset) = IA_U32(0x8020FD58u);
    IA_U32(0x8020FD28u + offset) = IA_U32(0x8020E49Cu);
    IA_U32(0x8020FCFCu) = (uint32_t)(slot + 1);
    return 0;
}
