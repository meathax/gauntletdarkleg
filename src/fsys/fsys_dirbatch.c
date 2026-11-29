#include "fsys_dirbatch.h"
#include "qio.h"
#include "gdl_guest.h"

#define FSYS_DIRBATCH_FREE 0x80214508u
#define FSYS_DIRBATCH_COUNT 0x8021450Cu
#define FSYS_DIRBATCH_ALLOCS 0x80214510u
#define FSYS_DIR_BATCH_FIRST 0x8014D128u
#define FSYS_DIR_BATCH_NEXT 0x8014D138u
#define FSYS_DIR_BATCH_SIZE 0x88
#define FSYS_DIRBATCH_DEFAULT_COUNT 0x20

static int32_t fsys_dirbatch_option(uint32_t key)
{
    return (int32_t)gdl_call_i4(0x800CA394u, key, 0, 0, 0);
}

/* 0x800EFD18 Allocate a directory request block from the FSYS directory-batch pool. */
uint64_t fsys_FsysDirBatch_fd18(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t count;

    if (GVAR(uint32_t, FSYS_DIRBATCH_FREE) == 0) {
        count = GVAR(int32_t, FSYS_DIRBATCH_COUNT);
        if (count == 0) {
            int32_t record = fsys_dirbatch_option(FSYS_DIR_BATCH_FIRST);
            if (record == 0) {
                count = FSYS_DIRBATCH_DEFAULT_COUNT;
            } else {
                count = GVAR(int32_t, (gaddr)record + 4u);
                if (count == 0)
                    count = FSYS_DIRBATCH_DEFAULT_COUNT;
            }
            GVAR(int32_t, FSYS_DIRBATCH_COUNT) = count;
        } else {
            int32_t record = fsys_dirbatch_option(FSYS_DIR_BATCH_NEXT);
            if (record == 0 || GVAR(int32_t, (gaddr)record + 4u) == 0)
                GVAR(int32_t, FSYS_DIRBATCH_COUNT) = -1;
        }
        if (GVAR(int32_t, FSYS_DIRBATCH_COUNT) < 1)
            return 0;
    }

    GVAR(uint32_t, FSYS_DIRBATCH_ALLOCS) += 1u;
    count = GVAR(int32_t, FSYS_DIRBATCH_COUNT);
    if (count < 0)
        count = 0;
    gaddr block = qio_800e8180(FSYS_DIRBATCH_FREE, FSYS_DIR_BATCH_SIZE, count);
    return (uint64_t)(int64_t)(int32_t)block;
}



