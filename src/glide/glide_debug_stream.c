#include "glide_debug_stream.h"
#include "glide_api.h"

#define DEBUG_STREAM 0x80214B3Cu
#define DEBUG_NOTIFY 0x80214B40u
#define REENT_PTR    0x8021D2B4u

static uint64_t signed_word(gaddr address)
{
    return (uint64_t)(int64_t)GVAR(int32_t, address);
}

/* 0x801066EC. The logger and fclose can replace both the stream and newlib context. */
uint64_t GlideDebugResetStream(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    gdl_call_i4(0x801067E4u, 1, 0x80150988u, 0, 0);
    gaddr reent = GVAR(gaddr, REENT_PTR);
    uint64_t standard_output = signed_word(reent + 8);
    gaddr stream = GVAR(gaddr, DEBUG_STREAM);
    if ((uint32_t)standard_output != stream) {
        gdl_call_i4(0x80118C74u, stream, 0, 0, 0);
        reent = GVAR(gaddr, REENT_PTR);
        standard_output = signed_word(reent + 8);
        GVAR(uint32_t, DEBUG_STREAM) = (uint32_t)standard_output;
    }
    gdl_guest_frame_release();
    return standard_output;
}

/* 0x8010675C. Formatting, flushing, then notification are ordered.  s0 is saved here; with a stream set,
 * vfprintf (0x8011C870 -> 0x8011C8A0) also saves s0-s7 and fp, so s1-s7/fp come back sign-extended on that
 * path only (glide_api.h, callee-saved register width). */
uint64_t GlideDebugVPrintf(uint64_t format, uint64_t arguments)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    glide_saved saved;
    glide_saved_begin(&saved, 0x40FE0000u);
    uint64_t stream = signed_word(DEBUG_STREAM);
    uint64_t result = format;
    if (stream != 0) {
        glide_saved_sext(&saved, 0x40FE0000u);
        gdl_guest_regs print = {0};
        print.a64_mask = 7;
        print.a64[0] = stream;
        print.a64[1] = format;
        print.a64[2] = arguments;
        gdl_guest_call(0x8011C870u, &print);
        gdl_call_i4(0x80118D84u, GVAR(gaddr, DEBUG_STREAM), 0, 0, 0);
        result = signed_word(DEBUG_NOTIFY);
        if (result != 0) {
            gdl_guest_regs notify = {0};
            notify.a[0] = 100;
            gdl_guest_call((gaddr)result, &notify);
            result = notify.v0_64;
        }
    }
    glide_saved_end(&saved);
    gdl_guest_frame_release();
    return result;
}

/* 0x801067B8. The caller's argument homes are the contiguous o32 va_list. */
uint64_t GlideDebugPrintf(uint64_t format, uint32_t first, uint32_t second, uint32_t third)
{
    gaddr frame = gdl_guest_frame(0x18);
    GVAR(uint32_t, frame + 0x18) = (uint32_t)format;
    GVAR(uint32_t, frame + 0x1c) = first;
    GVAR(uint32_t, frame + 0x20) = second;
    GVAR(uint32_t, frame + 0x24) = third;
    uint64_t result = GlideDebugVPrintf(format, (uint64_t)(int64_t)(int32_t)(frame + 0x1c));
    gdl_guest_frame_release();
    return result;
}

/* 0x80106B70. A fatal error logs its message before shutting down Glide. */
uint64_t GlideDebugError(uint64_t message, uint64_t fatal)
{
    gdl_guest_frame(0x18);
    if (fatal != 0) {
        gdl_guest_regs log = {0};
        log.a[0] = 0x801509c4u;
        log.a64_mask = 2;
        log.a64[1] = message;
        gdl_guest_call(0x80106944u, &log);
        gdl_guest_regs shutdown = {0};
        gdl_guest_call(0x800FFE84u, &shutdown);
        message = shutdown.v0_64;
    }
    gdl_guest_frame_release();
    return message;
}

/* 0x80106A58. Keep the default stream if opening the requested file fails. */
uint32_t GlideDebugOpenStream(uint64_t filename)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    gaddr reent = GVAR(gaddr, REENT_PTR);
    gaddr stream = GVAR(gaddr, DEBUG_STREAM);
    if (stream != GVAR(gaddr, reent + 8)) {
        gdl_call_i4(0x80118C74u, stream, 0, 0, 0);
        reent = GVAR(gaddr, REENT_PTR);
        GVAR(gaddr, DEBUG_STREAM) = GVAR(gaddr, reent + 8);
    }
    gdl_guest_regs open = {0};
    open.a64_mask = 1;
    open.a64[0] = filename;
    open.a[1] = 0x801509B4u;
    gdl_guest_call(0x801193E0u, &open);
    if (open.v0_64)
        GVAR(gaddr, DEBUG_STREAM) = (gaddr)open.v0_64;
    gdl_guest_frame_release();
    return open.v0_64 != 0;
}

/* 0x8010665C. A repeated initialization returns the existing flag. */
uint64_t GlideDebugInitialize(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_guest_frame(0x18);
    uint64_t result = signed_word(0x80214930u);
    glide_saved saved; /* s1/s2: GlideDebugOpenStream saves them, and it runs only when the lookup finds a name */
    glide_saved_begin(&saved, 0x00060000u);
    if (result == 0) {
        GVAR(uint32_t, 0x80214930u) = 1;
        GVAR(uint8_t, 0x80214938u) = 1;
        gdl_guest_regs lookup = {0};
        lookup.a[0] = 0x8015094Cu;
        gdl_guest_call(0x800DB3F8u, &lookup);
        if (lookup.v0_64) {
            GlideDebugOpenStream(lookup.v0_64);
            glide_saved_sext(&saved, 0x00060000u);
        }
        lookup.a[0] = 0x80150958u;
        lookup.a64_mask = 0;
        gdl_guest_call(0x800DB3F8u, &lookup);
        uint64_t levels = lookup.v0_64 ? lookup.v0_64 : UINT64_C(0xffffffff80150964);
        gdl_guest_regs configure = {0};
        configure.a64_mask = 1;
        configure.a64[0] = levels;
        gdl_guest_call(0x80106554u, &configure);
        gdl_guest_regs log = {0};
        log.a[0] = 1;
        log.a[1] = 0x80150968u;
        log.a64_mask = 4;
        log.a64[2] = levels;
        gdl_guest_call(0x801067E4u, &log);
        result = log.v0_64;
    }
    gdl_guest_frame_release();
    glide_saved_end(&saved);
    return result;
}

/* 0x801067E4. Prefix the enabled message with its level before expanding its arguments. */
uint32_t GlideDebugInfo(int64_t level, uint64_t format, uint32_t first, uint32_t second)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x1020);
    GVAR(uint32_t, frame + 0x1024) = (uint32_t)format;
    GVAR(uint32_t, frame + 0x1028) = first;
    GVAR(uint32_t, frame + 0x102c) = second;
    uint32_t index = level > 511 ? 511u : (uint32_t)level;
    uint32_t enabled = GVAR(uint8_t, 0x80214938u + index) != 0;
    /* s0 = argument list, s1 = format (MOVE: the full register) across sprintf and strcat; sprintf's vfprintf
     * saves s0-s7/fp, so strcat gets the sign-extended format and s2-s7/fp return sign-extended when enabled. */
    glide_saved saved;
    glide_saved_begin(&saved, 0x40FF0000u);
    uint64_t entry_s0 = saved.v[16], entry_s1 = saved.v[17];
    if (enabled) {
        gaddr buffer = frame + 0x10;
        saved.v[16] = (uint64_t)(int64_t)(int32_t)(frame + 0x1028);
        saved.v[17] = format;
        gdl_guest_regs prefix = {0};
        prefix.a[0] = buffer;
        prefix.a[1] = 0x8015099cu;
        prefix.a[2] = 0x8015093cu;
        prefix.a64_mask = 8;
        prefix.a64[3] = (uint64_t)level;
        glide_saved_call(&saved, 0x8011BA20u, &prefix);
        gdl_guest_regs append = {0};
        append.a[0] = buffer;
        append.a64_mask = 2;
        append.a64[1] = saved.v[17];
        glide_saved_call(&saved, 0x8011BD2Cu, &append);
        int streamed = signed_word(DEBUG_STREAM) != 0;  /* what GlideDebugVPrintf tests on entry */
        GlideDebugVPrintf((uint64_t)(int64_t)(int32_t)buffer,
                          (uint64_t)(int64_t)(int32_t)(frame + 0x1028));
        glide_saved_sext(&saved, 0x00010000u);
        if (streamed)
            glide_saved_sext(&saved, 0x40FE0000u);
    }
    saved.v[16] = (uint64_t)(int64_t)(int32_t)entry_s0;   /* s0/s1: restored from this routine's own SW */
    saved.v[17] = (uint64_t)(int64_t)(int32_t)entry_s1;
    glide_saved_end(&saved);
    gdl_guest_frame_release();
    return enabled;
}
