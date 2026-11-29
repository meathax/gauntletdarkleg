/* MB renderer core (module mb_core, 0x800A0C68 .. 0x800A6474): frustum
 * distance, deferred transparent lists, texture records and texture-memory
 * bookkeeping, shading constants, camera set-up.
 * Culling (cull.c) and projection (view.c) of the same module are declared
 * in gdl_engine.h. */
#ifndef GDL_MB_CORE_H
#define GDL_MB_CORE_H
#include "gdl_engine.h"

/* ---- globals (guest addresses) ---- */
#define G_MB_EDGE_FLAGS 0x8021D174u       /* u32: MB_EDGE_* planes the last MBSphereFrustumDistance sphere is behind */
#define G_MB_EDGE_PLANE 0x8021D17Cu       /* u32: MB_EDGE_* code of the nearest plane of that call (0 = none) */
#define G_MB_HEADING_COS 0x8021D188u      /* float: cosine of the view heading + pi (set by MBViewHeadingSinCos 0x800A1614) */
#define G_MB_HEADING_SIN 0x8021D18Cu      /* float: sine of the same angle */
#define G_MB_ALPHA_DIST_COUNT 0x8021D190u /* s32: entries in G_MB_ALPHA_DIST_LIST */
#define G_MB_LAYER_2 0x8021D180u          /* gaddr: third top-level group */
#define G_MB_FLUSH_SORT_NODE 0x8021D184u  /* gaddr: top-level "flush alpha sort" node */
#define G_MB_FLUSH_DIST_NODE 0x8021D1A0u  /* gaddr: top-level "flush alpha dist" node */
#define G_MB_LAYER_WORLD 0x8021D194u      /* gaddr: default parent of new object nodes */
#define G_MB_LAYER_0 0x8021D198u          /* gaddr: parent of new object nodes created with flag 0x2000 */
#define G_MB_ALPHA_SORT_COUNT 0x8021D19Cu /* s32: entries in G_MB_ALPHA_SORT_LIST */
#define G_MB_CUR_TEXTURE 0x8021D1A4u      /* gaddr: MBTexture currently bound, -1 = none */
#define G_MB_MODEL_COUNT 0x8021D1E8u      /* u32: models loaded (0 = no textures yet) */
#define G_MB_ALPHA_SORT_LIST 0x80237E60u  /* MBAlphaEntry[255] */
#define G_MB_ALPHA_DIST_LIST 0x8023BE60u  /* MBAlphaEntry[255] */
#define G_MB_SPHERE_VIEW_POS 0x80237D30u  /* float[3]: view-space centre of the last MBWorldSphereFrustumDistance sphere */
#define G_MB_MODEL_BASE 0x80247F30u       /* gaddr[]: model data block per model */
#define G_MB_MODEL_TEXTURES 0x80249B30u   /* gaddr[]: MBTexture array per model */
#define G_MB_ALPHA_FLUSH_ACTIVE 0x80157AE8u /* u32: 1 while a deferred list is being drawn */
#define G_MB_TEX_MIP_OFFSET 0x801571E0u   /* u32[9][4]: 8-byte units before the largest stored level in a full mip chain, by largest LOD number and tLOD bits 21..22 */
#define G_MB_ASM_CTX 0x80157E84u          /* gaddr: state block of the assembly mesh path */

#define G_SHADE_FLAT_A 0x80157284u        /* float: first flat-shade term, 0..1 */
#define G_SHADE_FLAT_B 0x80157288u        /* float: second flat-shade term, 0..1 */
#define G_SHADE_LIT_SCALE 0x80244EA0u     /* float: the eight shading constants below are stored times 255 */
#define G_SHADE_LIT_OFFSET 0x80244EA4u
#define G_SHADE_PRELIT_SCALE 0x80244EA8u
#define G_SHADE_PRELIT_OFFSET 0x80244EACu
#define G_SHADE_FLAT 0x80244EB0u          /* float: (A + B) * 255 */
#define G_TYPE7_COLOR1 0x80244EB4u
#define G_TYPE7_COLOR0 0x80244EB8u
#define G_SHADE_4EBC 0x80244EBCu
#define G_MB_CLEAR_COLOR 0x80244EC4u      /* u32: 0x00RRGGBB */

/* player view limit */
#define G_BOSS_CAM_ACTIVE 0x80157168u     /* u32 [C]: boss camera initialised (0 = BossCamUpdate initialises it, then 1; cleared by BossFightStart and before a level); non-zero also turns the screen-edge limiter off and lets the boss camera decide whether cameras update (was G_BOSS_CAM_ACTIVE / G_BOSS_CAM_ACTIVE) */
#define G_GAME_CAMERA_MATRIX 0x80237D40u     /* float[]: camera-to-world 3x4 of the game camera; words +0x8C and +0xA4 [I] are compared to allow sliding */
#define PLAYER_POS 0x44                      /* [C] float[3] in the player record */
#define PLAYER_RADIUS 0x7E4                  /* [C] float */
#define FN_PLAYER_SCREEN_EDGE_LIMIT 0x8005D7F8u /* int PlayerScreenEdgeLimit(player word 0, float *move) */

/* polygon lists */
#define G_MB_POLY_VERTS_USED 0x8021D1B0u     /* s32: vertices handed out of G_MB_POLY_VERTS */
#define G_MB_POLY_INSTANCE_COUNT 0x8021D1B4u /* s32: slots of the instance pool in use (high-water mark) */
#define G_MB_POLY_NODE 0x8021D1C0u           /* gaddr: default polygon-list node */
#define G_MB_POLY_HEADER_COUNT 0x8021D1C4u   /* s32: headers in use, 16 at most */
#define G_MB_POLY_VERTS 0x802403A0u          /* MBPolyVert[]: shared vertex pool */
#define G_MB_POLY_HEADERS 0x802433A0u        /* MBPolyHeader[16] */
#define G_MB_POLY_INSTANCES 0x802434A0u      /* MBPoly[128] */
#define G_MB_POLY_DEFAULT_UV 0x80133410u     /* float[][4][2]: default corner coordinates, first row for 3 vertices */
#define G_MB_IDENTITY_MATRIX 0x80158D60u     /* float[12] */

/* lights */
#define G_MB_LIGHT_COUNT 0x8021D1C8u         /* s32: lights in use, 16 at most */
#define G_MB_LIGHTS 0x802446A0u              /* MBLight[16] */
#define G_MB_DEFAULT_LIGHT 0x80244ED0u       /* MBLight used while the table is empty */
#define G_MB_LIGHT_DIR_DIRECTIONAL 0x8013349Cu /* float[3]: (-0.3, -1.4, 1) */
#define G_MB_LIGHT_DIR_POINT 0x801334A8u     /* float[3]: (0, 0, 1) */

/* texture-memory allocation cursors: current set and its saved copy */
#define G_MB_TMEM 0x80204260u             /* u32[9]: words 0..3 and 5..7 are allocation cursors [I], word 4 is not touched here, word 8 a counter [I] */
#define G_MB_TMEM_SAVED 0x80204288u       /* u32[8]: copy of words 0..3, 5..7 and 8 */
#define G_MB_TMEM_42A8 0x802042A8u        /* u32: cleared with the cursors */

/* MBSphereFrustumDistance plane codes */
#define MB_EDGE_NEAR 0x001
#define MB_EDGE_LEFT 0x010
#define MB_EDGE_RIGHT 0x020
#define MB_EDGE_TOP 0x100
#define MB_EDGE_BOTTOM 0x200

/* MB_NODE_OBJECT_ID / MB_NODE_SORT_BIAS (MBNode +0x10 / +0x24): gdl_structs.h, shared with mb_tree.h */
/* MB_NODE_SORT_SCALE_FAR / MB_NODE_SORT_SCALE_NEAR: gdl_structs.h */

/* ---- transformed vertex of the C drawing path, 40 bytes ---- */
#define G_MB_XFORM_VERTS 0x8021D1A8u /* gaddr: MBXformVert array */
typedef struct MBXformVert {
    float sx, sy;     /* +00 [C] screen position */
    float shade;      /* +08 [I] interpolated linearly by the clipper */
    float s_over_z;   /* +0C [C] texture coordinates divided by view-space z */
    float t_over_z;   /* +10 [C] */
    float w;          /* +14 [C] wscale / z */
    float x, y, z;    /* +18 [C] view-space position */
    uint8_t pad_24[4];
} MBXformVert;
GDL_OFFSET(MBXformVert, w, 0x14); GDL_OFFSET(MBXformVert, x, 0x18); GDL_SIZE(MBXformVert, 0x28);

/* ---- light record, 0x40 bytes ---- */
#define MB_LIGHT_ACTIVE 0x1u      /* [C] */
#define MB_LIGHT_DIRECTIONAL 0x2u /* [C] no position: not transformed, never in range */
typedef struct MBLight {
    uint32_t flags;         /* +00 [C] MB_LIGHT_* */
    float pos[3];           /* +04 [C] world position */
    float pos_local[3];     /* +10 [C] position in the space set by MBLightsToView */
    float dir[3];           /* +1C [C] world direction, unit length */
    float dir_local[3];     /* +28 [C] direction in that space */
    float intensity;        /* +34 [C] */
    float intensity_scaled; /* +38 [C] intensity * MBView.ambient_scale */
    float range;            /* +3C [C] horizontal reach, <= 0 = unlimited */
} MBLight;
GDL_OFFSET(MBLight, dir, 0x1C); GDL_OFFSET(MBLight, intensity, 0x34); GDL_SIZE(MBLight, 0x40);

/* ---- polygon lists ---- */
typedef struct MBPolyVert {
    float pos[3];  /* +00 [C] */
    float u, v;    /* +0C [C] */
    int16_t state; /* +14 [C] 0 = set, 0x7FFF = unused */
    uint8_t pad_16[2];
} MBPolyVert;
GDL_SIZE(MBPolyVert, 0x18);
typedef struct MBPoly {
    int8_t vert_count;  /* +00 [C] 0 = free, -1 = end of the used part of the pool */
    uint8_t flag_01;    /* +01 [I] cleared on allocation */
    uint8_t flag_02;    /* +02 [I] cleared on allocation */
    uint8_t pad_03;
    int32_t texture;    /* +04 [C] texture id, 0 = none */
    uint32_t colour;    /* +08 [I] 0x00FFFFFF on allocation */
    uint16_t word_0c;   /* +0C [I] cleared on allocation */
    uint16_t word_0e;   /* +0E [I] cleared on allocation */
    int32_t first_vert; /* +10 [C] index of its first vertex in the block of the header */
    gaddr verts;        /* +14 [C] MBPolyVert[4]; kept when the slot is reused */
    gaddr prev;         /* +18 [C] */
    gaddr next;         /* +1C [C] */
    gaddr list_head;    /* +20 [C] the owning header (its first word is the list head) */
} MBPoly;
GDL_OFFSET(MBPoly, verts, 0x14); GDL_OFFSET(MBPoly, list_head, 0x20); GDL_SIZE(MBPoly, 0x24);
typedef struct MBPolyHeader {
    gaddr first;        /* +00 [C] first MBPoly of the list */
    gaddr verts;        /* +04 [C] its block in the vertex pool */
    int32_t vert_count; /* +08 [C] size of that block */
    int32_t verts_used; /* +0C [C] vertices of the block handed to instances */
} MBPolyHeader;
GDL_SIZE(MBPolyHeader, 0x10);

/* views */
#define G_MB_VIEWS 0x8024AF60u            /* MBView[4] */
#define MB_VIEW_COUNT 4

/* frame level */
#define MBC_FLAG_D1FC 0x8021D1FCu         /* u32: cleared by MBRendererReset (the game sets it from the game flags) */
#define MBC_SCREEN_WIDTH 0x8021D318u      /* s32: configured screen width (given to MBSetScreenSize) */
#define MBC_SCREEN_HEIGHT 0x8021D30Cu     /* s32: configured screen height */
#define G_MB_FRAMES_DRAWN_C 0x80244F10u   /* u32: frames completed (also G_MB_FRAMES_DRAWN in mb_assets.h) */
#define MBC_FRAME_END 0x8021D1D0u         /* u32: CP0 Count at the end of the last frame (G_MB_FRAME_END in mb_assets.h) */
#define MBC_FRAME_COUNT 0x8021D1D4u       /* u32: frames started (G_MB_FRAME_COUNT in mb_assets.h) */
/* per-frame statistics words (G_MB_STATS 0x8024B450 in mb_tree.h) */
#define MBC_STAT_OBJECTS_SEEN 0x8024B450u    /* u32: objects that reached MBDrawObjectNode */
#define MBC_STAT_OBJECTS_IN_VIEW 0x8024B464u /* u32: ... that were not culled */
#define MBC_STAT_OBJECTS_UNCLIPPED 0x8024B468u /* u32: ... that straddle no clip plane */
#define MBC_STAT_OBJECTS_DRAWN 0x8024B46Cu   /* u32: objects handed to a drawing routine by MBAlphaListFlush */
#define MBC_STAT_FIFO_WAIT_TICKS 0x8024B480u /* u32: Count ticks spent in MBFifoThrottleWait */
#define MBC_STAT_C_DRAW_TICKS 0x8024B4ACu    /* u32: Count ticks spent in MBDrawObject (C path) */
#define MBC_STAT_TRIS_DIRECT 0x8024B454u     /* u32: triangles of object lists emitted without clip test */
#define MBC_STAT_TRIS_EMITTED 0x8024B460u    /* u32: triangles emitted unclipped by MBDrawTriClipCheck */
#define MBC_STAT_TRIS_FROM_CLIPPER 0x8024B45Cu /* u32: triangles emitted by MBClipTriangle */
#define MBC_STAT_POLYS_DRAWN 0x8024B47Cu     /* u32: polygons of polygon lists handed to MBPolyListDraw */
#define MBC_STAT_TRIS_DIRECT_TICKS 0x8024B48Cu /* u32: Count ticks of the direct triangle loop */
#define MBC_STAT_TRIS_CLIPPED_TICKS 0x8024B490u /* u32: Count ticks of the clip-checked triangle loop */
#define MBC_STAT_TRI_EMIT_TICKS 0x8024B494u  /* u32: Count ticks inside MBEmitTriangle called from MBDrawTriClipCheck */
#define MBC_STAT_POLYLIST_TICKS 0x8024B498u  /* u32: Count ticks of the last MBNodePolyList */
#define G_MB_POLY_FAN_VERTS 0x8021D1BCu      /* u32: vertices of the polygon block being drawn (passed on as the clipper's last argument) */
#define G_MB_POLY_BIAS16 0x8021D1B8u         /* s16: running depth-bias increment of the polygon list being drawn */

/* guest routines called through the bridge */
#define FN_MB_EMIT_TRIANGLE 0x800C131Cu     /* MBEmitTriangle(v2, v1, v0): writes the triangle into the Glide FIFO */
#define FN_MB_XFORM_VERTS_PRELIT 0x800A9CA0u /* MBXformVertsPrelit(block {verts, count, ..., float, float}, matrix) */
#define FN_MB_ALPHA_COMBINE 0x800FE798u     /* grAlphaCombine(function, factor, local, other, invert) */
#define FN_MB_COLOR_COMBINE 0x800FF360u     /* grColorCombine(function, factor, local, other, invert) */
#define FN_GDBG_SET_5 0x80106D94u           /* gdbg_80106d94(5) */
#define FN_GR_CONSTANT_COLOR_VALUE 0x800FF668u /* grConstantColorValue(color) */
#define FN_GR_DEPTH_BIAS_LEVEL 0x800FF810u  /* grDepthBiasLevel(level) */
#define FN_READ_CP0_COUNT 0x80010FBCu       /* u32 ReadCp0Count(void) */
#define FN_GR_SST_STATUS 0x801023D0u        /* u32 grSstStatus(void) */
#define FN_GLIDE_OPEN_WINDOW 0x800DDEB4u    /* void GlideOpenWindow(void) */
#define FN_VEC_NORMALIZE 0x800C71ECu        /* math_800c71ec(float *v): scales v to unit length in place */
#define FN_GR_FOG_MODE 0x800FFBD0u
#define FN_GR_DEPTH_BUFFER_MODE 0x800FF930u
#define FN_GR_DEPTH_MASK 0x800FFA10u
#define FN_GR_TEX_MIPMAP_MODE 0x80102C38u   /* grTexMipMapMode(tmu, mode, lodBlend) */
#define FN_GR_BUFFER_CLEAR 0x800FEB7Cu      /* grBufferClear(color, alpha, depth) */
#define FN_GR_ALPHA_BLEND_FUNCTION 0x800FE6A4u
#define FN_GR_ALPHA_TEST_FUNCTION 0x800FEA4Cu
#define FN_GR_ALPHA_TEST_REFERENCE_VALUE 0x800FEAE8u
#define FN_GR_TEX_FILTER_MODE 0x80102A68u   /* grTexFilterMode(tmu, min, mag) */
#define FN_GU_TEX_COMBINE_FUNCTION 0x80104F70u
#define FN_DEBUG_PRINTF 0x800C4784u         /* void DebugPrintf(const char *fmt, ...) */
#define FN_FATAL_ERROR 0x800C486Cu          /* void FatalError(const char *msg) */
#define FN_MB_ALPHA_LIST_FLUSH 0x800A13C0u  /* int MBAlphaListFlush(MBAlphaEntry *list, int count) */
#define FN_QSORT_B80C 0x8011B80Cu           /* void qsort_b80c(base, count, size, compare): the library qsort */
#define FN_MB_ALPHA_COMPARE 0x800A1164u     /* int compare(const MBAlphaEntry *, const MBAlphaEntry *) by sort_key */
#define FN_MB_DRAW_BILLBOARD_BLIT 0x800AD18Cu /* MBDrawBillboardBlit(node, matrix entry) */
#define FN_MB_DRAW_PSYS 0x800C02CCu         /* int MBDrawPsys(node, matrix entry) */
#define MB_NODE_BILLBOARD_BLIT 8            /* MBNode.type: one billboard blit */
#define MB_NODE_PSYS 12                     /* MBNode.type: particle system */
#define FN_MB_NEW_NODE 0x800AB7B8u          /* gaddr MBNewNode(parent, matrix, type) */
#define FN_MB_BIND_TEXTURE_C 0x800B9C68u    /* MBBindTextureCPath(tex) */
#define FN_GR_DEPTH_BUFFER_FUNCTION 0x800FF8A0u
#define FN_GR_TEX_LOD_BIAS_VALUE 0x80102B5Cu /* grTexLodBiasValue(tmu, float bias) */
#define FN_GR_TEX_DOWNLOAD_TABLE 0x800FA6E8u /* grTexDownloadTable(tmu, type, void *data) */
#define FN_GR_TEX_NCC_TABLE 0x80102E48u     /* grTexNCCTable(tmu, table) */
#define FN_GU_TEX_MISC_5940 0x80105940u     /* gu_misc_80105940(tmu, a, b, float level) */
#define FN_GR_TEX_CLAMP_MODE 0x801025CCu    /* grTexClampMode(tmu, s_clamp, t_clamp) */
#define FN_GR_TEX_SOURCE 0x80102F24u        /* grTexSource(tmu, startAddress, evenOdd, GrTexInfo *) */
#define FN_GR_TEX_COMBINE 0x8010269Cu       /* grTexCombine(tmu, rgb_fn, rgb_factor, a_fn, a_factor, rgb_inv, a_inv) */

/* GrTexInfo as the game's Glide 2 build lays it out */
typedef struct MBGrTexInfo {
    int32_t small_lod;    /* +00 */
    int32_t large_lod;    /* +04 */
    int32_t aspect_ratio; /* +08 */
    int32_t format;       /* +0C */
    uint32_t data;        /* +10 */
} MBGrTexInfo;
#define G_MB_NULL_TEX_INFO 0x80157270u      /* MBGrTexInfo: 1x1 placeholder bound by MBResetTextureState */
#define G_MB_TEX_STATE_71DC 0x801571DCu     /* u32: set to 2 by MBResetTextureState */

/* core_frustum.c */
void MBSetCameraThunk(const float *pos, const float *rot);              /* 0x800A0C68 */
float MBSphereFrustumDistance(const float *view_pos, float radius);     /* 0x800A0C84 */
float MBWorldSphereFrustumDistance(const float *world_pos, float radius, const float *cam_matrix); /* 0x800A0DC8 */
void MBSetDepthFunc(uint32_t func);                                     /* 0x800A10AC */
void MBSetLodBias(float bias);                                          /* 0x800A10D0 */
void MBRotateByHeading(float *m);                                       /* 0x800A15C8 */
void MBSetCamera(const float *pos, const float *rot);                   /* 0x800A5950 */
int32_t PlayerMoveViewLimit(gaddr player, gaddr move, int32_t slide);   /* 0x800A0E0C */
void MBInitLayers(int32_t create);                                      /* 0x800A2780 */

/* core_frame.c */
void MBViewHeadingSinCos(const float *v);                               /* 0x800A1614 */
void MBRemoveNodeWithChildren(gaddr node);                              /* 0x800A2604 */
int32_t MBFifoThrottleWait(void);                                       /* 0x800A493C */
int32_t MBDrawAllViews(void);                                           /* 0x800A61FC */
void MBReinitAfterAbort(void);                                          /* 0x800A6388 */
void MBRendererReset(void);                                             /* 0x800A63AC */

/* core_alpha.c */
int32_t MBAlphaListFlush(gaddr list, int32_t count);                    /* 0x800A13C0 */
void MBAlphaListsReset(void);                                           /* 0x800A1194 */
int32_t MBAlphaSortAdd(const float *matrix, gaddr lod, gaddr node, float dist_sq); /* 0x800A11A8 */
int32_t MBAlphaDistAdd(const float *matrix, gaddr lod, gaddr node, float dist_sq); /* 0x800A12B4 */
int32_t MBNodeFlushAlphaSort(void);                                        /* 0x800A1540 */
int32_t MBNodeFlushAlphaDist(void);                                        /* 0x800A1584 */

/* core_state.c */
void MBSetObject(MBNode *node, int32_t object_id);                      /* 0x800A263C */
gaddr MBNewObjectNode(int32_t object_id, gaddr matrix, gaddr parent, uint32_t flags); /* 0x800A26DC */

/* core_texture.c */
void MBBindDefaultTexture(void);                                        /* 0x800A2898 */
int32_t MBTextureBytes(const MBTexture *tex);                           /* 0x800A28D4 */
int32_t MBAspectLog2(uint32_t aspect_code);                             /* 0x800A2930 */
int32_t MBAspectCode(int32_t log2_ratio, int32_t wide);                 /* 0x800A297C */
int32_t MBMipLevelUnits(int32_t lod, int32_t aspect);                   /* 0x800A29EC */
uint32_t MBMipRangeUnits(int32_t last_lod, int32_t first_lod, int32_t aspect, int32_t format); /* 0x800A2A54 */
uint32_t MBMipChainUnits(int32_t lod, int32_t aspect, int32_t format);  /* 0x800A2AE4 */
void MBDrawBlitNop(void);                                               /* 0x800A2B10 */
void MBTexFillInfo(MBGrTexInfo *info, const MBTexture *tex);            /* 0x800A2B1C */
void MBResetTextureState(void);                                         /* 0x800A2BB4 */
void MBTexComputeBaseAddr(MBTexture *tex);                              /* 0x800A2C58 */
void MBSetTexture(gaddr tex);                                           /* 0x800A2CBC */
void MBTmemReset(void);                                                 /* 0x800A3070 */
void MBTmemRestore(void);                                               /* 0x800A30BC */
void MBTmemSave(void);                                                  /* 0x800A311C */
int32_t MBTmemUsed(void);                                               /* 0x800A3188 */
gaddr MBTextureRecord(int32_t texture_id);                              /* 0x800A56C8 */
void MBTextureRecordGet(int32_t texture_id, MBTexture *out);            /* 0x800A56F8 */
void MBTextureRecordSet(int32_t texture_id, const MBTexture *in);       /* 0x800A574C */
void MBTextureRecordCopy(int32_t src_id, int32_t dst_id);               /* 0x800A58F0 */
void MBDefaultRenderState(void);                                        /* 0x800A6298 */

/* core_polydraw.c */
void MBDrawTriClipCheck(const uint16_t *tri, uint32_t extra);           /* 0x800A3CDC */
int32_t MBDrawObjectTris(int32_t model, gaddr lod, int32_t tex_sel, int32_t override); /* 0x800A49B0 */
void MBPolyListXform(uint32_t vert_count, gaddr verts, gaddr matrix);   /* 0x800A4C58 */
void MBPolyListDrawFan(const MBPoly *poly);                             /* 0x800A4CB0 */
void MBPolyListDraw(MBPoly *poly, int32_t kind, int32_t pass);          /* 0x800A4D64 */
int32_t MBNodePolyList(const MBNode *node);                             /* 0x800A4FA8 */

/* core_clip.c (more) */
void MBClipTriangle(uint32_t planes, uint32_t i0, uint32_t i1, uint32_t i2, uint32_t extra); /* 0x800A3EC8 */
int32_t MBDrawObject(const float *matrix, gaddr lod, gaddr node);       /* 0x800A1E6C */

/* core_texture.c (raw texture bind) */
void MBSetTextureRawTmu1(const uint32_t *rec);                          /* 0x800A2D08 */
void MBSetTextureTmu1(const MBTexture *tex, uint32_t mode);             /* 0x800A2E28 */

/* core_light.c (more) */
void MBLightSetDirection(MBLight *light, const float *dir, int32_t directional); /* 0x800A5A60 */

/* core_upload.c */
int32_t MBUploadTextures(gaddr textures, gaddr buffer, int32_t file_offset, int32_t count, int32_t tmem); /* 0x800A34C8 */

/* core_texture.c (more) */
void MBDebugTextureName(gaddr name, int32_t texture_id);                /* 0x800A33D4 */
#define MB_S_UNKNOWN_TEXTURE_MSG 0x801332BCu /* "%s :unknown texture/model" */
#define MB_S_TEXTURE_NAME_MSG 0x801332D8u    /* "%s :mdl=%d tex=%d (%s)" */
#define MB_S_TEXTURE_NAME_ARG 0x801332F0u    /* the (%s) argument of that message */

/* core_node.c */
int32_t MBDrawObjectNode(gaddr node, const float *matrix, float dist_sq, float bias, uint32_t sort_ok); /* 0x800A18DC */
int32_t MBTraverseAlphaTree(gaddr node, const float *parent, float dist_sq, gaddr bias, uint32_t flags); /* 0x800A1B3C */
int32_t MBNodeAlphaTree(gaddr node, const float *matrix, uint32_t flags); /* 0x800A1E14 */

/* core_billboard.c */
void MBBillboardYaw(float *m, float angle);                             /* 0x800A1670 */
void MBBillboardUpright(float *m);                                      /* 0x800A1770 */

/* core_clip.c */
int32_t MBClipNewVertex(float t, int32_t a_index, int32_t b_index, int32_t out_index); /* 0x800A4624 */

/* core_poly.c */
void MBPolyScaleUV(int32_t texture_id, float *u, float *v);             /* 0x800A5108 */
void MBPolySetTexture(MBPoly *poly, int32_t texture_id);                /* 0x800A5190 */
void MBPolySetVerts(MBPoly *poly, int32_t count, const float *positions); /* 0x800A5268 */
void MBPolyFree(MBPoly *poly);                                          /* 0x800A52B8 */
gaddr MBPolyInstanceAdd(gaddr node, int32_t count, int32_t texture_id, const float *positions); /* 0x800A5324 */
gaddr MBPolyHeaderAdd(int32_t vert_count);                              /* 0x800A5540 */
gaddr MBNewPolyListNode(gaddr parent, int32_t vert_count, int32_t kind); /* 0x800A55CC */
void MBPolyInit(int32_t create);                                        /* 0x800A5638 */

/* core_light.c */
void MBLightInit(gaddr light, const float *pos, const float *dir, float intensity, float range, int32_t directional); /* 0x800A5AE8 */
gaddr MBLightAdd(const float *pos, const float *dir, float intensity, float range, int32_t directional); /* 0x800A5C08 */
float MBLightDistance(const MBLight *light, const float *pos);          /* 0x800A5C98 */
gaddr MBLightSelect(const float *pos);                                  /* 0x800A5D20 */
void MBLightsInit(void);                                                /* 0x800A5E10 */
void MBLightsToView(const float *matrix);                               /* 0x800A5F34 */

/* core_shade.c */
void MBSetShadeLitScale(float v);                                       /* 0x800A6078 */
void MBSetShadeLitOffset(float v);                                      /* 0x800A6090 */
void MBSetShadePrelitScale(float v);                                    /* 0x800A60A8 */
void MBSetShadePrelitOffset(float v);                                   /* 0x800A60C0 */
void MBSetShadeFlatA(float v);                                          /* 0x800A60D8 */
void MBSetShadeFlatB(float v);                                          /* 0x800A60F8 */
void MBSetType7Color1(float v);                                         /* 0x800A6118 */
void MBSetType7Color0(float v);                                         /* 0x800A6130 */
void MBSetShade4EBC(float v);                                           /* 0x800A6148 */
void MBSetClearColor(uint32_t r, uint32_t g, uint32_t b);               /* 0x800A6160 */
void MBSetShadeFlatTerm(int32_t which, float v);                        /* 0x800A617C */
void MBSetAmbient(float v);                                             /* 0x800A61C4 */
void MBSetPrelitAmbient(float v);                                       /* 0x800A61E0 */

#endif
