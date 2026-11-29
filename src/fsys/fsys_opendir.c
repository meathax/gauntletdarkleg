#include "fsys_opendir.h"
#include "fsys.h"
#include "fsys_bulk.h"
#include "fsys_bulk_path.h"
#include "fsys_dirbatch.h"
#include "gdl_guest.h"

/* 0x800EFE20  Allocate a directory block, resolve the requested path, and
 * publish the matching volume entry. */
uint32_t fsys_opendir(gaddr request, gaddr block_out, gaddr path)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x50u);
    gaddr state = frame + 0x10u;
    gaddr leaf_value = frame + 0x30u;
    gaddr volume = *GPTR(gaddr, *GPTR(gaddr, request + 0x28u) + 0x14u);
    uint32_t result;

    if (volume == 0 || *GPTR(uint32_t, volume + 0xE4u) != 0x900u)
        *GPTR(uint32_t, request + 0x14u) = 0x1C07u;

    gaddr block = (gaddr)fsys_FsysDirBatch_fd18();
    if (block == 0) {
        result = 0x408u;
        *GPTR(uint32_t, request + 0x14u) = result;
        goto done;
    }

    *GPTR(uint32_t, state) = volume;
    *GPTR(uint32_t, state + 4u) = 0;
    *GPTR(uint32_t, state + 8u) = path;
    uint32_t path_status = fsys_800ec698(state, leaf_value, 0);
    if ((path_status & 0xFFu) != 0) {
        fsys_800efdf0(block); /* Parse failure must return its allocated block. */
        *GPTR(uint32_t, request + 0x14u) = path_status;
        result = path_status;
        goto done;
    }

    uint32_t entry = fsys_800ebdb4(volume, *GPTR(uint32_t, leaf_value));
    *GPTR(uint32_t, block + 0x78u) = entry;
    if (entry != 0) {
        *GPTR(uint32_t, block + 0x70u) = volume;
        *GPTR(uint32_t, block_out) = block;
        *GPTR(uint32_t, request + 0x14u) = 0x500u;
        (void)gdl_call_i4(0x800E7E14u, request, 0, 0, 0);
        result = 0;
        goto done;
    }

    fsys_800efdf0(block); /* No matching volume entry; return the block. */
    result = 0x1807u;
    *GPTR(uint32_t, request + 0x14u) = result;

done:
    gdl_guest_frame_release();
    return result;
}
