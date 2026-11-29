/* Animation trees: per-frame update of an entity (advance the animation,
 * then pose every node of the tree), node pool and look-ups. */
#include "anim_fp_events.h" /* add.s / trunc.w.s of the frame index */
#include "game/precise_fp.h" /* FP instructions that can trap report at their original address */
#include "gdl_fp.h"
#include "anim.h"
#include "libc/gdl_libc.h"
#include "math/gdl_math.h"

static inline AnimSeq *anim_seq(const AnimState *anim, int32_t index)
{
    return GPTR(AnimSeq, anim->seqs + (uint32_t)index * 0x30u);
}

/* Frame of the current sequence as an integer (rounded half up by
 * truncating frame + 0.5); counted from the end for a reversed sequence. */
/* the current frame rounded (frame + 0.5 truncated), counted from the end for a reversed sequence; the add.s and
 * trunc.w.s report at the addresses of the copy in the caller (anim_fp_events.h: a NaN or huge frame traps) */
typedef struct {
    uint32_t rev_add, rev_trunc, add, trunc;
} FrameIndexPcs;
static inline int32_t anim_frame_index(const AnimState *anim, const AnimSeq *seq, const FrameIndexPcs *pc)
{
    if (seq->flags2 & 1)
        return anim->frames - anim_fp_trunc_w_s(anim_fp_add(anim->frame, 0.5f, pc->rev_add), pc->rev_trunc) - 1;
    return anim_fp_trunc_w_s(anim_fp_add(anim->frame, 0.5f, pc->add), pc->trunc);
}
static const FrameIndexPcs FRAME_INDEX_APPLY_POSE = { 0x8006E2B0u, 0x8006E2B8u, 0x8006E2D8u, 0x8006E2DCu };
static const FrameIndexPcs FRAME_INDEX_UPDATE_EX = { 0x8006E4C0u, 0x8006E4C8u, 0x8006E4E8u, 0x8006E4ECu };

/* 0x8006B5AC
 * Decode the key frames of one node for the current frame, blend with the
 * pose saved when the sequence changed, and mirror the result for a
 * mirrored animation. */
void AtreePoseEvaluate(AtreePose *pose, gaddr keys, AnimState *anim, uint32_t flags, uint32_t arg5)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    float blend = anim->blend;

    AtreePoseDecode(pose, keys, flags, arg5, anim->frame, (int32_t)anim->frames);
    if (!pfp_eq(blend, 0.0f, 0x8006B61Cu)) { /* the one FP instruction of its own (game/precise_fp.h); a NaN blend traps here */
        AnimLerpAngles3(blend, pose->rot_prev, pose->rot, pose->rot);
        AnimLerpVec3(blend, pose->pos_prev, pose->pos, pose->pos);
        AnimLerpVec3(blend, pose->scale_prev, pose->scale, pose->scale);
    }
    if ((int8_t)anim->mirror != 0) {
        float ry = pose->rot[1], rz = pose->rot[2], px, sx;
        pose->rot[1] = -ry;
        pose->rot[2] = -rz;
        px = pose->pos[0];
        sx = pose->scale[0];
        pose->pos[0] = -px;
        pose->scale[0] = -sx;
    }
}

/* 0x8006B6CC
 * Evaluate one key-framed node for the current frame of the animation and,
 * when matrix is given, write the node matrix (rotation from the pose
 * angles, translation = pose translation + rest offset) and the scale.
 * A track without channels gives the rest pose.  The first evaluation after
 * a sequence change saves the current pose for blending (when a blend is
 * running) and restarts the key search.  Returns the track flags, 0 for a
 * node without tracks. */
uint32_t AtreeNodeEvaluate(AtreePose *pose, AnimState *anim, gaddr matrix_addr, gaddr scale_addr, gaddr offset_addr)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    const AnimTrack *track;
    uint32_t flags, keys, word2;
    float *matrix = GPTR(float, matrix_addr);
    const float *offset = GPTR(float, offset_addr);

    if (pose->track == 0)
        return 0;
    track = GPTR(AnimTrack, pose->track + (uint32_t)((int32_t)anim->seq * 8));
    keys = GPTR(uint32_t, anim->data)[3] + track->offset;
    flags = track->flags;
    word2 = track->word2;
    if ((int8_t)anim->dirty != 0) {
        if (!pfp_eq(anim->blend_end, 0.0f, 0x8006B740u)) { /* every FP instruction of its own reports (precise_fp.h) */
            float r0 = pose->rot[0], r1 = pose->rot[1], r2 = pose->rot[2];
            float p0 = pose->pos[0], p1 = pose->pos[1], p2 = pose->pos[2];
            float s0 = pose->scale[0], s1 = pose->scale[1], s2 = pose->scale[2];
            pose->rot_prev[0] = r0; pose->rot_prev[1] = r1; pose->rot_prev[2] = r2;
            pose->pos_prev[0] = p0; pose->pos_prev[1] = p1; pose->pos_prev[2] = p2;
            pose->scale_prev[0] = s0; pose->scale_prev[1] = s1; pose->scale_prev[2] = s2;
        }
        pose->key_index = -1;
        pose->key_time = 0;
        anim->dirty = 2;
    }
    if ((flags & 0xFFF) == 0) {
        if (matrix_addr != 0) {
            MatCopy3x3(GPTR(float, G_MAT3_IDENTITY), matrix);
            if (offset_addr == 0) {
                matrix[9] = 0.0f;
                matrix[10] = 0.0f;
                matrix[11] = 0.0f;
            } else {
                matrix[9] = offset[0];
                matrix[10] = offset[1];
                matrix[11] = offset[2];
            }
        }
        AtreePoseReset(pose);
        return flags;
    }
    AtreePoseEvaluate(pose, keys, anim, flags, word2);
    if (matrix_addr != 0) {
        gdl_call_i4((flags & 0x8000) ? FN_MAT_FROM_ANGLES_ZYX : FN_MAT_FROM_ANGLES3, matrix_addr, gdl_guest(pose->rot), 0, 0);
        if (offset_addr != 0) {
            matrix[9] = pfp_add(pose->pos[0], offset[0], 0x8006B848u);
            matrix[10] = pfp_add(pose->pos[1], offset[1], 0x8006B858u);
            matrix[11] = pfp_add(pose->pos[2], offset[2], 0x8006B86Cu);
        } else {
            matrix[9] = pose->pos[0];
            matrix[10] = pose->pos[1];
            matrix[11] = pose->pos[2];
        }
        if (scale_addr != 0) {
            float *scale = GPTR(float, scale_addr);
            scale[0] = pose->scale[0];
            scale[1] = pose->scale[1];
            scale[2] = pose->scale[2];
        }
    }
    return flags;
}

/* 0x8006D1DC
 * Forwards its six arguments to the key decoder and returns its result. */
uint32_t AtreePoseDecode_d1dc(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t frame_bits, uint32_t frames)
{
    return (uint32_t)AtreePoseDecode(GPTR(AtreePose, a0), a1, a2, a3, gdl_bits_float(frame_bits), (int32_t)frames);
}

/* 0x8006D57C
 * Take a node from the pool: the first free entry below the high-water
 * mark, or the entry at the mark (which then moves up).  Returns 0, with a
 * message, when all 0x800 entries are in use. */
gaddr AtreeAddNode(void)
{
    int32_t high = GVAR(int32_t, G_ATREE_NODE_HIGH);
    int32_t i = 0;

    if (high > 0) {
        const AtreeNode *n = GPTR(AtreeNode, G_ATREE_NODE_POOL);
        do {
            if (n->kind < 0)
                break;
            i++;
            n++;
        } while (i < high);
    }
    if (!(i < 0x800)) {
        gdl_call_i4(FN_DEBUG_PRINTF, STR_ATREE_TOO_MANY_NODES, (uint32_t)i, 0, 0);
        return 0;
    }
    if (i == GVAR(int32_t, G_ATREE_NODE_HIGH))
        GVAR(int32_t, G_ATREE_NODE_HIGH) = i + 1;
    return G_ATREE_NODE_POOL + (uint32_t)i * 0xC4u;
}

/* 0x8006E110
 * Depth-first search of a node list for the node whose MBNode shows the
 * given object id. */
gaddr AtreeNodeFindByObject(gaddr node_addr, uint32_t object_id)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    for (; node_addr != 0; node_addr = GPTR(AtreeNode, node_addr)->sibling) {
        const AtreeNode *node = GPTR(AtreeNode, node_addr);
        if (node->mbnode != 0 && GPTR(uint32_t, node->mbnode)[4] == object_id)
            return node_addr;
        if (node->child != 0) {
            gaddr found = AtreeNodeFindByObject(node->child, object_id);
            if (found != 0)
                return found;
        }
    }
    return 0;
}

/* 0x8006E180
 * A sequence with root motion was left: the translation its first child
 * accumulated (x and z, rotated into the frame of the root) moves the root
 * instead, and the child starts again from zero. */
void AtreeApplyRootMotion(gaddr node_addr, gaddr root_addr, AnimState *anim)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    if (node_addr != 0) {
        AtreeNode *node = GPTR(AtreeNode, node_addr);
        AtreeNode *root = GPTR(AtreeNode, root_addr);
        float step[3];

        MatRotateVec(&GPTR(MBNode, node->mbnode)->matrix[9], step, GPTR(MBNode, root->mbnode)->matrix);
        step[1] = 0.0f;
        GPTR(MBNode, root->mbnode)->matrix[9] = GPTR(MBNode, root->mbnode)->matrix[9] + step[0];
        GPTR(MBNode, root->mbnode)->matrix[10] = GPTR(MBNode, root->mbnode)->matrix[10] + step[1];
        GPTR(MBNode, root->mbnode)->matrix[11] = GPTR(MBNode, root->mbnode)->matrix[11] + step[2];
        GPTR(MBNode, node->mbnode)->matrix[9] = 0.0f;
        GPTR(MBNode, node->mbnode)->matrix[11] = 0.0f;
        if (node->kind == 1) {
            node->pose.pos_key[0][0] = 0.0f;
            node->pose.pos_key[0][2] = 0.0f;
            node->pose.pos_prev[0] = 0.0f;
            node->pose.pos_prev[2] = 0.0f;
            node->pose.pos[0] = 0.0f;
            node->pose.pos[2] = 0.0f;
        }
    }
    anim->dirty = 1;
}

/* 0x8006E254
 * Pose a node list and everything below it for the current frame of the
 * animation.  Key-framed nodes are evaluated (into the MBNode matrix and
 * scale when apply is not 0) and get the has-scale flag when the track
 * says so; object-swap and texture nodes are updated for the frame. */
void AtreeApplyPose(gaddr node_addr, AnimState *anim, int32_t apply)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    AnimSeq *seq = anim_seq(anim, anim->seq);
    int32_t frame = anim_frame_index(anim, seq, &FRAME_INDEX_APPLY_POSE);

    for (; node_addr != 0; node_addr = GPTR(AtreeNode, node_addr)->sibling) {
        AtreeNode *node = GPTR(AtreeNode, node_addr);
        int32_t kind = node->kind;

        if (kind == 2) {
            AtreeNodeObjectSwap((const uint32_t *)&node->pose, node->mbnode, anim->seq, frame);
        } else if (kind == 1) {
            uint32_t flags;
            if (apply != 0)
                flags = AtreeNodeEvaluate(&node->pose, anim, node->mbnode + 0x3C, node->mbnode + 0x30, node_addr + 0xAC);
            else
                flags = AtreeNodeEvaluate(&node->pose, anim, 0, 0, 0);
            if (flags & 0x700)
                gdl_call_i4(FN_MB_NODE_SET_FLAGS, node->mbnode, MB_NODE_HAS_SCALE, 0, 0);
            else
                gdl_call_i4(FN_MB_NODE_CLEAR_FLAGS, node->mbnode, MB_NODE_HAS_SCALE, 0, 0);
        } else if (kind == 3) {
            AtreeNodeTexAnimApply(node_addr, (const uint32_t *)&node->pose, gdl_guest(seq), frame);
        }
        if (node->child != 0)
            AtreeApplyPose(node->child, anim, apply);
    }
}

/* 0x8006E404
 * Per-frame update of an animation tree: advance the animation (see
 * AnimAdvance for seq, frame, blend and mode), move the root when a
 * sequence with root motion was left, and with apply > 0 update texture
 * animations and pose the nodes.  Returns the AnimAdvance result. */
int32_t AtreeUpdateEx(gaddr atree_addr, int32_t seq, int32_t frame, float blend, int32_t mode, int32_t apply)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    Atree *atree = GPTR(Atree, atree_addr);
    gaddr root = atree->root;
    AnimState *anim = &atree->anim;
    int32_t result, index;

    if (atree_addr == 0 || root == 0)
        return 0;
    result = AnimAdvance(anim, seq, frame, blend, mode);
    if (result & 8)
        AtreeApplyRootMotion(GPTR(AtreeNode, root)->child, root, anim);
    if (!(apply > 0))
        return result;
    if (anim->seqs == 0)
        return result;
    index = anim_frame_index(anim, anim_seq(anim, anim->seq), &FRAME_INDEX_UPDATE_EX);
    AtreeTexAnimsApply(root, anim_seq(anim, anim->seq), index);
    AtreeApplyPose(root, anim, apply);
    return result;
}

/* 0x8006E548
 * The usual per-frame call: no start frame, no blend, nodes posed. */
int32_t AtreeUpdate(gaddr atree, int32_t seq, int32_t mode)
{
    return AtreeUpdateEx(atree, seq, 0, 0.0f, mode, 1);
}

/* 0x8006E574
 * AnimSetFrame followed by posing a node list. */
int32_t AtreeSetFrameLerp(AnimState *anim, gaddr node, int32_t seq, int32_t frame_lo, int32_t frame_hi, float t, int32_t apply)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t result = AnimSetFrame(anim, seq, frame_lo, frame_hi, t);

    if (apply > 0)
        AtreeApplyPose(node, anim, apply);
    return result;
}

/* 0x8006E5E8
 * AnimBlendTo followed by posing a node list. */
int32_t AtreeBlendTo(AnimState *anim, gaddr node, int32_t from_seq, int32_t seq, int32_t frame_plain, int32_t frame, float blend, int32_t apply)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t result = AnimBlendTo(anim, from_seq, seq, frame_plain, frame, blend);

    if (apply > 0)
        AtreeApplyPose(node, anim, apply);
    return result;
}

/* 0x8006E664
 * AnimSetFrame for one exact frame followed by posing a node list. */
int32_t AtreeSetFrameNode(AnimState *anim, gaddr node, int32_t seq, int32_t frame, int32_t apply)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    int32_t result = AnimSetFrame(anim, seq, frame, frame, 0.0f);

    if (apply > 0)
        AtreeApplyPose(node, anim, apply);
    return result;
}

/* 0x8006E6D0
 * Show one exact frame of a sequence on a whole tree. */
int32_t AtreeSetFrame(Atree *atree, int32_t seq, int32_t frame, int32_t apply)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr root = atree->root;
    int32_t result = AnimSetFrame(&atree->anim, seq, frame, frame, 0.0f);

    if (apply > 0) {
        if (atree->anim.seqs != 0)
            AtreeTexAnimsApply(root, anim_seq(&atree->anim, seq), frame);
        AtreeApplyPose(root, &atree->anim, apply);
    }
    return result;
}

/* 0x8006E7C4
 * Index of the sequence with this name in the animation of a tree, or -1. */
int32_t AtreeFindSeq(const Atree *atree, const char *name)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr seq = atree->anim.seqs;
    int32_t i = 0;

    if (atree->anim.seq_count > 0) {
        do {
            if (gdl_strcmp(GPTR(char, seq), name) == 0)
                return i;
            i++;
            seq += 0x30;
        } while (i < atree->anim.seq_count);
    }
    return -1;
}

/* 0x8006E844
 * Index of the sequence with this name in an animation set (word 0:
 * sequences, word 5: their number), or -1. */
int32_t AnimSetFindSeq(const uint32_t *data, const char *name)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr seq = data[0];
    int32_t i = 0;

    if ((int32_t)data[5] > 0) {
        do {
            if (gdl_strcmp(GPTR(char, seq), name) == 0)
                return i;
            i++;
            seq += 0x30;
        } while (i < (int32_t)data[5]);
    }
    return -1;
}

/* 0x8006E8C4
 * Index of the node definition whose name starts with name (name_size - 1
 * characters are compared), or -1.  A name that is not found is reported;
 * a null or empty name is not. */
int32_t AtreeFindNodeIdx(gaddr defs, int32_t count, gaddr name, int32_t name_size)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t i;

    if (name == 0)
        return -1;
    if (*GPTR(int8_t, name) == 0)
        return -1;
    for (i = 0; i < count; i++) {
        if (gdl_strncmp(GPTR(char, defs), GPTR(char, name), (uint32_t)(name_size - 1)) == 0)
            return i;
        defs += 0x3C;
    }
    gdl_call_i4(FN_DEBUG_PRINTF, STR_ATREE_NODE_NOT_FOUND, name, 0, 0);
    return -1;
}

/* 0x8006E964
 * The MBNode of the tree node with this name, or 0. */
gaddr AtreeFindMBNode(const Atree *atree, gaddr name, int32_t name_size)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t index = AtreeFindNodeIdx(atree->node_defs, atree->node_count, name, name_size);

    if (index < 0)
        return 0;
    return GPTR(AtreeNode, atree->nodes + (uint32_t)index * 0xC4u)->mbnode;
}

/* 0x8006EE64
 * Apply one texture animation for an animation frame: pick the texture for
 * the frame and set it on the MBNode (and its children).  Modes -2 and -3
 * scroll the texture coordinates instead. */
void AtreeTexAnimApply(gaddr node, gaddr tex_anim, int32_t frame)
{
    const AnimTexAnim *ta = GPTR(AnimTexAnim, tex_anim);
    int32_t d, index;

    if (tex_anim == 0)
        return;
    if (ta->tex_base == -2) {
        AtreeTexScrollApply(node, ta, frame, ta->slot, 0);
        return;
    }
    if (ta->tex_base == -3) {
        AtreeTexScrollApply(node, ta, frame, ta->slot, 1);
        return;
    }
    d = frame - ta->first_frame;
    if (d < 0) {
        index = 0;
    } else {
        index = d;
        if (ta->step > 0)
            index = d / ta->step;
        if (!(index < ta->count))
            index = ta->count - 1;
    }
    gdl_call_i4(FN_MB_NODE_SET_TEXTURE, GPTR(AtreeNode, node)->mbnode, (uint16_t)ta->tex_target, (uint32_t)(ta->tex_base + index), 1);
}

/* 0x8006EF34
 * Apply every texture animation of a sequence.  In a looping sequence a
 * frame past the end of a texture animation wraps round its length; the
 * wrapped frame is then also what the following animations see. */
void AtreeTexAnimsApply(gaddr node, AnimSeq *seq, int32_t frame)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t i;

    for (i = 0; i < seq->tex_count; i++) {
        gaddr tex_anim = seq->tex_anims + (uint32_t)i * 0x58u;
        const AnimTexAnim *ta = GPTR(AnimTexAnim, tex_anim);
        int32_t length = ta->count * ta->step;

        if (length < frame && seq->loop != 0 && !(length < 2))
            frame = frame % length;
        AtreeTexAnimApply(node, tex_anim, frame);
    }
}

/* 0x8006F160
 * Per-frame update of a texture-animation node: its data word is the
 * texture animation.  The sequence argument is not used. */
void AtreeNodeTexAnimApply(gaddr node, const uint32_t *slot, uint32_t seq, int32_t frame)
{
    (void)seq;
    AtreeTexAnimApply(node, *slot, frame);
}
