#include "fsys_resume.h"
#include "fsys.h"

#define FSYS_READ_GATE 0x800EEA5Cu
#define FSYS_QUEUE_MUTEX 0x800E99DCu
#define FSYS_READ_COMPLETE 0x800EEFA4u

static uint64_t call_guest_status(gaddr function, uint32_t a0, uint32_t a1,
                                  uint32_t a2)
{
    int32_t status = (int32_t)gdl_call_i4(function, a0, a1, a2, 0);
    return (uint64_t)(int64_t)status;
}

/* 0x800EF07C Queue an FSYS read through the context mutex; release the context on queue failure. */
uint64_t fsys_read(gaddr request, uint32_t arg1, uint32_t arg2)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint64_t result = call_guest_status(FSYS_READ_GATE, request,
                                        arg1, arg2);

    if (result == 0) {
        gaddr context = *GPTR(gaddr, request + 0x54u);
        gaddr mutex = *GPTR(gaddr, context + 0xC0u);

        result = call_guest_status(FSYS_QUEUE_MUTEX, mutex + 0x24u,
                                   FSYS_READ_COMPLETE, request);
        if (result != 0) (void)fsys_800ebf60(context);
    }

    return result;
}
