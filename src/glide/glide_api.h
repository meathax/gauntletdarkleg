/* The 3dfx Glide 2.x library statically linked into the game (Voodoo 2, command-FIFO transport) -- shared
 * definitions shared by the readable sources under src/glide.
 *
 * Every Glide routine works on the current graphics context ("GC", the structure the word at G_GR_GC points to).
 * A routine that changes hardware state updates its shadow of the register in the GC and then appends a packet to
 * the Voodoo command FIFO through two GC fields: the write pointer and the number of free bytes.  When fewer bytes
 * are free than the routine is about to write it calls _grCommandTransportMakeRoom(bytes, file, line) first.
 * Names follow docs/symbols/glide_names.csv; the GC field names follow the public Glide 2.x structure
 * (GrGC in fxglide.h) as far as the disassembly proves them. */
#ifndef GDL_GLIDE_API_H
#define GDL_GLIDE_API_H
#include <stdint.h>
#include "gdl_guest.h"
#ifdef GDL_NATIVE_RENDERER
int gdl_native_renderer_enabled(void);
gaddr gr_native_fifo_refused(void);
int gr_native_state_write(gaddr gc);
void gr_native_publish_state(gaddr gc);
#endif

/* ---- globals ---- */
#define G_GR_GC 0x8025821Cu /* gaddr: the current context (the selected board's GrGC) */
#define G_GR_PARAM_WORDS 0x80258228u /* uint32_t: derived parameter packet words */
#define G_GR_PARAM_DWORDS 0x8025822Cu /* uint32_t: derived parameter dwords */
#define G_GR_PARAM_COUNT 0x80258230u /* uint32_t: active interpolant count */
#define G_GR_PARAM_SIZE 0x80258234u /* uint32_t: derived parameter stride */

/* ---- callee-saved register width on paths (s0-s7, fp) ----
 * The original saves a callee-saved register with SW and restores it with LW, so a register that a call
 * saved and restored comes back as the sign extension of its low word, while a register nobody saved keeps its
 * full 64-bit value.  A function that reaches such a child on only some paths therefore returns a register
 * either as it came in or sign-extended.  The test declares those registers in DV_GPR_VOLATILE_OUT and the C
 * publishes the value of the path it took:
 *   glide_saved s; glide_saved_begin(&s, MASK);        // entry values of the registers in MASK
 *   glide_saved_sext(&s, M);                           // a child that saves and restores M ran (C child)
 *   glide_saved_call(&s, fn, &regs);                   // guest child: its real post-call registers
 *   glide_saved_end(&s);                               // on every return path */
#define GLIDE_SAVED_MASK 0x40FF0000u
typedef struct glide_saved { uint64_t v[32]; uint32_t mask; } glide_saved;
static inline uint64_t glide_sx32(uint64_t v) { return (uint64_t)(int64_t)(int32_t)v; }
static inline void glide_saved_begin(glide_saved *s, uint32_t mask)
{
    s->mask = mask & GLIDE_SAVED_MASK;
    for (uint32_t k = 16u; k <= 30u; ++k)
        if (s->mask >> k & 1u) s->v[k] = gdl_guest_gpr_read64(k);
}
static inline void glide_saved_sext(glide_saved *s, uint32_t regs)
{
    for (uint32_t k = 16u; k <= 30u; ++k)
        if ((s->mask & regs) >> k & 1u) s->v[k] = glide_sx32(s->v[k]);
}
static inline void glide_saved_call(glide_saved *s, gaddr fn, gdl_guest_regs *r)
{
    r->live_gpr_mask |= s->mask;
    for (uint32_t k = 16u; k <= 30u; ++k)
        if (s->mask >> k & 1u) r->live_gpr[k] = s->v[k];
    gdl_guest_call(fn, r);
    for (uint32_t k = 16u; k <= 30u; ++k)
        if (s->mask >> k & 1u) s->v[k] = r->live_gpr[k];
}
static inline void glide_saved_end(const glide_saved *s)
{
    for (uint32_t k = 16u; k <= 30u; ++k)
        if (s->mask >> k & 1u) gdl_guest_gpr_out_set(k, s->v[k]);
}

void glfb_80100378(void);
void glfb_801004fc(void);
void _grUpdateParamIndex(uint32_t index, int32_t flag);
void _grSwizzleColor(uint32_t *color);
void grAlphaBlendFunction(int32_t rgb_sf, int32_t rgb_df, int32_t alpha_sf, int32_t alpha_df);
void grAlphaCombine(uint32_t function, uint32_t factor, int32_t local, int32_t other, int32_t invert);
void grAlphaControlsITRGBLighting(int32_t enable);
void grAlphaTestFunction(int32_t function);
void grAlphaTestReferenceValue(int32_t value);
void grBufferClear(uint32_t color, int32_t alpha, uint32_t depth);
void _grSliOriginClear(void);
void grBufferSwap(int32_t interval);
uint32_t grBufferNumPending(void);
void grChromakeyMode(int32_t mode);
void grChromakeyValue(uint32_t color);
void _grClipNormalizeAndGenerateRegValues(uint32_t minx, uint32_t miny, uint32_t maxx, uint32_t maxy, uint32_t *lr, uint32_t *bt);
void grClipWindow(int32_t minx, int32_t miny, int32_t maxx, int32_t maxy);
void grTexClampMode(uint32_t tmu, int32_t s_clamp_mode, int32_t t_clamp_mode);
void grTexFilterMode(uint32_t tmu, int32_t min_filter, int32_t mag_filter);
void _grTexDetailControl(uint32_t tmu, uint32_t detail);
void grTexNCCTable(uint32_t tmu, int32_t table);
void grTexMultibase(uint32_t tmu, int32_t enable);
void grTexLodBiasValue(uint32_t tmu, float value);
void grTexSource(uint32_t tmu, uint32_t start_address, uint32_t even_odd, const uint32_t *info);
void grTexMultibaseAddress(uint32_t tmu, int32_t range, uint32_t start_address,
                           uint32_t even_odd, const uint32_t *info);
uint32_t _grTexCalcBaseAddress(uint32_t start_address, uint32_t lod, int64_t aspect,
                               int64_t format, uint32_t even_odd);
uint32_t _grTexFloatLODToFixedLOD(float value);
void grColorCombine(uint32_t function, uint32_t factor, int32_t local, uint32_t other, int32_t invert);
void grColorMask(int32_t rgb, int32_t alpha);
void grConstantColorValue(uint32_t color);
void grCullMode(int32_t mode);
void grDepthBiasLevel(uint32_t level);
void grDepthBufferFunction(int32_t function);
void grDepthBufferMode(int32_t mode);
void grDepthMask(int32_t enable);
void grDisableAllEffects(void);
void grDitherMode(int32_t mode);
void grFogMode(uint32_t mode);
void grFogColorValue(uint32_t color);
void grFogTable(const uint8_t *table);
void _grFlushCommonStateRegs(void);
void grRenderBuffer(int32_t buffer);

/* ---- guest routines called through the bridge until they are C ---- */
#define FN_GR_MAKE_ROOM 0x80105CF0u /* _grCommandTransportMakeRoom(bytes, file, line): modelled by tools/decomp_verify (stubs_common.c) */

/* ---- GrGC fields (byte offsets) ---- */
#define GC_FBI 0x004u           /* gaddr: the FBI register block (Voodoo base + 0) */
#define GC_CULL_MODE 0x24Cu     /* cull mode set by grCullMode */
#define GC_FBZCOLORPATH 0x260u  /* shadow of fbzColorPath (register 0x104) */
#define GC_FOGMODE 0x264u       /* shadow of fogMode */
#define GC_ALPHAMODE 0x268u     /* shadow of alphaMode */
#define GC_FBZMODE 0x26Cu       /* shadow of fbzMode */
#define GC_CLIP_LR 0x274u       /* clipLeftRight value as last sent */
#define GC_CLIP_BT 0x278u       /* clipBottomTop value as last sent */
#define GC_FOGCOLOR 0x27Cu      /* shadow of fogColor */
#define GC_ZACOLOR 0x280u       /* shadow of zaColor (depth bias in the low half, constant alpha/depth) */
#define GC_CHROMAKEY 0x284u     /* shadow of chromaKey */
#define GC_COLOR0 0x290u        /* constant colour 0 (converted to the hardware format) */
#define GC_COLOR1 0x294u        /* constant colour 1 */
#define GC_COLOR_FORMAT 0x320u  /* GR_COLORFORMAT_* (see _grSwizzleColor) */
#define GC_FIFO_PTR 0x374u      /* gaddr: next free word of the command FIFO */
#define GC_FIFO_ROOM 0x37Cu     /* bytes still free before MakeRoom has to be called */

/* ---- FIFO packet headers used below (type 1 = write one or more consecutive registers) ---- */
#define PKT_FBZCOLORPATH 0x10209u
#define PKT_ALPHAMODE 0x10219u
#define PKT_FBZMODE 0x10221u
#define PKT_NOP 0x10241u
#define PKT_SWAPBUFFER 0x10251u
#define PKT_ZACOLOR 0x10261u
#define PKT_CHROMAKEY 0x10269u

#define GC(gc, off) GVAR(uint32_t, (gc) + (off))
#define GCI(gc, off) GVAR(int32_t, (gc) + (off))

/* Source-file strings handed to MakeRoom (one per Glide source file): "gglide.c" */
#define STR_GGLIDE_C 0x8014FF98u

/* Reserve `bytes` in the command FIFO: when GC_FIFO_ROOM holds less (signed compare) the transport is asked to make
 * room.  Returns the host pointer to the write position. */
static inline uint32_t *gr_fifo_reserve(gaddr gc, int32_t bytes, gaddr file, uint32_t line)
{
#ifdef GDL_NATIVE_RENDERER
    if (gdl_native_renderer_enabled())
        (void)gr_native_fifo_refused();
#endif
    if (GCI(gc, GC_FIFO_ROOM) < bytes)
        gdl_call_i4(FN_GR_MAKE_ROOM, (uint32_t)bytes, file, line, 0);
    return GPTR(uint32_t, GC(gc, GC_FIFO_PTR));
}

/* Reserve for a C-emitted packet that must traverse the guest bus, not a host alias. */
static inline gaddr gr_fifo_reserve_bus(gaddr gc, int32_t bytes, gaddr file, uint32_t line)
{
#ifdef GDL_NATIVE_RENDERER
    if (gdl_native_renderer_enabled())
        return gr_native_fifo_refused();
#endif
    if (GCI(gc, GC_FIFO_ROOM) < bytes)
        gdl_call_i4(FN_GR_MAKE_ROOM, (uint32_t)bytes, file, line, 0);
    return GC(gc, GC_FIFO_PTR);
}

/* Account for `bytes` just written at the write position. */
static inline void gr_fifo_commit(gaddr gc, int32_t bytes)
{
    GC(gc, GC_FIFO_PTR) += (uint32_t)bytes;
    GCI(gc, GC_FIFO_ROOM) -= bytes;
}

/* A C-side FIFO store must traverse the same guest bus/Voodoo BAR as the raw MIPS SW. */
void gdl_hw_write32(gaddr address, uint32_t value);

/* Write one register through a one-register packet (8 bytes): preserve raw SW order. */
static inline void gr_fifo_put1(gaddr gc, uint32_t header, uint32_t value, gaddr file, uint32_t line)
{
    (void)header;
    (void)value;
    (void)file;
    (void)line;
#ifdef GDL_NATIVE_RENDERER
    if (gr_native_state_write(gc))
        return;
#endif
    if (GCI(gc, GC_FIFO_ROOM) < 8)
        gdl_call_i4(FN_GR_MAKE_ROOM, 8u, file, line, 0u);
    const gaddr fifo = GC(gc, GC_FIFO_PTR);
    gdl_hw_write32(fifo, header);
    gdl_hw_write32(fifo + 4u, value);
    gr_fifo_commit(gc, 8);
}

void grTexMipMapMode(uint32_t tmu, int32_t mode, int32_t lod_blend);

/* Add to src/glide/glide_api.h. */
uint32_t FUN_801059c4(void);

/* Add to src/glide/glide_api.h. */
void FUN_80105c40(void);

/* Add to src/glide/glide_api.h. */
uint32_t grSstStatus(void);
void FUN_8010235c(void);
void grTexCombine(uint32_t tmu, uint32_t rgb_function, uint32_t rgb_factor,
                  uint32_t alpha_function, uint32_t alpha_factor,
                  int32_t rgb_invert, int32_t alpha_invert);

#define G_GR_SST_IDLE_FLAG 0x8021470Cu /* uint32_t: cached idle-status bit */
uint32_t FUN_80102440(void);
void FUN_80102500(int32_t origin);

void FUN_80102324(gaddr output);
uint32_t FUN_801023f0(void);

void grSstWinOpen_helper_0848(uint32_t value);
void grSstWinOpen_helper_0858(uint32_t value);
uint32_t gsst_801022b0(uint32_t mode);

uint32_t FUN_80102418(void);
uint32_t FUN_801024d4(float value);
uint32_t FUN_801052b0(uint32_t index);

/* Remaining sealed Glide API additions (pending root qualification). */
uint64_t FUN_80104f54(uint64_t unit, uint64_t index);
void FUN_8010642c(void);
void FUN_80106b64(uint32_t value);
void FUN_80104978(uint32_t value);
uint32_t FUN_801054dc(void);
uint64_t GlideDebugAlphaCombine(int64_t mode);
uint64_t GlideDebugCreateMipMap(void);
void FUN_80107330(uint32_t dest, uint32_t value, int32_t width, int32_t height);
uint32_t FUN_80105604(void);
uint32_t FUN_80105644(void);
void FUN_80105684(uint32_t index, uint32_t value);

/* Sealed public-entry additions; merged pending combined qualification. */
void grGlideInit(void);
uint32_t grSstQueryHardware(uint32_t output);
void grSstSelect(uint32_t board);

void grCheckForRoom(int32_t n);
void grLfbConstantAlpha(uint32_t alpha);
void FUN_80100dec(uint32_t a0, uint32_t a1);

/* 0x8010173c has four register slots and three stack slots. */
uint64_t FUN_8010173c(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                      uint32_t a4, uint32_t a5, uint32_t a6);

/* 0x8010150c has an eight-word input ABI and returns grLfbWriteRegion's FxBool. */
uint32_t FUN_8010150c(uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3,
                      uint32_t a4, uint32_t a5, uint32_t a6, uint32_t a7);

uint32_t FUN_80101564(uint32_t buffer, uint32_t x, uint32_t y, uint32_t width,
                      uint32_t height, uint32_t dst_stride, gaddr dst);

uint32_t FUN_80100bd0(uint32_t buffer, uint32_t lfb_address);

uint32_t FUN_8010086c(uint32_t lock_type, int32_t buffer, uint32_t write_mode,
                      uint32_t origin, uint32_t pixel_pipeline, gaddr info);

/* 0x80100ed0 consumes nine O32 words and returns the lock/write FxBool. */
uint32_t FUN_80100ed0(uint32_t pixel_pipeline, uint32_t buffer,
                      uint32_t dst_x, uint32_t dst_y, uint32_t src_format,
                      uint32_t src_width, uint32_t src_height,
                      uint32_t src_stride, gaddr src_data);

void FUN_80102184(void);

void FUN_8010340c(gaddr vertex);

void FUN_80104248(void);

void guTexCombineFunction(uint32_t unit, uint64_t function);

void FUN_80105084(uint32_t unit, uint32_t value, gaddr source);
void FUN_8010516c(uint32_t unit, uint64_t level, gaddr saved_value_ptr);
/* Add to src/glide/glide_api.h */
void FUN_80105bdc(uint64_t a0, uint64_t a1, uint64_t level, uint64_t a3,
                  uint32_t stack0, uint32_t stack1,
                  uint32_t stack2, uint32_t stack3);

/* Add to src/glide/glide_api.h */
uint64_t FUN_801057a4(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3,
                      uint32_t stack0);

uint64_t FUN_801059f0(uint64_t a0, uint64_t info);

void FUN_80105a24(uint64_t tmu, uint64_t start, uint64_t even_odd, uint64_t info);


uint64_t FUN_80105b98(uint64_t tmu, uint64_t selector, uint64_t start, uint64_t lod);


uint64_t FUN_80105364(uint64_t output_pointer, uint64_t a1, uint64_t a2, uint64_t a3);

uint64_t GlideOpenWindow(void);

#endif
void FUN_80103654(gaddr parameter1, gaddr parameter2);

void FUN_80103d08(gaddr vertex0, gaddr vertex1, gaddr vertex2);

void FUN_80103d24(int32_t vertex_count, gaddr indices, gaddr vertex_base);

void FUN_80103e50(int32_t vertex_count, gaddr vertex_base);

void FUN_80103f40(int64_t vertex_count, gaddr indices, gaddr vertex_base);

void FUN_80103ff4(int64_t vertex_count, gaddr vertex_base);

void FUN_80104078(int64_t param);
