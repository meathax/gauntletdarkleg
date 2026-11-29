/* Exact 0x800D4F2C asynchronous DCS transfer setup. */
#include "audio/dcs_start_async.h"
#include "audio/dcs_post.h"
#include "os/gdl_os.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))

int32_t DcsStartAsync(uint64_t source, uint64_t control, uint64_t variant,
                      uint64_t count)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    if (W(DCSA_STATE) == 4u) return -1;

    if (count == 0u) {
        int32_t next = (int32_t)(W(DCSA_INDEX) + 1u);
        if (next >= 16) return -2;
    } else if (W(DCSA_FILE_SIZE) >= 0x4000u) {
        return -2;
    }

    if (source == 0u) return -3;
    if (control == 0u) return -4;
    if ((H(DCSA_PARAMS) & 1u) != 0u) return -5;

    W(DCSA_COMMAND) = variant != 0u ? 0x55D1u : 0x55D0u;
    W(DCSA_MODE) = (uint32_t)count;
    W(DCSA_STATE_SAVED) = W(DCSA_STATE);
    W(DCSA_RETRY) = 0u;
    (void)OsMemset(GPTR(void, DCSA_QUEUE_DESC), 0, 0x70);
    (void)OsMemset(GPTR(void, DCSA_QUEUE_STATE), 0, 0x14);

    uint16_t reset = gdl_hw_read16(DCSA_PORT_RESET);
    gdl_hw_write16(DCSA_PORT_RESET, (uint16_t)(reset | 0x000Au));
    reset = gdl_hw_read16(DCSA_PORT_RESET);
    gdl_hw_write16(DCSA_PORT_RESET, (uint16_t)(reset & 0xFFFBu));
    (void)gdl_call_i4(DCSA_FN_BUSY_DELAY, 1000u, 0u, 0u, 0u);
    reset = gdl_hw_read16(DCSA_PORT_RESET);
    gdl_hw_write16(DCSA_PORT_RESET, (uint16_t)(reset | 4u));

    uint32_t serial = W(DCSA_SERIAL) + 1u;
    W(DCSA_SERIAL) = serial;
    W(DCSA_SERIAL_SNAPSHOT) = W(DCSA_DATA_POINTER);
    if (serial == 0u) {
        serial = 1u;
        W(DCSA_SERIAL) = serial;
    }

    uint32_t control_data = W(control + 0x1Cu);
    W(control + 0x0Cu) = control;
    W(control + 0x14u) = 0u;
    H(control + 0x18u) = 0u;
    W(control + 8u) = control_data;
    W(control + 0x10u) = serial;
    W(DCSA_DESC_STATE) = DCSA_QUEUE_STATE;
    W(DCSA_DESC_CONTROL) = control;
    W(DCSA_DESC_CALLBACK) = DCSA_FN_READ_INIT_DONE;
    W(DCSA_SOURCE_ARG) = (uint32_t)source;
    W(DCSA_SOURCE_ARG + 4u) = 0u;
    W(DCSA_SOURCE_ARG + 8u) = 0u;

    gdl_guest_regs qio = { { DCSA_QUEUE_DESC, DCSA_SOURCE_ARG,
                              DCSA_GLOBAL_BASE, DCSA_GLOBAL_BASE } };
    gdl_guest_call(DCSA_FN_QIO_ARM, &qio);
    return (int32_t)qio.v0;
}
