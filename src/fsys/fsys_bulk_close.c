#include "fsys_bulk_close.h"

#define FSYS_FN_FD2FILE 0x800E7FFCu
#define FSYS_FN_FSYS_BAD_FH 0x800EBAD4u
#define FSYS_FN_GETIOQ 0x800E8288u
#define FSYS_FN_CLEAR_FLAGS 0x800EC04Cu
#define FSYS_FN_QUEUE_CLOSE 0x800EF940u

static uint32_t guest_call1(gaddr fn, uint32_t a0)
{
    return gdl_call_i4(fn, a0, 0, 0, 0);
}

static uint32_t guest_call2(gaddr fn, uint32_t a0, uint32_t a1)
{
    return gdl_call_i4(fn, a0, a1, 0, 0);
}

/* 0x800EF9DC: validate the descriptor, reserve an IOQ, and queue the close. */
uint32_t fsys_close(gaddr request)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    if (request == 0)
        return 0x3001u;

    gaddr handle = guest_call1(FSYS_FN_FD2FILE,
                               *GPTR(uint32_t, request + 0x0Cu));
    uint32_t status = 0x300Bu;
    if (handle != 0) {
        gaddr link = *GPTR(gaddr, handle + 0x18u);
        gaddr volume = *GPTR(gaddr, link + 0x14u);
        status = 0x40Cu;
        if (volume != 0) {
            uint32_t descriptor = *GPTR(uint32_t, handle + 0x1Cu);
            status = 0x405u;
            if ((int32_t)(descriptor & 0x00FFFFFFu) <
                *GPTR(int32_t, volume + 0x390u)) {
                gaddr entry = guest_call1(FSYS_FN_FSYS_BAD_FH, request);
                int32_t signed_generation = (int32_t)descriptor >> 24;
                if ((*GPTR(uint8_t, entry + 0x23u) & 1u) != 0 &&
                    (int32_t)*GPTR(uint8_t, entry + 0x22u) == signed_generation) {
                    gaddr ioq = guest_call1(FSYS_FN_GETIOQ, 0);
                    if (ioq != 0) {
                        guest_call2(FSYS_FN_CLEAR_FLAGS, handle, 1u);
                        *GPTR(gaddr, ioq + 0x1Cu) = 0x800EF834u;
                        *GPTR(gaddr, ioq + 0x20u) = request;
                        *GPTR(uint32_t, ioq + 0x0Cu) =
                            *GPTR(uint32_t, request + 0x0Cu);
                        return guest_call1(FSYS_FN_QUEUE_CLOSE, ioq);
                    }
                    status = 0x3005u;
                }
            }
        }
    }

    *GPTR(uint32_t, request + 0x14u) = status;
    return status;
}
