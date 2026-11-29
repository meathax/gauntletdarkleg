/* Queued I/O layer of the file system (module qio, 0x800E80A0 .. 0x800EB8D0; agent dc_fsys_a, wave 3).
 *
 * The game's file access is a QIO layer (Dave Shepperd's afsys "qio"): an IOQ block (0x70 bytes, one per request) is
 * allocated with qio_getioq, a request is started with one of the qio_* calls (which fill IOQ +0x14 with an error
 * status, or hand the request to the device driver through its operations table and return its result), and the
 * driver completes it asynchronously through qio_complete (0x800E7E14, another module).
 *
 * IOQ (0x70 bytes): +0x0C file descriptor, +0x14 completion status, +0x18 transferred byte count, +0x28 private (the
 * device for stat-like calls), +0x30 embedded AST queue entry (+0x30 next, +0x34 owner queue, +0x38 action,
 * +0x3C parameter).  QioFile (0x30 bytes, pool of 64 at 0x80212DB0): +0x00 mode (open flags + 1), +0x14 generation,
 * +0x18 QioDevice, +0x1C private, +0x20 free-list next.  QioDevice: +0x00 name, +0x04 name length, +0x08 operations
 * table.  Operations table (word offsets): see the comments of each function (0x00 lseek, 0x04 read, 0x08 write,
 * 0x0C ioctl, 0x10 open, 0x14 close, 0x18 .. 0x30 name operations, 0x34 fstat, 0x38 cancel, 0x3C ..., 0x40 read with
 * position, 0x44 write with position, 0x48 open directory, 0x58 read directory, ...).
 *
 * Everything the original keeps in global memory stays in guest memory at its original address (GVAR / GPTR);
 * pointers stored in guest memory are gaddr.  The C here is the readable source of the original routines; callees
 * that are other modules' code (interrupt-mask swap, qio_complete, the file/descriptor mapping, the device driver
 * routines reached through the operations tables) are called as guest code. */
#ifndef GDL_FSYS_QIO_H
#define GDL_FSYS_QIO_H
#include <stdint.h>
#include "gdl_guest.h"

/* ---- guest routines called from here ---- */
#define FN_QIO_SWAP_IE 0x800111C8u   /* startup_800111c8(v): swaps the interrupt-enable state, returns the old one */
#define FN_QIO_COMPLETE 0x800E7E14u  /* qio_complete(ioq) */
#define FN_QIO_FD2FILE 0x800E7FFCu   /* qio_fd2file(fd): QioFile of a descriptor (0 when stale) */
#define FN_QIO_FILE2FD 0x800E8054u   /* qio_file2fd(file): descriptor of a QioFile */
#define FN_PRC_Q_AST 0x800DAA2Cu     /* prc_q_ast(...) */
#define FN_QIO_POOL_ALLOC 0x80117C38u /* allocator of the IOQ batches: (pool, count, size) */

/* ---- globals of the layer ---- */
#define QIO_DEVTAB 0x802139C0u       /* eight QioDevice pointers */
#define QIO_NDEV 0x802139E0u         /* devices registered */
#define QIO_IOQ_FREE 0x802139E4u     /* IOQ free list head (the list head block: +0 head, +4 .., see qio_800e8180) */
#define QIO_IOQ_BATCH 0x802139E8u    /* IOQs allocated per batch */
#define QIO_IOQ_ALLOCS 0x802139ECu   /* IOQs handed out */
#define QIO_IOQ_FREES 0x802139F0u    /* IOQs returned */
#define QIO_FILE_FREE 0x802139B0u    /* QioFile free list head */
#define QIO_FILE_ALLOCS 0x802139B4u
#define QIO_FILE_FREES 0x802139B8u
#define QIO_FILE_MASK 0x80212DA8u    /* descriptor mask (0x7F) */
#define QIO_FILE_POOL 0x80212DB0u    /* 64 QioFile of 0x30 bytes */
#define QIO_POOL_HANDLE 0x8021D2ACu  /* heap pool the batches come from */

/* ---- core: lists, devices, descriptors (qio_core.c) ---- */
uint32_t qio_800e80a0(gaddr dev);                         /* 0x800E80A0 register a device */
gaddr qio_800e8180(gaddr head, int32_t size, int32_t count); /* 0x800E8180 take a block from a free list (refilling it) */
gaddr qio_getioq(void);                                   /* 0x800E8288 */
uint32_t qio_800e8360(gaddr blk, gaddr head);             /* 0x800E8360 put a block on a free list */
void qio_freeioq(gaddr ioq);                              /* 0x800E83D0 */
gaddr qio_getfile(void);                                  /* 0x800E8404 */
uint32_t qio_freefile(gaddr file);                        /* 0x800E8480 */
uint32_t qio_Null_85b8(void);                             /* 0x800E85B8 */
gaddr qio_800e86b4(gaddr path);                           /* 0x800E86B4 device of a path */
uint32_t qio_open(gaddr ioq, gaddr path, uint32_t mode);  /* 0x800E8C78 */
uint32_t qio_fstat(gaddr ioq, gaddr stat);                /* 0x800E8798 */
uint32_t qio_800e884c(gaddr ioq, gaddr path, gaddr buf, uint32_t size, uint32_t arg5);
uint32_t qio_800e8948(gaddr ioq, uint32_t pos, gaddr buf, uint32_t len);
uint32_t qio_read(gaddr ioq, gaddr buf, uint32_t len);
uint32_t qio_writewpos(gaddr ioq, uint32_t pos, gaddr buf, uint32_t len);
uint32_t qio_800e8bb4(gaddr ioq, gaddr buf, uint32_t len);
uint32_t qio_800e8da0(gaddr ioq, gaddr path);
uint32_t qio_800e8eb4(gaddr ioq, gaddr path);
uint32_t qio_800e8fc8(gaddr ioq, gaddr from, gaddr to);
uint32_t qio_800e90f8(gaddr ioq, gaddr rec);
uint32_t qio_800e922c(gaddr ioq, uint32_t request, uint32_t arg);
uint32_t qio_close(gaddr ioq);
uint32_t qio_800e9390(gaddr ioq);
uint32_t qio_lseek(gaddr ioq, uint32_t off, uint32_t whence);
uint32_t qio_800e94cc(gaddr ioq, gaddr path, uint32_t arg);
uint32_t qio_800e95f8(gaddr ioq, gaddr path);
uint32_t qio_800e96dc(gaddr ioq, gaddr out, gaddr path);
uint32_t qio_800e97e0(gaddr ioq, uint32_t out);
uint32_t qio_800e9870(gaddr ioq, uint32_t arg);
uint32_t qio_800e98fc(gaddr ioq, uint32_t arg);
uint32_t qio_800e998c(gaddr ioq, uint32_t arg);
uint32_t qio_800e99b4(gaddr ioq, uint32_t arg);
uint32_t qio_800e99dc(gaddr queue, gaddr action, gaddr req);
uint32_t qio_800e9aec(gaddr queue, gaddr req);
uint32_t qio_800e9b98(gaddr ioq);
void qio_800e9c20(gaddr first_link, gaddr tail_link, gaddr entry);
gaddr qio_800e9c64(gaddr queue, uint32_t fd);
gaddr qio_800e9d10(gaddr queue, uint32_t fd, uint32_t status);
uint32_t qio_800e9da0(gaddr entry, uint32_t status);
uint32_t qio_800e9e04(gaddr ioq, uint32_t pos, uint32_t len);
uint32_t qio_800e9ecc(gaddr ioq, uint32_t pos, uint32_t len);
uint32_t qio_800e9f94(gaddr ioq, gaddr path, uint32_t mode);
uint32_t qio_800ea018(gaddr ioq, gaddr rec);
uint32_t qio_800ea08c(gaddr ioq);
uint32_t qio_800ea0f0(gaddr ioq, uint32_t request, uint32_t arg);
uint32_t qio_800ea174(gaddr ioq, gaddr path);
uint32_t qio_800ea1e8(gaddr ioq, gaddr path);
uint32_t qio_800ea25c(gaddr ioq, gaddr from, gaddr to);
uint32_t qio_800ea2e0(gaddr ioq);
uint32_t qio_800ea344(gaddr ioq, gaddr stat);
uint32_t qio_800ea3b8(gaddr ioq, gaddr path, gaddr stat, uint32_t size, uint32_t arg5);
uint32_t qio_800ea454(gaddr ioq, uint32_t result);
uint32_t qio_800ea48c(gaddr ioq, gaddr buf, uint32_t len);
uint32_t qio_800ea508(gaddr ioq, uint32_t pos, gaddr buf, uint32_t len);
uint32_t qio_800ea594(gaddr ioq, gaddr buf, uint32_t len);
uint32_t qio_800ea610(gaddr ioq, uint32_t pos, gaddr buf, uint32_t len);
uint32_t qio_800ea69c(gaddr ioq, uint32_t off, uint32_t whence);
uint32_t qio_800ea720(gaddr ioq, gaddr path, uint32_t arg);
uint32_t qio_800ea7a4(gaddr ioq, gaddr out, gaddr path);
uint32_t qio_800ea828(gaddr ioq, gaddr out, uint32_t arg);
uint32_t qio_800ea8ac(gaddr ioq, gaddr arg);
uint32_t qio_800ea920(gaddr ioq, gaddr arg);
uint32_t qio_800ea994(gaddr ioq, gaddr arg, uint32_t extra);
uint32_t qio_800eaa18(gaddr ioq, gaddr arg);
uint32_t qio_800eaa8c(gaddr ioq, gaddr path);
uint32_t qio_800eab00(gaddr ioq);
uint32_t qio_800eab64(gaddr ioq, uint32_t pos, gaddr buf);
uint32_t qio_800eabe0(gaddr ioq, uint32_t pos, gaddr buf);
uint32_t qio_800eac5c(gaddr path);
uint32_t qio_800eacfc(gaddr path);
uint32_t qio_800ead9c(gaddr from, gaddr to);
uint32_t qio_800eae60(gaddr path, uint32_t mode);
uint32_t qio_800eaf10(uint32_t fd);
uint32_t qio_800eaf94(uint32_t fd, uint32_t off, uint32_t whence);
uint32_t qio_800eb03c(gaddr path, uint32_t flags);
uint32_t qio_800eb328(uint32_t fd, gaddr buf, uint32_t len);
uint32_t qio_800eb3dc(uint32_t fd, gaddr buf, uint32_t len);
uint32_t qio_800eb490(uint32_t fd, uint32_t request, uint32_t arg);
uint32_t qio_800eb538(gaddr path, gaddr stat);
uint32_t qio_800eb610(uint32_t fd, gaddr stat);
uint32_t qio_800eb6c4(gaddr path, gaddr stat, uint32_t arg);
uint32_t qio_800eb790(uint32_t fd, gaddr stat, uint32_t size, uint32_t arg);

#endif
