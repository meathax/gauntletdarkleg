/* Module "critter" (0x80092FA4 .. 0x8009C044), part 10: pieces of the
 * critter loading chain (the critter animation stream of the boss levels,
 * LoadGauntWorld_helper_3bf4 0x80093BF4).  See critter.h. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "os/gdl_os.h"

#define U32(a) GVAR(uint32_t, a)

/* 0x80093BCC (unanalysed code, no Ghidra function)  Stream callback that
 * LoadGauntWorld_helper_3bf4 hands to FileStreamStart: unless the stream
 * record's state (+0x14) is 2, the destination pointer (+0x08) advances by
 * the chunk size (+0x0C). */
void CritterStreamAdvance(gaddr stream)
{
    if (U32(stream + 0x14u) == 2u)
        return;
    U32(stream + 0x08u) = U32(stream + 0x08u) + U32(stream + 0x0Cu);
}

/* 0x80093D7C (unanalysed code, no Ghidra function, no reference)  An empty
 * routine after CritterNop 0x80093D74. */
void CritterNop2(void)
{
}

#define G_CRITTER_FILE 0x8021D158u /* gaddr [C] the loaded critter file (0: none) */
#define G_CRT_HEADER   0x802374C0u /* critter header parsed from it */
#define G_CRT_CLEAR_AD0 0x80237AD0u /* 0x4C bytes cleared at game start [I] */
#define FN_FILE_LOAD_CRT 0x800C5228u /* gaddr FileLoad(dir, name) (shared model in the harness) */
#define FN_CRITTER_HEADER_PARSE 0x80092FA4u /* CritterHeaderParse(header, file): still original code */
#define FN_CRITTER_80093A44 0x80093A44u /* critter_80093a44(a, b): still original code */

/* 0x80093D08  Load the critter file once (FileLoad with whatever the
 * argument registers hold: the callers pass the directory and name) and
 * parse its header into G_CRT_HEADER. */
void CritterFileLoad(uint32_t dir, uint32_t name)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (U32(G_CRITTER_FILE) == 0) {
        uint32_t f = gdl_call_i4(FN_FILE_LOAD_CRT, dir, name, 0, 0);

        U32(G_CRITTER_FILE) = f;
        gdl_call_i4(FN_CRITTER_HEADER_PARSE, G_CRT_HEADER, f, 0, 0);
    }
}

/* 0x80093D4C (no caller)  Load the critter file and run critter_80093a44(0, 1). */
void CritterFileLoadAndInit(uint32_t dir, uint32_t name)
{
    CritterFileLoad(dir, name);
    gdl_call_i4(FN_CRITTER_80093A44, 0, 1, 0, 0);
}

/* 0x8009BF60  Clear the 0x4C bytes at G_CRT_CLEAR_AD0 (game start). */
void CritterClearAd0(void)
{
    OsMemset(GPTR(void, G_CRT_CLEAR_AD0), 0, 0x4C);
}

#define G_CRT_ANIM_INSTS    0x80237460u /* animation instances, 0x54 bytes each (+0x48: 0 = free) [C] */
#define G_CRT_ANIM_INST_ON  0x8021D12Cu /* int32 [C] anim instances in use (high-water mark) */
#define STR_TOO_MANY_INSTS  0x80132CBCu /* "Too many Critter Insts: %d" */
#define STR_TOO_MANY_ANIMS  0x80132C20u /* "Too many Critter Anim Insts: %d" */

/* 0x80094E74  A free critter record (type 0) among the first
 * G_CRITTERS_ON, or the next one; at most 4 records ("Too many Critter
 * Insts" and 0 beyond).  Taking the next record raises G_CRITTERS_ON. */
gaddr CritterInstAlloc(void)
{
    int32_t i = 0;

    while (i < GVAR(int32_t, G_CRITTERS_ON) && U32(G_CRITTERS + (uint32_t)i * CRITTER_SIZE) != 0)
        i++;
    if (!(i < 4)) {
        gdl_call_i4(FN_DEBUG_PRINTF_CRT, STR_TOO_MANY_INSTS, (uint32_t)i, 0, 0);
        return 0;
    }
    if (i == GVAR(int32_t, G_CRITTERS_ON))
        GVAR(int32_t, G_CRITTERS_ON) = i + 1;
    return G_CRITTERS + (uint32_t)i * CRITTER_SIZE;
}

/* 0x80093D84  An animation instance (0x54 bytes, free while +0x48 is 0):
 * only the first one can be had (a used first instance fails with "Too
 * many Critter Anim Insts" and 0, as in the original); taking it when none
 * is counted raises G_CRT_ANIM_INST_ON. */
gaddr CritterAnimInstAlloc(void)
{
    int32_t i = 0;

    while (i < GVAR(int32_t, G_CRT_ANIM_INST_ON) && U32(G_CRT_ANIM_INSTS + (uint32_t)i * 0x54u + 0x48u) != 0)
        i++;
    if (i > 0) {
        gdl_call_i4(FN_DEBUG_PRINTF_CRT, STR_TOO_MANY_ANIMS, (uint32_t)i, 0, 0);
        return 0;
    }
    if (i == GVAR(int32_t, G_CRT_ANIM_INST_ON))
        GVAR(int32_t, G_CRT_ANIM_INST_ON) = i + 1;
    return G_CRT_ANIM_INSTS + (uint32_t)i * 0x54u;
}
