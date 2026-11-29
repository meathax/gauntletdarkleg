#include "fsys.h"

#define FSYS_REUSE_CALLOC 0x80117C38u

static uint32_t reuse_calloc(uint32_t heap, uint32_t count, uint32_t size)
{
    return gdl_call_i4(FSYS_REUSE_CALLOC, heap, count, size, 0);
}

static int32_t reuse_volume_index(gaddr volume)
{
    uint32_t product = (volume - 0x80213A00u) * 0x61F2A4BBu;
    return (int32_t)product >> 3;
}

/* 0x800ED36C Reuse an active FSYS file header or append a new name node. */
uint32_t fsys_reuse(gaddr volume, uint32_t key, gaddr output, gaddr header)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    uint32_t magic = FSYS_W32(header);
    uint32_t allocation, result;
    int32_t volume_index;

    if (magic != 0xC0EDBABEu && (key & 0x00FFFFFFu) != 0u &&
        magic != 0xF00DFACEu)
        return 0x1C02u;

    if ((FSYS_U8(output + 0x23u) & 1u) != 0u)
        (void)gdl_call_i4(FSYS_FN_FATAL, 0x8014D09Cu, 0, 0, 0);

    /* Preserve the target's halfword clear and subsequent input/output order. */
    *GPTR(uint16_t, output + 0x20u) = 0;
    FSYS_W32(output + 4u) = FSYS_W32(header + 4u);
    FSYS_U8(output + 0x22u) = FSYS_U8(header + 0x0Cu);
    FSYS_W32(output + 0x20u) &= 0xE7FFFFFFu;

    uint32_t source_offset = 0;
    for (uint32_t group = 0; group < 3u; ++group) {
        uint32_t count = 0;
        for (;;) {
            gaddr destination = FSYS_W32(output + 8u + group * 8u) + count * 8u;
            gaddr source = header + source_offset;
            uint32_t first = FSYS_W32(source + 0x18u);
            uint32_t second = FSYS_W32(source + 0x1Cu);

            FSYS_W32(destination) = first;
            FSYS_W32(destination + 4u) = second;
            /* ED444 reloads source+0x18 after both stores; output may alias it. */
            if (FSYS_W32(source + 0x18u) == 0u)
                break;
            ++count;
            source_offset += 8u;
            if (count >= 20u)
                break;
        }

        source_offset += 0xA0u - count * 8u;
        gaddr count_word = output + 0x0Cu + group * 8u;
        uint32_t packed = FSYS_W32(count_word) & 0xFF000FFFu;
        FSYS_W32(count_word) = packed | ((count & 0x0FFFu) << 12);
    }

    if (FSYS_U8(header + 0x0Du) != 2u) {
        FSYS_W32(output) = 0u;
        FSYS_W32(output + 0x20u) |= 0x01000000u;
        return 0u;
    }

    uint32_t found = fsys_800ebdb4(volume, key);
    FSYS_W32(output) = found;
    result = 0u;
    if (found == 0u) {
        allocation = reuse_calloc(FSYS_W32(0x8021D2ACu), 1u, 0x10u);
        if (allocation == 0u) {
            FSYS_W32(output) = 0u;
            return 0x0803u;
        } else {
            gaddr node_name = allocation + 0x0Cu;
            volume_index = reuse_volume_index(volume);
            FSYS_W32(allocation) = 0u;
            FSYS_W32(allocation + 4u) = node_name;
            FSYS_W32(output) = node_name;
            FSYS_W32(allocation + 8u) =
                ((uint32_t)FSYS_U8(output + 0x22u) << 24) |
                (key & 0x00FFFFFFu);

            gaddr link = G_FSYS_VOLTAB +
                         (uint32_t)volume_index * 0x648u + 0x20Cu;
            gaddr node = FSYS_W32(link);
            if (node == 0u) {
                FSYS_W32(link) = allocation;
            } else {
                for (;;) {
                    gaddr next = FSYS_W32(node);
                    if (next == 0u) {
                        FSYS_W32(node) = allocation;
                        break;
                    }
                    node = next;
                }
            }
        }
    }

    FSYS_W32(output + 0x20u) |= 0x01000000u;
    return result;
}
