#include <stdint.h>

#include "gdl_guest.h"
#include "os/timekeeper_watchdog.h"

#define TIMEKEEPER_DB5B8_HOOK_FIND 0x800CA394u
#define TIMEKEEPER_DB5B8_SET_INTERVAL 0x800DB430u
#define TIMEKEEPER_DB5B8_DISABLE_NAME 0x8014B20Cu
#define TIMEKEEPER_DB5B8_INTERVAL_NAME 0x8014B220u
#define TIMEKEEPER_DB5B8_FLAGS 0x8021D290u

static uint64_t timekeeper_db5b8_sign_extend_word(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t timekeeper_db5b8_hook_find(gaddr name)
{
    gdl_guest_regs regs = {0};
    regs.a[0] = name;
    regs.a64[0] = timekeeper_db5b8_sign_extend_word(name);
    regs.a[1] = 0u;
    regs.a64[1] = 0u;
    regs.a64_mask = 0x03u;
    gdl_guest_call(TIMEKEEPER_DB5B8_HOOK_FIND, &regs);
    return regs.v0_64;
}

/* 0x800DB5B8, raw extent [0x800DB5B8,0x800DB620). The boot caller passes no
 * arguments. The pinned hook list contains WATCHDOG_DISABLE=0 and
 * WATCHDOG_INTERVAL=3000; a runtime hook list can override either word. */
uint64_t timekeeper_800db5b8(void)
{
    (void)gdl_guest_frame(0x18u);

    uint64_t record = timekeeper_db5b8_hook_find(TIMEKEEPER_DB5B8_DISABLE_NAME);
    if (record != 0u) {
        const int32_t disabled = (int32_t)GVAR(uint32_t, (gaddr)record + 4u);
        if (disabled != 0) {
            gdl_guest_frame_release();
            /* The taken BNEZ at DB5DC executes its LUI delay slot at DB5E0. */
            return timekeeper_db5b8_sign_extend_word(0x80220000u);
        }
    }

    if ((GVAR(uint32_t, TIMEKEEPER_DB5B8_FLAGS) & 0x8000u) != 0u) {
        gdl_guest_frame_release();
        return 0x8000u;
    }

    record = timekeeper_db5b8_hook_find(TIMEKEEPER_DB5B8_INTERVAL_NAME);
    uint64_t interval = 3000u;
    if (record != 0u)
        interval = timekeeper_db5b8_sign_extend_word(
            GVAR(uint32_t, (gaddr)record + 4u));

    gdl_guest_regs regs = {0};
    regs.a[0] = (uint32_t)interval;
    regs.a64[0] = interval;
    regs.a64_mask = 0x01u;
    gdl_guest_call(TIMEKEEPER_DB5B8_SET_INTERVAL, &regs);
    gdl_guest_frame_release();
    return regs.v0_64;
}
