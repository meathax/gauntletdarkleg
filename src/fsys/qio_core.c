/* QIO core: the device table, the free lists of IOQ blocks and QioFile slots, the descriptor mapping (module qio, first part). */
#include "fsys/qio.h"
#include "fsys/qio_sx.h"

#include "os/gdl_os.h"
#include "libc/gdl_libc.h"
#include "debug/selftest_menu.h"

#define U32(a) GVAR(uint32_t, (a))
#define U8(a) GVAR(uint8_t, (a))
#define I32(a) GVAR(int32_t, (a))
#define SWAP_IE(v) qio_call4(FN_QIO_SWAP_IE, (v), 0, 0, 0)

#define QIO_STR_BATCH_A 0x8014CEF0u   /* name of the configuration entry looked up while no batch size is known */
#define QIO_STR_BATCH_B 0x8014CF00u   /* name of the entry looked up when a batch size exists already */
#define QIO_NULL_DEV 0x8014CED0u      /* the "/null" device */
#define QIO_STR_NULL 0x8014CF18u      /* "/null" */
#define QIO_STR_DEFAULT_DEV 0x8014CF20u /* the default device name: used when a path names no device */

/* 0x800E80A0  Register a device in the table of eight: refused when a device of that name exists (-0x3010) or the table is
 * full (-0x3011); returns the number of devices that were checked otherwise. */
uint32_t qio_800e80a0(gaddr dev)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    (void)gdl_guest_frame(0x28u);
    gaddr slot = QIO_DEVTAB;
    uint32_t sr = SWAP_IE(0x7F00);
    int32_t i = 0;

    if (0 < I32(QIO_NDEV)) {
        do {
            gaddr d = U32(slot);
            slot += 4;
            i++;
            if (gdl_strcmp(GPTR(char, U32(d)), GPTR(char, U32(dev))) == 0) {
                SWAP_IE(sr);
                gdl_guest_frame_release();
                return (uint32_t)-0x3010;
            }
        } while (i < I32(QIO_NDEV));
    }
    if (I32(QIO_NDEV) < 8) {
        U32(slot) = dev;
        U32(QIO_NDEV) = U32(QIO_NDEV) + 1;
        SWAP_IE(sr);
        gdl_guest_frame_release();
        return (uint32_t)i;
    }
    SWAP_IE(sr);
    gdl_guest_frame_release();
    return (uint32_t)-0x3011;
}

/* 0x800E8180  Take a block from the free list `head` (word 0 of every block is its list head): when the list is empty a batch
 * of `count` blocks of `size` bytes is allocated from the pool, chained through word 2, and the first block is taken.  The block
 * is cleared (word 0 = head, word 3 = -1).  Returns 0 when no block could be had. */
gaddr qio_800e8180(gaddr head, int32_t size, int32_t count)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    uint32_t sr = SWAP_IE(0x7F00);
    gaddr blk = U32(head);

    if (blk == 0) {
        gaddr first, last;
        int32_t n, i;

        SWAP_IE(sr);
        if (count < 1)
            return 0;
        first = qio_call4(FN_QIO_POOL_ALLOC, U32(QIO_POOL_HANDLE), (uint32_t)count, (uint32_t)size, 0);
        if (first == 0)
            return 0;
        n = count - 1;
        last = first;
        for (i = 0; i < n; i++) {
            gaddr next = last + (uint32_t)size;
            U32(last) = head;
            U32(last + 8) = next;
            last = next;
        }
        U32(last) = head;
        sr = SWAP_IE(0x7F00);
        U32(last + 8) = U32(head);
        blk = first;
    }
    U32(head) = U32(blk + 8);
    SWAP_IE(sr);
    qio_call4(0x800CD8D0u, blk, 0, size, 0);
    U32(blk) = head;
    U32(blk + 12) = 0xFFFFFFFFu;
    return blk;
}

/* 0x800E8288  Allocate an IOQ (0x70 bytes) from the free list at 0x802139E4.  The first time the batch size is looked up in the
 * configuration (default 32; a second lookup can only turn it off, -1); the list is refilled in batches of that size.  Counts the
 * IOQs handed out. */
static gaddr qio_getioq_paths(void)
{
    gaddr blk;

    if (U32(QIO_IOQ_FREE) == 0) {
        if (U32(QIO_IOQ_BATCH) == 0) {
            gaddr rec = qio_call4(0x800CA394u, QIO_STR_BATCH_A, 0, 0, 0);
            if (rec == 0) {
                U32(QIO_IOQ_BATCH) = 0x20;
            } else {
                U32(QIO_IOQ_BATCH) = U32(rec + 4);
                if (U32(QIO_IOQ_BATCH) == 0)
                    U32(QIO_IOQ_BATCH) = 0x20;
            }
        } else {
            gaddr rec = qio_call4(0x800CA394u, QIO_STR_BATCH_B, 0, 0, 0);
            if (rec == 0) {
                U32(QIO_IOQ_BATCH) = 0xFFFFFFFFu;
            } else if (U32(rec + 4) == 0) {
                U32(QIO_IOQ_BATCH) = 0xFFFFFFFFu;
            }
        }
        if (I32(QIO_IOQ_BATCH) < 1)
            return 0;
    }
    blk = qio_800e8180(QIO_IOQ_FREE, 0x70, I32(QIO_IOQ_BATCH));
    if (blk != 0)
        U32(QIO_IOQ_ALLOCS) = U32(QIO_IOQ_ALLOCS) + 1;
    return blk;
}

/* 0x800E8288: the path taken decides which s-registers come back as words (qio_sx.h). */
gaddr qio_getioq(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const gaddr result = qio_getioq_paths();
    qio_sx_end(sx_outer, 0x00010000u);
    return result;
}

/* 0x800E8360  Put block `blk` back on the free list `head`: refused (1) for a null argument or when the block's word 0 is not
 * that list; the block's word 1 then holds the list, its word 2 the old first block. */
uint32_t qio_800e8360(gaddr blk, gaddr head)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    uint32_t sr;

    if (blk == 0)
        return 1;
    if (head == 0)
        return 1;
    if (U32(blk) != head)
        return 1;
    U32(blk + 4) = head;
    sr = SWAP_IE(0x7F00);
    U32(blk + 8) = U32(head);
    U32(head) = blk;
    SWAP_IE(sr);
    return 0;
}

/* 0x800E83D0  Release an IOQ (counted) to the free list at 0x802139E4. */
void qio_freeioq(gaddr ioq)
{
    if (ioq != 0)
        U32(QIO_IOQ_FREES) = U32(QIO_IOQ_FREES) + 1;
    qio_800e8360(ioq, QIO_IOQ_FREE);
}

/* 0x800E8404  Take a QioFile slot from the free list (0 when none); the slot is cleared except for its generation. */
gaddr qio_getfile(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    uint32_t sr = SWAP_IE(0x7F00);
    gaddr f = U32(QIO_FILE_FREE);

    if (f != 0) {
        U32(QIO_FILE_FREE) = U32(f + 0x20);
        U32(QIO_FILE_ALLOCS) = U32(QIO_FILE_ALLOCS) + 1;
    }
    SWAP_IE(sr);
    if (f != 0) {
        uint32_t gen = U32(f + 0x14);
        qio_call4(0x800CD8D0u, f, 0, 0x30, 0);
        U32(f + 0x14) = gen;
    }
    return f;
}

/* index of a QioFile in the pool: (address - pool) / 0x30 by the compiler's reciprocal multiply (0xAAAAAAAB, 32-bit, arithmetic shift) */
static int32_t qio_file_index(uint32_t f)
{
    return (int32_t)((f - QIO_FILE_POOL) * 0xAAAAAAABu) >> 4;
}

/* 0x800E8480  Release a QioFile slot: refused (1) outside the pool or while it is linked; its generation advances by the mask + 1
 * (so a stale descriptor no longer matches), and it is inserted into the free list in index order (at most 64 steps). */
uint32_t qio_freefile(gaddr file)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    gaddr *link;
    gaddr cur, prev_slot;
    int32_t idx, n;
    uint32_t sr;

    if (file < QIO_FILE_POOL)
        return 1;
    if (file > QIO_FILE_POOL + 0xC00)
        return 1;
    if (U32(file + 0x20) != 0)
        return 1;
    (void)link;
    prev_slot = QIO_FILE_FREE;
    U32(file + 0x14) = (U32(file + 0x14) + U32(QIO_FILE_MASK) + 1) & 0x7FFF;
    idx = qio_file_index(file);
    sr = SWAP_IE(0x7F00);
    n = 0;
    cur = U32(QIO_FILE_FREE);
    if (cur != 0) {
        for (;;) {
            n++;
            if (idx < qio_file_index(cur)) {
                U32(file + 0x20) = cur;
                break;
            }
            prev_slot = cur + 0x20;
            if (n >= 0x40) {
                SWAP_IE(sr);
                return 1;
            }
            cur = U32(cur + 0x20);
            if (cur == 0)
                break;
        }
    }
    U32(prev_slot) = file;
    U32(QIO_FILE_FREES) = U32(QIO_FILE_FREES) + 1;
    SWAP_IE(sr);
    return 0;
}

/* 0x800E85B8  Initialise the layer: the descriptor mask (0x7F), the QioFile free list (chained in index order), the "/null"
 * device, and three opens of "/null" with an IOQ of its own (the first read-only, the others with mode 1). */
uint32_t qio_Null_85b8(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    qio_sx_saves(0x00030000u);
    gaddr f;
    gaddr ioq;
    int32_t n;

    U32(QIO_FILE_MASK) = 0xFFFFFFFFu;
    do {
        U32(QIO_FILE_MASK) = U32(QIO_FILE_MASK) << 1;
    } while ((U32(QIO_FILE_MASK) & 0x40) != 0);
    n = 0x3E;
    U32(QIO_FILE_MASK) = ~U32(QIO_FILE_MASK);
    U32(QIO_FILE_FREE) = QIO_FILE_POOL;
    f = QIO_FILE_POOL;
    do {
        U32(f + 0x20) = f + 0x30;
        n--;
        f += 0x30;
    } while (-1 < n);
    U32(QIO_FILE_FREES) = U32(QIO_FILE_ALLOCS);
    qio_800e80a0(QIO_NULL_DEV);
    ioq = qio_getioq();
    U32(ioq + 0x1C) = 0;
    U32(ioq + 0x10) = 0;
    qio_open(ioq, QIO_STR_NULL, 0);
    qio_open(ioq, QIO_STR_NULL, 1);
    qio_open(ioq, QIO_STR_NULL, 1);
    qio_freeioq(ioq);
    return 0;
}

/* 0x800E86B4  The device a path belongs to: the path must start with '/'; the device is the one in the table whose name is a
 * prefix of the rest and ends there or at a '/'.  0 when there is none. */
gaddr qio_800e86b4(gaddr path)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    qio_sx_saves(0x003F0000u);
    gaddr slot = QIO_DEVTAB;
    int32_t len, i;
    const char *p;

    if (path == 0)
        return 0;
    if (U8(path) != '/')
        return 0;
    path += 1;
    p = GPTR(const char, path);
    len = (int32_t)gdl_strlen(p);
    i = 0;
    do {
        gaddr d = U32(slot);
        slot += 4;
        if (d != 0 && (int32_t)U32(d + 4) <= len && gdl_strncmp(p, GPTR(const char, U32(d)), U32(d + 4)) == 0
            && (len <= (int32_t)U32(d + 4) || U8(path + U32(d + 4)) == '/'))
            return d;
        i++;
    } while (i < 8);
    return 0;
}
