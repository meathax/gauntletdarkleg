/* Module fsys (0x800EB8D0 .. 0x800F04D8): the file system of the game (Atari "fsys"): file-handle table, volume records, name hash,
 * extents, the d0 device operations (open, read, write, lseek, ioctl, close, fstat, opendir, readdir) and the mount.  The disk itself
 * is reached through the IDE driver (module ide, src/fsys/ide.h) and the QIO layer (0x800E80A0 .. 0x800EB8D0, another module,
 * bridged).  Names that start with fsys_ followed by an address have no better name yet. */
#ifndef GDL_FSYS_H
#define GDL_FSYS_H
#include <stdint.h>
#include "gdl_guest.h"

#define FSYS_W32(a) GVAR(uint32_t, (a))
#define FSYS_I32(a) GVAR(int32_t, (a))
#define FSYS_U8(a) GVAR(uint8_t, (a))

/* globals (guest addresses) */
#define G_FSYS_FHBASE 0x80213D98u  /* gaddr: array of file-handle records (0x20C bytes each) */
#define G_FSYS_FHCOUNT 0x80213D9Cu /* int32: number of file-handle records */
#define G_FSYS_FHHINT 0x80213DA0u  /* int32: next record to try */
#define G_FSYS_FDTAB 0x80213DA8u   /* gaddr[64]: handle number -> record */
#define G_FSYS_FDMASK 0x80213EA8u  /* uint32: mask of the handle number inside a descriptor (0x7F once initialised) */
#define G_FSYS_VOLTAB 0x80213EB0u  /* volume records (0x648 bytes each; +0x20C: list of name nodes) */
#define FSYS_FN_ERRNO 0x80118C64u /* int *__errno(void) */

#define FSYS_FN_INTR 0x800111C8u    /* old = startup_800111c8(new): set the interrupt mask, returns the previous one */
#define FSYS_FN_FATAL 0x800116D0u   /* startup_800116d0(text): error halt */
#define FSYS_FN_GETIOQ 0x800E8288u  /* qio_getioq() */
#define FSYS_FN_FREEIOQ 0x800E83D0u /* qio_freeioq(ioq) */
#define FSYS_FN_FD2FILE 0x800E7FFCu /* qio_fd2file(fd) */
#define FSYS_FN_COMPLETE 0x800E7E14u /* qio_complete(ioq) */

uint32_t fsys_800eb8d0(uint32_t fd);                                    /* 0x800EB8D0 */
uint32_t fsys_800eb950(uint32_t fd, uint32_t a1, uint32_t a2);          /* 0x800EB950 */
uint32_t fsys_800eb9fc(uint32_t fd, uint32_t a1, uint32_t a2);          /* 0x800EB9FC */
uint32_t fsys_800ebaa8(void);                                           /* 0x800EBAA8 */
uint32_t fsys_FsysTwistedFh_bad4(uint32_t fd);                          /* 0x800EBAD4 */
uint32_t lro_fopen_q_helper_bb60(uint32_t arg);                         /* 0x800EBB60 */
void fsys_FsysBadCached_bcac(uint32_t fh, uint32_t fd);                 /* 0x800EBCAC */
uint32_t fsys_800ebdb4(uint32_t vol, uint32_t key);                     /* 0x800EBDB4 */
void fsys_800ebe4c(uint32_t id);                                        /* 0x800EBE4C */
uint32_t fsys_FsysFqioBatch_be88(void);                                 /* 0x800EBE88 */
uint32_t fsys_800ebf60(uint32_t blk);                                   /* 0x800EBF60 */
uint32_t fsys_800ebfa4(uint32_t out, uint32_t file, uint32_t sector, uint32_t count); /* 0x800EBFA4 */
uint32_t fsys_800ec04c(uint32_t rec, int32_t bits);                     /* 0x800EC04C */
void fsys_800ec0ac(uint32_t ioq);                                       /* 0x800EC0AC */
void fsys_800ec324(uint32_t ioq);                                       /* 0x800EC324 */
uint32_t fsys_800ec5ac(uint32_t str);                                   /* 0x800EC5AC */

uint32_t fsys_800ef26c(gaddr request, uint32_t buffer, uint32_t length); /* 0x800EF26C */
uint32_t fsys_800ef39c(gaddr request, uint32_t offset, uint32_t buffer, uint32_t length); /* 0x800EF39C */
void fsys_800ef440(gaddr ioq); /* 0x800EF440 */
uint32_t fsys_800ef474(gaddr request, uint32_t buffer, uint32_t length); /* 0x800EF474 */

uint32_t lro_fopen_q_helper_cca0(uint32_t volume, gaddr out, uint32_t entry);
uint32_t fsys_open(gaddr request, gaddr path); /* 0x800ED028 */
void lro_fopen_q(gaddr request); /* 0x800ECDAC */
uint32_t fsys_800ed1a8(gaddr context); /* 0x800ED1A8 */
uint32_t fsys_reuse(gaddr volume, uint32_t key, gaddr output, gaddr header);
uint64_t fsys_lro_finish(uint64_t volume, uint64_t a1, uint64_t a2, uint64_t a3);
uint32_t fsys_800ee224(gaddr request, gaddr open_path, gaddr device_path,
                       gaddr buffer, uint32_t timeout); /* 0x800EE224 */
void fsys_800ee090(gaddr ioq); /* 0x800EE090 */
void fsys_800ee690(gaddr ioq); /* 0x800EE690 */
void fsys_800ee8b8(gaddr request); /* 0x800EE8B8 */
uint32_t fsys_800eea5c(gaddr request, gaddr buffer, uint64_t length); /* 0x800EEA5C */
void fsys_800eeb88(gaddr transfer); /* 0x800EEB88 */
void fsys_800eefa4(gaddr request); /* 0x800EEFA4 */
void fsys_800ef0ec(gaddr request); /* 0x800EF0EC */

uint64_t fsys_readwpos(uint64_t request, uint64_t offset,
                       uint64_t buffer, uint64_t length); /* 0x800EEE80 */

#endif
