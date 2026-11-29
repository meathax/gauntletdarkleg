/* Random-number helpers of game logic.  The generator itself (GameRandom,
 * 0x800CD6E8, a 31-bit multiplicative generator with its state at
 * 0x8020DFD4) belongs to the runtime library and is called as original
 * code. */
#include "gdl_fp.h"
#include "gdl_math.h"
#include "math/gdl_fpx.h"

#define FN_RANDOM_SEED 0x800CD6D8u /* void (int seed): state = seed - 1 */
#define FN_GAME_RANDOM 0x800CD6E8u /* int (void): next value, 0 .. 0x7FFFFFFF */

/* 0x800C7DD0 */
void RandSeed(int32_t seed)
{
    gdl_call_i4(FN_RANDOM_SEED, (uint32_t)seed, 0, 0, 0);
}

/* 0x800C7DEC  Uniform float in [0, range]: the low 15 bits of the next
 * random value, scaled.  The raw value is kept in G_LAST_RANDOM. */
float RandFloat(float range)
{
    FX_DECL(fx);
    uint32_t r = gdl_call_i4(FN_GAME_RANDOM, 0, 0, 0, 0);
    float f = FX_CVT_S_W(fx, 0x800C7E08u, (int32_t)(r & 0x7FFF));
    f = FX_MUL(fx, 0x800C7E0Cu, f, range);
    f = FX_DIV(fx, 0x800C7E1Cu, f, 32767.0f);
    GVAR(uint32_t, G_LAST_RANDOM) = r;
    FX_RETURN(fx, f);
}

/* 0x800C7E38  Random integer in [0, n): the next random value modulo n.
 * n == 0: the original's divide is followed by its compiler check, BREAK 7 at 0x800C7E60 (the guest BREAK exception,
 * gdl_guest_break, with the live registers and the frame of the original: s0 and ra saved at +0x10 / +0x14).  The
 * second check, BREAK 6 for INT_MIN / -1, cannot fire: the random value is never negative.  (n == -1 is spelled out
 * because the host remainder is undefined for INT_MIN; the original gives 0 too.) */
#define RANDINT_BREAK_PC 0x800C7E60u
#define RANDINT_BREAK_GPRS ((1u << 2) | (1u << 3) | (1u << 16) | (1u << 29) | (1u << 31)) /* v0 v1 s0 sp ra */
int32_t RandInt(int32_t n)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x18u); /* addiu sp, sp, -0x18 */
    const uint64_t a0 = gdl_guest_gpr_read64(4u);
    int32_t r;

    GVAR(uint32_t, frame + 0x10u) = (uint32_t)gdl_guest_gpr_read64(16u); /* sw s0, 0x10(sp) */
    GVAR(uint32_t, frame + 0x14u) = (uint32_t)gdl_guest_gpr_read64(31u); /* sw ra, 0x14(sp) */
    r = (int32_t)gdl_call_i4(FN_GAME_RANDOM, (uint32_t)n, 0, 0, 0);    /* a0 still holds n at the call */
    GVAR(int32_t, G_LAST_RANDOM) = r;
    if (n == 0) {
        uint64_t live[32] = { 0 };
        live[2] = (uint64_t)(int64_t)(int32_t)0x80220000u; /* v0: lui of G_LAST_RANDOM's page */
        live[3] = (uint64_t)(int64_t)r;                   /* v1: the random value */
        live[16] = a0;                                     /* s0: move s0, a0 (n) */
        live[29] = (uint64_t)(int64_t)(int32_t)frame;      /* sp */
        live[31] = (uint64_t)(int64_t)(int32_t)0x800C7E4Cu; /* ra: return PC of the JAL to GameRandom */
        gdl_guest_break(RANDINT_BREAK_PC, 0x0007000Du, RANDINT_BREAK_GPRS, live);
    }
    gdl_guest_frame_release();
    if (n == -1)
        return 0;
    return r % n;
}
