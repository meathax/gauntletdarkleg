/* Module "ioasic" (0x800D0000 .. 0x800D4168, link order): in spite of the name of the module this range holds
 *   0x800D0024 .. 0x800D0F40  the queued-I/O handlers of the serial/UART device (open, read, write, control, cancel;
 *                             requests are qio request blocks, see qio_complete 0x800E7E14)
 *   0x800D0F40 .. 0x800D1074  the device initialisation
 *   0x800D1074 .. 0x800D1CFF  the coin / switch scan: the per-millisecond sampling of the coin inputs (0xA4A0000A),
 *                             debouncing, the coin counters in the operator tables and the credit arithmetic
 *   0x800D1D08 ..             the credit lookups, the operator coin screens, the sound-board (DCS) driver glue
 * Hardware registers are reached through the helpers below; the harness cannot model 0xA4A0xxxx / 0xBFA0xxxx (only the
 * keep-alive byte and the status display are modelled), so the routines that read or write them are written but are not
 * verified by decomp_verify (see docs/symbols/evidence/dc_ioasic/README.md).
 *
 * [C] = used by verified code of this module, [I] = inferred. */
#ifndef GDL_INPUT_IOASIC_H
#define GDL_INPUT_IOASIC_H
#include <stdint.h>
#include "gdl_guest.h"

#define IA_U32(a) GVAR(uint32_t, (a))
#define IA_I32(a) GVAR(int32_t, (a))
#define IA_U16(a) GVAR(uint16_t, (a))
#define IA_U8(a) GVAR(uint8_t, (a))
#define IA_I8(a) GVAR(int8_t, (a))

/* ---- guest routines called through the bridge ---- */
#define FN_STARTUP_111C8 0x800111C8u /* startup_800111c8(v): swaps the interrupt-enable state, returns the old one */
#define FN_QIO_COMPLETE 0x800E7E14u  /* qio_complete(req): queue the completion of a request */
#define FN_QIO_FD2FILE 0x800E7FFCu   /* qio_fd2file(fd): the file / device record of a descriptor */
#define FN_QIO_UNQUEUE 0x800E9AECu   /* qio_800e9aec(queue, req): remove req from the queue */
#define FN_QIO_QUEUE 0x800E99DCu     /* qio_getmutex(queue, handler, req): queue req, schedule handler */
#define FN_QIO_GETIOQ 0x800E8288u    /* qio_getioq(): a free request block or 0 */
#define FN_QIO_FREEIOQ 0x800E83D0u   /* qio_freeioq(req) */
#define FN_QIO_FREEFILE 0x800E8480u  /* qio_freefile(file) */
#define FN_QIO_REGISTER 0x800E80A0u  /* qio_800e80a0(driver entry) */
#define FN_PRC_Q_AST 0x800DAA2Cu     /* prc_q_ast(queue, msg): queue a deferred call (msg+8 handler, msg+0xC argument) */
#define FN_GUTS_TIMER_START 0x800C918Cu /* guts_core_800c918c(timer): start a timer (+8 handler, +0xC argument, +0x10 ticks) */
#define FN_GUTS_TIMER_STOP 0x800C9270u  /* guts_core_800c9270(timer) */
#define FN_UART_REG_WRITE 0x800CF3E0u   /* uart_800cf3e0(dev, reg, value) */
#define FN_UART_REG_READ 0x800CF4CCu    /* uart_800cf4cc(dev, reg): register value */
#define FN_UART_REG_SET 0x800CF57Cu     /* uart_800cf57c(dev, reg, value) */
#define FN_UART_START 0x800CF98Cu       /* uart_800cf98c(dev) */
#define FN_UART_CONFIG 0x800CFED0u      /* uart_800cfed0(dev) */
#define FN_CREATE_DRIVER 0x800F7AACu    /* pci_exceptions_800f7aac(0x23, 0x800CFE68) */
#define FN_EEPROM_READ 0x800CAF68u      /* eeprom_800caf68(index): a counter / option value from the operator tables */
#define FN_EEPROM_WRITE 0x800CB050u     /* eeprom_800cb050(index, value) */
#define FN_EEPROM_ADD 0x800CB19Cu       /* eeprom_800cb19c(index, count) */

/* ---- the UART channel records: 0x8020E110 + 0xBC * n; the driver table at 0x8013E98C is 0x18 bytes per entry ---- */
#define IA_UART_RECORDS 0x8020E110u
#define IA_UART_RECORD_SIZE 0xBCu
#define IA_UART_DRIVERS 0x8013E98Cu
#define IA_UART_REG_TABLE 0x8013E7D8u /* [I] register accessor table (record +0x40) */
#define IA_UART_INIT_DONE 0x8020E108u /* word: the table has been initialised */
#define IA_UART_DRIVER_NAME 0x800CFE68u

/* ---- the coin scan tables ---- */
#define IA_COIN_TABLE 0x8013EA04u  /* 8 bytes per coin input: +4 shift of the input in the scan word, +5 counter slot, +6 pulse-count shift, +7 eeprom index */
#define IA_COIN_PRESS 0x8020E1D0u  /* bytes: how many scans an input has been closed */
#define IA_COIN_HOLD 0x8020E1ECu   /* bytes: the countdown that keeps a counted coin from counting again */
#define IA_COIN_SCANS 0x8020E1D8u  /* word: number of scans */
#define IA_COIN_SLOTS 0x8020E1E0u  /* four halfwords: pending counter pulses */

uint32_t ioasic_800d0024(uint32_t req);
uint32_t ioasic_800d0060(uint32_t req);
void ioasic_800d0094(uint32_t req);
uint32_t ioasic_800d0130(uint32_t req, uint32_t a1, uint32_t a2, uint32_t a3);
uint32_t ioasic_800d01f0(uint32_t req, uint32_t a1, uint32_t a2);
void ioasic_800d0218(uint32_t req);
uint32_t ioasic_800d02d8(uint32_t req);
void ioasic_800d030c(uint32_t dev);
void ioasic_800d03c0(uint32_t req);
uint32_t ioasic_800d0500(uint32_t req, uint32_t a1, uint32_t a2, uint32_t a3);
uint32_t ioasic_800d05c0(uint32_t req, uint32_t a1, uint32_t a2);
uint32_t ioasic_800d05e8(uint32_t req);
uint32_t ioasic_800d069c(uint32_t req, uint32_t out);
void ioasic_800d06d8(uint32_t dev, uint32_t out);
void ioasic_800d0794(uint32_t req);
uint32_t ioasic_800d0934(uint32_t req, uint32_t code, uint32_t p);
uint32_t ioasic_800d0b2c(uint32_t req);
void ioasic_800d0b58(uint32_t req);
uint32_t ioasic_800d0cf8(uint32_t req);
void ioasic_800d0d64(uint32_t req);
uint32_t ioasic_800d0e24(uint32_t req);
uint32_t ioasic_800d0ec4(uint32_t idx);
void ioasic_800d0f40(uint32_t idx);
void ioasic_800d0fac(void);
void ioasic_800d1074(void);
void ioasic_800d1164(uint32_t n);
void ioasic_800d11e8(void);
int32_t ioasic_800d1348(void);
int32_t ioasic_800d1364(void);
int32_t ioasic_800d143c(uint32_t p0, uint32_t p1, uint32_t p2);
void ioasic_800d1504(void);
uint32_t ioasic_800d1540(uint32_t v);
void ioasic_800d1588(uint32_t n);
uint32_t ioasic_800d1668(void);
int32_t ioasic_800d19cc(void);
int32_t ioasic_800d1a30(void);
uint32_t ioasic_800d1b88(uint32_t enabled);
int32_t ioasic_800d1c18(void);
int32_t ioasic_800d1c5c(void);
int32_t ioasic_800d1c98(uint32_t selected);
uint32_t ioasic_800d1d08(uint32_t selected);
uint32_t ioasic_800d1de0(void);
uint32_t ioasic_800d1dfc(void);
uint32_t ioasic_800d1e90(uint32_t selected);
uint32_t ioasic_800d1ef4(int32_t count);
int32_t ioasic_800d21ec(void);
uint32_t ioasic_800d22a0(uint32_t select);
uint32_t BootPost_helper_2fb0(void);
int32_t ioasic_800d3060(void);
int32_t ioasic_800d34fc(int32_t index, uint32_t out_a, uint32_t out_b);
void AudioStreamError_helper_3994(void);
void ioasic_800d357c(void);
void ioasic_800d35c4(uint32_t param);
int32_t ioasic_800d3364(void);
int32_t ioasic_800d3468(void);

int32_t ioasic_800d308c(int32_t mode, uint32_t a1, uint32_t a2, uint32_t a3);
uint32_t ioasic_800d30e8(uint32_t value, uint32_t a1, uint32_t a2, uint32_t a3);
int32_t ioasic_800d3188(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);
int32_t ioasic_800d31d4(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3);
uint32_t ioasic_800d3224(gaddr words, uint32_t count, uint32_t a2, uint32_t a3);
uint32_t ioasic_800d3240(gaddr words, uint32_t count, uint32_t enabled, uint32_t a3);

/* Add this declaration to src/input/ioasic.h. */
void ioasic_800d3268(void);

/* Additive prototypes from accepted IOASIC packets. */
int32_t ioasic_800d3340(uint32_t path, uint32_t record, uint32_t mode);
void ioasic_800d3560(uint32_t a0, uint32_t a1, uint32_t a2);
int64_t ioasic_800d3634(uint32_t request);
int64_t ioasic_800d38a4(void);
void ioasic_800d390c(uint32_t value);

/* Additive prototypes from accepted IOASIC packets. */
uint32_t ioasic_800d28f0(void);

/* Additive prototypes from accepted IOASIC packets. */
int64_t ioasic_800d3704(uint32_t command, uint32_t enabled, uint32_t mode, gaddr request);

/* Additive prototypes from accepted IOASIC packets. */
uint32_t ioasic_800d3df0(void);

/* Additive prototypes from accepted IOASIC packets. */
uint32_t ioasic_800d2db8(gaddr selection_ref);
uint32_t ioasic_800d2744(gaddr option_entry); /* 0x800D2744 */

uint64_t ioasic_800d24f4(gaddr menu_state);

void ioasic_800d22f4(gaddr menu_state);

/* Add to src/input/ioasic.h */
uint64_t ioasic_800d2918(void);

uint64_t ioasic_800d39a4(void);
uint64_t ioasic_800d2ecc(int64_t param);
uint64_t ioasic_800d3b08(uint32_t param);
uint32_t ioasic_800d3ee8(void);
void ioasic_800d2fdc(void);
#endif
