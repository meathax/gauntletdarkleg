/* Skeletal animation: animation state, animation trees (atree) and their
 * nodes.  Module anim, 0x8006A7E0 .. 0x8006F17C. */
#ifndef GDL_ANIM_H
#define GDL_ANIM_H
#include <stddef.h>
#include <stdint.h>
#include "gdl_game.h"
#include "gdl_structs.h"

/* The structures of this module (AtreePose, AtreeNode, AnimSeq, AnimState, AtreeNodeDef, Atree,
 * AnimTexAnim, AnimTrack, AnimObjectSwap, AnimFile) are in src/include/gdl_structs.h. */

/* ---- globals ---- */
#define G_ANIM_TIME 0x8021CF4Cu         /* float [I]: animation clock, seconds */
#define G_ANIM_FRAME_TIME 0x8019ED04u   /* float: 1/30 s, seconds per animation frame */
#define G_ANIM_RECIP_TABLE 0x8019ED08u  /* float[256]: [0] = 0, [i] = 1/i */
#define G_ATREE_NODE_HIGH 0x8019F108u   /* int32: number of AtreeNode pool entries ever used */
#define G_ATREE_NODE_POOL 0x8019F110u   /* AtreeNode[0x800] */
#define G_ATREE_COUNT 0x80201110u       /* int32 [I]: atrees allocated */
#define G_TEXMOD_SPECIAL_COUNT 0x80201118u     /* int32 [C]: special texmods in use (texmod.h) */
#define G_TEXMOD_SCROLL_COUNT 0x802012D8u     /* int32 [C]: UV scroll slots handed out (texmod.h) */
#define G_ANIM_CUR_KEYS_A 0x8021CF68u   /* gaddr [I]: AnimData word 0 of the animation being evaluated */
#define G_ANIM_CUR_KEYS_B 0x8021CF6Cu   /* gaddr [I]: AnimData word 1 */
#define G_ANIM_CUR_KEYS_C 0x8021CF64u   /* gaddr [I]: AnimData word 2 */
#define G_ATREE_CHANNEL_MASKS 0x8012C608u /* uint32[9]: channel bits of the rotation / translation / scale tracks (0x1..0x4, 0x10..0x40, 0x100..0x400) */
#define G_ATREE_UNK_CF70 0x8021CF70u    /* int32 [I] */
#define G_ATREE_SLOTS 0x8022CDA0u       /* gaddr[20] [I]: animation files in use, cleared by AtreeSystemReset */
#define G_ATREE_SLOT_MODEL 0x8022CD50u  /* uint32[20] [I]: model set each slot was loaded with (below the slot table) */
#define G_ATREE_SLOT_NAMES 0x8022CDF0u  /* char[20][16] [I]: tag of each slot */
#define G_VEC3_DEFAULT_SCALE 0x80158D00u /* float[3]: initial scale of a pose, (1, 1, 1) */
#define G_MAT3_IDENTITY 0x80158D60u     /* float[9] */
#define G_GAME_TICK 0x8021CF54u         /* uint32 [I]: game tick counter */
#define G_UV_SCROLL_SLOTS 0x8023FE60u   /* 16 bytes per slot [I]: float u offset at +4, v offset at +0xC */

/* ---- strings ---- */
#define STR_INIT_ANIM_SEQ 0x8012C5BCu        /* "Init Anim: seq %d > Max %d Using 0" */
#define STR_INIT_ANIM_FAILED 0x8012C5E0u     /* "Init Anim Failed: %d NEXT: %d MAX: %d" */
#define STR_ATREE_TOO_MANY_NODES 0x8012C664u /* "Attempt to add > %d Atree nodes" */
#define STR_ATREE_NODE_INIT_FAILED 0x8012C62Cu  /* "AtreeNodeInit: MBNewObject return 0 (too many nodes)" */
#define STR_ATREE_MATCH_NULL 0x8012C760u     /* "AtreeMatch with NULL atree: '%s'" */
#define STR_TOO_MANY_ATREES 0x8012C748u      /* "Too many Atrees: %d
" */
#define STR_ATREE_NO_MATCH 0x8012C784u       /* "No AtreeMatch: %s" */
#define STR_INIT_OANIM_LIST 0x8012C7C0u      /* "InitOAnimList: Unable to find %s (%d)" */
#define STR_ATREE_NODE_NOT_FOUND 0x8012C798u /* "AtreeFindNodeIdx can not find node %s" */
#define STR_ATREE_TOO_MANY_DEFS 0x8012C684u  /* "> MAX %d NODES IN ATREE: %d" */
#define STR_ATREE_PARENT_AFTER 0x8012C6A0u   /* "NODE %d HAS PARENT %d > NODE" */
#define STR_ATREE_PARENT_BEFORE_ROOT 0x8012C6C0u /* "NODE %d HAS PARENT %d BEFORE ROOT" */
#define STR_ATREE_DUMMY 0x8012C6E4u          /* "DUMMY": name of a node that is created hidden */
#define STR_ATREE_ADD_FAILED 0x8012C6ECu     /* "ERROR ADDING NEW NODE #%d (%s)" */
#define STR_ATREE_MULTIPLE_ROOTS 0x8012C70Cu /* "ATREE: %s HAS MULTIPLE ROOTS: %d AND %d" */
#define STR_ATREE_NO_ROOT 0x8012C734u        /* "ATREE HAS NO ROOT" */
#define ATREE_MAX_NODES 0x200                /* AtreeBuild keeps one node pointer per definition on its stack */

/* ---- original routines called through the bridge ---- */
#define FN_DEBUG_PRINTF 0x800C4784u        /* void DebugPrintf(const char *fmt, ...) */
#define FN_FATAL_ERROR 0x800C486Cu         /* void FatalError(const char *fmt, ...) */
#define FN_FLOORF 0x80115B64u              /* float floorf(float) */
#define FN_MB_NODE_SET_FLAGS 0x800AC748u   /* void MBNodeSetFlags(MBNode *, u32 mask, int recurse) */
#define FN_MB_NODE_CLEAR_FLAGS 0x800AC7F8u /* void MBNodeClearFlags(MBNode *, u32 mask, int recurse) */
#define FN_MB_NODE_SET_TEXTURE 0x800AC53Cu /* void mb_tree_800ac53c(MBNode *, u16 sel, u32 texture, int recurse) */
#define FN_MBOX_FIND_OBJECT 0x800A67B8u    /* u32 MBOX_FindObject(const char *name, u32 set, u32 set, int report) */
#define FN_MB_NEW_OBJECT_NODE 0x800A26DCu  /* MBNode *MBNewObjectNode(u32 object, int, MBNode *parent, int) */
#define FN_MB_NEW_GROUP_NODE 0x800A6BC0u   /* MBNode *mb_assets_800a6bc0(int, int, MBNode *parent, int) */
#define FN_MB_REMOVE_NODE 0x800AB924u      /* void MBRemoveNode(MBNode *, int) */
#define FN_MB_NODE_REPARENT 0x800ABAF0u    /* void MBNodeReparent(MBNode *, MBNode *new_parent) */
#define FN_ATREE_BUILD 0x8006D7A0u         /* gaddr AtreeBuild(set, Atree *, name prefix, u32 flags) */
#define FN_ATREE_NEW_NODE 0x8006D710u      /* AtreeNewNode (called through the bridge: six arguments) */
#define FN_MB_SET_OBJECT 0x800A263Cu       /* void MBSetObject(MBNode *, int object_id) */
#define FN_MB_UV_SCALE_ADD_NODE 0x800AC8B4u /* void MBUvScaleAddNode(MBNode *, float u_scale, float u_add, float v_scale, float v_add, int) */
#define FN_MB_TEXTURE_RECORD 0x800A56C8u   /* MBTexture *MBTextureRecord(u32 texture_id) */
#define FN_MB_TEXTURE_REPLACE 0x800A574Cu  /* void mb_core_800a574c(u32 texture_id, MBTexture *source) */
#define FN_MAT_FROM_ANGLES_ZYX 0x800C77F0u /* void math_800c77f0(float *matrix, const float *angles): track flag 0x8000 */
#define FN_MAT_FROM_ANGLES3 0x800C78F8u    /* void MatFromAngles3(float *matrix, const float *angles) (FN_MAT_FROM_ANGLES is MatFromAngles 0x800C79F4) */
#define FN_ATREE_POSE_DECODE 0x8006C2ACu   /* void anim_8006c2ac(AtreePose *, void *keys, int flags, u32, float frame, int frames) */

/* ---- functions ---- */
void AtreeNodeInit(gaddr node, gaddr parent, gaddr name, const uint32_t *bases, const AtreeNodeDef *def, uint32_t model_set); /* 0x8006D35C */
gaddr AtreeNewNode(gaddr parent, gaddr list, gaddr name, const uint32_t *bases, const AtreeNodeDef *def, uint32_t model_set); /* 0x8006D710 */
void AtreeFreeNodes(gaddr node);                                              /* 0x8006DE64 */
gaddr AtreeRemoveNode(gaddr node, int32_t recurse, gaddr list);               /* 0x8006DED0 */
void AtreeMoveNode(gaddr node, gaddr new_parent, gaddr list, int32_t move_mbnode); /* 0x8006E010 */
void AtreeFreeTree(gaddr *root);                                              /* 0x8006E0BC */
int32_t AtreeAlloc(gaddr file, uint32_t model_set, int32_t slot);             /* 0x8006DB20 */
gaddr AtreeMatch(gaddr file, gaddr name, int32_t report);                     /* 0x8006DC98 */
/* Tree set of an animation file (made usable by AtreeAlloc): what AtreeBuild reads. */
typedef struct AtreeSet {
    gaddr seqs;          /* +00 [C] AnimSeq array (AnimState.seqs) */
    gaddr data;          /* +04 [C] key data (AnimState.data) */
    gaddr swaps;         /* +08 [C] object-swap table */
    gaddr node_defs;     /* +0C [C] AtreeNodeDef array, 0x3C bytes each; +0x38 of a definition is its parent index */
    int32_t node_count;  /* +10 [C] */
    uint16_t seq_count;  /* +14 [C] */
    uint8_t pad_16[2];
    char name[0x1E];     /* +18 [C] prefix of the object names */
    int16_t model_set;   /* +36 [C] written by AtreeAlloc */
} AtreeSet;
gaddr AtreeBuild(gaddr set, gaddr atree, gaddr prefix, uint32_t flags);     /* 0x8006D7A0 */
gaddr AtreeBuildFromFile(gaddr file, gaddr name, uint32_t arg2, gaddr tag, uint32_t arg4); /* 0x8006DD4C */
void AnimObjectSwapsResolve(gaddr table, uint32_t model_set);                 /* 0x8006E9C4 */
int32_t AnimSetFrame(AnimState *anim, int32_t seq, int32_t frame_lo, int32_t frame_hi, float t); /* 0x8006B8C8 */
int32_t AnimBlendTo(AnimState *anim, int32_t from_seq, int32_t seq, int32_t frame_plain, int32_t frame, float blend); /* 0x8006B9A4 */
int32_t AnimSetFrameExact(AnimState *anim, int32_t seq, int32_t frame);       /* 0x8006BA8C */
int32_t AnimStep(gaddr anim);                                                 /* 0x8006BAAC */
int32_t AnimInit(AnimState *anim, int32_t seq, int32_t frame, float blend, int32_t playing); /* 0x8006BC7C */
int32_t AnimAdvance(AnimState *anim, int32_t seq, int32_t frame, float blend, int32_t mode); /* 0x8006BE00 */
void AnimStateReset(AnimState *anim, int32_t mirror);                         /* 0x8006C0E0 */
void AtreePoseEvaluate(AtreePose *pose, gaddr keys, AnimState *anim, uint32_t flags, uint32_t arg5); /* 0x8006B5AC */
int32_t AtreePoseDecode(AtreePose *pose, gaddr keys, uint32_t flags, uint32_t stride, float frame, int32_t frames); /* 0x8006C2AC */
uint32_t AtreePoseDecode_d1dc(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3, uint32_t frame_bits, uint32_t frames); /* 0x8006D1DC */
gaddr AtreeAddNode(void);                                                     /* 0x8006D57C */
gaddr AtreeNodeFindByObject(gaddr node, uint32_t object_id);                  /* 0x8006E110 */
void AtreeApplyRootMotion(gaddr node, gaddr root, AnimState *anim);           /* 0x8006E180 */
void AtreeApplyPose(gaddr node, AnimState *anim, int32_t apply);              /* 0x8006E254 */
int32_t AtreeUpdateEx(gaddr atree, int32_t seq, int32_t frame, float blend, int32_t mode, int32_t apply); /* 0x8006E404 */
int32_t AtreeUpdate(gaddr atree, int32_t seq, int32_t mode);                  /* 0x8006E548 */
int32_t AtreeSetFrameLerp(AnimState *anim, gaddr node, int32_t seq, int32_t frame_lo, int32_t frame_hi, float t, int32_t apply); /* 0x8006E574 */
int32_t AtreeBlendTo(AnimState *anim, gaddr node, int32_t from_seq, int32_t seq, int32_t frame_plain, int32_t frame, float blend, int32_t apply); /* 0x8006E5E8 */
int32_t AtreeSetFrameNode(AnimState *anim, gaddr node, int32_t seq, int32_t frame, int32_t apply); /* 0x8006E664 */
int32_t AtreeSetFrame(Atree *atree, int32_t seq, int32_t frame, int32_t apply); /* 0x8006E6D0 */
int32_t AtreeFindSeq(const Atree *atree, const char *name);                   /* 0x8006E7C4 */
int32_t AnimSetFindSeq(const uint32_t *set, const char *name);                /* 0x8006E844 */
int32_t AtreeFindNodeIdx(gaddr defs, int32_t count, gaddr name, int32_t name_size); /* 0x8006E8C4 */
gaddr AtreeFindMBNode(const Atree *atree, gaddr name, int32_t name_size);     /* 0x8006E964 */
void AtreeNodeObjectSwap(const uint32_t *slot, gaddr mbnode, int32_t seq, int32_t frame); /* 0x8006EA98 */
float AnimUvScrollEval(int32_t frame, float x, float ramp, float length, float *rest); /* 0x8006EB70 */
void AtreeTexScrollApply(gaddr node, const AnimTexAnim *ta, int32_t frame, int32_t slot, int32_t axis); /* 0x8006ECDC */
void AnimUvScrollSlotSet(const AnimTexAnim *ta, int32_t frame, int32_t slot, int32_t axis); /* 0x8006EDA4 */
void AtreeTexAnimApply(gaddr node, gaddr tex_anim, int32_t frame);            /* 0x8006EE64 */
void AnimFileTexAnimsTick(gaddr file);                                        /* 0x8006F010 */
uint32_t AtreeNodeEvaluate(AtreePose *pose, AnimState *anim, gaddr matrix, gaddr scale, gaddr offset); /* 0x8006B6CC */
void AtreeTexAnimsApply(gaddr node, AnimSeq *seq, int32_t frame);             /* 0x8006EF34 */
void AtreeNodeTexAnimApply(gaddr node, const uint32_t *slot, uint32_t seq, int32_t frame); /* 0x8006F160 */

int32_t return_2_anim_b554(void);                                            /* 0x8006B554 */
uint32_t anim_8006b55c(const gaddr *table, const AnimState *anim);            /* 0x8006B55C */
void AnimPause(AnimState *anim);                                              /* 0x8006C04C */
void AnimResume(AnimState *anim);                                             /* 0x8006C068 */
void AnimSelectData(const AnimState *anim);                                   /* 0x8006B578 */
int32_t AnimIsBusy_c040(const uint8_t *obj);                                  /* 0x8006C040 */
gaddr AnimDataRelocate(gaddr src, gaddr dst);                                 /* 0x8006C088 */
void AnimSystemInit(void);                                                    /* 0x8006C15C */
void AnimBuildReciprocalTable(void);                                          /* 0x8006C188 */
int32_t AnimBitsNextSet(const uint32_t *bits, int32_t index, int32_t count);  /* 0x8006C1CC */
int32_t AnimBitsCount(const uint32_t *bits, int32_t count, int32_t *out_set); /* 0x8006C24C */
void AnimLerpAngles3(float t, const float *from, const float *to, float *out);/* 0x8006D118 */
void AnimLerpVec3(float t, const float *from, const float *to, float *out);   /* 0x8006D198 */
void AtreePoseInit(AtreePose *pose, gaddr track);                             /* 0x8006D204 */
void AtreePoseReset(AtreePose *pose);                                         /* 0x8006D2E4 */
gaddr AtreeNodePrevSibling(gaddr node, gaddr list);                           /* 0x8006D61C */
gaddr AtreeNodeLastSibling(gaddr node);                                       /* 0x8006D684 */
void AtreeNodeLink(gaddr node, gaddr parent, gaddr list);                     /* 0x8006D6B4 */
void AnimSeqsResolveTexAnims(AnimSeq *seqs, int32_t count, gaddr base);       /* 0x8006DAE0 */
void AtreeSystemReset(void);                                                  /* 0x8006E784 */
void AtreeNodeSetSwapData(uint32_t *slot, uint32_t value);                    /* 0x8006EA90 */
void AnimResetCounters_eb5c(void);                                            /* 0x8006EB5C */
void AtreeNodeSetTexData(uint32_t *slot, uint32_t value);                     /* 0x8006F158 */

#endif
