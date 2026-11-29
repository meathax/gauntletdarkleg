#ifndef GDL_VIDEO_TEXT_LAYOUT_WRAPPERS_H
#define GDL_VIDEO_TEXT_LAYOUT_WRAPPERS_H

#include <stdint.h>

/* Formatted numeric text wrappers; raw r2 is preserved. */
uint64_t video_800df69c(uint32_t x, uint32_t y,
                        uint32_t value, uint32_t width);
uint64_t video_800df6fc(uint32_t value, uint32_t width,
                        uint32_t format, uint32_t style);
uint64_t video_800df734(uint32_t x, uint32_t y,
                        uint32_t value, uint32_t width);
uint64_t video_800df794(uint32_t value, uint32_t width,
                        uint32_t format, uint32_t style);

#endif
