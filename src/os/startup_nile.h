#ifndef GDL_STARTUP_NILE_H
#define GDL_STARTUP_NILE_H

#include <stdint.h>

uint64_t startup_nile_read(uint64_t output, uint32_t offset);
uint64_t startup_nile_exchange(uint64_t output, uint32_t offset, uint32_t input);
uint64_t startup_nile_exchange_word(uint64_t offset, uint32_t value);

#endif
