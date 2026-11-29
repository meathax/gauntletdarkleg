#ifndef GDL_GLIDE_FOG_TABLE_H
#define GDL_GLIDE_FOG_TABLE_H
#include "gdl_guest.h"

float GlideFogTableIndexToW(int32_t index);
uint32_t GlideFogGenerateLinear(gaddr table, float start, float end);
#endif
