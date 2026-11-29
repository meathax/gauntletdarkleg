/* Guest memory conventions for readable game source.
 *
 * The game is a 32-bit MIPS program; the port is a 64-bit host program.  The
 * game's RAM lives in one host buffer (gdl_ram is the host address of guest
 * physical address 0).  Data structures inside that buffer keep their original
 * layout, so pointers stored in guest memory stay 32-bit guest addresses
 * (type gaddr) and are converted where they are dereferenced.
 *
 * Function parameters that are pointers are ordinary host pointers when the
 * callee only dereferences them; they are gaddr when the callee stores them
 * into guest memory or returns them.
 */
#ifndef GDL_GUEST_H
#define GDL_GUEST_H
#include <stdint.h>

typedef uint32_t gaddr; /* guest virtual address (KSEG0 0x80000000.. or KSEG1 alias) */

extern uint8_t *gdl_ram;

static inline void *gdl_host(gaddr a) { return gdl_ram + (a & 0x1FFFFFFFu); }
static inline gaddr gdl_guest(const void *p) { return (gaddr)((const uint8_t *)p - gdl_ram) | 0x80000000u; }

#define GPTR(T, a) ((T *)gdl_host(a))  /* guest address -> host pointer */
#define GVAR(T, a) (*(T *)gdl_host(a)) /* global variable at a fixed guest address */


/* ---- calling guest code that has no C version yet ----
 *
 * O32 as this executable uses it (FR=1: 32 separate 64-bit FP registers):
 *   - integer and pointer arguments: a0..a3, then 32-bit stack slots from sp+0x10
 *     (the caller always reserves sp+0..0x0F as home space for a0..a3);
 *   - if the FIRST argument is a float it travels in f12, and a second float
 *     argument directly after it in f14; any float argument after an integer
 *     or pointer argument travels as raw bits in the next integer register
 *     (a1..a3) or stack slot. Most game routines use 32-bit short double;
 *     newlib conversion routines also use true 64-bit double (for example
 *     0x801218B0). Use the original instructions to select the ABI and the
 *     d12/d14/d0 fields for verified 64-bit calls;
 *   - results: v0 is the low 32 bits of r2, v1 is the independent r3;
 *     v0_64 carries the full r2 value when the original uses a 64-bit integer return;
 *   - callee-saved: s0..s7, fp, f20..f31.
 * gdl_guest_call runs the original routine on the current memory image.  In
 * the verification harness it is the MIPS interpreter; in the port it will
 * dispatch to the recompiled function. */
/* Register state at the first instruction after a guest callback. */
typedef struct gdl_guest_call_state {
    uint64_t gpr[32], fpr[32], hi, lo;
    uint32_t return_pc;
} gdl_guest_call_state;
typedef struct gdl_guest_regs {
    uint32_t a[4];       /* a0..a3: legacy 32-bit arguments, sign-extended when the mask bit is clear */
    uint64_t a64[4];     /* exact 64-bit a0..a3 values selected by a64_mask */
    uint32_t a64_mask;   /* bit k selects a64[k]; unset bits retain the existing sign-extended a[k] ABI */
    uint32_t f12, f14;   /* raw single-precision bits */
    uint64_t d12, d14;   /* used instead of f12/f14 when use_double is set */
    int use_double;
    uint32_t stack[12];  /* argument words 5..16 (sp+0x10..); 12 since 2026-11-12 (camera_DxDyHorzoff_7028 passes
                          * 12 words to demo_record_80091adc, agent dc_camera) */
    uint32_t stack_words; /* inside a gdl_guest_frame: how many of stack[] the call passes (only those are
                           * written to the frame); without a frame the first six are always written below it,
                           * and stack_words of them when it is larger */
    uint32_t v0, v1, f0, f2;
    uint64_t d0;
    uint64_t v0_64;     /* full MIPS r2 result; never synthesized from v0/v1 */
    uint32_t use_callsite; /* opt in to exact raw JAL/JALR callback state */
    uint32_t callsite_pc;  /* raw return PC (JAL/JALR instruction PC+8) */
    uint32_t callsite_sp;  /* exact callback entry/return SP */
    uint64_t entry_r2;     /* full hidden r2 value at callback entry */
    uint32_t capture_a64; /* request post-call a0..a3 in a64[] for a subsequent guest call */
    uint64_t s0_64;     /* optional exact S0 seed/result across a raw callback */
    uint32_t use_s0_64; /* when set, gdl_guest_call seeds and captures full S0 */
    uint64_t s1_64;     /* optional exact S1 seed/result across a raw callback */
    uint32_t use_s1_64; /* when set, seed S1 and capture its actual returned value, including SW/LW normalization */
    uint64_t s2_64;     /* optional exact S2 seed/result across a raw callback */
    uint32_t use_s2_64; /* includes actual returned SW/LW word normalization */
    uint32_t f1;        /* actual low 32 bits of FPR1 after a normal callback return */
    uint64_t s3_64;     /* optional exact S3 seed/result across a raw callback */
    uint32_t use_s3_64; /* includes actual returned SW/LW word normalization */
    uint64_t s4_64;     /* optional exact S4 seed/result across a raw callback */
    uint32_t use_s4_64; /* includes actual returned SW/LW word normalization */
    uint64_t s5_64;     /* optional exact S5 seed/result across a raw callback */
    uint32_t use_s5_64; /* includes actual returned SW/LW word normalization */
    gdl_guest_call_state *return_state; /* optional exact register bank for immediate continuation */
    uint64_t entry_v1_64;
    uint32_t use_entry_v1;
    uint32_t preserve_fp_args; /* callback inherits live FPR12/FPR14 */
    /* Generic live-GPR lanes: bit k seeds GPR k with live_gpr[k] at callback
     * entry and captures GPR k into live_gpr[k] at return.  For caller-proven
     * live registers without a dedicated field (S6, S7, FP, GP, K0/K1, T*, AT,
     * V1...).  Refused: r0, r2, a0-a3, sp, ra, a lane already opted in through
     * use_s0_64..use_s5_64 or use_entry_v1, and any lane on a tail call. */
    uint32_t live_gpr_mask;
    uint64_t live_gpr[32];
} gdl_guest_regs;
uint32_t gdl_guest_load32_after_call(gaddr pc, uint64_t address, const gdl_guest_call_state *state);

void gdl_guest_call(gaddr fn, gdl_guest_regs *regs);
void gdl_guest_call_at(gaddr fn, gdl_guest_regs *regs, uint64_t entry_r2,
                       gaddr callsite_pc, gaddr callsite_sp);
/* Deliver an exact guest BREAK through the active guest exception path. The
 * supplied instruction word must be a BREAK encoding; gpr_mask declares the
 * live GPRs reconstructed by the decompiled caller before the terminal trap. */
__attribute__((noreturn)) void gdl_guest_break(gaddr guest_pc,
                                                uint32_t instruction_word,
                                                uint32_t gpr_mask,
                                                const uint64_t gpr[32]);
/* Terminal control transfer (2026-11-17): the original never returns because it jumps to a fixed
 * address outside the compared code (the reset entry 0x80010000, the boot ROM 0xBFC00000) or enters
 * an endless self-loop.  guest_pc is the jump target or the spin instruction; gpr_mask names the GPRs
 * whose values gpr[] gives at that point (SP and RA always).  The verifier compares them, CP0, FPRs and
 * all RAM against the original at the same PC; the port continues there (a spin spins). */
__attribute__((noreturn)) void gdl_guest_terminal_transfer(gaddr guest_pc, uint32_t gpr_mask,
                                                            const uint64_t gpr[32]);
/* Typed non-termination (2026-11-17, DV_TEST_WITH_NONTERMINATION): call at every arrival at a loop head of an
 * endless loop the original also has (the PCs the test declares).  gpr_mask/fpr_mask are the test masks; gpr[] and
 * fpr[] give the raw register lanes (fpr in the interpreter raw f[k] view) the original holds at that PC.  The
 * verifier detects the repeat of that state and ends the call.  Native port: a no-op, the loop just runs. */
void gdl_guest_loop_head(gaddr guest_pc, uint32_t gpr_mask, const uint64_t gpr[32], uint32_t fpr_mask, const uint64_t fpr[32]);
uint64_t gdl_guest_entry_r2(void);
/* Publish an actual post-call MIPS GPR to a function-scoped adapter capture. */
void gdl_guest_gpr_out_set(uint32_t reg, uint64_t value);
/* Guts Core cache adapters read the live entry GPRs and preserve the original
 * guest CACHE/SYNC instruction stream in verifier traces and native runtime. */
uint64_t gdl_guest_gpr_read64(uint32_t reg);

/* ---- callee-saved register width: the save-width accumulator (h_savewidth, 2026-11-18) ----
 * The original saves s0-s7/fp with SW and reloads them with LW, so a routine that runs such a save/restore returns
 * the register sign-extended from its low word instead of its full 64-bit entry value.  A function that reaches such
 * a routine on some paths only returns the register full on the other paths.  Decompiled C does not touch these
 * registers, so the set of registers that were word-restored is tracked here:
 *   gdl_guest_saved_word  registers (bits 16..23, 30) that a routine completed since the outermost decompiled function
 *                         was entered from guest code (the verifier's call of the function under test, a decompiled
 *                         callee entered by the interpreter, the native runtime's entry into C) word-restored.
 * Who sets bits:
 *   - the call bridge, for every guest child (gdl_guest_call / _call_at / _tailcall): the registers the raw child
 *     actually returned sign-extended on the path it ran; for a model, its DV_STUB_WORD_RESTORE mask;
 *   - each decompiled function, for its OWN SW/LW pairs: GDL_SAVED_OWN(MASK) as the first statement of its body
 *     (MASK = what the raw prologue saves with SW and the epilogue reloads with LW on every return path: the
 *     own_all column of own_flow.tsv, applied by saved_width_own.py); a save that only some return paths run
 *     is marked on those paths with gdl_guest_saved_mark(MASK).
 * Direct C-to-C calls need nothing else: the child's mark lands in the same set, and a caller that saves the
 * register itself marks it anyway.  When the outermost function returns, the verifier and the native runtime return
 * every register of the set sign-extended from its entry value and every other callee-saved register unchanged.
 * Sound because no routine of this executable saves an s-register with SD (scan of all 3109 functions, 2026-11-18):
 * a caller can never undo a child's sign extension, so the result is "sign-extended iff any routine on the path
 * word-restored it", whatever the order. */
#define GDL_SAVED_REGS 0x40FF0000u
extern uint32_t gdl_guest_saved_word;
static inline void gdl_guest_saved_mark(uint32_t mask) { gdl_guest_saved_word |= mask & GDL_SAVED_REGS; }
#define GDL_SAVED_OWN(MASK) gdl_guest_saved_mark(MASK)
/* The value a callee-saved register has now in the guest view, from its value at the outermost C entry. */
static inline uint64_t gdl_guest_saved_value(uint32_t reg, uint64_t entry)
{
    return reg < 32u && (gdl_guest_saved_word >> reg & 1u) ? (uint64_t)(int64_t)(int32_t)entry : entry;
}
/* Compatibility for tests that still declare these registers in DV_GPR_VOLATILE_OUT (the glide_saved_* and
 * saved_width_* helpers): publish the accumulated values of the registers in mask.  Not needed otherwise. */
static inline void gdl_guest_saved_publish(uint32_t mask)
{
    for (uint32_t k = 16u; k <= 30u; ++k)
        if ((mask & GDL_SAVED_REGS) >> k & 1u) gdl_guest_gpr_out_set(k, gdl_guest_saved_value(k, gdl_guest_gpr_read64(k)));
}
/* Read a 64-bit architectural FPR (FR0 requires an even register).
 * Word writes use the same MTC1 bank mapping as gdl_guest_fpr_write_u32. */
uint64_t gdl_guest_fpr_read64(uint32_t reg);
void gdl_guest_fpr_write32(uint32_t reg, uint32_t value);
void gdl_guest_fpr_out_set(uint32_t reg, uint64_t value);
void gdl_guest_cache_op(uint32_t op, uint32_t address, uint32_t guest_pc);
void gdl_guest_sync(uint32_t guest_pc);
/* Tail-jump in the live guest context, preserving SP/RA, CP0 and stack words. */
void gdl_guest_tailcall(gaddr fn, gdl_guest_regs *regs);

/* Native D39A4 adapter seeds the original 0x20 frame before C setup calls. */
void gdl_guest_ioasic24_begin_frame(void);
uint64_t gdl_guest_ioasic24_wait(uint32_t start_tick, uint32_t poll_enabled);

/* Yield at a guest interrupt wait. Runtime adapters must deliver guest progress
 * or report an unsupported wait before returning to the polling loop. */
void gdl_guest_idle(void);

/* Read or write a 32-bit MIPS CP0 register (index 0..31).  The linked guest
 * runtime supplies the current CPU state; the decomp verifier compares these
 * accesses against the interpreter's CP0 state. */
uint32_t gdl_guest_cp0_read32(uint32_t reg);
void gdl_guest_cp0_write32(uint32_t reg, uint32_t value);
void gdl_guest_tlb_probe(void);
int gdl_guest_tlb_read(void);

/* Write a live architectural MTC1 word using the active FR=0/FR=1 bank map.
 * The selected 32-bit lane is replaced; its paired/upper lane is preserved. */
void gdl_guest_fpr_write_u32(uint32_t reg, uint32_t value);
/* Apply a nontrapping guest CTC1 to FCR31 at its original instruction PC.
 * Trapping writes fail closed until the bridge exception-delay contract exists. */
void gdl_guest_fcr31_write32(uint32_t value, uint32_t guest_pc);
/* C.cond.fmt result: set FP condition code cc (0..7) to value (0/1). The FCC is separate from the FCR31 word
 * (CTC1 writes both; a compare writes only the FCC), as in the interpreter and the port context. */
void gdl_guest_fcc_write(uint32_t cc, uint32_t value);
/* CTC1 outside a delay slot, with declared precise trap outputs. */
void gdl_guest_fcr31_write_precise(uint32_t value, uint32_t guest_pc);
/* Read architectural FCR31, materializing its separately stored FCC bits. */
uint32_t gdl_guest_fcr31_read32(void);

/* ---- guest scratch memory ----
 *
 * Some original functions build a temporary in their own stack frame (a
 * matrix, a vertex, a small table) and pass its address to another routine.
 * As long as that routine is still guest code (gdl_guest_call), the temporary
 * must live in guest memory.  gdl_guest_alloca returns the guest address of
 * `size` bytes (16-byte aligned, contents undefined) taken from the guest
 * stack below the caller's frame; guest routines called afterwards run below
 * it.  Convert with GPTR to use it from C.
 *
 *     gaddr tmp = gdl_guest_alloca(sizeof(float) * 12);
 *     gdl_call_i4(FN_MAT_SOMETHING, tmp, gdl_guest(src), 0, 0);
 *     MatCopy3x4(GPTR(float, tmp), dst);
 *
 * Lifetime: the memory is released when the outermost decompiled function
 * (the one the harness or the port entered from guest code) returns; nothing
 * is freed explicitly.  A function that allocates inside a loop, or that is
 * itself called many times from C, brackets the use with
 * gdl_guest_stack_save / gdl_guest_stack_restore so that the stack does not
 * grow.  The content must not be expected to survive the function: like the
 * original's frame it is outside what the harness compares.  In the harness
 * about 10 KiB are available per case; a larger request aborts the candidate
 * and fails the case.  Once the callee is C too, replace the scratch block by
 * an ordinary local. */
gaddr gdl_guest_alloca(uint32_t size);
gaddr gdl_guest_stack_save(void);
void gdl_guest_stack_restore(gaddr mark);

/* ---- guest stack frame ----
 *
 * gdl_guest_alloca is enough while the address of a temporary only travels
 * down the call chain.  Some original functions leave the address of a
 * frame local in a game structure that outlives the call (the mesh context
 * at 0x80208770 keeps pointers into the frames of MBTraverseNodes and
 * MBDrawView), so those addresses are part of the compared memory.  Such a
 * function reproduces the original's frame:
 *
 *     gaddr frame = gdl_guest_frame(0x68);      // the original: addiu sp, sp, -0x68
 *     float *local_matrix = GPTR(float, frame + 0x28);   // the local the original keeps at sp+0x28
 *     ... guest routines called from here run with sp = frame, as in the original ...
 *     gdl_guest_frame_release();                // on every return path
 *
 * gdl_guest_frame(size) returns the guest stack pointer of the function after
 * its prologue: the stack pointer its caller had (for the outermost
 * decompiled function: the one guest code called it with) minus `size`,
 * which must be the original's frame size (a multiple of 8).  Until the
 * release, bridged guest calls run at exactly this stack pointer, decompiled
 * functions called from C take their own frame below it, and
 * gdl_guest_alloca allocates below it.  As in the original, the words at
 * frame+0x00..0x0F belong to the callee (home area of a0..a3) and stack
 * arguments are written at frame+0x10 on: set gdl_guest_regs.stack_words so
 * that a bridged call writes only the argument words it really passes.
 * Frames nest; every gdl_guest_frame needs its gdl_guest_frame_release. */
gaddr gdl_guest_frame(uint32_t size);
void gdl_guest_frame_release(void);
/* Checked guest-memory access used when readable C must preserve an original
 * MIPS address fault and its instruction PC. */
typedef struct {
    uint32_t gpr_mask;
    uint64_t gpr[32];
    uint32_t fpr_mask;
    uint64_t fpr[32];
} gdl_guest_fault_state;
/* For recovered LD/LW/SD/SW, with original PC and an optional branch-delay slot. */
uint64_t gdl_guest_bus_read_at(gaddr pc, unsigned delay_slot, gaddr address, unsigned width);
void gdl_guest_bus_write_at(gaddr pc, unsigned delay_slot, gaddr address, unsigned width, uint64_t value);
void gdl_guest_store8_checked(gaddr guest_pc, uint64_t guest_address, uint8_t value);
/* SW at guest_pc: an unaligned or unmapped address raises the original's typed address fault (AdES) */
void gdl_guest_store32_checked(gaddr guest_pc, uint64_t guest_address, uint32_t value);
uint8_t gdl_guest_load8_checked(gaddr guest_pc, uint64_t guest_address);
uint8_t gdl_guest_load8_checked_with_state(gaddr guest_pc, uint64_t guest_address,
                                           const gdl_guest_fault_state *fault_state);
uint32_t gdl_guest_load32_checked(gaddr guest_pc, uint64_t guest_address);
uint32_t gdl_guest_load32_checked_with_state(gaddr guest_pc, uint64_t guest_address,
                                             const gdl_guest_fault_state *fault_state);
uint64_t gdl_guest_gpr_read64(uint32_t reg);

static inline uint32_t gdl_fbits(float f) { uint32_t u; __builtin_memcpy(&u, &f, 4); return u; }
static inline float gdl_bits_float(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }

/* int f(int, int, int, int) */
static inline uint32_t gdl_call_i4(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    gdl_guest_regs r = { { a0, a1, a2, a3 } };
    gdl_guest_call(fn, &r);
    return r.v0;
}
/* float f(float) and float f(float, float) */
static inline float gdl_call_f1(gaddr fn, float x)
{
    gdl_guest_regs r = { { 0 } };
    r.f12 = gdl_fbits(x);
    gdl_guest_call(fn, &r);
    return gdl_bits_float(r.f0);
}
static inline float gdl_call_f2(gaddr fn, float x, float y)
{
    gdl_guest_regs r = { { 0 } };
    r.f12 = gdl_fbits(x);
    r.f14 = gdl_fbits(y);
    gdl_guest_call(fn, &r);
    return gdl_bits_float(r.f0);
}

#endif
