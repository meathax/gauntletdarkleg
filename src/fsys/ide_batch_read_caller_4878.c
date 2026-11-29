#include "fsys/ide.h"
#include "fsys/qio_sx.h"
#include "fsys/qio.h"

#define IDE_4878_QIO_COMPLETE 0x800E7E14u

static uint64_t ide_4878_call_v0_64(gaddr function, uint64_t a0, uint64_t a1,
                                    uint64_t a2, uint64_t a3)
{
    gdl_guest_regs regs = { 0 };
    regs.a[0] = (uint32_t)a0;
    regs.a[1] = (uint32_t)a1;
    regs.a[2] = (uint32_t)a2;
    regs.a[3] = (uint32_t)a3;
    regs.a64[0] = a0;
    regs.a64[1] = a1;
    regs.a64[2] = a2;
    regs.a64[3] = a3;
    regs.a64_mask = 0x0Fu;
    qio_guest_call(function, &regs);
    return regs.v0_64;
}

/* 0x800F4878 handles locally completed IDE reads and submits live ranges. */
static uint64_t ide_800f4878_paths(gaddr request)
{
    (void)gdl_guest_frame(0x20u);
    gaddr batch = GVAR(gaddr, request + 0x2Cu);
    gaddr qio = GVAR(gaddr, batch + 0x08u);
    uint32_t qio_status = GVAR(uint32_t, qio + 0x08u);

    if (qio_status != 0u) {
        GVAR(uint32_t, request + 0x14u) = 0x3412u;
    } else {
        uint32_t start = GVAR(uint32_t, qio + 0x04u);
        uint32_t end = GVAR(uint32_t, qio + 0x0Cu);
        uint32_t bytes = GVAR(uint32_t, batch + 0x1Cu);
        uint64_t start_word = (uint64_t)(int64_t)(int32_t)start;
        uint64_t end_word = (uint64_t)(int64_t)(int32_t)end;

        if (!(start_word < end_word)) {
            GVAR(uint32_t, qio + 0x04u) = end;
            GVAR(uint32_t, request + 0x14u) = 0x300Cu;
        } else if (bytes == 0u) {
            GVAR(uint32_t, request + 0x14u) = 0x3500u;
        }
    }

    if (GVAR(uint32_t, request + 0x14u) != 0u) {
        GVAR(uint32_t, request + 0x18u) = 0u;
        /* The raw JAL delay slot clears this link before batch free runs. */
        GVAR(uint32_t, request + 0x2Cu) = 0u;
        (void)ide_800f2b78(batch);
        (void)qio_800e9aec(qio + 0x24u, request);
        uint64_t result = ide_4878_call_v0_64(
            IDE_4878_QIO_COMPLETE,
            (uint64_t)(int64_t)(int32_t)request, 0u, 0u, 0u);
        gdl_guest_frame_release();
        return result;
    }

    uint32_t bytes = GVAR(uint32_t, batch + 0x1Cu);
    uint32_t rounded = bytes + 0x1FFu;
    if ((int32_t)rounded < 0)
        rounded = bytes + 0x3FEu;
    int32_t sectors = (int32_t)rounded >> 9;
    uint32_t start = GVAR(uint32_t, qio + 0x04u);
    uint32_t end = GVAR(uint32_t, qio + 0x0Cu);
    uint32_t sum = start + (uint32_t)sectors;
    uint64_t end_word = (uint64_t)(int64_t)(int32_t)end;
    uint64_t sum_word = (uint64_t)(int64_t)(int32_t)sum;

    if (end_word < sum_word) {
        uint32_t clamped_sectors = end - start;
        bytes = clamped_sectors << 9;
    }

    GVAR(uint32_t, batch + 0x1Cu) = bytes;
    GVAR(uint32_t, batch + 0x24u) = start;
    uint64_t result = ide_800f4654(request,
        (uint64_t)(int64_t)(int32_t)start,
        (uint64_t)(int64_t)(int32_t)batch);
    gdl_guest_frame_release();
    return result;
}

/* 0x800F4878: the path taken decides which s-registers come back as words (qio_sx.h). */
uint64_t ide_800f4878(gaddr request)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const uint32_t sx_outer = qio_sx_begin();
    const uint64_t result = ide_800f4878_paths(request);
    qio_sx_end(sx_outer, 0x00030000u);
    return result;
}