/* 0x800D677C: prepare a queue node when the FIFO mode permits it. */
#include "audio/dcs_queue_complete.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))

uint64_t DcsQueueComplete(gaddr transaction)
{
    gaddr node = W(transaction + 0x20u);

    W(node + 4u) = 0u;
    if ((H(DCS_FIFO_MODE) & 1u) == 0u) return 0u;

    uint32_t amount = (W(transaction + 0x14u) & 0xFFu) != 0u
                    ? 0u : W(transaction + 0x18u);
    W(node + 8u) = amount >> 1;
    W(node + 0xCu) = 0u;
    return DcsPush2(node);
}
