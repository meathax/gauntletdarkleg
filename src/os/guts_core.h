#ifndef GDL_GUTS_CORE_H
#define GDL_GUTS_CORE_H
#include <stdint.h>

uint64_t guts_core_800c86f0(void);
uint64_t guts_core_800c8864(void);
uint64_t guts_core_800c88f0(void);
uint64_t guts_core_800c8a24(uint32_t address, uint32_t length);
uint64_t guts_core_800c8a6c(uint32_t address, uint32_t length);
uint64_t guts_core_800c8b00(uint32_t address, uint32_t length);
uint64_t guts_core_800c8b08(uint32_t address, uint32_t length);
uint64_t guts_core_800c918c(uint32_t timer);
uint64_t guts_core_800c9270(uint32_t timer);
uint64_t guts_core_800c90e0(uint32_t elapsed);

uint64_t guts_core_800c8e18(uint32_t address, uint32_t length);

#endif
