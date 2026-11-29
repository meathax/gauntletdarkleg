#pragma once
#include "gdl_guest.h"
gaddr gdl_general_format_guest(gaddr context, uint32_t bits, uint32_t precision,
                               gaddr buffer, uint32_t format, uint32_t flags);
