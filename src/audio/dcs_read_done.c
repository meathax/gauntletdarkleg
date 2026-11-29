/* Convert a completed 0xC000-byte read into a queued DCS transaction. */
#include "audio/dcs_read_done.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))

static void dcs_read_done_error(gaddr transaction, uint16_t error_code)
{
    gdl_guest_regs error = { { 0u, 0u, 0u, 0u } };
    error.a[0] = transaction;
    error.a[1] = DCS_READ_DONE_ERROR_RESULT;
    error.a[2] = error_code;
    gdl_guest_call(DCS_READ_DONE_ASYNC_ERROR, &error);
}

void DcsReadDone(gaddr transaction)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if ((W(transaction + 0x14u) & 0xFFu) != 0u) {
        dcs_read_done_error(transaction, DCS_READ_DONE_STATUS_ERROR);
        return;
    }

    gdl_guest_regs allocate = { { 0u, 0u, 0u, 0u } };
    allocate.a[0] = transaction;
    gdl_guest_call(DCS_READ_DONE_ALLOC, &allocate);
    gaddr entry = allocate.v0;
    if (entry == 0u) {
        dcs_read_done_error(transaction, DCS_READ_DONE_ALLOC_ERROR);
        return;
    }

    H(entry + 0x40u) = 0x55E9u;
    W(entry + 0x24u) = 0x7D00u;
    W(entry + 0x1Cu) = DCS_READ_DONE_TIMEOUT;
    W(entry + 0x38u) = 1u;
    W(entry + 0x28u) = 1u;
    H(entry + 0x2Eu) = 1u;
    W(entry + 0x20u) = entry;
    W(entry + 0x0Cu) = DCS_READ_DONE_CONTINUE;
    W(entry + 0x10u) = entry;

    gaddr reply = W(transaction + 0x24u);
    W(entry + 0x5Cu) = transaction;
    W(entry + 0x58u) = reply;

    gdl_guest_regs post = { { 0u, 0u, 0u, 0u } };
    post.a[0] = entry;
    gdl_guest_call(DCS_READ_DONE_POST, &post);
}
