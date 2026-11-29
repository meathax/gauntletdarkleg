/* Animation key decoder: the key-frame stream of one node (rotation,
 * translation and scale tracks) for the current frame.  Module anim. */
#include "gdl_fp.h"
#include "anim.h"
#include "anim_fp_events.h" /* every FP instruction of the decoder is reported at its raw PC */

static inline float anim_from_bits(uint32_t u) { return gdl_bits_float(u); }

/* The channel masks: nine words, three per track (rotation, translation,
 * scale); a channel is present in a track when its bit is set in the flags
 * (the flags are used as a sign-extended halfword). */
static inline int32_t channel_mask(int32_t index) { return (int32_t)GVAR(uint32_t, G_ATREE_CHANNEL_MASKS + 4u * (uint32_t)index); }

/* Three consecutive channels of one track read from a float stream: a missing
 * channel takes the default.  Returns the number of channels read. */
static int32_t unpack3(uint32_t *dst, int32_t first_mask, int32_t flags, const uint32_t *src, uint32_t dflt)
{
    int32_t used = 0;

    for (int32_t i = 0; i < 3; i++) {
        if ((flags & channel_mask(first_mask + i)) == 0) {
            dst[i] = dflt;
        } else {
            dst[i] = src[used];
            used++;
        }
    }
    return used;
}

/* Delta tracks: every present channel adds an entry of a table, selected by
 * one byte of the key record, to the value already in dst.  Returns the
 * number of bytes used so far. */
static int32_t add3(float *dst, int32_t first_mask, int32_t flags, const uint8_t *rec, int32_t used, const float *table,
                    uint32_t add_pc)
{
    for (int32_t i = 0; i < 3; i++) {
        if ((flags & channel_mask(first_mask + i)) != 0) {
            dst[i] = anim_fp_add(dst[i], table[rec[used]], add_pc);
            used++;
        }
    }
    return used;
}

static void copy3(void *dst, const void *src)
{
    uint32_t *d = (uint32_t *)dst;
    const uint32_t *s = (const uint32_t *)src;

    d[0] = s[0];
    d[1] = s[1];
    d[2] = s[2];
}

/* One absolute key record (rotation, translation, scale) into three
 * 3-float destinations. */
static void load_absolute(uint32_t *rot, uint32_t *pos, uint32_t *scale, int32_t flags, gaddr rec)
{
    const uint32_t *p = GPTR(uint32_t, rec);
    int32_t used = unpack3(rot, 0, flags, p, 0u);

    used += unpack3(pos, 3, flags, p + used, 0u);
    unpack3(scale, 6, flags, p + used, 0x3F800000u);
}

/* One delta key record added to three 3-float values; the add.s of each track reports at the raw PC of the copy
 * in the caller (forward or backward key search). */
static void load_delta(float *rot, float *pos, float *scale, int32_t flags, gaddr rec, const uint32_t add_pc[3])
{
    const uint8_t *p = GPTR(uint8_t, rec);
    int32_t used = add3(rot, 0, flags, p, 0, GPTR(float, GVAR(uint32_t, G_ANIM_CUR_KEYS_A)), add_pc[0]);

    used = add3(pos, 3, flags, p, used, GPTR(float, GVAR(uint32_t, G_ANIM_CUR_KEYS_B)), add_pc[1]);
    add3(scale, 6, flags, p, used, GPTR(float, GVAR(uint32_t, G_ANIM_CUR_KEYS_C)), add_pc[2]);
}

static const uint32_t DELTA_ADD_FORWARD[3] = { 0x8006C910u, 0x8006C974u, 0x8006C9DCu };
static const uint32_t DELTA_ADD_BACKWARD[3] = { 0x8006CC74u, 0x8006CCD8u, 0x8006CD40u };

/* C.LT.S / C.LE.S / C.EQ.S of a and b at pc (Invalid for a NaN operand), then the condition */
static inline int dec_lt(float a, float b, uint32_t pc) { anim_fp_compare(a, b, pc); return a < b; }
static inline int dec_le(float a, float b, uint32_t pc) { anim_fp_compare(a, b, pc); return a <= b; }
static inline int dec_eq(float a, float b, uint32_t pc) { anim_fp_compare(a, b, pc); return a == b; }

/* The key record number n: words (absolute tracks) or bytes (delta tracks). */
static inline gaddr record_address(gaddr data, int32_t n, uint32_t stride, int delta)
{
    uint32_t offset = (uint32_t)n * stride;

    return delta ? data + offset : data + (offset << 2);
}

/* 0x8006C2AC
 * Decode the key frames of one node for the given frame into the current
 * rotation / translation / scale of the pose.
 *   flags   0x4000: one constant key at the start of the data, present
 *           channels only; 0x2000: the key records are byte indices into
 *           three delta tables, added to the previous key; 0x0007 / 0x0070 /
 *           0x0700: rotation / translation / scale channels present.
 *   keys    bit array (one bit per frame) of the frames that have a key,
 *           followed by the key records
 *   stride  size of a key record in words (delta tracks: bytes)
 * The pose keeps the frame numbers of the two keys around the frame
 * (key_index = earlier A, key_time = later B) and the number of records used
 * up to the later one (key_index2); the values are interpolated between the
 * two keys (angles only when they are less than a quarter turn apart) and
 * the final angles are brought into the range of pi.  The result is the
 * original's v0 on return: the record counter stored in the pose (0 for a
 * constant track and when nothing is done), which AtreePoseDecode_d1dc passes on.
 * Every FP instruction (compares, int-to-float conversions, add/sub/mul/div/madd) reports at its raw PC in the
 * original order (anim_fp_events.h): a NaN frame traps at the first compare 0x8006C450, a NaN key value at the
 * instruction that reads it, before the store that follows it. */
int32_t AtreePoseDecode(AtreePose *pose, gaddr keys, uint32_t flags, uint32_t stride, float frame, int32_t frames)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const int32_t fl = (int16_t)flags;
    const int delta = (flags & 0x2000u) != 0;
    int32_t key_a = pose->key_index;
    int32_t key_b = (int32_t)pose->key_time;
    int32_t counter = pose->key_index2;
    gaddr data;
    float f = frame;

    if (flags & 0x4000u) {
        const uint32_t *p = GPTR(uint32_t, keys);
        int32_t used = unpack3((uint32_t *)pose->rot, 0, fl, p, 0u);

        used += unpack3((uint32_t *)pose->pos, 3, fl, p + used, 0u);
        unpack3((uint32_t *)pose->scale, 6, fl, p + used, 0x3F800000u);
        pose->key_index = 0;
        return 0;
    }

    data = keys + ((uint32_t)((int32_t)((uint32_t)frames + 0x1Fu) >> 5) << 2);

    if (dec_eq(f, 0.0f, 0x8006C450u)) {
        if (key_a == 0 && key_b == 0)
            return 0;
        load_absolute((uint32_t *)pose->rot_key[0], (uint32_t *)pose->pos_key[0], (uint32_t *)pose->scale_key[0], fl, data);
        copy3(pose->rot, pose->rot_key[0]);
        copy3(pose->rot_key[1], pose->rot_key[0]);
        copy3(pose->pos, pose->pos_key[0]);
        copy3(pose->pos_key[1], pose->pos_key[0]);
        copy3(pose->scale, pose->scale_key[0]);
        copy3(pose->scale_key[1], pose->scale_key[0]);
        pose->key_index = 0;
        pose->key_time = 0;
        pose->key_index2 = delta ? -1 : 0;
        return pose->key_index2;
    }

    if (key_a < 0) {
        /* first decode after a reset: both keys are the first record */
        load_absolute((uint32_t *)pose->rot_key[0], (uint32_t *)pose->pos_key[0], (uint32_t *)pose->scale_key[0], fl, data);
        copy3(pose->rot_key[1], pose->rot_key[0]);
        copy3(pose->pos_key[1], pose->pos_key[0]);
        copy3(pose->scale_key[1], pose->scale_key[0]);
        key_a = 0;
        key_b = 0;
        counter = delta ? -1 : 0;
    }
    if (delta)
        data += stride << 2;

    if (dec_lt(anim_fp_cvt_s_w(key_b, 0x8006C7ECu), f, 0x8006C7F0u)) {
        do {
            int32_t next;

            if (key_a < key_b) {
                copy3(pose->rot_key[0], pose->rot_key[1]);
                copy3(pose->pos_key[0], pose->pos_key[1]);
                copy3(pose->scale_key[0], pose->scale_key[1]);
                key_a = key_b;
            }
            next = AnimBitsNextSet(GPTR(uint32_t, keys), key_b, frames);
            if (next < 0) {
                f = anim_fp_cvt_s_w(key_b, 0x8006CB44u);
            } else {
                key_b = next;
                counter++;
                if (delta) {
                    load_delta(pose->rot_key[1], pose->pos_key[1], pose->scale_key[1], fl, record_address(data, counter, stride, 1),
                               DELTA_ADD_FORWARD);
                } else {
                    load_absolute((uint32_t *)pose->rot_key[1], (uint32_t *)pose->pos_key[1], (uint32_t *)pose->scale_key[1], fl,
                                  record_address(data, counter, stride, 0));
                }
            }
        } while (dec_lt(anim_fp_cvt_s_w(key_b, 0x8006CB4Cu), f, 0x8006CB50u));
    }

    if (dec_lt(f, anim_fp_cvt_s_w(key_a, 0x8006CB60u), 0x8006CB64u)) {
        do {
            int32_t prev;

            if (key_a < key_b) {
                copy3(pose->rot_key[1], pose->rot_key[0]);
                copy3(pose->pos_key[1], pose->pos_key[0]);
                copy3(pose->scale_key[1], pose->scale_key[0]);
                key_b = key_a;
            }
            prev = AnimBitsCount(GPTR(uint32_t, keys), key_a, &counter);
            if (prev < 0) {
                f = anim_fp_cvt_s_w(key_a, 0x8006CEB0u);
            } else {
                key_a = prev;
                if (delta) {
                    load_delta(pose->rot_key[0], pose->pos_key[0], pose->scale_key[0], fl, record_address(data, counter, stride, 1),
                               DELTA_ADD_BACKWARD);
                } else {
                    load_absolute((uint32_t *)pose->rot_key[0], (uint32_t *)pose->pos_key[0], (uint32_t *)pose->scale_key[0], fl,
                                  record_address(data, counter, stride, 0));
                }
            }
        } while (dec_lt(f, anim_fp_cvt_s_w(key_a, 0x8006CEB8u), 0x8006CEBCu));
    }

    if (key_b <= key_a ||
        !dec_lt(anim_from_bits(0x3E000000u), anim_fp_sub(anim_fp_cvt_s_w(key_b, 0x8006CED8u), f, 0x8006CEDCu), 0x8006CEE8u)) {
        copy3(pose->rot, pose->rot_key[1]);
        copy3(pose->pos, pose->pos_key[1]);
        copy3(pose->scale, pose->scale_key[1]);
    } else {
        int32_t span = key_b - key_a;
        float t, d;
        const float half_pi = anim_from_bits(0x3FC90FDBu);

        if (span < 0x100) {
            const float since = anim_fp_sub(f, anim_fp_cvt_s_w(key_a, 0x8006CF04u), 0x8006CF0Cu);

            t = anim_fp_mul(since, GVAR(float, G_ANIM_RECIP_TABLE + 4u * (uint32_t)span), 0x8006CF1Cu);
        } else {
            const float since = anim_fp_sub(f, anim_fp_cvt_s_w(key_a, 0x8006CF24u), 0x8006CF28u);

            t = anim_fp_div(since, anim_fp_cvt_s_w(span, 0x8006CF30u), 0x8006CF34u);
        }
        for (int i = 0; i < 3; i++) {
            d = anim_fp_sub(pose->rot_key[1][i], pose->rot_key[0][i], 0x8006CF68u);
            if (dec_lt(-half_pi, d, 0x8006CF6Cu) && dec_lt(d, half_pi, 0x8006CF78u))
                pose->rot[i] = anim_fp_madd(d, t, pose->rot_key[0][i], 0x8006CF88u);
            else
                pose->rot[i] = pose->rot_key[0][i];
        }
        for (int i = 0; i < 3; i++) {
            d = anim_fp_sub(pose->pos_key[1][i], pose->pos_key[0][i], 0x8006CFC4u);
            pose->pos[i] = anim_fp_madd(d, t, pose->pos_key[0][i], 0x8006CFD4u);
        }
        for (int i = 0; i < 3; i++) {
            d = anim_fp_sub(pose->scale_key[1][i], pose->scale_key[0][i], 0x8006D000u);
            pose->scale[i] = anim_fp_madd(d, t, pose->scale_key[0][i], 0x8006D010u);
        }
    }

    for (int i = 0; i < 3; i++) {
        float x = pose->rot[i];

        if (dec_lt(anim_from_bits(0x40490FDBu), x, 0x8006D0A0u))
            x = anim_fp_sub(x, anim_from_bits(0x40C90FDBu), 0x8006D0B0u);
        else if (dec_le(x, -anim_from_bits(0x40490FDBu), 0x8006D0B4u))
            x = anim_fp_add(x, anim_from_bits(0x40C90FDBu), 0x8006D0BCu);
        pose->rot[i] = x;
    }
    pose->key_index = key_a;
    pose->key_time = (uint32_t)key_b;
    pose->key_index2 = counter;
    return counter;
}
