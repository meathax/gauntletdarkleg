#include "input/ioasic.h"

#define FN_IOASIC_DEVICE_UPDATE 0x800D4F2Cu

/* 0x800D3560: invoke the device updater in mode one. */
void ioasic_800d3560(uint32_t a0, uint32_t a1, uint32_t a2)
{
    (void)gdl_call_i4(FN_IOASIC_DEVICE_UPDATE, a0, a1, a2, 1u);
}
