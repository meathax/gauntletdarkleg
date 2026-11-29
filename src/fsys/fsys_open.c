#include "fsys/fsys.h"
#include "gdl_guest.h"

#define FSYS_OPEN_CALLOC 0x80117C38u
#define FSYS_OPEN_QUEUE  0x800E99DCu
#define FSYS_OPEN_CLOSE  0x800E8480u
#define FSYS_OPEN_FREE   0x800CE160u

static uint32_t open_call1(gaddr function, uint32_t a0)
{
    return gdl_call_i4(function, a0, 0, 0, 0);
}

static uint32_t open_call2(gaddr function, uint32_t a0, uint32_t a1)
{
    return gdl_call_i4(function, a0, a1, 0, 0);
}

static uint32_t open_call3(gaddr function, uint32_t a0, uint32_t a1,
                           uint32_t a2)
{
    gdl_guest_regs regs = { { a0, a1, a2, 0 } };

    gdl_guest_call(function, &regs);
    return regs.v0;
}

/* 0x800ED028: open an FSYS request's descriptor using the file's current
 * volume operation. A zero request is invalid; later errors are written to
 * request+0x14, close the resolved file, and invalidate request+0x0C. */
uint32_t fsys_open(gaddr request, gaddr path)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    uint32_t file, volume, open_state, allocation = 0, error = 0;

    if (request == 0u) return 0x1C01u;

    file = open_call1(FSYS_FN_FD2FILE, FSYS_W32(request + 0x0Cu));
    if (file == 0u || (FSYS_W32(request + 0x14u) & 0xFFu) != 0u) {
        (void)open_call1(FSYS_FN_FATAL, 0x8014D088u);
        return 0u;
    }

    volume = FSYS_W32(FSYS_W32(file + 0x18u) + 0x14u);
    open_state = FSYS_W32(file + 0x1Cu);

    if (volume == 0u) {
        error = 0x1C07u;
    } else if (open_state == 0u || FSYS_W32(open_state + 8u) == 0u) {
        if (path == 0u || FSYS_U8(path) == 0u) {
            error = 0x1C01u;
        }
    }

    if (error == 0u && (FSYS_W32(file) & 0x0200u) != 0u)
        error = 0x1005u;

    if (error == 0u) {
        uint32_t heap = FSYS_W32(0x8021D2ACu);

        allocation = open_call3(FSYS_OPEN_CALLOC, heap, 0x54u, 1u);
        if (allocation == 0u) {
            error = 0x1C04u;
        } else {
            if (open_state == 0u) {
                open_state = allocation + 0x14u;
                FSYS_W32(allocation + 0x14u) = path;
                /* The ED110 load precedes the marker store at ED118. */
                uint32_t flags = FSYS_W32(file);
                FSYS_W32(open_state + 0x1Cu) = 1u;
                FSYS_W32(open_state + 4u) = flags;
            }

            FSYS_W32(allocation) = open_state;
            FSYS_W32(allocation + 4u) = volume;
            FSYS_W32(allocation + 8u) = request;
            FSYS_W32(allocation + 0x0Cu) = path;
            /* Reload after the allocation prefix stores, as at MIPS ED138. */
            FSYS_W32(allocation + 0x10u) = FSYS_W32(file);

            FSYS_W32(request + 0x28u) = allocation;
            uint32_t status = open_call3(FSYS_OPEN_QUEUE, volume + 0xD4u,
                                        0x800ECDACu, request);
            if (status == 0u)
                return 0u;
            error = status;
        }
    }

    FSYS_W32(request + 0x14u) = error;
    if (allocation != 0u)
        (void)open_call2(FSYS_OPEN_FREE, FSYS_W32(0x8021D2ACu), allocation);
    (void)open_call1(FSYS_OPEN_CLOSE, file);
    FSYS_W32(request + 0x0Cu) = 0xFFFFFFFFu;
    FSYS_W32(request + 0x28u) = 0u;
    return FSYS_W32(request + 0x14u);
}

/* 0x800ECDAC: finish the queued lro_fopen_q operation.  A zero result from
 * the lower extent opener leaves this request and its callback state pending. */
void lro_fopen_q(gaddr request)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x58u);
    gaddr context = FSYS_W32(request + 0x28u);
    gaddr open_state = FSYS_W32(context);
    gaddr volume = FSYS_W32(context + 4u);
    gaddr descriptor = open_call1(FSYS_FN_FD2FILE,
                                  FSYS_W32(request + 0x0Cu));
    gaddr cached = open_call1(0x800EBAD4u, request);
    gaddr file_record = cached;
    /* Path lookup returns the extent length at +0x640 and leaf entry at +0x644. */
    uint32_t file_extent_length = 0u;
    uint32_t extent_entry = 0u;

    uint32_t volume_delta = volume - 0x80213A00u;
    int32_t scaled_volume = (int32_t)(volume_delta * 0x61F2A4BBu) >> 3;
    gaddr volume_record = 0x80213EB0u + (uint32_t)scaled_volume * 0x648u;

    if (volume == 0u || FSYS_W32(volume + 0xE4u) != 0x900u) {
        FSYS_W32(request + 0x14u) = 0x1C07u;
    } else if (descriptor == 0u) {
        FSYS_W32(request + 0x14u) = 0x1C08u;
    } else if (cached != 0u) {
        FSYS_W32(request + 0x14u) = 0x1C02u;
    } else {
        if (FSYS_W32(volume_record + 0x210u) == 0u) {
            FSYS_W32(volume_record + 0x210u) =
                (volume_record + 0x233u) & 0xFFFFFFE0u;
        }
        FSYS_W32(volume_record + 0x634u) = 0u;
        file_record = open_call1(0x800EBB60u,
                                 FSYS_W32(request + 0x0Cu));
        if (file_record == 0u) {
            FSYS_W32(request + 0x14u) = 0x1C04u;
        } else {
            FSYS_W32(file_record + 0x204u) = 0u;
            uint32_t existing_extent_length = FSYS_W32(open_state + 8u);
            if (existing_extent_length == 0u) {
                gaddr arguments = frame + 0x10u;
                FSYS_W32(arguments) = volume;
                FSYS_W32(arguments + 4u) = 0u;
                FSYS_W32(arguments + 8u) = FSYS_W32(context + 0x0Cu);
                uint32_t status = open_call3(0x800EC698u, arguments,
                                             volume_record + 0x644u,
                                             volume_record + 0x640u);
                if ((status & 0xFFu) != 0u) {
                    FSYS_W32(request + 0x14u) = status;
                    goto complete;
                }
                file_extent_length = FSYS_W32(volume_record + 0x640u);
                extent_entry = FSYS_W32(volume_record + 0x644u);
                FSYS_W32(open_state + 0x0Cu) = file_extent_length;
                FSYS_W32(volume_record + 0x634u) = 9u;
            } else {
                file_extent_length = existing_extent_length;
                extent_entry = existing_extent_length;
                FSYS_W32(open_state + 0x0Cu) = 0u;
                FSYS_W32(volume_record + 0x634u) = 9u;
                FSYS_W32(volume_record + 0x644u) = existing_extent_length;
            }

            if ((int32_t)FSYS_W32(request + 0x0Cu) < 0)
                (void)open_call1(FSYS_FN_FATAL, 0x8014D068u);

            FSYS_W32(volume_record + 0x634u) = 0xBu;
            uint32_t status = open_call3(0x800ECCA0u, volume, request,
                                         extent_entry & 0x00FFFFFFu);
            if ((status & 0xFFu) == 0u) {
                gdl_guest_frame_release();
                return;
            }
        }
    }

complete:
    if ((FSYS_W32(request + 0x14u) & 0xFFu) != 0u) {
        if (file_record != 0u)
            (void)open_call2(0x800EBCACu, file_record,
                             FSYS_W32(request + 0x0Cu));
        (void)open_call1(FSYS_OPEN_CLOSE, descriptor);
        FSYS_W32(request + 0x0Cu) = UINT32_MAX;
        FSYS_W32(open_state + 8u) = UINT32_MAX;
        FSYS_W32(open_state + 0x0Cu) = UINT32_MAX;
    }

    FSYS_W32(open_state + 0x38u) = FSYS_W32(volume + 0xF0u);
    FSYS_W32(open_state + 0x3Cu) = FSYS_W32(volume + 0xF4u);
    FSYS_W32(request + 0x28u) = 0u;
    (void)open_call2(0x800E9AECu, volume + 0xD4u, request);
    (void)open_call1(0x800E7E14u, request);
    (void)open_call2(FSYS_OPEN_FREE, FSYS_W32(0x8021D2ACu), context);
    gdl_guest_frame_release();
}
