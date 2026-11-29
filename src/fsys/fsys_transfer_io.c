#include "fsys/fsys.h"
#include "gdl_guest.h"

#define FSYS_TRANSFER_IO_FSYS_FILE 0x800EBAD4u
#define FSYS_TRANSFER_IO_QUEUE 0x800E9AECu
#define FSYS_TRANSFER_IO_PROCESS 0x800E7E14u

static uint32_t transfer_io_call4(gaddr fn, uint32_t a0, uint32_t a1,
                                  uint32_t a2, uint32_t a3)
{
    return gdl_call_i4(fn, a0, a1, a2, a3);
}

/* 0x800EEA5C: validate a file-entry key and initialize its d0 read IOQ.
 * The original checks a2 as signed 32-bit and ignores the high length word. */
uint32_t fsys_800eea5c(gaddr request, gaddr buffer, uint64_t length)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr file, volume, entry, ioq;
    uint32_t key, status = 0x405u;

    if (request == 0 || (int32_t)(uint32_t)length < 0)
        return 0x3001u;

    file = transfer_io_call4(FSYS_FN_FD2FILE, FSYS_W32(request + 0x0Cu), 0, 0, 0);
    volume = FSYS_W32(FSYS_W32(file + 0x18u) + 0x14u);
    key = FSYS_W32(file + 0x1Cu);
    if ((key & 0x00FFFFFFu) < FSYS_W32(volume + 0x390u)) {
        entry = transfer_io_call4(FSYS_TRANSFER_IO_FSYS_FILE, request, 0, 0, 0);
        if ((FSYS_U8(entry + 0x23u) & 1u) != 0 &&
            FSYS_U8(entry + 0x22u) == (uint8_t)(key >> 24)) {
            ioq = fsys_FsysFqioBatch_be88();
            if (ioq != 0) {
                FSYS_W32(ioq + 0xC8u) = volume;
                status = FSYS_W32(volume + 0xE0u);
                FSYS_W32(ioq + 0xC4u) = request;
                FSYS_W32(ioq + 0x90u) = buffer;
                FSYS_W32(ioq + 0xA0u) = buffer;
                FSYS_W32(ioq + 0x9Cu) = (uint32_t)length;
                FSYS_W32(ioq + 0xA4u) = (uint32_t)length;
                FSYS_W32(ioq + 0xBCu) = 0x800EE690u;
                FSYS_W32(ioq + 0xC0u) = file;
                FSYS_W32(ioq + 0x0Cu) = status;
                FSYS_W32(request + 0x54u) = ioq;
                FSYS_W32(request + 0x58u) = entry;
                return 0;
            }
            status = 0x407u;
        }
    }

    FSYS_W32(request + 0x14u) = status;
    return status;
}

/* 0x800EF0EC: account for a completed d0 write.  The partition continuation
 * re-enters the original write helper; the terminal path records the bytes,
 * file extent end and completion queue exactly as the callback does. */
void fsys_800ef0ec(gaddr request)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr device, file, directory;
    uint32_t bytes, status, total;

    status = FSYS_W32(request + 0x14u);
    if ((status & 0xFFu) != 0)
        FSYS_W32(request + 0xB8u) = status;

    device = FSYS_W32(request + 0xC4u);
    file = transfer_io_call4(FSYS_FN_FD2FILE, FSYS_W32(device + 0x0Cu), 0, 0, 0);
    directory = transfer_io_call4(FSYS_TRANSFER_IO_FSYS_FILE, device, 0, 0, 0);

    if ((FSYS_W32(file + 0x10u) & 4u) == 0 &&
        (FSYS_W32(file) & 0xC0000000u) == 0) {
        uint32_t index = FSYS_W32(request + 0xB4u) + 1u;
        gaddr next = directory + index * 8u + 8u;
        FSYS_W32(request + 0xB4u) = index;
        if ((int32_t)index < 3 &&
            ((FSYS_W32(next + 4u) >> 12) & 0xFFFu) != 0) {
            FSYS_W32(request + 0x80u) = next;
            FSYS_W32(request + 0x94u) = 0;
            FSYS_W32(request + 0x84u) = 0;
            FSYS_W32(request + 0x8Cu) = FSYS_W32(request + 0xA8u);
            FSYS_W32(request + 0x9Cu) = FSYS_W32(request + 0xA4u);
            FSYS_W32(request + 0x90u) = FSYS_W32(request + 0xA0u);
            fsys_800ec324(request);
            return;
        }
    }

    bytes = FSYS_W32(request + 0x94u);
    if (FSYS_W32(request + 0xA4u) < bytes)
        bytes = FSYS_W32(request + 0xA4u);
    FSYS_W32(device + 0x18u) = bytes;

    status = FSYS_W32(request + 0xB8u);
    if (status == 0)
        status = FSYS_W32(request + 0x14u);
    FSYS_W32(device + 0x14u) = status;

    total = FSYS_W32(request + 0xA8u) * 0x200u +
            FSYS_W32(request + 0xB0u) + bytes;
    if (FSYS_W32(directory + 4u) < total) {
        FSYS_W32(directory + 4u) = total;
        FSYS_W32(directory + 0x20u) = FSYS_W32(directory + 0x20u) | 0x04000000u;
    }
    FSYS_W32(file + 4u) = total >> 9;
    FSYS_W32(file + 8u) = total & 0x1FFu;
    FSYS_W32(file + 0x0Cu) = FSYS_W32(directory + 4u);

    (void)fsys_800ebf60(request);
    (void)transfer_io_call4(FSYS_TRANSFER_IO_QUEUE, file + 0x24u, request, 0, 0);
    (void)transfer_io_call4(FSYS_TRANSFER_IO_PROCESS, device, 0, 0, 0);
}
