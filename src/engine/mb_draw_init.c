/* MB renderer, mesh drawing: the particle-system list set-up that sits in this address range (called once from the
 * frame set-up) and two empty routines (the C clipper's hooks). */
#include "gdl_fp.h"
#include "mb_draw.h"
#include "os/gdl_os.h"

#define U32(a) GVAR(uint32_t, (a))

#define FN_PSYS_HEAP_INIT 0x800BB7B8u /* mb_psys: set up the particle heap (heap address, size) */
#define FN_PSYS_SUM_INIT 0x800BB6D8u  /* mb_psys: sum table */

/* 0x800BA1B0 and 0x800BA1B8: empty routines (the C clipper's two optional hooks); the first is called once. */
void MBMeshHookNop0(void) {}
void MBMeshHookNop1(void) {}

/* 0x800BB66C
 * Allocate the storage of a particle-system list record (capacity at +0x40, 0x3FF when zero): 12 bytes per entry
 * at +0x44 and one byte per entry, cleared, at +0x48. */
void MBPsysListAlloc(gaddr pool)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t n, a;

    if (U32(pool + 0x40) == 0)
        U32(pool + 0x40) = 0x3FF;
    n = U32(pool + 0x40);
    U32(pool + 0x44) = gdl_call_i4(FN_HEAP_ALLOC, n * 12, 0, 0, 0);
    a = gdl_call_i4(FN_HEAP_ALLOC, n, 0, 0, 0);
    U32(pool + 0x48) = a;
    OsMemset(GPTR(void, a), 0, (int32_t)n);
}

/* 0x800BB600
 * Clear the particle-system list records at 0x80157ED4 (and 0x8020C2EC), set up the particle heap at 0x80157EF8
 * (12000 bytes), allocate the list storage, and run the one-time checksum of the parameter blocks. */
void MBPsysInit(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    U32(G_PSYS_LISTS + 4) = 0;
    U32(G_PSYS_LISTS) = 0;
    U32(G_PSYS_LISTS + 0x0C) = 0;
    U32(G_PSYS_LISTS + 8) = 0;
    U32(G_PSYS_LISTS + 0x10) = 0;
    U32(G_PSYS_LISTS + 0x1C) = 0;
    U32(G_PSYS_LISTS + 0x20) = 0;
    U32(G_PSYS_LISTS + 0x14) = 0;
    U32(G_PSYS_LISTS + 0x18) = 0;
    U32(0x8020C2ECu) = 0;
    gdl_call_i4(FN_PSYS_HEAP_INIT, G_PSYS_LISTS + 0x24, 12000, 0, 0);
    MBPsysListAlloc(G_PSYS_LISTS);
    gdl_call_i4(FN_PSYS_SUM_INIT, 0, 0, 0, 0);
}
