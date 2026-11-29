/* Resource directory: a table of (key, data pointer, value) entries at the
 * head of a loaded resource block.  (Linked at the start of the math module,
 * 0x800C5EB0 .. 0x800C6184.)
 *
 * The code was compiled without optimisation: every access goes through
 * memory, so the statements below keep one load or store each, in the
 * original order.  That order matters when the handle lies inside the block
 * it is bound to. */
#include "gdl_math.h"

/* 0x800C5EB0  Bind a handle to a resource block and, the first time the
 * block is seen, turn its file offsets into addresses: the entry-table
 * offset in the header and the data offset of every entry get the block
 * address added.  A header whose first word already has bit 31 set (an
 * address) is left alone. */
void ResDirBind(gaddr handle, gaddr block)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    ResDir *dir;
    int32_t i;

    if (handle == 0)
        return;
    dir = GPTR(ResDir, handle);
    dir->block = block;
    dir->entries = GPTR(ResDirHeader, dir->block)->entries;
    dir->count = GPTR(ResDirHeader, dir->block)->count;
    if (GPTR(ResDirHeader, dir->block)->entries & 0x80000000u)
        return;
    dir->entries = dir->entries + block;
    GPTR(ResDirHeader, dir->block)->entries = dir->entries;
    for (i = 0; i < dir->count; i++) {
        ResDirEntry *e = GPTR(ResDirEntry, dir->entries + (uint32_t)i * 12u);
        e->data = e->data + block;
    }
}

/* 0x800C5FF0  Address of the entry with the given key, or 0. */
gaddr ResDirFind(gaddr handle, uint32_t key)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    ResDir *dir;
    int32_t i;

    if (handle == 0)
        return 0;
    dir = GPTR(ResDir, handle);
    for (i = 0; i < dir->count; i++) {
        if (GPTR(ResDirEntry, dir->entries + (uint32_t)i * 12u)->key == key)
            return dir->entries + (uint32_t)i * 12u;
    }
    return 0;
}

/* 0x800C60D0  Data address of the entry with the given key (0 when there
 * is none); its value word is stored through value_out when that is not
 * null. */
gaddr ResDirGet(gaddr handle, uint32_t key, gaddr value_out)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr entry = 0;

    if (handle != 0)
        entry = ResDirFind(handle, key);
    if (entry == 0) {
        if (value_out != 0)
            GVAR(uint32_t, value_out) = 0;
        return 0;
    }
    if (value_out != 0)
        GVAR(uint32_t, value_out) = GPTR(ResDirEntry, entry)->value;
    return GPTR(ResDirEntry, entry)->data;
}
