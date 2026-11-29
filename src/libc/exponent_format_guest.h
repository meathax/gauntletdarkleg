#pragma once
#include "gdl_guest.h"
void gdl_exponent_format_guest(gaddr context, gaddr buffer, uint32_t bits,
                               uint32_t precision, uint32_t format, uint32_t flags);
