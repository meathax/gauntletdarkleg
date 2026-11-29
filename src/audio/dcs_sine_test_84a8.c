/* 0x800D84A8: operator sound test, "sine wave" page.
 *
 * Three rows are shown: Sine Pitch, Sine Volume and Sine Channel.  P1 START/TEST
 * selects the row, the joystick adjusts it, P2 START/CREDIT leaves.  After each
 * change the page is redrawn and the DCS board is sent the pitch (command 0x55AB),
 * the volume (0x55AA, volume in the high byte) and, when the channel changed, the
 * channel (0xFA).  Entry and exit run the DCS handshakes 0x55AA/0xBA and 0xCA.
 *
 * Every callback is issued from its original JAL with the live R2, A0..A3 and
 * S0..S5 of that instruction (the values the original leaves in delay slots
 * included), so the call tuples match the original exactly. */
#include "audio/dcs_sine_test_84a8.h"
#include "engine/gdl_engine.h"
#include "gdl_guest.h"

#define SINE_CHECK_DCS    0x800D39A4u
#define SINE_TIMER_INIT   0x800D3B08u
#define SINE_MON_SEND     0x800D4168u
#define SINE_DELAY        0x800DD944u
#define SINE_INPUT_MODE   0x800E7CE0u
#define SINE_SWITCHES     0x800E7DD4u
#define SINE_PAGE_SETUP   0x800DF334u
#define SINE_HELP_BEGIN   0x800C9544u
#define SINE_HELP_LINE    0x800C9570u
#define SINE_TEXT         0x800DF8A8u
#define SINE_NUMBER       0x800DF6FCu
#define SINE_STRING       0x800DF4D4u
#define SINE_SCREEN_W     0x8021D31Cu
#define SINE_SCREEN_H     0x8021D324u
#define SINE_CHANNEL_TEXT 0x8013F6E4u /* table of "LEFT ", "BOTH ", "RIGHT" pointers, index channel+1 */

#define SINE_KEYS_EXIT    0x00600000u /* P2 START or CREDIT */
#define SINE_KEYS_SELECT  0x00140000u /* P1 START or TEST */
#define SINE_KEY_UP       0x10000000u
#define SINE_KEY_DOWN     0x08000000u
#define SINE_HIGHLIGHT    0x800u
#define SINE_NUM_HIGHLIGHT 0x1C00u

/* Frame of 0x70 bytes: halfwords at +0x10 pitch, +0x12 volume, +0x14 channel; the
 * DcsMonSend request at +0x18 (command, value) with its reply block at +0x20
 * (status word at +0x34, reply halfword at +0x38, cleared word at +0x3C); saved
 * S0..S7, S8 and RA at +0x48..+0x6C. */
#define PITCH(sp)   GVAR(uint16_t, (sp) + 0x10u)
#define VOLUME(sp)  GVAR(uint16_t, (sp) + 0x12u)
#define CHANNEL(sp) GVAR(uint16_t, (sp) + 0x14u)
#define CMD(sp)     GVAR(uint16_t, (sp) + 0x18u)
#define VALUE(sp)   GVAR(uint16_t, (sp) + 0x1Au)
#define STATUS(sp)  GVAR(uint32_t, (sp) + 0x34u)
#define REPLY(sp)   GVAR(uint16_t, (sp) + 0x38u)
#define CLEARED(sp) GVAR(uint32_t, (sp) + 0x3Cu)

enum { ROW_PITCH = 0u, ROW_VOLUME = 1u, ROW_CHANNEL = 2u };

typedef struct sine_regs {
    uint64_t a[4];
    uint64_t s[6];  /* S0 = redraw, S1 = selected row, S2 = channel changed, S3 = 1, S4/S5 colours */
    uint64_t r2;
} sine_regs;

static uint64_t sine_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static uint64_t sine_call(uint32_t target, sine_regs *st, uint32_t jal_pc, gaddr sp)
{
    gdl_guest_regs regs = { 0 };
    for (unsigned i = 0u; i < 4u; ++i) {
        regs.a[i] = (uint32_t)st->a[i];
        regs.a64[i] = st->a[i];
    }
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 0x0Fu;
    regs.use_s0_64 = 1u; regs.s0_64 = st->s[0];
    regs.use_s1_64 = 1u; regs.s1_64 = st->s[1];
    regs.use_s2_64 = 1u; regs.s2_64 = st->s[2];
    regs.use_s3_64 = 1u; regs.s3_64 = st->s[3];
    regs.use_s4_64 = 1u; regs.s4_64 = st->s[4];
    regs.use_s5_64 = 1u; regs.s5_64 = st->s[5];
    gdl_guest_call_at(target, &regs, st->r2, jal_pc + 8u, sp);
    for (unsigned i = 0u; i < 4u; ++i) st->a[i] = regs.a64[i];
    st->s[0] = regs.s0_64; st->s[1] = regs.s1_64; st->s[2] = regs.s2_64;
    st->s[3] = regs.s3_64; st->s[4] = regs.s4_64; st->s[5] = regs.s5_64;
    st->r2 = regs.v0_64;
    return st->r2;
}

static void sine_delay(sine_regs *st, gaddr sp, uint32_t jal_pc, uint32_t frames)
{
    st->a[0] = frames;
    (void)sine_call(SINE_DELAY, st, jal_pc, sp);
}

/* DcsMonSend(request, count, reply) with the command already in the frame. */
static void sine_send(sine_regs *st, gaddr sp, uint32_t count, uint32_t jal_pc)
{
    st->a[0] = sine_sx32(sp + 0x18u);
    st->a[1] = count;
    st->a[2] = sine_sx32(sp + 0x20u);
    (void)sine_call(SINE_MON_SEND, st, jal_pc, sp);
}

/* Wait until the reply status word is set; the original polls with Delay(0). */
static uint32_t sine_wait(sine_regs *st, gaddr sp, uint32_t delay_jal_pc)
{
    uint32_t status = STATUS(sp);
    st->r2 = sine_sx32(status);
    while (status == 0u) {
        sine_delay(st, sp, delay_jal_pc, 0u);
        status = STATUS(sp);
        st->r2 = sine_sx32(status);
    }
    return status;
}

static void sine_text(sine_regs *st, gaddr sp, uint32_t jal_pc, uint32_t row,
                      uint32_t text, int selected)
{
    st->a[0] = 4u;
    st->a[1] = row;
    st->a[2] = sine_sx32(text);
    st->a[3] = selected ? SINE_HIGHLIGHT : 0u;
    (void)sine_call(SINE_TEXT, st, jal_pc, sp);
}

static void sine_restore_entry(gaddr sp)
{
    static const uint8_t regs[10] = { 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 30u, 31u };
    for (unsigned i = 0u; i < 10u; ++i)
        gdl_guest_gpr_out_set(regs[i], sine_sx32(GVAR(uint32_t, sp + 0x48u + 4u * i)));
}

static uint64_t sine_return(gaddr sp, uint64_t result)
{
    sine_restore_entry(sp);
    gdl_guest_frame_release();
    return result;
}

uint64_t StAudioSineTest(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    static const uint8_t saved_regs[10] = { 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 30u, 31u };
    uint64_t saved[10];
    for (unsigned i = 0u; i < 10u; ++i) saved[i] = gdl_guest_gpr_read64(saved_regs[i]);

    const gaddr sp = gdl_guest_frame(0x70u);
    for (unsigned i = 0u; i < 10u; ++i)
        GVAR(uint32_t, sp + 0x48u + 4u * i) = (uint32_t)saved[i];

    sine_regs st = { 0 };
    for (unsigned i = 0u; i < 4u; ++i) st.a[i] = gdl_guest_gpr_read64(4u + i);
    for (unsigned i = 0u; i < 6u; ++i) st.s[i] = saved[i];
    st.r2 = gdl_guest_entry_r2();

    /* Leave at once if the DCS board does not answer. */
    if (sine_call(SINE_CHECK_DCS, &st, 0x800D84D0u, sp) != 0u)
        return sine_return(sp, UINT64_MAX);
    st.r2 = UINT64_MAX; /* LI V0,-1 in the branch delay slot at 0x800D84DC */

    sine_delay(&st, sp, 0x800D84E0u, 2u);
    st.a[0] = 0x18000F0Fu;
    st.a[1] = 0x0Fu;
    st.a[2] = 2u;
    (void)sine_call(SINE_INPUT_MODE, &st, 0x800D84F4u, sp);
    st.a[0] = UINT64_MAX;
    (void)sine_call(SINE_SWITCHES, &st, 0x800D84FCu, sp);

    /* Page frame centred on the screen. */
    st.a[0] = 1u;
    st.a[1] = sine_sx32((uint32_t)((int32_t)GVAR(uint32_t, SINE_SCREEN_W) / 2));
    st.a[2] = sine_sx32(GVAR(uint32_t, SINE_SCREEN_H) - 2u);
    st.r2 = sine_sx32(0x80220000u); /* LUI at 0x800D8518 */
    (void)sine_call(SINE_PAGE_SETUP, &st, 0x800D8524u, sp);

    /* Help lines: each HelpLine call takes the cursor the previous one returned. */
    static const struct { uint32_t first, second, jal_pc; } help[3] = {
        { 0x8014B578u, 0x8014B4D0u, 0x800D8548u }, /* "Press P2 START or CREDIT" / "to return to menu" */
        { 0x8013F708u, 0x8014B568u, 0x800D8564u }, /* "To ADJUST sine param," / "Use Joystick" */
        { 0x8013F720u, 0x8014B510u, 0x800D8580u }, /* "To SELECT sine param," / "Press P1 START or TEST" */
    };
    (void)sine_call(SINE_HELP_BEGIN, &st, 0x800D852Cu, sp);
    for (unsigned i = 0u; i < 3u; ++i) {
        st.a[0] = st.r2;
        st.a[1] = sine_sx32(help[i].first);
        st.a[2] = sine_sx32(help[i].second);
        st.a[3] = 0x8800u;
        (void)sine_call(SINE_HELP_LINE, &st, help[i].jal_pc, sp);
    }
    sine_delay(&st, sp, 0x800D8588u, 0u);

    /* Start the sine: volume 0x1000 must be echoed, then command 0xBA answers 0xCC05. */
    PITCH(sp) = 0x0834u;
    VOLUME(sp) = 0x0010u;
    CMD(sp) = 0x55AAu;
    CHANNEL(sp) = 0u;
    VALUE(sp) = 0x1000u;
    CLEARED(sp) = 0u;
    st.r2 = 0x1000u;
    sine_send(&st, sp, 2u, 0x800D85C0u);
    if (sine_wait(&st, sp, 0x800D85D4u) != 1u || REPLY(sp) != VALUE(sp))
        return sine_return(sp, UINT64_MAX);

    CMD(sp) = 0x00BAu;
    CLEARED(sp) = 0u;
    st.r2 = 0x00BAu;
    sine_send(&st, sp, 1u, 0x800D861Cu);
    if (sine_wait(&st, sp, 0x800D8630u) != 1u || REPLY(sp) != 0xCC05u)
        return sine_return(sp, UINT64_MAX);

    uint32_t row = ROW_PITCH;
    st.s[1] = row;
    st.s[2] = 0u;              /* channel changed */
    st.s[0] = 1u;              /* redraw */
    st.s[3] = 1u;
    st.s[4] = SINE_NUM_HIGHLIGHT;
    st.s[5] = SINE_HIGHLIGHT;
    st.r2 = sine_sx32(0x80140000u); /* LUI for the channel table at 0x800D8684 */

    for (;;) {
        sine_delay(&st, sp, 0x800D868Cu, 0u);
        st.a[0] = 0x18740000u;
        const uint32_t keys = (uint32_t)sine_call(SINE_SWITCHES, &st, 0x800D8694u, sp);

        if (keys & SINE_KEYS_EXIT)
            break;

        int step_channel = 0;
        if (keys & SINE_KEYS_SELECT) {
            row++;
            st.r2 = row < 3u;
            if (row >= 3u) row = ROW_PITCH;
            st.s[1] = row;
            st.s[0] = 1u;
        } else if (keys & SINE_KEY_UP) {
            if (row == ROW_PITCH) {
                PITCH(sp) = (uint16_t)(PITCH(sp) + 2u);
                if ((int16_t)PITCH(sp) >= 0x5209)
                    PITCH(sp) = 0x5208u;
                st.r2 = 0x5208u; /* LI V0,0x5208 in the delay slot at 0x800D870C */
                st.s[0] = 1u;
            } else if (row == ROW_VOLUME) {
                VOLUME(sp) = (uint16_t)(VOLUME(sp) + 1u);
                st.r2 = (int16_t)VOLUME(sp) < 0x80;
                if (st.r2 == 0u) {
                    st.r2 = 0x7Fu;
                    VOLUME(sp) = 0x7Fu;
                }
                st.s[0] = 1u;
            } else {
                step_channel = 1;
            }
        } else if (keys & SINE_KEY_DOWN) {
            if (row == ROW_PITCH) {
                PITCH(sp) = (uint16_t)(PITCH(sp) - 2u);
                st.r2 = (int16_t)PITCH(sp) < 2;
                if (st.r2 != 0u) PITCH(sp) = 2u;
                st.s[0] = 1u;
            } else if (row == ROW_VOLUME) {
                const uint32_t lowered = (uint32_t)VOLUME(sp) - 1u;
                VOLUME(sp) = (uint16_t)lowered;
                st.r2 = sine_sx32(lowered << 16);
                if ((int64_t)st.r2 < 0) VOLUME(sp) = 0u;
                st.s[0] = 1u;
            } else {
                step_channel = 1;
            }
        } else {
            st.r2 = 0u; /* AND with the down mask at 0x800D8744; S0 keeps its value */
        }

        if (step_channel) {
            /* On the channel row both directions step LEFT -> BOTH -> RIGHT -> LEFT. */
            CHANNEL(sp) = (uint16_t)(CHANNEL(sp) + 1u);
            st.r2 = (int16_t)CHANNEL(sp) < 2;
            if (st.r2 == 0u) CHANNEL(sp) = 0xFFFFu;
            st.s[2] = 1u;
            st.s[0] = 1u;
        }

        if (st.s[0] == 0u)
            continue;

        /* Redraw the three rows; the selected one is highlighted. */
        sine_text(&st, sp, 0x800D8808u, 4u, 0x8013F738u, row == ROW_PITCH); /* "Sine Pitch: " */
        {
            const int32_t scaled = (int16_t)PITCH(sp) * 10;
            const int32_t shown = scaled / 21;
            st.a[0] = sine_sx32((uint32_t)shown);
            st.a[1] = 5u;
            st.a[2] = 1u;
            st.a[3] = row == ROW_PITCH ? SINE_NUM_HIGHLIGHT : 0u;
            /* R2 holds the MULT/MFHI quotient before the sign correction at 0x800D884C. */
            st.r2 = sine_sx32((uint32_t)(shown + (scaled < 0 ? -1 : 0)));
            (void)sine_call(SINE_NUMBER, &st, 0x800D8848u, sp);
        }
        st.s[0] = row ^ 1u;
        sine_text(&st, sp, 0x800D8868u, 5u, 0x8013F748u, row == ROW_VOLUME); /* "Sine Volume: " */
        st.a[0] = sine_sx32((uint32_t)(int32_t)(int16_t)VOLUME(sp));
        st.a[1] = 3u;
        st.a[2] = 1u;
        st.a[3] = row == ROW_VOLUME ? SINE_NUM_HIGHLIGHT : 0u;
        (void)sine_call(SINE_NUMBER, &st, 0x800D8880u, sp);
        st.s[0] = row ^ 2u;
        sine_text(&st, sp, 0x800D88A0u, 6u, 0x8013F758u, row == ROW_CHANNEL); /* "Sine Channel: " */
        {
            const uint32_t entry = SINE_CHANNEL_TEXT + (uint32_t)((int32_t)(int16_t)CHANNEL(sp) + 1) * 4u;
            st.r2 = sine_sx32(entry);
            st.a[0] = sine_sx32(GVAR(uint32_t, entry));
            st.a[1] = row == ROW_CHANNEL ? SINE_NUM_HIGHLIGHT : 0u;
            (void)sine_call(SINE_STRING, &st, 0x800D88C0u, sp);
        }

        /* Send pitch, then volume; each must be acknowledged with its own value. */
        CMD(sp) = 0x55ABu;
        VALUE(sp) = PITCH(sp);
        st.r2 = 0x55ABu;
        sine_send(&st, sp, 2u, 0x800D88E0u);
        st.s[0] = 0u; /* CLEAR S0 in the branch delay slot at 0x800D88F0 */
        if (sine_wait(&st, sp, 0x800D88F4u) != 1u || REPLY(sp) != PITCH(sp))
            break;

        CMD(sp) = 0x55AAu;
        VALUE(sp) = (uint16_t)(VOLUME(sp) << 8);
        st.r2 = sine_sx32((uint32_t)VOLUME(sp) << 8);
        sine_send(&st, sp, 2u, 0x800D8938u);
        if (sine_wait(&st, sp, 0x800D894Cu) != 1u || REPLY(sp) != VALUE(sp))
            break;
        st.r2 = VALUE(sp);
        if (st.s[2] == 0u)
            continue;

        CMD(sp) = 0x00FAu;
        VALUE(sp) = CHANNEL(sp);
        st.r2 = CHANNEL(sp);
        sine_send(&st, sp, 2u, 0x800D8994u);
        st.s[2] = 0u; /* CLEAR S2 in the branch delay slot at 0x800D89A4 */
        if (sine_wait(&st, sp, 0x800D89A8u) != 1u)
            break;
    }

    /* Stop the sine: command 0xCA answers 0xCC06. */
    CMD(sp) = 0x00CAu;
    CLEARED(sp) = 0u;
    st.r2 = 0x00CAu;
    sine_send(&st, sp, 1u, 0x800D89DCu);
    if (sine_wait(&st, sp, 0x800D89F0u) != 1u || REPLY(sp) != 0xCC06u)
        return sine_return(sp, UINT64_MAX);

    st.r2 = UINT64_MAX; /* LI V0,-1 in the branch delay slot at 0x800D8A20 */
    st.a[0] = 0u;
    st.a[1] = 0u;
    st.a[2] = 0u;
    (void)sine_call(SINE_INPUT_MODE, &st, 0x800D8A2Cu, sp);
    st.a[0] = UINT64_MAX;
    (void)sine_call(SINE_SWITCHES, &st, 0x800D8A34u, sp);
    (void)sine_call(SINE_CHECK_DCS, &st, 0x800D8A3Cu, sp);
    st.a[0] = 0u;
    return sine_return(sp, sine_call(SINE_TIMER_INIT, &st, 0x800D8A44u, sp));
}
