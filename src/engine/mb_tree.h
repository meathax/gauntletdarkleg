/* MB renderer, module mb_tree (0x800A9504 .. 0x800AE304): the scene-node tree,
 * node attribute setters, 2D blit records, text drawing parameters and the
 * frame statistics.  The view functions of the same module are in view.c
 * (gdl_engine.h). */
#ifndef MB_TREE_H
#define MB_TREE_H
#include "gdl_engine.h"

/* ---- accessors for fields that are now named in gdl_structs.h (MBNode.parent, sort_bias, uv_slot,
 * object_id; MBBlit.prev, owner).  The flags MB_NODE_LOCKED and MB_NODE_UV_SCALE_ADD are defined there
 * too.  New code uses the fields directly. */
#define MB_NODE_PARENT(n)   ((n)->parent)                         /* +18 */
/* MB_NODE_SORT_BIAS (+24, float) and MB_NODE_OBJECT_ID (+10, int32): gdl_structs.h, shared with mb_core.h */
#define MB_NODE_UV_SLOT(n)  ((n)->uv_slot)                        /* +2E */
#define MB_BLIT_PREV(b)     ((b)->prev)                           /* +44 */
#define MB_BLIT_OWNER(b)    ((b)->owner)                          /* +4C */

/* "recurse" argument of the attribute setters */
#define MB_APPLY_NODE     0 /* the node only */
#define MB_APPLY_SUBTREE  1 /* the node and everything below it */
#define MB_APPLY_SIBLINGS 2 /* the node, its following siblings and everything below them (used for the recursion) */

/* MBBlit.hidden values */
#define MB_BLIT_VISIBLE 0
#define MB_BLIT_FREE    2

/* ---- globals (guest addresses) ---- */
#define G_MB_ROOT_NODE        0x80157298u /* gaddr: first top-level node */
#define G_MB_NODE_ALLOC_COUNT 0x80157290u /* int: nodes taken from the heap so far */
#define G_MB_REMOVED_PARENT   0x801572A0u /* gaddr: parent of the node MBRemoveNode is working on */
#define G_MB_FOG_RESET_REQUEST 0x801572D4u /* int: non-zero = MBDrawView must restore the default fog */
#define G_MB_FOG_STATE        0x8015729Cu /* int: 2 after MBSetFog */
#define G_MB_FOG_TABLE        0x802042F0u /* u8[64]: fog density per W step, as given to grFogTable */
#define G_MB_FOG_COLOUR       0x80244EC4u /* u32: fog colour last set */
#define G_MB_UNIT_SCALE       0x80158D00u /* float[3]: 1, 1, 1 */
#define G_MB_IDENTITY_MATRIX  0x80158D60u /* float[12]: identity 3x4 */
#define G_MB_NODE_FREE_LIST   0x8021D200u /* gaddr: free nodes, linked through MBNode.sibling */
#define G_MB_VERTEX_BUFFER    0x8021D1A8u /* gaddr: transformed vertices, 0x28 bytes each (u +0C, v +10, q +14) */
#define G_MB_LAYER_NODE       0x8021D194u /* gaddr: default parent for billboard nodes */
#define G_MB_BLIT_NODE        0x8021D204u /* gaddr: default blit-list node (type 9) */
#define G_MB_BLIT_COUNT       0x8021D208u /* int: entries of G_MB_BLIT_POOL in use (high-water mark) */
#define G_MB_BLIT_POOL        0x8024B4B0u /* MBBlit[0x180] */
#define MB_BLIT_POOL_MAX      0x17F
#define G_MB_UV_SCALE_ADD     0x8023FFA0u /* float[][4]: u scale, u add, v scale, v add per slot */
#define MB_UV_SLOT_COUNT      64
#define MB_UV_SLOT_FREE_BITS  0x7CF0BDC2u /* 1e37f in the first word marks a free slot */
#define G_MB_STATS            0x8024B450u /* u32[24]: per-frame counters */
#define G_MB_STAT_BLITS       0x8024B478u /* u32: blits drawn */
#define G_MB_STAT_BLIT_TICKS  0x8024B49Cu /* u32: CP0 Count ticks spent in MBNodeBlitList */
#define G_MB_TICK_LAST        0x802042E4u /* int: timer value at the previous frame */
#define G_MB_TICK_FRAMES      0x802042E8u /* int: frames since the average was last reset */
#define G_MB_TICK_SUM         0x802042ECu /* int: timer ticks since the average was last reset */

/* text drawing parameters */
#define G_MB_TEXT_FONT_CUR    0x80204370u /* int: font in use */
#define G_MB_TEXT_FONT_SAVED  0x80204374u /* int: font to return to */
#define G_MB_TEXT_FONT_DIRTY  0x80204378u /* int: 1 = font changed */
#define G_MB_TEXT_204037C     0x8020437Cu /* int: -1 by default */
#define G_MB_TEXT_POOL_USED   0x802053C0u /* int: bytes used in G_MB_TEXT_POOL */
#define G_MB_TEXT_POOL        0x802043C0u /* char[0x1000]: strings of the queued texts */
#define G_MB_TEXT_QUEUE       0x802053C8u /* MBText[0x12B], 0x2C bytes each */
#define MB_TEXT_QUEUE_MAX     0x12B
#define G_MB_TEXT_COUNT       0x80208758u /* int: entries of G_MB_TEXT_QUEUE in use */
#define G_MB_TEXT_COLOUR      0x8021D20Cu /* u32: 0xFFFFFF by default */
#define G_MB_TEXT_XSCALE_BASE 0x8021D210u /* float */
#define G_MB_TEXT_XSCALE      0x8021D214u /* float */
#define G_MB_TEXT_S16_218     0x8021D218u /* s16 */
#define G_MB_TEXT_INT_21C     0x8021D21Cu /* int: 1 by default */
#define G_MB_TEXT_YSCALE      0x8021D220u /* float */
#define G_MB_TEXT_S16_224     0x8021D224u /* s16 */
#define G_MB_TEXT_YSCALE_BASE 0x8021D228u /* float */

/* ---- guest routines that have no C version yet ---- */
#define FN_DEBUG_PRINTF   0x800C4784u /* DebugPrintf(format, ...) */
#define FN_FATAL_ERROR    0x800C486Cu /* FatalError(format, ...) */
#define FN_MALLOC         0x800C54A0u /* game_services_800c54a0(size): heap allocation */
#define FN_PSYS_800BBCA4  0x800BBCA4u /* mb_psys_800bbca4(node): particle-system node release */
#define FN_READ_TIMER     0x80102324u /* gsst_80102324(int *out): 24-bit timer */
#define FN_READ_CP0_COUNT 0x80010FBCu /* ReadCp0Count() */
#define FN_MB_FIFO_THROTTLE_WAIT 0x800A493Cu /* MBFifoThrottleWait(): non-zero = abandon the frame */
#define FN_MB_DRAW_BLIT   0x800ACBFCu /* MBDrawBlit(blit) */
#define FN_MB_ALPHA_SORT_ADD 0x800A11A8u /* MBAlphaSortAdd(matrix, 0, node, float key) */
#define FN_FOG_TABLE_INDEX_TO_W 0x80106F68u /* gdbg_80106f68(i): float W of fog table entry i (guFogTableIndexToW) */
#define FN_GR_FOG_COLOR_VALUE 0x800FFCC0u /* grFogColorValue(colour) */
#define FN_GR_FOG_MODE    0x800FFBD0u /* grFogMode(mode) */
#define FN_GR_FOG_TABLE   0x800FFD48u /* grFogTable(table) */
#define FN_EXP            0x80115888u /* exp (double-name copy of expf) */
#define FN_MB_TEXTURE_FIND 0x800A6E94u /* mb_assets_800a6e94(name, 0, 1): texture id */
#define FN_MB_TEXTURE_RECORD 0x800A56C8u /* MBTextureRecord(id): MBTexture of a texture id */
#define FN_MB_INIT_LAYERS 0x800A2780u /* MBInitLayers(create) */
#define FN_MB_POLY_INIT   0x800A5638u /* MBPolyInit(create) */
#define FN_MB_TEXT_WIDTH  0x800AE5E4u /* mb_text_800ae5e4(str): width of a string in the current font, pixels */
#define FN_MEMSET         0x800CD8D0u /* memset */

/* ---- tree.c ---- */
gaddr MBNodePrevNode(gaddr node);                                    /* 0x800AB5C4 */
gaddr MBNodeLastSibling(gaddr first);                           /* 0x800AB64C */
void MBNodeLink(gaddr node, gaddr parent);                           /* 0x800AB67C */
gaddr MBNodeAlloc(void);                                             /* 0x800AB6DC */
void MBNodeInit(gaddr node, uint8_t type);                           /* 0x800AB72C */
gaddr MBNewNode(gaddr parent, gaddr matrix, uint8_t type);           /* 0x800AB7B8 */
void MBFreeSubtree(gaddr node);                                      /* 0x800AB83C */
void MBRemoveNode(gaddr node, int32_t free_children);                /* 0x800AB924 */
void MBNodeReparent(gaddr node, gaddr parent);                       /* 0x800ABAF0 */
void MBOrderNodes(gaddr after, gaddr node);                          /* 0x800AC160 */
void MBNodeSetDepthBias(gaddr node, int16_t depth_bias, int32_t recurse);   /* 0x800AC340 */
void MBNodeSetTransparency(gaddr node, int16_t transparency, int32_t recurse); /* 0x800AC3E8 */
void MBNodeSetSortBias(gaddr node, float value, int32_t recurse);          /* 0x800AC490 */
void MBNodeSetTexOverride(gaddr node, int16_t sel, uint32_t tex_override, int32_t recurse); /* 0x800AC53C */
void MBNodeSetBrightness(gaddr node, int16_t brightness, int32_t recurse);   /* 0x800AC5F8 */
void MBNodeSetColour(gaddr node, uint32_t colour, int32_t recurse);      /* 0x800AC6A0 */
void MBNodeSetFlags(gaddr node, uint32_t mask, int32_t recurse);     /* 0x800AC748 */
void MBNodeClearFlags(gaddr node, uint32_t mask, int32_t recurse);   /* 0x800AC7F8 */
void MBUvScaleAddNode(gaddr node, float u_scale, float u_add, float v_scale, float v_add, int32_t recurse); /* 0x800AC8B4 */
void MBNodeSetUvSlot(gaddr node, int32_t slot, int32_t recurse);    /* 0x800AC9F4 */
void MBNodeReleaseUvSlot(gaddr node, int32_t recurse);                  /* 0x800ACAE4 */
void MBUvScaleAddApply(const MBNode *node, int32_t count);    /* 0x800ACB34 */

/* ---- tree_view.c ---- */
void MBInitViews(void);                                              /* 0x800AA56C */
void MBSetViewport(float left, float right, float top, float bottom, float border); /* 0x800AA65C */
gaddr MBViewDefaults(float hfov, float vfov);                        /* 0x800AA9FC */
void MBWorldToScreen(const float *world, const float *matrix, float *cam_out, int16_t *screen); /* 0x800AAC80 */
int32_t mb_tree_800aadf4(const float *world, const float *matrix, float radius); /* 0x800AADF4 */
void MBScreenToWorld(const int16_t *screen, const float *matrix, float z, float *world); /* 0x800AAF2C */
void MBSetTileViewport(int32_t tile_x, int32_t tile_y, int32_t tiles, int32_t row_from_top); /* 0x800AAB00 */

/* ---- tree_walk.c ---- */
int32_t MBTraverseNodes(gaddr node, gaddr parent_matrix, uint32_t flags); /* 0x800ABB78 */
int32_t MBDrawView(void);                                            /* 0x800AC0FC */

/* ---- tree_blit.c ---- */
void MBBlitVertexLerp(float *a, const float *b, float t);      /* 0x800ACBA4 */
int32_t MBNodeBillboard(gaddr node, gaddr matrix);                   /* 0x800AD654 */
gaddr MBBlitAlloc(void);                                      /* 0x800AD698 */
void MBFreeBlit(gaddr blit);                                         /* 0x800AD738 */
gaddr MBAddBlit(gaddr node, uint32_t texture, int16_t x, int32_t y, int16_t width, int16_t height); /* 0x800AD79C */
gaddr MBNewBillboardNode(gaddr parent, gaddr matrix, uint32_t texture, float f34, float f38, uint32_t flags); /* 0x800AD8EC */
gaddr MBNewBlitListNode(gaddr parent);                                /* 0x800AD97C */
void MBInitBlits(int32_t create_node);                    /* 0x800AD9B4 */
gaddr MBAddBlitByName(gaddr name, int16_t x, int32_t y);           /* 0x800ADA2C */
void MBBlitSetTextureByName(gaddr blit, gaddr name);                       /* 0x800ADA84 */
void mb_tree_800ad3e8(gaddr blit, int32_t top, int32_t bottom, int32_t left, int32_t right); /* 0x800AD3E8 */

/* ---- tree_init.c ---- */
void MBInitTree(int32_t layers, int32_t vertices);                   /* 0x800AC1E4 */

/* ---- tree_text.c ---- */
gaddr MBDrawTextQueue(int32_t x, int32_t y, gaddr text);             /* 0x800ADF08 */
gaddr mb_tree_800ae0c0(int32_t x, int32_t y, gaddr text);            /* 0x800AE0C0 */

/* ---- tree_rest.c (wave 1) ---- */
void MBSetCurrentView(int32_t index);                                /* 0x800AA630 */
void MBDrawFrame_helper_aff0(void);                                  /* 0x800AAFF0 */
void MBDebugStats(void);                                             /* 0x800AB0A0 */
void MBDrawBlit(gaddr blit);                                         /* 0x800ACBFC */
void MBDrawBillboardBlit(gaddr node, gaddr matrix);                  /* 0x800AD18C */
void MBBlitAnchorBottom(gaddr blit, int32_t on);                     /* 0x800AD520 */
int32_t MBNodeBlitList(gaddr node);                                  /* 0x800AD598 */
int32_t MBFontAdd(gaddr font, int32_t space_width, int32_t glyph_count, int32_t divisor); /* 0x800ADC0C */
int16_t mb_tree_800ae2a4(int16_t value);                             /* 0x800AE2A4 */

/* ---- tree_xform.c (wave 1): vertex transforms of the C drawing path ---- */
void MBXformVertsLit(gaddr list, const float *matrix);               /* 0x800A9504 */
void MBXformVertsLitEnv(gaddr list, const float *matrix);            /* 0x800A9878 */
void MBXformVertsPrelit(gaddr list, const float *matrix);            /* 0x800A9CA0 */
void MBXformVertsPrelit2(gaddr list, const float *matrix);           /* 0x800A9F7C */
void MBXformVertsChrome(gaddr list, const float *matrix);            /* 0x800AA2A4 */

/* ---- tree_misc.c ---- */
void MBSetScreenSize(int32_t width, int32_t height);                 /* 0x800AA558 */
float MBFrameTicksAverage(int32_t reset, int32_t divisor);      /* 0x800AB050 */
void MBResetStats(void);                                             /* 0x800AB550 */
float MBFogCurve(float t, int32_t mode, float k);          /* 0x800ABEEC */
void MBSetFog(uint32_t colour, int32_t mode, float near_density, float far_density, float start, float end, float k); /* 0x800ABF68 */
void MBFogResetIfRequested(void);                                    /* 0x800AC098 */
void mb_tree_800adab8(void);                                         /* 0x800ADAB8 */
void mb_tree_800adb2c(void);                                         /* 0x800ADB2C */
void mb_tree_800adb6c(void);                                         /* 0x800ADB6C */
void mb_tree_800adb80(void);                                         /* 0x800ADB80 */
void mb_tree_800ae23c(float xscale, float yscale);                   /* 0x800AE23C */
void mb_tree_800ae278(float xscale, float yscale);                   /* 0x800AE278 */
int16_t mb_tree_800ae2b4(int16_t value);                             /* 0x800AE2B4 */
float mb_tree_800ae2c4(float value);                                 /* 0x800AE2C4 */
uint32_t mb_tree_800ae2e4(uint32_t colour);                          /* 0x800AE2E4 */
uint32_t mb_tree_800ae2f4(uint32_t value);                           /* 0x800AE2F4 */

#endif
