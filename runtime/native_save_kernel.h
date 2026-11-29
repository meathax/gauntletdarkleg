#ifndef GDL_NATIVE_SAVE_KERNEL_H
#define GDL_NATIVE_SAVE_KERNEL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Native OS-service boundary used by linked readable C.  Guest/recompiled
 * entry points remain oracle-only callers when this mode is disabled. */
void gdl_native_services_set_enabled(int enabled);
int gdl_native_services_enabled(void);

uint64_t gdl_native_interrupt_mask_swap(uint64_t value);
int gdl_native_bus_read(uint32_t address, unsigned width, uint64_t *value);
int gdl_native_bus_write(uint32_t address, unsigned width, uint64_t value);

uint64_t gdl_native_timer_start(uint32_t timer);
uint64_t gdl_native_timer_cancel(uint32_t timer);
uint64_t gdl_native_timer_advance(uint32_t elapsed);
uint64_t gdl_native_event_enqueue(uint32_t list, uint32_t node);
uint64_t gdl_native_event_post(int64_t state, int64_t argument);
uint32_t gdl_native_pending_interrupts(void);

int gdl_native_pic_serial_copy(uint8_t *bytes, size_t length);
int gdl_native_pic_nvram_load(const uint8_t *bytes, size_t length);
int gdl_native_pic_nvram_copy(uint8_t *bytes, size_t length);
int gdl_native_nvram_load(const uint8_t *bytes, size_t length);
int gdl_native_nvram_copy(uint8_t *bytes, size_t length);

#ifdef __cplusplus
}
#endif

#if !defined(GDL_NATIVE_SAVE_KERNEL) && !defined(__cplusplus)
/* Oracle verification builds do not link the runtime implementation. */
static inline int gdl_native_services_enabled(void) { return 0; }
#endif

#endif
