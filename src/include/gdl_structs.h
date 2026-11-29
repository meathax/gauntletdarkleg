/* Data structures of the MB renderer and the game camera, as laid out in
 * guest memory.  Source: docs/render_pipeline.md .. render_pipeline_4.md,
 * plus the decompiled functions in src/.
 *
 * Every field is marked:
 *   [C] confirmed  the offset and meaning are used by code that has been
 *                  read instruction by instruction (render-pipeline documents
 *                  with confidence "high", or equivalence-verified C here)
 *   [I] inferred   meaning from RAM samples or context; offset is right,
 *                  the name may not be
 * Pointers inside these structures are 32-bit guest addresses (gaddr).
 * Offsets are asserted at compile time; unnamed gaps are padding arrays.
 * Add a field only together with the code that proves it.
 */
#ifndef GDL_STRUCTS_H
#define GDL_STRUCTS_H
#include <stddef.h>
#include <stdint.h>
#include "gdl_guest.h"

#define GDL_OFFSET(T, field, off) _Static_assert(offsetof(T, field) == (off), #T "." #field " offset")
#define GDL_SIZE(T, size) _Static_assert(sizeof(T) == (size), #T " size")

/* ---- MBView: engine view, 4 entries at 0x8024AF60, stride 0x138 ---- */
typedef struct MBView {
    float xscale;        /* +000 [C] (w/2) / tan(hfov/2), pixels (MBProjectOffset verified) */
    float yscale;        /* +004 [C] */
    float xcenter;       /* +008 [C] */
    float ycenter;       /* +00C [C] */
    float wscale;        /* +010 [C] multiplies 1/z before it is sent as W */
    float w;             /* +014 [C] 3D window width */
    float h;             /* +018 [C] */
    float hfov;          /* +01C [C] full horizontal angle, radians */
    float vfov;          /* +020 [C] */
    float tan_h;         /* +024 [C] tan(hfov/2) (MBFrustumCullSphere verified) */
    float tan_v;         /* +028 [C] */
    float cot_h;         /* +02C [C] */
    float cot_v;         /* +030 [C] */
    float cos_h;         /* +034 [C] plane normalisation for sphere tests */
    float cos_v;         /* +038 [C] */
    float clip_xmin;     /* +03C [C] screen-space clip rectangle */
    float clip_xmax;     /* +040 [C] */
    float clip_ymax;     /* +044 [C] */
    float clip_ymin;     /* +048 [C] */
    float vp_left;       /* +04C [C] viewport */
    float vp_right;      /* +050 [C] */
    float vp_top;        /* +054 [C] */
    float vp_bottom;     /* +058 [C] */
    float near_z;        /* +05C [C] near plane, view-space z */
    float far_z;         /* +060 [I] stored; no far-plane test found */
    float cam_matrix[12];  /* +064 [C] camera-to-world 3x4 */
    float view_matrix[12]; /* +094 [C] world-to-camera 3x4 (MBSphereInView verified) */
    uint8_t pad_c4[4];
    float depth_bias;    /* +0C8 [C] base for grDepthBiasLevel */
    float bias_scale;    /* +0CC [C] per-object bias = node bias * 32 / z */
    uint32_t depth_func; /* +0D0 [C] default grDepthBufferFunction value */
    float ambient_scale; /* +0D4 [C] multiplies each light's intensity (MBLightsToView verified) */
    float lod_bias;      /* +0D8 [C] grTexLodBiasValue base */
    uint32_t index;      /* +0DC [C] */
    uint32_t active;     /* +0E0 [C] */
    float cot_h_mesh;    /* +0E4 [C] copies used by the assembly mesh path */
    float cot_v_mesh;    /* +0E8 [C] */
    float one;           /* +0EC [I] 1.0 */
    uint8_t pad_f0[0x30];
    float xcenter_mesh;  /* +120 [C] */
    float ycenter_mesh;  /* +124 [C] */
    uint8_t pad_128[4];
    float halfw;         /* +12C [C] */
    float halfh;         /* +130 [C] */
    float wscale_mesh;   /* +134 [C] */
} MBView;
GDL_OFFSET(MBView, tan_h, 0x24); GDL_OFFSET(MBView, cos_h, 0x34); GDL_OFFSET(MBView, near_z, 0x5C);
GDL_OFFSET(MBView, cam_matrix, 0x64); GDL_OFFSET(MBView, view_matrix, 0x94); GDL_OFFSET(MBView, depth_bias, 0xC8);
GDL_OFFSET(MBView, ambient_scale, 0xD4); GDL_OFFSET(MBView, active, 0xE0); GDL_OFFSET(MBView, xcenter_mesh, 0x120); GDL_OFFSET(MBView, halfw, 0x12C);
GDL_SIZE(MBView, 0x138);

/* ---- scene node, 0x70 bytes ---- */
enum {
    MB_NODE_GROUP = 1, MB_NODE_OBJECT = 2, MB_NODE_GROUP2 = 3, MB_NODE_FLUSH_ALPHA_SORT = 4, MB_NODE_FLUSH_ALPHA_DIST = 5,
    MB_NODE_POLY_LIST = 6, MB_NODE_BILLBOARD = 8, MB_NODE_BLIT_LIST = 9, MB_NODE_ALPHA_TREE = 10, MB_NODE_PSYS = 12
};
#define MB_NODE_NO_DRAW      0x00000001u /* [C] children still walked */
#define MB_NODE_HIDDEN       0x00000002u /* [C] subtree skipped */
#define MB_NODE_HAS_SCALE    0x00000008u /* [C] */
#define MB_NODE_LOCKED       0x00000010u /* [C] attribute setters do not recurse into or step onto this node (MBNodeSetFlags verified) */
#define MB_NODE_DEPTH_ALWAYS 0x00000040u /* [C] */
#define MB_NODE_NO_DEPTH_WR  0x00000080u /* [C] */
#define MB_NODE_CONST_COLOUR 0x00000100u /* [C] */
#define MB_NODE_ALPHA_SORT   0x00000800u /* [C] */
#define MB_NODE_SORT_SCALE_NEAR 0x00080000u /* [C] deferred-list sort key * 0.001 (MBAlphaSortAdd verified) */
#define MB_NODE_SORT_SCALE_FAR 0x00400000u  /* [C] deferred-list sort key * 0.00001 (MBAlphaSortAdd verified) */
#define MB_NODE_UV_SCALE_ADD 0x10000000u /* [C] node owns a slot of the UV scale/add table, index in uv_slot (MBNodeSetUvSlot verified) */
#define MB_NODE_RESULT_VISIBLE 0x10      /* [C] in MBNode.frame_result: passed the frustum cull this frame */

typedef struct MBNode {
    uint8_t type;            /* +00 [C] MB_NODE_* */
    uint8_t frame_result;    /* +01 [C] low bits LOD drawn, 0x10 visible */
    int16_t transparency;    /* +02 [C] 0..255, alpha = 255 - value */
    uint32_t flags;          /* +04 [C] MB_NODE_* flag bits */
    uint32_t colour;         /* +08 [C] constant colour */
    int16_t depth_bias;      /* +0C [C] */
    int16_t brightness;      /* +0E [C] */
    union {
        int32_t object_id;   /* +10 [C] model << 16 | index, or negative for none (MBSetObject verified) */
        struct {
            uint16_t object_index; /* +10 [C] low half of object_id: index of the object in its model */
            uint16_t model;        /* +12 [C] high half: index into g_mbModelBase / g_mbModelTextures */
        };
    };
    gaddr payload;           /* +14 [C] object definition, blit, particle system ... by type */
    gaddr parent;            /* +18 [C] 0 = top level (MBNodeReparent, MBRemoveNode verified) */
    gaddr child;             /* +1C [C] */
    gaddr sibling;           /* +20 [C] */
    float sort_bias;         /* +24 [C] added to the squared distance to form the deferred-list sort key (MBAlphaSortAdd, MBNodeSetSortBias verified) */
    uint32_t tex_override;   /* +28 [C] model << 16 | index */
    int16_t tex_override_sel;/* +2C [C] */
    uint8_t uv_slot;         /* +2E [C] index into the UV scale/add table when MB_NODE_UV_SCALE_ADD is set */
    uint8_t pad_2f;
    float scale[3];          /* +30 [C] used when MB_NODE_HAS_SCALE */
    float matrix[12];        /* +3C [C] local 3x4 */
    uint8_t pad_6c[4];
} MBNode;
GDL_OFFSET(MBNode, object_id, 0x10); GDL_OFFSET(MBNode, model, 0x12); GDL_OFFSET(MBNode, sort_bias, 0x24);
GDL_OFFSET(MBNode, flags, 0x04); GDL_OFFSET(MBNode, parent, 0x18); GDL_OFFSET(MBNode, sibling, 0x20); GDL_OFFSET(MBNode, uv_slot, 0x2E); GDL_OFFSET(MBNode, payload, 0x14); GDL_OFFSET(MBNode, child, 0x1C);
GDL_OFFSET(MBNode, tex_override, 0x28); GDL_OFFSET(MBNode, scale, 0x30); GDL_OFFSET(MBNode, matrix, 0x3C);
GDL_SIZE(MBNode, 0x70);
/* Accessors used by both engine/mb_core.h and engine/mb_tree.h code (one definition, so a file can include
 * both headers; until 2026-11-11 the two headers defined them differently).  n is any pointer to the node. */
#define MB_NODE_OBJECT_ID(n) (*(int32_t *)((uint8_t *)(n) + 0x10)) /* MBNode.object_id */
#define MB_NODE_SORT_BIAS(n) (*(float *)((uint8_t *)(n) + 0x24))   /* MBNode.sort_bias */

/* ---- object definition (node payload for type 2) and its LOD records ---- */
#define MB_LOD_MESH_PATH 0x08u /* [C] drawn by the assembly mesh walkers */
typedef struct MBLod {
    float dist_sq;        /* +00 [C] distance-squared threshold */
    uint32_t flags;       /* +04 [C] bit 3 mesh path; bits 1, 2, 4 select the vertex routine */
    uint32_t vert_count;  /* +08 [C] */
    uint32_t vert_offset; /* +0C [C] */
    uint32_t tri_count;   /* +10 [C] */
    uint32_t tri_offset;  /* +14 [C] */
    uint8_t pad_18[4];
    uint32_t normal_offset_or_mesh_type; /* +1C [C] */
} MBLod;
GDL_SIZE(MBLod, 0x20);
typedef struct MBObjectDef {
    float max_distance;   /* +00 [C] 0 = none */
    float radius;         /* +04 [C] bounding sphere */
    uint32_t lod_count;   /* +08 [C] */
    MBLod lod[1];         /* +0C [C] lod_count records */
} MBObjectDef;
GDL_OFFSET(MBObjectDef, lod, 0x0C);

/* ---- texture record, 0x50 bytes, g_mbModelTextures[model] + index * 0x50 ---- */
typedef struct MBTexture {
    /* The first three bytes are the Glide GrTexInfo values of the texture (MBTexFillInfo verified).  Each
     * has its older name as an alias; new code uses the first name. */
    union { uint8_t large_lod; uint8_t size_code; };   /* +00 [C] GrTexInfo.largeLod (GrLOD code of the largest level) */
    union { uint8_t small_lod; uint8_t aspect_code; }; /* +01 [C] GrTexInfo.smallLod (GrLOD code of the smallest level) */
    union { uint8_t format; uint8_t format_code; };    /* +02 [C] GrTexInfo.format (GrTextureFormat; 8 and above are 16-bit formats) */
    uint8_t flags;          /* +03 MB_TEX_* : 0x01 doubled [I], 0x08 base address computed [C], 0x10 special combine [I], 0x20 animated UV [I] */
    uint16_t width;         /* +04 [I] texels */
    uint16_t height;        /* +06 [I] */
    union { gaddr data; uint32_t data_offset; };       /* +08 [C] GrTexInfo.data: the texel data (MBTexFillInfo verified) */
    uint32_t tex_base_addr; /* +0C [C] texBaseAddr register value */
    uint32_t texture_mode;  /* +10 [C] textureMode register value */
    uint32_t tlod;          /* +14 [C] tLOD register value */
    uint8_t pad_18[2];
    uint16_t uv_anim_slot;  /* +1A [I] */
    uint32_t tmem_addr;     /* +1C [C] address in texture memory; bit 0 selects TMU1 */
    uint32_t ncc[12];       /* +20 [C] NCC table words */
} MBTexture;
#define MB_TEX_BASE_COMPUTED 0x08u /* [C] MBTexture.flags: tex_base_addr is valid (MBTexComputeBaseAddr verified) */
GDL_OFFSET(MBTexture, large_lod, 0x00); GDL_OFFSET(MBTexture, small_lod, 0x01); GDL_OFFSET(MBTexture, format, 0x02);
GDL_OFFSET(MBTexture, flags, 0x03); GDL_OFFSET(MBTexture, data, 0x08);
GDL_OFFSET(MBTexture, tex_base_addr, 0x0C); GDL_OFFSET(MBTexture, tmem_addr, 0x1C); GDL_SIZE(MBTexture, 0x50);

/* ---- 2D blit record, 0x50 bytes (pool g_mbBlitPool) ---- */
typedef struct MBBlit {
    uint32_t texture;     /* +00 [I] texture id (model << 16 | index) */
    uint8_t hidden;       /* +04 [C] 0 visible, 2 = record is free (MBBlitAlloc, MBAddBlit verified) */
    uint8_t transparency; /* +05 [I] */
    uint16_t flags;       /* +06 [I] 0x2/0x8 flips, 0x4 pixel coordinates, 0x40 late text pass */
    int16_t x, y;         /* +08 [I] design space 512x384, y down */
    int16_t width, height;/* +0C [I] negative = texture size */
    float z;              /* +10 [I] W = wscale / z */
    float tex_rect[4];    /* +14 [I] */
    uint32_t colour[4];   /* +24 [C] one colour per corner (MBAddBlit verified) */
    float unit_34;        /* +34 [I] 1.0 on allocation */
    float unit_38;        /* +38 [I] 1.0 on allocation */
    float half_3c;        /* +3C [I] 0.5 on allocation */
    float half_40;        /* +40 [I] 0.5 on allocation */
    gaddr prev;           /* +44 [C] previous blit of the same node */
    gaddr next;           /* +48 [C] */
    gaddr owner;          /* +4C [C] node whose payload list holds the blit */
} MBBlit;
GDL_OFFSET(MBBlit, hidden, 0x04); GDL_OFFSET(MBBlit, z, 0x10); GDL_OFFSET(MBBlit, colour, 0x24); GDL_OFFSET(MBBlit, unit_34, 0x34);
GDL_OFFSET(MBBlit, half_3c, 0x3C); GDL_OFFSET(MBBlit, prev, 0x44); GDL_OFFSET(MBBlit, next, 0x48); GDL_OFFSET(MBBlit, owner, 0x4C); GDL_SIZE(MBBlit, 0x50);

/* ---- deferred (transparent) object entry, 0x40 bytes ---- */
typedef struct MBAlphaEntry {
    float matrix[12];   /* +00 [C] copy of the concatenated 3x4 */
    float sort_key;     /* +30 [C] squared distance plus bias */
    gaddr lod;          /* +34 [C] LOD record to draw */
    gaddr node;         /* +38 [C] */
    uint32_t clip_flags;/* +3C [C] */
} MBAlphaEntry;
GDL_SIZE(MBAlphaEntry, 0x40);

/* ---- particle system (node payload for type 12); fields up to +0x90 ---- */
typedef struct MBPsys {
    uint32_t id;            /* +00 [C] */
    uint8_t pad_04[4];
    gaddr ring;             /* +08 [C] u16 per live particle */
    gaddr velocity_table;   /* +0C [C] 12 bytes per slot */
    gaddr origin_table;     /* +10 [C] 12 bytes per slot */
    gaddr velocity_refs;    /* +14 [C] */
    gaddr origin_refs;      /* +18 [C] */
    uint16_t cursors[4];    /* +1C [I] */
    uint8_t pad_24[8];
    uint16_t flags;         /* +2C [C] */
    uint16_t ring_capacity; /* +2E [C] */
    uint16_t table_size[2]; /* +30 [C] */
    uint8_t age_bits;       /* +34 [C] */
    uint8_t slot_bits;      /* +35 [C] */
    uint8_t pad_36;
    uint8_t state;          /* +37 [C] 0 delay .. 8 done */
    uint16_t delay_ticks, attack_ticks, sustain_ticks; /* +38 [C] */
    uint8_t pad_3e[2];
    float cone_half_angle;  /* +40 [C] */
    float axis[3];          /* +44 [C] */
    uint8_t pad_50[0x10];
    uint8_t split_age;      /* +60 [C] */
    uint8_t phase2_length;  /* +61 [C] */
    uint8_t pad_62[2];
    gaddr emit_velocity_fn; /* +64 [C] */
    gaddr emit_origin_fn;   /* +68 [C] */
    gaddr eval_fn;          /* +6C [C] */
    gaddr ring_head;        /* +70 [C] */
    gaddr ring_tail;        /* +74 [C] */
    uint16_t age_budget;    /* +78 [C] */
    uint16_t newest_age;    /* +7A [C] */
    float emit_accum;       /* +7C [C] */
    float speed;            /* +80 [C] */
    gaddr texture;          /* +84 [C] MBTexture */
    uint32_t last_draw_tick;/* +88 [C] */
    uint32_t state_ticks;   /* +8C [C] */
    float gravity;          /* +90 [C] */
} MBPsys;
GDL_OFFSET(MBPsys, flags, 0x2C); GDL_OFFSET(MBPsys, state, 0x37); GDL_OFFSET(MBPsys, cone_half_angle, 0x40);
GDL_OFFSET(MBPsys, split_age, 0x60); GDL_OFFSET(MBPsys, emit_velocity_fn, 0x64); GDL_OFFSET(MBPsys, texture, 0x84); GDL_OFFSET(MBPsys, gravity, 0x90);

/* ---- game camera, 6 entries at 0x8022C290, stride 0x140 (field names inferred) ---- */
typedef struct GameCamera {
    uint32_t active;      /* +000 [I] */
    float rotation[9];    /* +004 [I] built from angles by MatFromAngles */
    float render_pos[3];  /* +028 [I] */
    uint8_t pad_34[0x18];
    float eye_pos[3];     /* +04C [I] integrated position, copied to render_pos */
    uint8_t pad_58[0x0C];
    float velocity_a[3];  /* +064 [I] */
    float velocity_b[3];  /* +070 [I] */
    float angles[3];      /* +07C [I] pitch, yaw, roll */
    uint8_t pad_88[0x34];
    uint32_t mode;        /* +0BC [I] 3 in gameplay */
    uint8_t pad_c0[0x38];
    float target[3];      /* +0F8 [I] look-at position */
    uint8_t pad_104[0x3C];
} GameCamera;
GDL_OFFSET(GameCamera, render_pos, 0x28); GDL_OFFSET(GameCamera, eye_pos, 0x4C); GDL_OFFSET(GameCamera, angles, 0x7C);
GDL_OFFSET(GameCamera, mode, 0xBC); GDL_OFFSET(GameCamera, target, 0xF8); GDL_SIZE(GameCamera, 0x140);

/* ---- skeletal animation (module anim 0x8006A7E0, src/game/anim*.c): animation state, animation trees
 * (atree) and their nodes, animation-file records ---- */


/* Pose of one animated node: the key-frame cursor and the current, blended
 * and previous rotation / translation / scale.  0xA0 bytes, embedded in
 * AtreeNode at +0x0C. */
typedef struct AtreePose {
    gaddr track;           /* +00 [C] key-frame track records, 8 bytes per sequence (AtreePoseInit stores it) */
    int32_t key_index;     /* +04 [C] -1 = no key decoded yet */
    uint32_t key_time;     /* +08 [I] cleared with key_index */
    int32_t key_index2;    /* +0C [I] -1 after AtreePoseInit */
    float rot[3];          /* +10 [I] current rotation angles */
    float rot_key[2][3];   /* +1C [I] */
    float rot_prev[3];     /* +34 [I] rotation saved when a blend starts */
    float pos[3];          /* +40 [I] current translation */
    float pos_key[2][3];   /* +4C [I] */
    float pos_prev[3];     /* +64 [I] */
    float scale[3];        /* +70 [I] current scale */
    float scale_key[2][3]; /* +7C [I] */
    float scale_prev[3];   /* +94 [I] */
} AtreePose;
GDL_OFFSET(AtreePose, rot, 0x10); GDL_OFFSET(AtreePose, rot_prev, 0x34); GDL_OFFSET(AtreePose, pos, 0x40);
GDL_OFFSET(AtreePose, pos_prev, 0x64); GDL_OFFSET(AtreePose, scale, 0x70); GDL_OFFSET(AtreePose, scale_prev, 0x94);
GDL_SIZE(AtreePose, 0xA0);

/* Animation tree node.  Pool of 0x800 at G_ATREE_NODE_POOL, 0xC4 bytes each. */
typedef struct AtreeNode {
    gaddr mbnode;      /* +00 [C] MBNode drawn for this entry */
    int32_t kind;      /* +04 [C] -1 free; 1 key-framed transform, 2 object swap, 3 texture animation */
    gaddr data;        /* +08 [I] per-kind animation data */
    AtreePose pose;    /* +0C [C] kind 1; other kinds keep one word here */
    float offset[3];   /* +AC [I] rest translation, copied to the MBNode matrix */
    gaddr parent;      /* +B8 [C] */
    gaddr child;       /* +BC [C] first child */
    gaddr sibling;     /* +C0 [C] next sibling */
} AtreeNode;
GDL_OFFSET(AtreeNode, pose, 0x0C); GDL_OFFSET(AtreeNode, offset, 0xAC); GDL_OFFSET(AtreeNode, parent, 0xB8);
GDL_OFFSET(AtreeNode, child, 0xBC); GDL_OFFSET(AtreeNode, sibling, 0xC0); GDL_SIZE(AtreeNode, 0xC4);

/* One animation sequence, 0x30 bytes. */
typedef struct AnimSeq {
    uint8_t name[0x20];   /* +00 [I] */
    int16_t frames;       /* +20 [C] */
    int16_t fps;          /* +22 [C] <= 0: use the speed unchanged */
    int16_t loop;         /* +24 [C] */
    uint16_t flags;       /* +26 [C] bit 0: root motion is applied when the sequence is left */
    int16_t tex_count;    /* +28 [C] texture animations of this sequence */
    uint16_t flags2;      /* +2A [C] bit 0: frames run backwards */
    gaddr tex_anims;      /* +2C [C] index in the file, pointer after AnimSeqsResolveTexAnims; 0x58 bytes each */
} AnimSeq;
GDL_OFFSET(AnimSeq, frames, 0x20); GDL_OFFSET(AnimSeq, tex_anims, 0x2C); GDL_SIZE(AnimSeq, 0x30);

/* Animation state of one entity, 0x38 bytes (embedded in Atree at +4). */
typedef struct AnimState {
    gaddr seqs;          /* +00 [C] AnimSeq array */
    gaddr data;          /* +04 [C] AnimData header */
    uint8_t pad_08[4];
    int16_t seq_count;   /* +0C [C] */
    int16_t seq;         /* +0E [C] current sequence */
    int16_t frames;      /* +10 [C] frame count of the current sequence */
    uint8_t dirty;       /* +12 [C] 1 = poses must restart their key search, 2 = restarted */
    uint8_t mirror;      /* +13 [C] */
    float blend;         /* +14 [C] 0..1 weight of the previous pose */
    float frame;         /* +18 [C] */
    int16_t prev_seq;    /* +1C [C] */
    int16_t playing;     /* +1E [C] */
    float start_time;    /* +20 [C] */
    float blend_end;     /* +24 [C] time at which the blend from the previous sequence ends; 0 = none */
    float speed;         /* +28 [C] */
    float rate;          /* +2C [C] speed scaled by the sequence fps */
    float now;           /* +30 [C] copy of G_ANIM_TIME */
    int16_t looping;     /* +34 [C] */
    uint16_t status;     /* +36 [C] low byte 0xFF = finished; bit 8 = restart pending */
} AnimState;
GDL_OFFSET(AnimState, seq_count, 0x0C); GDL_OFFSET(AnimState, dirty, 0x12); GDL_OFFSET(AnimState, frame, 0x18);
GDL_OFFSET(AnimState, start_time, 0x20); GDL_OFFSET(AnimState, now, 0x30); GDL_OFFSET(AnimState, status, 0x36);
GDL_SIZE(AnimState, 0x38);

/* Node definition in an animation file, 0x3C bytes. */
typedef struct AtreeNodeDef {
    char name[0x20];     /* +00 [C] object name (empty: group node) */
    float offset[3];     /* +20 [C] rest translation */
    int16_t kind;        /* +2C [C] AtreeNode.kind */
    uint16_t flags;      /* +2E [C] bit 0: group node even when named */
    uint32_t mb_flags;   /* +30 [C] MBNode flags set on creation */
    int32_t data_offset; /* +34 [C] offset of the per-kind data in its base, negative = none */
    uint8_t pad_38[4];
} AtreeNodeDef;
GDL_OFFSET(AtreeNodeDef, kind, 0x2C); GDL_OFFSET(AtreeNodeDef, mb_flags, 0x30); GDL_SIZE(AtreeNodeDef, 0x3C);

/* Animation tree of one entity. */
typedef struct Atree {
    gaddr root;          /* +00 [C] root AtreeNode */
    AnimState anim;      /* +04 [C] */
    int32_t node_count;  /* +3C [C] */
    gaddr nodes;         /* +40 [C] AtreeNode array, in the order of node_defs */
    gaddr node_defs;     /* +44 [C] node definitions, 0x3C bytes each; the name comes first */
} Atree;
GDL_OFFSET(Atree, anim, 0x04); GDL_OFFSET(Atree, node_count, 0x3C); GDL_OFFSET(Atree, node_defs, 0x44);

/* Texture animation, 0x58 bytes: a cycle of textures or a texture-coordinate
 * scroll, tied to an animation sequence or free-running. */
typedef struct AnimTexAnim {
    int16_t owner;       /* +00 [C] -1: free-running, advanced by AnimFileTexAnimsTick */
    int16_t slot;        /* +02 [C] global scroll slot of a free-running scroll */
    uint8_t pad_04[0x40];
    int32_t tex_target;  /* +44 [C] texture that is replaced (free-running); its low 16 bits are the MBNode texture selector */
    int32_t tex_base;    /* +48 [C] first texture id; -2 / -3: scroll u / v instead of a texture change */
    int16_t count;       /* +4C [C] number of textures; for a scroll its length in frames (negative: backwards) */
    int16_t first_frame; /* +4E [C] animation frame at which the first texture shows */
    int32_t step;        /* +50 [C] frames (or game ticks) per texture; for a scroll the ramp time */
    int32_t current;     /* +54 [C] current step of a free-running animation */
} AnimTexAnim;
GDL_OFFSET(AnimTexAnim, tex_target, 0x44); GDL_OFFSET(AnimTexAnim, tex_base, 0x48); GDL_OFFSET(AnimTexAnim, step, 0x50);
GDL_SIZE(AnimTexAnim, 0x58);

/* Key-frame track of one node in one sequence, 8 bytes. */
typedef struct AnimTrack {
    uint16_t flags;      /* +00 [C] low 12 bits: channels present (0 = rest pose); 0x700: scale channels; 0x8000: other rotation order */
    uint16_t word2;      /* +02 [I] passed on to the key decoder */
    uint32_t offset;     /* +04 [C] offset of the keys from the key base of the animation */
} AnimTrack;
GDL_SIZE(AnimTrack, 8);

/* Object-swap record of one sequence, 0x28 bytes. */
typedef struct AnimObjectSwap {
    uint8_t name[0x20];  /* +00 [I] object name, resolved to the id at load */
    int32_t object;      /* +20 [C] object id, negative = hidden */
    int16_t frame_count; /* +24 [C] */
    int16_t first_frame; /* +26 [C] */
} AnimObjectSwap;
GDL_OFFSET(AnimObjectSwap, object, 0x20); GDL_SIZE(AnimObjectSwap, 0x28);

/* Head of a loaded animation file. */
typedef struct AnimFile {
    int32_t set_count;      /* +00 [I] */
    gaddr sets;             /* +04 [I] 0x24 bytes each */
    int32_t tex_anim_count; /* +08 [C] */
    gaddr tex_anims;        /* +0C [C] AnimTexAnim array */
} AnimFile;
GDL_SIZE(AnimFile, 0x10);

/* ---- effect slot (modules effects 0x800711BC and collision 0x80074C70), table at 0x8022D610, 48 slots of
 * 0xD8 bytes (agent dc_effects; the partial definition of collision.h is merged into it) ---- */
typedef struct Effect {
    gaddr node;          /* +00 [C] MBNode of the effect (child of G_EFFECT_ROOT or of the layer node) */
    Atree atree;         /* +04 [C] AtreeBuild fills it; its root MBNode is reparented under node */
    int32_t type;        /* +4C [C] effect definition index (EffectStart); 0x19..0x1C are the four potion effects */
    uint32_t flags;      /* +50 [C] EFFECT_* bits */
    float end_time;      /* +54 [C] G_ANIM_TIME at which the effect ends; 0 = free slot */
    float duration;      /* +58 [C] end_time - start time */
    uint32_t word_5c;    /* +5C [I] cleared by EffectReset; EffectsUpdate: (float) time before which impacts are ignored */
    float spin_rate;     /* +60 [I] set together with the two spin words; EffectsUpdate: chained duration */
    float param_64;      /* +64 [I] written by EffectSetUser only; EffectsUpdate: time an area stays */
    float size_rate;     /* +68 [I] fifth argument of EffectSetParams; EffectsUpdate: grow time of the ending area */
    float pos[3];        /* +6C [C] position (direction of the trail quad in EffectTrailUpdate); EffectsUpdate: velocity */
    float vel[3];        /* +78 [C] velocity; EffectsUpdate: spin rates */
    float radius;        /* +84 [C] 1.0 after EffectReset; probe radius of EffectSnapToFloor; EffectsUpdate: hit radius */
    float gravity;       /* +88 [I] -1.0 after EffectFree; > -1 halves the vertical scale in EffectSetScalePercent; EffectsUpdate: facing cone (cos; > -1 enables) */
    float lifetime;      /* +8C [I]; EffectsUpdate: acceleration y (also homing speed) */
    float f90;           /* +90 [I] cleared by EffectReset; EffectsUpdate: acceleration x */
    float f94;           /* +94 [I] cleared by EffectReset; EffectsUpdate: acceleration z */
    float param_98;      /* +98 [I]; EffectsUpdate: damage */
    float param_9c;      /* +9C [I] 1.0 after EffectFree; EffectsUpdate: scale after impact */
    uint32_t mode;       /* +A0 [C] low nibble 0..4; bits 2 and 3 are dropped when it is larger (EffectSetParams); EffectsUpdate: hit mode, low nibble = element */
    float param_a4;      /* +A4 [I]; EffectsUpdate: area radius */
    int16_t param_a8;    /* +A8 [C] owner player + 1 (EffectFree, EffectKillAttached); 0 = none */
    int16_t sound;       /* +AA [I]; EffectsUpdate: impact definition */
    int16_t spin_a;      /* +AC [I]; EffectsUpdate: first chained definition */
    int16_t spin_b;      /* +AE [I]; EffectsUpdate: second chained definition */
    int16_t keep_owner;  /* +B0 [C] non-zero: EffectFree does not notify the owner of a potion effect; EffectsUpdate: hit counter */
    uint8_t pad_b2[2];
    float param_b4;      /* +B4 [I]; EffectsUpdate: fade time */
    uint32_t user_b8;    /* +B8 [I]; EffectsUpdate: strong impact sound */
    uint32_t user_bc;    /* +BC [I]; EffectsUpdate: weak impact sound */
    gaddr trail;         /* +C0 [C] MBPoly of the trail quad (EFFECT_HAS_TRAIL) */
    float trail_param;   /* +C4 [C] trail length per 1/30 s */
    float trail_width;   /* +C8 [C] trail width */
    gaddr scale_node;    /* +CC [C] MBNode whose scale EffectSetScalePercent writes (EFFECT_HAS_SCALE_NODE) */
    gaddr extra_node;    /* +D0 [C] MBNode removed (with its children) by EffectFree and EffectSetDef */
    uint32_t owner;      /* +D4 [I]; EffectsUpdate: homing target node */
} Effect;
GDL_OFFSET(Effect, atree, 0x04); GDL_OFFSET(Effect, type, 0x4C); GDL_OFFSET(Effect, flags, 0x50);
GDL_OFFSET(Effect, end_time, 0x54); GDL_OFFSET(Effect, word_5c, 0x5C); GDL_OFFSET(Effect, spin_rate, 0x60);
GDL_OFFSET(Effect, size_rate, 0x68); GDL_OFFSET(Effect, pos, 0x6C); GDL_OFFSET(Effect, vel, 0x78);
GDL_OFFSET(Effect, radius, 0x84); GDL_OFFSET(Effect, lifetime, 0x8C); GDL_OFFSET(Effect, param_98, 0x98);
GDL_OFFSET(Effect, mode, 0xA0); GDL_OFFSET(Effect, param_a8, 0xA8); GDL_OFFSET(Effect, spin_a, 0xAC);
GDL_OFFSET(Effect, keep_owner, 0xB0); GDL_OFFSET(Effect, param_b4, 0xB4); GDL_OFFSET(Effect, trail, 0xC0);
GDL_OFFSET(Effect, scale_node, 0xCC); GDL_OFFSET(Effect, extra_node, 0xD0); GDL_OFFSET(Effect, owner, 0xD4);
GDL_SIZE(Effect, 0xD8);

/* ---- globals shared by several modules (each module header still has its own #define; the
 * names and meanings below are the agreed ones, recorded in docs/symbols/manual_globals.csv) ----
 *   0x80158D60  g_matIdentity3   const float[9]: 3x3 identity matrix (the three words after it are zero, so
 *                                 code that reads it as a 3x4 gets an identity with no translation)
 *   0x8021D28C  g_lastRandom     uint32_t: raw value of the last RandFloat / RandInt draw
 *   0x8020DFD4  g_gameRandomState  state word of GameRandom 0x800CD6E8 (runtime library) */
#define G_MAT_IDENTITY3_ADDR  0x80158D60u
#define G_LAST_RANDOM_ADDR    0x8021D28Cu
#define G_GAME_RANDOM_STATE_ADDR 0x8020DFD4u

#endif
