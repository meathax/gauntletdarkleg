/* MB renderer, mesh drawing (module mb_draw, 0x800B3110 .. 0x800BB6D8): the status display, the packed
 * triangle writers of the C path, the assembly-mesh context, the stream walkers of the mesh path, the
 * per-vertex routines they call, texture-state packets and the strip clippers.
 * Names follow docs/render_pipeline_2.md.  The state shared by all of these is the mesh context
 * (MBMeshCtx, at 0x80208770; G_MB_ASM_CTX holds its address). */
#ifndef GDL_MB_DRAW_H
#define GDL_MB_DRAW_H
#include "gdl_engine.h"
#include "mb_core.h"

/* ---- globals (guest addresses) ---- */
#define G_STATUS_LED_PHASE 0x80157E54u    /* s32: position in the six-step status cycle (StatusLedCycleAdvance) */
#define G_STATUS_LED_ADDR 0xA4800000u     /* write-only status display byte (physical 0x04800000) */
#define G_MESH_POS_CACHE 0x8021D248u      /* gaddr: MBMeshPos[] (0x20 bytes each), indexed by the position slot */
#define G_MESH_SHADE_CACHE 0x8021D240u    /* gaddr: float[2][] (8 bytes each), indexed by the shade slot */
#define G_MESH_UV_CACHE 0x8021D254u       /* gaddr: float[2][] (8 bytes each), indexed by the UV slot */
#define G_PSYS_LISTS 0x80157ED4u          /* particle-system list records (mb_psys.h: G_PSYS_LIST_LIVE ...) */
#define FN_HEAP_ALLOC 0x800C54A0u         /* gaddr alloc(bytes) */
#define G_MB_DEBUG_PAGE 0x80157BBCu       /* s32: renderer debug page shown (game_main.h: G_MB_DEBUG_LEVEL) */
#define G_DEBUG_STEP_LOCK 0x80157BCCu     /* u32: non-zero blocks the steppers (object_glue.h: G_STEP_LOCK) */
#define G_MESH_RING_PTR 0x8021D258u       /* gaddr: vertex ring of the clipped walkers, 64-byte records (storage at ctx +0x3370) */
#define G_MESH_CTX 0x80208770u            /* MBMeshCtx: the state of the assembly mesh path */

#define FN_STATUS_LED 0x800B382Cu         /* StatusLed: modelled by tools/decomp_verify (stubs_common.c), a bridge here */
#define STATUS_LED_FATAL 0x99             /* code written when a stream holds an item the walker does not know */

/* ---- one cached transformed vertex position, 0x20 bytes (G_MESH_POS_CACHE entry) ---- */
typedef struct MBMeshPos {
    float sx, sy, w;  /* +00 [C] screen x, screen y and W (the three position words of a vertex) */
    float x, y, z;    /* +0C [C] clip-space position kept by the clipped walkers */
    uint32_t outcode; /* +18 [C] MB_MESH_OUT_* of the vertex (clipped walkers) */
    uint32_t pad_1c;
} MBMeshPos;
GDL_OFFSET(MBMeshPos, x, 0x0C); GDL_OFFSET(MBMeshPos, outcode, 0x18); GDL_SIZE(MBMeshPos, 0x20);
/* outcode bits of a clip-space position (px, py, pz) */
#define MB_MESH_OUT_NEAR 0x01u   /* pz < view near_z */
#define MB_MESH_OUT_RIGHT 0x02u  /* pz < px */
#define MB_MESH_OUT_LEFT 0x04u   /* px < -pz */
#define MB_MESH_OUT_TOP 0x08u    /* pz < py */
#define MB_MESH_OUT_BOTTOM 0x10u /* py < -pz */

/* ---- the mesh context (MBMeshCtx, G_MESH_CTX; G_MB_ASM_CTX points at it) ---- */
typedef struct MBMeshCtx {
    float shade;          /* +00 [C] shade value of the vertex being emitted (0..255) */
    uint32_t pad_04;
    gaddr gc;             /* +08 [C] Glide context: +0x374 FIFO write pointer, +0x37C bytes of room */
    gaddr cmd;            /* +0C [C] command stream cursor */
    gaddr aux_a;          /* +10 [C] auxiliary stream A cursor (positions as s16, texture operands) */
    gaddr aux_b;          /* +14 [C] auxiliary stream B cursor (one byte per shaded vertex) */
    uint32_t pad_18;
    float px;             /* +1C [C] transformed x, then screen x */
    float py;             /* +20 [C] transformed y, then screen y */
    float pz;             /* +24 [C] transformed z (view-space depth) */
    float w;              /* +28 [C] 1/z, then times the view W scale */
    float s;              /* +2C [C] texture s times w, the word sent for it */
    float t;              /* +30 [C] texture t times w */
    float u_raw;          /* +34 [C] texture s as read from the stream */
    float v_raw;          /* +38 [C] texture t as read */
    float s2;             /* +3C [C] second set (or shade-derived) s times w */
    float t2;             /* +40 [C] second set t times w */
    float u2_raw;         /* +44 [C] second set s as read / first shade-derived coordinate */
    float v2_raw;         /* +48 [C] */
    float matrix[12];     /* +4C [C] 3x4: out.x = m3*y + m0*x + m6*z + m9, out.y = m4*y + m1*x + m7*z + m10, out.z = m5*y + m2*x + m8*z + m11 */
    gaddr matrix_ptr;     /* +7C [C] the object matrix of this walk (its rotation part lights type 2/E/F vertices) */
    gaddr pos_ptr;        /* +80 [C] float position of the current vertex */
    int32_t pos_slot;     /* +84 [C] position cache slot */
    int32_t shade_slot;   /* +88 [C] shade cache slot */
    int32_t uv_slot;      /* +8C [C] uv cache slot */
    uint32_t item;        /* +90 [C] first byte of the item (float stream) or the 16-bit word (indexed stream) */
    int32_t done;         /* +94 [C] set by the end item */
    int32_t strip_bytes;  /* +98 [C] FIFO bytes the current strip packet needs */
    gaddr tex_table;      /* +9C [C] texture records of the model */
    gaddr cur_tex;        /* +A0 [C] texture record bound by the last texture change */
    uint32_t tex_index;   /* +A4 [C] its index */
    int32_t tex_override; /* +A8 [C] node texture override (index; below -1: always) */
    uint32_t tex_override_sel; /* +AC [C] override record: model << 16 | index */
    uint32_t mode;        /* +B0 [C] 2 or 3 in the type E walkers */
    gaddr shade_fn;       /* +B4 [C] shade callback of the mesh type */
    gaddr shade_fn2;      /* +B8 [C] second callback (type E walkers) */
    uint32_t pad_bc;
    float shade_scale;    /* +C0 [C] */
    uint8_t pad_c4[0x10];
    float shade_offset;   /* +D4 [C] */
    float nrm[3];         /* +D8 [C] normal of the type 2/3 vertex */
    uint32_t mode_e4;     /* +E4 [C] set to 2 by the strip starts of the clipped walkers */
    uint32_t outcode;     /* +E8 [C] MB_MESH_OUT_* of the vertex just transformed */
    uint32_t outcode_1;   /* +EC [C] outcode of the previous vertex of the strip */
    uint32_t outcode_2;   /* +F0 [C] of the one before */
    uint32_t outside;     /* +F4 [C] non-zero: a vertex of the triangle is outside (left to the clipper) */
    uint32_t hdr_f8;      /* +F8 [C] strip packet header, indexed streams / flags of the clipped walkers */
    uint32_t hdr_fc;      /* +FC [C] */
    uint32_t pad_100;
    uint32_t ring_index;  /* +104 [C] next record of the vertex ring */
    uint32_t pad_108;     /* +108 [C] cleared by the clipped strip starts */
    float uv_ofs_s;       /* +10C [C] texture animation offset */
    float uv_ofs_t;       /* +110 [C] */
    float uv_scale_s;     /* +114 [C] texture animation scale */
    float uv_scale_t;     /* +118 [C] */
    gaddr uv_anim;        /* +11C [C] table of texture animation records (16 bytes each), 0 = none */
    gaddr view_terms;     /* +120 [C] the view's mesh terms (MBView +0xE4) */
    float v_halfw;        /* +124 [C] copy of MBView.halfw */
    float v_halfh;        /* +128 [C] */
    float v_wscale;       /* +12C [C] MBView.wscale_mesh */
    float v_xcenter;      /* +130 [C] MBView.xcenter_mesh */
    float v_ycenter;      /* +134 [C] */
    float v_near;         /* +138 [C] MBView.near_z */
    uint8_t pad_13c[8];   /* +13C one, +140 the largest W (written by MBAsmCtxInit) */
    uint32_t tlod_bits;   /* +144 [C] LOD bias bits or-ed into tLOD */
    uint8_t pad_148[0x18];
    uint32_t tmode_bits_a; /* +160 [C] textureMode bits or-ed into the mode of the texture of the stream */
    uint32_t pad_164;
    uint32_t tmode_bits_b; /* +168 [C] the same with the node override */
    uint8_t pad_16c[0x1C];
    uint32_t hdr_188;     /* +188 [C] register packet header: textureMode, tLOD, texBaseAddr of TMU0 */
    uint32_t hdr_18c;     /* +18C [C] packet header of the type 7 strip / second texture */
    uint32_t hdr_190;     /* +190 [C] NCC table packet header */
    uint32_t hdr_194;     /* +194 [C] second NCC table packet header */
} MBMeshCtx;
GDL_OFFSET(MBMeshCtx, gc, 0x08); GDL_OFFSET(MBMeshCtx, px, 0x1C); GDL_OFFSET(MBMeshCtx, matrix, 0x4C);
GDL_OFFSET(MBMeshCtx, matrix_ptr, 0x7C); GDL_OFFSET(MBMeshCtx, strip_bytes, 0x98); GDL_OFFSET(MBMeshCtx, tex_table, 0x9C);
GDL_OFFSET(MBMeshCtx, mode, 0xB0); GDL_OFFSET(MBMeshCtx, shade_fn, 0xB4); GDL_OFFSET(MBMeshCtx, shade_offset, 0xD4);
GDL_OFFSET(MBMeshCtx, nrm, 0xD8); GDL_OFFSET(MBMeshCtx, mode_e4, 0xE4); GDL_OFFSET(MBMeshCtx, outcode, 0xE8);
GDL_OFFSET(MBMeshCtx, outcode_1, 0xEC); GDL_OFFSET(MBMeshCtx, outside, 0xF4); GDL_OFFSET(MBMeshCtx, ring_index, 0x104); GDL_OFFSET(MBMeshCtx, hdr_f8, 0xF8); GDL_OFFSET(MBMeshCtx, pad_108, 0x108); GDL_OFFSET(MBMeshCtx, uv_scale_t, 0x118);
GDL_OFFSET(MBMeshCtx, uv_anim, 0x11C); GDL_OFFSET(MBMeshCtx, view_terms, 0x120); GDL_OFFSET(MBMeshCtx, v_near, 0x138); GDL_OFFSET(MBMeshCtx, tlod_bits, 0x144); GDL_OFFSET(MBMeshCtx, tmode_bits_a, 0x160);
GDL_OFFSET(MBMeshCtx, tmode_bits_b, 0x168); GDL_OFFSET(MBMeshCtx, hdr_188, 0x188); GDL_OFFSET(MBMeshCtx, hdr_194, 0x194);

#define FN_GR_MAKE_ROOM 0x80105CF0u        /* _grCommandTransportMakeRoom(bytes, file, line): modelled by tools/decomp_verify */
#define STR_MESH_FIFO_FILE 0x80135880u     /* the source file name the mesh code passes to it */


/* ---- screen vertex of the packed triangle writers (mb_draw_tri.c), 0x18 bytes ---- */
typedef struct MBTriVert {
    float x, y;       /* +00 [C] screen position */
    float alpha;      /* +08 [C] alpha (0..255) or the colour word as a float, by writer */
    float s, t;       /* +0C [C] texture coordinates */
    float w;          /* +14 [C] 1/w */
} MBTriVert;
GDL_SIZE(MBTriVert, 0x18);

/* mb_draw_tri.c: the packed triangle writers */
void MBEmitTriPackedC(const MBTriVert *a, const MBTriVert *b, const MBTriVert *c);                  /* 0x800B3984 */
void MBEmitTriPackedRaw(const MBTriVert *a, const MBTriVert *b, const MBTriVert *c);                /* 0x800B3B0C */
void MBEmitTriPackedGrey(const MBTriVert *a, const MBTriVert *b, const MBTriVert *c);               /* 0x800B3C88 */
void MBEmitTriPackedSampled(const MBTriVert *a, const MBTriVert *b, const MBTriVert *c, int32_t every); /* 0x800B3E58 */

/* mb_draw_mesh.c: per-vertex routines of the mesh walkers */
void MBMeshStripHeader(MBMeshCtx *c);                                 /* 0x800B78C4 */
void MBMeshStripHeaderIndexed(MBMeshCtx *c);                          /* 0x800B793C */
void MBMeshStripFlags(MBMeshCtx *c);                                  /* 0x800B79A8 */
void MBMeshStripBegin(MBMeshCtx *c);                                  /* 0x800B79DC */
void MBMeshStripFlagsIndexed(MBMeshCtx *c);                           /* 0x800B7A30 */
void MBMeshStripBeginIndexed(MBMeshCtx *c);                           /* 0x800B7A54 */
void MBMeshStripHeaderUv(MBMeshCtx *c);                               /* 0x800B7A9C */
void MBMeshStripHeaderUvClip(MBMeshCtx *c);                           /* 0x800B7B4C */
void MBMeshXformVertex(MBMeshCtx *c);                                 /* 0x800B7BF4 */
void MBMeshXformVertexS16(MBMeshCtx *c);                              /* 0x800B7D44 */
void MBMeshXformVertexClip(MBMeshCtx *c);                             /* 0x800B7EA4 */
void MBMeshXformVertexS16Clip(MBMeshCtx *c);                          /* 0x800B8100 */
void MBMeshReusePosition(MBMeshCtx *c);                               /* 0x800B836C */
void MBMeshReusePositionClip(MBMeshCtx *c);                           /* 0x800B83B0 */
void MBMeshShadeByteCmd(MBMeshCtx *c);                                /* 0x800B8408 */
void MBMeshShadeConst(MBMeshCtx *c);                                  /* 0x800B8464 */
void MBMeshShadeByteAux(MBMeshCtx *c);                                /* 0x800B8484 */
void MBMeshShadeTypeE(MBMeshCtx *c);                                  /* 0x800B84F4 */
void MBMeshShadeType10(MBMeshCtx *c);                                 /* 0x800B8694 */
void MBMeshShadeLit(MBMeshCtx *c);                                    /* 0x800B86B0 */
void MBMeshShadeTypeF(MBMeshCtx *c);                                  /* 0x800B8728 */
void MBMeshReuseShade(MBMeshCtx *c);                                  /* 0x800B8890 */
void MBMeshNewUvFloat(MBMeshCtx *c);                                  /* 0x800B88AC */
void MBMeshNewUvFloat2(MBMeshCtx *c);                                 /* 0x800B8930 */
void MBMeshReuseUv(MBMeshCtx *c);                                     /* 0x800B89D0 */
void MBMeshReuseUv2(MBMeshCtx *c);                                    /* 0x800B8A38 */
void MBMeshNewUvS16(MBMeshCtx *c);                                    /* 0x800B8ABC */
void MBMeshNewUv2S16(MBMeshCtx *c);                                   /* 0x800B8B54 */
void MBMeshReuseUv2Shade(MBMeshCtx *c);                               /* 0x800B8BD0 */
void MBMeshShadeReuseE(MBMeshCtx *c);                                 /* 0x800B8C20 */
void MBMeshShadeTypeEKeep(MBMeshCtx *c);                              /* 0x800B8C88 */
int32_t MBMeshInspect(gaddr out, uint32_t mesh, int32_t query, int32_t strip, int32_t arg4, int32_t arg5); /* 0x800B4484 */
void MBMeshNop(void);                                                 /* 0x800B8CDC */
void MBMeshShadeNextSlot(MBMeshCtx *c);                               /* 0x800B8CB4 */
void MBMeshEmitVertex(MBMeshCtx *c);                                  /* 0x800B8CE4 */
void MBMeshEmitVertexUv(MBMeshCtx *c);                                /* 0x800B8D34 */

/* mb_draw_led.c */
void StatusLed(uint32_t code, int32_t mask);                          /* 0x800B382C */
void StatusLedBootCode(int32_t step, int32_t mask);                   /* 0x800B3848 */
void StatusLedStepCode(int32_t step, int32_t mask);                   /* 0x800B3884 */
void StatusLedCycle(int32_t step, int32_t mask);                      /* 0x800B38C0 */
void StatusLedCycleAdvance(int32_t delta, int32_t mask);              /* 0x800B3914 */
void MBDrawStatusCode(uint32_t code, int32_t mask);                                 /* 0x800B3968 */

/* mb_draw_walk.c: the stream walkers */
void MBMeshRunInline(MBMeshCtx *c);                                   /* 0x800B60A4 */
void MBMeshRunInlineClip(MBMeshCtx *c);                               /* 0x800B6318 */
void MBMeshRunIndexed(MBMeshCtx *c);                                  /* 0x800B6594 */
void MBMeshRunIndexedClip(MBMeshCtx *c);                              /* 0x800B678C */
void MBMeshRunInlineUv(MBMeshCtx *c);                                 /* 0x800B6998 */
void MBMeshRunInlineUvClip(MBMeshCtx *c);                             /* 0x800B6BFC */
void MBMeshRunIndexedE(MBMeshCtx *c);                                 /* 0x800B6E68 */
void MBMeshRunIndexedEClip(MBMeshCtx *c);                             /* 0x800B71B0 */
void MBMeshRunTypeD(MBMeshCtx *c);                                    /* 0x800B7504 */
void MBMeshRunTypeDClip(MBMeshCtx *c);                                /* 0x800B76E0 */

/* mb_draw_tex.c: texture state packets */
void MBWriteTextureState(MBMeshCtx *c, const MBTexture *tex, uint32_t mode_bits, uint32_t tmu1);   /* 0x800B9630 */
void MBWriteTextureState2(MBMeshCtx *c, const MBTexture *a, uint32_t mode_bits_a, const MBTexture *b, uint32_t mode_bits_b); /* 0x800B98FC */
void MBBindTextureCPath(MBTexture *tex);                              /* 0x800B9C68 */
void MBMeshTexChange(MBMeshCtx *c);                                   /* 0x800B9CE8 */
void MBMeshTexChangeIndexed(MBMeshCtx *c);                           /* 0x800B9DAC */
void MBMeshTexChange2(MBMeshCtx *c);                                  /* 0x800B9EE0 */
void MBMeshTexChange2Indexed(MBMeshCtx *c);                           /* 0x800BA04C */

/* mb_draw_clip.c: strip clipper front end of the clipped walkers */
void MBMeshClipEmit(MBMeshCtx *c);                                    /* 0x800B8D8C */
void MBMeshClipEmitUv(MBMeshCtx *c);                                  /* 0x800B9008 */
void MBMeshClipFinish(MBMeshCtx *c);                                  /* 0x800B94F0 */
void MBMeshClipFinishUv(MBMeshCtx *c);                                /* 0x800B9594 */

/* mb_draw_obj.c */
int32_t MBDrawMeshObject(const float *m, gaddr obj, gaddr inst);        /* 0x800B4E74 */

/* mb_draw_clipc.c: the C polygon clipper */
void MBMeshClipEdge(uint32_t unused, uint32_t dst, uint32_t a, uint32_t b, uint32_t plane);  /* 0x800BA1C0 */

void MBMeshClipTriangle(MBMeshCtx *c);                                /* 0x800BA818 */

/* mb_draw_dbg.c, mb_draw_init.c */
void MBDebugPageControl(void);                                        /* 0x800B3680 */
void MBMeshHookNop0(void);                                            /* 0x800BA1B0 */
void MBMeshHookNop1(void);                                            /* 0x800BA1B8 */
void MBPsysListAlloc(gaddr list);                                     /* 0x800BB66C */
void MBPsysInit(void);                                                /* 0x800BB600 */

/* mb_draw_ctx.c: the mesh context */
void MBWriteColor01(uint32_t color0, uint32_t color1);                /* 0x800B4004 */
void MBAsmCtxInit(void);                                              /* 0x800B4094 */
void MBAsmCtxSyncView(void);                                          /* 0x800B4410 */

#endif
