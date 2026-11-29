/* Callee-saved register width across the QIO layer (module qio; pattern of src/glide/glide_api.h and the mb_sx
 * accumulator, save-width routing 2026-11-17).
 *
 * MIPS code saves s0..s7 / fp with SW and restores them with LW: a routine that runs such a save returns the register
 * sign-extended from its low word.  A QIO routine that reaches such a child on some paths only (the free-list refill,
 * the device lookup, the driver operation, the completion wait, ...) returns those registers either as they came in or
 * sign-extended.  qio_sx collects the registers that were saved and restored as words since the routine began:
 *   - a C child that saves registers on every path ORs them in on entry (qio_sx_saves);
 *   - a guest child (qio_call4 / qio_guest_call) is run with its real s-register lanes and every lane it returned
 *     changed (only a word restore can change it) is ORed in;
 *   - a routine that publishes per path brackets its body with qio_sx_begin / qio_sx_end: end publishes the
 *     registers of its DV_GPR_VOLATILE_OUT mask (sign-extended when collected, else as they came in), adds its own
 *     prologue saves and hands the collection on to its caller.
 * Nesting is safe: gdl_guest_gpr_read64 gives the routine's entry value and sign extension is idempotent. */
#ifndef GDL_FSYS_QIO_SX_H
#define GDL_FSYS_QIO_SX_H
#include <stdint.h>
#include "gdl_guest.h"

#define QIO_SX_REGS 0x40FF0000u   /* s0..s7, fp */
#define qio_sx gdl_guest_saved_word   /* the save-width accumulator (gdl_guest.h) */

static inline uint64_t qio_sx_word(uint64_t v) { return (uint64_t)(int64_t)(int32_t)v; }
/* the value register k holds now in the routine that is collecting */
static inline uint64_t qio_sx_value(uint32_t k)
{
    uint64_t v = gdl_guest_gpr_read64(k);
    return (qio_sx >> k & 1u) ? qio_sx_word(v) : v;
}
static inline void qio_sx_saves(uint32_t regs) { qio_sx |= regs & QIO_SX_REGS; }
static inline uint32_t qio_sx_begin(void)
{
    uint32_t outer = qio_sx;
    qio_sx = 0;
    return outer;
}
/* own = the routine's prologue SW/LW saves (its DV_GPR_WORD_RESTORE mask); the other s-registers are published */
static inline void qio_sx_end(uint32_t outer, uint32_t own)
{
    for (uint32_t k = 16u; k <= 30u; ++k)
        if ((QIO_SX_REGS & ~own) >> k & 1u)
            gdl_guest_gpr_out_set(k, qio_sx_value(k));
    qio_sx |= own | outer;
}
/* a guest routine: its real post-call s-registers */
static inline void qio_guest_call(gaddr fn, gdl_guest_regs *r)
{
    uint64_t before[31];
    r->live_gpr_mask |= QIO_SX_REGS;
    for (uint32_t k = 16u; k <= 30u; ++k)
        if (QIO_SX_REGS >> k & 1u)
            r->live_gpr[k] = before[k] = qio_sx_value(k);
    gdl_guest_call(fn, r);
    for (uint32_t k = 16u; k <= 30u; ++k)
        if ((QIO_SX_REGS >> k & 1u) && r->live_gpr[k] != before[k])
            qio_sx |= 1u << k;
}
static inline uint32_t qio_call4(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    gdl_guest_regs r = { { a0, a1, a2, a3 } };
    qio_guest_call(fn, &r);
    return r.v0;
}
#endif
