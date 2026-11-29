#ifndef GDL_DCS_POST_H
#define GDL_DCS_POST_H
#include "audio/dcs_timeout.h"
#define DCS_WAKE 0x8020E278u
#define DCS_PORT_CTRL 0xA4A00006u
uint16_t gdl_hw_read16(gaddr addr);
void gdl_hw_write16(gaddr addr, uint16_t value);
void DcsPost(gaddr transaction);
#endif
