/* Operating-system switch latches and I/O request helpers (kernel_sync). */
#ifndef GDL_OS_B_H
#define GDL_OS_B_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- kernel_sync: latched switch words and the I/O queue request helpers ---- */
#define G_SWITCH_RAW 0x80258120u     /* 7 records of 0x1C bytes: {raw, mask, state, latch, ...} */
#define G_QIO_DEVICE_HOOK 0x8021D354u /* gaddr: replacement for the default device start routine, or 0 */
#define G_QIO_MASK 0x80212DA8u       /* u32: index mask of the open-file table */
#define G_QIO_TABLE 0x80212DB0u      /* 64 records of 0x30 bytes (0xC00 bytes): the open-file table */
#define QIO_TABLE_BYTES 0xC00u
#define FN_QIO_DEVICE_START 0x800DAA2Cu /* device start routine of the default driver (bridged): (0, request+0x30) */

void kernel_sync_800e7ce0(uint32_t a, uint16_t b, uint16_t c);             /* 0x800E7CE0 */
uint32_t SwitchRead(uint32_t index, uint32_t clear_mask);                  /* 0x800E7D64 */
uint32_t switches(uint32_t clear_mask);                                    /* 0x800E7DD4 */
uint32_t kernel_sync_800e7df4(uint32_t clear_mask);                        /* 0x800E7DF4 */
void qio_complete(gaddr req);                                              /* 0x800E7E14 */
int32_t kernel_sync_800e7e88(gaddr req);                                   /* 0x800E7E88 */
int32_t kernel_sync_800e7eb4(gaddr req, uint32_t a1, uint32_t a2);         /* 0x800E7EB4 */
int32_t kernel_sync_800e7edc(gaddr req, uint32_t a1, uint32_t a2, uint32_t a3); /* 0x800E7EDC */
int32_t kernel_sync_800e7f08(gaddr req, uint32_t a1, uint32_t a2);         /* 0x800E7F08 */
int32_t kernel_sync_800e7f30(gaddr req);                                   /* 0x800E7F30 */
int32_t kernel_sync_800e7f5c(gaddr req);                                   /* 0x800E7F5C */
int32_t kernel_sync_800e7fc0(gaddr req, gaddr file);                       /* 0x800E7FC0 */
gaddr qio_fd2file(uint32_t fd);                                            /* 0x800E7FFC */
int32_t qio_file2fd(gaddr file);                                           /* 0x800E8054 */

#endif
