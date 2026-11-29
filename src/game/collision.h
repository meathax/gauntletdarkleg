/* Module "collision" (0x80074C70 .. 0x80079F44, link order).
 *
 * Three groups of routines live in this range:
 *   - the second half of the effect API (0x80074CB0 .. 0x800764DC): setters on
 *     the effect slot table and wrappers that start one particular effect;
 *   - the world collision queries (0x80076560 .. 0x80079418);
 *   - the 64 x 64 broad-phase grid over the XZ plane (0x800796E4 .. 0x80079CAC)
 *     and a debug helper.
 */
#ifndef GDL_COLLISION_H
#define GDL_COLLISION_H
#include <stddef.h>
#include <stdint.h>
#include "gdl_game.h"
#include "gdl_structs.h"

/* The effect slot (Effect, table at 0x8022D610, stride 0xD8) is in src/include/gdl_structs.h. */

#define G_EFFECTS 0x8022D610u            /* Effect[]: slot table */
#define EFFECT_HAS_SCALE_NODE 0x00000020u /* [C] scale_node is valid */
#define EFFECT_SPIN           0x00004000u /* [I] set by EffectSetSpin */
#define EFFECT_HAS_TRAIL      0x00040000u /* [C] set by EffectAddTrail */
#define EFFECT_HAS_OWNER      0x40000000u /* [I] set by EffectSetOwner */

/* The index arithmetic of the original is 32-bit and unchecked above zero. */
static inline Effect *EffectSlot(int32_t id) { return GPTR(Effect, G_EFFECTS + (uint32_t)id * 0xD8u); }

void EffectSetUser(int32_t id, int32_t sound, uint32_t user, float p64);                                 /* 0x80074C70 */
void EffectSetParams(int32_t id, float p98, uint32_t mode, float pa4, float size_rate, int32_t pa8); /* 0x80074CB0 */
void EffectSetMotion(int32_t id, gaddr pos, gaddr vel, float lifetime, float radius);                /* 0x80074D14 */
void EffectSetSpin(int32_t id, int32_t spin_a, int32_t spin_b, float rate);                          /* 0x80074EC0 */
void EffectSetParamB4(int32_t id, float value);                                                      /* 0x80074F08 */
void EffectSetOwner(int32_t id, uint32_t owner, float lifetime);                                     /* 0x80074F3C */
void EffectSetScalePercent(int32_t id, float percent);                                               /* 0x80075FE4 */

/* ---- flash / pulse state used by FlashEffectStep (0x800764DC) ---- */
typedef struct FlashState {
    float period;     /* +00 [C] 0 = idle; the phase wraps when it reaches this */
    float phase;      /* +04 [C] */
    float rate;       /* +08 [C] phase units per half field */
    int32_t base;     /* +0C [C] integer stored by FlashStateInit; added to the phase for the node call */
    int32_t repeats;  /* +10 [C] cycles left after the current one */
    float level;      /* +14 [C] 999.0 after FlashStateInit */
} FlashState;
GDL_SIZE(FlashState, 0x18);

void FlashStateInit(FlashState *s, int32_t base, int32_t period, float rate, int32_t repeats); /* 0x80076560 */
void FlashApplyToNode(const FlashState *s, gaddr node, gaddr guard);                           /* 0x800763EC */
int32_t FlashEffectStep(FlashState *s, gaddr node, gaddr guard);                               /* 0x800764DC */

/* ---- world collision helpers ---- */
float PointSegmentDistSq(const float *point, const float *origin, const float *dir, float length, gaddr closest); /* 0x800780B0 */
float SegmentSegmentDistSq(const float *p1, const float *d1, float len1, float *out, const float *p2, const float *d2, float len2); /* 0x80078334 */
float SegmentFlatEdgeDistSq(const float *a, const float *b, float *out, float x1, float z1, float x2, float z2, int32_t ignore_height); /* 0x800789A0 */
void VecAlignToNormal(float x, float y, float z, float *out, const float *normal, float k);  /* 0x80078BCC */
void VecAlignFromNormal(const float *v, float *out, const float *normal, float k);           /* 0x80078C90 */
void MatFromNormal(float *out, const float *normal, float k);                                /* 0x8007659C */
float PointSegmentDistApprox(const float *point, const float *a, const float *b, gaddr closest); /* 0x80077EB8 */
float PointSegmentDistSqXZ(float px, float pz, float ox, float oz, float dx, float dz, float *out_x, float *out_z); /* 0x800781E0 */
int32_t SlideAgainstWallXZ(const float *pos, float *move, const float *plane_point, const float *plane_normal, float radius); /* 0x80077C50 */

/* ---- world collision queries ---- */
#define G_COLL_TRACE_MIN_NY 0x8021CFA0u /* float: lower limit on normal.y of the surfaces a trace tests */
#define G_COLL_TRACE_MASK 0x8021CFA4u   /* int: what the trace tests (bit set chosen by each entry point) */
#define G_COLL_TRACE_MAX_NY 0x8021CFB0u /* float: upper limit on normal.y */
#define G_COLL_RESULT 0x8022FF00u       /* shared trace result; +0x24 three floats copied out by the entry points */
#define G_COLL_DEBUG_RESULT 0x8022FFA0u /* result buffer of CollTraceCameraDebug */

#define G_COLL_TRACE_FROM 0x8022FEB0u   /* float[3]: start of the trace in progress */
#define G_COLL_TRACE_TO 0x8022FF80u     /* float[3]: end of the trace in progress */

/* Collision triangle.  Its plane frame has the origin at the first corner
 * and +Y along the normal; the other two corners are (x1, z1) and (x2, z2)
 * in that frame, in 1/64 units. */
typedef struct CollTri {
    int16_t min_y;    /* +00 [I] height range of the triangle, compared with the lo/hi of CollTraceTriList */
    int16_t max_y;    /* +02 [I] */
    float k;          /* +04 [C] 1 / (1 + normal.y), for VecAlignToNormal / VecAlignFromNormal */
    float normal[3];  /* +08 [C] unit normal */
    float origin[3];  /* +14 [C] first corner, world coordinates */
    int16_t x1, z1;   /* +20 [C] second corner */
    int16_t x2, z2;   /* +24 [C] third corner */
} CollTri;
GDL_OFFSET(CollTri, normal, 0x08); GDL_OFFSET(CollTri, origin, 0x14); GDL_OFFSET(CollTri, x2, 0x24); GDL_SIZE(CollTri, 0x28);

int32_t CollTraceCrossesTri(const CollTri *tri, gaddr hit);                    /* 0x80079418 */
#define G_COLL_PROBE_RESULT 0x8022FEC0u /* default result buffer of CollProbeVertical */
int32_t CollProbeVertical(gaddr pos, gaddr result, float radius, float from_dy, float to_dy, int32_t with_objects, uint32_t kind); /* 0x80077900 */
float CollFloorHeight(gaddr pos, float fallback, float radius, uint32_t kind);  /* 0x800779D0 */
int32_t CollTraceWalls(gaddr from, gaddr to, gaddr out, uint32_t kind);        /* 0x80077A28 */
int32_t CollTraceMove1(gaddr from, gaddr to, gaddr out, uint32_t radius_bits); /* 0x80077AF0 */
int32_t CollTraceMove2(gaddr from, gaddr to, gaddr out, uint32_t radius_bits); /* 0x80077BA0 */
int32_t CollTraceAll(gaddr from, gaddr to, gaddr out, uint32_t radius_bits);   /* 0x80077DA8 */
int32_t CollTraceCameraDebug(gaddr from, gaddr to);                            /* 0x80077E50 */

/* ---- broad-phase grid ----
 * 64 x 64 cells over the XZ extent of the level.  A cell holds the head of
 * two singly linked lists of indices: creatures (players and monsters, table
 * G_CREATURES, link at +0x1DC) and objects (table *G_ITEMS, link at +0xBA).
 * -1 ends a list. */
typedef struct CollGridCell {
    int16_t creature_head; /* +0 [C] */
    int16_t object_head;   /* +2 [C] */
} CollGridCell;

#define G_COLL_GRID 0x80230000u          /* CollGridCell[64][64], index [z][x] */
#define G_COLL_CREATURE_MARGIN 0x8021CFC4u /* float: added to the radius of a creature query */
#define G_COLL_ORIGIN_X 0x8021CFC8u      /* float: world x of cell column 0 */
#define G_COLL_CELL_SIZE 0x8021CFCCu     /* float: larger world extent / 64 */
#define G_COLL_INV_CELL_SIZE 0x8021CFD0u /* float */
#define G_COLL_ORIGIN_Z 0x8021CFD4u      /* float: world z of cell row 0 */
#define G_COLL_OBJECT_MARGIN 0x8021CFD8u /* float: added to the radius of an object query */
#define G_WORLD_BOUNDS 0x8022BFF0u       /* level header; floats +0x14 min x, +0x1C min z, +0x20 max x, +0x28 max z */

#define G_CREATURE_COUNT 0x8021CD28u     /* int */
#define G_CREATURES 0x80220BB0u          /* creature records, stride 0x368: +0x2C position, +0x9C in use, +0x1DC s16 grid link */
#define CREATURE_STRIDE 0x368u
#define G_OBJECT_COUNT 0x8021CDA0u       /* int */
#define G_ITEMS 0x8021CDA8u            /* gaddr: object records, stride 0xD8: +0x00 gaddr definition, +0x2C position, +0xAC s16 (-1 = free), +0xBA s16 grid link */
#define OBJECT_STRIDE 0xD8u

/* iterator state of the creature query */
#define G_CQ_X 0x80201310u       /* int: current column */
#define G_CQ_Z 0x80201314u       /* int: current row */
#define G_CQ_X0 0x80201318u      /* int: first column */
#define G_CQ_Z0 0x8020131Cu      /* int: first row */
#define G_CQ_X1 0x80201320u      /* int: last column */
#define G_CQ_Z1 0x80201324u      /* int: last row */
#define G_CQ_NEXT 0x80201328u    /* int: next creature index, negative = advance to the next cell */
/* iterator state of the object query */
#define G_OQ_X 0x8020132Cu
#define G_OQ_Z 0x80201330u
#define G_OQ_X0 0x80201334u
#define G_OQ_Z0 0x80201338u
#define G_OQ_X1 0x8020133Cu
#define G_OQ_Z1 0x80201340u
#define G_OQ_NEXT 0x80201344u

void CollGridSetup(float creature_margin, float object_margin);   /* 0x800796E4 */
int32_t CollGridCellX(float x);                                   /* 0x80079758 */
int32_t CollGridCellZ(float z);                                   /* 0x80079794 */
void CollGridInsertObject(int32_t index);                         /* 0x800797D0 */
void CollGridInsertCreature(int32_t index);                       /* 0x80079870 */
void CollGridRebuild(void);                                       /* 0x80079900 */
void CollGridCreatureQueryBegin(const float *pos, float radius);  /* 0x80079A24 */
int32_t CollGridCreatureQueryNext(void);                          /* 0x80079AF8 */
void CollGridObjectQueryBegin(const float *pos, float radius);    /* 0x80079BD8 */
int32_t CollGridObjectQueryNext(void);                            /* 0x80079CAC */

/* ---- debug ---- */
#define G_PAD_HELD 0x8021CCDCu     /* u32: button bits tested when "pressed" is 0 */
#define G_PAD_PRESSED 0x8021CD04u  /* u32: button bits tested when "pressed" is not 0 */
void DebugTweakFloat(uint32_t dec_mask, uint32_t inc_mask, float *value, float step, float reset, int32_t pressed); /* 0x80079EA0 */

/* ---- level clear colour and light (collision_level.c) ---- */
#define G_LEVEL_LIGHT_POS 0x80158CF4u         /* float[3]: position passed for the level light */
#define G_LEVEL_DEFAULT_LIGHT_DIR 0x8012E400u /* float[3] (rodata): (-0.3, -1.4, 1) */
void LevelSetClearColor(uint32_t rgb);                     /* 0x80079D84 */
gaddr LevelAddDefaultLight(void);                          /* 0x80079DD4 */
gaddr LevelAddLight(const float *dir, float intensity);    /* 0x80079E28 */

/* ---- level collision grid walked by the trace (collision_trace.c) ----
 * The level header at G_WORLD_BOUNDS carries a second, coarser grid used by
 * the trace core: +0x44 float cell size, +0x48 float 1 / cell size,
 * +0x4C int number of columns (along u), +0x50 int number of rows (along v).
 * The swept segment of the trace in progress is kept in the plane (u, v). [I] */
#define G_LGRID_FROM_U 0x802012F4u   /* float: start of the swept segment, u */
#define G_LGRID_FROM_V 0x802012F8u   /* float: start, v */
#define G_LGRID_TO_U 0x802012FCu     /* float: end, u */
#define G_LGRID_TO_V 0x80201300u     /* float: end, v */
#define G_LGRID_ORIGIN_U 0x80201304u /* float: u of column 0 */
#define G_LGRID_ORIGIN_V 0x80201308u /* float: v of row 0 */
int32_t CollisionGridCheck(int32_t *pcol, int32_t *prow, float steep, float dv, float slope, float half_width); /* 0x80076DD4 */

#define G_COLL_MARK 0x8021CFB8u      /* s8: stamp of the trace in progress in the triangle mark array */
#define G_COLL_TRACE_DIR 0x8022FFE0u /* float[3]: direction of the trace in progress [I] */
float CollSweepSphereTri(const CollTri *tri, float *hit, float radius); /* 0x80078D74 */
float CollTraceTriList(int32_t base, int32_t count, float radius, gaddr out_tri, gaddr indices, gaddr out_hit,
                       int32_t lo, int32_t hi, int32_t unfiltered); /* 0x80076660 */

/* ---- effect starters (collision_fx.c): wrappers that start one particular effect and set it up ----
 * Tables of definition indices live in the executable's read-only data; each is indexed with a 4-bit
 * element (or a small index) and holds effect definition numbers or sound numbers. */
#define T_FX_SOUND 0x8012E1A4u      /* u32[16]: sound / definition number by element (EffectStartBurstSmall, EffectStartThrown) */
#define T_FX_THROWN 0x8012E1B8u     /* u32[16]: definition of EffectStartThrown by element */
#define T_FX_RING 0x8012E1CCu       /* u32[16]: definition of EffectStartRing by element */
#define T_FX_TABLE 0x8012E1E0u      /* u32[]: definition of EffectStartTable */
#define T_FX_PAIR 0x8012E1F0u       /* u32[]: definitions of EffectStartPair (+0x10 is the first one) */
#define T_FX_COLOURS 0x80156F50u    /* u32[]: colour of an element, MBNodeSetColour argument */
#define G_PLAYER_SHOT_TREE 0x802351B0u /* gaddr[]: atree set of the shot of each player */
#define T_FX_SHOT_MODE 0x8015513Cu  /* u32[]: EffectSetParams mode of the shot of each player */
#define G_PLAYER_NODE_BASE 0x8021E3FCu /* player records (stride 0x964): +0 is the node the aura attaches to */
#define G_FX_SPECIAL_COUNT 0x8021CE90u /* int32: when 10, EffectStartBurst of type 0x14 sprays three plumes */
#define V_FX_UP 0x80158D3Cu         /* float[3] (rodata): vector rotated and tilted for the plume sprays */
#define V_FX_AXIS 0x80158D48u       /* float[3] (rodata): axis of the plume */
#define V_FX_THROWN_VEL 0x80155150u /* float[3] (rodata): velocity argument of EffectStartThrown */

void EffectAddTrail(int32_t id, int32_t texture, uint32_t word8, uint32_t byte2, float width, float trail_param);      /* 0x80074DFC */
int32_t EffectStartAt(uint32_t type, gaddr pos, gaddr motion_pos, float duration, uint32_t flags, int32_t sound,
                      uint32_t user_b8, uint32_t user_bc);                                                             /* 0x80074F84 */
int32_t EffectStartAtPlain(uint32_t type, gaddr pos, gaddr motion_pos, float duration);                                /* 0x80075028 */
int32_t EffectStartSimple(uint32_t type, gaddr pos);                                                                   /* 0x80075050 */
int32_t EffectStartPlayerShot(int32_t player, int32_t owner, gaddr pos, gaddr dir, float speed, float damage, float lifetime); /* 0x80075078 */
int32_t EffectStartPlume(gaddr pos, gaddr motion_pos, float life, float p_a4, int32_t keep_owner);                     /* 0x80075178 */
int32_t EffectStartBurst(gaddr pos, float damage, int32_t type);                                                       /* 0x80075248 */
int32_t EffectStartAura(gaddr pos, float damage);                                                                      /* 0x800754B0 */
int32_t EffectStartBurstSmall(gaddr pos, float damage, float size, uint32_t mode, int32_t owner);                      /* 0x80075600 */
void EffectStartThrown(gaddr pos, gaddr motion_pos, float lifetime, float damage, float size, uint32_t mode, int32_t owner, uint32_t user); /* 0x800756F8 */
int32_t EffectStartType18(gaddr pos);                                                                                  /* 0x80075860 */
int32_t EffectStartRing(gaddr pos, float damage, float size, uint32_t mode, int32_t owner);                            /* 0x80075890 */
int32_t EffectStartTable(gaddr pos, int32_t index);                                                                    /* 0x800759D4 */
int32_t EffectStartPair(gaddr pos, int32_t first, int32_t colour);                                                     /* 0x80075A18 */
int32_t EffectStartPlayerAura(int32_t player, float duration);                                                         /* 0x80075B58 */
int32_t EffectStartDefined(gaddr pos, int32_t index);                                                                  /* 0x80075C40 */
int32_t EffectStartDefinedHigh(gaddr pos, int32_t index);                                                              /* 0x80075CAC */
int32_t EffectStartSpell(gaddr obj);                                                                                   /* 0x80075D0C */
void EffectBuildScaleNode(int32_t id);                                                                                 /* 0x80075E00 */

/* ---- collision shape nodes (collision_shape.c): COLCIR / COLCYL / COLARC debug-and-hit volumes ---- */
void ShapeNodeSetScale(gaddr node, float x, float z, float rot_x, float rot_y, int32_t orient);                        /* 0x8007606C */
void ShapeNodeSetScaleUniform(gaddr node, float s, int32_t orient);                                                    /* 0x800761E8 */
void ShapeNodeSetScale2(gaddr node, float x, float z, float rot_x, float rot_y, int32_t orient);                       /* 0x80076218 */
gaddr ShapeNodeNew(float x, float z, float rot_x, float rot_y, gaddr parent, gaddr axes, int32_t order, int32_t cylinder); /* 0x80076240 */
gaddr ShapeCircleNew(float x, float rot_x, float rot_y, gaddr parent, gaddr axes, int32_t order);                      /* 0x80076374 */
gaddr ShapeCylinderNew(float x, float z, float rot_x, float rot_y, gaddr parent, gaddr axes, int32_t order);           /* 0x800763B4 */

/* ---- the object part of the trace (collision_trace.c) ---- */
#define G_TRACE_LINE_P0 0x8022FFF0u   /* float[3]: start of the trace line in progress (copy of *from) */
#define G_TRACE_LINE_P1 0x8022FF90u   /* float[3]: end of the trace line (copy of *to) */
#define G_TRACE_LINE_DIR 0x8022FFE0u  /* float[3]: P1 - P0 */
#define G_TRACE_Y_MAX 0x8021CFBCu     /* float: lower of the two end heights, minus the radius (the range tested against triangle heights) */
#define G_TRACE_Y_MIN 0x8021CFA8u     /* float: higher of the two end heights, plus the radius */
#define G_TRACE_BEST_DIST 0x802012E4u /* float: best distance of the object hits (1e21 = none) */
#define G_TRACE_BEST_OBJ 0x802012E0u  /* gaddr: object that gave it */
#define G_TRACE_BEST_POS 0x802012E8u  /* float[3]: hit point of that object */
#define G_TRACE_BEST_TRI 0x8021CFB4u  /* gaddr: triangle of that hit */
#define G_TRACE_BEST_TRI_INDEX 0x8021CFC0u /* int: index of that triangle */
#define G_TRACE_OBJ_HIT 0x8022FF64u   /* float[3]: hit point of the closest object hit (flag 0x200 objects), +0xC distance, +0x10 object */
void CollTraceObject(gaddr obj, float radius, int32_t count, gaddr indices);  /* 0x8007697C */

#define G_COLL_TRACE_LEN 0x8021CFACu  /* float: length of the trace in progress (VecNormalizeApprox result) */
int32_t CollTrace(gaddr from, gaddr to, gaddr result, uint32_t flags, float radius, int32_t kind_mask); /* 0x80077074 */

#endif
