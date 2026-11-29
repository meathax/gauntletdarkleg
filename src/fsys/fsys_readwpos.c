#include "fsys/fsys.h"
#include <stdint.h>

#define READWPOS_PREP       0x800EEA5Cu
#define READWPOS_GETIOQ     0x800E8288u
#define READWPOS_QUEUE      0x800E99DCu
#define READWPOS_FREE_FILE  0x800EBF60u
#define READWPOS_FREE_IOQ   0x800E83D0u
#define READWPOS_CB_ALIGN   0x800EE8B8u
#define READWPOS_CB_UNALIGN 0x800EEB88u

static uint64_t readwpos_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint32_t readwpos_sra9(uint32_t value)
{
    uint32_t shifted = value >> 9;
    return shifted | ((value & 0x80000000u) ? 0xFF800000u : 0u);
}

/* The bridged helpers can change all four volatile argument registers. */
static uint64_t readwpos_call4(gaddr target, uint64_t a[4])
{
    gdl_guest_regs r = {0};
    for (uint32_t i = 0; i < 4u; ++i) {
        r.a[i] = (uint32_t)a[i];
        r.a64[i] = a[i];
    }
    r.a64_mask = 15u;
    r.capture_a64 = 1u;
    gdl_guest_call(target, &r);
    for (uint32_t i = 0; i < 4u; ++i)
        a[i] = r.a64[i];
    return r.v0_64;
}

/* Test/runtime adapter: the raw prologue stores these entry words in its frame. */
uint64_t fsys_readwpos_with_entry_gpr(uint64_t entry_a0, uint64_t entry_a1,
                                      uint64_t entry_a2, uint64_t entry_a3,
                                      const uint64_t entry_gpr[32])
{
    gaddr frame = gdl_guest_frame(0x28u);
    if (entry_gpr != 0) {
        FSYS_W32(frame + 0x1Cu) = (uint32_t)entry_gpr[19];
        FSYS_W32(frame + 0x14u) = (uint32_t)entry_gpr[17];
        FSYS_W32(frame + 0x20u) = (uint32_t)entry_gpr[31];
        FSYS_W32(frame + 0x18u) = (uint32_t)entry_gpr[18];
        FSYS_W32(frame + 0x10u) = (uint32_t)entry_gpr[16];
    } else {
        FSYS_W32(frame + 0x1Cu) = 0;
        FSYS_W32(frame + 0x14u) = 0;
        FSYS_W32(frame + 0x20u) = 0;
        FSYS_W32(frame + 0x18u) = 0;
        FSYS_W32(frame + 0x10u) = 0;
    }

    /* EEEA4 calls the helper with a0, entry a2, entry a3, entry a3. */
    uint64_t a[4] = { entry_a0, entry_a2, entry_a3, entry_a3 };
    uint64_t status = readwpos_call4(READWPOS_PREP, a);
    if (status != 0) {
        gdl_guest_frame_release();
        return status;
    }

    gaddr request = (gaddr)entry_a0;
    gaddr record = FSYS_W32(request + 0x54u);
    gaddr state = FSYS_W32(record + 0xC0u);
    uint32_t offset = (uint32_t)entry_a1;
    uint32_t unaligned = offset & 0x1FFu;
    uint32_t rounded = offset + (((int64_t)entry_a1 < 0) ? 0x1FFu : 0u);
    uint32_t sector = readwpos_sra9(rounded);

    FSYS_W32(record + 0xACu) = unaligned;
    FSYS_W32(record + 0xB0u) = unaligned;
    FSYS_W32(record + 0x8Cu) = sector;
    FSYS_W32(record + 0xA8u) = sector;
    FSYS_W32(request + 0x60u) = offset;

    if (unaligned != 0u) {
        uint64_t ioq_r2 = readwpos_call4(READWPOS_GETIOQ, a);
        gaddr ioq = (gaddr)ioq_r2;
        if (ioq_r2 == 0) {
            a[0] = readwpos_sx32(record);
            (void)readwpos_call4(READWPOS_FREE_FILE, a);
            FSYS_W32(request + 0x14u) = 0x3005u;
            gdl_guest_frame_release();
            return 0x3005u;
        }

        FSYS_W32(ioq + 0x1Cu) = READWPOS_CB_UNALIGN;
        FSYS_W32(ioq + 0x20u) = request;
        FSYS_W32(ioq + 0x24u) = 0;
        FSYS_W32(ioq + 0x0Cu) = FSYS_W32(request + 0x0Cu);
        a[0] = readwpos_sx32(state + 0x24u);
        a[1] = readwpos_sx32(READWPOS_CB_UNALIGN);
        a[2] = ioq_r2;
        status = readwpos_call4(READWPOS_QUEUE, a);
        if (status != 0) {
            uint64_t saved_status = status;
            a[0] = readwpos_sx32(record);
            (void)readwpos_call4(READWPOS_FREE_FILE, a);
            a[0] = ioq_r2;
            (void)readwpos_call4(READWPOS_FREE_IOQ, a);
            FSYS_W32(request + 0x14u) = (uint32_t)saved_status;
            status = saved_status;
        }
    } else {
        a[0] = readwpos_sx32(state + 0x24u);
        a[1] = readwpos_sx32(READWPOS_CB_ALIGN);
        a[2] = entry_a0;
        status = readwpos_call4(READWPOS_QUEUE, a);
        if (status != 0) {
            uint64_t saved_status = status;
            a[0] = readwpos_sx32(record);
            (void)readwpos_call4(READWPOS_FREE_FILE, a);
            status = saved_status;
        }
    }

    gdl_guest_frame_release();
    return status;
}

uint64_t fsys_readwpos(uint64_t request, uint64_t offset,
                       uint64_t buffer, uint64_t length)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    (void)buffer;
    (void)length;
    return fsys_readwpos_with_entry_gpr(request, offset, buffer, length, 0);
}
