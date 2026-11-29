#ifndef GDL_GLIDE_UTILITY_STATE_H
#define GDL_GLIDE_UTILITY_STATE_H
#include "gdl_guest.h"
uint64_t GlideCopyVersion(gaddr output);
uint64_t GlideCopyState(gaddr output);
void GlideResetStatistics(void);
uint64_t GlideReadTriangleStatistics(gaddr processed, gaddr drawn);
#endif
