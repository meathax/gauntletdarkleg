#include "fsys/fsys.h"
#include <stdint.h>

#define ED610_FN_FD2FILE 0x800E7FFCu
#define ED610_FN_CALLOC  0x80117C38u
#define ED610_FN_QIO     0x800E99DCu
#define ED610_FN_EEPROM  0x800EBE4Cu
#define ED610_FN_READ    0x800EC0ACu
#define ED610_FN_REUSE   0x800ED36Cu
#define ED610_FN_STATS   0x800ED5A8u
#define ED610_FN_REALLOC 0x800CE140u
#define ED610_FN_FREE    0x800CE160u
#define ED610_FN_LOAD    0x800ED1A8u
#define ED610_FN_UNQUEUE 0x800E9AECu
#define ED610_FN_COMPLETE 0x800E7E14u

static uint32_t ed610_call1(gaddr fn, uint32_t a0)
{
    return gdl_call_i4(fn, a0, 0, 0, 0);
}

static uint32_t ed610_call2(gaddr fn, uint32_t a0, uint32_t a1)
{
    return gdl_call_i4(fn, a0, a1, 0, 0);
}

/* These raw call sites branch on the complete 64-bit MIPS r2 value. */
static uint64_t ed610_call64(gaddr fn, uint32_t a0, uint32_t a1,
                             uint32_t a2, uint32_t a3)
{
    gdl_guest_regs regs = { { a0, a1, a2, a3 } };
    gdl_guest_call(fn, &regs);
    return regs.v0_64;
}

static uint32_t ed610_asr(uint32_t value, unsigned amount)
{
    if ((value & 0x80000000u) == 0)
        return value >> amount;
    return (value >> amount) | (0xFFFFFFFFu << (32u - amount));
}

static uint32_t ed610_mullo_signed(uint32_t left, uint32_t right)
{
    int64_t product = (int64_t)(int32_t)left * (int64_t)(int32_t)right;
    return (uint32_t)product;
}

static uint32_t ed610_mulhi_unsigned(uint32_t left, uint32_t right)
{
    return (uint32_t)(((uint64_t)left * right) >> 32);
}

/*
 * 0x800ED610 is the asynchronous FSYS state-machine callback.  Its only
 * public argument is the context pointer in a0; the other argument registers
 * are not consumed.  The dispatch values and memory updates below follow the
 * raw switch at 0x8014D0C0 and preserve the callback/queue call boundaries.
 */
void fsys_800ed610(gaddr context)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    uint32_t s0 = context, s3 = context, s5 = context;
    uint32_t s1 = 0, s2 = 0, s4 = 0, s6, s7 = 0x80000000u, fp = 5u;
    uint32_t v0 = 0, v1 = 0, a0 = 0, a1 = 0, a2 = 0, a3 = 0;
    uint32_t t0 = 0, t1 = 0, t2 = 0, t3 = 0;
    uint32_t product;

    /* ED610 reserves 0x38 bytes; bridged calls use entry_sp-0x38. */
    gdl_guest_frame(0x38u);

    /* Raw ED644 calls qio_fd2file for the descriptor stored at context+E0. */
    (void)ed610_call1(ED610_FN_FD2FILE, FSYS_W32(s5 + 0xE0u));
    product = (s5 - 0x80213A00u) * 0x61F2A4BBu;
    s6 = ed610_asr(product, 3u);

state_dispatch: /* ED678: callback state, with 11 raw jump-table entries. */
    v0 = FSYS_W32(s0 + 0xE8u);
    if (v0 >= 11u)
        goto invalid_state;
    switch (v0) {
    case 0u: goto state0;
    case 1u: goto state1;
    case 2u: goto state2;
    case 3u: goto state3;
    case 4u: goto state4;
    case 5u: goto state5;
    case 6u: goto state6;
    case 7u: goto state7;
    case 8u: goto state8;
    case 9u: goto state9;
    default: goto state10;
    }

invalid_state: /* ED6A4: reject state>=11 through the normal completion path. */
    s5 = FSYS_W32(s3 + 0xC4u);
    v0 = 0x0801u;
    FSYS_W32(s0 + 0xE8u) = 0;
    FSYS_W32(s5 + 0x14u) = v0;
    FSYS_W32(s0 + 0xE4u) = v0;
    goto complete_invalid_state;

state0: /* ED6C4: allocate the first 0x200-byte transfer buffer and queue it. */
    if (FSYS_W32(s0 + 0x10Cu) == 0u) {
        uint64_t alloc_r2;
        FSYS_W32(s0 + 0x110u) = 0x200u;
        alloc_r2 = ed610_call64(ED610_FN_CALLOC, FSYS_W32(0x8021D2ACu),
                                1u, 0x200u, 0u);
        v0 = (uint32_t)alloc_r2;
        if (alloc_r2 == 0u) {
            v0 = 0x0803u;
            goto error_status;
        }
        FSYS_W32(s0 + 0x10Cu) = v0;
    }

    a2 = 0xFF000FFFu;
    a0 = s0 + 0xD4u;
    v1 = FSYS_W32(s0 + 0x120u);
    v0 = s0 + 0x124u;
    FSYS_W32(s0 + 0x11Cu) = v0;
    v0 = FSYS_W32(s0 + 0xF8u);
    a1 = 0x800ED610u;
    FSYS_W32(s0 + 0xECu) = 0;
    FSYS_W32(s0 + 0xE4u) = 0;
    FSYS_W32(s0 + 0x100u) = 0;
    FSYS_W32(s0 + 0x124u) = 0;
    v1 = (v1 & a2) | 0x1000u;
    FSYS_W32(s0 + 0x128u) = v0;
    FSYS_W32(s0 + 0x120u) = v1;
    t3 = 0x200u;
    FSYS_W32(s3 + 0x80u) = s0 + 0x11Cu;
    FSYS_W32(s3 + 0x9Cu) = t3;
    v0 = FSYS_W32(s0 + 0x10Cu);
    FSYS_W32(s3 + 0xBCu) = a1;
    FSYS_W32(s3 + 0x90u) = v0;
    v0 = s0 + 0x12Cu;
    FSYS_W32(v0 + 8u) = a1;
    FSYS_W32(v0 + 0xCu) = s5;
    FSYS_W32(v0 + 4u) = 0;
    FSYS_W32(s0 + 0x12Cu) = 0;
    t0 = 1u;
    FSYS_W32(s0 + 0x12Cu) = 0;
    FSYS_W32(s0 + 0xE8u) = t0;
    FSYS_W32(s0 + 0x380u) = 0;
    FSYS_W32(s0 + 0x384u) = 4u;
    {
        uint64_t qio_r2 = ed610_call64(ED610_FN_QIO, a0, a1, s5, 0u);
        if (qio_r2 == 0u)
            goto return_now;
        v0 = (uint32_t)qio_r2;
        goto error_status;
    }

state1: /* ED79C: schedule the next 0x200-byte read using the current count. */
    v1 = FSYS_W32(s0 + 0xFCu);
    v0 = FSYS_W32(s0 + 0xECu);
    product = ed610_mullo_signed(v1, v0);
    v1 = ed610_mulhi_unsigned(product, 0xAAAAAAABu);
    FSYS_W32(s3 + 0x9Cu) = 0x200u;
    v0 = ed610_mulhi_unsigned(product, 0xAAAAAAABu) >> 1;
    v0 = (v0 & 0xFFFFFF00u) + 1u;
    FSYS_W32(s3 + 0x8Cu) = v0;
    v0 = FSYS_W32(s0 + 0x10Cu);
    FSYS_W32(s3 + 0x90u) = v0;
    goto retry_read;

state3: /* ED7EC: same sector calculation after the first retry window. */
    v0 = FSYS_W32(s0 + 0xECu) - 3u;
    v1 = FSYS_W32(s0 + 0xF8u);
    product = ed610_mullo_signed(v1, v0);
    v1 = ed610_mulhi_unsigned(product, 0xAAAAAAABu);
    FSYS_W32(s3 + 0x9Cu) = 0x200u;
    v0 = ed610_mulhi_unsigned(product, 0xAAAAAAABu) >> 1;
    v0 = (v0 & 0xFFFFFF00u) + 1u;
    FSYS_W32(s3 + 0x8Cu) = v0;
    v0 = FSYS_W32(s0 + 0x10Cu);
    FSYS_W32(s3 + 0x90u) = v0;
    goto retry_read;
retry_read: /* ED7E4: retry reads return to the checksum state (state 2). */
    FSYS_W32(s0 + 0xE8u) = 2u;
    (void)ed610_call1(ED610_FN_READ, s5);
    goto return_now;

state2: /* ED840: recognize the transfer marker or advance the retry state. */
    s1 = FSYS_W32(s0 + 0x10Cu);
    a0 = 0;
    a1 = 0x7Fu;
    a2 = s1;
    do {
        v0 = FSYS_W32(a2);
        a2 += 4u;
        a1 -= 1u;
        a0 = a0 + v0;
    } while ((int32_t)a1 >= 0);
    if (a0 == 0u && (FSYS_W32(s5 + 0x14u) & 0xFFu) == 0u &&
        FSYS_W32(s1) == 0xFEEDF00Du) {
        if ((int32_t)FSYS_W32(s0 + 0xECu) > 0)
            (void)ed610_call1(ED610_FN_EEPROM, 0x49u);
        t2 = FSYS_W32(s1 + 0x44u);
        t3 = FSYS_W32(s1 + 0x48u);
        t0 = FSYS_W32(s1 + 0x4Cu);
        FSYS_W32(s0 + 0x36Cu) = t2;
        FSYS_W32(s0 + 0x370u) = t3;
        FSYS_W32(s0 + 0x374u) = t0;
        v0 = FSYS_W32(s1 + 0x5Cu);
        if (v0 != 0u)
            FSYS_W32(s0 + 0xF8u) = v0;
        FSYS_W32(s0 + 0xECu) = 0;
        FSYS_W32(s0 + 0xE8u) = fp;
        goto state_dispatch;
    }
    v0 = FSYS_W32(s0 + 0xECu);
    v1 = v0 + 1u;
    FSYS_W32(s0 + 0xECu) = v1;
    if ((int32_t)v1 < 3) {
        FSYS_W32(s0 + 0xE8u) = 1u;
        goto state_dispatch;
    }
    if ((int32_t)v1 < 6) {
        FSYS_W32(s0 + 0xE8u) = 3u;
        goto state_dispatch;
    }
    FSYS_W32(s0 + 0xE8u) = 4u;
    goto state_dispatch;

state4: /* ED920: report the state-4 timeout/error. */
    v0 = 0x0805u;
    goto error_status;

state5: /* ED950: validate the three sectors or schedule the next one. */
    v0 = FSYS_W32(s0 + 0x100u);
    a2 = s0 + 0x36Cu;
    if (v0 != 0u) {
        if ((int32_t)v0 >= (int32_t)FSYS_W32(s0 + 0x390u))
            goto free_final_buffer;
        a2 = FSYS_W32(s0 + 0x37Cu) + v0 * 12u;
    }
    if (FSYS_W32(s0 + 0xECu) != 0u)
        goto schedule_sector;
    a0 = 0;
    a3 = 0;
    a1 = a2;
    do {
        v1 = FSYS_W32(a1);
        if (v1 == 0u) {
            v1 = a0 == 0u ? 0x80000001u : 0x80000000u;
            a3 += 1u;
        } else if ((v1 & s7) != 0u) {
            a3 += 1u;
        } else if (v1 >= FSYS_W32(s0 + 0xF8u)) {
            v1 = a0 == 0u ? 0x80000001u : 0x80000000u;
            a3 += 1u;
        }
        if (a3 != 0u)
            FSYS_W32(a1) = v1;
        a0 += 1u;
        a1 += 4u;
    } while (a0 < 3u);
    if (a3 >= 3u) {
        v0 = FSYS_W32(s0 + 0x100u);
        if ((int32_t)v0 >= 3)
            goto advance_index;
        if (v0 == 0u) {
            v0 = 0x0806u;
            goto error_status;
        }
        if (v0 != 1u) {
            v0 = 0x080Au;
            goto error_status;
        }
        v0 = 0x0808u;
        goto error_status;
    }

schedule_sector:
    v1 = FSYS_W32(s0 + 0xECu);
    if (v1 >= 3u) {
        v0 = 0x080Du;
        goto error_status;
    }
    v0 = FSYS_W32(a2 + v1 * 4u);
    FSYS_W32(s3 + 0x8Cu) = v0;
    v0 = v1 + 1u;
    FSYS_W32(s0 + 0xECu) = v0;
    FSYS_W32(s3 + 0x80u) = s0 + 0x11Cu;
    FSYS_W32(s3 + 0x9Cu) = 0x200u;
    FSYS_W32(s3 + 0x90u) = FSYS_W32(s0 + 0x10Cu);
    goto sector_read;
sector_read: /* EDA74: the three-sector scan resumes at state 6. */
    FSYS_W32(s0 + 0xE8u) = 6u;
    (void)ed610_call1(ED610_FN_READ, s5);
    goto return_now;

state6: /* EDA90: process the loaded header and update the volume table. */
    s4 = FSYS_W32(s0 + 0x10Cu);
    a1 = 0xC0EDBABEu;
    a0 = 0xF00DFACEu;
    v0 = FSYS_W32(s0 + 0x100u);
    /* EDAB4 is the delay slot of the status branch: movz a1,a0,v1. */
    if (v0 == 0u)
        a1 = a0;
    if ((FSYS_W32(s5 + 0x14u) & 0xFFu) != 0u)
        goto reset_to_state5;
    if (FSYS_W32(s4) != a1)
        goto reset_to_state5;
    if ((int32_t)FSYS_W32(s0 + 0xECu) >= 2)
        (void)ed610_call1(ED610_FN_EEPROM, 0x49u);
    v0 = FSYS_W32(s0 + 0x100u);
    if (v0 == 1u) {
        FSYS_W32(s0 + 0xECu) = 0;
        v0 += 1u;
        FSYS_W32(s0 + 0x100u) = v0;
        goto reset_to_state5;
    }
    if (v0 == 0u) {
        v1 = FSYS_W32(s4 + 4u);
        t1 = ed610_mulhi_unsigned(v1, 0xAAAAAAABu);
        v1 = t1 >> 3;
        a2 = ((v1 << 1) + v1) << 2;
        a2 = (a2 + 0x1FFu) & 0xFE00u;
        FSYS_W32(s0 + 0x390u) = v1;
        FSYS_W32(s0 + 0x394u) = v1;
        uint64_t alloc_r2 = ed610_call64(ED610_FN_CALLOC,
                                         FSYS_W32(0x8021D2ACu), 1u, a2, 0u);
        v0 = (uint32_t)alloc_r2;
        FSYS_W32(s0 + 0x394u) = v1;
        FSYS_W32(s0 + 0x37Cu) = v0; /* EDB2C branch delay slot stores the result. */
        if (alloc_r2 == 0u) {
            v0 = 0x0803u;
            goto error_status;
        }
        FSYS_W32(s0 + 0x108u) = v0;
    }

    v0 = (s6 * 201u) * 8u;
    v1 = 0x80213EB0u + v0;
    s1 = v1;
    s2 = 0xFEFFFFFFu;
    v1 = FSYS_W32(s4 + 4u) + 0x1FFu;
    v1 &= 0xFE00u;
    FSYS_W32(s0 + 0x104u) = v1;
    v0 = FSYS_W32(s1 + 0x20u) & s2;
    v1 = FSYS_W32(s0 + 0x100u);
    FSYS_W32(s1 + 0x204u) = v1;
    FSYS_W32(s1 + 0x20u) = v0;
    a1 = FSYS_W32(s0 + 0x100u);
    {
        uint64_t reuse_r2 = ed610_call64(ED610_FN_REUSE, s0, a1, s1, s4);
        v0 = (uint32_t)reuse_r2;
        if (reuse_r2 != 0u) {
            FSYS_W32(s0 + 0xE4u) = v0;
            v0 = FSYS_W32(s1 + 0x20u) & s2;
            FSYS_W32(s1 + 0x20u) = v0;
            goto error_cleanup_published;
        }
    }
    v0 = ed610_call1(ED610_FN_STATS, s1);
    v1 = FSYS_W32(s0 + 0x384u) + 3u + v0;
    FSYS_W32(s0 + 0x384u) = v1;
    v0 = FSYS_W32(s1);
    if (v0 != 0u) {
        v0 = 9u;
        goto set_state5_retry;
    }
    v0 = FSYS_W32(s0 + 0x100u);
    if ((int32_t)v0 >= 2)
        goto advance_index;
    v0 = 7u;
set_state5_retry:
    FSYS_W32(s0 + 0xE8u) = v0;
    FSYS_W32(s0 + 0xECu) = 0;
    goto state_dispatch;

reset_to_state5: /* ED914: preserve the retry count while revisiting state 5. */
    FSYS_W32(s0 + 0xE8u) = fp;
    goto state_dispatch;

state7: /* EDC2C: scan one table's three sector descriptors. */
    v0 = (s6 * 201u) * 8u;
    s1 = 0x80213EB0u + v0;
    FSYS_W32(s1 + 0x204u) = FSYS_W32(s0 + 0x100u);
    v0 = FSYS_W32(s0 + 0xECu);
    if (v0 >= 3u) {
        v0 = 0x080Eu;
        goto error_status;
    }
    a0 = s1 + 8u + v0 * 8u;
    v1 = v0 + 1u;
    FSYS_W32(s0 + 0xECu) = v1;
    v0 = (FSYS_W32(a0 + 4u) >> 12) & 0x0FFFu;
    if (v0 == 0u) {
        if (v1 != 3u)
            goto state7;
        v0 = 0x080Eu;
        goto error_status;
    }
    FSYS_W32(s3 + 0x80u) = a0;
    FSYS_W32(s3 + 0x8Cu) = 0;
    v0 = FSYS_W32(s0 + 0x104u);
    FSYS_W32(s3 + 0x9Cu) = v0;
    v0 = FSYS_W32(s0 + 0x108u);
    FSYS_W32(s3 + 0x90u) = v0;
    FSYS_W32(s0 + 0xE8u) = 8u;
    (void)ed610_call1(ED610_FN_READ, s5);
    goto return_now;

state8: /* EDCBC: compare the three loaded identifiers with their table copy. */
    v0 = FSYS_W32(s5 + 0x14u) & 0xFFu;
    if (v0 != 0u) {
        FSYS_W32(s0 + 0xE8u) = 7u;
        goto state_dispatch;
    }
    if (FSYS_W32(s0 + 0x100u) != 0u)
        goto state8_count;
    a0 = 0;
    a1 = 0;
    a2 = s0;
    a3 = FSYS_W32(s0 + 0x108u);
    for (uint32_t i = 0; i < 3u; ++i) {
        v1 = FSYS_W32(a2 + 0x36Cu);
        v0 = FSYS_W32(a3);
        if (a1 == 0u && v1 != v0) {
            a0 += 1u;
        } else if ((v1 & s7) == 0u && v1 != v0) {
            a0 += 1u;
        }
        a1 += 1u;
        a2 += 4u;
        a3 += 4u;
    }
    if (a0 != 0u) {
        FSYS_W32(s0 + 0xE8u) = 7u;
        goto state_dispatch;
    }

state8_count: /* EDD44: move to the next table, noting the repeated counter. */
    v0 = FSYS_W32(s0 + 0xECu);
    if ((int32_t)v0 >= 2)
        (void)ed610_call1(ED610_FN_EEPROM, 0x49u);
    goto advance_index;

advance_index: /* EDEC8: skip the completed volume-table entry. */
    v0 = FSYS_W32(s0 + 0x100u) + 1u;
    FSYS_W32(s0 + 0xECu) = 0;
    FSYS_W32(s0 + 0x100u) = v0;
    goto reset_to_state5;

state9: /* EDD64: grow the table buffer or queue the next descriptor read. */
    v0 = FSYS_W32(s0 + 0x100u);
    v1 = FSYS_W32(s0 + 0x390u);
    if ((int32_t)v0 >= (int32_t)v1)
        goto free_final_buffer;
    v0 = (s6 * 201u) * 8u;
    s1 = 0x80213EB0u + v0;
    v1 = FSYS_W32(s1 + 4u);
    v0 = FSYS_W32(s0 + 0x100u);
    FSYS_W32(s1 + 0x204u) = v0;
    s2 = (v1 + 0x1FFu) & 0xFE00u;
    if (s2 == 0u) {
        /* EDDC0 increments the table index and redispatches in state 9. */
        v0 = FSYS_W32(s0 + 0x100u) + 1u;
        FSYS_W32(s0 + 0x100u) = v0;
        goto state_dispatch;
    }
    if ((int32_t)FSYS_W32(s0 + 0x110u) < (int32_t)s2) {
        a0 = FSYS_W32(0x8021D2ACu);
        a1 = FSYS_W32(s0 + 0x10Cu);
        a2 = s2;
        FSYS_W32(s0 + 0x110u) = s2;
        uint64_t realloc_r2 = ed610_call64(ED610_FN_REALLOC, a0, a1, a2, 0u);
        v0 = (uint32_t)realloc_r2;
        if (realloc_r2 == 0u) {
            v0 = 0x0803u;
            goto error_status;
        }
        FSYS_W32(s0 + 0x10Cu) = v0;
    }
    v1 = FSYS_W32(s0 + 0x10Cu);
    FSYS_W32(s0 + 0x108u) = v1;
    v0 = FSYS_W32(s0 + 0xECu);
    if (v0 >= 3u) {
        v0 = 0x080Eu;
        goto error_status;
    }
    a1 = 10u;
    a0 = s1 + 8u + v0 * 8u;
    v1 = v0 + 1u;
    FSYS_W32(s0 + 0xECu) = v1;
    v0 = (FSYS_W32(a0 + 4u) >> 12) & 0x0FFFu;
    if (v0 == 0u) {
        if (v1 != 3u)
            goto state9;
        v0 = 0x080Eu;
        goto error_status;
    }
    FSYS_W32(s3 + 0x80u) = a0;
    FSYS_W32(s3 + 0x8Cu) = 0;
    FSYS_W32(s0 + 0x104u) = s2;
    FSYS_W32(s3 + 0x9Cu) = s2;
    FSYS_W32(s3 + 0x90u) = FSYS_W32(s0 + 0x108u);
    FSYS_W32(s0 + 0xE8u) = a1;
    (void)ed610_call1(ED610_FN_READ, s5);
    goto return_now;

state10: /* EDE84: finalize a loaded table or advance to its next record. */
    if ((FSYS_W32(s5 + 0x14u) & 0xFFu) != 0u) {
        FSYS_W32(s0 + 0xE8u) = 9u;
        goto state_dispatch;
    }
    if ((int32_t)FSYS_W32(s0 + 0xECu) < 2)
        goto load_table;
    (void)ed610_call1(ED610_FN_EEPROM, 0x49u);
load_table:
    {
        uint64_t load_r2 = ed610_call64(ED610_FN_LOAD, s0, 0u, 0u, 0u);
        if (load_r2 != 0u)
            goto error_cleanup_published;
    }
    goto advance_index;

free_final_buffer: /* EDEE0: release the final buffer and return status 0x900. */
    a0 = FSYS_W32(0x8021D2ACu);
    a1 = FSYS_W32(s0 + 0x10Cu);
    (void)ed610_call2(ED610_FN_FREE, a0, a1);
    a0 = s0 + 0xD4u;
    a1 = s5;
    v0 = 0x0900u;
    FSYS_W32(s0 + 0x10Cu) = 0;
    FSYS_W32(s0 + 0xE8u) = 0;
    FSYS_W32(s0 + 0xE4u) = v0;
    goto error_cleanup;

error_status: /* ED924: publish the status and unlink the queued request. */
    FSYS_W32(s0 + 0xE4u) = v0;
error_cleanup_published: /* ED92C: clear the request context after status exists. */
    a0 = s0 + 0xD4u;
    FSYS_W32(s0 + 0x390u) = 0;
    v0 = FSYS_W32(s0 + 0x390u);
    a1 = s5;
    FSYS_W32(s0 + 0x378u) = 0;
    FSYS_W32(s0 + 0x10Cu) = 0;
    FSYS_W32(s0 + 0x37Cu) = 0;
    FSYS_W32(s0 + 0xE8u) = 0;
    FSYS_W32(s0 + 0x394u) = v0;
error_cleanup: /* EDF08: finish unlinking, then publish the request status. */
    (void)ed610_call2(ED610_FN_UNQUEUE, a0, a1);
    s5 = FSYS_W32(s3 + 0xC4u);
    v0 = FSYS_W32(s0 + 0xE4u);
    FSYS_W32(s5 + 0x14u) = v0;
    (void)ed610_call1(ED610_FN_COMPLETE, s5);
    goto return_now;

complete_invalid_state: /* EDF20: state>=11 skips queue unlinking. */
    (void)ed610_call1(ED610_FN_COMPLETE, s5);
return_now:
    gdl_guest_frame_release();
    return;
}
