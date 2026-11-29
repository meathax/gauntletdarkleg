/* Verified DCS queue and transfer core functions, extracted for bounded integration. */
#include "audio/dcs_core9.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))
#define SWAP_ON() gdl_call_i4(FN_INTR_SWAP, 0x7F00u, 0, 0, 0)
#define SWAP_OFF(old) gdl_call_i4(FN_INTR_SWAP, (old), 0, 0, 0)

/* Private completion helper shared by DcsMonDone and DcsNbDone. */
static void finish_reply(gaddr t, gaddr reply)
{
    if (reply != 0) {
        uint32_t cb = W(reply + 0x1C);

        H(reply + 0x18) = H(t + 0x2C);
        W(reply + 0x14) = H(t + 0x30);
        if (cb != 0) gdl_call_i4(FN_DCS_AST, 0, reply, 0, 0);
    }
    DcsFree(t);
}

/* OSSetSR returns the full architectural v0; queue callers may discard it. */
static uint64_t dcs_core9_swap_full(uint32_t value)
{
    gdl_guest_regs regs = { 0 };

    regs.a[0] = value;
    regs.a64[0] = (uint64_t)(int64_t)(int32_t)value;
    regs.a64_mask = 1u;
    gdl_guest_call(FN_INTR_SWAP, &regs);
    return regs.v0_64;
}

/* 0x800D44BC: monitor transaction completion; status 1 retains the busy flag. */
void DcsMonDone(gaddr t)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gdl_call_i4(FN_TIMER_STOP, t + 0x14, 0, 0, 0);
    gaddr reply = W(t + 0x58);
    if (H(t + 0x30) != 1) W(DCS_BUSY) = 0;
    finish_reply(t, reply);
}

/* 0x800D4918: expand a download block; twelve bytes become eight halfwords. */
void DcsConvertLong(gaddr src, gaddr t)
{
    gaddr out = W(t + 0x54);
    int32_t n = (int32_t)(((uint32_t)H(t + 0x44) - (uint32_t)H(t + 0x42) + 1u) << 1);
    int32_t i = 0;
    uint32_t w;
    uint16_t v;

#define PUT(val) do { v = (uint16_t)(val); H(out) = v; out += 2; H(DCS_CKSUM) = (uint16_t)(H(DCS_CKSUM) + v); } while (0)
    H(DCS_CKSUM) = 0;
    W(t + 0x4C) = (uint32_t)n;
    if (n > 0) {
        do {
            i += 8;
            PUT((GVAR(uint8_t, src) << 8) | GVAR(uint8_t, src + 1));
            w = W(src);
            PUT(((w & 0x00FF0000u) >> 16) | 0xFF00u);
            w = W(src);
            PUT(((w & 0xFF000000u) >> 16) | GVAR(uint8_t, src + 4));
            src += 4;
            PUT(GVAR(uint8_t, src + 1) | 0xFF00u);
            w = W(src);
            PUT(((w & 0x00FF0000u) >> 8) | ((w & 0xFF000000u) >> 24));
            src += 4;
            PUT(GVAR(uint8_t, src) | 0xFF00u);
            v = (uint16_t)((H(src) & 0xFF00u) | ((W(src) & 0x00FF0000u) >> 16));
            PUT(v);
            w = W(src);
            src += 4;
            PUT(((w & 0xFF000000u) >> 24) | 0xFF00u);
        } while (i < n);
    }
#undef PUT
}

/* 0x800D4A98: expand a short-form download block; four bytes become two halfwords. */
void DcsConvertShort(gaddr src, gaddr t)
{
    gaddr out = W(t + 0x54);
    int32_t n = (int32_t)((uint32_t)H(t + 0x44) - (uint32_t)H(t + 0x42) + 1u);
    int32_t i = 0;
    uint32_t w;
    uint16_t v;

    H(DCS_CKSUM) = 0;
    W(t + 0x4C) = (uint32_t)n;
    if (n > 0) {
        do {
            i += 2;
            v = (uint16_t)((GVAR(uint8_t, src) << 8) | GVAR(uint8_t, src + 1));
            H(out) = v;
            out += 2;
            H(DCS_CKSUM) = (uint16_t)(H(DCS_CKSUM) + v);
            w = W(src);
            src += 4;
            v = (uint16_t)(((w & 0x00FF0000u) >> 8) | ((w & 0xFF000000u) >> 24));
            H(out) = v;
            H(DCS_CKSUM) = (uint16_t)(H(DCS_CKSUM) + v);
            out += 2;
        } while (i < n);
    }
}

/* 0x800D6BF8: allocate and clear a transaction from the free list. */
gaddr DcsAlloc(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    uint32_t old = SWAP_ON();
    uint32_t now = gdl_call_i4(FN_COUNT_READ, 0, 0, 0, 0);
    gaddr t = W(DCS_Q_FREE_H);

    W(DCS_TICK) = now;
    if (t != 0) {
        uint32_t next = W(t);

        W(DCS_Q_FREE_H) = next;
        if (t == W(DCS_Q_FREE_T)) W(DCS_Q_FREE_T) = next;
        W(DCS_ALLOC_CNT) = W(DCS_ALLOC_CNT) + 1;
        if ((int32_t)W(DCS_ALLOC_MAX) < (int32_t)W(DCS_ALLOC_CNT)) W(DCS_ALLOC_MAX) = W(DCS_ALLOC_CNT);
        gdl_call_i4(FN_OS_MEMSET, t, 0, 0x60, 0);
        W(t + 0x34) = W(DCS_TICK) - W(DCS_TICK_PREV);
    }
    SWAP_OFF(old);
    W(DCS_TICK_PREV) = W(DCS_TICK);
    return t;
}

/* 0x800D6CD0: return a transaction to the free list. */
uint64_t DcsFree(gaddr t)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t old;

    W(t) = 0;
    old = SWAP_ON();
    if (W(DCS_Q_FREE_H) == 0) {
        W(DCS_Q_FREE_H) = t;
    } else if (W(DCS_Q_FREE_T) != 0) {
        W(W(DCS_Q_FREE_T)) = t;
    }
    W(DCS_Q_FREE_T) = t;
    W(DCS_ALLOC_CNT) = W(DCS_ALLOC_CNT) - 1;
    return dcs_core9_swap_full(old);
}

/* 0x800D6DF8: append a transaction to the sent queue. */
uint64_t DcsPushSent(gaddr t)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t old;

    W(t) = 0;
    old = SWAP_ON();
    if (W(DCS_Q_SENT_H) == 0) {
        W(DCS_Q_SENT_H) = t;
    } else if (W(DCS_Q_SENT_T) != 0) {
        W(W(DCS_Q_SENT_T)) = t;
    }
    W(DCS_Q_SENT_T) = t;
    return dcs_core9_swap_full(old);
}

/* 0x800D6EDC: take the head of the second free list, or zero when empty. */
gaddr DcsPop2(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t old = SWAP_ON();
    gaddr t = W(DCS_Q2_FREE_H);

    if (t != 0) {
        uint32_t next = W(t);

        W(DCS_Q2_FREE_H) = next;
        if (W(DCS_Q2_FREE_T) == t) W(DCS_Q2_FREE_T) = next;
    }
    SWAP_OFF(old);
    return t;
}

/* 0x800D6F34: append a transaction to the second free list. */
uint64_t DcsPush2(gaddr t)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    uint32_t old;

    W(t) = 0;
    old = (uint32_t)dcs_core9_swap_full(0x7F00u);
    if (W(DCS_Q2_FREE_H) == 0) {
        W(DCS_Q2_FREE_H) = t;
    } else if (W(DCS_Q2_FREE_T) != 0) {
        W(W(DCS_Q2_FREE_T)) = t;
    }
    W(DCS_Q2_FREE_T) = t;
    return dcs_core9_swap_full(old);
}
