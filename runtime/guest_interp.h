/*
 * Exact fallback interpreter for guest code that has no translated chunk.
 *
 * The game builds a few instructions at run time and calls them (its FP-trap
 * emulator evaluates a branch whose delay slot trapped by running a six-word
 * thunk it copies to its stack, see docs/soak_coverage.md Round 3 finding 6).
 * A static translation has nothing at such an address. gdl_dispatch calls
 * gdl_guest_interpret for an untranslated PC in RAM; it executes exactly one
 * unit (one instruction, or a branch with its delay slot) through the same
 * per-instruction hook and helpers the translator emits, leaves ctx->pc at
 * the next instruction and returns to the dispatcher, which continues in
 * translated code as soon as the PC reaches it again.
 *
 * Exactness: every instruction is accepted by gdl_step (instruction count,
 * MAME-interpreter cost, Count/Compare, interrupts, slice/budget stops, live
 * code-word check), and its effect is the C expression the translator emits
 * for that encoding (third_party/N64Recomp/src/vegas_codegen.h and
 * cgenerator.cpp), with the same memory, CP0, FPU and exception helpers.
 * Between two units the dispatcher retires the pending instruction exactly as
 * it does between two translated chunks; guest_interpret_run instead leaves it
 * to the next unit's hook while the PC stays in untranslated code.
 *
 * GDL_STOP_ON_UNTRANSLATED=1 restores the old missing_translation stop.
 */
#ifndef GDL_GUEST_INTERP_H
#define GDL_GUEST_INTERP_H
#include "recomp.h"

namespace gdl {
class Machine;
/* True when pc is a KSEG0/KSEG1 address of a complete word in guest RAM and
 * the fallback is enabled. */
bool guest_interp_eligible(const Machine &m, uint32_t pc);
/* Execute one unit at ctx->pc == pc (see above). May throw like translated
 * code (guest exceptions, Stop). */
void guest_interpret(uint8_t *rdram, recomp_context *ctx, uint32_t pc);
/* guest_interpret from pc, then unit after unit for as long as gdl_dispatch
 * would only hand the next PC back to the interpreter (no translated chunk, no
 * pc_hook, aligned eligible RAM, not inside a delay slot). The instruction
 * left pending between two units is retired by the next unit's own hook, as
 * between two translated instructions. Same guest state as the dispatcher's
 * one-unit round trips; returns with ctx->pc at the next PC. */
void guest_interpret_run(uint8_t *rdram, recomp_context *ctx, uint32_t pc);
/* Counters for diagnostics and tests. */
struct GuestInterpStats { uint64_t instructions, units, entries, distinct; };
GuestInterpStats guest_interp_stats();
}
#endif
