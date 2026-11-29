/* Module "critter" (0x80092FA4 .. 0x8009C044), part 5: small accessors of the
 * critter types and records.  See critter.h. */
#include "gdl_fp.h"
#include "game/critter.h"
#include "game/anim.h"

#define U32(a) GVAR(uint32_t, a)

/* 0x80093348  Index of the node `name` (compared over `name_size` bytes) in
 * the animation set of type `type` (+0x114: definitions +0x0C, count
 * +0x10; AtreeFindNodeIdx), -1 without a set. */
int32_t CritterNodeIndex(gaddr type, gaddr name, int32_t name_size)
{
    gaddr set = U32(type + CTY_ANIM_SET);

    if (set == 0)
        return -1;
    return AtreeFindNodeIdx(U32(set + 0x0Cu), (int32_t)U32(set + 0x10u), name, name_size);
}

/* 0x8009337C  The node of animation part `i` of a record (array at +0x98,
 * 0xC4 bytes per part), or `dflt` for i < 0 or a part without a node. */
gaddr CritterPartNode(gaddr crit, int32_t i, gaddr dflt)
{
    gaddr n;

    if (i < 0)
        return dflt;
    n = U32(U32(crit + CRT_PART_NODES) + (uint32_t)i * 0xC4u);
    return n != 0 ? n : dflt;
}

/* 0x80093A1C  The loaded type record of critter type `type`, subtype
 * `subtype` (G_CRITTER_TYPES, 6 subtypes per type), 0 when not loaded. */
gaddr CritterTypeLookup(int32_t type, int32_t subtype)
{
    return U32(G_CRITTER_TYPES + (uint32_t)subtype * 4u + (uint32_t)type * 0x18u);
}

/* 0x80093D74  Empty (called by the level loader). */
void CritterNop(void)
{
}
