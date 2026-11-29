#include "fsys/fsys.h"
#include "fsys/fsys_bulk.h"
#include "fsys/ide.h"
#include <string.h>

#define FSYS_MOUNT_LOCK       0x800DAA20u
#define FSYS_MOUNT_POLL       0x800DD9B4u
#define FSYS_MOUNT_RESOLVE    0x800E86B4u
#define FSYS_MOUNT_GETIOQ     0x800E8288u
#define FSYS_MOUNT_FREEIOQ    0x800E83D0u
#define FSYS_MOUNT_OPEN       0x800E8C78u
#define FSYS_MOUNT_FSTAT      0x800E8798u
#define FSYS_MOUNT_TIMER      0x800C918Cu
#define FSYS_MOUNT_PROGRESS   0x800EE004u
#define FSYS_MOUNT_ED610      0x800ED610u
#define FSYS_MOUNT_FLAGS      0x80158E40u

static uint32_t mount_call1(gaddr function, uint32_t a0)
{
    return gdl_call_i4(function, a0, 0, 0, 0);
}

static uint32_t mount_call2(gaddr function, uint32_t a0, uint32_t a1)
{
    return gdl_call_i4(function, a0, a1, 0, 0);
}

static uint32_t mount_call3(gaddr function, uint32_t a0, uint32_t a1,
                            uint32_t a2)
{
    return gdl_call_i4(function, a0, a1, a2, 0);
}

static uint64_t mount_call64(gaddr function)
{
    gdl_guest_regs regs = {0};
    gdl_guest_call(function, &regs);
    return regs.v0_64;
}

static uint32_t mount_div3_signed_roundtrip(uint32_t value)
{
    int32_t signed_value;
    memcpy(&signed_value, &value, sizeof(signed_value));
    return (uint32_t)(signed_value / 3) * 3u;
}

static void mount_complete(uint32_t status, gaddr ioq)
{
    /* 0x800EDF90 reserves a 0x20-byte MIPS frame before its helper calls. */
    gdl_guest_frame(0x20u);
    fsys_800edf90(status, ioq);
    gdl_guest_frame_release();
}

/* 0x800EE224, full raw extent [0x800EE224,0x800EE41C).
 * Its fifth O32 argument is the timeout at caller-sp+0x10. */
uint32_t fsys_800ee224(gaddr request, gaddr open_path, gaddr device_path,
                       gaddr buffer, uint32_t timeout)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t result = 0x3001u;
    gaddr device, volume, ioq;

    gdl_guest_frame(0x28u);
    if (request == 0u)
        goto done;
    if (open_path == 0u || device_path == 0u || buffer == 0u || timeout < 0x3Cu) {
        FSYS_W32(request + 0x14u) = 0x3001u;
        goto done;
    }

    if ((int64_t)mount_call64(FSYS_MOUNT_LOCK) < 0)
        (void)ide_800f5688();
    while ((GVAR(uint32_t, FSYS_MOUNT_FLAGS) & 4u) != 0u)
        (void)mount_call1(FSYS_MOUNT_POLL, 0u);

    device = mount_call1(FSYS_MOUNT_RESOLVE, device_path);
    if (device == 0u) {
        result = 0x811u;
        FSYS_W32(request + 0x14u) = result;
        goto done;
    }
    volume = FSYS_W32(device + 0x14u);
    if (volume == 0u) {
        result = 0x801u;
        FSYS_W32(request + 0x14u) = result;
        goto done;
    }
    if (FSYS_W32(volume + 0xE8u) != 0u) {
        result = 0x80Cu;
        FSYS_W32(request + 0x14u) = result;
        goto done;
    }

    result = FSYS_W32(volume + 0xE4u);
    if (result == 0x900u) {
        result = 0x810u;
        FSYS_W32(request + 0x14u) = result;
        goto done;
    }
    if ((result & 0xFFu) != 0u) {
        FSYS_W32(request + 0x14u) = result;
        goto done;
    }

    ioq = mount_call1(FSYS_MOUNT_GETIOQ, 0u);
    if (ioq == 0u) {
        result = 0x3005u;
        FSYS_W32(request + 0x14u) = result;
        goto done;
    }

    FSYS_W32(volume + 0x35Cu) = (volume + 0x15Bu) & 0xFFFFFFE0u;
    FSYS_W32(ioq + 0x28u) = buffer;
    FSYS_W32(request + 0x2Cu) = volume;
    FSYS_W32(ioq + 0x1Cu) = 0x800EE090u;
    FSYS_W32(ioq + 0x20u) = request;
    FSYS_W32(ioq + 0x24u) = 0u;
    result = mount_call3(FSYS_MOUNT_OPEN, ioq, open_path, 2u);
    while ((GVAR(uint32_t, FSYS_MOUNT_FLAGS) & 8u) != 0u)
        (void)mount_call1(FSYS_MOUNT_POLL, 0u);
    if (result != 0u) {
        FSYS_W32(request + 0x14u) = result;
        (void)mount_call1(FSYS_MOUNT_FREEIOQ, ioq);
    }

done:
    gdl_guest_frame_release();
    return result;
}

/* 0x800EE090, full raw extent [0x800EE090,0x800EE224). This consumes one
 * QIO AST result and either leaves the operation pending or enters the next
 * FSYS state. It never supplies disk data or marks the IOQ successful. */
void fsys_800ee090(gaddr ioq)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t initial_status, status, state;
    gaddr request, file, stat_buffer;

    gdl_guest_frame(0x20u);
    initial_status = FSYS_W32(ioq + 0x14u);
    request = FSYS_W32(ioq + 0x20u);
    file = FSYS_W32(request + 0x2Cu);
    FSYS_W32(ioq + 0x14u) = 0u;

    if ((initial_status & 0xFFu) != 0u) {
        mount_complete(initial_status, ioq);
        goto done;
    }

    state = FSYS_W32(ioq + 0x24u);
    switch (state) {
    case 0u:
        FSYS_W32(file + 0xE0u) = FSYS_W32(ioq + 0x0Cu);
        if (FSYS_W32(file + 0xF0u) != 0u || FSYS_W32(file + 0xF4u) != 0u) {
            uint32_t end = FSYS_W32(file + 0xF4u);
            uint32_t start = FSYS_W32(file + 0xF0u);
            FSYS_W32(file + 0xF8u) = mount_div3_signed_roundtrip(end - start);
            FSYS_W32(ioq + 0x24u) = 4u;
            goto progress_state4;
        }
        /* Case 0 falls through to the case-1 fstat path. */
        /* fall through */
    case 1u:
        FSYS_W32(ioq + 0x24u) = 3u;
        status = mount_call2(FSYS_MOUNT_FSTAT, ioq,
                             FSYS_W32(ioq + 0x28u));
        if (status == 0u)
            goto done;
        mount_complete(status, ioq);
        goto done;
    case 3u:
        stat_buffer = FSYS_W32(ioq + 0x28u);
        FSYS_W32(file + 0xF8u) = (FSYS_W32(stat_buffer + 0x10u) / 3u) * 3u;
        /* fall through */
    case 4u:
progress_state4: {
        uint32_t bytes;
        FSYS_W32(ioq + 0x24u) = 5u;
        FSYS_W32(file + 0xC4u) = ioq;
        FSYS_W32(file + 0x0Cu) = FSYS_W32(ioq + 0x0Cu);
        FSYS_W32(ioq + 0x48u) = FSYS_MOUNT_PROGRESS;
        FSYS_W32(ioq + 0x4Cu) = ioq;
        FSYS_W32(ioq + 0x50u) = 5000u;
        (void)mount_call1(FSYS_MOUNT_TIMER, ioq + 0x40u);

        bytes = FSYS_W32(file + 0xF8u);
        FSYS_W32(file + 0xFCu) = bytes > 0x7D000u
                                      ? 0x7D000u
                                      : (bytes & 0xFFFFFF00u);
        (void)mount_call1(FSYS_MOUNT_ED610, file);
        goto done;
    }
    case 5u:
        status = initial_status;
        break;
    default:
        status = 0x3002u;
        break;
    }

    mount_complete(status, ioq);
done:
    gdl_guest_frame_release();
}
