#ifndef GDL_OS_TIMEKEEPER_RTC_H
#define GDL_OS_TIMEKEEPER_RTC_H

#include <stdint.h>

/* Original 0x800DB620 validates and repairs the clock-register bytes. */
uint64_t timekeeper_800db620(void);

/* Original 0x800DBACC decodes the validated clock bytes into a caller tuple. */
uint64_t timekeeper_800dbacc(uint64_t tuple_address);

#endif
