/* Readable C for the eight file utility functions at 0x800F1DDC..0x800F2A0C.
 * Guest strings and the small stack records stay in guest RAM; operating-system
 * and display routines remain original guest calls. */
#include "fsys/file_utils.h"
#include "engine/gdl_engine.h"

#define W32(a) GVAR(uint32_t, (a))
#define I32(a) GVAR(int32_t, (a))
#define B8(a)  GVAR(uint8_t, (a))

static uint32_t call4(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    return gdl_call_i4(fn, a0, a1, a2, a3);
}

static uint32_t call1(gaddr fn, uint32_t a0)
{
    return call4(fn, a0, 0, 0, 0);
}

static void video_wait_forever(void)
{
    for (;;) call1(0x800DD944u, 0);
}

static int32_t half_video_width(void)
{
    return I32(0x8021D31Cu) / 2;
}

/* 0x800F1DDC  Formats the low-word QIO status into a bounded error string. */
uint64_t qio_errmsg(uint32_t status, gaddr out, int32_t capacity)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);
    uint32_t code, group, error_code, suffix_index;
    int32_t remaining;
    uint32_t copied;

    if (capacity != 0) {
        if (out == 0) {
            gdl_guest_frame_release();
            return 0;
        }
        B8(out + (uint32_t)capacity - 1u) = 0;
        capacity--;
        code = status & 0xFFFFu;
        group = code >> 10;
        error_code = code & 0xFCFFu;

        if (group >= 1 && group <= 17) {
            call4(0x8011C1F0u, out, W32(0x8014EF4Cu + group * 4u), (uint32_t)capacity, 0);
        } else {
            uint32_t known = 0;
            if (group == 0) {
                known = call1(0x8011BE3Cu, error_code);
                if (known != 0 && call1(0x8011C110u, known) != 0) {
                    uint64_t formatted = call4(0x80114DB8u, out, (uint32_t)capacity, 0x8014F050u, known);
                    gdl_guest_frame_release();
                    return formatted;
                }
            }
            W32(out) = W32(0x8014F060u);
        }

        suffix_index = (code >> 8) & 3u;
        copied = call1(0x8011C110u, out);
        remaining = capacity - (int32_t)copied;
        if (remaining > 0) {
            gaddr suffix = W32(0x8014F014u + suffix_index * 4u);
            call4(0x8011C1F0u, out + copied, suffix, (uint32_t)remaining, 0);
            copied = call1(0x8011C110u, out + copied);
            remaining -= (int32_t)copied;
            if (remaining > 0) {
                uint32_t i = 0;
                gaddr entry = 0x8014D500u;
                if (error_code != 0) {
                    do {
                        if (error_code == W32(entry)) {
                            call4(0x8011C1F0u, out + call1(0x8011C110u, out), W32(entry + 4), (uint32_t)remaining, 0);
                            goto finish;
                        }
                        entry += 8;
                        i++;
                    } while (i < 200);
                }
                call4(0x80114DB8u, out + call1(0x8011C110u, out), (uint32_t)remaining, 0x8014F064u, error_code);
            }
        }
    }

finish:
    {
        uint64_t result = out != 0 ? call1(0x8011C110u, out) : 0;
        gdl_guest_frame_release();
        return result;
    }
}

/* 0x800F1FE0  Runs the one-time /d0 mount check and leaves the error screen up on failure. */
uint64_t GameInit_helper_1fe0(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xB8u);
    if (W32(0x80214518u) == 0) {
        uint32_t ioq, result, previous_bytes = 0;
        gaddr mount_record = frame + 0x18u;
        gaddr error_text = frame + 0x58u;

        W32(0x80214518u) = 1;
        call1(0x800F5688u, 0);
        ioq = call1(0x800E8288u, 0);
        {   /* mount: the fifth argument, the timeout 0x3C, is a stack word at sp+0x10 (0x800F2030 li v0,0x3C;
             * 0x800F2038 sw v0,0x10(sp)).  Without it the mount reports QIO error 0x3001 (found by r1_lockstep). */
            gdl_guest_regs regs = {0};
            regs.a[0] = ioq; regs.a[1] = 0x8014F080u; regs.a[2] = 0x8014F088u; regs.a[3] = mount_record;
            regs.stack[0] = 0x3Cu;
            regs.stack_words = 1;
            gdl_guest_call(0x800EE224u, &regs);
            result = regs.v0;
        }
        while (result == 0) {
            uint32_t bytes = W32(ioq + 0x18u);
            if (bytes != previous_bytes) {
                gdl_hw_write8(0xA4207000u, 0);
                previous_bytes = bytes;
            }
            result = W32(ioq + 0x14u);
            if (result == 0) gdl_guest_idle();   /* the status word is set by the disk interrupt */
        }
        call1(0x800E83D0u, ioq);
        if ((result & 0xFFu) != 0 && result != 0x810u) {
            int32_t row;
            qio_errmsg(result, error_text, 0x50);
            row = half_video_width() - 2;
            do {
                call4(0x800DF334u, 0, (uint32_t)row, W32(0x8021D324u), 0);
                row++;
            } while (row < half_video_width() + 4);
            call1(0x800DE48Cu, 0);
            call1(0x800DD808u, 7);
            call4(0x800DF8A8u, 0xFFFFFFFFu, (uint32_t)half_video_width(), 0x8014F08Cu, 0x1C00u);
            call4(0x800DF8A8u, 0xFFFFFFFFu, (uint32_t)(half_video_width() + 2), error_text, 0x1800u);
            video_wait_forever();
        }
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x800F2178  Displays a file read error and waits for the operator. */
void file_utils_ErrorReadingFile_2178(gaddr headline, gaddr filename, uint32_t status)
{
    gaddr frame = gdl_guest_frame(0x70u);
    gaddr error_text = frame + 0x10u;
    int32_t row;

    qio_errmsg(status, error_text, 0x50);
    call1(0x800DD808u, 7);
    row = half_video_width();
    call4(0x800DF8A8u, 1, (uint32_t)row, headline, 0x1C00u);
    call4(0x800DF4D4u, 0x8014F0A8u, 0x1C00u, 0, 0);
    call4(0x800DF4D4u, filename, 0x800u, 0, 0);
    call4(0x800DF8A8u, 1, (uint32_t)(row + 2), error_text, 0x1800u);
    video_wait_forever();
}

/* 0x800F221C  Allocates and fills a guest pathname, then opens it on the supplied IOQ. */
gaddr open_file(gaddr directory, gaddr name, gaddr ioq, gaddr record, uint32_t record_flags)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    (void)gdl_guest_frame(0x30u);
    uint32_t colon = call4(0x8011BD6Cu, directory, 0x3Au, 0, 0);
    uint32_t directory_len, name_len, path;
    gaddr dir = directory;
    gaddr dst;

    if (colon != 0) dir = colon + 1u;
    directory_len = call1(0x8011C110u, dir);
    name_len = call1(0x8011C110u, name);
    path = call4(0x800CE120u, W32(0x8021D2ACu), directory_len + name_len + 6u, 0, 0);
    if (path == 0) {
        int32_t row = half_video_width();
        call1(0x800DD808u, 7);
        call4(0x800DF8A8u, 1, (uint32_t)row, 0x8014F0C0u, 0x1C00u);
        call4(0x800DF4D4u, 0x8014F0CCu, 0x1800u, 0, 0);
        call4(0x800DF8A8u, 1, (uint32_t)(row + 2), 0x8014F088u, 0x800u);
        call4(0x800DF4D4u, dir, 0x800u, 0, 0);
        call4(0x800DF4D4u, 0x8014F0F8u, 0x800u, 0, 0);
        call4(0x800DF4D4u, name, 0x800u, 0, 0);
        video_wait_forever();
    }

    W32(path) = W32(0x8014F088u);
    dst = path + 3u;
    if (*GPTR(uint8_t, dir) != '/') {
        B8(dst) = '/';
        dst++;
    }
    call4(0x8011BE04u, dst, dir, 0, 0);
    dst += call1(0x8011C110u, dir);
    if (*GPTR(uint8_t, name) != '/') {
        B8(dst) = '/';
        dst++;
    }
    call4(0x8011BE04u, dst, name, 0, 0);

    W32(record) = path;
    W32(record + 8u) = 0;
    W32(record + 4u) = record_flags;
    if (call4(0x800E90F8u, ioq, record, 0, 0) == 0) {
        uint32_t status;
        do { status = W32(ioq + 0x14u); if (status == 0) gdl_guest_idle(); } while (status == 0);
    }
    if ((W32(ioq + 0x14u) & 0xFFu) != 0)
        file_utils_ErrorReadingFile_2178(0x8014F0FCu, path, W32(ioq + 0x14u));
    gdl_guest_frame_release();
    return path;
}

/* 0x800F2418  Shows the buffer-size error screen when a file exceeds the caller's limit. */
void file_utils_BufferTooSmall_2418(uint32_t actual, uint32_t requested, gaddr headline, gaddr filename)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);
    int32_t row;
    if (actual <= requested) {
        gdl_guest_frame_release();
        return;
    }
    call1(0x800DD808u, 7);
    row = half_video_width();
    call4(0x800DF8A8u, 1, (uint32_t)row, headline, 0x1C00u);
    call4(0x800DF8A8u, 1, (uint32_t)row, 0x8014F104u, 0x1C00u);
    call4(0x800DF4D4u, filename, 0x800u, 0, 0);
    call4(0x800DF8A8u, 1, (uint32_t)(row + 2), 0x8014F11Cu, 0x1C00u);
    call4(0x800DF6FCu, requested, 9, 1, 0x800u);
    call4(0x800DF4D4u, 0x8014F128u, 0x1C00u, 0, 0);
    call4(0x800DF6FCu, actual, 9, 1, 0x800u);
    video_wait_forever();
}

/* 0x800F2530  Reads a whole file or the requested aligned prefix and returns the transferred byte count. */
uint32_t file_utils_Rdfile_2530(gaddr directory, gaddr name, uint32_t requested, gaddr destination)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x78u);
    gaddr record = frame + 0x18u;
    uint32_t ioq = call1(0x800E8288u, 0), status, bytes, previous_bytes = 0;
    gaddr path;

    W32(ioq + 0x10u) = 5000000u;
    path = open_file(directory, name, ioq, record, 0);
    if ((requested & 0xFFFFFE00u) != 0) {
        file_utils_BufferTooSmall_2418(W32(record + 0x14u), requested & 0xFFFFFE00u, 0x8014F0FCu, path);
    }
    status = call4(0x800E8A1Cu, ioq, destination, W32(record + 0x14u), 0);
    while (status == 0) {
        status = W32(ioq + 0x14u);
        bytes = W32(ioq + 0x18u);
        if (bytes != previous_bytes) {
            gdl_hw_write8(0xA4207000u, 0);
            previous_bytes = bytes;
        }
        if (status == 0) gdl_guest_idle();
    }
    bytes = W32(ioq + 0x18u);
    if ((status & 0xFFu) != 0 && status != 0x300Cu) file_utils_ErrorReadingFile_2178(0x8014F0FCu, path, status);
    status = call1(0x800E92D4u, ioq);
    while (status == 0) { status = W32(ioq + 0x14u); if (status == 0) gdl_guest_idle(); }
    if ((status & 0xFFu) != 0) file_utils_ErrorReadingFile_2178(0x8014F0FCu, path, status);
    call1(0x800E83D0u, ioq);
    call4(0x800CE160u, W32(0x8021D2ACu), path, 0, 0);
    gdl_guest_frame_release();
    return bytes;
}

/* 0x800F2698  Writes a file and waits for both the write and close operations. */
void file_utils_Wrfile_2698(gaddr directory, gaddr name, gaddr source, uint32_t length)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x70u);
    gaddr record = frame + 0x18u;
    uint32_t ioq = call1(0x800E8288u, 0), status, previous_bytes = 0;
    gaddr path;

    W32(ioq + 0x10u) = 5000000u;
    path = open_file(directory, name, ioq, record, 1);
    status = call4(0x800E8BB4u, ioq, length, source, 0);
    if (status == 0) {
        do {
            uint32_t bytes = W32(ioq + 0x18u);
            if (bytes != previous_bytes) {
                previous_bytes = bytes;
                gdl_hw_write8(0xA4207000u, 0);
            }
            status = W32(ioq + 0x14u); if (status == 0) gdl_guest_idle();
        } while (status == 0);
    }
    if ((status & 0xFFu) != 0) file_utils_ErrorReadingFile_2178(0x8014F134u, path, status);
    status = call1(0x800E92D4u, ioq);
    if (status == 0) do { status = W32(ioq + 0x14u); if (status == 0) gdl_guest_idle(); } while (status == 0);
    call1(0x800E83D0u, ioq);
    call4(0x800CE160u, W32(0x8021D2ACu), path, 0, 0);
    gdl_guest_frame_release();
}

/* 0x800F27A4  Reads from a sector-aligned file offset, bounded by the rounded file remainder. */
uint32_t file_utils_RdfileSeekTo_27a4(gaddr directory, gaddr name, uint32_t offset, uint32_t length, gaddr destination)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x80u);
    gaddr record = frame + 0x18u;
    uint32_t ioq = call1(0x800E8288u, 0), status, bytes = 0, previous_bytes = 0;
    gaddr path;

    W32(ioq + 0x10u) = 5000000u;
    path = open_file(directory, name, ioq, record, 0);
    if ((offset & 0x1FFu) != 0) {
        /* Original 0x800F2178 loops at 0x800F220C/2214, so 0x800F28E8 cannot execute after this call. */
        int32_t row = half_video_width();
        call1(0x800DD808u, 7);
        call4(0x800DF8A8u, 1, (uint32_t)row, 0x8014F13Cu, 0x1C00u);
        call4(0x800DF6FCu, offset, 9, 1, 0x1000u);
        call4(0x800DF8A8u, 1, (uint32_t)(row + 1), 0x8014F168u, 0x1C00u);
        call4(0x800DF4D4u, path, 0x800u, 0, 0);
        video_wait_forever();
    }

    length &= 0xFFFFFE00u;
    status = call4(0x800E9418u, ioq, offset, 0, 0);
    while (status == 0) { status = W32(ioq + 0x14u); if (status == 0) gdl_guest_idle(); }
    if ((status & 0xFFu) == 0) {
        uint32_t file_size = W32(record + 0x14u);
        if (offset < file_size) {
            if (file_size - offset < length) length = (file_size - offset + 0x1FFu) & 0xFFFFFE00u;
            status = call4(0x800E8A1Cu, ioq, destination, length, 0);
            while (status == 0) {
                uint32_t moved = W32(ioq + 0x18u);
                if (moved != previous_bytes) {
                    previous_bytes = moved;
                    gdl_hw_write8(0xA4207000u, 0);
                }
                status = W32(ioq + 0x14u); if (status == 0) gdl_guest_idle();
            }
            bytes = W32(ioq + 0x18u);
            if ((status & 0xFFu) != 0 && status != 0x300Cu) file_utils_ErrorReadingFile_2178(0x8014F180u, path, status);
        }
    } else {
        file_utils_ErrorReadingFile_2178(0x8014F180u, path, status);
    }
    status = call1(0x800E92D4u, ioq);
    while (status == 0) { status = W32(ioq + 0x14u); if (status == 0) gdl_guest_idle(); }
    if ((status & 0xFFu) != 0) file_utils_ErrorReadingFile_2178(0x8014F180u, path, status);
    call1(0x800E83D0u, ioq);
    call4(0x800CE160u, W32(0x8021D2ACu), path, 0, 0);
    gdl_guest_frame_release();
    return bytes;
}
