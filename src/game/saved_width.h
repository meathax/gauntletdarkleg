/* Callee-saved register width for the game code of modules boss_camera / boss_hud / charsel / enemy / enemy_update /
 * passport (the pattern of src/glide/glide_api.h, w15 save-width routing).
 *
 * MIPS code saves s0..s7 / fp with SW and restores them with LW: a routine that runs such a save returns the register
 * sign-extended from its low word, not its full 64-bit entry value.  A function that reaches such a child on only some
 * paths returns the register either as it came in or sign-extended.  Its test declares those registers in
 * DV_GPR_VOLATILE_OUT and the C publishes the value of the path it took:
 *   saved_width s; saved_width_begin(&s, MASK);   entry values of the registers in MASK
 *   saved_width_sext(&s, M);                       a child that saves and restores M ran (C child)
 *   saved_width_call(&s, fn, &regs);               a guest child: its real post-call registers
 *   saved_width_end(&s);                           on every return path */
#ifndef GAME_SAVED_WIDTH_H
#define GAME_SAVED_WIDTH_H
#include <stdint.h>
#include "gdl_guest.h"

#define SAVED_WIDTH_MASK 0x40FF0000u
typedef struct saved_width { uint64_t v[31]; uint32_t mask; } saved_width;

static inline void saved_width_begin(saved_width *s, uint32_t mask)
{
    s->mask = mask & SAVED_WIDTH_MASK;
}
/* a C child that saves and restores regs ran (its own GDL_SAVED_OWN marks this too) */
static inline void saved_width_sext(saved_width *s, uint32_t regs)
{
    gdl_guest_saved_mark(s->mask & regs);
}
/* a guest child: the bridge records what it word-restored */
static inline void saved_width_call(saved_width *s, gaddr fn, gdl_guest_regs *r)
{
    (void)s;
    gdl_guest_call(fn, r);
}
/* the declared volatile outputs: the accumulated values */
static inline void saved_width_end(const saved_width *s)
{
    gdl_guest_saved_publish(s->mask);
}
#endif
