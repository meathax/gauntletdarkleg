/* Skeletal animation: small helpers of the animation state and of the
 * animation tree (atree) node pool. */
#include "gdl_fp.h"
#include "anim.h"
#include "anim_fp_events.h"

static inline float anim_from_bits(uint32_t u) { return gdl_bits_float(u); }

/* 0x8006B578
 * Make the key-frame tables of this animation the current ones: the three
 * table pointers of its data header are copied to the globals the key
 * decoder reads. */
void AnimSelectData(const AnimState *anim)
{
    const uint32_t *header = GPTR(uint32_t, anim->data);

    GVAR(uint32_t, G_ANIM_CUR_KEYS_A) = header[0];
    GVAR(uint32_t, G_ANIM_CUR_KEYS_B) = header[1];
    GVAR(uint32_t, G_ANIM_CUR_KEYS_C) = header[2];
}

/* 0x8006B554
 * Returns the constant 2 (no caller found). */
int32_t return_2_anim_b554(void)
{
    return 2;
}

/* 0x8006B55C
 * First halfword of the entry that the current sequence of an animation
 * state selects in the table whose address is the first word of `table`
 * (8 bytes per entry; no caller found). */
uint32_t anim_8006b55c(const gaddr *table, const AnimState *anim)
{
    return GPTR(uint16_t, *table + (uint32_t)((int32_t)anim->seq * 8))[0];
}

/* 0x8006C04C
 * Pause an animation: the time it has been running (animation clock minus
 * its start time) is kept in `now` and `playing` is cleared. */
void AnimPause(AnimState *anim)
{
    float t = GVAR(float, G_ANIM_TIME) - anim->start_time;

    anim->playing = 0;
    anim->now = t;
}

/* 0x8006C068
 * Resume a paused animation: the start time is moved so that the elapsed
 * time kept in `now` is preserved, and `playing` is set. */
void AnimResume(AnimState *anim)
{
    float t = GVAR(float, G_ANIM_TIME) - anim->now;

    anim->playing = 1;
    anim->start_time = t;
}

/* 0x8006C040
 * True when the byte at +0x36 of the object is not zero. */
int32_t AnimIsBusy_c040(const uint8_t *obj)
{
    return obj[0x36] != 0;
}

/* 0x8006C088
 * Turn the five file offsets at the start of an animation data header into
 * addresses (offset + address of the header) and copy the two plain words
 * after them.  The result goes to dst, or back into the header when dst is
 * null; returns where it went. */
gaddr AnimDataRelocate(gaddr src, gaddr dst)
{
    const uint32_t *s = GPTR(uint32_t, src);
    uint32_t *d = dst ? GPTR(uint32_t, dst) : GPTR(uint32_t, src);

    d[0] = s[0] + src;
    d[1] = s[1] + src;
    d[2] = s[2] + src;
    d[3] = s[3] + src;
    d[4] = s[4] + src;
    d[5] = s[5];
    d[6] = s[6];
    return dst ? dst : src; /* v0 of the original: callers (WorldFileBind) use it */
}

/* 0x8006C188
 * Fill the reciprocal table: entry 0 is 0, entry i is 1/i for i = 1..255. */
void AnimBuildReciprocalTable(void)
{
    float *table = GPTR(float, G_ANIM_RECIP_TABLE);
    uint32_t i;

    GVAR(uint32_t, G_ANIM_RECIP_TABLE) = 0;
    for (i = 1; i < 0x100; i++)
        table[i] = 1.0f / (float)(int32_t)i;
}

/* 0x8006C15C
 * Start-up of the animation system: the animation frame time is 1/30 s. */
void AnimSystemInit(void)
{
    GVAR(uint32_t, G_ANIM_FRAME_TIME) = 0x3D088889u; /* 0.033333335 */
    AnimBuildReciprocalTable();
}

/* 0x8006C1CC
 * Index of the next set bit after index in a bit array of count bits, or -1. */
int32_t AnimBitsNextSet(const uint32_t *bits, int32_t index, int32_t count)
{
    int32_t i = index + 1;
    int32_t bit = i;
    uint32_t word;

    if (!(i < count))
        return -1;
    while (!(bit < 32)) {
        bits++;
        bit -= 32;
        count -= 32;
    }
    word = *bits;
    for (;;) {
        if (word & (1u << (bit & 31)))
            return i;
        bit++;
        if (!(bit < count))
            return -1;
        i++;
        if (!(bit < 32)) {
            bits++;
            word = *bits;
            bit -= 32;
            count -= 32;
        }
    }
}

/* 0x8006C24C
 * Count the set bits among the first count bits of a bit array.  The number
 * is stored to *out_set; the index of the last set bit (0 when there is
 * none) is returned.  The word after a full 32 bits is loaded before the
 * end test, as in the original. */
int32_t AnimBitsCount(const uint32_t *bits, int32_t count, int32_t *out_set)
{
    int32_t last = 0, set = 0, i = 0, bit = 0;
    uint32_t word = *bits;

    while (i < count) {
        if (word & (1u << bit)) {
            last = i;
            set++;
        }
        bit++;
        i++;
        if (!(bit < 32)) {
            bits++;
            word = *bits;
            bit = 0;
        }
    }
    *out_set = set;
    return last;
}

/* 0x8006D118
 * Blend three angles: out = from + t * (to - from), taking the short way
 * round (the difference is brought into (-pi, pi]).  Equal components are
 * copied unchanged.  Every FP instruction is reported at its raw PC (anim_fp_events.h). */
void AnimLerpAngles3(float t, const float *from, const float *to, float *out)
{
    const float pi = anim_from_bits(0x40490FDBu);
    const float two_pi = anim_from_bits(0x40C90FDBu);
    const float minus_pi = anim_from_bits(0xC0490FDBu);
    int i;

    for (i = 0; i < 3; i++) {
        float a = from[i];
        float d = to[i];
        anim_fp_compare(a, d, 0x8006D148u);                 /* c.eq.s */
        if (a == d) {
            out[i] = a;
        } else {
            d = anim_fp_sub(d, a, 0x8006D154u);
            anim_fp_compare(pi, d, 0x8006D158u);            /* c.lt.s pi, d */
            if (pi < d)
                d = anim_fp_sub(d, two_pi, 0x8006D160u);
            anim_fp_compare(d, minus_pi, 0x8006D164u);      /* c.le.s d, -pi */
            if (d <= minus_pi)
                d = anim_fp_add(d, two_pi, 0x8006D16Cu);
            out[i] = anim_fp_madd(t, d, a, 0x8006D170u);    /* madd.s: t * d + a */
        }
    }
}

/* 0x8006D198
 * Blend three values: out = from + t * (to - from).  Equal components are
 * copied unchanged.  Every FP instruction is reported at its raw PC (anim_fp_events.h). */
void AnimLerpVec3(float t, const float *from, const float *to, float *out)
{
    int i;

    for (i = 0; i < 3; i++) {
        float a = from[i];
        float d = to[i];
        anim_fp_compare(a, d, 0x8006D1A4u);                 /* c.eq.s */
        if (a == d)
            out[i] = a;
        else
            out[i] = anim_fp_madd(t, anim_fp_sub(d, a, 0x8006D1B0u), a, 0x8006D1B4u); /* sub.s, madd.s */
    }
}

/* Copy three words (floats are moved as bit patterns). */
static inline void copy3(float *dst, const uint32_t *src)
{
    uint32_t *d = (uint32_t *)dst;
    d[0] = src[0];
    d[1] = src[1];
    d[2] = src[2];
}
static inline void zero3(float *dst)
{
    uint32_t *d = (uint32_t *)dst;
    d[0] = 0;
    d[1] = 0;
    d[2] = 0;
}

/* 0x8006D204
 * Initialise the pose of a key-framed node: no key decoded, rotation and
 * translation zero, scale the default. */
void AtreePoseInit(AtreePose *pose, gaddr track)
{
    const uint32_t *scale = GPTR(uint32_t, G_VEC3_DEFAULT_SCALE);

    pose->track = track;
    pose->key_index = -1;
    pose->key_time = 0;
    pose->key_index2 = -1;
    zero3(pose->rot_prev);
    zero3(pose->rot);
    zero3(pose->rot_key[1]);
    zero3(pose->rot_key[0]);
    zero3(pose->pos_prev);
    zero3(pose->pos);
    zero3(pose->pos_key[1]);
    zero3(pose->pos_key[0]);
    copy3(pose->scale_prev, scale);
    copy3(pose->scale, scale);
    copy3(pose->scale_key[1], scale);
    copy3(pose->scale_key[0], scale);
}

/* 0x8006D2E4
 * Put a pose back to rest (current and previous values only) and restart
 * the key search. */
void AtreePoseReset(AtreePose *pose)
{
    const uint32_t *scale = GPTR(uint32_t, G_VEC3_DEFAULT_SCALE);

    zero3(pose->rot_prev);
    zero3(pose->rot);
    zero3(pose->pos_prev);
    zero3(pose->pos);
    copy3(pose->scale_prev, scale);
    copy3(pose->scale, scale);
    pose->key_index = -1;
    pose->key_time = 0;
}

/* 0x8006D61C
 * The node whose sibling link points at node, or 0 when node is the first
 * of its list.  A node with a parent is looked up among the children of the
 * parent; a root node in the list that starts at list.  A node that has a
 * parent must be in the child list of that parent (the search does not
 * stop at the end of the list). */
gaddr AtreeNodePrevSibling(gaddr node, gaddr list)
{
    gaddr parent = GPTR(AtreeNode, node)->parent;
    gaddr cur, next;

    if (parent != 0) {
        cur = GPTR(AtreeNode, parent)->child;
        if (cur == node)
            return 0;
        while (GPTR(AtreeNode, cur)->sibling != node)
            cur = GPTR(AtreeNode, cur)->sibling;
        return cur;
    }
    cur = list;
    while (cur != 0) {
        next = GPTR(AtreeNode, cur)->sibling;
        if (next == 0)
            return 0;
        if (next == node)
            return cur;
        cur = next;
    }
    return 0;
}

/* 0x8006D684
 * Last node of a sibling list.  The walk also stops at a link that points
 * back to the first node. */
gaddr AtreeNodeLastSibling(gaddr node)
{
    gaddr cur = node, next;

    while ((next = GPTR(AtreeNode, cur)->sibling) != 0 && next != node)
        cur = next;
    return cur;
}

/* 0x8006D6B4
 * Attach a node below parent, as the last child; without a parent the node
 * is appended to the root list that starts at list (if there is one). */
void AtreeNodeLink(gaddr node, gaddr parent, gaddr list)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr head;

    GPTR(AtreeNode, node)->parent = parent;
    if (parent == 0) {
        head = list;
        if (head == 0)
            return;
    } else {
        head = GPTR(AtreeNode, parent)->child;
        if (head == 0) {
            GPTR(AtreeNode, parent)->child = node;
            return;
        }
    }
    GPTR(AtreeNode, AtreeNodeLastSibling(head))->sibling = node;
}

/* 0x8006DAE0
 * After an animation file is loaded: the texture-animation field of every
 * sequence holds an index; make it the address of that record (0x58 bytes
 * each, from base). */
void AnimSeqsResolveTexAnims(AnimSeq *seqs, int32_t count, gaddr base)
{
    int32_t i;

    for (i = 0; i < count; i++)
        seqs[i].tex_anims = base + seqs[i].tex_anims * 0x58u;
}

/* 0x8006E784
 * Forget every animation tree: empty node pool, no atrees, 20 slots cleared. */
void AtreeSystemReset(void)
{
    uint32_t *slots = GPTR(uint32_t, G_ATREE_SLOTS);
    int i;

    GVAR(uint32_t, G_ATREE_NODE_HIGH) = 0;
    GVAR(uint32_t, G_ATREE_COUNT) = 0;
    GVAR(uint32_t, G_ATREE_UNK_CF70) = 0;
    for (i = 19; i >= 0; i--)
        slots[i] = 0;
}

/* 0x8006EA90
 * Per-kind node set-up for an object-swap node: store the data pointer. */
void AtreeNodeSetSwapData(uint32_t *slot, uint32_t value)
{
    *slot = value;
}

/* 0x8006EB5C */
void AnimResetCounters_eb5c(void)
{
    GVAR(uint32_t, G_TEXMOD_SCROLL_COUNT) = 0;
    GVAR(uint32_t, G_TEXMOD_SPECIAL_COUNT) = 0;
}

/* 0x8006F158
 * Per-kind node set-up for a texture-animation node: store the data pointer. */
void AtreeNodeSetTexData(uint32_t *slot, uint32_t value)
{
    *slot = value;
}
