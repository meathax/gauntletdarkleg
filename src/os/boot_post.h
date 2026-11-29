#ifndef GDL_OS_BOOT_POST_H
#define GDL_OS_BOOT_POST_H
#include <stdint.h>

/* 0x800CCA4C (module boot): the power-on self-test main routine ("BootPost").  Calibrates the CPU Count rate
 * against the real-time clock, runs the EEPROM image check, prints the CPU/cache banner and the file-system
 * and operator messages, then waits (one frame per pass) until every message has been shown.  Returns the
 * value of the last call it makes (the frame wait, 0x800DD944). */
uint64_t boot_post(void);

#endif
