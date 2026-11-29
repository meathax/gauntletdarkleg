#ifndef GDL_STARTUP_CP0_H
#define GDL_STARTUP_CP0_H

#include <stdint.h>

int64_t startup_count(void);
uint64_t startup_delay(uint64_t units);
uint64_t startup_read_fcr31(void);
uint64_t startup_exchange_fcr31(uint32_t value);
uint64_t startup_output_pulse(uint64_t value, uint64_t delay);
uint64_t startup_cache_writeback_invalidate(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t startup_cache_invalidate(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
int64_t startup_cause(void);
int64_t startup_exchange_cause(uint32_t value);
int64_t startup_config(void);
int64_t startup_status(void);
int64_t startup_processor_id(void);

uint64_t startup_set_status(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
void startup_80011f58(void);
__attribute__((noreturn)) void startup_reset_entry(void);   /* 0x80010000 */
__attribute__((noreturn)) void startup_restart_rom(void);   /* 0x8001120C */
__attribute__((noreturn)) void startup_reboot(void);        /* 0x8001169C */
__attribute__((noreturn)) void vectors_tlb_refill(void);
__attribute__((noreturn)) void startup_fatal(uint64_t message); /* 0x800116D0 */    /* 0x80000000 */

#endif
