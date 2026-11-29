#ifndef GDL_OS_PIC_SERIAL_H
#define GDL_OS_PIC_SERIAL_H

#include "gdl_guest.h"
#include <stdint.h>

uint64_t pic_serial_800f7274(void);
uint64_t pic_serial_800f7124(void);
uint64_t pic_serial_800f6e28(gaddr serial_bytes);

#endif
