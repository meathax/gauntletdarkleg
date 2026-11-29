/* Module fsys, part 1 (0x800EB8D0 ..): file-handle table, volume records, name hash, extents, the IOQ read / write continuations.
 * Everything outside the module (interrupt mask, error halt, QIO layer, EEPROM, the string helpers) is bridged or the verified
 * libc C. */
#include "fsys/fsys.h"
#include "libc/gdl_libc.h"

#define W32 FSYS_W32
#define I32 FSYS_I32

static uint32_t call4(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) { return gdl_call_i4(fn, a0, a1, a2, a3); }
static void fatal(uint32_t text) { call4(FSYS_FN_FATAL, text, 0, 0, 0); }

/* 0x800EB8D0  Closes the descriptor `fd` through a private IOQ and waits for the completion; returns 1 when it succeeded.  Returns 0 at
 * once when the CPU is not running at the base interrupt level (startup_800daa20 >= 0) or no IOQ is free. */
uint32_t fsys_800eb8d0(uint32_t fd)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t ioq, status;

    if ((int32_t)call4(0x800DAA20u, 0, 0, 0, 0) >= 0) return 0;
    ioq = call4(FSYS_FN_GETIOQ, 0, 0, 0, 0);
    if (ioq == 0) return 0;
    W32(ioq + 0xC) = fd;
    status = call4(0x800E9390u, ioq, 0, 0, 0);
    if (status == 0) {
        do status = W32(ioq + 0x14);
        while (status == 0);
    }
    call4(FSYS_FN_FREEIOQ, ioq, 0, 0, 0);
    return (status & 0xFF) == 0;
}

/* 0x800EB950  Synchronous read: runs the operation 0x800EAB64(ioq, a1, a2) on a private IOQ for the descriptor `fd`; returns the number
 * of bytes moved (-1 when no IOQ is free) and leaves the status in errno (0 when it succeeded). */
uint32_t fsys_800eb950(uint32_t fd, uint32_t a1, uint32_t a2)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t moved = (uint32_t)-1, status, ioq = call4(FSYS_FN_GETIOQ, 0, 0, 0, 0);

    if (ioq == 0) {
        status = 0x3005;
    } else {
        W32(ioq + 0xC) = fd;
        status = call4(0x800EAB64u, ioq, a1, a2, 0);
        moved = W32(ioq + 0x18);
        call4(FSYS_FN_FREEIOQ, ioq, 0, 0, 0);
        if ((status & 0xFF) == 0) moved = status = 0;
    }
    W32(call4(FSYS_FN_ERRNO, 0, 0, 0, 0)) = status;
    return moved;
}

/* 0x800EB9FC  The same for the write operation 0x800EABE0. */
uint32_t fsys_800eb9fc(uint32_t fd, uint32_t a1, uint32_t a2)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t moved = (uint32_t)-1, status, ioq = call4(FSYS_FN_GETIOQ, 0, 0, 0, 0);

    if (ioq == 0) {
        status = 0x3005;
    } else {
        W32(ioq + 0xC) = fd;
        status = call4(0x800EABE0u, ioq, a1, a2, 0);
        moved = W32(ioq + 0x18);
        call4(FSYS_FN_FREEIOQ, ioq, 0, 0, 0);
        if ((status & 0xFF) == 0) moved = status = 0;
    }
    W32(call4(FSYS_FN_ERRNO, 0, 0, 0, 0)) = status;
    return moved;
}

/* 0x800EBAA8  Makes the descriptor mask: shifts -1 left until bit 6 is clear (0xFFFFFF80) and stores its complement, 0x7F (the low seven
 * bits of a descriptor are the handle number, the rest is the generation). */
uint32_t fsys_800ebaa8(void)
{
    uint32_t m = (uint32_t)-1;

    W32(G_FSYS_FDMASK) = m;
    do {
        m = W32(G_FSYS_FDMASK) << 1;
        W32(G_FSYS_FDMASK) = m;
    } while ((m & 0x40) != 0);
    W32(G_FSYS_FDMASK) = ~m;
    return ~m;
}

/* 0x800EBAD4  The file record of an IOQ's descriptor (ioq+0xC): 0 when there is no IOQ, the handle number is >= 0x40 or its slot is
 * empty; halts when the slot's generation (+0x208) does not match the descriptor. */
uint32_t fsys_FsysTwistedFh_bad4(uint32_t ioq)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t mask, fd, fh, n;

    if (ioq == 0) return 0;
    mask = W32(G_FSYS_FDMASK);
    fd = W32(ioq + 0xC);
    if (mask == 0) mask = call4(0x800EBAA8u, 0, 0, 0, 0);
    n = fd & mask;
    if (n >= 0x40) return 0;
    fh = W32(G_FSYS_FDTAB + n * 4);
    if (fh == 0) return 0;
    if (W32(fh + 0x208) != n + 1) fatal(0x8014CF30u);
    return fh;
}

/* 0x800EBB60  Takes a free file-handle record (0x20C bytes, +0x208 = 0 when free) from the pool, starting at the hint, and enters it in the
 * descriptor table under handle number `arg & mask` (generation +0x208 = number + 1).  Returns 0 when the pool does not exist or is full. */
uint32_t lro_fopen_q_helper_bb60(uint32_t arg)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t mask = W32(G_FSYS_FDMASK), n, sr, idx, base, fh = 0;
    int32_t left;

    if (mask == 0) mask = call4(0x800EBAA8u, 0, 0, 0, 0);
    n = arg & mask;
    if (W32(G_FSYS_FHBASE) == 0) return 0;
    sr = call4(FSYS_FN_INTR, 0x7F00, 0, 0, 0);
    idx = W32(G_FSYS_FHHINT);
    left = I32(G_FSYS_FHCOUNT);
    if (left > 0) {
        uint32_t count = (uint32_t)left;
        base = W32(G_FSYS_FHBASE);
        do {
            if (W32(base + idx * 0x20C + 0x208) == 0) break;
            idx++;
            left--;
            if (!((int32_t)idx < (int32_t)count)) idx = 0;
        } while (left > 0);
    }
    if (left != 0) {
        fh = W32(G_FSYS_FHBASE) + idx * 0x20C;
        W32(fh + 0x208) = n + 1;
        W32(G_FSYS_FDTAB + n * 4) = fh;
        if (FSYS_U8(fh + 0x23) & 1) fatal(0x8014CF44u);
        idx++;
        if (!((int32_t)idx < I32(G_FSYS_FHCOUNT))) idx = 0;
        W32(G_FSYS_FHHINT) = idx;
    }
    call4(FSYS_FN_INTR, sr, 0, 0, 0);
    return fh;
}

/* 0x800EBCAC  Releases the file record `fh` of handle number `fd & mask`: checks the pool (halts when the record is not inside it or its
 * generation is wrong), clears the table slot and the generation and the flag bit 24 (+0x20). */
void fsys_FsysBadCached_bcac(uint32_t fh, uint32_t fd)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t mask = W32(G_FSYS_FDMASK), n, base;
    int32_t idx;

    if (mask == 0) mask = fsys_800ebaa8();
    n = fd & mask;
    if (fh == 0 || W32(G_FSYS_FHBASE) == 0 || (int32_t)n < 0 || (int32_t)n >= 0x41) fatal(0x8014CF5Cu);
    base = W32(G_FSYS_FHBASE);
    idx = (int32_t)((fh - base) * 0xC9484E2Bu) >> 2;
    if (idx < 0 || idx >= I32(G_FSYS_FHCOUNT) || W32(base + (uint32_t)idx * 0x20C + 0x208) != n + 1) fatal(0x8014CF70u);
    W32(fh + 0x208) = 0;
    W32(G_FSYS_FDTAB + n * 4) = 0;
    W32(fh + 0x20) &= 0xFEFFFFFFu;
}

/* 0x800EBDB4  Looks a name node up by its 24-bit key in the list of the volume that holds `vol`: returns the node's value (+4), or 0. */
uint32_t fsys_800ebdb4(uint32_t vol, uint32_t key)
{
    int32_t idx = (int32_t)((vol - 0x80213A00u) * 0x61F2A4BBu) >> 3;
    uint32_t node = W32(G_FSYS_VOLTAB + (uint32_t)idx * 0x648 + 0x20C);

    key &= 0xFFFFFF;
    if (node == 0) return 0;
    do {
        if ((W32(node + 8) & 0xFFFFFF) == key) break;
        node = W32(node);
    } while (node != 0);
    if (node == 0) return 0;
    return W32(node + 4);
}

/* 0x800EBE4C  Counts one more use of EEPROM counter `id` (saturating at 255): reads it (0x800CAF68) and writes it back (0x800CB050) plus one. */
void fsys_800ebe4c(uint32_t id)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t v = call4(0x800CAF68u, id, 0, 0, 0) + 1;

    if ((int32_t)v < 0x100) call4(0x800CB050u, id, v, 0, 0);
}

/* 0x800EBE88  Allocates one 0xCC-byte block from the pool at 0x802144F8 (first call: sizes the pool from the hook at 0x8014CF8C, else
 * 0x8014CF9C when a size is already known: 32 entries by default, -1 when the hook's value is 0 or missing) and counts the allocation
 * (0x802144FC = pool size, 0x80214500 = allocations). */
uint32_t fsys_FsysFqioBatch_be88(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t blk, h;

    if (W32(0x802144F8u) == 0) {
        if (W32(0x802144FCu) == 0) {
            h = call4(0x800CA394u, 0x8014CF8Cu, 0, 0, 0);
            if (h == 0) W32(0x802144FCu) = 0x20;
            else if ((h = W32(h + 4)) != 0) W32(0x802144FCu) = h;
            else W32(0x802144FCu) = 0x20;
        } else {
            h = call4(0x800CA394u, 0x8014CF9Cu, 0, 0, 0);
            if (h == 0) W32(0x802144FCu) = (uint32_t)-1;
            else if (W32(h + 4) == 0) W32(0x802144FCu) = (uint32_t)-1;
        }
        if (I32(0x802144FCu) <= 0) return 0;
    }
    blk = call4(0x800E8180u, 0x802144F8u, 0xCC, W32(0x802144FCu), 0);
    if (blk != 0) W32(0x80214500u) = W32(0x80214500u) + 1;
    return blk;
}

/* 0x800EBF60  Returns an unused block (+8 == 0) to the pool at 0x802144F8 (0x800E8360) and counts it (0x80214504); 0 for no block, 2 for one in use. */
uint32_t fsys_800ebf60(uint32_t blk)
{
    if (blk == 0) return 0;
    if (W32(blk + 8) != 0) return 2;
    W32(0x80214504u) = W32(0x80214504u) + 1;
    return call4(0x800E8360u, blk, 0x802144F8u, 0, 0);
}

/* 0x800EBFA4  Finds, in the extent list of file record `file` (+0: array of (start, length) pairs of 8 bytes, +4 bits 12..23: number of
 * pairs), the run that holds sector `sector`: out[0] = its start sector for `sector`, out[1] = the sectors left in the run, at most
 * `count`.  Both 0 when it is not found.  Returns `out`. */
uint32_t fsys_800ebfa4(uint32_t out, uint32_t file, uint32_t sector, uint32_t count)
{
    uint32_t start = 0, len = 0, skipped = 0;

    if (file != 0) {
        uint32_t ext = W32(file), n = (W32(file + 4) >> 12) & 0xFFF;

        while (n != 0) {
            uint32_t run = W32(ext + 4);

            if (run != 0) {
                if (sector < skipped) {
                    skipped += run;
                } else if (sector < skipped + run) {
                    uint32_t off = sector - skipped;

                    start = W32(ext) + off;
                    len = run - off;
                    if (count < len) len = count;
                    break;
                } else {
                    skipped += run;
                }
            }
            n--;
            ext += 8;
        }
    }
    W32(out) = start;
    W32(out + 4) = len;
    return out;
}

/* 0x800EC04C  Sets (bits >= 0) or clears (bits < 0: and-mask) flag bits in rec+0x10 with the interrupts masked; returns the old flags. */
uint32_t fsys_800ec04c(uint32_t rec, int32_t bits)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t sr = call4(FSYS_FN_INTR, 0x7F00, 0, 0, 0), old = W32(rec + 0x10);

    W32(rec + 0x10) = bits >= 0 ? (old | (uint32_t)bits) : (old & (uint32_t)bits);
    call4(FSYS_FN_INTR, sr, 0, 0, 0);
    return old;
}

/* 0x800EC5AC  The name hash of the volume's name lists: scans the string and returns 0, so every name is in bucket 0 (original behaviour). */
uint32_t fsys_800ec5ac(uint32_t str)
{
    uint8_t c;

    do c = FSYS_U8(str++);
    while (c != 0);
    return 0;
}

/* 0x800ECCA0  Selects an extent for an LRO open request, programs its volume state, and reads the selected 0x200-byte directory block. */
uint32_t lro_fopen_q_helper_cca0(uint32_t volume, gaddr out, uint32_t entry)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t volume_index, sector, status;
    gaddr extents;

    entry &= 0x00FFFFFFu;
    if (entry >= W32(volume + 0x390u)) {
        status = 0x1C05u;
        W32(out + 0x14u) = status;
        return status;
    }

    W32(volume + 0x1Cu) = 0x800EC848u;
    volume_index = (uint32_t)((int32_t)((volume - 0x80213A00u) * 0x61F2A4BBu) >> 3);
    W32(volume + 0x0Cu) = W32(volume + 0xE0u);
    extents = W32(volume + 0x37Cu);
    W32(volume + 0x10u) = 0;
    W32(volume + 0xC4u) = out;
    W32(volume + 0xB4u) = 0;
    sector = W32(extents + entry * 12u);

    if (sector == 0 || sector >= W32(volume + 0xF8u)) {
        status = 0x1C0Bu;
        W32(out + 0x14u) = status;
        return status;
    }

    status = call4(0x800E8948u, volume, W32(volume + 0xF0u) + sector,
                   W32(0x80213EB0u + volume_index * 0x648u + 0x210u), 0x200u);
    if ((status & 0xFFu) != 0) W32(out + 0x14u) = status;
    return status;
}
