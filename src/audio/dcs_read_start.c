/* Start the DCS 0xC000-byte asynchronous read, or publish EB00 on a busy status. */
#include "audio/dcs_read_start.h"

#define W(a) GVAR(uint32_t, (a))

void DcsReadStart(gaddr transaction)
{
    if ((W(transaction + 0x14u) & 0xFFu) != 0u) {
        gdl_guest_regs error = { { 0u, 0u, 0u, 0u } };
        error.a[0] = transaction;
        error.a[1] = 2u;
        error.a[2] = 0xEB00u;
        gdl_guest_call(DCS_READ_START_ASYNC_ERROR, &error);
        return;
    }

    W(transaction + 0x10u) = 0u;
    W(transaction + 0x1Cu) = DCS_READ_START_READ_DONE;

    gaddr context = W(transaction + 0x20u);
    gdl_guest_regs read = { { 0u, 0u, 0u, 0u } };
    read.a[0] = transaction;
    read.a[1] = W(context + 0x10u);
    read.a[2] = 0xC000u;
    gdl_guest_call(DCS_READ_START_QIO_READ, &read);
}
