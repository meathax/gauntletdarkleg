#ifndef GDL_GLIDE_DEBUG_STREAM_H
#define GDL_GLIDE_DEBUG_STREAM_H
#include "gdl_guest.h"

uint64_t GlideDebugResetStream(void);
uint64_t GlideDebugVPrintf(uint64_t format, uint64_t arguments);
uint64_t GlideDebugPrintf(uint64_t format, uint32_t first, uint32_t second, uint32_t third);
uint64_t GlideDebugError(uint64_t message, uint64_t fatal);
uint32_t GlideDebugOpenStream(uint64_t filename);
uint64_t GlideDebugInitialize(void);
uint32_t GlideDebugInfo(int64_t level, uint64_t format, uint32_t first, uint32_t second);
#endif
