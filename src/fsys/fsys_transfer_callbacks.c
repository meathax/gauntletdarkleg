#include "fsys/fsys.h"
#include "gdl_guest.h"

#define FSYS_TRANSFER_FSYS_FILE 0x800EBAD4u
#define FSYS_TRANSFER_QUEUE 0x800E9AECu
#define FSYS_TRANSFER_PROCESS 0x800E7E14u
#define FSYS_TRANSFER_QUEUE_MUTEX 0x800E99DCu
#define FSYS_TRANSFER_FREE_CONTEXT 0x800E83D0u
#define FSYS_TRANSFER_SCHEDULER 0x800DAA2Cu
#define FSYS_TRANSFER_COPY 0x800CD7F4u
#define FSYS_TRANSFER_CONTEXT_ALLOC 0x800E8288u
#define FSYS_TRANSFER_READ_START 0x800EEB88u

static uint32_t transfer_call4(gaddr fn, uint32_t a0, uint32_t a1,
                               uint32_t a2, uint32_t a3)
{
    return gdl_call_i4(fn, a0, a1, a2, a3);
}

/* 0x800EE690: update the d0 transfer's directory/sector state after an IDE
 * callback.  If another extent partition is available, the original resumes
 * the ordinary read continuation; otherwise it releases the request block,
 * queues the completion, and processes that queue. */
void fsys_800ee690(gaddr request)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr device = FSYS_W32(request + 0xC4u);
    uint32_t bytes = FSYS_W32(request + 0x94u);
    gaddr file, directory;
    uint32_t status;

    FSYS_W32(device + 0x18u) = FSYS_W32(device + 0x18u) + bytes;
    file = transfer_call4(FSYS_FN_FD2FILE, FSYS_W32(device + 0x0Cu), 0, 0, 0);
    status = 0x3012u;

    if ((FSYS_W32(file + 0x10u) & 4u) == 0) {
        directory = transfer_call4(FSYS_TRANSFER_FSYS_FILE, device, 0, 0, 0);
        status = FSYS_W32(request + 0x14u);

        if ((status & 0xFFu) != 0 && status != 0x300Cu &&
            (FSYS_W32(file) & 0xC0000000u) == 0) {
            uint32_t index = FSYS_W32(request + 0xB4u) + 1u;
            gaddr next = directory + index * 8u + 8u;

            FSYS_W32(request + 0xB4u) = index;
            if ((int32_t)index < 3 &&
                ((FSYS_W32(next + 4u) >> 12) & 0xFFFu) != 0) {
                uint32_t sector_offset, sector;
                uint32_t old_bytes = bytes;

                fsys_800ebe4c(0x49u);
                FSYS_W32(directory + 0x20u) =
                    (FSYS_W32(directory + 0x20u) & 0xE7FFFFFFu) |
                    ((FSYS_W32(request + 0xB4u) & 3u) << 27);
                FSYS_W32(request + 0x80u) = next;
                FSYS_W32(request + 0x84u) = 0;
                sector_offset = FSYS_W32(request + 0xA8u) * 0x200u +
                                FSYS_W32(request + 0xB0u) + old_bytes;
                sector = sector_offset >> 9;
                sector_offset &= 0x1FFu;
                FSYS_W32(request + 0xB0u) = sector_offset;
                FSYS_W32(request + 0xACu) = sector_offset;
                FSYS_W32(request + 0xA8u) = sector;
                FSYS_W32(request + 0x8Cu) = sector;
                FSYS_W32(request + 0x94u) = 0;
                FSYS_W32(request + 0x9Cu) = FSYS_W32(request + 0xA4u) - old_bytes;
                FSYS_W32(request + 0xA4u) = FSYS_W32(request + 0x9Cu);
                FSYS_W32(request + 0x90u) = FSYS_W32(request + 0xA0u) + old_bytes;
                FSYS_W32(request + 0xA0u) = FSYS_W32(request + 0x90u);
                fsys_800ec0ac(request);
                return;
            }
        }

        if ((status & 0xFFu) != 0 &&
            (FSYS_W32(file + 0x10u) & 0x20u) != 0 && status != 0x3402u) {
            status = 0x3500u;
            FSYS_W32(request + 0x14u) = status;
            if (FSYS_W32(device + 0x18u) == 0) {
                FSYS_W32(device + 0x18u) = 0x200u;
                FSYS_W32(request + 0x94u) = 0x200u;
            }
        }
        status = FSYS_W32(request + 0x14u);
    }

    FSYS_W32(device + 0x14u) = status;
    {
        uint32_t sector_offset = FSYS_W32(request + 0xA8u) * 0x200u +
                                 FSYS_W32(request + 0x94u) +
                                 FSYS_W32(request + 0xB0u);
        FSYS_W32(file + 4u) = sector_offset >> 9;
        FSYS_W32(file + 8u) = sector_offset & 0x1FFu;
    }
    (void)fsys_800ebf60(request);
    if ((FSYS_W32(file + 0x10u) & 8u) == 0)
        (void)transfer_call4(FSYS_TRANSFER_QUEUE, file + 0x24u, device, 0, 0);
    (void)transfer_call4(FSYS_TRANSFER_PROCESS, device, 0, 0, 0);
}

/* 0x800EE8B8: finish or continue a d0 read using the completed directory
 * entry.  A remaining byte count re-enters the read continuation; this model
 * never supplies data or manufactures a completion. */
void fsys_800ee8b8(gaddr request)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr ioq = FSYS_W32(request + 0x54u);
    gaddr file = FSYS_W32(ioq + 0xC0u);

    if ((FSYS_W32(file + 0x10u) & 4u) != 0) {
        FSYS_W32(request + 0x14u) = 0x3012u;
    } else {
        gaddr entry = FSYS_W32(request + 0x58u);
        uint32_t flags = FSYS_W32(file);
        uint32_t index, position, size, bytes_left;

        if ((flags & 0x200u) != 0 || (flags & 0xC0000000u) == 0)
            FSYS_W32(ioq + 0x80u) = entry + ((FSYS_U8(entry + 0x23u) & 0x18u) + 8u);
        else
            FSYS_W32(ioq + 0x80u) = entry + (flags >> 27);
        index = (FSYS_W32(entry + 0x20u) >> 27) & 3u;
        FSYS_W32(ioq + 0xB4u) = index;
        (void)fsys_800ec04c(file, -0x21);

        if ((flags & 0xC0000000u) == 0 &&
            (FSYS_W32(0x8021D290u) & 0x400u) == 0 &&
            (index + 1u >= 3u ||
             ((FSYS_W32(entry + index * 8u + 0x14u) >> 12) & 0xFFFu) == 0))
            (void)fsys_800ec04c(file, 0x20);

        position = FSYS_W32(request + 0x60u);
        size = FSYS_W32(entry + 4u);
        bytes_left = FSYS_W32(ioq + 0xA4u);
        if (size <= position + bytes_left) {
            if (position < size) {
                bytes_left = size - position;
                FSYS_W32(ioq + 0x9Cu) = bytes_left;
                FSYS_W32(ioq + 0xA4u) = bytes_left;
            } else {
                FSYS_W32(file + 4u) = size >> 9;
                FSYS_W32(file + 8u) = size & 0x1FFu;
                FSYS_W32(request + 0x14u) = 0x300Cu;
                FSYS_W32(ioq + 0xA4u) = 0;
            }
        }

        if (FSYS_W32(ioq + 0xA4u) != 0) {
            fsys_800ec0ac(ioq);
            return;
        }
        if (FSYS_W32(request + 0x14u) == 0)
            FSYS_W32(request + 0x14u) = 0x500u;
        FSYS_W32(request + 0x18u) = 0;
    }

    (void)fsys_800ebf60(ioq);
    (void)transfer_call4(FSYS_TRANSFER_QUEUE, file + 0x24u, request, 0, 0);
    (void)transfer_call4(FSYS_TRANSFER_PROCESS, request, 0, 0, 0);
}

/* 0x800EEB88 resumes a file read after its volume mutex or sector callback.
 * A successful sector read is supplied only by the queued FSYS request; this
 * function never manufactures the cached volume bytes. */
void fsys_800eeb88(gaddr transfer)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr request = FSYS_W32(transfer + 0x20u);
    gaddr ioq = FSYS_W32(request + 0x54u);
    gaddr file = FSYS_W32(ioq + 0xC0u);
    gaddr sector_ioq = FSYS_W32(transfer + 0x54u);
    gaddr volume = FSYS_W32(FSYS_W32(file + 0x18u) + 0x14u);
    uint32_t status = FSYS_W32(transfer + 0x14u);
    uint32_t state = FSYS_W32(transfer + 0x24u);

    if ((FSYS_W32(file + 0x10u) & 4u) != 0) {
        FSYS_W32(transfer + 0x14u) = 0x3012u;
        goto complete;
    }
    if ((status & 0xFFu) != 0)
        goto complete;

    if ((int32_t)state < 2) {
        if (state == 1u) {
            FSYS_W32(transfer + 0x24u) = 2u;
            status = fsys_800eea5c(transfer, FSYS_W32(volume + 0x35Cu), 0x200u);
            if (status != 0)
                goto complete;

            sector_ioq = FSYS_W32(transfer + 0x54u);
            FSYS_W32(sector_ioq + 0xACu) = 0;
            FSYS_W32(sector_ioq + 0xB0u) = 0;
            status = FSYS_W32(ioq + 0xA8u);
            FSYS_W32(sector_ioq + 0x8Cu) = status;
            FSYS_W32(sector_ioq + 0xA8u) = status;
            (void)fsys_800ec04c(file, 8);
            FSYS_W32(transfer + 0x38u) = 0x800EE8B8u;
            FSYS_W32(transfer + 0x3Cu) = transfer;
            (void)transfer_call4(FSYS_TRANSFER_SCHEDULER, 0, transfer + 0x30u, 0, 0);
            return;
        }
        if (state != 0u) {
            status = 0x403u;
            goto complete;
        }

        {
            uint32_t position = FSYS_W32(request + 0x60u);
            uint32_t file_size = FSYS_W32(file + 0x0Cu);
            if (position < file_size) {
                uint32_t available = file_size - position;
                if (available < FSYS_W32(ioq + 0xA4u)) {
                    FSYS_W32(ioq + 0xA4u) = available;
                    FSYS_W32(ioq + 0x9Cu) = available;
                }
                FSYS_W32(transfer + 0x24u) = 1u;
                status = transfer_call4(FSYS_TRANSFER_QUEUE_MUTEX, volume + 0x360u,
                                        FSYS_TRANSFER_READ_START, transfer, 0);
                if (status == 0)
                    return;
                goto complete;
            }

            status = 0x300Cu;
            FSYS_W32(file + 4u) = file_size >> 9;
            FSYS_W32(file + 8u) = file_size & 0x1FFu;
            goto complete;
        }
    }

    if (state == 2u) {
        uint32_t offset = FSYS_W32(ioq + 0xB0u);
        uint32_t bytes = 0x200u - offset;
        uint32_t remaining = FSYS_W32(ioq + 0xA4u);
        uint32_t end;

        if (remaining < bytes)
            bytes = remaining;
        (void)transfer_call4(FSYS_TRANSFER_COPY, FSYS_W32(ioq + 0xA0u),
                             FSYS_W32(volume + 0x35Cu) + offset, bytes, 0);
        FSYS_W32(transfer + 0x18u) = bytes;
        end = FSYS_W32(ioq + 0x90u) + bytes;
        remaining = FSYS_W32(ioq + 0x9Cu) - bytes;
        FSYS_W32(ioq + 0x90u) = end;
        FSYS_W32(ioq + 0xA0u) = end;
        FSYS_W32(ioq + 0x9Cu) = remaining;
        FSYS_W32(ioq + 0xA4u) = remaining;

        if (remaining != 0) {
            uint32_t sector = FSYS_W32(file + 4u);
            FSYS_W32(ioq + 0xACu) = 0;
            FSYS_W32(ioq + 0xB0u) = 0;
            FSYS_W32(ioq + 0x8Cu) = sector;
            FSYS_W32(ioq + 0xA8u) = sector;
            FSYS_W32(request + 0x60u) = sector * 0x200u + FSYS_W32(file + 8u);
            (void)fsys_800ec04c(file, -9);
            FSYS_W32(request + 0x38u) = 0x800EE8B8u;
            FSYS_W32(request + 0x3Cu) = request;
            FSYS_W32(file + 0x24u) = request + 0x30u;
            (void)transfer_call4(FSYS_TRANSFER_QUEUE, volume + 0x360u, transfer, 0, 0);
            (void)transfer_call4(FSYS_TRANSFER_FREE_CONTEXT, transfer, 0, 0, 0);
            (void)transfer_call4(FSYS_TRANSFER_SCHEDULER, 0, request + 0x30u, 0, 0);
            return;
        }

        end = FSYS_W32(request + 0x60u) + bytes;
        FSYS_W32(file + 4u) = end >> 9;
        FSYS_W32(file + 8u) = end & 0x1FFu;
        goto complete;
    }

    status = 0x403u;

complete:
    (void)fsys_800ec04c(file, -9);
    (void)transfer_call4(FSYS_TRANSFER_QUEUE, volume + 0x360u, transfer, 0, 0);
    FSYS_W32(file + 0x24u) = request + 0x30u;
    (void)transfer_call4(FSYS_TRANSFER_QUEUE, file + 0x24u, request, 0, 0);
    if (FSYS_W32(request + 0x14u) == 0)
        FSYS_W32(request + 0x14u) = status;
    if (FSYS_W32(request + 0x18u) == 0)
        FSYS_W32(request + 0x18u) = FSYS_W32(transfer + 0x18u);
    (void)transfer_call4(FSYS_TRANSFER_FREE_CONTEXT, transfer, 0, 0, 0);
    if (sector_ioq != 0)
        (void)fsys_800ebf60(sector_ioq);
    (void)fsys_800ebf60(ioq);
    (void)transfer_call4(FSYS_TRANSFER_PROCESS, request, 0, 0, 0);
}

/* 0x800EEFA4 converts a completed file offset into a pending continuation.
 * The nonzero-offset path installs the original callback and invokes it once;
 * it does not fabricate a successful disk read. */
void fsys_800eefa4(gaddr request)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr ioq = FSYS_W32(request + 0x54u);
    gaddr file = FSYS_W32(ioq + 0xC0u);
    uint32_t sector = FSYS_W32(file + 4u);
    uint32_t offset = FSYS_W32(file + 8u);
    gaddr transfer;

    FSYS_W32(ioq + 0x8Cu) = sector;
    FSYS_W32(ioq + 0xA8u) = sector;
    FSYS_W32(request + 0x60u) = sector * 0x200u + offset;
    FSYS_W32(ioq + 0xB0u) = offset;
    if (offset == 0) {
        fsys_800ee8b8(request);
        return;
    }

    transfer = transfer_call4(FSYS_TRANSFER_CONTEXT_ALLOC, 0, 0, 0, 0);
    if (transfer == 0) {
        FSYS_W32(request + 0x14u) = 0x3005u;
        (void)fsys_800ebf60(ioq);
        (void)transfer_call4(FSYS_TRANSFER_QUEUE, file + 0x24u, request, 0, 0);
        (void)transfer_call4(FSYS_TRANSFER_PROCESS, request, 0, 0, 0);
        return;
    }

    FSYS_W32(transfer + 0x1Cu) = FSYS_TRANSFER_READ_START;
    FSYS_W32(transfer + 0x20u) = request;
    FSYS_W32(transfer + 0x24u) = 0;
    FSYS_W32(transfer + 0x0Cu) = FSYS_W32(request + 0x0Cu);
    FSYS_W32(file + 0x24u) = transfer + 0x30u;
    fsys_800eeb88(transfer);
}
