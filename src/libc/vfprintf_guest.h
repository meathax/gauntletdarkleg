#ifndef GDL_VFPRINTF_GUEST_H
#define GDL_VFPRINTF_GUEST_H

#include "gdl_guest.h"

int32_t gdl_vfprintf_guest(gaddr reent, gaddr stream, gaddr format, gaddr args);

#endif
