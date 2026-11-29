#ifndef GDL_EEPROM_CLOCK_CALIBRATION_H
#define GDL_EEPROM_CLOCK_CALIBRATION_H
#include "gdl_guest.h"
uint64_t EepromCalibrateClock(uint64_t seconds, uint64_t initial_count, uint64_t fallback);
#endif
