#include "fsys_bulk_path.h"
#include "fsys.h"
#include "fsys_bulk.h"

static gaddr path_find_char(gaddr path, uint8_t wanted)
{
    for (gaddr p = path; ; ++p) {
        uint8_t ch = *GPTR(uint8_t, p);
        if (ch == wanted)
            return p;
        if (ch == 0)
            return 0;
    }
}

static void path_copy_n(gaddr dst, gaddr src, uint32_t count)
{
    uint32_t i = 0;
    for (; i < count; ++i) {
        uint8_t ch = *GPTR(uint8_t, src + i);
        *GPTR(uint8_t, dst + i) = ch;
        if (ch == 0) {
            for (++i; i < count; ++i)
                *GPTR(uint8_t, dst + i) = 0;
            break;
        }
    }
}

uint32_t fsys_800ec698(gaddr state, gaddr leaf_value_out, gaddr directory_value_out)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    /* The original frame is 0x138 bytes; its 296-byte temporary begins at sp+0x10. */
    gaddr frame = gdl_guest_frame(0x138u);
    gaddr component = frame + 0x10u;
    uint32_t result = 0x1801u;

    if (state == 0 || *GPTR(uint32_t, state) == 0)
        goto done;

    gaddr path = *GPTR(gaddr, state + 8u);
    if (path == 0)
        goto done;

    *GPTR(uint32_t, state + 0x18u) = 0;
    *GPTR(uint32_t, state + 0x14u) = 0;
    uint32_t table = fsys_800ebdb4(*GPTR(uint32_t, state), 2u);
    if (*GPTR(uint8_t, path) == '/')
        path += 1u;
    *GPTR(uint32_t, state + 0x1Cu) = 0;

    for (;;) {
        gaddr slash = path_find_char(path, 0x2Fu);
        if (slash == 0) {
            if (table == 0) {
                result = 0x1803u;
                break;
            }

            *GPTR(gaddr, state + 0x0Cu) = path;
            gaddr node = fsys_800ec63c(table, path);
            *GPTR(gaddr, state + 0x10u) = node;
            if (node != 0) {
                uint32_t value = *GPTR(uint32_t, node + 8u);
                if (value != 0 && leaf_value_out != 0)
                    *GPTR(uint32_t, leaf_value_out) = value;
                if ((value & 0x00FFFFFFu) != 0) {
                    result = 0x1900u;
                    break;
                }
            }
            result = 0x1804u;
            break;
        }

        if (table == 0) {
            result = 0x1803u;
            break;
        }

        uint32_t component_length = slash - path;
        path_copy_n(component, path, component_length);
        *GPTR(uint8_t, component + component_length) = 0;
        gaddr node = fsys_800ec63c(table, component);
        if (node == 0) {
            result = 0x1803u;
            break;
        }

        uint32_t value = *GPTR(uint32_t, node + 8u);
        uint32_t key = value & 0x00FFFFFFu;
        if (key == 0) {
            result = 0x1803u;
            break;
        }
        if (directory_value_out != 0)
            *GPTR(uint32_t, directory_value_out) = value;

        /* In the original, this key remains in a1 across the next call. */
        table = fsys_800ebdb4(*GPTR(uint32_t, state), key);
        if (table == 0) {
            result = 0x1803u;
            break;
        }

        uint32_t depth = *GPTR(uint32_t, state + 0x1Cu) + 1u;
        *GPTR(uint32_t, state + 0x1Cu) = depth;
        if ((int32_t)depth >= 32) {
            result = 0x1805u;
            break;
        }
        path = slash + 1u;
    }

done:
    gdl_guest_frame_release();
    return result;
}
