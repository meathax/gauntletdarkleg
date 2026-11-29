/* DCS interrupt setup, exact original extent 0x800D6F94..0x800D6FDC. */
#include "audio/dcs_interrupt_init.h"
#include "os/gdl_os.h"

void DcsInterruptInit(void)
{
    (void)gdl_call_i4(FN_TIMER_STOP, DCS_INT_TIMER, 0, 0, 0);
    uint32_t previous_mask = gdl_call_i4(FN_INTR_SWAP, 0x7F00u, 0, 0, 0);
    uint16_t control = gdl_hw_read16(DCS_PORT_CTRL);
    gdl_hw_write16(DCS_PORT_CTRL, (uint16_t)(control | 8u));
    (void)gdl_call_i4(FN_INTR_SWAP, previous_mask, 0, 0, 0);
}
