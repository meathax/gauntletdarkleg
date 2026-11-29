#include "fsys/fsys.h"
#include "gdl_guest.h"

#define FN_FSB_RESOLVE_HANDLE 0x800E7FFCu
#define FN_FSB_FIND_DIRECTORY_ENTRY 0x800EBAD4u
#define FN_FSB_ALLOCATE_IOQ 0x800EBE88u
#define FN_FSB_QUEUE_REQUEST 0x800E99DCu

static uint32_t fsys_more_call1(gaddr fn, uint32_t a0)
{
    return gdl_call_i4(fn, a0, 0, 0, 0);
}

static uint32_t fsys_more_call3(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2)
{
    return gdl_call_i4(fn, a0, a1, a2, 0);
}

/* 0x800EF26C Validate a directory entry and initialize its asynchronous IOQ. */
uint32_t fsys_800ef26c(gaddr request, uint32_t buffer, uint32_t length)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    if (request == 0)
        return 0x3001u;

    gaddr handle = fsys_more_call1(FN_FSB_RESOLVE_HANDLE,
                                  *GPTR(uint32_t, request + 0x0Cu));
    gaddr file = *GPTR(gaddr, handle + 0x18u);
    gaddr volume = *GPTR(gaddr, file + 0x14u);
    uint32_t key = *GPTR(uint32_t, handle + 0x1Cu);
    uint32_t status = 0x405u;

    if ((key & 0x00FFFFFFu) < *GPTR(uint32_t, volume + 0x390u)) {
        gaddr entry = fsys_more_call1(FN_FSB_FIND_DIRECTORY_ENTRY, request);
        if ((*GPTR(uint8_t, entry + 0x23u) & 1u) != 0 &&
            *GPTR(uint8_t, entry + 0x22u) == (uint8_t)(key >> 24)) {
            gaddr ioq = fsys_more_call1(FN_FSB_ALLOCATE_IOQ, 0);
            if (ioq != 0) {
                *GPTR(gaddr, ioq + 0xC8u) = volume;
                *GPTR(uint32_t, ioq + 0xB4u) = 0;
                *GPTR(uint32_t, ioq + 0x9Cu) = length;
                *GPTR(uint32_t, ioq + 0xA4u) = length;
                *GPTR(uint32_t, ioq + 0x90u) = buffer;
                *GPTR(uint32_t, ioq + 0xA0u) = buffer;
                *GPTR(uint32_t, ioq + 0xB8u) = 0;
                *GPTR(gaddr, ioq + 0x80u) = entry + 8u;
                *GPTR(gaddr, ioq + 0xBCu) = 0x800EF0ECu;
                *GPTR(gaddr, ioq + 0xC4u) = request;
                *GPTR(gaddr, ioq + 0xC0u) = handle;
                *GPTR(uint32_t, ioq + 0x0Cu) =
                    *GPTR(uint32_t, volume + 0xE0u);
                *GPTR(gaddr, request + 0x54u) = ioq;
                return 0;
            }
            status = 0x407u;
        }
    }

    *GPTR(uint32_t, request + 0x14u) = status;
    return status;
}

/* 0x800EF39C Convert a byte offset and queue the IOQ write continuation. */
uint32_t fsys_800ef39c(gaddr request, uint32_t offset,
                       uint32_t buffer, uint32_t length)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t status = fsys_800ef26c(request, buffer, length);
    if (status != 0)
        return status;

    gaddr ioq = *GPTR(gaddr, request + 0x54u);
    uint32_t rounded = offset;
    if ((int32_t)offset < 0)
        rounded += 0x1FFu;
    int32_t sector = (int32_t)rounded >> 9;
    uint32_t within_sector = offset & 0x1FFu;
    *GPTR(int32_t, ioq + 0x8Cu) = sector;
    *GPTR(int32_t, ioq + 0xA8u) = sector;
    *GPTR(uint32_t, ioq + 0xACu) = within_sector;
    *GPTR(uint32_t, ioq + 0xB0u) = within_sector;

    gaddr handle = *GPTR(gaddr, ioq + 0xC0u);
    status = fsys_more_call3(FN_FSB_QUEUE_REQUEST, handle + 0x24u,
                             0x800EC324u, ioq);
    if (status != 0)
        (void)fsys_800ebf60(ioq);
    return status;
}

/* 0x800EF474 Queue a read request. a1/a2 feed the shared IOQ initializer. */
uint32_t fsys_800ef474(gaddr request, uint32_t buffer, uint32_t length)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t status = fsys_800ef26c(request, buffer, length);
    if (status != 0)
        return status;

    gaddr ioq = *GPTR(gaddr, request + 0x54u);
    gaddr handle = *GPTR(gaddr, ioq + 0xC0u);
    status = fsys_more_call3(FN_FSB_QUEUE_REQUEST, handle + 0x24u,
                             0x800EF440u, ioq);
    if (status != 0)
        (void)fsys_800ebf60(ioq);
    return status;
}

/* 0x800EF440 Resume a queued write from its file position and request the next chunk. */
void fsys_800ef440(gaddr ioq)
{
    gaddr handle = *GPTR(gaddr, ioq + 0xC0u);
    uint32_t sector = *GPTR(uint32_t, handle + 4u);
    *GPTR(uint32_t, ioq + 0x8Cu) = sector;
    *GPTR(uint32_t, ioq + 0xA8u) = sector;
    *GPTR(uint32_t, ioq + 0xB0u) = *GPTR(uint32_t, handle + 8u);
    fsys_800ec324(ioq);
}
