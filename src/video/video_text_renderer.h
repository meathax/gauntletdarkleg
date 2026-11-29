#ifndef VIDEO_TEXT_RENDERER_H
#define VIDEO_TEXT_RENDERER_H

#include <stdint.h>

uint64_t video_800df8a8(int32_t x, int32_t y, uint32_t text,
                        uint32_t attributes);
uint64_t video_800deb1c(uint32_t input_words);
uint64_t video_800de17c(uint32_t x0, uint32_t y0, uint32_t x1,
                        uint32_t y1, uint32_t border_color,
                        uint32_t fill_color);

#endif
