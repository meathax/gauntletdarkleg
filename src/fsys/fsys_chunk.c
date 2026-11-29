/* Module fsys, part 2: the IOQ continuations that move a file's data in chunks (read 0x800EC0AC, write 0x800EC324).
 * The IOQ fields used: +0x0C descriptor, +0x10 flags, +0x14 status, +0x18 byte count, +0x1C completion callback, +0x80 the file's extent
 * record, +0x84 state (0 start, 1 find the next run, 2 a chunk finished), +0x8C current sector, +0x90 byte position of the chunk, +0x94 bytes
 * done, +0x98 sectors of the chunk, +0x9C bytes left, +0xAC (write: set = refuse), +0xBC the caller's completion callback, +0xC0 the volume's
 * flag word, +0xC4 the owner record (+0x10 = its flags), +0xC8 the device record (+0xF0 = the start offset).  Each continuation is its own
 * IOQ callback while it waits for a chunk. */
#include "fsys/fsys.h"

#define W32 FSYS_W32

static uint32_t call4(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) { return gdl_call_i4(fn, a0, a1, a2, a3); }

#define IOQ_STATE 0x84u
#define IOQ_SECTOR 0x8Cu
#define IOQ_POS 0x90u
#define IOQ_DONE 0x94u
#define IOQ_CHUNKSECT 0x98u
#define IOQ_LEFT 0x9Cu

/* The part of state 2 both share: a failed transfer on a volume with the flag 0x20000000 (except 0x3402 and 0x300C) becomes 0x3500 with
 * +0x200 bytes when none were counted. */
static void chunk_fix_status(uint32_t ioq)
{
    uint32_t vol = W32(ioq + 0xC0);

    if ((W32(ioq + 0x14) & 0xFF) != 0 && vol != 0 && (W32(vol) & 0x20000000u) != 0 && W32(ioq + 0x14) != 0x3402 &&
        W32(ioq + 0x14) != 0x300C) {
        W32(ioq + 0x14) = 0x3500;
        if (W32(ioq + 0x18) == 0) W32(ioq + 0x18) = W32(ioq + 0x18) + 0x200;
    }
}

/* (bytes + 511) / 512 as the original computes it (arithmetic shift of the biased value) */
static int32_t sectors_of(uint32_t bytes)
{
    int32_t v = (int32_t)(bytes + 0x1FF);

    if (v < 0) v = (int32_t)(bytes + 0x3FE);
    return v >> 9;
}

/* The chunk length of the sectors found: at most what is left, a multiple of 512 unless that would be 0. */
static uint32_t chunk_length(uint32_t sectors, uint32_t left)
{
    uint32_t len = sectors << 9;

    if (left < len) len = left;
    if ((len & 0x1FF) != 0 && (len & 0xFFFFFE00u) != 0) len &= 0xFFFFFE00u;
    return len;
}

/* 0x800EC0AC  Continuation of a read on the d0 device: the file must exist (0x300B) and not be flagged 4 (0x3012); then per chunk finds the
 * run of sectors (extents; 0x300C when there is none and nothing was read yet), starts the transfer 0x800E8948 and, when it has
 * finished (called again as the IOQ callback, state 2), advances the position.  At the end completes the IOQ with the bytes read in +0x18. */
void fsys_800ec0ac(uint32_t ioq)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t fh = call4(FSYS_FN_FD2FILE, W32(ioq + 0xC), 0, 0, 0), res, first, sectors, dev, len, st;
    int active = 1;

    if (fh == 0) {
        W32(ioq + 0x14) = 0x300B;
        active = 0;
    } else if ((W32(fh + 0x10) & 4) != 0) {
        W32(ioq + 0x14) = 0x3012;
        active = 0;
    }
    while (active) {
        st = W32(ioq + IOQ_STATE);
        if (st == 1) {
            res = gdl_guest_alloca(8);
            (void)call4(0x800EBFA4u, res, W32(ioq + 0x80), W32(ioq + IOQ_SECTOR), (W32(ioq + IOQ_LEFT) + 0x1FF) >> 9);
            first = W32(res);
            sectors = W32(res + 4);
            if (first == 0) {
                if (W32(ioq + 0x18) == 0) W32(ioq + 0x14) = 0x300C;
                break;
            }
            W32(ioq + IOQ_STATE) = 2;
            len = chunk_length(sectors, W32(ioq + IOQ_LEFT));
            W32(ioq + IOQ_CHUNKSECT) = sectors;
            if (W32(ioq + 0xC4) != 0) W32(ioq + 0x10) = W32(W32(ioq + 0xC4) + 0x10);
            dev = 0;
            if (W32(ioq + 0xC8) != 0) dev = W32(W32(ioq + 0xC8) + 0xF0);
            if (call4(0x800E8948u, ioq, first + dev, W32(ioq + IOQ_POS), len) == 0) return;
            break;
        }
        if (st < 2) {
            if (st != 0) {
                W32(ioq + 0x14) = 0x403;
                break;
            }
            W32(ioq + 0x1C) = 0x800EC0ACu;
            W32(ioq + IOQ_DONE) = 0;
            if (W32(ioq + IOQ_LEFT) == 0) break;
            W32(ioq + IOQ_STATE) = 1;
        } else {
            uint32_t n;

            if (st != 2) {
                W32(ioq + 0x14) = 0x403;
                break;
            }
            chunk_fix_status(ioq);
            if ((W32(ioq + 0x14) & 0xFF) != 0) break;
            n = W32(ioq + 0x18);
            W32(ioq + IOQ_DONE) = W32(ioq + IOQ_DONE) + n;
            W32(ioq + IOQ_POS) = W32(ioq + IOQ_POS) + n;
            W32(ioq + IOQ_LEFT) = W32(ioq + IOQ_LEFT) - n;
            W32(ioq + IOQ_SECTOR) = W32(ioq + IOQ_SECTOR) + (uint32_t)sectors_of(n);
            if (W32(ioq + IOQ_LEFT) == 0) break;
            W32(ioq + IOQ_STATE) = 1;
        }
    }
    W32(ioq + IOQ_STATE) = 0;
    W32(ioq + 0x18) = W32(ioq + IOQ_DONE);
    W32(ioq + 0x1C) = W32(ioq + 0xBC);
    call4(FSYS_FN_COMPLETE, ioq, 0, 0, 0);
}

/* 0x800EC324  The write twin of 0x800EC0AC (transfer 0x800E8AE0): also refuses (0x2804) a request with +0xAC set, takes "no run found" from
 * the run length (0x300C), does not clear +0x94 at the start and does not copy it to +0x18 at the end.  Original quirk kept: the register that
 * holds the loop flag is reloaded with the device pointer (+0xC8) when a chunk is started, so a call that started a chunk and then
 * sees it finished with bytes left completes the request when the record has no device pointer. */
void fsys_800ec324(uint32_t ioq)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t fh = call4(FSYS_FN_FD2FILE, W32(ioq + 0xC), 0, 0, 0), res, first, sectors, dev, len, st, loop = 1;
    int active = 1;

    if (fh == 0) {
        W32(ioq + 0x14) = 0x300B;
        active = 0;
    } else if ((W32(fh + 0x10) & 4) != 0) {
        W32(ioq + 0x14) = 0x3012;
        active = 0;
    } else if (W32(ioq + 0xAC) != 0) {
        W32(ioq + 0x14) = 0x2804;
        active = 0;
    }
    while (active) {
        st = W32(ioq + IOQ_STATE);
        if (st == 1) {
            res = gdl_guest_alloca(8);
            dev = W32(ioq + 0xC8);
            loop = dev;
            (void)call4(0x800EBFA4u, res, W32(ioq + 0x80), W32(ioq + IOQ_SECTOR), (W32(ioq + IOQ_LEFT) + 0x1FF) >> 9);
            first = W32(res);
            sectors = W32(res + 4);
            if (sectors == 0) {
                W32(ioq + 0x14) = 0x300C;
                break;
            }
            W32(ioq + IOQ_STATE) = 2;
            len = chunk_length(sectors, W32(ioq + IOQ_LEFT));
            W32(ioq + IOQ_CHUNKSECT) = sectors;
            if (W32(ioq + 0xC4) != 0) W32(ioq + 0x10) = W32(W32(ioq + 0xC4) + 0x10);
            if (call4(0x800E8AE0u, ioq, first + (dev != 0 ? W32(dev + 0xF0) : 0), W32(ioq + IOQ_POS), len) == 0) return;
            break;
        }
        if (st < 2) {
            if (st != 0) {
                W32(ioq + 0x14) = 0x403;
                break;
            }
            W32(ioq + 0x1C) = 0x800EC324u;
            if (W32(ioq + IOQ_LEFT) == 0) break;
            W32(ioq + IOQ_STATE) = 1;
        } else {
            uint32_t n;

            if (st != 2) {
                W32(ioq + 0x14) = 0x403;
                break;
            }
            chunk_fix_status(ioq);
            if ((W32(ioq + 0x14) & 0xFF) != 0) break;
            n = W32(ioq + 0x18);
            W32(ioq + IOQ_DONE) = W32(ioq + IOQ_DONE) + n;
            W32(ioq + IOQ_LEFT) = n < W32(ioq + IOQ_LEFT) ? W32(ioq + IOQ_LEFT) - n : 0;
            W32(ioq + IOQ_POS) = W32(ioq + IOQ_POS) + n;
            W32(ioq + IOQ_SECTOR) = W32(ioq + IOQ_SECTOR) + (uint32_t)sectors_of(n);
            if (W32(ioq + IOQ_LEFT) == 0) break;
            W32(ioq + IOQ_STATE) = 1;
            if (loop == 0) break;
        }
    }
    W32(ioq + 0x1C) = W32(ioq + 0xBC);
    W32(ioq + IOQ_STATE) = 0;
    call4(FSYS_FN_COMPLETE, ioq, 0, 0, 0);
}
