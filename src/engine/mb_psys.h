/* MB particle systems (module mb_psys, 0x800BB6D8 .. 0x800C3F34): the particle heap, the lists of live and dying
 * systems, the per-frame tick, the attribute setters, creation from a parameter block, emission and drawing.
 * The record of a system (node type 12, MBNode.payload) is MBPsys in gdl_structs.h; offsets beyond +0x90 are
 * the PSYS_* macros below.  Names follow docs/render_pipeline_4.md section 1. */
#ifndef GDL_MB_PSYS_H
#define GDL_MB_PSYS_H
#include "mb_core.h"
#include "mb_tree.h"
#include "mb_assets.h"

/* ---- globals (guest addresses) ---- */
/* Two singly linked lists of systems, linked through MBPsys +0x24: {count, head} each. */
#define G_PSYS_LIST_LIVE 0x80157ED4u    /* u32 count; +4 gaddr head: systems that exist (flag 0x4000) */
#define G_PSYS_LIST_DYING 0x80157EDCu   /* u32 count; +4 gaddr head: systems released this frame, freed at the next tick (flag 0x8000) */
#define G_PSYS_NEXT_ID 0x80157EE4u      /* u32: id given to the next system created */
#define G_PSYS_TICK 0x80157EE8u         /* u32: g_mbPsysTick, particle clock in 1/30 s */
#define G_PSYS_TICK_FRAC 0x80157EECu    /* float: fraction of a tick elapsed beyond G_PSYS_TICK */
#define G_PSYS_TEX_DEFAULT_B 0x80157EF0u /* gaddr MBTexture [I]: default particle textures, found by name on first use */
#define G_PSYS_TEX_DEFAULT_A 0x80157EF4u /* gaddr MBTexture [I] */
#define G_PSYS_HEAP 0x80157EF8u         /* PsysHeap */
#define G_PSYS_NO_CREATE 0x80157F24u    /* s32: -1 = creation of systems disabled (set by 0x800BBC88) */
#define G_PSYS_PARM_TABLE 0x80157F6Cu   /* PsysParmInfo[5]: scale, lower and upper limit, default of each of the five parameters */
#define G_PSYS_CLOCK_RATE 0x8021D300u   /* s32: CP0 Count ticks per second (half of it is used) */
#define G_PSYS_LAST_COUNT 0x80158AFCu   /* u32: CP0 Count at the last tick */
#define G_PSYS_CATCHUP 0x80158B00u      /* s32: frames of catching up after a long gap */
#define G_PSYS_SUM_DONE 0x80158AC4u     /* u32: 1 once mb_psys_800bb6d8 has run */
#define PSYS_PER_30TH_BITS 0x3D088889u /* float 1/30 as the game has it */
#define PSYS_NODE_BACK 0x28             /* gaddr: the MBNode the system hangs from */

/* The particle heap: boundary-tag allocator over one block taken from the game heap.  Block header 16 bytes:
 * +0 size (negative = in use), +4 next block (higher address), +8 previous block, +0xC tag. */
typedef struct PsysHeap {
    uint16_t external_bytes; /* +00 [I] bytes of systems that were taken from the game heap instead (pool != 0) */
    uint16_t size;           /* +02 [C] total bytes */
    uint16_t free_bytes;     /* +04 [C] */
    uint16_t free_blocks;    /* +06 [C] */
    uint16_t used_blocks;    /* +08 [C] */
    uint8_t pad_0a[2];
    gaddr base;              /* +0C [C] first byte of the block */
    gaddr first;             /* +10 [C] lowest block */
    gaddr last;              /* +14 [C] highest block */
    gaddr rover;             /* +18 [C] where the next search starts */
} PsysHeap;
GDL_OFFSET(PsysHeap, base, 0x0C); GDL_OFFSET(PsysHeap, rover, 0x18); GDL_SIZE(PsysHeap, 0x1C);

#define FN_PSYS_FATAL_FORMAT_BAD_FREE 0x801359BCu /* "freePsysMem: bad free block. Error=%d" */
#define FN_PSYS_ATTR_AFTER_DRAW_MSG 0x80135A04u   /* "Setting PSYS attribute after draw begins" */
#define FN_PSYS_PARM_TOO_BIG_MSG 0x80135A30u      /* "MBPsysSetPParm: parm %d too big" */

/* a < b on raw float operands the way the port compares (integer domain: a denormal keeps its value; +0 == -0).
 * Used where the original compares an argument as it was passed; compares of computed values use `<`. */
static inline int psys_f32_lt(float a, float b)
{
    uint32_t ua = gdl_fbits(a), ub = gdl_fbits(b);
    if (((ua | ub) & 0x7FFFFFFFu) == 0) return 0;
    uint32_t ka = (ua & 0x80000000u) ? ~ua : (ua | 0x80000000u), kb = (ub & 0x80000000u) ? ~ub : (ub | 0x80000000u);
    return ka < kb;
}

static inline int psys_f32_eq(float a, float b) { uint32_t ua = gdl_fbits(a), ub = gdl_fbits(b); return ua == ub || ((ua | ub) & 0x7FFFFFFFu) == 0; }
static inline int psys_f32_le(float a, float b) { return !psys_f32_lt(b, a); } /* a <= b for non-NaN operands */

/* ---- mb_psys_heap.c ---- */
void mb_psys_800bb6d8(void);                                /* 0x800BB6D8 */
void mb_psys_800bb7b8(gaddr heap, uint32_t size);           /* 0x800BB7B8 */
void freePsysMem(gaddr mem);                                /* 0x800BB824 */
gaddr mb_psys_800bb9cc(int64_t size, uint32_t tag);         /* 0x800BB9CC */
void mb_psys_800bbaf8(gaddr psys);                          /* 0x800BBAF8 */
gaddr mb_psys_800bbb64(gaddr psys, gaddr list);             /* 0x800BBB64 */
void mb_psys_800bbb90(gaddr psys, gaddr list);              /* 0x800BBB90 */
void mb_psys_800bbbac(gaddr psys, gaddr list);              /* 0x800BBBAC */
void mb_psys_800bbbf4(gaddr psys);                          /* 0x800BBBF4 */
void mb_psys_800bbc2c(gaddr psys);                          /* 0x800BBC2C */
void mb_psys_800bbc7c(void);                                /* 0x800BBC7C (unanalysed fragment) */
void mb_psys_800bbc88(void);                                /* 0x800BBC88 (unanalysed fragment) */
void mb_psys_800bbc98(int32_t value);                       /* 0x800BBC98 (unanalysed fragment) */
void mb_psys_800bbca4(gaddr node);                          /* 0x800BBCA4 */
void MBNewPsys_helper_bcc4(gaddr node);                     /* 0x800BBCC4 */
void MBPsysFree(gaddr psys);                                /* 0x800BBCE4 */
void MBPsysFrameTick_helper_bd10(void);                     /* 0x800BBD10 */
void mb_psys_800bbd68(gaddr list);                          /* 0x800BBD68 */
void mb_psys_RemoveQueueList_bd88(void);                    /* 0x800BBD88 */
void MBPsysFrameTick_helper_bdcc(void);                     /* 0x800BBDCC */
void MBPsysFrameTick(void);                                 /* 0x800BBEC0 */
void MBPsysFrameTick_helper_c044(void);                     /* 0x800BC044 */

/* ---- mb_psys_create.c ---- */
gaddr mb_psys_Particle2Xp_c8e0(int64_t pool);                                            /* 0x800BC8E0 */
gaddr mb_psys_800bcae0(gaddr matrix, gaddr parent, int64_t pool, int64_t mode);          /* 0x800BCAE0 */
gaddr mb_psys_800bcbd0(gaddr matrix, gaddr parent, uint32_t flags, int64_t mode);        /* 0x800BCBD0 */
gaddr mb_psys_800bcc28(gaddr matrix, gaddr parent, uint32_t unused, gaddr blk);          /* 0x800BCC28 */
gaddr mb_psys_800bd328(gaddr matrix, gaddr parent, float size, float delay, uint32_t count,
                       uint32_t colours_a, uint32_t colours_b, uint32_t colours_c, float p0, float p1, float p2); /* 0x800BD328 */
gaddr mb_psys_800bd434(gaddr matrix, gaddr parent, float life, float width, float rate, gaddr axis); /* 0x800BD434 */
gaddr mb_psys_800be368(gaddr node, int64_t remove);                                      /* 0x800BE368 */
void MBPsysFrameTick_helper_e448(gaddr blk);                                             /* 0x800BE448 */

/* ---- mb_psys_world.c ---- */
int32_t MBNewWorldPsys_helper_d65c(gaddr out, int32_t node_id);                          /* 0x800BD65C */
void setWorldParms(gaddr node, gaddr psys, gaddr rec);                                   /* 0x800BD840 */
gaddr MBNewWorldPsys(gaddr matrix, gaddr parent, gaddr rec, int64_t mode, gaddr name);   /* 0x800BE260 */

/* ---- mb_psys_emit.c ---- */
float MBPsysRandomCone_helper_f5c0(float *cos_out, float x);        /* 0x800BF5C0 */
void MBPsysEmitterDirection(gaddr psys, gaddr matrix, gaddr out);   /* 0x800BF640 */
void mb_psys_800bf740(gaddr out1, gaddr out2, gaddr axis);          /* 0x800BF740 */
int32_t mb_psys_800bf7e4(int32_t n, gaddr counts);                  /* 0x800BF7E4 */
int64_t MBPsysAllocSlot(uint32_t size, gaddr cursor, int64_t limit); /* 0x800BF8A4 */
int32_t mb_psys_800bf908(void);                                     /* 0x800BF908 (fragment) */
int32_t mb_psys_800bf8d0(gaddr psys, gaddr matrix);                 /* 0x800BF8D0 */
int64_t mb_psys_800bf910(gaddr psys, gaddr matrix);                 /* 0x800BF910 */
int64_t mb_psys_800bf9a4(gaddr psys);                               /* 0x800BF9A4 */
int64_t mb_psys_800bfae0(gaddr psys);                               /* 0x800BFAE0 */
int64_t mb_psys_800bfbf0(gaddr psys, gaddr matrix);                 /* 0x800BFBF0 */
void MBPsysRandomCone(gaddr out, gaddr matrix, float cone, gaddr axis, gaddr perp1, gaddr perp2); /* 0x800BFCBC */
int64_t MBPsysEmitVelocity(gaddr psys, gaddr matrix);               /* 0x800BFDF8 */
int32_t mb_psys_800bfeb0(gaddr psys, gaddr matrix);                 /* 0x800BFEB0 (fragment) */
int32_t mb_psys_800bfeec(void);                                     /* 0x800BFEEC (fragment) */
int64_t MBPsysEmitOrigin(gaddr psys, gaddr matrix);                 /* 0x800BFEF4 */
int64_t mb_psys_800bff8c(gaddr psys, gaddr matrix);                 /* 0x800BFF8C */
void mb_psys_800c0010(gaddr out, gaddr m, gaddr box);               /* 0x800C0010 */
int64_t mb_psys_800c013c(gaddr psys, gaddr matrix);                 /* 0x800C013C */

/* ---- mb_psys_start.c ---- */
int32_t MBPsysDebugFlags(void);                                                      /* 0x800BE4EC */
void mb_psys_800be700(gaddr psys);                                                   /* 0x800BE700 */
void MBNewPsys(gaddr psys);                                                          /* 0x800BE990 */
void MBPsysStart(gaddr psys);                                                        /* 0x800BF3C8 */
float MBNewPsys_helper_e930(float base, float size, float a, float b, int32_t mode); /* 0x800BE930 */

/* ---- mb_psys_draw.c ---- */
int32_t MBNodePsys(gaddr node, gaddr matrix, float dist_base, float bias, int32_t draw); /* 0x800BF428 */
void MBEmitTriangle(gaddr v0, gaddr v1, gaddr v2);                                       /* 0x800C131C */

/* ---- mb_psys_drawpsys.c ---- */
int32_t MBDrawPsys(gaddr node, gaddr matrix);                                            /* 0x800C02CC */

/* ---- mb_psys_eval.c: position evaluators (the draw kinds, called through MBPsys +0x6C) ---- */
void MBPsysEvalLinear(gaddr psys, gaddr out, gaddr vel, gaddr org, float age);          /* 0x800C01AC */
void MBPsysEvalGravity(gaddr psys, gaddr out, gaddr vel, gaddr org, float age);         /* 0x800C01E4 */
void MBPsysEvalSpeed(gaddr psys, gaddr out, gaddr vel, gaddr org, float age);           /* 0x800C0224 */
void MBPsysEvalSpeedGravity(gaddr psys, gaddr out, gaddr vel, gaddr org, float age);    /* 0x800C0274 */

/* ---- mb_psys_set.c: attribute setters ---- */
int32_t mb_psys_SettingPsysAttribute_c05c(void);            /* 0x800BC05C */
void mb_psys_800bc080(gaddr node, uint32_t value);          /* 0x800BC080 */
void mb_psys_800bc0b0(gaddr node, uint32_t value);          /* 0x800BC0B0 */
void mb_psys_800bc0e0(gaddr node, uint32_t value);          /* 0x800BC0E0 */
void mb_psys_800bc110(gaddr node, float seconds);           /* 0x800BC110 */
void mb_psys_800bc1a0(gaddr node, float a, float b, float c, float d); /* 0x800BC1A0 */
void mb_psys_800bc1ec(gaddr node, float attack, float sustain); /* 0x800BC1EC */
void mb_psys_800bc36c(gaddr node, float split, float second); /* 0x800BC36C */
void mb_psys_800bc4a0(gaddr node);                          /* 0x800BC4A0 */
void mb_psys_800bc4e4(gaddr node, uint32_t capacity);       /* 0x800BC4E4 */
void mb_psys_800bc52c(gaddr node, float a, float b, float c, float d); /* 0x800BC52C */
void mb_psys_800bc5a0(gaddr node, float x, float y, float z); /* 0x800BC5A0 */
void mb_psys_800bc5ec(gaddr node, float scale);             /* 0x800BC5EC */
void mb_psys_800bc63c(gaddr node, float x, float y, float z); /* 0x800BC63C */
void mb_psys_800bc688(gaddr psys, float degrees);           /* 0x800BC688 */
void mb_psys_800bc704(gaddr node, float degrees);           /* 0x800BC704 */
void MBPsysSetPParm(gaddr node, uint32_t index, float a, float b, float c, float d); /* 0x800BC748 */
void mb_psys_800bc870(gaddr node, uint32_t texture_id);     /* 0x800BC870 */
void mb_psys_800bc8a8(gaddr node, gaddr texture_name);      /* 0x800BC8A8 */

#endif
