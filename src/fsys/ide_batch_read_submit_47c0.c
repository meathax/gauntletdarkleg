#include "fsys/ide.h"
#include "fsys/qio_sx.h"
#include "fsys/qio.h"

/* 0x800F47C0 builds the read batch, submits its QIO AST, and frees a rejected batch. */
uint64_t ide_800f47c0(uint64_t request64, uint64_t arg1,
                      uint64_t arg2, uint64_t arg3)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    qio_sx_saves(0x001F0000u);
    (void)gdl_guest_frame(0x28u);
    gaddr request = (gaddr)request64;
    gaddr batch = ide_800f4588(request);
    uint64_t result;

    if (batch == 0u || GVAR(uint32_t, request + 0x14u) != 0u) {
        uint32_t status = GVAR(uint32_t, request + 0x14u);
        result = (uint64_t)(int64_t)(int32_t)status;
    } else {
        /* The raw code loads the QIO pointer before these aliasable stores. */
        gaddr qio = GVAR(gaddr, batch + 0x08u);
        GVAR(uint32_t, batch + 0x18u) = (uint32_t)arg3;
        GVAR(uint32_t, batch + 0x1Cu) = (uint32_t)arg3;
        GVAR(uint32_t, batch + 0x0Cu) = (uint32_t)arg2;
        GVAR(uint32_t, batch + 0x24u) = (uint32_t)arg1;

        result = qio_800e99dc(qio + 0x24u, 0x800F4654u, request);
        if (result != 0u) {
            GVAR(uint32_t, request + 0x2Cu) = 0u;
            GVAR(uint32_t, request + 0x14u) = (uint32_t)result;
            (void)ide_800f2b78(batch);
        }
    }

    gdl_guest_frame_release();
    return result;
}
