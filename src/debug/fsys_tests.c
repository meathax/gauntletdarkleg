/* File-system test (module fsys_tests, 0x800F04D8 .. 0x800F1DDC): the "press a key" prompt, the error counters of the check, the
 * recursive directory check, the mount screen and the FILESYSTEM CHECK itself.  The file-system driver (qio / fsys), the heap and
 * the text routines are other modules' guest code (bridged). */
#include "debug/fsys_tests.h"
#include "debug/selftest_menu.h"
#include "libc/gdl_libc.h"

#define I32(a) GVAR(int32_t, (a))
#define U32(a) GVAR(uint32_t, (a))
#define U8(a) GVAR(uint8_t, (a))

#define S_TO_CONTINUE 0x8014D1F4u    /* "To continue," */
#define S_RELEASE_BUTTON 0x8014D1E4u /* "Release button" */
#define S_PRESS_P1 0x8014B510u       /* "Press P1 START or TEST" */
#define S_TO_RETURN_TO_MENU 0x8014B578u /* "to return to menu" */
#define S_PRESS_P2 0x8014B4D0u       /* "Press P2 START or CREDIT" */
#define S_LABEL_UNCORRECTABLE 0x8014D204u /* "Uncorrectable disk errors:     " */
#define S_LABEL_CHECKSUM 0x8014D224u /* "File checksum errors:          " */
#define S_LABEL_CORRECTABLE 0x8014D244u /* "Correctable disk read errors:  " */
#define S_LABEL_ALTERNATES 0x8014D264u /* "Alternates used:               " */
#define S_LOADING_FS 0x8014D310u     /* "Loading filesystem" */
#define S_DOTS 0x8014D324u           /* " ... " */
#define S_PERCENT 0x8014D32Cu        /* "  %" */
#define S_FAILED_MOUNT 0x8014D330u   /* "Failed to mount filesystem." */
#define G_FSYS_STATE 0x802139F8u     /* u32: bit 0 = the disk is mounted and its time measured */
#define G_FSYS_TEXTPOS 0x80214514u   /* int32: saved text cursor of the mount screen */
#define FN_GET_IOQ 0x800E8288u       /* qio_getioq() */
#define FN_FREE_IOQ 0x800E83D0u      /* qio_freeioq(ioq) */
#define FN_FSYS_MOUNT 0x800EE224u    /* fsys_800ee224(ioq, devA, devB, buf, timeout) */
#define S_DOT 0x8014D284u            /* "." */
#define S_DOTDOT 0x8014D288u         /* ".." */
#define S_OUT_OF_IOQS 0x8014D28Cu    /* "Ran out of IOQ's" */
#define S_CHECKING_FMT 0x8014D2A0u   /* "Checking file %5d, copy %d of %d%s" */
#define S_CS_SUFFIX 0x8014D2C4u      /* " (CS):" */
#define S_NO_CS_SUFFIX 0x8014D2CCu   /* ":     " */
#define S_ELLIPSIS 0x8014D2D4u       /* "... " */
#define S_CHECKSUM_ERROR 0x8014D2DCu /* "Checksum error on file." */
#define S_EXPECTED 0x8014D2F4u       /* "expected" */
#define S_HEX_PREFIX 0x8014D300u     /* " 0x" */
#define S_COMPUTED 0x8014D304u       /* "computed" */
#define G_HEAP 0x8021D2ACu           /* gaddr: the heap of OsMallocR / OsFreeR */
#define FN_SNPRINTF 0x80114DB8u      /* snprintf(buf, size, fmt, ...) */
#define FN_QIO_OPEN 0x800EA018u      /* Qio_800ea018(ioq, request): open and wait */
#define FN_QIO_CLOSE 0x800E92D4u     /* Qio_800e92d4(ioq): close */
#define FN_QIO_OPENDIR 0x800EA7A4u   /* Qio_800ea7a4(ioq, &handle, path): open a directory */
#define FN_QIO_READDIR 0x800EA828u   /* Qio_800ea828(ioq, handle, &name): next directory entry */
#define FN_QIO_CLOSEDIR 0x800E98FCu  /* Qio_800e98fc(ioq, handle) */
#define FN_FSYS_CHECKSUM_ENTRY 0x800F0290u /* fsys_800f0290(id, rec): rec+0x2C = the checksum-file entry of the file id */
#define FN_FSYS_FILE_CHECKSUM 0x800F02D4u  /* fsys_800f02d4(ioq, rec): reads the open file, rec+0x20 = its checksum; 0 / 1 (exit) / 2 (error) */
#define S_NO_MEMORY_FOR_DIRS 0x8014D34Cu   /* "No memory for Directories" */
#define S_NOT_ENOUGH_MEMORY 0x8014D368u    /* "Not enough free memory to test filesystem" */
#define S_ERROR_OPENING 0x8014D394u        /* "Error opening " */
#define S_DISK_SPACE 0x8014D3A4u           /* "Disk space available:  " */
#define S_GB 0x8014D3BCu                   /* "GB" */
#define S_FS_OCCUPIES 0x8014D3C0u          /* "Filesystem occupies:   " */
#define S_FILES_USED 0x8014D3D8u           /* "Total files used:      " */
#define S_PASSES 0x8014D3F0u               /* "Passes completed:    " */
#define S_CHECKSUMS_PATH 0x8014D408u       /* "/diags/checksums" */
#define S_CHECKSUMS_EMPTY 0x8014D41Cu      /* "Checksum file is empty" */
#define S_CHECKSUMS_NO_MEMORY 0x8014D434u  /* "Not enough memory to hold checksum file." */
#define S_CHECKSUMS_READ_ERROR 0x8014D460u /* "Error reading checksum file." */
#define S_TOO_LITTLE_MEMORY 0x8014D480u    /* "Sorry, not enough free memory to run this test" */
#define S_CS_LEGEND 0x8014D4B0u            /* "(CS) = File's checksum is being computed and compared" */
#define S_FS_NOT_OK 0x8014D4E8u            /* "Filesystem is not OK" */
#define FN_FSYS_DIR_BATCH 0x800EFD18u      /* fsys_FsysDirBatch_fd18(): the directory cache (0 = no memory) */
#define FN_FSYS_DIR_BATCH_USE 0x800EFDF0u  /* fsys_800efdf0(batch) */
#define FN_QIO_OPEN_PATH 0x800E9F94u       /* Qio_800e9f94(ioq, path, mode): open and wait */
#define FN_FD2FILE 0x800E7FFCu             /* qio_fd2file(fd): the file of a descriptor */
#define FN_FSYS_STAT 0x800EB538u           /* Qio_800eb538(path, out): file-system status, +0x10 = free blocks */
#define FN_QIO_CLOSE_WAIT 0x800EA08Cu      /* Qio_800ea08c(ioq): close and wait */
#define FN_QIO_READ 0x800EA48Cu            /* Qio_800ea48c(ioq, buf, size): read and wait; ioq+0x18 = bytes read */
#define FN_QIO_DIR_CLOSE 0x800EA920u       /* Qio_800ea920(ioq, handle) */
#define FN_IDE_5688 0x800F5688u
#define FN_IDE_5EBC 0x800F5EBCu
#define FN_IDE_5EE0 0x800F5EE0u

/* 0x800F04D8  The prompt of the file test: "To continue, Press P1 START or TEST" (when the exit button is held: "to return to menu /
 * Release button"), then waits for a button (at most `timeout` ticks, 0 = for ever) and for its release.  Returns whether the
 * exit button was the one pressed. */
int32_t StFsysWaitKey(gaddr unused, uint32_t timeout)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    uint32_t held = SwitchBits(0), after;
    int32_t t0, line;
    gaddr l, r;

    (void)unused;
    if ((held & 0x600000) == 0) {
        l = S_TO_CONTINUE;
        r = S_PRESS_P1;
        line = I32(G_TEXT_ROWS) - 3;
    } else {
        TextClear(2, I32(G_TEXT_ROWS) - 3, I32(G_TEXT_COLS) - 4);
        TextClear(2, I32(G_TEXT_ROWS) - 2, I32(G_TEXT_COLS) - 4);
        l = S_TO_RETURN_TO_MENU;
        r = S_RELEASE_BUTTON;
        line = I32(G_TEXT_ROWS) - 2;
    }
    StPrompt(line, l, r, 0x8800);
    t0 = I32(G_ST_TICKS);
    SwitchBits(0x740000);
    while (held = SwitchBits(0), (held & 0x740000) == 0) {
        if (timeout != 0 && timeout < (uint32_t)(I32(G_ST_TICKS) - t0))
            goto done;
        TimeDelay(0);
    }
    while (after = SwitchBits(0), (after & 0x740000) != 0)
        TimeDelay(0);
done:
    TextClear(2, I32(G_TEXT_ROWS) - 3, I32(G_TEXT_COLS) - 4);
    TextClear(4, I32(G_TEXT_ROWS) / 3 + 4, I32(G_TEXT_COLS) - 6);
    TextClear(4, I32(G_TEXT_ROWS) / 3 + 5, I32(G_TEXT_COLS) - 6);
    TextClear(4, I32(G_TEXT_ROWS) / 3 + 6, I32(G_TEXT_COLS) - 6);
    TextClear(4, I32(G_TEXT_ROWS) / 3 + 7, I32(G_TEXT_COLS) - 6);
    return (held & 0x600000) != 0;
}

/* 0x800F06FC  The error counters of the file check: for each non-zero counter (+0x18 uncorrectable, +0x1C checksum, +0x3C
 * correctable, +0x40 alternates) its label (once: the flags at +0x38 remember it) and the count. */
void StFsysCounters(gaddr rec)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t x = (int32_t)((uint32_t)(I32(G_TEXT_COLS) - 0x25) >> 1);

    if (I32(rec + 0x18) != 0) {
        if ((U32(rec + 0x38) & 1) == 0) {
            TextAt(x, I32(G_TEXT_ROWS) / 3 + 0xC, S_LABEL_UNCORRECTABLE, 0);
            U32(rec + 0x38) |= 1;
        }
        TextDecAt(x + 0x1F, I32(G_TEXT_ROWS) / 3 + 0xC, U32(rec + 0x18), 4, 1, 0x1000);
    }
    if (I32(rec + 0x1C) != 0) {
        if ((U32(rec + 0x38) & 2) == 0) {
            TextAt(x, I32(G_TEXT_ROWS) / 3 + 0xB, S_LABEL_CHECKSUM, 0);
            U32(rec + 0x38) |= 2;
        }
        TextDecAt(x + 0x1F, I32(G_TEXT_ROWS) / 3 + 0xB, U32(rec + 0x1C), 4, 1, 0x1000);
    }
    if (I32(rec + 0x3C) != 0) {
        if ((U32(rec + 0x38) & 4) == 0) {
            TextAt(x, I32(G_TEXT_ROWS) / 3 + 0xD, S_LABEL_CORRECTABLE, 0);
            U32(rec + 0x38) |= 4;
        }
        TextDecAt(x + 0x1F, I32(G_TEXT_ROWS) / 3 + 0xD, U32(rec + 0x3C), 4, 1, 0x1800);
    }
    if (I32(rec + 0x40) != 0) {
        if ((U32(rec + 0x38) & 8) == 0) {
            TextAt(x, I32(G_TEXT_ROWS) / 3 + 0xE, S_LABEL_ALTERNATES, 0);
            U32(rec + 0x38) |= 8;
        }
        TextDecAt(x + 0x1F, I32(G_TEXT_ROWS) / 3 + 0xE, U32(rec + 0x40), 4, 1, 0x1800);
    }
}

/* 0x800F0A0C  Checks one directory of the file test (recursively): every entry except "." and ".." is opened ("/"-joined path in a
 * heap block), shown ("Checking file N, copy C of T"), read through for its checksum, which is compared with the checksum file's
 * entry; a directory is entered.  The record `rec` of the test: +0 the directory handle, +4 the directory's IOQ, +0xC/+0x10 message
 * buffer and size, +0x18 / +0x1C error counters, +0x20 the computed checksum, +0x2C the checksum file's entry, +0x44 the copy,
 * +0x48 the file count.  Returns 0 at the end of the directory, 1 when the exit button was pressed, 2 after an error that was shown,
 * or the status of a failed directory read. */
uint32_t StFsysCheckDir(gaddr rec, gaddr path)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xE8);
    gaddr name_out = frame + 0x20;  /* the directory read's entry name */
    gaddr req = frame + 0x28;       /* the open request: path, mode, file id (+8), copies (+0x1C), directory flag (+0x24) */
    gaddr text = frame + 0x68;      /* 0x50 bytes */
    gaddr dir_ioq = U32(rec + 4);
    uint32_t status, result;

    StPrompt(I32(G_TEXT_ROWS) - 2, S_TO_RETURN_TO_MENU, S_PRESS_P2, 0x8800);
    for (;;) {
        gaddr name, full, ioq;
        uint32_t len;

        if ((SwitchBits(0x600000) & 0x600000) != 0) {
            result = 1;
            break;
        }
        status = gdl_call_i4(FN_QIO_READDIR, dir_ioq, U32(rec), name_out, 0);
        if ((status & 0xFF) != 0) {
            if (status == 0x300C) { /* end of the directory */
                result = 0;
                break;
            }
            gdl_call_i4(FN_ERRMSG, status, U32(rec + 0xC), U32(rec + 0x10), 0);
            TextAt(-1, I32(G_TEXT_ROWS) / 3 + 4, U32(rec + 0xC), 0x1800);
            U32(rec + 0x18) += 1;
            result = status;
            break;
        }
        name = U32(name_out);
        if (gdl_strcmp(GPTR(char, name), GPTR(char, S_DOT)) == 0 || gdl_strcmp(GPTR(char, name), GPTR(char, S_DOTDOT)) == 0)
            continue;
        /* the full path (the allocation adds the read status, which is 0 in its low byte here) */
        full = gdl_call_i4(FN_ALLOC_800CE120, U32(G_HEAP), status + gdl_strlen(GPTR(char, path)) + 2, 0, 0);
        gdl_strcpy(GPTR(char, full), GPTR(char, path));
        len = gdl_strlen(GPTR(char, full));
        U8(full + len) = '/';
        gdl_strcpy(GPTR(char, full + len + 1), GPTR(char, U32(name_out)));
        ioq = gdl_call_i4(FN_GET_IOQ, 0, 0, 0, 0);
        if (ioq == 0) {
            TextAt(-1, I32(G_TEXT_ROWS) / 3 + 4, S_OUT_OF_IOQS, 0x1000);
            U32(rec + 0x18) += 1;
            result = 2;
            break;
        }
        U32(ioq + 0x10) = U32(dir_ioq + 0x10);
        U32(req + 0) = full;
        U32(req + 4) = 0x40000000u;
        U32(req + 8) = 0;
        U32(req + 0x1C) = U32(rec + 0x44);
        U32(rec + 0x48) += 1;
        status = gdl_call_i4(FN_QIO_OPEN, ioq, req, 0, 0);
        if ((status & 0xFF) != 0) {
            if (U32(rec + 0x44) != 0 && status == 0x1804) { /* a later copy that does not exist */
                gdl_call_i4(FN_FREE_IOQ, ioq, 0, 0, 0);
                gdl_call_i4(FN_FREE_800CE160, U32(G_HEAP), full, 0, 0);
                continue;
            }
            gdl_call_i4(FN_ERRMSG, status, U32(rec + 0xC), U32(rec + 0x10), 0);
            TextAt(-1, I32(G_TEXT_ROWS) / 3 + 4, U32(rec + 0xC), 0x1800);
            U32(rec + 0x18) += 1;
            result = 2;
            break;
        }
        gdl_call_i4(FN_FSYS_CHECKSUM_ENTRY, U32(req + 8), rec, 0, 0);
        {
            gdl_guest_regs r = { { text, 0x50, S_CHECKING_FMT, U32(rec + 0x48) - 1 } };

            r.stack[0] = U32(rec + 0x44) + 1;
            r.stack[1] = U32(req + 0x1C);
            r.stack[2] = U32(rec + 0x2C) != 0 ? S_CS_SUFFIX : S_NO_CS_SUFFIX;
            r.stack_words = 3;
            gdl_guest_call(FN_SNPRINTF, &r);
        }
        TextAt(4, I32(G_TEXT_ROWS) / 3, text, 0x1C00);
        TextClear(4, I32(G_TEXT_ROWS) / 3 + 2, I32(G_TEXT_COLS) - 5);
        len = gdl_strlen(GPTR(char, full));
        if (I32(G_TEXT_COLS) - 6 < (int32_t)len) { /* too long: "... " and the tail */
            TextAt(4, I32(G_TEXT_ROWS) / 3 + 2, S_ELLIPSIS, 0x1C00);
            TextCont(full + (len - (uint32_t)I32(G_TEXT_COLS)) - 2, 0x800);
        } else {
            TextAt(4, I32(G_TEXT_ROWS) / 3 + 2, full, 0x800);
        }
        TimeDelay(0);
        if (U32(req + 0x24) == 0) { /* a file: its checksum against the checksum file's */
            gaddr entry;

            result = gdl_call_i4(FN_FSYS_FILE_CHECKSUM, ioq, rec, 0, 0);
            if (result == 0 && (entry = U32(rec + 0x2C)) != 0 && U32(entry + 4) != U32(rec + 0x20)) {
                int32_t x = (int32_t)((uint32_t)(I32(G_TEXT_COLS) - 0x15) >> 1);

                TextAt(-1, I32(G_TEXT_ROWS) / 3 + 4, S_CHECKSUM_ERROR, 0x1800);
                TextAt(x, I32(G_TEXT_ROWS) / 3 + 5, S_EXPECTED, 0x1800);
                TextCont(S_HEX_PREFIX, 0x800);
                TextHex(U32(entry + 4), 8, 0, 0x800);
                TextAt(x, I32(G_TEXT_ROWS) / 3 + 6, S_COMPUTED, 0x1800);
                TextCont(S_HEX_PREFIX, 0x1000);
                TextHex(U32(rec + 0x20), 8, 0, 0x1000);
                U32(rec + 0x1C) += 1;
                result = 2;
            }
            gdl_call_i4(FN_QIO_CLOSE, ioq, 0, 0, 0);
        } else { /* a directory: read through as well, then entered */
            result = gdl_call_i4(FN_FSYS_FILE_CHECKSUM, ioq, rec, 0, 0);
            gdl_call_i4(FN_QIO_CLOSE, ioq, 0, 0, 0);
            if (result == 0) {
                uint32_t handle = U32(rec);

                status = gdl_call_i4(FN_QIO_OPENDIR, ioq, rec, full, 0);
                if ((status & 0xFF) != 0) {
                    U32(rec) = handle;
                    gdl_call_i4(FN_ERRMSG, status, U32(rec + 0xC), U32(rec + 0x10), 0);
                    TextAt(-1, I32(G_TEXT_ROWS) / 3 + 4, U32(rec + 0xC), 0x1800);
                    U32(rec + 0x18) += 1;
                    result = 2;
                } else {
                    result = StFsysCheckDir(rec, full);
                    gdl_call_i4(FN_QIO_CLOSEDIR, ioq, U32(rec), 0, 0);
                    U32(rec) = handle;
                }
            }
        }
        gdl_call_i4(FN_FREE_IOQ, ioq, 0, 0, 0);
        if (full != 0)
            gdl_call_i4(FN_FREE_800CE160, U32(G_HEAP), full, 0, 0);
        if (result == 1)
            break;
        StFsysCounters(rec);
        if (result == 2)
            StFsysWaitKey(rec, 300);
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800F1018  Mounts the disk for the file test: names the devices "/rd0" and "/d0" in the caller's buffers, and (the first time, until
 * the state bit 0 is set) starts the mount through an IOQ, showing the progress percentage, then the elapsed time is accumulated
 * in the record's +0x40.  Returns 0, or -1 after showing the mount error and waiting for the exit button. */
int64_t StFsysMount(gaddr dev_a, gaddr dev_b, gaddr rec, int64_t show)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr buf = gdl_guest_alloca(0x40), msg = gdl_guest_alloca(0x58);
    int32_t t_before = 0, last;
    uint32_t status;
    gaddr ioq;

    U8(dev_a + 1) = 0x72;
    U8(dev_a + 0) = 0x2F;
    U8(dev_a + 2) = 0x64;
    U8(dev_a + 3) = 0x30;
    U8(dev_a + 4) = 0;
    U8(dev_b + 0) = 0x2F;
    U8(dev_b + 1) = 0x64;
    U8(dev_b + 2) = 0x30;
    U8(dev_b + 3) = 0;
    if ((U32(G_FSYS_STATE) & 1) == 0) {
        t_before = (int32_t)gdl_call_i4(FN_EEPROM_READ, 0x49, 0, 0, 0);
        if (U32(G_FSYS_STATE) == 0) {
            gdl_call_i4(FN_IDE_5EBC, (uint32_t)(I32(G_TEXT_ROWS) / 2), (uint32_t)((I32(G_TEXT_COLS) - 0x29) / 2), 0, 0);
            gdl_call_i4(FN_IDE_5688, 0, 0, 0, 0);
            gdl_call_i4(FN_IDE_5EE0, 0, 0, 0, 0);
        }
        if (show != 0)
            TextAt((int32_t)((uint32_t)(I32(G_TEXT_COLS) - 0x1C) >> 1), I32(G_TEXT_ROWS) / 2, S_LOADING_FS, 0x1C00);
        TextCont(S_DOTS, 0x1C00);
        I32(G_FSYS_TEXTPOS) = (int32_t)gdl_call_i4(FN_TEXT_CURSOR, 0, 0, 0, 0);
        TextCont(S_PERCENT, 0x1C00);
        TimeDelay(0);
        ioq = gdl_call_i4(FN_GET_IOQ, 0, 0, 0, 0);
        {
            gdl_guest_regs r = { { ioq, dev_a, dev_b, buf } };

            r.stack[0] = 0x3C;
            r.stack_words = 1;
            gdl_guest_call(FN_FSYS_MOUNT, &r);
            status = r.v0;
        }
        last = I32(ioq + 0x18);
        while (status == 0) {
            if (last != I32(ioq + 0x18)) {
                last = I32(ioq + 0x18);
                gdl_call_i4(FN_TEXT_CURSOR, (uint32_t)I32(G_FSYS_TEXTPOS), 0, 0, 0);
                TextDec((uint32_t)last, 2, 1, 0x800);
                TimeDelay(0);
            }
            status = U32(ioq + 0x14);
        }
        gdl_call_i4(FN_FREE_IOQ, ioq, 0, 0, 0);
        TextClear(2, I32(G_TEXT_ROWS) / 2, I32(G_TEXT_COLS) - 4);
        if ((status & 0xFF) != 0 && status != 0x810) {
            TextAt(-1, I32(G_TEXT_ROWS) / 3 + 4, S_FAILED_MOUNT, 0x1C00);
            gdl_call_i4(FN_ERRMSG, status, msg, 0x50, 0);
            TextAt(-1, I32(G_TEXT_ROWS) / 3 + 6, msg, 0x1800);
            StPrompt(I32(G_TEXT_ROWS) - 2, S_TO_RETURN_TO_MENU, S_PRESS_P2, 0x8800);
            while ((SwitchBits(0x600000) & 0x600000) == 0)
                TimeDelay(0);
            return -1;
        }
        if (rec != 0) {
            int32_t t_after = (int32_t)gdl_call_i4(FN_EEPROM_READ, 0x49, 0, 0, 0);

            U32(rec + 0x40) = U32(rec + 0x40) + (uint32_t)(t_after - t_before);
        }
        U32(G_FSYS_STATE) |= 1;
        TimeDelay(0);
    }
    return 0;
}

/* the GB figure of the disk-space lines: tenths of a gigabyte of a count of 512-byte blocks, rounded ("123.4GB") */
static void st_fsys_gb(uint32_t blocks)
{
    uint32_t tenths = ((blocks + 100000u) >> 6) / 3125u; /* (blocks + 100000) / 200000 */

    TextDec(tenths / 10, 3, 1, 0x1C00);
    TextCont(S_DOT, 0x1C00);
    TextDec(tenths - tenths / 10 * 10, 1, 0, 0x1C00);
    TextCont(S_GB, 0x1C00);
}

/* 0x800F1338  The FILESYSTEM CHECK of the disk tests menu (DATA 0x8014F4A0): mounts the disk, shows the disk space, the files used
 * and the passes, loads the checksum file /diags/checksums, then checks every file of the three copies of the tree (StFsysCheckDir)
 * pass after pass until the exit button is pressed or, after a failed first pass, the operator leaves.  The test record (0x6C bytes)
 * lives in the frame: +0 directory handle, +4 IOQ, +8 / +0xC / +0x10 / +0x14 the message buffer (raw block, 32-byte aligned
 * buffer, size, pool), +0x18.. the counters of StFsysCheckDir, +0x28 / +0x30 / +0x34 the checksum file (data, pool, entries),
 * +0x4C the passes.  Returns 1 after a set-up error the operator acknowledged, else 0. */
int64_t StFsysTest(int64_t show)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x160);
    gaddr dev_a = frame + 0x50, dev_b = frame + 0x60, rec = frame + 0x70;
    gaddr statfs = frame + 0xE0, req = frame + 0x10;
    gaddr got = frame + 0x120, cs_got = frame + 0x124, dir = frame + 0x128;
    uint32_t saved_flags = U32(G_ST_FLAGS), status, size, pool, cursor;
    int32_t line, i, result;
    gaddr ioq, vol, dirs;

    U32(G_ST_FLAGS) = saved_flags | 0x400;
    gdl_call_i4(FN_MEMSET, rec, 0, 0x6C, 0);
    if (StFsysMount(dev_a, dev_b, rec, show) < 0) {
        gdl_guest_frame_release();
        return 0;
    }
    if (show != 0)
        StPrompt(I32(G_TEXT_ROWS) - 2, S_TO_RETURN_TO_MENU, S_PRESS_P2, 0x8800);
    ioq = gdl_call_i4(FN_GET_IOQ, 0, 0, 0, 0);
    if (ioq == 0) {
        TextAt(-1, I32(G_TEXT_ROWS) / 3 + 4, S_OUT_OF_IOQS, 0x1000);
        goto setup_failed;
    }
    dirs = gdl_call_i4(FN_FSYS_DIR_BATCH, 0, 0, 0, 0);
    if (dirs == 0) {
        TextAt(-1, I32(G_TEXT_ROWS) / 3 + 4, S_NO_MEMORY_FOR_DIRS, 0x1000);
        goto setup_failed;
    }
    gdl_call_i4(FN_FSYS_DIR_BATCH_USE, dirs, 0, 0, 0);
    /* the message buffer: the largest block from 64 KiB down to 8 KiB (+0x20 for the alignment) */
    size = 0x10000;
    for (;;) {
        pool = gdl_call_i4(FN_ALLOC_MAX, got, size + 0x20, 0, 0);
        if (pool != 0 && U32(got) != 0)
            break;
        size = (uint32_t)((int32_t)size / 2);
        if ((int32_t)size < 0x1001)
            break;
    }
    U32(rec + 0x14) = pool;
    if (U32(got) == 0) {
        TextAt(-1, I32(G_TEXT_ROWS) / 3 + 4, S_NOT_ENOUGH_MEMORY, 0x1000);
        gdl_call_i4(FN_FREE_IOQ, ioq, 0, 0, 0);
        ioq = 0;
        goto setup_failed;
    }
    U32(rec + 8) = U32(got);
    U32(rec + 0xC) = (U32(got) + 0x1F) & ~0x1Fu;
    U32(rec + 0x10) = size;
    gdl_call_i4(FN_MEMSET, U32(rec + 0xC), 0, size, 0);
    /* the root of the disk: "/d0" + "/." */
    U8(dev_b + 3) = '/';
    U8(dev_b + 4) = '.';
    U8(dev_b + 5) = 0;
    status = gdl_call_i4(FN_QIO_OPEN_PATH, ioq, dev_b, 0, 0);
    if ((status & 0xFF) != 0) {
        gaddr buf = U32(rec + 0xC);

        for (i = 0; i < 15; i++) /* "Error opening " and its terminator */
            U8(buf + (uint32_t)i) = U8(S_ERROR_OPENING + (uint32_t)i);
        gdl_strcat(GPTR(char, buf), GPTR(char, dev_b));
        gdl_call_i4(FN_FREE_IOQ, ioq, 0, 0, 0);
        TextAt(-1, I32(G_TEXT_ROWS) - 7, buf, 0x1C00);
        gdl_call_i4(FN_ERRMSG, status, U32(rec + 0xC), U32(rec + 0x10), 0);
        TextAt(-1, I32(G_TEXT_ROWS) - 6, U32(rec + 0xC), 0x1800);
        goto setup_failed;
    }

    /* the disk-space lines */
    line = 3;
    vol = U32(U32(gdl_call_i4(FN_FD2FILE, U32(ioq + 0xC), 0, 0, 0) + 0x18) + 0x14);
    if (U32(vol + 0xF4) != 0 || U32(vol + 0xF0) != 0) {
        status = 0;
        I32(statfs + 0x10) = (int32_t)(U32(vol + 0xF4) - U32(vol + 0xF0));
    } else {
        status = gdl_call_i4(FN_FSYS_STAT, dev_a, statfs, 0, 0);
    }
    if (status == 0) {
        uint32_t avail = (uint32_t)(I32(statfs + 0x10) / 3 * 3);

        if (U32(vol + 0xF8) != avail) {
            TextAt((int32_t)((uint32_t)(I32(G_TEXT_COLS) - 0x20) >> 1), line++, S_DISK_SPACE, 0x1C00);
            st_fsys_gb(avail);
            TextAt((int32_t)((uint32_t)(I32(G_TEXT_COLS) - 0x20) >> 1), line++, S_FS_OCCUPIES, 0x1C00);
            st_fsys_gb(U32(vol + 0xF8));
        }
    }
    TextAt((int32_t)((uint32_t)(I32(G_TEXT_COLS) - 0x20) >> 1), line, S_FILES_USED, 0x1C00);
    TextDec(U32(vol + 0x390), 5, 1, 0x1C00);
    TextAt((int32_t)((uint32_t)(I32(G_TEXT_COLS) - 0x20) >> 1), line + 1, S_PASSES, 0x1C00);
    cursor = gdl_call_i4(FN_TEXT_CURSOR, 0, 0, 0, 0);
    gdl_call_i4(FN_QIO_CLOSE_WAIT, ioq, 0, 0, 0);

    /* the checksum file */
    U32(ioq + 0x10) = 3000000;
    gdl_strcpy(GPTR(char, U32(rec + 0xC)), GPTR(char, dev_b));
    gdl_strcat(GPTR(char, U32(rec + 0xC)), GPTR(char, S_CHECKSUMS_PATH));
    U32(req + 0) = U32(rec + 0xC);
    U32(req + 4) = 0;
    U32(req + 8) = 0;
    status = gdl_call_i4(FN_QIO_OPEN, ioq, req, 0, 0);
    U32(rec + 0x54) = dev_b;
    if ((status & 0xFF) == 0) {
        if (U32(req + 0x14) == 0) {
            TextAt(-1, I32(G_TEXT_ROWS) - 7, S_CHECKSUMS_EMPTY, 0x1800);
        } else {
            U32(rec + 0x30) = gdl_call_i4(FN_ALLOC_MAX, cs_got, U32(req + 0x14), 0, 0);
            if (U32(cs_got) == 0) {
                TextAt(-1, I32(G_TEXT_ROWS) - 7, S_CHECKSUMS_NO_MEMORY, 0x1800);
            } else {
                status = gdl_call_i4(FN_QIO_READ, ioq, U32(cs_got), U32(req + 0x14), 0);
                if ((status & 0xFF) != 0) {
                    TextAt(-1, I32(G_TEXT_ROWS) - 7, S_CHECKSUMS_READ_ERROR, 0x1C00);
                    gdl_call_i4(FN_ERRMSG, status, U32(rec + 0xC), U32(rec + 0x10), 0);
                    TextAt(-1, I32(G_TEXT_ROWS) - 6, U32(rec + 0xC), 0x1800);
                } else {
                    U32(rec + 0x28) = U32(cs_got);
                    U32(rec + 0x34) = U32(ioq + 0x18) >> 3; /* {file id, checksum} pairs */
                }
            }
        }
        gdl_call_i4(FN_QIO_CLOSE, ioq, 0, 0, 0);
    }
    if ((int32_t)U32(rec + 0x10) < 0x1001) { /* only the smallest buffer was free */
        TextAt(-1, I32(G_TEXT_ROWS) / 3 + 4, S_TOO_LITTLE_MEMORY, 0x1000);
        while ((SwitchBits(0x740000) & 0x740000) == 0)
            TimeDelay(0);
        SwitchBits(0xFFFFFFFFu);
        gdl_call_i4(FN_FREE_IOQ, ioq, 0, 0, 0);
        if (U32(rec + 0x28) != 0)
            gdl_call_i4(FN_FREE_800CE160, U32(rec + 0x30), U32(rec + 0x28), 0, 0);
        if (U32(rec + 0x14) != 0 && U32(rec + 8) != 0)
            gdl_call_i4(FN_FREE_800CE160, U32(rec + 0x14), U32(rec + 8), 0, 0);
        gdl_guest_frame_release();
        return 0;
    }

    /* the passes */
    for (;;) {
        gdl_call_i4(FN_TEXT_CURSOR, cursor, 0, 0, 0);
        TextDec(U32(rec + 0x4C)++, 7, 1, 0x800);
        TimeDelay(0);
        if (U32(rec + 0x34) != 0)
            TextAt(6, I32(G_TEXT_ROWS) - 5, S_CS_LEGEND, 0x1C00);
        U32(rec + 0x44) = 0;
        do { /* the three copies of the tree */
            U32(rec + 0x48) = 2;
            status = gdl_call_i4(FN_QIO_OPENDIR, ioq, dir, dev_b, 0);
            if ((status & 0xFF) != 0) {
                gdl_call_i4(FN_ERRMSG, status, U32(rec + 0xC), U32(rec + 0x10), 0);
                result = 1;
                TextAt(-1, I32(G_TEXT_ROWS) / 3 + 4, U32(rec + 0xC), 0x1800);
                break;
            }
            U32(rec + 4) = ioq;
            U32(rec + 0) = U32(dir);
            result = (int32_t)StFsysCheckDir(rec, dev_b);
            gdl_call_i4(FN_QIO_DIR_CLOSE, ioq, U32(dir), 0, 0);
            if (result == 1)
                goto finished;
            U32(rec + 0x44) += 1;
        } while ((int32_t)U32(rec + 0x44) < 3);
        if (result == 1)
            goto finished;
        for (i = I32(G_TEXT_ROWS) / 3; i <= I32(G_TEXT_ROWS) / 3 + 4; i++)
            TextClear(2, i, I32(G_TEXT_COLS) - 4);
        for (i = I32(G_TEXT_ROWS) - 8; i <= I32(G_TEXT_ROWS) - 5; i++)
            TextClear(2, i, I32(G_TEXT_COLS) - 4);
        if (I32(rec + 0x4C) < 2 && U32(rec + 0x18) != 0) { /* errors in the first pass */
            TextAt(-1, I32(G_TEXT_ROWS) / 2, S_FS_NOT_OK, 0x1800);
            result = StFsysWaitKey(rec, 0x1C20);
            if (result != 0)
                goto finished;
        }
        if (U32(rec + 0x34) != 0)
            TextClear(6, I32(G_TEXT_ROWS) - 5, I32(G_TEXT_COLS) - 8);
    }

finished:
    if (U32(rec + 0x28) != 0)
        gdl_call_i4(FN_FREE_800CE160, U32(rec + 0x30), U32(rec + 0x28), 0, 0);
    if (U32(rec + 0x14) != 0 && U32(rec + 8) != 0)
        gdl_call_i4(FN_FREE_800CE160, U32(rec + 0x14), U32(rec + 8), 0, 0);
    if (U32(rec + 0x50) != 0)
        gdl_call_i4(FN_FREE_800CE160, U32(G_HEAP), U32(rec + 0x50), 0, 0);
    if (result == 0) { /* not reached: every way here has a non-zero result */
        while ((SwitchBits(0x600000) & 0x600000) == 0)
            TimeDelay(0);
    }
    U32(G_ST_FLAGS) = saved_flags;
    gdl_call_i4(FN_FREE_IOQ, ioq, 0, 0, 0);
    SwitchBits(0xFFFFFFFFu);
    gdl_guest_frame_release();
    return 0;

setup_failed: /* the message is on the screen */
    StPrompt(I32(G_TEXT_ROWS) - 2, S_TO_RETURN_TO_MENU, S_PRESS_P2, 0x8800);
    if (ioq != 0)
        gdl_call_i4(FN_FREE_IOQ, ioq, 0, 0, 0);
    if (U32(rec + 0x14) != 0 && U32(rec + 8) != 0)
        gdl_call_i4(FN_FREE_800CE160, U32(rec + 0x14), U32(rec + 8), 0, 0);
    while ((SwitchBits(0x600000) & 0x600000) == 0)
        TimeDelay(0);
    gdl_guest_frame_release();
    return 1;
}
