#include "fsys_ioctl.h"
#include "fsys.h"

static uint32_t ioctl_read32(gaddr address)
{
    return *GPTR(uint32_t, address);
}

static uint16_t ioctl_read16(gaddr address)
{
    return *GPTR(uint16_t, address);
}

static void ioctl_write32(gaddr address, uint32_t value)
{
    *GPTR(uint32_t, address) = value;
}

/* 0x800EF618 d0ioctl: expose the file device's geometry, extent table, and
 * asynchronous dump request.  The queue helper has the verified QIO v0
 * status contract; promoting its signed 32-bit result preserves the guest's
 * status test and the low word stored in the request. */
uint32_t fsys_ioctl(gaddr request, uint32_t command, gaddr output)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t file, volume;
    int64_t status;

    if (request == 0) return 0x3001u;

    file = (uint32_t)gdl_call_i4(FSYS_FN_FD2FILE,
                                 (int32_t)ioctl_read32(request + 0x0Cu),
                                 0, 0, 0);
    volume = ioctl_read32(ioctl_read32(file + 0x18u) + 0x14u);

    switch (command) {
    case 0x101u:
        if (output != 0) {
            uint32_t cached_file_index = ioctl_read32(file + 0x1Cu);
            uint32_t record = fsys_FsysTwistedFh_bad4(request);
            uint32_t count = 0;
            uint32_t offset = 12u;
            uint32_t file_word8;

            ioctl_write32(output, 0xF3u);
            ioctl_write32(output + 0x10u, 0);
            ioctl_write32(output + 0x0Cu, 0);
            ioctl_write32(output + 0x14u, ioctl_read32(file + 0x0Cu));
            ioctl_write32(output + 0x24u,
                          (uint32_t)ioctl_read16(record + 0x20u) << 9);
            ioctl_write32(output + 0x18u, ioctl_read32(file + 0x0Cu));
            ioctl_write32(output + 0x1Cu, ioctl_read32(file + 4u));
            file_word8 = ioctl_read32(file + 8u);
            ioctl_write32(output + 0x2Cu, cached_file_index);
            ioctl_write32(output + 0x20u, file_word8);

            for (unsigned n = 0; n < 3u; ++n, offset += 8u) {
                if (((ioctl_read32(record + offset) >> 12) & 0xFFFu) != 0)
                    ++count;
            }
            ioctl_write32(output + 0x28u, count);
            ioctl_write32(output + 0x30u, ioctl_read32(record) != 0);
            ioctl_write32(request + 0x14u, 0x500u);
            (void)gdl_call_i4(FSYS_FN_COMPLETE, (int32_t)request, 0, 0, 0);
            return 0;
        }
        status = 0x3001;
        break;

    case 0x102u:
        status = output != 0 ? 0x404 : 0x3001;
        break;

    case 0x103u: {
        uint32_t extent = ioctl_read32(volume + 0x37Cu) +
                          (ioctl_read32(file + 0x1Cu) & 0xFFFFFFu) * 12u;
        for (unsigned n = 0; n < 3u; ++n)
            ioctl_write32(output + n * 4u, ioctl_read32(extent + n * 4u));
        ioctl_write32(request + 0x18u, 0xCu);
        ioctl_write32(request + 0x14u, 0x500u);
        (void)gdl_call_i4(FSYS_FN_COMPLETE, (int32_t)request, 0, 0, 0);
        return 0;
    }

    case 0x104u:
        status = 0x3001;
        if (output == 0 || ioctl_read32(output + 0x10u) == 0) break;
        if ((int32_t)ioctl_read32(output) >= 3) break;

        ioctl_write32(request + 0x60u, command);
        ioctl_write32(request + 0x54u, output);
        status = (int64_t)gdl_call_i4(0x800E99DCu,
                                      (int32_t)(volume + 0xD4u),
                                      (int32_t)0x800EF4DCu,
                                      (int32_t)request, 0);
        if (status == 0) return 0;
        break;

    case 0x105u:
    case 0x106u:
    case 0x107u:
    case 0x108u:
        status = 0x40A;
        break;

    default:
        status = 0x40B;
        break;
    }

    ioctl_write32(request + 0x14u, (uint32_t)(int32_t)status);
    return (uint32_t)(int32_t)status;
}

/* 0x800EF4DC: complete an asynchronous directory extent query. */
void fsys_800ef4dc(gaddr request)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr file = gdl_call_i4(FSYS_FN_FD2FILE,
                             FSYS_W32(request + 0x0Cu), 0, 0, 0);
    gaddr volume = FSYS_W32(FSYS_W32(file + 0x18u) + 0x14u);
    uint32_t status = 0x3012u;

    if ((FSYS_W32(file + 0x10u) & 5u) == 0u) {
        gaddr output = FSYS_W32(request + 0x54u);
        uint32_t requested = FSYS_W32(output + 4u);
        FSYS_W32(output + 0x0Cu) = 0u;
        FSYS_W32(output + 8u) = 0u;

        gaddr directory = gdl_call_i4(0x800EBAD4u, request, 0, 0, 0);
        status = 0x500u;
        if (FSYS_W32(request + 0x60u) == 0x104u) {
            uint32_t index = FSYS_W32(output);
            gaddr entry = directory + index * 8u + 8u;
            uint32_t remaining = requested;
            uint32_t available =
                (FSYS_W32(directory + index * 8u + 0x0Cu) >> 12) & 0xFFFu;
            FSYS_W32(output + 0x0Cu) = available;

            if (entry != 0u && (int32_t)requested > 0 && available != 0u) {
                uint32_t entry_available =
                    (FSYS_W32(entry + 4u) >> 12) & 0xFFFu;
                if (entry_available != 0u && FSYS_W32(entry) != 0u) {
                    uint32_t copy_count = requested;
                    if ((int32_t)entry_available < (int32_t)requested)
                        copy_count = entry_available;
                    (void)gdl_call_i4(0x800CD7F4u,
                                      FSYS_W32(output + 0x10u),
                                      FSYS_W32(entry), copy_count << 3, 0);
                    remaining -= copy_count;
                }
            }

            uint32_t copied = requested - remaining;
            FSYS_W32(output + 8u) = copied;
            FSYS_W32(request + 0x18u) = copied * 8u;
        }
    }

    FSYS_W32(request + 0x14u) = status;
    (void)gdl_call_i4(0x800E9AECu, volume + 0xD4u, request, 0, 0);
    (void)gdl_call_i4(FSYS_FN_COMPLETE, request, 0, 0, 0);
}
