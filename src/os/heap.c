/* Heap: the arena allocator of the C runtime (newlib's malloc family: every routine takes the arena, newlib's
 * "reent" structure, as its first argument) and the boot-time memory set-up.
 *
 * Arena (struct at the guest address `arena`; only the fields the allocator uses):
 *   +0x00        error number (set to 12, ENOMEM, when the pool is exhausted)
 *   +0x04/08/0C  pointers to the three stdio file records inside the structure (set by OsArenaReset)
 *   +0x30        1 after a reset
 *   +0x80        free list: blocks sorted by size, smallest first
 *   +0x84        list of allocated blocks (new blocks go to the front)
 *   +0x88        the pool this arena takes new memory from (see below)
 *   +0x8C        1: the allocator does not need to disable interrupts for this arena
 *   +0x90        (kept across a reset)
 * Block: an 8-byte header {u32 size in 8-byte units, u32 next block of the list}; the user's memory follows and is
 * `size` units long, so a block occupies 8 + 8*size bytes.
 * Pool record (struct at arena+0x88): +8 start, +0xC size, +0x10 next free address, +0x14 bytes left, +0x18 1 after reset.
 * Interrupts are disabled around list changes by FN_OS_SETSR (startup_800111c8), which swaps the interrupt-mask bits
 * of CP0 Status: it is called through the bridge, so both sides execute the same code. */
#include "gdl_os.h"
#include "debug/selftest_menu.h"

#define U32(a) GVAR(uint32_t, (a))
#define A_FREE 0x80u
#define A_ALLOC 0x84u
#define A_POOL 0x88u
#define A_NOINT 0x8Cu
#ifndef GDL_DECOMP_LIVE_STACK
extern void dv_guest_frame_saved(uint32_t site, gaddr frame, uint32_t size);
#define HEAP_FRAME_SAVED(site, frame, size) dv_guest_frame_saved((site), (frame), (size))
#else
#define HEAP_FRAME_SAVED(site, frame, size) ((void)0)
#endif

static uint32_t irq_off(void) { return gdl_call_i4(FN_OS_SETSR, 0x7F00u, 0, 0, 0); }
static void irq_restore(uint32_t sr) { gdl_call_i4(FN_OS_SETSR, sr, 0, 0, 0); }

/* 0x800CDA24
 * Put `node` into list `list` of the arena (0 = free list, kept sorted by size, the new block goes before the first
 * one that is at least as large; 1 = allocated list, new block first).  Returns 1 for a null arena or node, else 0. */
static int32_t OsListInsertBody(gaddr arena, int32_t list, gaddr node)
{
    uint32_t sr = 0;
    gaddr link, cur;

    if (node == 0 || arena == 0)
        return 1;
    if (U32(arena + A_NOINT) == 0)
        sr = irq_off();
    link = arena + (uint32_t)list * 4u + A_FREE;
    if (list == 0) {
        cur = U32(link);
        if (cur != 0) {
            do {
                if (U32(node) <= U32(cur))
                    break;
                link = cur + 4;
                cur = U32(cur + 4);
            } while (cur != 0);
        }
        if (link != arena + A_FREE)
            U32(node + 4) = cur;
        else
            U32(node + 4) = U32(link);
    } else {
        U32(node + 4) = U32(link);
    }
    U32(link) = node;
    if (U32(arena + A_NOINT) == 0)
        irq_restore(sr);
    return 0;
}

/* 0x800CDB08
 * Take `node` out of list `list`.  Returns 0 when it was found, 1 when not (or null arena / node). */
static int32_t OsListRemoveBody(gaddr arena, int32_t list, gaddr node)
{
    uint32_t sr = 0;
    int32_t ret;

    if (node == 0 || arena == 0)
        return 1;
    if (U32(arena + A_NOINT) == 0)
        sr = irq_off();
    {
        gaddr link = arena + (uint32_t)list * 4u + A_FREE;
        gaddr cur = U32(link);
        ret = 1;
        if (cur != 0) {
            do {
                if (cur == node)
                    break;
                link = cur + 4;
                cur = U32(cur + 4);
            } while (cur != 0);
            ret = 0;
            if (cur == 0) {
                ret = 1;
            } else {
                U32(link) = U32(node + 4);
                U32(node + 4) = 0;
            }
        }
    }
    if (U32(arena + A_NOINT) == 0)
        irq_restore(sr);
    return ret;
}

/* The original list entries allocate 0x20 and save s0..s2/ra before testing
 * arguments. Call adapters pass the live register words from the raw callsite. */
int32_t OsListInsertWithEntryState(gaddr arena, int32_t list, gaddr node, const OsListEntryRegs *regs)
{
    gaddr frame = gdl_guest_frame(0x20u);
    U32(frame + 0x10u) = regs->s0;
    U32(frame + 0x14u) = regs->s1;
    U32(frame + 0x18u) = regs->s2;
    U32(frame + 0x1Cu) = regs->ra;
    HEAP_FRAME_SAVED(0x800CDA24u, frame, 0x20u);
    int32_t result = OsListInsertBody(arena, list, node);
    gdl_guest_frame_release();
    return result;
}

int32_t OsListRemoveWithEntryState(gaddr arena, int32_t list, gaddr node, const OsListEntryRegs *regs)
{
    gaddr frame = gdl_guest_frame(0x20u);
    U32(frame + 0x10u) = regs->s0;
    U32(frame + 0x14u) = regs->s1;
    U32(frame + 0x18u) = regs->s2;
    U32(frame + 0x1Cu) = regs->ra;
    HEAP_FRAME_SAVED(0x800CDB08u, frame, 0x20u);
    int32_t result = OsListRemoveBody(arena, list, node);
    gdl_guest_frame_release();
    return result;
}

int32_t OsListInsert(gaddr arena, int32_t list, gaddr node)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    return OsListInsertBody(arena, list, node);
}

int32_t OsListRemove(gaddr arena, int32_t list, gaddr node)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    return OsListRemoveBody(arena, list, node);
}

/* 0x800CE810
 * Take n bytes (negative n: give back) from the arena's pool; returns the old break, or -1 (and error number 12 in
 * the arena) when the pool is missing or too small. */
int32_t OsArenaGrow(gaddr arena, int32_t n)
{
    gaddr pool;
    uint32_t old;

    if (arena == 0)
        return -1;
    pool = U32(arena + A_POOL);
    if (pool == 0) {
        U32(arena) = 12;
        return -1;
    }
    if (n < 0) {
        if ((int32_t)((uint32_t)n + U32(pool + 0x14)) < 0) {
            U32(arena) = 12;
            return -1;
        }
    } else if ((int32_t)U32(pool + 0x14) < n) {
        U32(arena) = 12;
        return -1;
    }
    old = U32(pool + 0x10);
    U32(pool + 0x10) = old + (uint32_t)n;
    U32(pool + 0x14) = U32(pool + 0x14) - (uint32_t)n;
    return (int32_t)old;
}

/* 0x800CDD1C
 * malloc: the first free block of at least (size+7)/8 units (the list is sorted, so the smallest that fits), split when
 * the rest holds at least two units; otherwise a new block from the pool.  Returns the user address or 0. */
gaddr OsMalloc(gaddr arena, int32_t size)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t sr = 0;
    int32_t units7;
    uint32_t units;
    gaddr cur, link;

    if (arena == 0)
        return 0;
    units7 = (int32_t)((uint32_t)size + 7u);
    if (size < 1)
        return 0;
    if (units7 < 0)
        units7 = (int32_t)((uint32_t)size + 14u);
    units = (uint32_t)(units7 >> 3);
    if (U32(arena + A_NOINT) == 0)
        sr = irq_off();
    cur = U32(arena + A_FREE);
    link = arena + A_FREE;
    if (cur != 0) {
        do {
            if (units <= U32(cur))
                break;
            link = cur + 4;
            cur = U32(cur + 4);
        } while (cur != 0);
        if (cur != 0) {
            uint32_t have;
            U32(link) = U32(cur + 4);
            if (U32(arena + A_NOINT) == 0)
                irq_restore(sr);
            have = U32(cur);
            if (have - units > 1) {
                U32(cur) = units;
                U32(cur + units * 8 + 8) = have - units - 1;
                OsListInsert(arena, 0, cur + units * 8 + 8);
            }
            OsListInsert(arena, 1, cur);
            return cur + 8;
        }
    }
    if (U32(arena + A_NOINT) == 0)
        irq_restore(sr);
    {
        int32_t p = OsArenaGrow(arena, (int32_t)((units + 1) * 8));
        if (p != -1) {
            U32((uint32_t)p) = units;
            OsListInsert(arena, 1, (uint32_t)p);
            return (uint32_t)p + 8;
        }
    }
    return 0;
}

/* 0x800CDBD4
 * free: take the block out of the allocated list, merge it with the free blocks that end where it starts or start
 * where it ends, and put the result into the free list. */
static uint64_t OsFreeCoreR2(gaddr arena, gaddr ptr, uint64_t entry_r2, const OsFreeEntryRegs *regs)
{
    uint32_t sr = 0;
    gaddr blk, end, cur, next_link;
    uint64_t result = entry_r2;
    gaddr frame = gdl_guest_frame(0x28u);

    U32(frame + 0x10u) = regs->s0;
    U32(frame + 0x14u) = regs->s1;
    U32(frame + 0x18u) = regs->s2;
    U32(frame + 0x1Cu) = regs->s3;
    U32(frame + 0x20u) = regs->s4;
    U32(frame + 0x24u) = regs->ra;
    HEAP_FRAME_SAVED(0x800CDBD4u, frame, 0x28u);

    if (arena == 0 || ptr == 0)
        goto done;
    blk = ptr - 8;
    {
        OsListEntryRegs child = { ptr, blk, regs->s2, 0x800CDC14u };
        int32_t status = OsListRemoveWithEntryState(arena, 1, blk, &child);
        if (status != 0) {
            result = (uint64_t)(int64_t)status;
            goto done;
        }
    }
    if (U32(arena + A_NOINT) == 0)
        sr = irq_off();
    end = blk + U32(blk) * 8 + 8;
    cur = U32(arena + A_FREE);
    while (cur != 0) {
        if (cur + U32(cur) * 8 + 8 == blk) {
            OsListEntryRegs child = { cur, blk, end, 0x800CDC70u };
            OsListRemoveWithEntryState(arena, 0, cur, &child);
            next_link = arena + A_FREE;
            U32(cur) = U32(cur) + 1 + U32(blk);
            blk = cur;
        } else {
            next_link = cur + 4;
            if (cur == end) {
                uint32_t n;
                OsListEntryRegs child = { cur, blk, end, 0x800CDCA8u };
                OsListRemoveWithEntryState(arena, 0, cur, &child);
                next_link = arena + A_FREE;
                n = U32(blk) + 1 + U32(cur);
                end = blk + n * 8 + 8;
                U32(blk) = n;
            }
        }
        cur = U32(next_link);
    }
    if (U32(arena + A_NOINT) == 0)
        irq_restore(sr);
    {
        OsListEntryRegs child = { 0u, blk, end, 0x800CDCFCu };
        result = (uint64_t)(int64_t)OsListInsertWithEntryState(arena, 0, blk, &child);
    }
done:
    gdl_guest_frame_release();
    return result;
}

void OsFree(gaddr arena, gaddr ptr)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    const OsFreeEntryRegs regs = { 0 };
    (void)OsFreeCoreR2(arena, ptr, 0, &regs);
}

/* Hidden-r2 adapter for the raw 0x800CDBD4 entry used by register-sensitive callers. */
uint64_t OsFreeWithEntryV0(gaddr arena, gaddr ptr, uint64_t entry_r2)
{
    const OsFreeEntryRegs regs = { 0 };
    return OsFreeCoreR2(arena, ptr, entry_r2, &regs);
}

uint64_t OsFreeWithEntryState(gaddr arena, gaddr ptr, uint64_t entry_r2, const OsFreeEntryRegs *regs)
{
    return OsFreeCoreR2(arena, ptr, entry_r2, regs);
}

/* 0x800CDE54
 * realloc.  size < 0 -> 0; ptr 0 -> malloc; ptr not 8-aligned -> 0; size 0 -> free, returns 0.  Same size class or a
 * shrink by one unit: unchanged.  Shrink: the tail becomes a free block.  Grow: absorb the free block that follows
 * when it is big enough, else malloc + copy + free. */
gaddr OsRealloc(gaddr arena, gaddr ptr, int32_t size)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t sr = 0;
    int32_t units7;
    uint32_t units, old;
    gaddr blk, cur, link;

    if (size < 0)
        return 0;
    if (ptr == 0)
        return OsMalloc(arena, size);
    if ((ptr & 7) != 0)
        return 0;
    if (size == 0) {
        OsFree(arena, ptr);
        return 0;
    }
    units7 = (int32_t)((uint32_t)size + 7u);
    if (units7 < 0)
        units7 = (int32_t)((uint32_t)size + 14u);
    old = U32(ptr - 8);
    units = (uint32_t)(units7 >> 3);
    blk = ptr - 8;
    if (units == old)
        return ptr;
    if ((int32_t)units < (int32_t)old) {
        if (old - units < 2)
            return ptr;
        if (U32(arena + A_NOINT) == 0)
            sr = irq_off();
        U32(blk + units * 8 + 8) = old - 1 - units;
        U32(blk + units * 8 + 12) = 0;
        U32(blk) = units;
        OsListInsert(arena, 0, blk + units * 8 + 8);
        if (U32(arena + A_NOINT) == 0)
            irq_restore(sr);
        return ptr;
    }
    if (U32(arena + A_NOINT) == 0)
        sr = irq_off();
    cur = U32(arena + A_FREE);
    link = arena + A_FREE;
    if (cur != 0) {
        do {
            if (cur == blk + old * 8 + 8)
                break;
            link = cur + 4;
            cur = U32(cur + 4);
        } while (cur != 0);
        if (cur != 0) {
            int32_t tot = (int32_t)(U32(blk) + U32(cur) + 1);
            if ((int32_t)units <= tot) {
                U32(link) = U32(cur + 4);
                if ((uint32_t)(tot - (int32_t)units) < 2) {
                    U32(blk) = (uint32_t)tot;
                } else {
                    U32(blk + units * 8 + 8) = (uint32_t)tot - units - 1;
                    OsListInsert(arena, 0, blk + units * 8 + 8);
                    U32(blk) = units;
                }
                if (U32(arena + A_NOINT) == 0)
                    irq_restore(sr);
                return ptr;
            }
        }
    }
    if (U32(arena + A_NOINT) == 0)
        irq_restore(sr);
    {
        gaddr n = OsMalloc(arena, size);
        if (n != 0) {
            OsMemcpy(GPTR(void, n), GPTR(void, ptr), (int32_t)(old << 3));
            OsFree(arena, ptr);
        }
        return n;
    }
}

/* 0x800CE0C8 calloc: n*size bytes, cleared. */
gaddr OsCalloc(gaddr arena, int32_t n, int32_t size)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t total = (int32_t)((uint32_t)n * (uint32_t)size);
    gaddr p = OsMalloc(arena, total);
    if (p != 0)
        OsMemset(GPTR(void, p), 0, total);
    return p;
}

/* 0x800CE120 / 0x800CE140 / 0x800CE160: the *_r entry points (the callers pass the arena in a0). */
gaddr OsMallocR(gaddr arena, int32_t size) { return OsMalloc(arena, size); }
gaddr OsReallocR(gaddr arena, gaddr ptr, int32_t size) { return OsRealloc(arena, ptr, size); }
uint64_t OsFreeR(gaddr arena, gaddr ptr)
{
    const OsFreeEntryRegs regs = { 0 };
    return OsFreeRWithEntryState(arena, ptr, 0, &regs);
}
uint64_t OsFreeRWithEntryV0(gaddr arena, gaddr ptr, uint64_t entry_r2)
{
    const OsFreeEntryRegs regs = { 0 };
    return OsFreeRWithEntryState(arena, ptr, entry_r2, &regs);
}

uint64_t OsFreeRWithEntryState(gaddr arena, gaddr ptr, uint64_t entry_r2, const OsFreeEntryRegs *entry_regs)
{
    gaddr frame = gdl_guest_frame(0x18u);
    OsFreeEntryRegs child = *entry_regs;
    U32(frame + 0x10u) = entry_regs->ra;
    HEAP_FRAME_SAVED(0x800CE160u, frame, 0x18u);
    child.ra = 0x800CE174u;
    uint64_t result = OsFreeCoreR2(arena, ptr, entry_r2, &child);
    gdl_guest_frame_release();
    return result;
}

/* 0x800CE180
 * Allocate from the first pool record (of the five at G_HEAP_POOLS, 0x1C bytes each: +0 type, +4 arena, +0x14 size
 * limit) whose type is not 5 and whose limit exceeds `size`; the last record of type 5 is the fall-back.  The block
 * address goes to *out (0 on failure); returns the arena of the record that served it, or 0. */
gaddr OsPoolAlloc(gaddr out, uint32_t size)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr ent = G_HEAP_POOLS;    /* current record */
    gaddr fb = 0;                /* fall-back record (type 5) */
    gaddr res = 0;
    uint32_t i;

    if (out == 0 || size == 0)
        return 0;
    for (i = 0; i < 5; i++, ent += 0x1C) {
        if (U32(ent) == 5) {
            fb = ent;
        } else if (size < U32(ent + 0x14)) {
            res = OsMalloc(U32(ent + 4), (int32_t)size);
            if (res != 0) {
                U32(out) = res;
                return U32(ent + 4);
            }
        }
    }
    if (fb == 0) {
        U32(out) = 0;
    } else if (size < U32(fb + 0x14)) {
        res = OsMalloc(U32(fb + 4), (int32_t)size);
        U32(out) = res;
        ent = fb;
    } else {
        U32(out) = 0;
    }
    return res != 0 ? U32(ent + 4) : 0;
}

/* 0x800CE294 .. 0x800CE3E8: the same entry points on the default arena (G_REENT_PTR). */
gaddr OsMallocD(int32_t size) { return OsMalloc(U32(G_REENT_PTR), size); }
gaddr OsReallocD(gaddr ptr, int32_t size) { return OsRealloc(U32(G_REENT_PTR), ptr, size); }
gaddr OsMallocD2(int32_t size) { return OsMalloc(U32(G_REENT_PTR), size); }
gaddr OsCallocD(int32_t n, int32_t size) { return OsCalloc(U32(G_REENT_PTR), n, size); }
gaddr OsReallocD2(gaddr ptr, int32_t size) { return OsRealloc(U32(G_REENT_PTR), ptr, size); }
void OsFreeD(gaddr ptr) { OsFree(U32(G_REENT_PTR), ptr); }
int32_t OsArenaPoolFreeD(void) { return (int32_t)OsArenaPoolFree(U32(G_REENT_PTR)); }

/* 0x800CE884 bytes left in the pool of the arena (0 without arena or pool). */
uint32_t OsArenaPoolFree(gaddr arena)
{
    if (arena == 0 || U32(arena + A_POOL) == 0)
        return 0;
    return U32(U32(arena + A_POOL) + 0x14);
}

/* 0x800CE8AC total size in bytes of the blocks of the free list. */
int32_t OsArenaFreeBytes(gaddr arena)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t sr;
    int32_t total = 0;
    gaddr p;

    if (arena == 0)
        return 0;
    sr = irq_off();
    for (p = U32(arena + A_FREE); p != 0; p = U32(p + 4))
        total += (int32_t)(U32(p) * 8);
    irq_restore(sr);
    return total;
}

/* 0x800CE910 free list bytes plus bytes left in the pool. */
int32_t OsArenaAvailable(gaddr arena)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const uint64_t s1 = gdl_guest_gpr_read64(17u);
    int32_t a;

    if (arena == 0) {
        gdl_guest_gpr_out_set(17u, s1);
        return 0;
    }
    a = (int32_t)OsArenaPoolFree(arena);
    a += OsArenaFreeBytes(arena);
    /* OsArenaFreeBytes saved s1 with SW and restored it with LW */
    gdl_guest_gpr_out_set(17u, (uint64_t)(int64_t)(int32_t)s1);
    return a;
}

/* 0x800CE974 / 0x800CE998 on the default arena. */
int32_t OsDefaultAvailable(void) { return OsArenaAvailable(U32(G_REENT_PTR)); }
void OsDefaultReset(void) { OsArenaResetIf(U32(G_REENT_PTR)); }

/* 0x800CE954 */
void OsArenaResetIf(gaddr arena)
{
    /* OsArenaReset saves s0..s5 with SW and restores them with LW: on that path they come back sign-extended from their
     * low words; on the other path they keep their values */
    uint32_t k;

    if (arena != 0)
        OsArenaReset(arena);
    for (k = 16u; k <= 21u; ++k) {
        uint64_t v = gdl_guest_gpr_read64(k);
        gdl_guest_gpr_out_set(k, arena != 0 ? (uint64_t)(int64_t)(int32_t)v : v);
    }
}

/* 0x800CE510
 * Clear the arena structure (0x314 bytes) keeping its interrupt flag, +0x88 pool and +0x90, set the pointers to the
 * three stdio records inside it and, if it has a pool, make the whole pool free again (cleared). */
void OsArenaReset(gaddr arena)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    uint32_t flag = U32(arena + A_NOINT);
    uint32_t sr = 0;
    uint32_t w90, pool;

    if (flag == 0)
        sr = irq_off();
    w90 = U32(arena + 0x90);
    pool = U32(arena + A_POOL);
    OsMemset(GPTR(void, arena), 0, 0x314);
    U32(arena + 4) = arena + 0x208;
    U32(arena + 8) = arena + 0x260;
    U32(arena + A_NOINT) = flag;
    U32(arena + 0xC) = arena + 0x2B8;
    U32(arena + 0x30) = 1;
    U32(arena + 0x90) = w90;
    U32(arena + A_POOL) = pool;
    if (pool != 0) {
        if ((int32_t)U32(pool + 0xC) > 0) {
            U32(pool + 0x14) = U32(pool + 0xC);
            U32(pool + 0x10) = U32(pool + 8);
            OsMemset(GPTR(void, U32(pool + 8)), 0, (int32_t)U32(pool + 0xC));
        }
        U32(pool + 0x18) = 1;
    }
    if (flag == 0)
        irq_restore(sr);
}

/* 0x800CE40C
 * Value of the hook record `name` (selftest_menu's StHookFind: record +4), or `dflt` when there is none. */
uint32_t OsConfigValue(gaddr name, uint32_t dflt)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr rec = StHookFind(name, 0);
    return rec != 0 ? U32(rec + 4) : dflt;
}

#define G_STR_STACK_SIZE 0x8013E72Cu /* "STACK_SIZE" */
#define G_STR_BSS_LIMIT 0x8013E738u  /* "BSS_LIMIT" */

/* 0x800CE444
 * Boot-time bump allocator: n bytes (rounded up to 8) from G_HEAP_BREAK (initialised to 0x80289A50 on first use);
 * returns the address, n == 0 returns the current break, 0 when the limit would be exceeded.  The limit is
 * BSS_LIMIT - STACK_SIZE: the BSS_LIMIT hook value minus the STACK_SIZE value (default 0x10000); when the hook is
 * missing the original passes the address of its own frame local as the default, so the limit then depends on the
 * stack pointer: the function takes the original's frame (0x28 bytes, the local at +0x10). */
uint32_t OsStackSize(int32_t n)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x28);
    uint32_t limit, r, sr, res = 0;

    U32(frame + 0x10) = OsConfigValue(G_STR_STACK_SIZE, 0x10000);
    r = OsConfigValue(G_STR_BSS_LIMIT, frame + 0x10);
    limit = 0;
    if (r != 0)
        limit = r - U32(frame + 0x10);
    if (n >= 0) {
        uint32_t sz = ((uint32_t)n + 7u) & 0xFFFFFFF8u;
        sr = irq_off();
        if (U32(G_HEAP_BREAK) == 0)
            U32(G_HEAP_BREAK) = 0x80289A50u;
        if (limit == 0 || U32(G_HEAP_BREAK) + sz <= limit) {
            res = U32(G_HEAP_BREAK);
            U32(G_HEAP_BREAK) = res + sz;
        } else {
            res = 0;
        }
        irq_restore(sr);
    }
    gdl_guest_frame_release();
    return res;
}
