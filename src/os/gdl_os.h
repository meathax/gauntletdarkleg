/* Operating-system support code (Atari Games "GUTS"-style runtime). */
#ifndef GDL_OS_H
#define GDL_OS_H
#include <stdint.h>
#include "gdl_guest.h"

void *OsMemcpy(void *dst, const void *src, int32_t n); /* 0x800CD7F4 */
void *OsMemset(void *dst, int32_t c, int32_t n);       /* 0x800CD8D0 */

/* ---- runtime library: number formatting, random numbers (src/os/runtime_lib.c) ---- */
int32_t OsUtoa(uint32_t value, char *out);                                  /* 0x800CD400: decimal digits, returns their count */
int32_t OsHexFormat(uint32_t value, char *buf, int32_t width, int32_t pad); /* 0x800CD4D8: hex into buf[0..width), NUL at buf[width] */
int32_t OsNumFormat(int32_t value, char *buf, int32_t width, int32_t mode); /* 0x800CD544: decimal in a field */
void GameRandomSeed(int32_t seed);                                          /* 0x800CD6D8 */
uint32_t GameRandom(void);                                                  /* 0x800CD6E8 */
int32_t OsBitLength(uint32_t v);                                            /* 0x800CD758 */
void OsScaleRecord(uint32_t *rec, int32_t base, uint32_t limit);            /* 0x800CD774 */

/* ---- heap: arena allocator (newlib-style *_r functions; arena = the "reent" structure, see src/os/heap.c) ---- */
#define G_REENT_PTR   0x8021D2B4u /* u32: the default arena */
#define G_HEAP_POOLS  0x8020DFD8u /* 5 pool records of 0x1C bytes */
#define G_HEAP_BREAK  0x8021D29Cu /* u32: next free address of the boot-time bump allocator */
#define FN_OS_SETSR   0x800111C8u /* startup_800111c8(v): replaces the interrupt-mask bits of CP0 Status, returns the old Status */

uint32_t OsStackSize(int32_t n);                         /* 0x800CE444 */
void OsArenaReset(gaddr arena);                          /* 0x800CE510 */
void HeapInit(void);                                     /* 0x800CE5F4 */
int32_t OsArenaGrow(gaddr arena, int32_t n);             /* 0x800CE810 */
uint32_t OsArenaPoolFree(gaddr arena);                   /* 0x800CE884 */
int32_t OsArenaFreeBytes(gaddr arena);                   /* 0x800CE8AC */
int32_t OsArenaAvailable(gaddr arena);                   /* 0x800CE910 */
void OsArenaResetIf(gaddr arena);                        /* 0x800CE954 */
int32_t OsDefaultAvailable(void);                        /* 0x800CE974 */
void OsDefaultReset(void);                               /* 0x800CE998 */
int32_t OsListInsert(gaddr arena, int32_t list, gaddr node); /* 0x800CDA24 */
int32_t OsListRemove(gaddr arena, int32_t list, gaddr node); /* 0x800CDB08 */
typedef struct { uint32_t s0, s1, s2, ra; } OsListEntryRegs;
typedef struct { uint32_t s0, s1, s2, s3, s4, ra; } OsFreeEntryRegs;
int32_t OsListInsertWithEntryState(gaddr arena, int32_t list, gaddr node, const OsListEntryRegs *regs);
int32_t OsListRemoveWithEntryState(gaddr arena, int32_t list, gaddr node, const OsListEntryRegs *regs);
void OsFree(gaddr arena, gaddr ptr);                     /* 0x800CDBD4 */
uint64_t OsFreeWithEntryV0(gaddr arena, gaddr ptr, uint64_t entry_r2); /* explicit MIPS entry-r2 model */
uint64_t OsFreeWithEntryState(gaddr arena, gaddr ptr, uint64_t entry_r2, const OsFreeEntryRegs *regs);
gaddr OsMalloc(gaddr arena, int32_t size);               /* 0x800CDD1C */
gaddr OsRealloc(gaddr arena, gaddr ptr, int32_t size);   /* 0x800CDE54 */
gaddr OsCalloc(gaddr arena, int32_t n, int32_t size);    /* 0x800CE0C8 */
gaddr OsMallocR(gaddr arena, int32_t size);              /* 0x800CE120 */
gaddr OsReallocR(gaddr arena, gaddr ptr, int32_t size);  /* 0x800CE140 */
uint64_t OsFreeR(gaddr arena, gaddr ptr);                 /* 0x800CE160 */
uint64_t OsFreeRWithEntryV0(gaddr arena, gaddr ptr, uint64_t entry_r2); /* explicit MIPS entry-r2 model */
uint64_t OsFreeRWithEntryState(gaddr arena, gaddr ptr, uint64_t entry_r2, const OsFreeEntryRegs *regs);
gaddr OsPoolAlloc(gaddr out, uint32_t size);             /* 0x800CE180 */
gaddr OsMallocD(int32_t size);                           /* 0x800CE294 */
gaddr OsReallocD(gaddr ptr, int32_t size);               /* 0x800CE2BC */
gaddr OsMallocD2(int32_t size);                          /* 0x800CE310 */
gaddr OsCallocD(int32_t n, int32_t size);                /* 0x800CE344 */
gaddr OsReallocD2(gaddr ptr, int32_t size);              /* 0x800CE37C */
void OsFreeD(gaddr ptr);                                 /* 0x800CE3B4 */
int32_t OsArenaPoolFreeD(void);                          /* 0x800CE3E8 */
uint32_t OsConfigValue(gaddr name, uint32_t dflt);       /* 0x800CE40C */

#endif
