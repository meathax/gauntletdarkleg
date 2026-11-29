#include "game_file_read_start.h"
#include <stdio.h>
#ifdef GDL_NATIVE_FILE_SERVICE
#include "file_service.h"

static void native_stream_complete(int32_t status, int32_t bytes,
                                   uint32_t offset, void *opaque)
{
    gaddr record = (gaddr)(uintptr_t)opaque;
    if (status == 0 && bytes > 0)
        GVAR(uint32_t, record + 0x10) += (uint32_t)bytes;
    gaddr callback = GVAR(gaddr, record + 4);
    if (callback)
        gdl_call_i4(callback, record, 0, 0, 0);
    if (status != 0 || bytes == 0 || GVAR(uint32_t, record + 0x14) != 0) {
        GVAR(uint32_t, record + 0x14) = 2;
        if (callback)
            gdl_call_i4(callback, record, 0, 0, 0);
        return;
    }
    uint32_t next = (uint32_t)offset + (uint32_t)bytes;
    if (!gdl_file_read_async(0, GPTR(const char, record + 0x18), next,
                             (int32_t)GVAR(uint32_t, record + 0x0c),
                             GPTR(void, GVAR(gaddr, record + 8)),
                             native_stream_complete, opaque)) {
        GVAR(uint32_t, record + 0x14) = 2;
        if (callback)
            gdl_call_i4(callback, record, 0, 0, 0);
    }
}
#endif

/* 0x800C5B18. The QIO callbacks can write through a caller-provided guest
   address, so reload the request and slot from the original guest frame. */
uint64_t GameFileReadStart(gaddr directory, gaddr name, int32_t offset, uint32_t length)
{
    GDL_SAVED_OWN(0x40000000u); /* raw SW/LW: fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x70);
#define WORD(off) GVAR(uint32_t, frame + (off))
    WORD(0x70) = directory;
    WORD(0x74) = name;
    WORD(0x78) = (uint32_t)offset;
    WORD(0x7c) = length;
    /* Destination and callback are incoming stack words at +0x80 and +0x84. */
    WORD(0x10) = 0;
    for (WORD(0x18) = 0; WORD(0x18) < 8; ++WORD(0x18)) {
        gaddr slot = 0x8020cdb0u + 0x118u * WORD(0x18);
        if (GVAR(uint32_t, slot + 0x14) == UINT32_MAX && !GVAR(gaddr, slot)) break;
    }
    if (WORD(0x18) == 8)
        gdl_call_i4(0x800c486cu, 0x80135ef8u, WORD(0x18), 0, 0);
    WORD(0x20) = 0x8020cdb0u + 0x118u * WORD(0x18);
    gdl_call_i4(0x800cd8d0u, WORD(0x20), 0, 0x118, 0);
#if defined(GDL_NATIVE_FILE_SERVICE) && !defined(GDL_FILE_SERVICE_ORACLE)
    gaddr destination = WORD(0x80);
    GVAR(uint32_t, WORD(0x20) + 0x04) = WORD(0x84);
    GVAR(uint32_t, WORD(0x20) + 0x08) = destination;
    GVAR(uint32_t, WORD(0x20) + 0x0c) = length;
    GVAR(uint32_t, WORD(0x20) + 0x10) = 0;
    GVAR(uint32_t, WORD(0x20) + 0x14) = 0;
    char *path = GPTR(char, WORD(0x20) + 0x18);
    const char *directory_text = WORD(0x70) ? GPTR(const char, WORD(0x70)) : 0;
    const char *name_text = GPTR(const char, WORD(0x74));
    int32_t path_length = directory_text
        ? snprintf(path, 0x100, "%s/%s", directory_text, name_text)
        : snprintf(path, 0x100, "%s", name_text);
    if (path_length < 0 || path_length >= 0x100) {
        GVAR(uint32_t, WORD(0x20) + 0x14) = 2;
        gdl_guest_frame_release();
        return (uint64_t)(int64_t)(int32_t)WORD(0x20);
    }
    int32_t size = gdl_file_size(0, path);
    if (size < 0 || (int32_t)offset >= size) {
        GVAR(uint32_t, WORD(0x20) + 0x14) = 2;
    } else if (!gdl_file_read_async(0, path, (uint32_t)offset, (int32_t)length,
                                    GPTR(void, destination), native_stream_complete,
                                    (void *)(uintptr_t)WORD(0x20))) {
        GVAR(uint32_t, WORD(0x20) + 0x14) = 2;
    }
    uint64_t result = (uint64_t)(int64_t)(int32_t)WORD(0x20);
    gdl_guest_frame_release();
    return result;
#else
    if (WORD(0x70))
        gdl_call_i4(0x8011ba20u, WORD(0x20) + 0x18, 0x80135e24u, WORD(0x70), WORD(0x74));
    else
        gdl_call_i4(0x8011ba20u, WORD(0x20) + 0x18, 0x80135e30u, WORD(0x74), 0);
    WORD(0x10) = gdl_call_i4(0x800e8288u, 0, 0, 0, 0);
    if (!WORD(0x10)) __builtin_trap(); /* 0x800C5CA4: SW at guest 0x1c */
    GVAR(uint32_t, WORD(0x10) + 0x1c) = 0;
    GVAR(uint32_t, WORD(0x10) + 0x10) = 5000000;
    WORD(0x14) = gdl_call_i4(0x800e8c78u, WORD(0x10), WORD(0x20) + 0x18, 0, 0);
    gdl_call_i4(0x800c4bb4u, WORD(0x10), WORD(0x14), 0, 0);
    WORD(0x14) = gdl_call_i4(0x800e8798u, WORD(0x10), frame + 0x28, 0, 0);
    gdl_call_i4(0x800c4bb4u, WORD(0x10), WORD(0x14), 0, 0);
    WORD(0x1c) = WORD(0x38);
    if ((int32_t)WORD(0x78) < (int32_t)WORD(0x1c)) {
        GVAR(uint32_t, WORD(0x20) + 8) = WORD(0x80);
        GVAR(uint32_t, WORD(0x20) + 0xc) = WORD(0x7c);
        GVAR(uint32_t, WORD(0x10) + 0x20) = WORD(0x20);
        if ((int32_t)WORD(0x78) > 0) {
            WORD(0x14) = gdl_call_i4(0x800e9418u, WORD(0x10), WORD(0x78), 0, 0);
            gdl_call_i4(0x800c4bb4u, WORD(0x10), WORD(0x14), 0, 0);
        }
        GVAR(uint32_t, WORD(0x20) + 0x14) = 0;
        GVAR(gaddr, WORD(0x20)) = WORD(0x10);
        GVAR(gaddr, WORD(0x20) + 4) = WORD(0x84);
        GVAR(gaddr, WORD(0x10) + 0x1c) = 0x800c5908u;
        WORD(0x14) = gdl_call_i4(0x800e8a1cu, WORD(0x10), WORD(0x80), WORD(0x7c), 0);
        if (WORD(0x14)) {
            gdl_call_i4(0x800f1ddcu, WORD(0x14), 0x80256ff0u, 80, 0);
            gdl_call_i4(0x800c4784u, 0x80135dfcu, WORD(0x20) ? WORD(0x20) + 0x18 : 0x80135e0cu, 0, 0);
            gdl_call_i4(0x800c486cu, 0x80135f10u, 0x80256ff0u, 0, 0);
        }
    } else {
        WORD(0x14) = gdl_call_i4(0x800e92d4u, WORD(0x10), 0, 0, 0);
        gdl_call_i4(0x800c4bb4u, WORD(0x10), WORD(0x14), 0, 0);
        GVAR(uint32_t, WORD(0x20) + 0x14) = 2;
        GVAR(gaddr, WORD(0x20)) = 0;
        gdl_call_i4(0x800e83d0u, WORD(0x10), 0, 0, 0);
    }
    uint64_t result = (uint64_t)(int64_t)(int32_t)WORD(0x20);
#undef WORD
    gdl_guest_frame_release();
    return result;
#endif
}
