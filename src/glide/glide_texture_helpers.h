#ifndef GDL_GLIDE_TEXTURE_HELPERS_H
#define GDL_GLIDE_TEXTURE_HELPERS_H
#include "gdl_guest.h"
uint64_t GlideTextureBothLevels(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t GlideTextureDetail(uint64_t unit, uint32_t bias, uint32_t scale, float maximum);
#endif
