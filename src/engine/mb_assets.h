/* MB renderer, module mb_assets (0x800A6474 .. 0x800A9504): the frame driver,
 * model and texture loading (objects.rom / textures.rom per model
 * directory, synchronous and streamed "background" loads), light-map upload,
 * object and texture lookup by name or id, node matrices, the projection of
 * a vertex list and the screen dump. */
#ifndef GDL_MB_ASSETS_H
#define GDL_MB_ASSETS_H
#include "mb_core.h"

/* ---- per-model tables (index = model number, 256 at most) ---- */
#define MB_MAX_MODELS 256
#define G_MB_SAVED_MODEL_COUNT 0x8021D1DCu /* u32: G_MB_MODEL_COUNT kept by MBModelsSave */
#define G_MB_BG_MODEL 0x8021D1E0u          /* s32: model being loaded in the background, -1 = none */
#define G_MB_MODEL_SIZE 0x80249F30u        /* s32[]: bytes of the model's objects.rom image */
#define G_MB_MODEL_TMEM 0x8024A330u        /* s32[]: texture-memory value returned by the model's texture upload, -1 = none */

/* object table of a model: the 0x18-byte object records of its objects.rom image */
typedef struct MBObjectTable {
    gaddr objects;  /* +00 [C] MBObjectRecord[count] */
    int32_t count;  /* +04 [C] */
} MBObjectTable;
GDL_SIZE(MBObjectTable, 8);
#define G_MB_OBJECT_TABLES 0x8024A760u     /* MBObjectTable[256] */

/* object record: sorted by name (MBOX_FindObject searches it with bsearch) */
typedef struct MBObjectRecord {
    char name[16];      /* +00 [C] compared over 15 characters */
    float f10;          /* +10 [C] returned by mb_assets_800a675c [I] meaning */
    int16_t index;      /* +14 [C] object index when the image has an index table (header word +0x50 nonzero) */
    uint8_t pad_16[2];
} MBObjectRecord;
GDL_OFFSET(MBObjectRecord, index, 0x14); GDL_SIZE(MBObjectRecord, 0x18);

/* texture name record of a model: sorted by name (MBOX_FindTexture) */
typedef struct MBTextureName {
    char name[29];      /* +00 [C] compared over 30 characters */
    uint8_t b1d;        /* +1D [C] cleared by MBModelFixup */
    int16_t index;      /* +1E [C] texture index (low half of the texture id) */
    uint8_t pad_20[4];
} MBTextureName;
GDL_OFFSET(MBTextureName, index, 0x1E); GDL_SIZE(MBTextureName, 0x24);

/* per-model record: texture names, load state, directory */
typedef struct MBModelInfo {
    gaddr textures;     /* +00 [C] MBTextureName[count] */
    int32_t count;      /* +04 [C] */
    int32_t deferred;   /* +08 [C] nonzero: textures are uploaded on first use (MBOX_FindTexture calls MBBGLoadTexture) */
    int32_t tex_file_size; /* +0C [C] size of textures.rom */
    char dir[0x20];     /* +10 [C] model directory (g_mbModelNames) */
} MBModelInfo;
GDL_OFFSET(MBModelInfo, deferred, 0x08); GDL_OFFSET(MBModelInfo, dir, 0x10); GDL_SIZE(MBModelInfo, 0x30);
#define G_MB_MODEL_INFO 0x80244F30u        /* MBModelInfo[256] */

/* header words of a model image (objects.rom), offsets from its start */
#define MB_IMG_FORMAT 0x40      /* [C] high half 0xF00B: texture name records already numbered */
#define MB_IMG_TEX_NAMES 0x44   /* [C] number of texture name records (written by MBModelFixup) */
#define MB_IMG_INDEXED 0x50     /* [C] nonzero: object records carry their index (+0x14); also the record count then */
#define MB_IMG_OBJ_RECORDS 0x58 /* [C] offset of the object records */
#define MB_IMG_TEX_NAME_OFS 0x5C/* [C] offset of the texture name records */
#define MB_IMG_OBJECTS 0x60     /* [C] number of 0x8C-byte object definitions at +0x68 (and object records when not indexed) */
#define MB_IMG_TEXTURES 0x64    /* [C] number of MBTexture records after the object definitions */
#define MB_IMG_OBJDEFS 0x68     /* [C] first object definition */
#define MB_OBJDEF_SIZE 0x8C
#define MB_IMG_WORD(base, ofs) GVAR(int32_t, (base) + (ofs))
#define MB_IMG_TEX_ARRAY(base) ((base) + MB_IMG_OBJDEFS + (uint32_t)MB_IMG_WORD(base, MB_IMG_OBJECTS) * MB_OBJDEF_SIZE)

/* ---- background (streamed) model load ---- */
typedef struct MBBGLoad {
    gaddr object_stream;  /* +00 [C] FileStream of objects.rom */
    gaddr texture_stream; /* +04 [C] FileStream of the current textures.rom chunk */
    gaddr lightmap_stream;/* +08 [C] FileStream of the light-map area */
    uint32_t state;       /* +0C [C] 0..6, see MBOX_BGLoadModelDone */
    int32_t done;         /* +10 [C] 1 when finished */
    uint32_t start_count; /* +14 [C] CP0 Count at the start of the current state */
} MBBGLoad;
GDL_SIZE(MBBGLoad, 0x18);
#define G_MB_BG_LOAD 0x80248330u           /* MBBGLoad[256] */

/* file stream record (FileStreamStart pool, fields used here) */
#define FS_DEST 0x08       /* [C] gaddr: where the next chunk goes */
#define FS_CHUNK 0x0C      /* [C] s32: chunk size */
#define FS_DONE_BYTES 0x10 /* [C] s32: bytes read so far */
#define FS_STATE 0x14      /* [C] s32: 2 = complete; set to -1 by the consumer, 1 = stop */

/* texture / light-map streaming state */
#define G_MB_LOAD_BUFFER 0x802042ACu    /* gaddr: staging buffer (top of the work heap) */
#define G_MB_LOAD_LIMIT 0x802042B0u     /* s32: bytes the current stream may read */
#define G_MB_LOAD_MAX 0x802042B4u       /* s32: size of the staging buffer */
#define G_MB_LM_BYTES 0x802042B8u       /* s32: light-map bytes uploaded */
#define G_MB_LM_42BC 0x802042BCu        /* s32: cleared by MBLoadLightMapsStart [I] */
#define G_MB_LM_FILE_START 0x802042C0u  /* s32: file offset of the staging buffer, -1 = not chosen */
#define G_MB_LM_LAST_OFFSET 0x802042C4u /* u32: strip offset word of the last upload */
#define G_MB_LM_LAST_RESULT 0x802042C8u /* s32: rewritten offset word of the last upload */
#define G_MB_LM_PENDING 0x802042CCu     /* s32: lowest offset of a strip not yet uploaded, -1 = none */
#define G_MB_BGT_NEXT 0x802042D0u       /* s32: next texture to upload */
#define G_MB_BGT_COUNT 0x802042D4u      /* s32: textures in the current chunk */
#define G_MB_BGT_FILE_OFFSET 0x802042D8u/* s32: file offset of the current chunk */
#define G_MB_BGT_TMEM 0x802042DCu       /* s32: texture-memory argument of the next upload, < 0 = fixed */
#define G_MB_LOAD_DEBUG 0x8015728Cu     /* s32: > 0 prints each background texture chunk */

/* ---- frame statistics ---- */
#define G_MB_FRAME_START 0x8021D1CCu    /* u32: CP0 Count at the start of the last frame */
#define G_MB_FRAME_END 0x8021D1D0u      /* u32: CP0 Count at the end of the last frame */
#define G_MB_FRAME_COUNT 0x8021D1D4u    /* u32: frames started */
#define G_MB_FRAMES_DRAWN 0x80244F10u   /* u32: frames completed (g_mb_tree_80244f10) */
#define G_MB_FRAME_STATS 0x8024B440u    /* MBFrameStats */
typedef struct MBFrameStats {
    float fps;            /* +00 [C] cpu_hz / (2 * frame ticks) */
    uint32_t frame_ticks; /* +04 [C] Count ticks from the end of the previous frame */
    uint32_t draw_ticks;  /* +08 [C] Count ticks for the scene and the text */
    uint32_t stat_ticks;  /* +0C [C] Count ticks between two reads (overhead) */
} MBFrameStats;
#define G_CPU_HZ 0x8021D300u            /* s32: 250000000 */

/* ---- screen dump ---- */
#define G_SCREEN_W 0x8021D1F0u          /* s32: 512 */
#define G_SCREEN_H 0x8021D1F8u          /* s32 */
#define G_SWAP_REQUEST 0x8021CC40u      /* s32 */
#define G_SWAP_DONE 0x8021CC80u         /* s32: advanced by the vertical-blank handler */

/* ---- strings of the module (guest addresses) ---- */
#define S_NULL_OBJECT 0x801334D0u       /* "AAANULLOBJ" (11 bytes with the NUL) */
#define S_FIND_OBJECT_FAIL 0x801334DCu  /* "MBOX_FindObject: Unable to find %s" */
#define S_FIND_OBJECT_NULL 0x80133500u  /* "MBOX_FindObject: %s(%s)" */
#define S_UNKNOWN_TEXTURE 0x80133518u   /* "???": texture name record returned for an unknown id */
#define S_FIND_TEXTURE_FAIL 0x8013351Cu /* "MBOX_FindTexture: Unable to find %s" */
#define S_ALLOC_MODEL_MAX 0x80133540u   /* "MBOX_AllocModel: > max %d models" */
#define S_OBJECTS_ROM 0x80133564u       /* "objects.rom" */
#define S_NO_MEM_MODEL 0x80133570u      /* "Not enough mem to load file: %s/objects,rom" */
#define S_LOAD_MODEL_MAX 0x8013359Cu    /* "MBOX_LoadModel: > max %d models" */
#define S_TEXTURES_ROM 0x801335BCu      /* "textures.rom" */
#define S_BGLT_NO_MODEL 0x801335CCu     /* "BGLoadTexture caled with bg_model = %d" */
#define S_BGLT_OVERRUN 0x801335F4u      /* "BGLoadTexture: %d > %d bytes read" */
#define S_NO_MEM_LIGHTMAPS 0x80133618u  /* "Not enough memory to load lightmaps: %d, need %d" */
#define S_LIGHTMAP_TIMEOUT 0x8013364Cu  /* "LoadLightMaps: Timeout" */
#define S_BGLTD_MAX 0x80133664u         /* "BGLoadTextureDone: %d > max %d" */
#define S_BGLTD_LOADING 0x80133684u     /* "Loading: 0x%x - 0x%x, (%d-%d)" */
#define S_NO_MEM_TEXTURES 0x801336A4u   /* "Not enough memory to load textures: %d" */
#define S_BG_START_BUSY 0x801336CCu     /* "MBOX_BGLoadModelStart: bg_model %d >= 0" */
#define S_BG_START_MAX 0x801336F4u      /* "MBOX_BGLoadModelStart: > max %d models" */
#define S_BG_DONE_TIMEOUT 0x8013371Cu   /* "MBOX_BGLoadModelDone Timeout, state=%d" */
#define S_NO_MEM_SCREEN 0x80133764u     /* "Not enough mem to get screen: %d/%d" */
#define S_SCREENDUMP_NAME 0x80133788u   /* "screen/screendump%02d.rom" */
#define S_MODE_WPLUS 0x801337A4u        /* "w+" */
#define S_CANNOT_OPEN 0x801337A8u       /* "Can not open file %s" */
#define S_ERROR_OPENING 0x801337C0u     /* "Error opening file %s" */
#define S_SCREENDUMP_OK 0x80133800u     /* "Screendump: %d Successful." */
#define S_SCREENDUMP_FAILED 0x8013381Cu /* "Screendump: FAILED." */

#define G_CTYPE_1 0x80150D41u           /* _ctype_ + 1 (newlib character classes; bit 1 = lower case) */

/* hardware: a byte written here during long loads (watchdog / bus keep-alive [I]) */
#define HW_LOAD_KEEPALIVE 0xA4207000u

/* ---- guest routines called through the bridge ---- */
#define FN_STATUS_LED 0x800B382Cu       /* mb_draw_800b382c(code, mask7f): writes code to the status display at 0xA4800000 */
#define FN_STATUS_LED_BYTE 0x800B3968u  /* mb_draw_800b3968(code, mask7f): FN_STATUS_LED with code & 0xFF */
#define FN_BSEARCH 0x80117B40u          /* libc_80117b40(key, base, count, size, compare) */
#define FN_HEAP_TOP 0x800C55B8u         /* gaddr game_services_800c55b8(): next free byte of the work heap */
#define FN_HEAP_FREE 0x800C563Cu        /* s32 game_services_800c563c(): bytes free in the work heap */
#define FN_HEAP_ALLOC 0x800C54A0u       /* gaddr game_services_800c54a0(bytes): take bytes (rounded to 8) */
#define FN_HEAP_LOCK 0x800C573Cu        /* game_services_800c573c(): heap locked (allocation is fatal) */
#define FN_HEAP_UNLOCK 0x800C5768u      /* game_services_800c5768() */
#define FN_HEAP_RESET 0x800C567Cu       /* game_services_800c567c() */
#define FN_HEAP_RESTORE 0x800C56BCu     /* game_services_800c56bc() */
#define FN_HEAP_SAVE 0x800C56FCu        /* game_services_800c56fc() */
#define FN_FILE_READ 0x800C4D58u        /* s32 FileRead(dir, name, offset, bytes, dest) */
#define FN_FILE_LOAD_INTO 0x800C4F8Cu   /* s32 FileLoadInto(dir, name, limit, dest): whole file into dest (FN_FILE_LOAD is FileLoad 0x800C5228, ui/text.h) */
#define FN_FILE_SIZE 0x800C5354u        /* s32 FileSize(dir, name) */
#define FN_FILE_STREAM_START 0x800C5B18u/* gaddr FileStreamStart(dir, name, offset, chunk, dest, callback) */
#define FN_MB_UPLOAD_TEXTURES 0x800A34C8u /* s32 MBUploadTextures(textures, buffer, buffer_file_offset, count, tmem) */
#define FN_MB_CORE_63AC 0x800A63ACu     /* mb_core_800a63ac(): renderer reset */
#define FN_MB_DRAW_BB600 0x800BB600u    /* mb_draw_800bb600() */
#define FN_MB_DRAW_ALL_VIEWS 0x800A61FCu /* int MBDrawAllViews(): nonzero = aborted */
#define FN_MB_REINIT_AFTER_ABORT 0x800A6388u
#define FN_MB_PSYS_FRAME_TICK 0x800BBEC0u
#define FN_MB_FLUSH_TEXT 0x800AE304u
#define FN_MB_FRAME_HELPER 0x800AAFF0u  /* MBDrawFrame_helper_aff0 */
#define FN_GDBG_106D94 0x80106D94u      /* gdbg_80106d94(5) */
#define FN_GR_CONSTANT_COLOR 0x800FF668u /* grConstantColorValue(color) */
#define FN_MB_SCREENDUMP_E5AC 0x800AE5ACu
#define FN_GSST_102418 0x80102418u      /* gsst_80102418(): wait for the Voodoo to be idle [I] */
#define FN_LFB_READ_REGION 0x80101564u  /* glfb_80101564(buffer, x, y, w, h, stride, dest) */
#define FN_QIO_GETIOQ 0x800E8288u
#define FN_QIO_FREEIOQ 0x800E83D0u
#define FN_QIO_E922C 0x800E922Cu
#define FN_QIO_ERRMSG 0x800F1DDCu
#define FN_OS_MEMSET 0x800CD8D0u
#define FN_LIBC_119028 0x80119028u
#define FN_FOPEN 0x801193E0u            /* libc_801193e0(name, mode) */
#define FN_FCLOSE 0x80118C74u           /* libc_80118c74(file) */
#define FN_FWRITE 0x8011A120u           /* MBScreenDump_helper_a120(buf, size, count, file) */
#define FN_SPRINTF 0x8011BA20u
#define FN_MESSAGE_SCREEN 0x800C3F74u   /* game_services_800c3f74(a, b, format, arg) */
#define FN_TIME_DELAY 0x800DD944u       /* timekeeper_800dd944(ticks) */
#define FN_BG_STREAM_OBJECTS_CB 0x800A8550u /* stream callback of the objects.rom load (code_800a8550) */
#define FN_BG_LOAD_TEXTURE_CB 0x800A7918u   /* BGLoadTexture */
#define FN_TEXTURE_ID_COMPARE 0x800A6C1Cu   /* code_800a6c1c: compares MBTextureName.index */
#define FN_XFORM_COPY_SCREEN 0x800A9260u    /* code_800a9260: copies sx, sy, w of a vertex */

/* ---- functions ---- */
void MBDrawFrame(void);                                                       /* 0x800A6474 */
void MBTexNameCopyToken(char *dst, const char *src);                          /* 0x800A65CC */
gaddr MBObjectRecordFind(int32_t object_id);                                  /* 0x800A6678 */
gaddr MBObjectRecordFind2(int32_t object_id);                                 /* 0x800A6740 */
float MBObjectRecordF10(int32_t object_id);                                   /* 0x800A675C */
int32_t MBObjectNameCompare(gaddr a, gaddr b);                                /* 0x800A6788 */
int32_t MBOX_FindObject(gaddr name, int32_t first, int32_t last, int32_t mode); /* 0x800A67B8 */
int32_t MBOX_FindObjectQuiet(gaddr name);                                     /* 0x800A6A3C */
int32_t MBOX_FindObjectSubstring(gaddr name);                                 /* 0x800A6A60 */
void MBSetObjectByName(gaddr node, gaddr name);                               /* 0x800A6B80 */
gaddr MBNewObjectNodeByName(gaddr name, gaddr matrix, gaddr parent, uint32_t flags); /* 0x800A6BC0 */
gaddr MBTextureNameById(int32_t texture_id);                                  /* 0x800A6C2C */
gaddr MBTextureNameByIdOrUnknown(int32_t texture_id);                         /* 0x800A6CA0 */
int32_t MBTextureNameCompare(const char *a, const char *b);                   /* 0x800A6CCC */
int32_t MBOX_FindTexture(gaddr name, gaddr out, int32_t first, int32_t last, int32_t mode); /* 0x800A6CE8 */
int32_t MBOX_FindTextureMode(gaddr name, gaddr out, int32_t mode);            /* 0x800A6E94 */
int32_t MBOX_FindTextureQuiet(gaddr name, gaddr out);                         /* 0x800A6EC0 */
void MBModelsReset(void);                                                     /* 0x800A6EEC */
void MBModelsRestore(void);                                                   /* 0x800A6F38 */
void MBModelsSave(void);                                                      /* 0x800A6F74 */
int32_t MBOX_AllocModel(gaddr dir);                                           /* 0x800A6FB0 */
void MBModelFixup(int32_t model);                                             /* 0x800A707C */
int32_t MBOX_LoadModel(gaddr dir, int32_t image_bytes, int32_t textures, int32_t deferred, int32_t model); /* 0x800A7168 */
int32_t MBOX_LoadModelNew(gaddr dir);                                         /* 0x800A74C4 */
int32_t MBOX_LoadModelDeferred(gaddr dir, int32_t textures, int32_t deferred);/* 0x800A74F0 */
void MBBGLoadTexture(int32_t model, int32_t first, int32_t count, gaddr buffer); /* 0x800A7520 */
int32_t MBLoadTextures(gaddr dir, gaddr image, int32_t tmem);                 /* 0x800A768C */
int32_t MBModelTables(gaddr *objects_out, gaddr *info_out);                   /* 0x800A784C */
int32_t MBBGModelPlusOne(void);                                               /* 0x800A78F8 */
int32_t MBLightMapFileStart(int32_t model);                                   /* 0x800A7878 */
void BGLoadTexture(gaddr stream);                                             /* 0x800A7918 */
int32_t MBType7VertexBytes(int32_t code);                                     /* 0x800A79D8 */
int32_t MBLightMapDescriptor(MBTexture *tex, uint32_t data, uint32_t tlod, uint32_t texture_mode); /* 0x800A7AB0 */
int32_t MBLightMapUploadOne(gaddr strip, int32_t model);                      /* 0x800A7B5C */
void MBLightMapWalkStrips(void);                                              /* 0x800A7CE0 */
int32_t MBLoadLightMapsStep(void);                                            /* 0x800A7ED4 */
int32_t MBLoadLightMapsStart(void);                                           /* 0x800A8010 */
void MBLoadLightMaps(int32_t model);                                          /* 0x800A80E8 */
int32_t BGLoadTextureDone(void);                                              /* 0x800A8198 */
int32_t MBBGLoadTexturesStart(int32_t tmem);                                  /* 0x800A8480 */
int32_t MBOX_BGLoadModelStart(gaddr dir, int32_t model);                      /* 0x800A8578 */
int32_t MBOX_BGLoadModelDone(void);                                           /* 0x800A86E8 */
void MBMatrixToNodeSpace(float *matrix, gaddr node);                          /* 0x800A8928 */
int32_t MBNodeWorldMatrix(gaddr node, float *out, const float *offset);       /* 0x800A89C4 */
gaddr MBScreenGrab(int32_t x, int32_t y, int32_t w, int32_t h);               /* 0x800A8CCC */
gaddr MBScreenGrabFull(void);                                                 /* 0x800A8DAC */
int32_t MBScreenDumpPrepareFile(gaddr file, int32_t bytes);                   /* 0x800A8DDC */
int32_t MBScreenDump(int32_t index, int32_t single);                          /* 0x800A8E80 */
float MBXformCopyVertexClip(MBXformVert *dst, const MBXformVert *src);        /* 0x800A922C */
void MBXformVertsProject(gaddr list, const float *matrix);                    /* 0x800A927C */

#endif
