#ifndef GDL_VIDEO_RUNTIME_H
#define GDL_VIDEO_RUNTIME_H

#include <stdint.h>
#include "gdl_guest.h"

/* Original software-video routines; return raw r2 for exact guest-call parity. */
uint64_t video_800de3f0(void);
uint64_t video_800de0f8(void);
uint64_t video_800df0a8(void);
uint64_t video_800df2a4(gaddr descriptor);
uint64_t video_800df07c(void);
uint64_t video_800df1e8(void);
uint64_t video_800dfdec(uint64_t x, uint64_t y, uint64_t color,
                        uint64_t attributes);
uint64_t video_800dff70(uint32_t value0, uint32_t value1);
uint64_t video_800df2cc(uint32_t position);
uint64_t video_800df66c(uint32_t attributes);
uint64_t video_800df334(uint32_t x, uint32_t y, uint32_t width);
uint64_t video_800e03d4(uint32_t x, uint32_t y, uint32_t width);
uint64_t video_800e04fc(uint32_t requested_mode);
uint64_t video_800de544(void);
uint64_t video_800df7cc(uint32_t table_offset, uint32_t color_pair);
uint64_t video_SstColorBuff_e48c(void);
uint64_t video_800df110(uint64_t wait_for_set);
uint64_t video_800dffe8(uint64_t output_base, uint64_t flags);
uint64_t video_800e031c(uint64_t flags);
uint64_t video_800de5d8(uint64_t color, uint64_t with_overlay);
uint64_t video_800dd9ec(void);

uint64_t video_Resolution_f0e8(void);

uint64_t GlideOpenWindow_helper_de7c(void);
uint64_t video_800df4fc(uint64_t x, uint64_t y, uint64_t text,
                        uint64_t attributes);
uint64_t video_800de53c(void);
uint64_t video_800dff64(uint64_t value);
#endif
