#include "fsys_bulk.h"
#include <string.h>
#include "engine/gdl_engine.h"

#define FN_FSYS_NAME_BUCKET 0x800EC5ACu
#define FN_FSYS_NAME_COMPARE 0x8011BDC4u

static uint32_t name_bucket(gaddr name)
{
    return gdl_call_i4(FN_FSYS_NAME_BUCKET, name, 0, 0, 0);
}

static int32_t compare_names(gaddr left, gaddr right)
{
    return (int32_t)gdl_call_i4(FN_FSYS_NAME_COMPARE, left, right, 0, 0);
}

static uint32_t guest_call1(gaddr fn, uint32_t a0)
{
    return gdl_call_i4(fn, a0, 0, 0, 0);
}

static uint32_t guest_call2(gaddr fn, uint32_t a0, uint32_t a1)
{
    return gdl_call_i4(fn, a0, a1, 0, 0);
}

static uint32_t guest_call3(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2)
{
    return gdl_call_i4(fn, a0, a1, a2, 0);
}

static uint32_t guest_call4(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    return gdl_call_i4(fn, a0, a1, a2, a3);
}

/* 0x800EC5C0 Insert a file-system name node into its sorted bucket chain. */
void fsys_800ec5c0(gaddr table, gaddr node)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr name = *GPTR(gaddr, node + 4);
    gaddr link = table + name_bucket(name) * 4u;
    gaddr current = *GPTR(gaddr, link);

    while (current != 0) {
        gaddr current_name = *GPTR(gaddr, current + 4);
        if (compare_names(current_name, name) > 0) {
            *GPTR(gaddr, link) = node;
            break;
        }
        link = current;
        current = *GPTR(gaddr, current);
    }

    *GPTR(gaddr, node) = current;
    if (current == 0)
        *GPTR(gaddr, link) = node;
}

/* 0x800EC63C Find an exact name in its file-system bucket chain. */
gaddr fsys_800ec63c(gaddr table, gaddr name)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr link = table + name_bucket(name) * 4u;
    gaddr node;

    while ((node = *GPTR(gaddr, link)) != 0) {
        if (compare_names(*GPTR(gaddr, node + 4), name) == 0)
            return node;
        link = node;
    }
    return 0;
}

/* 0x800ED5A8 Sum the payload counts from the three directory statistics lists. */
int32_t fsys_800ed5a8(gaddr stats)
{
    if (stats == 0)
        return 0;

    uint32_t total = 0;
    for (uint32_t slot = 8; slot < 0x20; slot += 8) {
        uint32_t count = (*GPTR(uint32_t, stats + slot + 4) >> 12) & 0xFFFu;
        gaddr entry = *GPTR(gaddr, stats + slot);
        for (uint32_t i = 0; i < count; ++i, entry += 8)
            total += *GPTR(int32_t, entry + 4);
    }
    return total;
}

/* 0x800EDF58 Finish an asynchronous FSYS request and wake its waiting handle. */
void fsys_800edf58(gaddr request)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr handle = *GPTR(gaddr, request + 0x20);
    uint32_t status = *GPTR(uint32_t, request + 0x24);
    *GPTR(uint32_t, handle + 0x14) = status;
    guest_call1(0x800E83D0u, request);
    guest_call1(0x800E7E14u, handle);
}

/* 0x800EDF90 Publish a request status, then defer or complete its callback. */
void fsys_800edf90(uint32_t status, gaddr request)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    guest_call1(0x800C9270u, request + 0x40);
    uint32_t previous = *GPTR(uint32_t, request + 0x24);
    *GPTR(uint32_t, request + 0x24) = status;

    if ((status & 0xFFu) != 0 || previous != 5u) {
        *GPTR(gaddr, request + 0x1C) = 0x800EDF58u;
        if (guest_call1(0x800E92D4u, request) == 0)
            return;
    }
    fsys_800edf58(request);
}

/* 0x800EE004 Update a request's completion percentage and delay its callback. */
void fsys_800ee004(gaddr request)
{
    gaddr handle = *GPTR(gaddr, request + 0x20);
    gaddr stats = *GPTR(gaddr, handle + 0x2C);
    int32_t progress = *GPTR(int32_t, stats + 0x390);
    int32_t percent = 0;

    if (progress != 0) {
        int32_t numerator = (int32_t)((uint32_t)*GPTR(int32_t, stats + 0x100) * 100u);
        /* The target explicitly traps for INT32_MIN / -1.  Preserve that
         * terminal case without invoking undefined behavior in host C. */
        if (progress == -1 && numerator == INT32_MIN)
            __builtin_trap();
        percent = numerator / progress;
        if (percent > 99)
            percent = 99;
    }

    *GPTR(int32_t, handle + 0x18) = percent;
    *GPTR(uint32_t, request + 0x50) = 5000u;
    guest_call1(0x800C918Cu, request + 0x40);
}

/* 0x800EE510 Complete a seek, retaining the original sector alignment rules. */
void fsys_800ee510(gaddr request)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr handle = guest_call1(0x800E7FFCu, *GPTR(uint32_t, request + 0x0C));
    if ((*GPTR(uint32_t, handle + 0x10) & 5u) != 0) {
        *GPTR(uint32_t, request + 0x14) = 0x3012u;
        guest_call2(0x800E9AECu, handle + 0x24, request);
        guest_call1(0x800E7E14u, request);
        return;
    }

    uint32_t mode = *GPTR(uint32_t, request + 0x64);
    uint32_t offset = *GPTR(uint32_t, request + 0x60);
    uint32_t position = offset;
    int valid_mode = 1;

    if (mode == 1u) {
        position = *GPTR(uint32_t, handle + 4) * 0x200u
                 + *GPTR(uint32_t, handle + 8) + offset;
    } else if (mode == 2u) {
        position = *GPTR(uint32_t, handle + 0x0C) + offset;
    } else if (mode != 0u) {
        *GPTR(uint32_t, request + 0x14) = 0x3001u;
        valid_mode = 0;
    }

    if (valid_mode) {
        uint32_t size = *GPTR(uint32_t, handle + 0x0C);
        uint32_t status = 0x500u;
        if ((position < size && (position & 0x1FFu) != 0) || size < position) {
            status = 0x409u;
        } else {
            int32_t sector_position = (int32_t)position;
            if (sector_position < 0)
                sector_position = (int32_t)(position + 0x1FFu);
            *GPTR(int32_t, handle + 4) = sector_position >> 9;
            *GPTR(uint32_t, handle + 8) = position & 0x1FFu;
        }
        *GPTR(uint32_t, request + 0x14) = status;
        *GPTR(uint32_t, request + 0x18) = *GPTR(uint32_t, handle + 4) * 0x200u
                                             + *GPTR(uint32_t, handle + 8);
    }

    guest_call2(0x800E9AECu, handle + 0x24, request);
    guest_call1(0x800E7E14u, request);
}

/* 0x800EE63C Submit an asynchronous seek at the requested offset and origin. */
uint32_t fsys_lseek(gaddr request, uint32_t offset, uint32_t origin)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (request == 0)
        return 0x3001u;

    *GPTR(uint32_t, request + 0x60) = offset;
    *GPTR(uint32_t, request + 0x64) = origin;
    gaddr handle = guest_call1(0x800E7FFCu, *GPTR(uint32_t, request + 0x0C));
    return guest_call3(0x800E99DCu, handle + 0x24, 0x800EE510u, request);
}

/* 0x800EFDF0 Release an FSYS queue slot and return its saved buffer. */
void fsys_800efdf0(gaddr request)
{
    GVAR(uint32_t, 0x80214510u) -= 1u;
    guest_call2(0x800E8360u, request, 0x80214508u);
}

/* 0x800EFBB0 Build the queued directory-search request and submit it.  The
 * explicit register-shaped arguments preserve the original O32 call frame:
 * a1 is unused and the final two values arrive in stack slots. */
void fsys_800efbb0(gaddr request, uint32_t unused_a1, uint32_t output,
                   uint32_t length, uint32_t search_mode, uint32_t flags)
{
    (void)unused_a1;
    gaddr old_record = *GPTR(gaddr, request + 0x28);
    gaddr handle = *GPTR(gaddr, old_record + 0x14);
    *GPTR(uint32_t, request + 0x64) = search_mode;
    *GPTR(uint32_t, request + 0x54) = output;
    *GPTR(uint32_t, request + 0x60) = length;
    *GPTR(gaddr, request + 0x28) = handle;
    guest_call3(0x800E99DCu, handle + 0xD4u, 0x800EFAF8u, request);
    (void)flags;
}

/* 0x800EF8DC Finish a directory close after resolving its descriptor. */
void fsys_800ef8dc(gaddr request)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr handle = guest_call1(0x800E7FFCu, *GPTR(uint32_t, request + 0x0C));
    if (handle != 0) {
        guest_call2(0x800EC04Cu, handle, 0xFFFFFFFBu);
        *GPTR(uint32_t, request + 0x14) = 0x500u;
    }
    guest_call2(0x800E9AECu, handle + 0x24u, request);
    guest_call1(0x800E7E14u, request);
}

/* 0x800EF940 Count a directory's entries while its handle flags are locked,
 * then queue the close callback. */
uint32_t fsys_800ef940(gaddr request)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr handle = guest_call1(0x800E7FFCu, *GPTR(uint32_t, request + 0x0C));
    uint32_t lock = guest_call1(0x800111C8u, 0x7F00u);
    gaddr entry = *GPTR(gaddr, handle + 0x28);
    uint32_t count = 0;

    *GPTR(uint32_t, handle + 0x10) |= 4u;
    while (entry != 0) {
        ++count;
        entry = *GPTR(gaddr, entry);
    }
    if (*GPTR(uint32_t, handle + 0x24) != 0)
        ++count;
    guest_call1(0x800111C8u, lock);
    *GPTR(uint32_t, request + 0x18) = count;
    return guest_call3(0x800E99DCu, handle + 0x24u, 0x800EF8DCu, request);
}

/* 0x800EFAF8 Fill the directory-search result block and wake its waiter. */
void fsys_800efaf8(gaddr request)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr handle = *GPTR(gaddr, request + 0x28);
    gaddr output = *GPTR(gaddr, request + 0x54);
    int32_t count = *GPTR(int32_t, handle + 0x390);
    gaddr entry = *GPTR(gaddr, handle + 0x37C);
    uint32_t flagged = 0;

    *GPTR(uint32_t, output) = 0x200u;
    *GPTR(uint32_t, output + 4) = *GPTR(uint32_t, handle + 0xF8);
    *GPTR(uint32_t, output + 8) = *GPTR(uint32_t, handle + 0x384);
    *GPTR(uint32_t, output + 0x20) = (uint32_t)count;
    for (int32_t i = 0; i < count; ++i, entry += 12u) {
        if ((*GPTR(uint32_t, entry) & 0x80000000u) != 0)
            ++flagged;
    }
    *GPTR(uint32_t, output + 0x3C) = 0x80000007u;
    *GPTR(uint32_t, output + 0x24) = flagged;
    *GPTR(uint32_t, request + 0x18) = 0xA4u;
    *GPTR(uint32_t, request + 0x14) = 0x500u;
    guest_call2(0x800E9AECu, handle + 0xD4u, request);
    guest_call1(0x800E7E14u, request);
}

/* 0x800EE41C Submit a synchronous mount request and poll its completion.  The
 * small output record is guest scratch because it is passed to guest code. */
uint32_t fsys_800ee41c(uint32_t arg0, uint32_t arg1, gaddr progress_callback)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t ioq = guest_call1(0x800E8288u, 0);
    gaddr output = gdl_guest_alloca(0x58u);
    gdl_guest_regs regs = {0};
    uint32_t result, previous_progress = 0;

    regs.a[0] = ioq;
    regs.a[1] = arg0;
    regs.a[2] = arg1;
    regs.a[3] = output;
    regs.stack[0] = 0x3Cu;
    regs.stack_words = 1;
    gdl_guest_call(0x800EE224u, &regs);
    result = regs.v0;

    while (result == 0) {
        uint32_t progress = *GPTR(uint32_t, ioq + 0x18);
        if (progress_callback != 0)
            guest_call1(progress_callback, progress);
        result = *GPTR(uint32_t, ioq + 0x14);
        if (previous_progress != progress) {
            gdl_hw_write8(0xA4207000u, 0);
            previous_progress = progress;
        }
    }
    guest_call1(0x800E83D0u, ioq);
    return result;
}

/* 0x800EE4D8 Forward the caller's three register arguments to the sync mount. */
uint32_t fsys_800ee4d8(uint32_t arg0, uint32_t arg1, gaddr callback)
{
    return fsys_800ee41c(arg0, arg1, callback);
}

/* 0x800EE4F4 The convenience entry disables progress notifications. */
uint32_t fsys_800ee4f4(uint32_t arg0, uint32_t arg1)
{
    return fsys_800ee41c(arg0, arg1, 0);
}

/* 0x800F02D4 Run the directory transfer until QIO reports end-of-directory,
 * a hard error, or the target's interrupt/abort mask asks the caller to stop. */
uint32_t fsys_800f02d4(gaddr input, gaddr request)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    int32_t total = 0;
    *GPTR(uint32_t, request + 0x24) = 0;

    for (;;) {
        uint32_t irq = guest_call1(0x800E7DD4u, 0);
        if ((irq & 0x600000u) != 0)
            return 1;

        uint32_t frames_before = guest_call1(0x800CAF68u, 0x49u);
        uint32_t bytes_before = guest_call1(0x800CAF68u, 0x48u);
        uint32_t status = guest_call3(0x800EA48Cu, input,
                                      *GPTR(gaddr, request + 0x0C),
                                      *GPTR(uint32_t, request + 0x10));
        uint32_t frames_after = guest_call1(0x800CAF68u, 0x49u);
        uint32_t bytes_after = guest_call1(0x800CAF68u, 0x48u);

        if (frames_before != frames_after)
            *GPTR(uint32_t, request + 0x40) += 1u;
        if (bytes_before != bytes_after) {
            uint32_t bytes_final = guest_call1(0x800CAF68u, 0x48u);
            *GPTR(uint32_t, request + 0x3C) += bytes_final - bytes_before;
        }

        if ((status & 0xFFu) != 0) {
            if (status == 0x300Cu) {
                *GPTR(int32_t, request + 0x20) = (int32_t)total;
                return 0;
            }
            guest_call3(0x800F1DDCu, status,
                        *GPTR(gaddr, request + 0x0C),
                        *GPTR(uint32_t, request + 0x10));
            int32_t ticks = GVAR(int32_t, 0x8021D31Cu);
            guest_call4(0x800DF8A8u, UINT32_MAX,
                        (uint32_t)(ticks / 3 + 4),
                        *GPTR(gaddr, request + 0x0C), 0x1800u);
            *GPTR(uint32_t, request + 0x18) += 1u;
            return 2;
        }

        uint32_t bytes = *GPTR(uint32_t, input + 0x18);
        *GPTR(uint32_t, request + 0x24) += bytes;
        if (*GPTR(uint32_t, request + 0x2C) == 0)
            continue;

        gaddr data = *GPTR(gaddr, request + 0x0C);
        uint32_t tail = bytes & 3u;
        if (tail != 0) {
            gaddr pad = data + bytes;
            if (tail == 1u) {
                *GPTR(uint8_t, pad) = 0;
                *GPTR(uint8_t, pad + 1u) = 0;
                *GPTR(uint8_t, pad + 2u) = 0;
            } else if (tail == 2u) {
                *GPTR(uint8_t, pad) = 0;
                *GPTR(uint8_t, pad + 1u) = 0;
            } else {
                *GPTR(uint8_t, pad) = 0;
            }
        }
        for (uint32_t offset = 0; offset < bytes; offset += 4u)
            total += *GPTR(uint32_t, data + offset);
    }
}

/* 0x800EF834 Complete an asynchronous operation after its QIO callback. */
void fsys_800ef834(gaddr request)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr handle = guest_call1(0x800E7FFCu, *GPTR(uint32_t, request + 0x0C));
    gaddr owner = *GPTR(gaddr, request + 0x20);
    uint32_t status = *GPTR(uint32_t, request + 0x14);

    *GPTR(uint32_t, owner + 0x18) = *GPTR(uint32_t, request + 0x18);
    guest_call1(0x800E83D0u, request);
    gaddr file = guest_call1(0x800EBAD4u, owner);
    if (file != 0)
        guest_call2(0x800EBCACu, file, *GPTR(uint32_t, owner + 0x0C));

    *GPTR(uint32_t, handle + 0x1C) = 0;
    *GPTR(uint32_t, handle + 0x18) = 0;
    guest_call1(0x800E8480u, handle);
    *GPTR(uint32_t, owner + 0x0C) = UINT32_MAX;
    *GPTR(uint32_t, owner + 0x14) = ((status & 0xFFu) != 0) ? status : 0x500u;
    guest_call1(0x800E7E14u, owner);
}

/* 0x800EFFE0 Finish a failed file operation and clear its request counters. */
uint32_t fsys_800effe0(gaddr file, gaddr request)
{
    *GPTR(uint32_t, request + 0x7C) = 0;
    *GPTR(uint32_t, request + 0x80) = 0;
    *GPTR(uint32_t, file + 0x14) = 0x500u;
    guest_call1(0x800E7E14u, file);
    return 0;
}

/* 0x800F0010 Finish a failed directory operation and release its queue slot. */
uint32_t fsys_800f0010(gaddr operation, gaddr request)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    fsys_800efdf0(request);
    *GPTR(uint32_t, operation + 0x14) = 0x500u;
    guest_call1(0x800E7E14u, operation);
    return 0;
}

/* 0x800F0088 Initialise the three file-handle subrecords in a 0x20C-byte block. */
void fsys_800f0088(gaddr file)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    if (file == 0)
        return;

    memset(GPTR(void, file), 0, 0x20C);
    gaddr subrecord = file + 0x24;
    for (uint32_t i = 0, offset = 8; i < 3; ++i, offset += 8, subrecord += 0xA0) {
        *GPTR(gaddr, file + offset) = subrecord;
        *GPTR(uint32_t, file + offset + 4) = (*GPTR(uint32_t, file + offset + 4) & 0xFFFFF000u) | 0x14u;
    }
}

#define FSYS_MAX_OPEN_FLAGS 0x80158E40u
#define FSYS_MAX_OPEN_COUNT 0x80213D9Cu
#define FSYS_MAX_OPEN_ARRAY 0x80213D98u

static uint32_t fsys_max_open_call1(gaddr function, uint32_t a0)
{
    return gdl_call_i4(function, a0, 0, 0, 0);
}

static uint32_t fsys_max_open_call2(gaddr function, uint32_t a0, uint32_t a1)
{
    return gdl_call_i4(function, a0, a1, 0, 0);
}

static uint32_t fsys_max_open_call3(gaddr function, uint32_t a0, uint32_t a1,
                                    uint32_t a2)
{
    return gdl_call_i4(function, a0, a1, a2, 0);
}

/* 0x800F00F4: wait for volume transitions, allocate the optional file table,
 * initialize its records and publish the FSYS volume root. */
void fsys_FsysMaxOpen_00f4(void)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    while ((*GPTR(uint32_t, FSYS_MAX_OPEN_FLAGS) & 1u) != 0u)
        (void)fsys_max_open_call1(0x800DD9B4u, 0u);

    if (*GPTR(uint32_t, FSYS_MAX_OPEN_ARRAY) == 0u) {
        *GPTR(uint32_t, FSYS_MAX_OPEN_COUNT) = 0u;
        (void)fsys_max_open_call2(0x800CA394u, 0x8014D1D4u, 0u);
        uint32_t records = fsys_max_open_call3(
            0x80117C38u, *GPTR(uint32_t, 0x8021D2ACu), 0x8300u, 1u);
        *GPTR(uint32_t, FSYS_MAX_OPEN_ARRAY) = records;
        if (records != 0u)
            *GPTR(uint32_t, FSYS_MAX_OPEN_COUNT) = 0x40u;
    }

    int32_t count = (int32_t)*GPTR(uint32_t, FSYS_MAX_OPEN_COUNT);
    for (int32_t i = 0; i < count; ++i)
        fsys_800f0088(*GPTR(uint32_t, FSYS_MAX_OPEN_ARRAY) +
                      (uint32_t)i * 0x20Cu);

    *GPTR(uint32_t, 0x80213ACCu) = 0x564F4C4Du;
    *GPTR(uint32_t, 0x80213AC8u) = 0x80213A00u;
    *GPTR(uint32_t, 0x802140C0u) = 0x802140E0u;
    fsys_800f0088(0x80213EB0u);
    (void)fsys_max_open_call1(0x800E80A0u, 0x8014D1B8u);

    while ((*GPTR(uint32_t, FSYS_MAX_OPEN_FLAGS) & 2u) != 0u)
        (void)fsys_max_open_call1(0x800DD9B4u, 0u);
}

/* 0x800F0290 Select the two-word directory record whose key matches id. */
void fsys_800f0290(uint32_t id, gaddr directory)
{
    gaddr entry = *GPTR(gaddr, directory + 0x28);
    *GPTR(uint32_t, directory + 0x2C) = 0;

    int32_t count = *GPTR(int32_t, directory + 0x34);
    for (int32_t i = 0; entry != 0 && i < count; ++i, entry += 8) {
        if (*GPTR(uint32_t, entry) == id) {
            *GPTR(gaddr, directory + 0x2C) = entry;
            return;
        }
    }
}
