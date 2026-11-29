#ifndef GDL_OS_TIMEKEEPER_WATCHDOG_H
#define GDL_OS_TIMEKEEPER_WATCHDOG_H

#include <stdint.h>

/* Original 0x800DB430 programs the watchdog/RTC interval byte sequence. */
uint64_t timekeeper_800db430(uint64_t interval);

/* Original 0x800DB5B8 applies the boot watchdog hook/flag gates. */
uint64_t timekeeper_800db5b8(void);

#endif
