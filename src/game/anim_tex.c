/* Animation of what a node shows: object swaps, texture changes and
 * texture-coordinate scrolling. */
#include "gdl_fp.h"
#include "anim.h"
#include "anim_fp_events.h" /* FP instructions report at their raw PCs */

/* C.LT.S / C.LE.S / C.EQ.S at pc (Invalid for a NaN operand), then the condition */
static inline int uv_lt(float a, float b, uint32_t pc) { anim_fp_compare(a, b, pc); return a < b; }
static inline int uv_le(float a, float b, uint32_t pc) { anim_fp_compare(a, b, pc); return a <= b; }
static inline int uv_eq(float a, float b, uint32_t pc) { anim_fp_compare(a, b, pc); return a == b; }

/* 0x8006EA98
 * Per-frame update of an object-swap node.  Its data is a table with one
 * record per sequence: an object id (negative: the node is hidden during
 * that sequence) and the range of frames, first .. first + count - 1, in
 * which the object advances one id per frame.  Outside the range object 0
 * is shown, unless the range is a single frame. */
void AtreeNodeObjectSwap(const uint32_t *slot, gaddr mbnode, int32_t seq, int32_t frame)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const AnimObjectSwap *e = GPTR(AnimObjectSwap, *slot + (uint32_t)seq * 0x28u);
    int32_t first, last;
    uint32_t object;

    if (e->object < 0) {
        gdl_call_i4(FN_MB_NODE_SET_FLAGS, mbnode, MB_NODE_NO_DRAW, 0, 0);
        return;
    }
    gdl_call_i4(FN_MB_NODE_CLEAR_FLAGS, mbnode, MB_NODE_NO_DRAW, 0, 0);
    first = e->first_frame;
    last = first + e->frame_count - 1;
    if (frame < first || last < frame) {
        object = 0;
        if (first == last)
            object = (uint32_t)e->object;
    } else {
        object = (uint32_t)e->object + (uint32_t)frame - (uint32_t)first;
    }
    gdl_call_i4(FN_MB_SET_OBJECT, mbnode, object, 0, 0);
}

/* 0x8006EB70
 * Position of a scrolling texture.  x is the time since the scroll started,
 * length its duration and ramp the time it takes to reach full speed and to
 * stop again (limited to length).  Returns the position, 0..1; *rest (if not
 * null) receives the distance still to go, in the same unit as the full
 * distance length / ramp.  With ramp 0 the scroll is a plain repeat: the
 * position is (frame mod length) / length and *rest is 0.  A length that
 * truncates to 0 divides by zero there, as in the original (break). */
float AnimUvScrollEval(int32_t frame, float x, float ramp, float length, float *rest)
{
    /* every FP instruction reports at its raw PC (anim_fp_events.h), in the original order: a NaN argument traps at
     * the first compare that reads it, a zero ramp-or-length division at its div.s */
    int clipped = 0;
    float pos, total, left;

    if (uv_lt(length, ramp, 0x8006EB80u)) {
        ramp = length;
        clipped = 1;
    }
    if (uv_eq(ramp, 0.0f, 0x8006EB98u)) {
        int32_t n = anim_fp_trunc_w_s(length, 0x8006EBA4u);
        pos = anim_fp_div(anim_fp_cvt_s_w(frame % n, 0x8006EBD8u), length, 0x8006EBE0u);
        left = 0.0f;
    } else if (uv_le(x, 0.0f, 0x8006EBE4u)) {
        pos = 0.0f;
        left = anim_fp_sub(pos, pos, 0x8006ECC8u);
    } else if (uv_lt(x, ramp, 0x8006EBF8u)) {
        /* speeding up */
        float inv = anim_fp_div(1.0f, ramp, 0x8006EC0Cu);
        float t = anim_fp_sub(x, 0.0f, 0x8006EC10u);
        float full = anim_fp_mul(length, inv, 0x8006EC14u);
        float c = -full; /* neg.s: no event (full is not a NaN here: that trapped at the mul.s) */
        c = anim_fp_add(c, c, 0x8006EC1Cu);
        full = anim_fp_sub(1.0f, full, 0x8006EC20u);
        t = anim_fp_mul(t, inv, 0x8006EC24u);
        full = anim_fp_sub(full, c, 0x8006EC28u);
        pos = anim_fp_madd(t, full, c, 0x8006EC30u);
        left = anim_fp_sub(1.0f, pos, 0x8006ECC8u);
    } else if (clipped) {
        pos = 0.0f;
        left = anim_fp_sub(1.0f, pos, 0x8006EC48u);
    } else if (uv_lt(x, length, 0x8006EC4Cu)) {
        /* full speed */
        float inv = anim_fp_div(1.0f, ramp, 0x8006EC60u);
        float t = anim_fp_div(anim_fp_sub(x, ramp, 0x8006EC64u), anim_fp_sub(length, ramp, 0x8006EC68u), 0x8006EC6Cu);
        float full = anim_fp_mul(length, inv, 0x8006EC70u);
        float a = anim_fp_sub(1.0f, full, 0x8006EC74u);
        float b = anim_fp_sub(full, 1.0f, 0x8006EC78u);
        float c = anim_fp_sub(0.0f, a, 0x8006EC7Cu);
        total = anim_fp_madd(t, b, 1.0f, 0x8006EC80u);
        pos = anim_fp_madd(t, c, a, 0x8006EC88u);
        left = anim_fp_sub(total, pos, 0x8006ECC8u);
    } else if (uv_lt(x, anim_fp_add(length, ramp, 0x8006EC54u), 0x8006EC8Cu)) {
        /* slowing down */
        float inv = anim_fp_div(1.0f, ramp, 0x8006ECA0u);
        pos = anim_fp_madd(anim_fp_sub(x, length, 0x8006ECA4u), inv, 0.0f, 0x8006ECA8u);
        total = anim_fp_mul(length, inv, 0x8006ECB0u);
        left = anim_fp_sub(total, pos, 0x8006ECC8u);
    } else {
        float inv = anim_fp_div(1.0f, ramp, 0x8006ECBCu);
        pos = 1.0f;
        total = anim_fp_mul(length, inv, 0x8006ECC4u);
        left = anim_fp_sub(total, pos, 0x8006ECC8u);
    }
    if (rest != 0)
        *rest = left;
    return pos;
}

/* 0x8006ECDC
 * Texture animation modes -2 and -3: scroll the texture coordinates of the
 * node along u (axis 0) or v (axis 1) for this animation frame.  The slot
 * argument is not used. */
void AtreeTexScrollApply(gaddr node, const AnimTexAnim *ta, int32_t frame, int32_t slot, int32_t axis)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float ramp = anim_fp_cvt_s_w(ta->step, 0x8006ECF8u);
    float x = anim_fp_cvt_s_w(frame - ta->first_frame, 0x8006ED1Cu);
    float length = anim_fp_cvt_s_w(ta->count, 0x8006ED28u);
    float rest, offset;
    gdl_guest_regs r = { { 0 } };

    (void)slot;
    offset = anim_fp_mul(AnimUvScrollEval(frame, x, ramp, length, &rest), 256.0f, 0x8006ED40u);
    r.a[0] = GPTR(AtreeNode, node)->mbnode;
    if (axis != 0) {
        r.a[1] = 0x3F800000u; /* u scale 1 */
        r.a[2] = 0;           /* u offset 0 */
        r.a[3] = gdl_fbits(rest);
        r.stack[0] = gdl_fbits(offset);
    } else {
        r.a[1] = gdl_fbits(rest);
        r.a[2] = gdl_fbits(offset);
        r.a[3] = 0x3F800000u; /* v scale 1 */
        r.stack[0] = 0;       /* v offset 0 */
    }
    r.stack[1] = 1;
    r.stack_words = 2;
    gdl_guest_call(FN_MB_UV_SCALE_ADD_NODE, &r);
}

/* 0x8006EDA4
 * Free-running scroll (see AnimFileTexAnimsTick): store the position for this
 * step in the u or v offset of a global scroll slot.  A negative count
 * scrolls the other way. */
void AnimUvScrollSlotSet(const AnimTexAnim *ta, int32_t frame, int32_t slot, int32_t axis)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    float sign = 1.0f;
    float length = anim_fp_cvt_s_w(ta->count, 0x8006EDD8u);
    float x = anim_fp_cvt_s_w(frame - ta->first_frame, 0x8006EDE4u);
    float pos;
    float *entry;

    if (uv_lt(length, 0.0f, 0x8006EDE8u)) {
        sign = -1.0f;
        length = -length;
    }
    pos = anim_fp_mul(sign, AnimUvScrollEval(frame, x, 0.0f, length, 0), 0x8006EE1Cu);
    entry = GPTR(float, G_UV_SCROLL_SLOTS + (uint32_t)slot * 16u);
    if (axis != 0)
        entry[3] = pos;
    else
        entry[1] = pos;
}

/* 0x8006F010
 * Advance the free-running texture animations of an animation file
 * (those whose first word is -1 and that have a target texture): every
 * `step` game ticks the animation moves one step, wrapping at |count|.  A
 * scroll writes its slot; a texture cycle loads the next texture image into
 * the target texture. */
void AnimFileTexAnimsTick(gaddr data_addr)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    AnimFile *data = GPTR(AnimFile, data_addr);
    int32_t i;

    if (data_addr == 0)
        return;
    for (i = 0; i < data->tex_anim_count; i++) {
        AnimTexAnim *ta = GPTR(AnimTexAnim, data->tex_anims + (uint32_t)i * 0x58u);
        int32_t count, target;

        if (ta->owner != -1)
            continue;
        if (ta->tex_target < 0)
            continue;
        if (ta->step > 0 && GVAR(uint32_t, G_GAME_TICK) % (uint32_t)ta->step != 0)
            continue;
        ta->current = ta->current + 1;
        count = ta->count;
        if (count < 0)
            count = -count;
        if (!(ta->current < count))
            ta->current = 0;
        if (ta->tex_base == -2) {
            AnimUvScrollSlotSet(ta, ta->current, ta->slot, 0);
        } else if (ta->tex_base == -3) {
            AnimUvScrollSlotSet(ta, ta->current, ta->slot, 1);
        } else {
            uint32_t source = (uint32_t)(ta->tex_base + ta->current);
            target = ta->tex_target;
            if (!(target < 0)) {
                uint32_t record = gdl_call_i4(FN_MB_TEXTURE_RECORD, source, 0, 0, 0);
                gdl_call_i4(FN_MB_TEXTURE_REPLACE, (uint32_t)target, record, 0, 0);
            }
        }
    }
}
