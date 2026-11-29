#ifndef GDL_OS_TIMEKEEPER_CONVERSION_H
#define GDL_OS_TIMEKEEPER_CONVERSION_H

#include <stdint.h>

/* Private timekeeper conversion helpers recovered from the original ELF. */
uint64_t timekeeper_800db8f8(uint64_t packed);
uint64_t timekeeper_800db95c(uint64_t value);
uint64_t timekeeper_800dbc00(uint64_t tuple_address);
uint64_t timekeeper_800db9ec(uint64_t tuple_address);


uint64_t timekeeper_800dbacc(uint64_t tuple_address);
uint64_t timekeeper_800dbfac(uint64_t date_address);
uint64_t timekeeper_800dc05c(uint64_t state_address, uint64_t command,
                             uint64_t date_address);
void RtcFormatDate(uint64_t x, uint64_t y, uint64_t color);
uint64_t timekeeper_800dc1e8(void);

uint64_t timekeeper_800dbe8c(uint64_t output_address,
                             uint64_t unused_a1,
                             uint64_t state_address,
                             uint64_t unused_a3);

#endif

