#include "fsys_bulk_tail.h"

#define FSYS_FN_COMPLETE 0x800E7E14u
#define FSYS_FN_FD2FILE 0x800E7FFCu
#define FSYS_FN_FSYS_BAD_FH 0x800EBAD4u

static uint32_t guest_call1(gaddr fn, uint32_t a0)
{
    return gdl_call_i4(fn, a0, 0, 0, 0);
}

/* 0x800EFBF8: return the file's mode, byte size, and 512-byte block count. */
uint32_t fsys_fstat(gaddr request, gaddr stat)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr file = guest_call1(FSYS_FN_FD2FILE, *GPTR(uint32_t, request + 0x0Cu));
    uint32_t status;

    if (file == 0 || *GPTR(gaddr, *GPTR(gaddr, file + 0x18u) + 0x14u) == 0) {
        status = 0x1C08u;
        *GPTR(uint32_t, request + 0x14u) = status;
        return status;
    }

    gaddr volume = *GPTR(gaddr, *GPTR(gaddr, file + 0x18u) + 0x14u);
    uint32_t descriptor = *GPTR(uint32_t, file + 0x1Cu);
    if ((descriptor & 0x00FFFFFFu) < *GPTR(uint32_t, volume + 0x390u)) {
        gaddr entry = guest_call1(FSYS_FN_FSYS_BAD_FH, request);
        int32_t signed_generation = (int32_t)descriptor >> 24;
        if ((*GPTR(uint8_t, entry + 0x23u) & 1u) != 0 &&
            (int32_t)*GPTR(uint8_t, entry + 0x22u) == signed_generation) {
            *GPTR(uint32_t, stat + 4u) =
                *GPTR(uint32_t, entry) != 0 ? 0x4000u : 0x8000u;
            *GPTR(uint32_t, stat + 0x2Cu) = 0x200u;
            uint32_t size = *GPTR(uint32_t, file + 0x0Cu);
            *GPTR(uint32_t, stat + 0x10u) = size;
            *GPTR(uint32_t, stat + 0x30u) = (size + 0x1FFu) >> 9;
            *GPTR(uint32_t, request + 0x14u) = 0x500u;
            guest_call1(FSYS_FN_COMPLETE, request);
            return 0;
        }
    }

    status = 0x405u;
    *GPTR(uint32_t, request + 0x14u) = status;
    return status;
}

/* 0x800EFF2C: advance a directory iterator and copy the next two-word record. */
uint32_t fsys_readdir(gaddr request, gaddr directory, gaddr output)
{
    gaddr current = *GPTR(gaddr, directory + 0x7Cu);
    uint32_t status;

    if (current != 0) {
        current = *GPTR(gaddr, current);
        *GPTR(gaddr, directory + 0x7Cu) = current;
    }
    if (current == 0) {
        int32_t index = *GPTR(int32_t, directory + 0x80u);
        if (index < 1) {
            gaddr buckets = *GPTR(gaddr, directory + 0x78u);
            do {
                current = *GPTR(gaddr, buckets + (uint32_t)index * 4u);
                *GPTR(gaddr, directory + 0x7Cu) = current;
                if (current != 0)
                    break;
                index = (int32_t)(*GPTR(uint32_t, directory + 0x80u) + 1u);
                *GPTR(int32_t, directory + 0x80u) = index;
            } while (index < 1);
        }
        *GPTR(uint32_t, directory + 0x80u) += 1u;
        current = *GPTR(gaddr, directory + 0x7Cu);
        if (current == 0) {
            status = 0x300Cu;
            *GPTR(uint32_t, output) = 0;
            *GPTR(uint32_t, output + 4u) = 0;
            goto complete;
        }
    }

    *GPTR(uint32_t, output) = *GPTR(uint32_t, current + 4u);
    *GPTR(uint32_t, output + 4u) = *GPTR(uint32_t, current + 8u);
    status = 0x500u;

complete:
    *GPTR(uint32_t, request + 0x14u) = status;
    guest_call1(FSYS_FN_COMPLETE, request);
    return 0;
}
