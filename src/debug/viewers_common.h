/* Helpers shared by the model, texture, animation and frame viewers (module viewers).  Each original function carries its own
 * copy of this code; the copies differ only where noted at the helper. */
#ifndef GDL_VIEWERS_COMMON_H
#define GDL_VIEWERS_COMMON_H
#include "gdl_fp.h"
#include "viewers.h"
#include "engine/object_glue.h"
#include "libc/gdl_libc.h"
#include "math/gdl_math.h"

#define VV_GAME_FLAGS   0x8021CCF0u /* u32: bit 1 = the texture override of the viewer node is wanted */
#define VV_PAD_ANG      0x8021D794u /* u32: new buttons of pad 1: 0x200 resets the rotation */
#define VV_PAD_POS      0x8021D798u /* u32: new buttons of pad 2: 0x200 resets the position */
#define VV_ARG_MIN      0xC61C4000u /* -10000.0f: limits of the position steps */
#define VV_ARG_MAX      0x461C4000u /*  10000.0f */

/* One list row of the debug display: selection colour, column, line, text.  (The row printer takes a printf format; the
 * text of the viewers has no '%'.) */
static inline void vv_row(uint32_t selection, uint32_t column, uint32_t line, gaddr text)
{
    gdl_guest_regs r = { { selection, column, line, text } };
    gdl_guest_call(FN_VV_SVC_ROW, &r);
}

/* One debug text line: args[0] travels in a3, the rest on the stack (the callee reads as many as the format has
 * conversions; floats are passed as their 32-bit words). */
static inline void vv_text(uint32_t column, uint32_t line, gaddr format, const uint32_t *args, uint32_t n)
{
    gdl_guest_regs r = { { column, line, format, n != 0 ? args[0] : 0 } };
    uint32_t i;

    for (i = 1; i < n; i++)
        r.stack[i - 1] = args[i];
    r.stack_words = n > 1 ? n - 1 : 0;
    gdl_guest_call(FN_VV_SVC_TEXT, &r);
}

static inline uint32_t vv_svc_state(uint32_t mask)
{
    return gdl_call_i4(FN_VV_SVC_STATE, mask, 0, 0, 0);
}

/* sprintf(text, format, arg) into the frame buffer of the caller */
static inline void vv_sprintf(gaddr text, gaddr format, uint32_t arg)
{
    gdl_call_i4(FN_VV_SPRINTF, text, format, arg, 0);
}

/* Set up the ambient light (0.5) and the one directional light of a viewer. */
static inline void vv_lights(void)
{
    gdl_guest_regs r = { { 0 } };

    r.f12 = 0x3F000000u;
    gdl_guest_call(FN_VV_MB_AMBIENT, &r);
    r = (gdl_guest_regs){ { 0, 0, 0x3F800000u, 0xBF800000u } };
    r.stack[0] = 1;
    r.stack_words = 1;
    gdl_guest_call(FN_VV_MB_LIGHT_ADD, &r);
}

/* Clear colour of the selected background (table of 12-byte rows). */
static inline void vv_clear_color(void)
{
    gaddr row = VV_CLEAR_TABLE + DBG_U32(VV_CLEAR_SEL) * 12u;

    gdl_call_i4(FN_VV_MB_CLEAR_COLOR, DBG_U32(row), DBG_U32(row + 4), DBG_U32(row + 8), 0);
}

/* Bring an angle back into -pi < a <= pi. */
static inline float vv_wrap_angle(float a)
{
    float two_pi = gdl_bits_float(VV_TWO_PI);

    if (gdl_bits_float(VV_PI) < a)
        a = a - two_pi;
    else if (a <= gdl_bits_float(VV_NEG_PI))
        a = a + two_pi;
    return a;
}

/* Rotation of the viewer: pitch and yaw stepped by the first pad (0x200 of the new buttons resets all three), then the
 * rotation matrix of the node (+0x3C) is rebuilt.  Each step is stored before it is wrapped. */
static inline void vv_update_rotation(void)
{
    float a;

    if (DBG_U32(VV_PAD_ANG) & 0x200u) {
        DBG_U32(VV_ANG_X) = 0;
        DBG_U32(VV_ANG_X + 4) = 0;
        DBG_U32(VV_ANG_ROLL) = 0;
    } else {
        a = DebugStepFloat(1, 1, DBG_F32(VV_ANG_X), gdl_bits_float(0xBDB2B8C3u), gdl_bits_float(0xC0C90FDBu),
                           gdl_bits_float(VV_TWO_PI));
        DBG_F32(VV_ANG_X) = a;
        DBG_F32(VV_ANG_X) = vv_wrap_angle(a);
        a = DebugStepFloat(0, 1, DBG_F32(VV_ANG_X + 4), gdl_bits_float(0xBDB2B8C3u), gdl_bits_float(0xC0C90FDBu),
                           gdl_bits_float(VV_TWO_PI));
        DBG_F32(VV_ANG_X + 4) = a;
        DBG_F32(VV_ANG_X + 4) = vv_wrap_angle(a);
    }
    MatFromAngles2(GPTR(float, DBG_U32(VV_NODE) + 0x3Cu), GPTR(float, VV_ANG_X));
}

/* Position of the viewer, stepped by the second pad (0x200 of its new buttons copies the default position `home`).  The
 * original does it in two passes: x and z (pad stick 2), then x and y (pad stick 3) - x is stepped twice. */
static inline void vv_update_position(gaddr home)
{
    if (DBG_U32(VV_PAD_POS) & 0x200u) {
        DBG_U32(VV_POS) = DBG_U32(home);
        DBG_U32(VV_POS + 8) = DBG_U32(home + 8);
    } else {
        DBG_F32(VV_POS) = DebugStepFloat(0, 2, DBG_F32(VV_POS), gdl_bits_float(0xBF000000u), gdl_bits_float(VV_ARG_MIN),
                                         gdl_bits_float(VV_ARG_MAX));
        DBG_F32(VV_POS + 8) = DebugStepFloat(1, 2, DBG_F32(VV_POS + 8), gdl_bits_float(0x3F000000u),
                                             gdl_bits_float(VV_ARG_MIN), gdl_bits_float(VV_ARG_MAX));
    }
    if (DBG_U32(VV_PAD_POS) & 0x200u) {
        DBG_U32(VV_POS) = DBG_U32(home);
        DBG_U32(VV_POS + 4) = DBG_U32(home + 4);
    } else {
        DBG_F32(VV_POS) = DebugStepFloat(0, 3, DBG_F32(VV_POS), gdl_bits_float(0xBF000000u), gdl_bits_float(VV_ARG_MIN),
                                         gdl_bits_float(VV_ARG_MAX));
        DBG_F32(VV_POS + 4) = DebugStepFloat(1, 3, DBG_F32(VV_POS + 4), gdl_bits_float(0xBF000000u),
                                             gdl_bits_float(VV_ARG_MIN), gdl_bits_float(VV_ARG_MAX));
    }
}

/* The position goes into the node (+0x60 .. +0x68). */
static inline void vv_node_position(void)
{
    gaddr node = DBG_U32(VV_NODE);

    DBG_U32(node + 0x60) = DBG_U32(VV_POS);
    DBG_U32(node + 0x64) = DBG_U32(VV_POS + 4);
    DBG_U32(node + 0x68) = DBG_U32(VV_POS + 8);
}

/* Texture override of the node: on while bit 1 of the game flags is set, switched off once when it clears. */
static inline void vv_texture_override(void)
{
    if (DBG_U32(VV_GAME_FLAGS) & 2u) {
        gdl_call_i4(FN_VV_NODE_TEXOVR, DBG_U32(VV_NODE), 0xFFFFFFFEu, DBG_U32(VV_TEXOVR_ID), 1);
        DBG_U32(VV_TEXOVR_ON) = 1;
    } else if (DBG_U32(VV_TEXOVR_ON) != 0) {
        gdl_call_i4(FN_VV_NODE_TEXOVR, DBG_U32(VV_NODE), 0xFFFFFFFFu, 0, 1);
        DBG_U32(VV_TEXOVR_ON) = 0;
    }
}

/* Row of tabs along line 2: "M%d " / "%d " for every entry of the first list, the selected one highlighted. */
static inline void vv_tab_list(gaddr text, gaddr format, uint32_t step, gaddr count, gaddr selected)
{
    int32_t i = 0;
    uint32_t column = 0;

    if (0 < DBG_I32(count)) {
        do {
            vv_sprintf(text, format, (uint32_t)i);
            vv_row(((uint32_t)i ^ DBG_U32(selected)) == 0 ? 0x1800u : 0x1C00u, column, 2, text);
            i++;
            column += step;
        } while (i < DBG_I32(count));
    }
}

/* The name of the selected entry (48-byte records at 0x80244F40) right-aligned on line 3, when it has one. */
static inline void vv_name_line(int32_t index)
{
    uint32_t name = 0x80244F40u + (uint32_t)index * 48u;

    if (name != 0 && GVAR(uint8_t, name) != 0) {
        uint32_t length = gdl_strlen(GPTR(const char, name));

        vv_row(0x1800, 0x3Du - length, 3, name);
    }
}

#endif
