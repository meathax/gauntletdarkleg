#ifndef GDL_GLIDE_DEBUG_MESSAGES_H
#define GDL_GLIDE_DEBUG_MESSAGES_H
#include "gdl_guest.h"

uint32_t GlideDebugReport(uint64_t category, uint64_t format, uint32_t first, uint32_t second);
uint64_t GlideDebugDispatchError(uint64_t source, uint64_t message, uint64_t fatal, uint32_t fourth);
#endif
