/* Particle systems, part 1 (0x800BB6D8 .. 0x800C0044): the particle heap, the lists of systems, the per-frame tick.
 * See mb_psys.h. */
#include "gdl_fp.h"
#include "mb_psys.h"

#define PSYS_HEAP() GPTR(PsysHeap, G_PSYS_HEAP)
#define PSYS_U32(psys, off) GVAR(uint32_t, (psys) + (off))

/* Checksum words of the nine 0x138-byte parameter blocks that follow 0x8015898C downwards (the world particle
 * parameter records).  Once, at start-up: the last word of a block is the sum of its first 0x4D words (the nine
 * words from the 0x40-byte-offset area 0x801589CC - 0x138 * n are summed byte by byte) xor 0xAAAA5555; blocks
 * whose first word is at most 0x100 get 0. */
/* 0x800BB6D8 */
void mb_psys_800bb6d8(void)
{
    if (GVAR(uint32_t, G_PSYS_SUM_DONE) != 0) return;
    gaddr rec = 0x8015898Cu;  /* t2 */
    gaddr special = 0x801589CCu; /* t3: words from here to special + 0x20 are summed byte by byte */
    for (int n = 8; n >= 0; n--) {
        uint32_t sum = 0;
        if (GVAR(uint32_t, rec) < 0x101u) {
            GVAR(uint32_t, rec + 0x134) = 0;
        } else {
            gaddr p = rec;
            for (uint32_t left = 0x134; left != 0; left -= 4, p += 4) {
                if (p < special || special + 0x20 < p) {
                    sum += GVAR(uint32_t, p);
                } else {
                    sum += GVAR(uint8_t, p) + GVAR(uint8_t, p + 1) + GVAR(uint8_t, p + 2) + GVAR(uint8_t, p + 3);
                }
            }
            GVAR(uint32_t, rec + 0x134) = sum ^ 0xAAAA5555u;
        }
        rec -= 0x138;
        special -= 0x138;
    }
    GVAR(uint32_t, G_PSYS_SUM_DONE) = 1;
}

/* 0x800BB7B8: sets up a heap descriptor over `size` bytes taken from the game heap: one free block. */
void mb_psys_800bb7b8(gaddr heap_addr, uint32_t size)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    PsysHeap *h = GPTR(PsysHeap, heap_addr);
    h->external_bytes = 0;
    h->size = (uint16_t)size;
    h->free_bytes = (uint16_t)size;
    h->free_blocks = 1;
    h->used_blocks = 0;
    gaddr blk = gdl_call_i4(FN_MALLOC, size, 0, 0, 0);
    h->base = blk;
    h->first = blk;
    h->last = blk;
    h->rover = blk;
    GVAR(uint32_t, blk + 4) = 0;
    GVAR(uint32_t, blk + 8) = 0;
    GVAR(uint32_t, blk + 0xC) = 0;
    GVAR(uint32_t, blk) = h->size;
}

static void bad_free(uint32_t code)
{
    gdl_call_i4(FN_FATAL_ERROR, FN_PSYS_FATAL_FORMAT_BAD_FREE, code, 0, 0);
}

/* 0x800BB824 freePsysMem: returns a block to the particle heap, merging it with a free neighbour on either side.
 * Every inconsistency of the neighbour links is reported with FatalError and a code (1..0xB); the block is then
 * left alone. */
void freePsysMem(gaddr mem)
{
    PsysHeap *h = PSYS_HEAP();
    gaddr blk = mem - 16;
    uint32_t next = GVAR(uint32_t, blk + 4);
    uint32_t prev = GVAR(uint32_t, blk + 8);
    int32_t size = -GVAR(int32_t, blk);
    int32_t next_size = 0, prev_size = 0;

    if (next == 0) {
        if (h->last != blk) { bad_free(1); return; }
        if (blk + size != h->base + h->size) { bad_free(0xB); return; }
    } else {
        if (GVAR(uint32_t, next + 8) != blk) { bad_free(2); return; }
        if (size != (int32_t)(next - blk)) { bad_free(3); return; }
        next_size = GVAR(int32_t, next);
        if (next_size <= 0) {
            if (next_size == 0) { bad_free(0xA); return; }
            next = 0; /* in use: nothing to merge */
        }
    }
    if (prev == 0) {
        if (h->first != blk) { bad_free(4); return; }
    } else {
        if (GVAR(uint32_t, prev + 4) != blk) { bad_free(5); return; }
        prev_size = GVAR(int32_t, prev);
        if (prev_size <= 0) {
            if (prev_size == 0) { bad_free(9); return; }
            prev_size = -prev_size;
            prev = 0;
        } else if (prev_size != (int32_t)(blk - GVAR(uint32_t, blk + 8))) {
            bad_free(6);
            return;
        }
    }

    h->free_bytes = (uint16_t)(h->free_bytes + size);
    h->used_blocks = (uint16_t)(h->used_blocks - 1);
    h->free_blocks = (uint16_t)(h->free_blocks + 1);
    if (next != 0) {
        uint32_t after = GVAR(uint32_t, next + 4);
        GVAR(uint32_t, blk + 4) = after;
        h->rover = blk;
        if (after == 0) h->last = blk;
        else GVAR(uint32_t, after + 8) = blk;
        h->free_blocks = (uint16_t)(h->free_blocks - 1);
        size += next_size;
    }
    if (prev != 0) {
        uint32_t after = GVAR(uint32_t, blk + 4);
        GVAR(uint32_t, prev + 4) = after;
        h->rover = prev;
        if (after == 0) h->last = prev;
        else GVAR(uint32_t, after + 8) = prev;
        blk = prev;
        h->free_blocks = (uint16_t)(h->free_blocks - 1);
        size += prev_size;
    }
    GVAR(int32_t, blk) = size;
    GVAR(int32_t, blk + 0xC) = -1;
}

/* 0x800BB9CC: first fit from the rover, `size` rounded up to 16 with the 16-byte header; a remainder under 297
 * bytes stays with the block.  Returns the address after the header or 0. */
gaddr mb_psys_800bb9cc(int64_t size, uint32_t tag)
{
    PsysHeap *h = PSYS_HEAP();
    if (size <= 0 || (int64_t)h->free_bytes < size) return 0;
    int32_t need = (int32_t)(((int32_t)size + 31) & ~15);
    gaddr blk = h->rover;
    while (GVAR(int32_t, blk) < need) {
        blk = GVAR(uint32_t, blk + 4);
        if (blk == 0) blk = h->first;
        if (blk == h->rover) return 0;
    }
    GVAR(uint32_t, blk + 0xC) = tag;
    if ((uint32_t)(GVAR(int32_t, blk) - need) < 297u) {
        uint32_t nxt = GVAR(uint32_t, blk + 4);
        h->rover = nxt;
        if (nxt == 0) h->rover = h->first;
        int32_t whole = GVAR(int32_t, blk);
        GVAR(int32_t, blk) = -whole;
        h->used_blocks = (uint16_t)(h->used_blocks + 1);
        h->free_bytes = (uint16_t)(h->free_bytes - whole);
        h->free_blocks = (uint16_t)(h->free_blocks - 1);
        return blk + 16;
    }
    uint32_t nxt = GVAR(uint32_t, blk + 4);
    gaddr rest = blk + need;
    GVAR(uint32_t, blk + 4) = rest;
    GVAR(uint32_t, rest + 8) = blk;
    GVAR(uint32_t, rest + 4) = nxt;
    if (nxt == 0) h->last = rest;
    else GVAR(uint32_t, nxt + 8) = rest;
    h->rover = rest;
    GVAR(int32_t, rest) = GVAR(int32_t, blk) - need;
    GVAR(int32_t, blk) = -need;
    h->used_blocks = (uint16_t)(h->used_blocks + 1);
    h->free_bytes = (uint16_t)(h->free_bytes - need);
    return blk + 16;
}

/* 0x800BBAF8: destroys a system: detaches and frees its node, then returns its ring (+8) and the record itself to
 * the particle heap (only when the record came from it: +4 clear). */
void mb_psys_800bbaf8(gaddr psys)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr node = PSYS_U32(psys, PSYS_NODE_BACK);
    if (node != 0) {
        GVAR(uint32_t, node + 0x14) = 0;
        MBRemoveNode(node, 0);
        PSYS_U32(psys, PSYS_NODE_BACK) = 0;
    }
    if (PSYS_U32(psys, 4) == 0) {
        if (PSYS_U32(psys, 8) != 0) {
            freePsysMem(PSYS_U32(psys, 8));
            PSYS_U32(psys, 8) = 0;
        }
        freePsysMem(psys);
    }
}

/* 0x800BBB64: the address of the link (the list head, or a system's +0x24) that holds `psys`; the last link when
 * the system is not in the list. */
gaddr mb_psys_800bbb64(gaddr psys, gaddr list)
{
    gaddr link = list + 4;
    if (GVAR(uint32_t, link) == 0) return link;
    for (;;) {
        gaddr cur = GVAR(uint32_t, link);
        if (cur == psys) return link;
        uint32_t nxt = GVAR(uint32_t, cur + 0x24);
        link = cur + 0x24;
        if (nxt == 0) return link;
    }
}

/* 0x800BBB90: pushes a system on the front of a list. */
void mb_psys_800bbb90(gaddr psys, gaddr list)
{
    GVAR(uint32_t, list) += 1;
    GVAR(uint32_t, psys + 0x24) = GVAR(uint32_t, list + 4);
    GVAR(uint32_t, list + 4) = psys;
}

/* 0x800BBBAC: unlinks a system from a list. */
void mb_psys_800bbbac(gaddr psys, gaddr list)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr link = mb_psys_800bbb64(psys, list);
    GVAR(uint32_t, list) -= 1;
    GVAR(uint32_t, link) = GVAR(uint32_t, psys + 0x24);
    GVAR(uint32_t, psys + 0x24) = 0;
}

/* 0x800BBBF4: a new system joins the live list. */
void mb_psys_800bbbf4(gaddr psys)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    mb_psys_800bbb90(psys, G_PSYS_LIST_LIVE);
    GVAR(uint16_t, psys + 0x2C) |= 0x4000;
}

/* 0x800BBC2C: a released system moves from the live list to the dying list. */
void mb_psys_800bbc2c(gaddr psys)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    mb_psys_800bbbac(psys, G_PSYS_LIST_LIVE);
    mb_psys_800bbb90(psys, G_PSYS_LIST_DYING);
    GVAR(uint16_t, psys + 0x2C) |= 0x8000;
}

/* 0x800BBC7C, 0x800BBC88, 0x800BBC98: three fragments (no caller) that set the "creation disabled" word. */
void mb_psys_800bbc7c(void) { GVAR(int32_t, G_PSYS_NO_CREATE) = 0; }
void mb_psys_800bbc88(void) { GVAR(int32_t, G_PSYS_NO_CREATE) = -1; }
void mb_psys_800bbc98(int32_t value) { GVAR(int32_t, G_PSYS_NO_CREATE) = value; }

/* 0x800BBCA4: a node's system starts to end (state 6, release) unless it is already at or past it. */
void mb_psys_800bbca4(gaddr node)
{
    gaddr psys = GVAR(uint32_t, node + 0x14);
    if (GVAR(uint8_t, psys + 0x37) < 6) GVAR(uint8_t, psys + 0x37) = 6;
}

/* 0x800BBCC4: the node's system is marked free (state 7) unless it is already at or past it. */
void MBNewPsys_helper_bcc4(gaddr node)
{
    gaddr psys = GVAR(uint32_t, node + 0x14);
    if (GVAR(uint8_t, psys + 0x37) < 7) GVAR(uint8_t, psys + 0x37) = 7;
}

/* 0x800BBCE4: a finished system is queued for destruction (state 8, done). */
void MBPsysFree(gaddr psys)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    mb_psys_800bbc2c(psys);
    GVAR(uint8_t, psys + 0x37) = 8;
}

/* 0x800BBD10: destroys every system in the dying list. */
void MBPsysFrameTick_helper_bd10(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr psys = GVAR(uint32_t, G_PSYS_LIST_DYING + 4);
    while (psys != 0) {
        gaddr nxt = GVAR(uint32_t, psys + 0x24);
        mb_psys_800bbaf8(psys);
        psys = nxt;
    }
    GVAR(uint32_t, G_PSYS_LIST_DYING + 4) = 0;
    GVAR(uint32_t, G_PSYS_LIST_DYING) = 0;
}

/* 0x800BBD68: walks a list to its end (a debugging check whose result is not used). */
void mb_psys_800bbd68(gaddr list)
{
    for (gaddr p = GVAR(uint32_t, list + 4); p != 0; p = GVAR(uint32_t, p + 0x24)) {
    }
}

/* 0x800BBD88: runs that walk over both lists ("REMOVE QUEUE LIST", "ACTIVE LIST"); no caller. */
void mb_psys_RemoveQueueList_bd88(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    mb_psys_800bbd68(G_PSYS_LIST_LIVE);
    mb_psys_800bbd68(G_PSYS_LIST_DYING);
}

/* 0x800BC044: clears the word at 0x80157ED0 (the original also holds a branch on a register it just cleared). */
void MBPsysFrameTick_helper_c044(void)
{
    GVAR(uint32_t, 0x80157ED0u) = 0;
}

/* 0x800BBEC0 MBPsysFrameTick: advances the particle clock from CP0 Count in 1/30 s units and runs the deferred work. */
void MBPsysFrameTick(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t count = gdl_call_i4(0x80010FBCu, 0, 0, 0, 0);
    int32_t rate = GVAR(int32_t, G_PSYS_CLOCK_RATE);
    int32_t unit = (rate >> 1) / 30; /* Count ticks per particle tick */
    uint32_t elapsed = (count - GVAR(uint32_t, G_PSYS_LAST_COUNT)) + (uint32_t)(unit >> 1);
    GVAR(uint32_t, G_PSYS_LAST_COUNT) = count;

    if ((uint32_t)(unit * 15) < elapsed) {
        /* a gap of more than half a second: one tick, and a catch-up period of 15 frames */
        GVAR(float, G_PSYS_TICK_FRAC) = 0.0f;
        GVAR(uint32_t, G_PSYS_TICK) += 1;
        if (GVAR(int32_t, G_PSYS_CATCHUP) < 0x10) GVAR(int32_t, G_PSYS_CATCHUP) = 0xF;
    } else if (GVAR(int32_t, G_PSYS_CATCHUP) == 0) {
        float t;
        if ((int32_t)elapsed < 0) t = (float)((double)(int32_t)elapsed + 4294967296.0);
        else t = (float)(double)(int32_t)elapsed;
        float ticks = t / (float)unit;
        int32_t whole = (int32_t)ticks;
        GVAR(uint32_t, G_PSYS_TICK) += (uint32_t)whole;
        GVAR(float, G_PSYS_TICK_FRAC) = ticks - (float)whole;
    } else {
        GVAR(float, G_PSYS_TICK_FRAC) = 0.0f;
        GVAR(uint32_t, G_PSYS_TICK) += 1;
        if (GVAR(int32_t, G_PSYS_CATCHUP) < 0x10) GVAR(int32_t, G_PSYS_CATCHUP) -= 1;
    }

    MBPsysFrameTick_helper_bd10();
    if (GVAR(uint32_t, 0x80157F30u) != 0) {
        MBPsysFrameTick_helper_e448(GVAR(uint32_t, 0x80157F30u));
        GVAR(uint32_t, 0x80157F30u) = 0;
    }
    if (GVAR(uint32_t, 0x80158AC8u) != 0) MBPsysFrameTick_helper_bdcc();
    if (GVAR(uint32_t, 0x80157ED0u) != 0) MBPsysFrameTick_helper_c044();
}
