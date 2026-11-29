/* Animation state: which sequence an entity plays, at which frame, and the
 * blend from the previous sequence.  Time is the animation clock
 * G_ANIM_TIME (seconds); one animation frame lasts rate * G_ANIM_FRAME_TIME. */
#include "gdl_fp.h"
#include "anim.h"
#include "anim_fp_events.h" /* FP instructions that can trap report at their original address */

/* C.LT.S a < b at pc: the event, then the ordered comparison */
static int anim_fp_lt_event(float a, float b, uint32_t pc)
{
    anim_fp_compare(a, b, pc);
    return a < b;
}

/* NMSUB.S fd = -(fs * ft - fr) at pc: the product rounded, then the subtraction, then the sign flipped; one event
 * with the causes of both steps (as MADD.S in anim_fp_events.h) */
static float anim_fp_nmsub(float fs, float ft, float fr, uint32_t pc)
{
    const unsigned before = _mm_getcsr();
    unsigned flags;
    float v;

    _mm_setcsr(before & ~0x3Fu);
    v = anim_fp_host_sub(anim_fp_host_mul(fs, ft), fr);
    flags = _mm_getcsr() & 0x3Fu;
    _mm_setcsr(before);
    gdl_guest_fp_instruction(anim_fp_host_causes(flags) |
                             ((anim_fp_isnan(fs) || anim_fp_isnan(ft) || anim_fp_isnan(fr)) ? GDL_FP_INVALID : 0u), pc);
    return -v;
}

#define THIRTIETH gdl_bits_float(0x3D088889u) /* 0.033333335 */

static inline AnimSeq *anim_seq(const AnimState *anim, int32_t index)
{
    return GPTR(AnimSeq, anim->seqs + (uint32_t)index * 0x30u);
}

/* 0x8006B8C8
 * Show one frame of a sequence without playing it: frame_lo, or a point
 * between frame_lo and frame_hi (t = 0..1) when frame_hi is larger.  The
 * frame is limited to the sequence.  Returns 0 when the sequence does not
 * exist. */
int32_t AnimSetFrame(AnimState *anim, int32_t seq, int32_t frame_lo, int32_t frame_hi, float t)
{
    float frame, last;

    if (!(seq < anim->seq_count))
        return 0;
    if (seq != anim->seq) {
        float now = anim->now;
        anim->seq = (int16_t)seq;
        anim->start_time = now;
    }
    {
        uint16_t frames = (uint16_t)anim_seq(anim, anim->seq)->frames;
        anim->blend = 0.0f;
        anim->frames = (int16_t)frames;
    }
    /* every FP instruction reports at its raw PC (anim_fp_events.h): a NaN or huge t traps at the madd.s */
    if (frame_lo < frame_hi) {
        const float lo = anim_fp_cvt_s_w(frame_lo, 0x8006B92Cu);

        frame = anim_fp_madd(anim_fp_cvt_s_w(frame_hi - frame_lo, 0x8006B938u), t, lo, 0x8006B940u);
    } else {
        frame = anim_fp_cvt_s_w(frame_lo, 0x8006B948u);
    }
    anim->frame = frame;
    last = anim_fp_cvt_s_w(anim->frames - 1, 0x8006B960u);
    anim_fp_compare(last, anim->frame, 0x8006B964u);
    if (last < anim->frame)
        anim->frame = last;
    anim_fp_compare(anim->frame, 0.0f, 0x8006B978u);
    if (anim->frame < 0.0f)
        anim->frame = 0.0f;
    anim->blend_end = 0.0f;
    anim->dirty = 1;
    AnimSelectData(anim);
    return 1;
}

/* 0x8006B9A4
 * Show a frame of sequence seq blended with the pose left by from_seq:
 * blend is the weight of the old pose.  With no blend, or when both
 * sequences are the same, this is AnimSetFrame(from_seq, frame_plain). */
int32_t AnimBlendTo(AnimState *anim, int32_t from_seq, int32_t seq, int32_t frame_plain, int32_t frame, float blend)
{
    float f, last;

    if (!(seq < anim->seq_count))
        return 0;
    anim_fp_compare(blend, 0.0f, 0x8006B9C4u); /* a NaN blend traps here */
    if (blend == 0.0f || from_seq == seq)
        return AnimSetFrame(anim, from_seq, frame_plain, frame_plain, 0.0f);
    f = anim_fp_cvt_s_w(frame, 0x8006B9F4u);
    if (seq != anim->seq) {
        float now = anim->now;
        anim->seq = (int16_t)seq;
        anim->start_time = now;
    }
    {
        uint16_t frames = (uint16_t)anim_seq(anim, anim->seq)->frames;
        anim->blend = blend;
        anim->blend_end = 1.0f;
        anim->frame = f;
        anim->frames = (int16_t)frames;
    }
    last = anim_fp_cvt_s_w(anim->frames - 1, 0x8006BA50u);
    anim_fp_compare(last, f, 0x8006BA54u);
    anim->dirty = 1;
    if (last < f)
        anim->frame = last;
    anim_fp_compare(anim->frame, 0.0f, 0x8006BA68u);
    if (anim->frame < 0.0f)
        anim->frame = 0.0f;
    AnimSelectData(anim);
    return 1;
}

/* 0x8006BA8C
 * AnimSetFrame for one exact frame. */
int32_t AnimSetFrameExact(AnimState *anim, int32_t seq, int32_t frame)
{
    return AnimSetFrame(anim, seq, frame, frame, 0.0f);
}

/* 0x8006BAAC
 * Advance a playing animation to the current time.  Returns 1 when the
 * frame or the blend weight was updated, 0 when there is nothing to play or
 * the sequence has ended, and 15 when a looping sequence has wrapped (the
 * caller steps again). */
int32_t AnimStep(gaddr anim_addr)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    AnimState *anim = GPTR(AnimState, anim_addr);
    uint16_t status;
    int16_t seq, frames;
    float duration, inverse, now, blend_end, t, last;

    if (anim_addr == 0)
        return 0;
    status = anim->status;
    if ((status & 0xFF) == 0xFF) {
        if (!(status & 0x100))
            return 0;
        anim->status = status & 0xFF00;
    }
    anim->now = GVAR(float, G_ANIM_TIME);
    if ((int8_t)anim->dirty == 2)
        anim->dirty = 0;
    if (anim->playing == 0)
        return 0;
    seq = anim->seq;
    frames = anim_seq(anim, seq)->frames;
    if (frames == 0) {
        status = anim->status;
        now = anim->now;
        anim->playing = 0;
        anim->status = status | 0xFF;
        anim->start_time = now;
        return 0;
    }
    /* every FP instruction reports at its address (anim_fp_events.h); the div.s of the inverse sits in the delay
     * slot of the blend test, so it runs after the c.lt.s on both paths */
    duration = anim_fp_mul(anim->rate, GVAR(float, G_ANIM_FRAME_TIME), 0x8006BB6Cu);
    blend_end = anim->blend_end;
    now = anim->now;
    anim_fp_compare(now, blend_end, 0x8006BB7Cu);
    inverse = anim_fp_div(1.0f, duration, 0x8006BB84u);
    if (now < blend_end) {
        float start = anim->start_time, num, den;
        num = anim_fp_sub(now, start, 0x8006BB8Cu);
        den = anim_fp_sub(blend_end, start, 0x8006BB90u);
        anim->blend = anim_fp_div(num, den, 0x8006BB94u);
        return 1;
    }
    if (anim->prev_seq != seq) {
        /* first step after the blend: the clock restarts so that the current frame is kept */
        float frame = anim->frame;
        uint16_t cur;
        anim->dirty = 1;
        cur = (uint16_t)anim->seq;
        anim->blend_end = 0.0f;
        anim->blend = 0.0f;
        anim->start_time = anim_fp_nmsub(frame, duration, now, 0x8006BBC0u);
        anim->prev_seq = (int16_t)cur;
    }
    {
        float elapsed = anim_fp_sub(anim->now, anim->start_time, 0x8006BBD4u);
        t = gdl_call_f1(FN_FLOORF, anim_fp_madd(elapsed, inverse, 0.5f, 0x8006BBE4u));
    }
    last = anim_fp_add(anim_fp_cvt_s_w(frames - 1, 0x8006BBF0u), 0.5f, 0x8006BBF4u);
    anim_fp_compare(last, t, 0x8006BBFCu);
    if (last <= t) {
        /* past the last frame */
        status = anim->status | 0xFF;
        anim->status = status;
        if (anim->looping != 0) {
            now = anim->now;
            anim->dirty = 1;
            anim->status = status | 0x100;
            anim->start_time = now;
            return 15;
        }
        anim->status = status & 0xFEFF;
        anim->blend = 0.0f;
        return 0;
    }
    anim_fp_compare(0.0f, t, 0x8006BC54u);
    if (!(0.0f <= t))
        t = 0.0f;
    anim->frame = t;
    return 1;
}

/* 0x8006BC7C
 * Start sequence seq at frame, blending from the current pose over blend
 * seconds (0 = cut).  An unknown sequence is reported and replaced by
 * sequence 0.  Returns 0 only when the animation has no sequences. */
int32_t AnimInit(AnimState *anim, int32_t seq, int32_t frame, float blend, int32_t playing)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    AnimSeq *s;
    uint16_t frames, loop, prev, status;
    int16_t fps;
    float now, f, duration;
    int32_t count = anim->seq_count;

    if (!(seq < count)) {
        gdl_call_i4(FN_DEBUG_PRINTF, STR_INIT_ANIM_SEQ, (uint32_t)seq, (uint32_t)(count - 1), gdl_fbits(blend));
        seq = 0;
        if (!(anim->seq_count > 0))
            return 0;
    }
    now = GVAR(float, G_ANIM_TIME);
    s = anim_seq(anim, seq);
    anim->playing = (int16_t)playing;
    anim->now = now;
    frames = (uint16_t)s->frames;
    fps = s->fps;
    loop = (uint16_t)s->loop;
    /* every FP instruction reports at its address (anim_fp_events.h); the frame is stored before the blend test,
     * and the mul.s of the duration sits in its delay slot */
    if (fps > 0) {
        float r = anim_fp_mul(anim_fp_cvt_s_w(fps, 0x8006BD20u), THIRTIETH, 0x8006BD24u);
        anim->rate = anim_fp_mul(r, anim->speed, 0x8006BD2Cu);
    } else {
        anim->rate = anim->speed;
    }
    if ((int16_t)frames < frame)
        frame = 0;
    f = anim_fp_cvt_s_w(frame, 0x8006BD64u);
    anim->frame = f;
    anim_fp_compare(blend, 0.0f, 0x8006BD6Cu);
    duration = anim_fp_mul(anim->rate, GVAR(float, G_ANIM_FRAME_TIME), 0x8006BD74u);
    if (blend == 0.0f) {
        now = anim->now;
        anim->blend_end = 0.0f;
        anim->start_time = anim_fp_nmsub(f, duration, now, 0x8006BDB0u);
    } else {
        float end = anim_fp_add(anim->now, blend, 0x8006BD7Cu);
        float start = anim_fp_nmsub(f, duration, anim->now, 0x8006BD90u);
        start = anim_fp_sub(start, THIRTIETH, 0x8006BD94u);
        end = anim_fp_sub(end, THIRTIETH, 0x8006BD98u);
        anim->start_time = start;
        anim->blend_end = end;
    }
    prev = (uint16_t)anim->seq;
    status = anim->status;
    anim->dirty = 1;
    anim->blend = 0.0f;
    anim->seq = (int16_t)seq;
    anim->looping = (int16_t)loop;
    anim->frames = (int16_t)frames;
    anim->prev_seq = (int16_t)prev;
    anim->status = status & 0xF000;
    return 1;
}

/* 0x8006BE00
 * Per-frame update of an animation: step it, and start sequence seq when the
 * mode asks for it:
 *   0  when the current sequence has ended and seq is a different one
 *   1  when the current sequence has ended
 *   2  when it has ended or seq is a different one
 *   other values: always
 * Result bits: 1 a sequence was started, 2 the animation is (or was) at its
 * end, 4 the previous sequence had ended and loops or is seq itself,
 * 8 the sequence that was left carries root motion. */
int32_t AnimAdvance(AnimState *anim, int32_t seq, int32_t frame, float blend, int32_t mode)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr anim_addr = gdl_guest(anim);
    int32_t result = 0, restart = 0, stepped, ended;
    int16_t old_seq, old_looping;

    AnimSelectData(anim);
    stepped = AnimStep(anim_addr);
    ended = (anim->status & 0xFF) == 0xFF;
    old_seq = anim->seq;
    old_looping = anim->looping;
    if (mode == 1) {
        restart = ended;
    } else if (mode == 0) {
        if (ended)
            restart = seq != old_seq;
    } else if (mode == 2) {
        if (ended || seq != old_seq)
            restart = 1;
    } else {
        restart = 1;
    }
    if (restart) {
        int32_t ok;
        /* every FP instruction of its own reports at its address (anim_fp_events.h) */
        if (!ended || anim_fp_lt_event(anim->start_time, anim_fp_sub(anim->now, THIRTIETH, 0x8006BF04u), 0x8006BF0Cu))
            anim->start_time = anim_fp_sub(anim->now, THIRTIETH, 0x8006BF28u);
        ok = AnimInit(anim, seq, frame, blend, 1);
        if (!(ok > 0))
            gdl_call_i4(FN_FATAL_ERROR, STR_INIT_ANIM_FAILED, (uint32_t)ok, (uint32_t)seq, (uint32_t)(int32_t)anim->seq_count);
        if (anim_seq(anim, old_seq)->flags & 1)
            result |= 8;
        result |= 1;
    }
    if ((result & 1) || stepped == 15) {
        if (AnimStep(anim_addr) == 15)
            AnimStep(anim_addr);
    }
    if (result != 0) {
        if (ended || (anim->status & 0xFF) == 0xFF)
            result |= 2;
    }
    if (old_looping != 0 || seq == old_seq) {
        if (ended)
            result |= 4;
    }
    return result;
}

/* 0x8006C0E0
 * Reset an animation state (speed 1) and, when it has data, start
 * sequence 0. */
void AnimStateReset(AnimState *anim, int32_t mirror)
{
    gaddr data = anim->data;

    anim->seq = 0;
    anim->frames = 0;
    anim->dirty = 1;
    anim->mirror = (uint8_t)mirror;
    anim->blend = 0.0f;
    anim->frame = 0.0f;
    anim->prev_seq = 0;
    anim->playing = 0;
    anim->start_time = 0.0f;
    anim->blend_end = 0.0f;
    anim->now = 0.0f;
    anim->looping = 0;
    anim->status = 0;
    anim->speed = 1.0f;
    anim->rate = 1.0f;
    if (data != 0)
        AnimInit(anim, 0, 0, 0.0f, 1);
}
