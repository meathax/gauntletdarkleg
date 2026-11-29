#include "glide_debug_messages.h"
#include "glide_debug_stream.h"
#include "glide_api.h"

/* Callee-saved registers across the children of these two routines.  The original keeps its arguments in
 * s-registers across the calls (Report: s0 = format, s2 = category; DispatchError: s1 = source, s2 = message,
 * s3 = fatal).  A child that saves a register with SW and restores it with LW hands it back as the sign
 * extension of its low word, so later uses see that value (glide_api.h, "callee-saved register width").
 * Guest children report their real post-call registers (glide_saved_call); for the C child GlideDebugVPrintf
 * (0x8010675C) the effect is applied here: it saves s0 itself, and when the debug stream (0x80214B3C) is set its
 * child vfprintf (0x8011C870 -> 0x8011C8A0) saves s0-s7 and fp. */
#define DEBUG_STREAM 0x80214B3Cu
static void vprintf_saves(glide_saved *saved)
{
    glide_saved_sext(saved, 0x00010000u);
    if (GVAR(int32_t, DEBUG_STREAM) != 0)
        glide_saved_sext(saved, 0x40FF0000u);
}

/* 0x80106944. Hooks receive the constructed format and the original argument list. */
uint32_t GlideDebugReport(uint64_t category, uint64_t format, uint32_t first, uint32_t second)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x420);
    gaddr buffer = frame + 0x10;
    gaddr arguments = frame + 0x428;
    GVAR(uint32_t, frame + 0x424) = (uint32_t)format;
    GVAR(uint32_t, arguments) = first;
    GVAR(uint32_t, arguments + 4) = second;
    glide_saved saved;                      /* s0 = format, s1 = argument list, s2 = category (MOVE: full registers) */
    glide_saved_begin(&saved, 0x00070000u);
    saved.v[16] = format;
    saved.v[17] = glide_sx32(arguments);    /* ADDIU s1, sp, 0x428 */
    saved.v[18] = category;
    gdl_guest_regs prefix = {0};
    prefix.a[0] = buffer;
    prefix.a[1] = 0x801509A4u;
    prefix.a[2] = 0x8015093Cu;
    prefix.a64_mask = 8;
    prefix.a64[3] = saved.v[18];
    glide_saved_call(&saved, 0x8011BA20u, &prefix);
    gdl_guest_regs append = {0};
    append.a[0] = buffer;
    append.a64_mask = 2;
    append.a64[1] = saved.v[16];            /* s0 as sprintf left it */
    glide_saved_call(&saved, 0x8011BD2Cu, &append);
    vprintf_saves(&saved);
    GlideDebugVPrintf((uint64_t)(int64_t)(int32_t)buffer, (uint64_t)(int64_t)(int32_t)arguments);
    ++GVAR(uint32_t, 0x80214B38u);
    for (unsigned i = 0; i < 3; ++i) {
        gaddr hook = GVAR(gaddr, 0x80214B48u + 4 * i);
        saved.v[16] = glide_sx32(0x80214B48u + 4 * i); /* s0: the hook slot pointer, s1: the index */
        saved.v[17] = i;
        if (hook) {
            gdl_guest_regs call = {0};
            call.a64_mask = 1;
            call.a64[0] = saved.v[18];      /* s2 as the earlier children left it */
            call.a[1] = buffer;
            call.a[2] = arguments;
            glide_saved_call(&saved, hook, &call);
        }
    }
    gdl_guest_frame_release();
    return 0;
}

/* 0x80106AD4. Print and format the error before loading its current handler. */
uint64_t GlideDebugDispatchError(uint64_t source, uint64_t message, uint64_t fatal, uint32_t fourth)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x428);
    const gaddr format = 0x801509B8u;
    glide_saved saved;                      /* s0 = format, s1 = source, s2 = message, s3 = fatal */
    glide_saved_begin(&saved, 0x000F0000u);
    saved.v[16] = glide_sx32(format);
    saved.v[17] = source;
    saved.v[18] = message;
    saved.v[19] = fatal;
    vprintf_saves(&saved);                  /* GlideDebugPrintf (0x801067B8) saves nothing itself */
    GlideDebugPrintf((uint64_t)(int64_t)(int32_t)format, (uint32_t)source, (uint32_t)message, fourth);
    gdl_guest_regs print = {0};
    print.a[0] = frame + 0x10;
    print.a[1] = format;
    print.a64_mask = 12;
    print.a64[2] = saved.v[17];
    print.a64[3] = saved.v[18];
    glide_saved_call(&saved, 0x8011BA20u, &print);
    gdl_guest_regs handler = {0};
    handler.a[0] = frame + 0x10;
    handler.a64_mask = 2;
    handler.a64[1] = saved.v[19];
    glide_saved_call(&saved, GVAR(gaddr, 0x8021D3E4u), &handler);
    uint64_t result = handler.v0_64;
    if (saved.v[19]) {                      /* BEQZ s3: the register after the children, not the argument */
        gdl_guest_regs terminate = {0};
        terminate.a[0] = 1;
        gdl_guest_call(0x800DA108u, &terminate);
        result = terminate.v0_64;
    }
    gdl_guest_frame_release();
    return result;
}
