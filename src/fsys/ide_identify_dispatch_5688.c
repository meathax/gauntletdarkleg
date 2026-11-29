/* 0x800F5688: register the IDE QIO device, then finalize a cached drive or identify it. */
#include "gdl_guest.h"
#include "fsys/qio_sx.h"
#include "fsys/ide.h"
#include "fsys/qio.h"

#include <stdint.h>

#define IDE_IDENTIFY_QIO_DEVICE UINT32_C(0x8014F25C)
#define IDE_DRIVE_TABLE         UINT32_C(0x80214538)
#define IDE_QIO_STATUS          UINT32_C(0x802145C4)

static uint64_t ide_800f5688_paths(void)
{
    (void)gdl_guest_frame(0x20u);
    int32_t register_status = (int32_t)qio_800e80a0(IDE_IDENTIFY_QIO_DEVICE);
    uint64_t result = 0u;

    if (register_status < 0) {
        gaddr drive = IDE_DRIVE_TABLE;
        uint32_t drive_index = 0u;

        do {
            if (GVAR(uint32_t, drive + 0x8Cu) == 0u)
                (void)ide_800f5458(drive_index, drive);

            drive_index = (uint32_t)((int32_t)drive_index + 1);
            drive += 0xCCu;
        } while ((int32_t)drive_index <= 0);
    } else {
        uint64_t identify_result = ide_800f570c();
        if (identify_result != 0u)
            result = identify_result;
        else
            result = (uint64_t)(int64_t)GVAR(int32_t, IDE_QIO_STATUS);
    }

    gdl_guest_frame_release();
    return result;
}

/* 0x800F5688: the path taken decides which s-registers come back as words (qio_sx.h). */
uint64_t ide_800f5688(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint64_t result = ide_800f5688_paths();
    qio_sx_end(sx_outer, 0x00030000u);
    return result;
}
