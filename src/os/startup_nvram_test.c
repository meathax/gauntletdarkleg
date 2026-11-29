#include "os/startup_cp0.h"
#include "engine/gdl_engine.h"
#include "gdl_guest.h"

/* 0x80011CB4: power-on NVRAM test over 0xA4600000..0xA4607FEC (the last bytes
 * above it hold the RTC).  Every store is preceded by a watchdog write
 * (0xA4206000).  Passes, numbered in T2 so a failure reports the pass:
 *   0  walking one bit in the first byte
 *   1  fill 0xFF, read back
 *   2  fill with the low address byte (0,1,2,...), read back from the top
 *   4  per byte, flip each bit in turn together with the complement in the
 *      next byte, check, and flip both back
 *   5  read the address pattern again (pass 4 must have restored it)
 *   6  clear to 0, read back
 * Returns 0 when all pass, 1 at the first mismatch.  A boot-time leaf: it
 * returns through T3 (the caller's RA) and uses S0..S4, T0, T7 and AT as
 * scratch without saving them; those registers are left as the raw code leaves
 * them. */

#define NV_LO    0xA4600000u
#define NV_LAST  0xA4607FECu
#define NV_WATCH 0xA4206000u

typedef struct nv_regs {
    uint64_t at, s0, s1, s2, s3, s4, t0, t2, t3, t4, t5, t7;
} nv_regs;

static uint64_t nv_sx(uint32_t x) { return (uint64_t)(int64_t)(int32_t)x; }
static void nv_watch(void) { gdl_hw_write32(NV_WATCH, 0u); }
static uint64_t nv_lbu(uint64_t a) { return gdl_hw_read8((gaddr)(uint32_t)a); }
static void nv_sb(uint64_t a, uint64_t v) { gdl_hw_write8((gaddr)(uint32_t)a, (uint8_t)v); }
static int nv_slt(uint64_t a, uint64_t b) { return (int64_t)a < (int64_t)b; }

static uint64_t nv_finish(const nv_regs *r, uint64_t result)
{
    gdl_guest_gpr_out_set(1u, r->at);
    gdl_guest_gpr_out_set(8u, r->t0);
    gdl_guest_gpr_out_set(10u, r->t2);
    gdl_guest_gpr_out_set(11u, r->t3);
    gdl_guest_gpr_out_set(12u, r->t4);
    gdl_guest_gpr_out_set(13u, r->t5);
    gdl_guest_gpr_out_set(15u, r->t7);
    gdl_guest_gpr_out_set(16u, r->s0);
    gdl_guest_gpr_out_set(17u, r->s1);
    gdl_guest_gpr_out_set(18u, r->s2);
    gdl_guest_gpr_out_set(19u, r->s3);
    gdl_guest_gpr_out_set(20u, r->s4);
    return result;
}

uint64_t startup_nvram_test(void)
{
    nv_regs r;
    r.at = gdl_guest_gpr_read64(1u);
    r.s0 = gdl_guest_gpr_read64(16u); r.s1 = gdl_guest_gpr_read64(17u);
    r.s2 = gdl_guest_gpr_read64(18u); r.s3 = gdl_guest_gpr_read64(19u);
    r.t0 = gdl_guest_gpr_read64(8u);  r.t7 = gdl_guest_gpr_read64(15u);
    r.t3 = gdl_guest_gpr_read64(31u);
    r.t4 = nv_sx(NV_LO);
    r.t5 = nv_sx(NV_LAST);
    r.s4 = nv_sx(NV_WATCH);

    /* pass 0: walking one in the first byte */
    r.t2 = 0u;
    r.s0 = 1u;
    r.s1 = r.t4;
    do {
        nv_watch();
        nv_sb(r.s1, r.s0);
        r.s2 = nv_lbu(r.s1);
        if (r.s2 != r.s0) return nv_finish(&r, 1u);
        r.s0 = (r.s0 << 1) & 0xFFu;
    } while (r.s0 != 0u);

    /* pass 1: fill 0xFF and verify */
    r.t2 = 1u;
    r.s0 = 0xFFu;
    r.s1 = r.t4;
    nv_watch();
    do {
        nv_sb(r.s1, r.s0);
        r.s1 = nv_sx((uint32_t)r.s1 + 1u);
        r.at = (uint64_t)nv_slt(r.s1, r.t5);
        nv_watch();
    } while (r.at != 0u);
    nv_sb(r.s1, r.s0);
    r.s1 = r.t4;
    r.s2 = nv_lbu(r.s1);
    for (;;) {
        const int bad = r.s2 != r.s0;
        r.s1 = nv_sx((uint32_t)r.s1 + 1u);
        if (bad) return nv_finish(&r, 1u);
        r.at = (uint64_t)nv_slt(r.s1, r.t5);
        r.s2 = nv_lbu(r.s1);
        if (r.at == 0u) break;
    }
    if (r.s2 != r.s0) return nv_finish(&r, 1u);

    /* pass 2: address pattern, verified downwards */
    r.t2 = 2u;
    r.s1 = r.t4;
    r.s0 = 0u;
    nv_watch();
    do {
        nv_sb(r.s1, r.s0);
        r.s0 = nv_sx((uint32_t)r.s0 + 1u);
        r.s1 = nv_sx((uint32_t)r.s1 + 1u);
        r.at = (uint64_t)nv_slt(r.s1, r.t5);
        nv_watch();
    } while (r.at != 0u);
    nv_sb(r.s1, r.s0);
    r.s2 = nv_lbu(r.s1);
    for (;;) {
        r.s0 &= 0xFFu;
        if (r.s2 != r.s0) return nv_finish(&r, 1u);
        r.s1 = nv_sx((uint32_t)r.s1 - 1u);
        r.s0 = nv_sx((uint32_t)r.s0 - 1u);
        r.at = (uint64_t)nv_slt(r.t4, r.s1);
        r.s2 = nv_lbu(r.s1);
        if (r.at == 0u) break;
    }
    if (r.s2 != r.s0) return nv_finish(&r, 1u);

    /* pass 4: each bit of each byte, with the complement in the next byte */
    r.t2 = 4u;
    r.s1 = r.t4;
    r.s3 = 1u;
    for (;;) {
        do {
            r.s0 = nv_lbu(r.s1) ^ r.s3;
            nv_watch();
            nv_sb(r.s1, r.s0);
            r.t7 = r.s0 ^ 0xFFu;
            r.t0 = nv_lbu(r.s1 + 1u) ^ r.t7;
            nv_watch();
            nv_sb(r.s1 + 1u, r.t0);
            r.s2 = nv_lbu(r.s1);
            if (r.s0 != r.s2) return nv_finish(&r, 1u);
            r.s0 ^= r.s3;
            nv_watch();
            nv_sb(r.s1, r.s0);
            r.t0 ^= r.t7;
            r.s3 <<= 1;                  /* DSLL */
            nv_watch();
            nv_sb(r.s1 + 1u, r.t0);
            r.s3 &= 0xFFu;
        } while (r.s3 != 0u);
        r.s1 = nv_sx((uint32_t)r.s1 + 1u);
        r.at = (uint64_t)nv_slt(r.s1, r.t5);
        r.s3 = 1u;
        if (r.at == 0u) break;
    }

    /* pass 5: the address pattern is back */
    r.t2 = 5u;
    r.s0 = 0u;
    r.s1 = r.t4;
    r.s2 = nv_lbu(r.s1);
    for (;;) {
        r.s0 &= 0xFFu;
        if (r.s2 != r.s0) return nv_finish(&r, 1u);
        r.s0 = nv_sx((uint32_t)r.s0 + 1u);
        r.s1 = nv_sx((uint32_t)r.s1 + 1u);
        r.at = (uint64_t)nv_slt(r.s1, r.t5);
        r.s2 = nv_lbu(r.s1);
        if (r.at == 0u) break;
    }
    r.s0 &= 0xFFu;
    if (r.s2 != r.s0) return nv_finish(&r, 1u);

    /* pass 6: clear and verify */
    r.t2 = 6u;
    r.s1 = r.t4;
    r.s0 = 0u;
    nv_watch();
    do {
        nv_sb(r.s1, r.s0);
        r.s1 = nv_sx((uint32_t)r.s1 + 1u);
        r.at = (uint64_t)nv_slt(r.s1, r.t5);
        nv_watch();
    } while (r.at != 0u);
    nv_sb(r.s1, r.s0);
    r.s1 = r.t4;
    r.s0 = 0u;
    r.s2 = nv_lbu(r.s1);
    for (;;) {
        if (r.s0 != r.s2) return nv_finish(&r, 1u);
        r.s1 = nv_sx((uint32_t)r.s1 + 1u);
        r.at = (uint64_t)nv_slt(r.s1, r.t5);
        r.s2 = nv_lbu(r.s1);
        if (r.at == 0u) break;
    }
    if (r.s0 != r.s2) return nv_finish(&r, 1u);
    return nv_finish(&r, 0u);
}
