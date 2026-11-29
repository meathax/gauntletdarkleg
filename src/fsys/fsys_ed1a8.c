#include "fsys/fsys.h"
#include "fsys/fsys_bulk.h"
#include "libc/gdl_libc.h"

#define FSYS_ED1A8_CALLOC 0x80117C38u

static uint32_t ed1a8_calloc(uint32_t heap, uint32_t count, uint32_t size)
{
    return gdl_call_i4(FSYS_ED1A8_CALLOC, heap, count, size, 0);
}

static uint32_t ed1a8_key(gaddr p)
{
    return (uint32_t)FSYS_U8(p) |
           ((uint32_t)FSYS_U8(p + 1u) << 8) |
           ((uint32_t)FSYS_U8(p + 2u) << 16);
}

/* 0x800ED1A8: build the name-node table for one FSYS volume descriptor. */
uint32_t fsys_800ed1a8(gaddr context)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t table = fsys_800ebdb4(context, FSYS_W32(context + 0x100u));
    uint32_t cursor, end, count = 0, payload = 0, node_bytes, allocation;

    if (table == 0u) {
        FSYS_W32(context + 0xE4u) = 0x801u;
        return 1u;
    }

    cursor = FSYS_W32(context + 0x10Cu);
    end = cursor + FSYS_W32(context + 0x104u);
    while (cursor < end) {
        uint32_t key = ed1a8_key(cursor);
        uint32_t length;

        if (key == 0u) break;
        cursor += 4u;
        length = FSYS_U8(cursor++);
        ++count;
        if (length == 0u) length = 0x100u;
        cursor += length;
        payload += length;
    }

    node_bytes = count * 12u;
    allocation = ed1a8_calloc(FSYS_W32(0x8021D2ACu), 1u,
                               payload + node_bytes);
    if (allocation == 0u) {
        FSYS_W32(context + 0xE4u) = 0x803u;
        return 1u;
    }

    cursor = FSYS_W32(context + 0x10Cu);
    /* The original keeps the first-pass end in s7 across calloc. */
    {
        uint32_t node = allocation;
        uint32_t data = allocation + node_bytes;

        while (cursor < end) {
            uint32_t key = ed1a8_key(cursor);
            uint32_t type, length;

            cursor += 3u;
            if (key == 0u) break;
            type = FSYS_U8(cursor++);
            length = FSYS_U8(cursor++);
            if (length == 0u) length = 0x100u;

            if (type != 0u) {
                gdl_strcpy(GPTR(char, data), GPTR(const char, cursor));
                FSYS_W32(node + 4u) = data;
                FSYS_W32(node + 8u) = 0u;
                if (key < FSYS_W32(context + 0x390u))
                    FSYS_W32(node + 8u) = (type << 24) | key;
                fsys_800ec5c0(table, node);
                node += 12u;
                data += length;
            }

            cursor += length;
        }
    }

    return 0u;
}
