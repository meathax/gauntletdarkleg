#ifndef GDL_GLIDE_TEXTURE_ATTRIBUTES_H
#define GDL_GLIDE_TEXTURE_ATTRIBUTES_H
#include "gdl_guest.h"
uint64_t GlideBuildTextureAttributes(uint32_t id);
uint32_t GlideChangeTextureAttributes(uint64_t id, uint64_t width, uint64_t height,
                                      uint64_t format, const uint32_t options[8]);
#endif
