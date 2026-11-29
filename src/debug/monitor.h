/* Module "monitor" (0x800CEBB8 .. 0x800CF290, link order): the debug monitor on the serial port.  A host terminal
 * types commands one line at a time; the monitor answers with Motorola S-records of the NVRAM (dump), or switches its
 * echo / output flags.  The poll routine is called with the receive object of the serial driver; the monitor state is
 * one block at 0x8020E068.
 *
 * Monitor block (guest 0x8020E068):
 *   +04 int   output device of the dump / replies       +08 int   output device of the echo
 *   +0C int   end of the range to dump (+1)              +10 int   next address to dump
 *   +14 int   length of the line being typed             +18 int   ring write index    +1C int ring read index
 *   +20 int   1 while a reply is being sent              +24 uint  flags: bit 0 = print replies, bit 1 = echo
 *   +28 u8[16] receive ring                              +38 char[16] line typed so far
 *   +48 char[0x50] reply line                            +99 char: the character sent when the line overflows
 *
 * [C] = used by the verified code of this module. */
#ifndef GDL_DEBUG_MONITOR_H
#define GDL_DEBUG_MONITOR_H
#include <stdint.h>
#include "gdl_guest.h"

#define G_MON 0x8020E068u            /* monitor block [C] */
#define MON_OUT_DEV 0x04u
#define MON_ECHO_DEV 0x08u
#define MON_DUMP_END 0x0Cu
#define MON_DUMP_POS 0x10u
#define MON_LINE_LEN 0x14u
#define MON_RING_W 0x18u
#define MON_RING_R 0x1Cu
#define MON_BUSY 0x20u
#define MON_FLAGS 0x24u
#define MON_RING 0x28u
#define MON_LINE 0x38u
#define MON_REPLY 0x48u
#define MON_OVERFLOW_CHAR 0x99u

gaddr MonitorHexNumber(gaddr buf, uint32_t size, uint32_t value);     /* 0x800CEBB8 */
gaddr MonitorHexByte(uint32_t byte, gaddr dst);                        /* 0x800CEC1C */
void MonitorSRecord(gaddr mon, uint32_t addr, int32_t count);          /* 0x800CEC54 */
void MonitorCommand(gaddr mon, int32_t parse);                         /* 0x800CEE38 */
void MonitorPoll(gaddr rx);                                            /* 0x800CF0FC */

#endif
