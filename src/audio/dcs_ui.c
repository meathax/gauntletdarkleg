/* DCS UI: exactly 20 qualified public definitions; internal tail callees bridge to the original ELF. */
#include "audio/dcs_ui.h"
#include "engine/gdl_engine.h"
#include "game/game_main.h"

#define W(a) GVAR(uint32_t, (a))
#define H(a) GVAR(uint16_t, (a))
#define FN_AUDIO_TEXT          0x800D34FCu
#define FN_OS_SETSR            0x800111C8u
#define FN_STACK_SIZE          0x800CE444u
#define FN_EXCEPTION_REGISTER  0x8011BE04u
#define FN_EXCEPTION_RETURN    0x8001169Cu
#define FN_AUX_SETUP           0x800F7274u
#define FN_AUX_RESET            0x800F00F4u
#define FN_AUX_ENABLE           0x800F81F0u
#define FN_AUX_POLL             0x800E85B8u
#define FN_AUX_CLOSE            0x800E04FCu
#define FN_AUX_INSTALL          0x800F9488u
#define FN_AUX_RETURN           0x800C988Cu
#define FN_TEXT_AT              0x800DF8A8u
#define FN_TEXT_CLEAR           0x800DF334u
#define FN_TEXT_FORMAT          0x80114DB8u
#define FN_DELAY                0x800DD944u
#define FN_LOAD_COMPLETE        0x800D8A7Cu
#define FN_BANK_LOAD            0x800D3340u
#define FN_SWITCH_MASK          0x800E7CE0u
#define FN_SWITCH_READ          0x800E7DD4u
#define FN_TEXT_LINE            0x800C9544u
#define FN_TEXT_PROMPT          0x800C9570u
#define FN_DCS_PING             0x800D3188u
#define FN_DCS_PING2            0x800D31D4u
#define FN_DCS_SEND             0x800D3224u
#define FN_DCS_STOP             0x800D3268u
#define FN_DCS_BANKS_CLEAR      0x800D3468u
#define FN_GET_VOLUME           0x800CAF68u
#define FN_SET_VOLUME           0x800CB050u

static uint32_t call0(gaddr fn) { return gdl_call_i4(fn, 0, 0, 0, 0); }


static uint32_t call1(gaddr fn, uint32_t a0) { return gdl_call_i4(fn, a0, 0, 0, 0); }

static uint32_t call2(gaddr fn, uint32_t a0, uint32_t a1) { return gdl_call_i4(fn, a0, a1, 0, 0); }

static uint32_t call3(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2) { return gdl_call_i4(fn, a0, a1, a2, 0); }

static uint64_t call0_64(gaddr fn)
{
    gdl_guest_regs r = { 0 };
    gdl_guest_call(fn, &r);
    return r.v0_64;
}


static uint64_t call3_64(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2)
{
    gdl_guest_regs r = { 0 };
    r.a[0] = a0; r.a[1] = a1; r.a[2] = a2;
    gdl_guest_call(fn, &r);
    return r.v0_64;
}

static uint32_t call4(gaddr fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3)
{
    return gdl_call_i4(fn, a0, a1, a2, a3);
}

static uint32_t callback1(gaddr fn, uint32_t a0)
{
    gdl_guest_regs r = { { a0, 0, 0, 0 } };
    if (fn) gdl_guest_call(fn, &r);
    return r.v0;
}

static uint32_t callback2(gaddr fn, uint32_t a0, uint32_t a1)
{
    gdl_guest_regs r = { { a0, a1, 0, 0 } };
    if (fn) gdl_guest_call(fn, &r);
    return r.v0;
}

/* Exact raw callsite state for the board/queue helpers below: the live A0..A3, S0..S2 and R2 at
 * each JAL/JALR, carried from one call to the next as the original leaves them. */
typedef struct dcs_ui_live {
    uint64_t a[4];
    uint64_t s[3];
    uint64_t r2;
} dcs_ui_live;

static uint64_t dcs_ui_live_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static void dcs_ui_live_entry(dcs_ui_live *l)
{
    for (unsigned i = 0u; i < 4u; ++i) l->a[i] = gdl_guest_gpr_read64(4u + i);
    for (unsigned i = 0u; i < 3u; ++i) l->s[i] = gdl_guest_gpr_read64(16u + i);
    l->r2 = gdl_guest_entry_r2();
}

/* Epilogue of a nested body: LW S0..S2 back from the saved words at sp+off0, +4, +8. */
static void dcs_ui_live_restore_s(dcs_ui_live *l, gaddr saved_s0)
{
    for (unsigned i = 0u; i < 3u; ++i)
        l->s[i] = dcs_ui_live_sx32(GVAR(uint32_t, saved_s0 + 4u * i));
}

static uint64_t dcs_ui_live_call(gaddr fn, dcs_ui_live *l, gaddr jal_pc, gaddr sp)
{
    gdl_guest_regs regs = { 0 };
    for (unsigned i = 0u; i < 4u; ++i) {
        regs.a[i] = (uint32_t)l->a[i];
        regs.a64[i] = l->a[i];
    }
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 0x0Fu;
    regs.use_s0_64 = 1u; regs.s0_64 = l->s[0];
    regs.use_s1_64 = 1u; regs.s1_64 = l->s[1];
    regs.use_s2_64 = 1u; regs.s2_64 = l->s[2];
    gdl_guest_call_at(fn, &regs, l->r2, jal_pc + 8u, sp);
    for (unsigned i = 0u; i < 4u; ++i) l->a[i] = regs.a64[i];
    l->s[0] = regs.s0_64;
    l->s[1] = regs.s1_64;
    l->s[2] = regs.s2_64;
    l->r2 = regs.v0_64;
    return l->r2;
}

static uint32_t centered_height(void)
{
    return (uint32_t)((int32_t)W(0x8021D31Cu) / 2);
}

static int32_t div_s32(int32_t numerator, int32_t denominator)
{
    return denominator == 0 ? 0 : numerator / denominator;
}

static uint32_t volume_from_percent(uint32_t base, int32_t percent)
{
    return (uint32_t)(((int32_t)base * percent) / 100);
}

/* 0x800D8DD0: draw the three volume meter columns for each requested step.
 * The DADDU at 0x8DD8 and signed SLT at 0x8E5C keep threshold 64-bit. */
void dcs_driver_800d8dd0(int64_t threshold, gaddr request)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    uint32_t flags = (W(request + 0x10u) << 13) & 0x8000u;
    uint32_t start = W(request + 4u);
    int32_t count = *(int32_t *)GPTR(int32_t, request + 8u);
    uint32_t numerator_bits = 255u;
    int32_t i = 0;

    if (start == 0) start = W(0x8021D31Cu) - 4u;
    if (count > 0) do {
        int64_t numerator = numerator_bits <= 0x7FFFFFFFu
                          ? (int64_t)numerator_bits
                          : (int64_t)numerator_bits - 0x100000000ll;
        int32_t quotient = (int32_t)(numerator / (int64_t)count);
        uint32_t mode = 0;
        if (threshold >= (int64_t)quotient) {
            if (quotient < 194) mode = 0x800u;
            else {
                mode = 0x1800u;
                if (quotient >= 239) mode = 0x1000u;
            }
        }
        mode |= flags;
        numerator_bits += 255u;
        /* Keep the per-call loads from 0x8E90/0x8EA8/0x8EC0: the guest
         * reloads both request fields before each renderer invocation. */
        (void)gdl_call_i4(0x800DF8A8u, W(request) + (uint32_t)i,
                          start, W(request + 0x0Cu), mode);
        (void)gdl_call_i4(0x800DF8A8u, W(request) + (uint32_t)i,
                          start + 1u, W(request + 0x0Cu), mode);
        (void)gdl_call_i4(0x800DF8A8u, W(request) + (uint32_t)i,
                          start + 2u, W(request + 0x0Cu), mode);
        /* The 0x8ED0 load feeds the loop comparison before the next DIV. */
        count = *(int32_t *)GPTR(int32_t, request + 8u);
        ++i;
    } while (i < count);
}

/* 0x800D8F10: interactive game-volume self test.  Keep the original guest
 * frame offsets because its command and formatting buffers cross guest calls. */
int32_t StAudioVolume(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xD0u);
    int32_t *local_c0 = GPTR(int32_t, frame + 0x10u);
    int32_t *local_bc = GPTR(int32_t, frame + 0x14u);
    int32_t *local_b8 = GPTR(int32_t, frame + 0x18u);
    gaddr *local_b4 = GPTR(gaddr, frame + 0x1Cu);
    uint32_t *local_b0 = GPTR(uint32_t, frame + 0x20u);
    uint16_t *local_a8 = GPTR(uint16_t, frame + 0x28u);
    uint16_t *local_a6 = GPTR(uint16_t, frame + 0x2Au);
    uint16_t *local_a4 = GPTR(uint16_t, frame + 0x2Cu);
    uint32_t *local_48 = GPTR(uint32_t, frame + 0x88u);
    uint32_t *local_44 = GPTR(uint32_t, frame + 0x8Cu);
    uint32_t *local_40 = GPTR(uint32_t, frame + 0x90u);
    uint32_t *local_3c = GPTR(uint32_t, frame + 0x94u);
    uint32_t *local_38 = GPTR(uint32_t, frame + 0x98u);
    int32_t *local_34 = GPTR(int32_t, frame + 0x9Cu);
    gaddr *local_30 = GPTR(gaddr, frame + 0xA0u);
    int32_t result = -1;
    uint32_t packed, game_volume, attract_volume, previous = 0;
    int32_t percent, repeat = 0;
    int change_game = 0, redraw = 0;

    call4(FN_TEXT_AT, 0xFFFFFFFFu, centered_height(), 0x8013F7B0u, 0x1800u);
    call1(FN_DELAY, 0);
    if ((int64_t)call0_64(FN_LOAD_COMPLETE) < 0) goto done;

    W(0x8020FF8Cu) = 0x800D8D94u;
    {
        uint64_t bank_result = call3_64(FN_BANK_LOAD, 0x8013F7C0u,
                                         0x8020FF70u, 1u);
        /* The nonzero branch bypasses the body and retains the preset -1. */
        if (bank_result != 0) goto done;
    }
    {
        uint32_t start_tick = W(0x8021D294u);
        do {
            gdl_guest_idle();
            uint32_t tick = W(0x8021D294u);
            if ((tick & 0xFu) == 0) gdl_hw_write8(0xA4207000u, 0);
        } while (W(0x8020FF84u) == 0);
        uint32_t elapsed = W(0x8021D294u) - start_tick;
        if (elapsed >= 301u || W(0x8020FF84u) != 1u) {
        call4(FN_TEXT_AT, 0xFFFFFFFFu, centered_height(), 0x8013F7D8u, 0x1000u);
        while ((call1(FN_SWITCH_READ, 0x600000u) & 0x600000u) == 0) call1(FN_DELAY, 0);
            result = -1;
            goto done;
        }
    }

    call4(FN_TEXT_AT, 0xFFFFFFFFu, centered_height(), 0x8013F7ECu, 0x0800u);
    if (call0_64(FN_DCS_PING) != 0) goto done;
    {
        uint32_t line = call0(FN_TEXT_LINE);
        line = call4(FN_TEXT_PROMPT, line, 0x8014B58Cu, 0x8014B4D0u, 0x8800u);
        line = call4(FN_TEXT_PROMPT, line, 0x8014B5A8u, 0x8014B528u, 0x8800u);
        line = call4(FN_TEXT_PROMPT, line, 0x8013F7FCu, 0x8014B510u, 0x8800u);
        call4(FN_TEXT_PROMPT, line, 0x8013F814u, 0x8014B568u, 0x8800u);
    }
    call3(FN_SWITCH_MASK, 0x18000F0Fu, 0xFu, 2u);

    packed = call1(FN_GET_VOLUME, 0x4Au);
    game_volume = packed & 0xFFu;
    attract_volume = (packed >> 8) & 0xFFu;
    if (game_volume == 0) percent = 50;
    else percent = (div_s32((int32_t)(attract_volume * 100u + 0x32u),
                            (int32_t)game_volume) / 5) * 5;

    *local_c0 = 4;
    *local_bc = 6;
    *local_b8 = 0x38;
    *local_b4 = 0x8013F7ACu;
    *local_b0 = 3;
    *local_a8 = 1;
    *local_a6 = 0xFF7Fu;
    *local_a4 = 0;
    call2(FN_DCS_SEND, frame + 0x28u, 3u);
    *local_48 = game_volume;
    *local_44 = attract_volume;
    *local_40 = 0;
    *local_3c = 0;
    *local_38 = 0;
    *local_34 = (int32_t)0x80808081u;
    *local_30 = frame + 0x30u;

    for (;;) {
        uint32_t buttons;
        call1(FN_DELAY, 0);
        buttons = call1(FN_SWITCH_READ, 0x18600F0Fu);
        if ((buttons & 0x600000u) != 0) {
            call0(FN_DCS_STOP);
            call2(FN_SET_VOLUME, 0x4Au, attract_volume << 8 | game_volume);
            call3(FN_SWITCH_MASK, 0, 0, 0);
            call1(FN_SWITCH_READ, 0xFFFFFFFFu);
            call0(FN_DCS_BANKS_CLEAR);
            result = 0;
            goto done;
        }

        if ((previous & 0x140000u) == 0) {
            if ((buttons & 0x140000u) != 0) repeat = 0;
        } else {
            if ((buttons & 0x140000u) != 0) {
                ++repeat;
                if (repeat == 0x39) {
                    game_volume = *local_48;
                    attract_volume = *local_44;
                    if (game_volume == 0) {
                        percent = 50;
                        redraw = 1;
                    } else {
                        percent = (div_s32((int32_t)(attract_volume * 100u + 0x32u),
                                           (int32_t)game_volume) / 5) * 5;
                    }
                }
            } else if (repeat < 0x39) {
                change_game = !change_game;
                redraw = 1;
            }
        }

        if ((buttons & 0x8000606u) != 0) {
            if (change_game) {
                percent -= 5;
                if (percent < 0) percent = 0;
            } else {
                int32_t n = (int32_t)(game_volume * (uint32_t)*local_b8) - 1 + *local_b8;
                n = ((n / 255) - 1) * 255;
                game_volume = (uint32_t)div_s32(n, *local_b8);
                if ((int32_t)game_volume < 0) game_volume = 0;
            }
            attract_volume = volume_from_percent(game_volume, percent);
            redraw = 1;
        }
        if ((buttons & 0x10000909u) != 0) {
            if (change_game) {
                if (percent != 100) {
                    percent += 5;
                    if (percent > 100) percent = 100;
                }
            } else {
                int32_t n = (int32_t)(game_volume * (uint32_t)*local_b8) - 1 + *local_b8;
                n = ((n / 255) + 1) * 255;
                game_volume = (uint32_t)div_s32(n, *local_b8);
                if (game_volume > 0xFFu) game_volume = 0xFFu;
            }
            attract_volume = volume_from_percent(game_volume, percent);
            redraw = 1;
        }
        if ((*local_38 & 7u) == 0) {
            if ((*local_38 & 8u) == 0) *local_40 = 0;
            else if (!change_game) { *local_40 = 0x1C00u; }
            else { *local_40 = 0; *local_3c = 0x1C00u; }
            redraw = 1;
        }
        ++*local_38;
        if (redraw) {
            redraw = 0;
            *local_bc = 6;
            dcs_driver_800d8dd0(game_volume, frame + 0x10u);
            call4(FN_TEXT_AT, (uint32_t)(*local_c0 + 1), (uint32_t)(*local_bc - 2), 0x8013F828u, *local_40);
            *local_bc = 0xE;
            dcs_driver_800d8dd0(attract_volume, frame + 0x10u);
            call4(FN_TEXT_FORMAT, frame + 0x30u, 0x50u, 0x8013F830u, (uint32_t)percent);
            call4(FN_TEXT_AT, (uint32_t)(*local_c0 + 1), (uint32_t)(*local_bc - 2), frame + 0x30u, *local_3c);
            *local_a8 = 0x55AAu;
            {
                uint32_t shown = change_game ? attract_volume : game_volume;
                *local_a6 = (uint16_t)((shown << 8) | ((~shown) & 0xFFu));
            }
            call2(FN_DCS_SEND, frame + 0x28u, 2u);
        }
        previous = buttons;
    }

done:
    gdl_guest_frame_release();
    return result;
}

/* 0x800D8D94: the volume-bar draw callback. */
void dcs_driver_800d8d94(gaddr record)
{
    if (W(record + 0x14) == 1)
        call3(FN_AUDIO_TEXT, H(record + 0x18), 0x8020FF68u, 0x8020FF6Au);
}

/* 0x800D9630: update the attract-volume display and the selected DCS volume. */
uint64_t dcs_driver_800d9630(int64_t mode)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x80u);
    uint32_t flags = W(0x8020FF5Cu);
    gaddr config_address;
    uint32_t *config;
    uint32_t switch_bits;
    uint32_t game_volume, attract_volume;
    int32_t percent;
    uint32_t y_word;

    if (flags == 0u) {
        (void)call3(FN_SWITCH_MASK, 0x18000000u, 0x0Fu, 0x0Fu);
        W(0x8020FF5Cu) |= 1u;
    }

    config_address = W(0x8020FF98u);
    if (config_address == 0u) {
        config_address = 0x8013F798u;
        W(0x8020FF98u) = config_address;
    }
    config = GPTR(uint32_t, config_address);
    y_word = config[1];
    if (y_word == 0u) y_word = W(0x8021D31Cu) - 4u;

    switch_bits = call1(FN_SWITCH_READ, 0x18000000u);
    if ((switch_bits & 0x18000000u) == 0u || mode < 0) {
        uint32_t count_word = W(0x8020FF58u);
        int32_t count = (int32_t)count_word;
        if (count > 60) goto done;

        if (mode < 0 || (count == 60 && (W(0x8020FF5Cu) & 2u) != 0u)) {
            uint32_t x = config[0];
            uint32_t width_plus_one = config[2] + 1u;
            if ((config[4] & 1u) != 0u)
                (void)call3(FN_TEXT_CLEAR, x, y_word - 1u, width_plus_one);
            (void)call3(FN_TEXT_CLEAR, x, y_word, width_plus_one);
            if ((config[4] & 2u) != 0u)
                (void)call3(FN_TEXT_CLEAR, x - 4u, y_word + 1u, config[2] + 5u);
            else
                (void)call3(FN_TEXT_CLEAR, x, y_word + 1u, config[2]);
            (void)call3(FN_TEXT_CLEAR, x, y_word + 2u, width_plus_one);
            W(0x8020FF5Cu) &= ~2u;
        }

        if (mode < 0) W(0x8020FF58u) = 61u;
        else W(0x8020FF58u) = count_word + 1u;
        goto done;
    }

    W(0x8020FF58u) = 0u;
    {
        uint32_t packed_volume = call1(FN_GET_VOLUME, 0x4Au);
        game_volume = packed_volume & 0xFFu;
        attract_volume = (packed_volume >> 8) & 0xFFu;
    }
    if (game_volume == 0u) {
        percent = 0x4B;
    } else {
        uint32_t numerator = attract_volume * 100u - 1u + game_volume;
        percent = (div_s32((int32_t)numerator, (int32_t)game_volume) / 5) * 5;
    }

    if ((W(0x8020FF5Cu) & 2u) != 0u) {
        if ((switch_bits & 0x08000000u) != 0u) {
            if (mode == 0) {
                int32_t scale = (int32_t)config[2];
                uint32_t numerator = game_volume * (uint32_t)scale - 1u + (uint32_t)scale;
                int32_t step = div_s32((int32_t)numerator, 0xFF) - 1;
                int32_t scaled = (int32_t)((uint32_t)step * 0xFFu);
                int32_t next_volume = div_s32(scaled, scale);
                game_volume = next_volume < 0 ? 0u : (uint32_t)next_volume;
            } else {
                percent -= 5;
                if (percent < 0) percent = 0;
            }
            attract_volume = (uint32_t)div_s32(
                (int32_t)(game_volume * (uint32_t)percent), 100);
        }

        if ((switch_bits & 0x10000000u) != 0u) {
            if (mode == 0) {
                int32_t scale = (int32_t)config[2];
                uint32_t numerator = game_volume * (uint32_t)scale - 1u + (uint32_t)scale;
                int32_t step = div_s32((int32_t)numerator, 0xFF) + 1;
                int32_t scaled = (int32_t)((uint32_t)step * 0xFFu);
                int32_t next_volume = div_s32(scaled, scale);
                if (next_volume > 0xFF) next_volume = 0xFF;
                game_volume = (uint32_t)next_volume;
            } else {
                if (percent > 99) goto volume_done;
                percent += 5;
                if (percent > 100) percent = 100;
            }
            attract_volume = (uint32_t)div_s32(
                (int32_t)(game_volume * (uint32_t)percent), 100);
        }
    }

volume_done:
    if ((W(0x8020FF5Cu) & 2u) != 0u) {
        if ((int32_t)game_volume < 0) game_volume = 0u;
        if ((int32_t)game_volume > 0xFF) game_volume = 0xFFu;
        if ((int32_t)attract_volume < 0) attract_volume = 0u;
        if ((int32_t)game_volume < (int32_t)attract_volume)
            attract_volume = game_volume;
        (void)call2(FN_SET_VOLUME, 0x4Au, (attract_volume << 8) | game_volume);
    }

    {
        uint32_t meter_threshold = game_volume;
        if (mode == 0) {
            if ((config[4] & 1u) != 0u)
                (void)call4(FN_TEXT_AT, config[0], y_word - 1u,
                            0x8013F870u, 0x9C00u);
        } else {
            uint32_t text_buffer = frame + 0x10u;
            meter_threshold = attract_volume;
            if ((config[4] & 1u) != 0u) {
                (void)call4(FN_TEXT_FORMAT, text_buffer, 0x4Fu,
                            0x8013F84Cu, (uint32_t)percent);
                (void)call4(FN_TEXT_AT, config[0], y_word - 1u,
                            text_buffer, 0x9C00u);
            }
        }
        dcs_driver_800d8dd0((int64_t)(int32_t)meter_threshold, config_address);
        /* 0x800D8DD0 saves/restores S5 with SW/LW, sign-extending this word. */
        mode = (int64_t)(int32_t)mode;
    }

    W(0x8020FF5Cu) |= 2u;
    (void)call0(mode == 0 ? FN_DCS_PING : FN_DCS_PING2);

done:
    gdl_guest_frame_release();
    return 0u;
}

/* 0x800D9B18: update the selected DCS volume and notify the caller. */
void dcs_driver_800d9b18(uint64_t callback_arg, int64_t mode)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x28u);
    const gaddr callback = (gaddr)callback_arg;
    uint32_t buttons, packed, game_volume, attract_volume;
    int32_t percent;

    if (W(0x8020FF64u) == 0u) {
        (void)call3(FN_SWITCH_MASK, 0x18000000u, 0xFu, 0xFu);
        W(0x8020FF64u) |= 1u;
    }

    buttons = call1(FN_SWITCH_READ, 0x18000000u);
    if ((buttons & 0x18000000u) == 0u) {
        const uint32_t count = W(0x8020FF60u);
        if ((int32_t)count >= 0x3D) {
            gdl_guest_frame_release();
            return;
        }
        if (count == 0x3Cu && (W(0x8020FF64u) & 2u) != 0u) {
            if (callback_arg != 0u) callback2(callback, 0u, 0u);
            W(0x8020FF64u) &= ~2u;
        }
        W(0x8020FF60u) = count + 1u;
        gdl_guest_frame_release();
        return;
    }

    W(0x8020FF60u) = 0u;
    packed = call1(FN_GET_VOLUME, 0x4Au);
    game_volume = packed & 0xFFu;
    attract_volume = (packed >> 8) & 0xFFu;
    if (game_volume == 0u) {
        percent = 0x4B;
    } else {
        const int32_t numerator = (int32_t)(attract_volume * 100u - 1u + game_volume);
        percent = (div_s32(numerator, (int32_t)game_volume) / 5) * 5;
    }

    if ((W(0x8020FF64u) & 2u) != 0u) {
        if ((buttons & 0x08000000u) != 0u) {
            if (mode == 0) {
                game_volume = game_volume > 8u ? game_volume - 8u : 0u;
            } else {
                percent -= 5;
                if (percent < 0) percent = 0;
            }
            attract_volume = volume_from_percent(game_volume, percent);
        }

        if ((buttons & 0x10000000u) != 0u) {
            if (mode == 0) {
                game_volume += 8u;
                if (game_volume > 0xFFu) game_volume = 0xFFu;
            } else if (percent <= 99) {
                percent += 5;
                if (percent > 100) percent = 100;
            }
            attract_volume = volume_from_percent(game_volume, percent);
        }

        if ((int32_t)game_volume < 0) game_volume = 0u;
        if ((int32_t)game_volume > 0xFF) game_volume = 0xFFu;
        if ((int32_t)attract_volume < 0) attract_volume = 0u;
        if (game_volume < attract_volume) attract_volume = game_volume;
        (void)call2(FN_SET_VOLUME, 0x4Au, (attract_volume << 8) | game_volume);
    }

    if (callback_arg != 0u) {
        uint32_t a1 = (W(0x8020FF64u) & 2u) == 0u ? 2u : 1u;
        callback2(callback, mode == 0 ? game_volume : attract_volume, a1);
    }
    W(0x8020FF64u) |= 2u;
    (void)call0(mode == 0 ? FN_DCS_PING : FN_DCS_PING2);
    gdl_guest_frame_release();
    (void)frame;
}

static uint64_t dcs_ui_speaker_sx32(uint32_t value)
{
    return (uint64_t)(int64_t)(int32_t)value;
}

static int32_t dcs_ui_speaker_half_row(uint32_t value)
{
    const uint32_t biased = value + (value >> 31);
    if ((biased & 0x80000000u) == 0u) return (int32_t)(biased >> 1);
    return (int32_t)~((~biased) >> 1);
}

static uint64_t dcs_ui_speaker_call_at(gaddr target, uint64_t args[4],
                                       gaddr return_pc, gaddr frame,
                                       uint64_t *s0, uint64_t *s1, uint64_t *s2)
{
    gdl_guest_regs regs = { 0 };
    for (unsigned i = 0; i < 4u; ++i) regs.a64[i] = args[i];
    regs.a64_mask = 0x0Fu;
    regs.capture_a64 = 1u;
    regs.use_s0_64 = 1u;
    regs.s0_64 = *s0;
    regs.use_s1_64 = 1u;
    regs.s1_64 = *s1;
    (void)s2; /* S2 is ABI-preserved; the available call bridge captures S0/S1. */
    gdl_guest_call_at(target, &regs, gdl_guest_entry_r2(), return_pc, frame);
    for (unsigned i = 0; i < 4u; ++i) args[i] = regs.a64[i];
    *s0 = regs.s0_64;
    *s1 = regs.s1_64;
    return regs.v0_64;
}

/* 0x800D9DE0: the ROM's left/right speaker operator test. */
int32_t StAudioSpeakerTest(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x38u);
    const gaddr command = frame + 0x10u;
    uint64_t args[4] = {
        gdl_guest_gpr_read64(4u), gdl_guest_gpr_read64(5u),
        gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u)
    };
    const uint64_t caller_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t caller_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t caller_s2 = gdl_guest_gpr_read64(18u);
    const uint64_t caller_s3 = gdl_guest_gpr_read64(19u);
    const uint64_t caller_s4 = gdl_guest_gpr_read64(20u);
    const uint64_t caller_s5 = gdl_guest_gpr_read64(21u);
    const uint64_t caller_s6 = gdl_guest_gpr_read64(22u);
    const uint64_t caller_ra = gdl_guest_gpr_read64(31u);
    uint64_t live_s0 = caller_s0;
    uint64_t live_s1 = caller_s1;
    uint64_t live_s2 = caller_s2;
    int32_t result = -1;
    uint64_t v0;

    args[0] = dcs_ui_speaker_sx32(0xFFFFFFFFu);
    args[1] = dcs_ui_speaker_sx32((uint32_t)dcs_ui_speaker_half_row(W(0x8021D31Cu)));
    args[2] = dcs_ui_speaker_sx32(0x8013F7B0u);
    args[3] = 0x1800u;
    (void)dcs_ui_speaker_call_at(FN_TEXT_AT, args, 0x800D9E2Cu, frame,
                                 &live_s0, &live_s1, &live_s2);

    args[0] = 0u;
    (void)dcs_ui_speaker_call_at(FN_DELAY, args, 0x800D9E34u, frame,
                                 &live_s0, &live_s1, &live_s2);
    v0 = dcs_ui_speaker_call_at(FN_LOAD_COMPLETE, args, 0x800D9E3Cu, frame,
                                &live_s0, &live_s1, &live_s2);
    if ((int64_t)v0 < 0) goto done;

    W(0x8020FF8Cu) = 0x800D8D94u;
    live_s0 = dcs_ui_speaker_sx32(0x8020FF70u);
    args[0] = dcs_ui_speaker_sx32(0x8013F87Cu);
    args[1] = live_s0;
    args[2] = 1u;
    v0 = dcs_ui_speaker_call_at(FN_BANK_LOAD, args, 0x800D9E68u, frame,
                                &live_s0, &live_s1, &live_s2);
    if (v0 != 0u) goto done;
    do {
        if ((W(0x8021D294u) & 0xFu) == 0u)
            gdl_hw_write8(0xA4207000u, 0u);
    } while (W(0x8020FF84u) == 0u);

    if (W(0x8020FF84u) != 1u) {
        args[0] = dcs_ui_speaker_sx32(0xFFFFFFFFu);
        args[1] = dcs_ui_speaker_sx32((uint32_t)dcs_ui_speaker_half_row(W(0x8021D31Cu)));
        args[2] = dcs_ui_speaker_sx32(0x8013F7D8u);
        args[3] = 0x1000u;
        (void)dcs_ui_speaker_call_at(FN_TEXT_AT, args, 0x800D9EFCu, frame,
                                     &live_s0, &live_s1, &live_s2);
        for (;;) {
            args[0] = 0x00600000u;
            v0 = dcs_ui_speaker_call_at(FN_SWITCH_READ, args, 0x800D9F04u, frame,
                                        &live_s0, &live_s1, &live_s2);
            if (((uint32_t)v0 & 0x00600000u) != 0u) break;
            args[0] = 0u;
            (void)dcs_ui_speaker_call_at(FN_DELAY, args, 0x800D9F18u, frame,
                                         &live_s0, &live_s1, &live_s2);
        }
        goto done;
    }

    args[0] = dcs_ui_speaker_sx32(0xFFFFFFFFu);
    args[1] = dcs_ui_speaker_sx32((uint32_t)dcs_ui_speaker_half_row(W(0x8021D31Cu)));
    args[2] = dcs_ui_speaker_sx32(0x8013F7ECu);
    args[3] = 0x0800u;
    (void)dcs_ui_speaker_call_at(FN_TEXT_AT, args, 0x800D9F44u, frame,
                                 &live_s0, &live_s1, &live_s2);
    args[0] = 0x4Au;
    v0 = dcs_ui_speaker_call_at(FN_GET_VOLUME, args, 0x800D9F4Cu, frame,
                                &live_s0, &live_s1, &live_s2);
    if (((uint32_t)v0 & 0xFFu) == 0u) {
        GPTR(uint16_t, command)[0] = 0x55AAu;
        GPTR(uint16_t, command)[1] = 0x40BFu;
        args[0] = dcs_ui_speaker_sx32(command);
        args[1] = 2u;
        if (dcs_ui_speaker_call_at(FN_DCS_SEND, args, 0x800D9F70u, frame,
                                   &live_s0, &live_s1, &live_s2) == 0u)
            goto done;
    } else {
        /* The raw BNEZ delay slot sets A0 to the command buffer before JAL ping. */
        args[0] = dcs_ui_speaker_sx32(command);
        if (dcs_ui_speaker_call_at(FN_DCS_PING, args, 0x800D9F88u, frame,
                                   &live_s0, &live_s1, &live_s2) != 0u)
            goto done;
    }

    args[0] = 0x8800u;
    (void)dcs_ui_speaker_call_at(0x800C96D4u, args, 0x800D9F98u, frame,
                                 &live_s0, &live_s1, &live_s2);
    live_s1 = 0u;
    live_s2 = H(0x8020FF68u);

    for (;;) {
        args[0] = 0x00600000u;
        v0 = dcs_ui_speaker_call_at(FN_SWITCH_READ, args, 0x800D9FBCu, frame,
                                    &live_s0, &live_s1, &live_s2);
        if (((uint32_t)v0 & 0x00600000u) != 0u) {
            (void)dcs_ui_speaker_call_at(FN_DCS_STOP, args, 0x800DA0B4u, frame,
                                         &live_s0, &live_s1, &live_s2);
            (void)dcs_ui_speaker_call_at(FN_DCS_BANKS_CLEAR, args, 0x800DA0BCu, frame,
                                         &live_s0, &live_s1, &live_s2);
            args[0] = dcs_ui_speaker_sx32(0xFFFFFFFFu);
            (void)dcs_ui_speaker_call_at(FN_SWITCH_READ, args, 0x800DA0C4u, frame,
                                         &live_s0, &live_s1, &live_s2);
            result = 0;
            goto done;
        }

        const uint32_t phase = (uint32_t)live_s1 & 0x1Fu;
        live_s0 = phase;
        if (((uint32_t)live_s1 & 0x0Fu) == 0u) {
            const int32_t row = dcs_ui_speaker_half_row(W(0x8021D31Cu));
            args[0] = 1u;
            args[1] = dcs_ui_speaker_sx32((uint32_t)row);
            args[2] = dcs_ui_speaker_sx32(W(0x8021D324u) - 2u);
            (void)dcs_ui_speaker_call_at(FN_TEXT_CLEAR, args, 0x800D9FF4u, frame,
                                         &live_s0, &live_s1, &live_s2);
        }

        if (phase == 0u) {
            const int32_t row = dcs_ui_speaker_half_row(W(0x8021D31Cu));
            args[0] = 4u;
            args[1] = dcs_ui_speaker_sx32((uint32_t)row);
            args[2] = dcs_ui_speaker_sx32(0x8013F894u);
            args[3] = 0x1C00u;
            (void)dcs_ui_speaker_call_at(FN_TEXT_AT, args, 0x800DA024u, frame,
                                         &live_s0, &live_s1, &live_s2);
            GPTR(uint16_t, command)[0] = (uint16_t)live_s2;
            GPTR(uint16_t, command)[1] = 0xFF00u;
            GPTR(uint16_t, command)[2] = 0x8000u;
            args[0] = dcs_ui_speaker_sx32(command);
            args[1] = 3u;
            if (dcs_ui_speaker_call_at(FN_DCS_SEND, args, 0x800DA040u, frame,
                                       &live_s0, &live_s1, &live_s2) != 3u)
                goto done;
        } else if (phase == 0x10u) {
            const int32_t row = dcs_ui_speaker_half_row(W(0x8021D31Cu));
            args[0] = dcs_ui_speaker_sx32(W(0x8021D324u) - 10u);
            args[1] = dcs_ui_speaker_sx32((uint32_t)row);
            args[2] = dcs_ui_speaker_sx32(0x8013F89Cu);
            args[3] = 0x1C00u;
            (void)dcs_ui_speaker_call_at(FN_TEXT_AT, args, 0x800DA074u, frame,
                                         &live_s0, &live_s1, &live_s2);
            GPTR(uint16_t, command)[0] = (uint16_t)(live_s2 + 1u);
            GPTR(uint16_t, command)[1] = 0xFFFFu;
            GPTR(uint16_t, command)[2] = 0x8000u;
            args[0] = dcs_ui_speaker_sx32(command);
            args[1] = 3u;
            if (dcs_ui_speaker_call_at(FN_DCS_SEND, args, 0x800DA094u, frame,
                                       &live_s0, &live_s1, &live_s2) != 3u)
                goto done;
        }

        /* 0x800DA04C is the delay slot of the phase != 0x10 branch. */
        if (phase != 0x10u)
            args[2] = dcs_ui_speaker_sx32(0x80140000u);

        args[0] = 3u;
        (void)dcs_ui_speaker_call_at(FN_DELAY, args, 0x800DA0A4u, frame,
                                     &live_s0, &live_s1, &live_s2);
        live_s1 = dcs_ui_speaker_sx32((uint32_t)live_s1 + 1u);
    }

done:
    gdl_guest_frame_release();
    for (unsigned i = 0; i < 4u; ++i) gdl_guest_gpr_out_set(4u + i, args[i]);
    gdl_guest_gpr_out_set(16u, dcs_ui_speaker_sx32((uint32_t)caller_s0));
    gdl_guest_gpr_out_set(17u, dcs_ui_speaker_sx32((uint32_t)caller_s1));
    gdl_guest_gpr_out_set(18u, dcs_ui_speaker_sx32((uint32_t)caller_s2));
    gdl_guest_gpr_out_set(19u, dcs_ui_speaker_sx32((uint32_t)caller_s3));
    gdl_guest_gpr_out_set(20u, dcs_ui_speaker_sx32((uint32_t)caller_s4));
    gdl_guest_gpr_out_set(21u, dcs_ui_speaker_sx32((uint32_t)caller_s5));
    gdl_guest_gpr_out_set(22u, dcs_ui_speaker_sx32((uint32_t)caller_s6));
    gdl_guest_gpr_out_set(31u, dcs_ui_speaker_sx32((uint32_t)caller_ra));
    return result;
}

/* 0x800DA108: fatal stop.  The original is "BREAK 0; J 0x800DA108; NOP": it raises the
 * BREAK exception with every register still the caller's, and if a handler ever resumed at
 * EPC+4 the jump would raise it again, so the routine never returns. */
void dcs_driver_800da108(void)
{
    enum { BREAK_PC = 0x800DA108u, BREAK_0 = 0x0000000Du, LIVE_GPRS = 0xFFFFFFFEu };
    uint64_t live[32] = { 0 };
    for (uint32_t reg = 1u; reg < 32u; ++reg)
        live[reg] = gdl_guest_gpr_read64(reg);
    for (;;)
        gdl_guest_break(BREAK_PC, BREAK_0, LIVE_GPRS, live);
}

/* 0x800DA160: interrupt/board setup performed after BootPost. */
void BootPost_helper_a160(void)
{
    const uint64_t caller_ra = gdl_guest_gpr_read64(31u);
    const gaddr sp = gdl_guest_frame(0x18u);
    GVAR(uint32_t, sp + 0x10u) = (uint32_t)caller_ra;
    dcs_ui_live l;
    dcs_ui_live_entry(&l);

    l.a[0] = 0x7F00u;
    const uint64_t old = dcs_ui_live_call(FN_OS_SETSR, &l, 0x800DA168u, sp);
    gdl_hw_write16(0xA4A00010u, 0x10u);
    const uint16_t control = (uint16_t)(gdl_hw_read16(0xA4A00010u) | 4u);
    gdl_hw_write16(0xA4A00010u, control);
    l.a[0] = old;
    l.a[1] = dcs_ui_live_sx32(0xA4A00010u);
    (void)dcs_ui_live_call(FN_OS_SETSR, &l, 0x800DA18Cu, sp); /* R2 still holds the old mask */

    gdl_hw_write8(0xA4200000u, 0x1Fu);
    l.r2 = 0x1Fu;
    (void)dcs_ui_live_call(FN_AUX_SETUP, &l, 0x800DA1A0u, sp);
    (void)dcs_ui_live_call(0x800CE5F4u, &l, 0x800DA1A8u, sp);
    gdl_hw_write8(0xA4207000u, 0);
    l.a[0] = 1000u;
    l.r2 = dcs_ui_live_sx32(0xA4207000u);
    (void)dcs_ui_live_call(0x80010F40u, &l, 0x800DA1C0u, sp);
    (void)dcs_ui_live_call(FN_AUX_POLL, &l, 0x800DA1C8u, sp);
    (void)dcs_ui_live_call(FN_AUX_RESET, &l, 0x800DA1D0u, sp);
    l.a[0] = 0u;
    (void)dcs_ui_live_call(FN_AUX_CLOSE, &l, 0x800DA1D8u, sp);
    (void)dcs_ui_live_call(FN_AUX_ENABLE, &l, 0x800DA1E0u, sp);
    gdl_guest_frame_release();
}

/* 0x800DA1F4: set (mask >= 0) or clear (mask < 0, AND) IOASIC interrupt mask bits; 0 reads the mask.
 * The full 64-bit A0 is tested and returned, as in the original. */
int32_t dcs_driver_800da1f4(int32_t mask_arg)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)mask_arg;
    const uint64_t caller_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t caller_ra = gdl_guest_gpr_read64(31u);
    const gaddr sp = gdl_guest_frame(0x18u);
    GVAR(uint32_t, sp + 0x10u) = (uint32_t)caller_s0;
    GVAR(uint32_t, sp + 0x14u) = (uint32_t)caller_ra;
    dcs_ui_live l;
    dcs_ui_live_entry(&l);
    const uint64_t mask = l.a[0];
    if (mask == 0u) {
        const uint16_t current = H(0x8021D2C0u);
        gdl_guest_frame_release();
        return current;
    }
    l.s[0] = mask;
    l.a[0] = 0x7F00u;
    const uint64_t old = dcs_ui_live_call(FN_OS_SETSR, &l, 0x800DA214u, sp);
    if ((int64_t)mask < 0) H(0x8021D2C0u) &= (uint16_t)mask;
    else H(0x8021D2C0u) |= (uint16_t)mask;
    gdl_hw_write16(0xA4A00002u, H(0x8021D2C0u));
    l.a[0] = old;
    l.r2 = dcs_ui_live_sx32(0xA4A00002u);
    (void)dcs_ui_live_call(FN_OS_SETSR, &l, 0x800DA258u, sp);
    gdl_guest_frame_release();
    return (int32_t)mask;
}

/* 0x800DA274 body: update the watchdog/board-timeout interval; returns the previous one.
 * `l` is the live register state at entry; `ra` the return address saved in the frame. */
static uint64_t dcs_ui_da274_live(dcs_ui_live *l, uint64_t ra)
{
    const gaddr sp = gdl_guest_frame(0x20u);
    GVAR(uint32_t, sp + 0x10u) = (uint32_t)l->s[0];
    GVAR(uint32_t, sp + 0x14u) = (uint32_t)l->s[1];
    GVAR(uint32_t, sp + 0x18u) = (uint32_t)l->s[2];
    GVAR(uint32_t, sp + 0x1Cu) = (uint32_t)ra;
    const uint64_t value = l->a[0];
    const uint64_t old = dcs_ui_live_sx32(W(0x8020FFA4u));
    l->s[0] = value;
    l->s[1] = old;
    l->s[2] = dcs_ui_live_sx32(0x80210000u);
    if (value != 0u) {
        l->a[0] = 0x7F00u;
        const uint64_t irq = dcs_ui_live_call(FN_OS_SETSR, l, 0x800DA298u, sp);
        gdl_hw_write32(0xBFA001F8u, (uint32_t)value);
        gdl_hw_write32(0xBFA001F0u, (uint32_t)value);
        gdl_hw_write32(0xBFA000A0u, 0x20u);
        W(0x8020FFA4u) = (uint32_t)value;
        l->a[0] = irq;
        l->a[1] = dcs_ui_live_sx32(0xBFA000A0u);
        l->a[2] = dcs_ui_live_sx32(0xBFA001F8u);
        l->r2 = 0x20u;
        (void)dcs_ui_live_call(FN_OS_SETSR, l, 0x800DA2CCu, sp);
    }
    l->r2 = old;
    dcs_ui_live_restore_s(l, sp + 0x10u);
    gdl_guest_frame_release();
    return old;
}

/* 0x800DA274: update the watchdog/board-timeout interval (full 64-bit A0; 0 only reads it).
 * A0..A3 are left as the original leaves them (the entry values, or the state after the second
 * OSSetSR call): a raw caller such as DA2F8 passes them on to its next call. */
int32_t dcs_driver_800da274(int32_t value_arg)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    (void)value_arg;
    dcs_ui_live l;
    dcs_ui_live_entry(&l);
    const uint64_t old = dcs_ui_da274_live(&l, gdl_guest_gpr_read64(31u));
    for (unsigned i = 0u; i < 4u; ++i) gdl_guest_gpr_out_set(4u + i, l.a[i]);
    return (int32_t)old;
}

/* 0x800DA2F0: intentionally empty hook. */
void stub_dcs_driver_800da2f0(void) { }

/* 0x800DA2F8: initialize the IOASIC/board interface and reboot vector. */
void dcs_driver_800da2f8(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const uint64_t caller_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t caller_ra = gdl_guest_gpr_read64(31u);
    const gaddr sp = gdl_guest_frame(0x18u);
    GVAR(uint32_t, sp + 0x14u) = (uint32_t)caller_ra;
    GVAR(uint32_t, sp + 0x10u) = (uint32_t)caller_s0;
    dcs_ui_live l;
    dcs_ui_live_entry(&l);

    gdl_hw_write8(0xA4200000u, 0x0Fu);
    const uint64_t hook = dcs_ui_live_sx32(W(0xA0000010u));
    l.a[0] = dcs_ui_live_sx32(0xA0000000u);
    l.a[1] = hook;
    W(0x8021D2E0u) = 0xFFFFFFFFu;
    if (hook != 0u) {
        l.r2 = dcs_ui_live_sx32(W(0xA0000014u));
        if (l.r2 == 0u) {
            /* No reboot in progress: fill the board record and run the boot hook. */
            const uint32_t record = W(0xA000001Cu);
            if (record != 0u) {
                W(record + 0x24u) = 0xA4207000u;
                W(record + 0x28u) = 0xA2000000u;
                W(record + 0x2Cu) = 0xA4000000u;
                W(record + 0x30u) = 0xA8000000u;
                W(record + 0x34u) = 0xB0000000u;
                W(record + 0x38u) = 0x800F7854u;
                l.r2 = dcs_ui_live_sx32(0x800F7854u);
            }
            (void)dcs_ui_live_call((gaddr)hook, &l, 0x800DA37Cu, sp);
        }
        l.a[0] = 0x2Au;
        l.a[1] = 0u;
        (void)dcs_ui_live_call(0x800F7AACu, &l, 0x800DA388u, sp);
    }

    const uint8_t irq_enable = (uint8_t)(gdl_hw_read8(0xA4204000u) | 0x0Fu);
    gdl_hw_write8(0xA4204000u, irq_enable);
    l.a[0] = 0x24u;
    l.a[1] = dcs_ui_live_sx32(0x800DA6C4u);
    l.r2 = irq_enable;
    (void)dcs_ui_live_call(0x800F7AACu, &l, 0x800DA3B0u, sp);

    /* Nested DA274(100000), entered from the JAL at 0x800DA3BC with this frame's state. */
    l.a[0] = 100000u;
    (void)dcs_ui_da274_live(&l, 0x800DA3C4u);

    gdl_hw_write32(0xBFA001F4u, 1u);
    W(0x8021D2CCu) = 0x8014BAFCu;
    l.a[0] = dcs_ui_live_sx32(0xDEADBEEFu);
    l.a[1] = dcs_ui_live_sx32(0x80220000u);
    l.r2 = dcs_ui_live_sx32(0x80126170u);
    if (W(0x80126170u) == 0xDEADBEEFu) {
        l.r2 = dcs_ui_live_sx32(W(0x80126174u));
        if (l.r2 != 0u) W(0x8021D2CCu) = (uint32_t)l.r2;
    }
    (void)dcs_ui_live_call(FN_AUX_INSTALL, &l, 0x800DA408u, sp);

    const uint64_t magic = dcs_ui_live_sx32(0xC0EDBABEu);
    l.s[0] = dcs_ui_live_sx32(W(0x80000400u)) ^ magic; /* full 64-bit XOR in the delay slot */
    W(0x80000400u) = 0xC0EDBABEu;
    l.r2 = dcs_ui_live_sx32(0x80000000u);
    (void)dcs_ui_live_call(0x800DA2F0u, &l, 0x800DA424u, sp);

    const uint32_t mask = gdl_hw_read32(0xBFA000E4u) | 0x003F001Fu;
    gdl_hw_write32(0xBFA000E4u, mask);
    l.a[0] = 0x2Cu;
    l.a[1] = 0u;
    l.a[2] = dcs_ui_live_sx32(0xBFA000E4u);
    l.r2 = dcs_ui_live_sx32(mask);
    (void)dcs_ui_live_call(0x800F7AACu, &l, 0x800DA450u, sp);
    l.a[0] = l.s[0];
    (void)dcs_ui_live_call(FN_AUX_RETURN, &l, 0x800DA458u, sp);
    gdl_guest_frame_release();
}

/* 0x800DA470: invoke the board reset and return-to-game hooks. */
void dcs_driver_800da470(void)
{
    call0(0x800C8864u);
    call0(0x80010000u);
}

/* 0x800DA494: clear state, give the display 40 ticks, and enter the installed
 * reboot callback. */
void dcs_driver_800da494(void)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (by hand: the test name differs from the C name) */
    const uint64_t caller_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t caller_s1 = gdl_guest_gpr_read64(17u);
    const uint64_t caller_ra = gdl_guest_gpr_read64(31u);
    const gaddr sp = gdl_guest_frame(0x20u);
    GVAR(uint32_t, sp + 0x18u) = (uint32_t)caller_ra;
    GVAR(uint32_t, sp + 0x14u) = (uint32_t)caller_s1;
    GVAR(uint32_t, sp + 0x10u) = (uint32_t)caller_s0;
    dcs_ui_live l;
    dcs_ui_live_entry(&l);

    (void)dcs_ui_live_call(0x800CC0DCu, &l, 0x800DA4A0u, sp);
    l.a[0] = 0u;
    (void)dcs_ui_live_call(0x800CAA60u, &l, 0x800DA4A8u, sp);
    l.a[0] = 0x7F00u;
    (void)dcs_ui_live_call(FN_OS_SETSR, &l, 0x800DA4B0u, sp);

    l.s[1] = dcs_ui_live_sx32(0xA4207000u);
    W(0x80000468u) = (uint32_t)-42;
    W(0x80000404u) = 0;
    l.r2 = dcs_ui_live_sx32((uint32_t)-42);
    for (uint32_t tick = 0u; tick < 40u; ++tick) {
        gdl_hw_write8(0xA4207000u, 0);
        l.s[0] = tick;
        l.a[0] = 0u;
        (void)dcs_ui_live_call(0x800DF110u, &l, 0x800DA4DCu, sp);
        l.r2 = tick + 1u < 40u; /* SLTI left in V0 for the next call */
    }
    l.s[0] = 40u;
    (void)dcs_ui_live_call(0x800C8864u, &l, 0x800DA4F4u, sp);
    (void)dcs_ui_live_call(0x80011F58u, &l, 0x800DA4FCu, sp);
    gdl_hw_write8(0xA4207000u, 0);
    l.a[0] = 0u;
    l.s[0] = dcs_ui_live_sx32(0x80220000u); /* LUI in the delay slot at 0x800DA518 */
    l.r2 = dcs_ui_live_sx32(0xA4207000u);
    (void)dcs_ui_live_call(0x800DB430u, &l, 0x800DA514u, sp);
    l.r2 = dcs_ui_live_sx32(W(0x8021D2DCu));
    if (l.r2 == 0u) {
        (void)dcs_ui_live_call(0xBFC00000u, &l, 0x800DA52Cu, sp); /* no reboot callback: boot ROM */
        l.r2 = dcs_ui_live_sx32(W(0x8021D2DCu));
    }
    if (l.r2 != 0u)
        (void)dcs_ui_live_call((gaddr)l.r2, &l, 0x800DA538u, sp);
    gdl_guest_frame_release();
}

/* 0x800DA554: clear the reboot result, then run the shared reset path. */
int32_t dcs_driver_800da554(void)
{
    const uint64_t caller_ra = gdl_guest_gpr_read64(31u);
    const gaddr sp = gdl_guest_frame(0x18u);
    GVAR(uint32_t, sp + 0x10u) = (uint32_t)caller_ra;
    dcs_ui_live l;
    dcs_ui_live_entry(&l);
    W(0x80011F50u) = 0;
    l.r2 = dcs_ui_live_sx32(0x80010000u); /* LUI of the cleared word */
    (void)dcs_ui_live_call(0x800DA494u, &l, 0x800DA560u, sp);
    gdl_guest_frame_release();
    return 0;
}

static uint64_t dcs_ui_sx32(uint32_t word)
{
    return (uint64_t)(int64_t)(int32_t)word;
}

static void dcs_ui_gpr_seed_a64(gdl_guest_regs *regs, const uint64_t a[4])
{
    for (unsigned i = 0; i < 4u; ++i) regs->a64[i] = a[i];
    regs->a64_mask = 15u;
    regs->capture_a64 = 1u;
}

static void dcs_ui_gpr_capture_a64(uint64_t a[4], const gdl_guest_regs *regs)
{
    for (unsigned i = 0; i < 4u; ++i) a[i] = regs->a64[i];
}

static void dcs_ui_gpr_publish_a64(const uint64_t a[4])
{
    for (unsigned i = 0; i < 4u; ++i) gdl_guest_gpr_out_set(4u + i, a[i]);
}

/* 0x800DA59C: advance the DCS timer and dispatch both optional tick callbacks. */
uint64_t dcs_driver_800da59c(void)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x20u);
    uint64_t live_a[4] = {
        gdl_guest_gpr_read64(4u), gdl_guest_gpr_read64(5u),
        gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u)
    };
    const uint32_t previous_count = W(0x8020FF9Cu);
    const int32_t initial_frequency = (int32_t)W(0x8021D300u);
    uint64_t live_s0 = gdl_guest_gpr_read64(16u);
    uint64_t live_s1 = 1000u;
    uint64_t count_entry_r2 = dcs_ui_sx32(0x80220000u);
    uint64_t count_result = count_entry_r2;
    uint64_t elapsed = 1000u;
    uint64_t result = 0;

    W(0x8021D2FCu)++;
    /* 0x800DA5B0 loads the previous count into A0; A1-A3 remain live. */
    live_a[0] = dcs_ui_sx32(previous_count);
    if (previous_count != 0u && initial_frequency != 0) {
        /* 0x800DA5D4 reloads the frequency into S0 only on this path. */
        live_s0 = dcs_ui_sx32((uint32_t)initial_frequency);
        gdl_guest_regs first_count = { 0 };
        dcs_ui_gpr_seed_a64(&first_count, live_a);
        first_count.use_s0_64 = 1u;
        first_count.s0_64 = live_s0;
        first_count.use_s1_64 = 1u;
        first_count.s1_64 = live_s1;
        gdl_guest_call_at(0x80010FBCu, &first_count,
                          dcs_ui_sx32(0x80220000u),
                          0x800DA5E8u, frame);
        dcs_ui_gpr_capture_a64(live_a, &first_count);
        live_s0 = first_count.s0_64;
        live_s1 = first_count.s1_64;

        /* The raw body reloads this global after the first CP0 call. */
        const uint32_t sampled_previous = W(0x8020FF9Cu);
        const int32_t scale_source = (int32_t)W(0x8021D300u);
        const uint32_t now = first_count.v0;
        const uint32_t delta = now - sampled_previous;
        const int64_t product = (int64_t)scale_source * (int64_t)0x431BDE83u;
        const uint32_t high = (uint32_t)((uint64_t)product >> 32);
        const int32_t scale = scale_source / 2000000;

        /* Raw SRA/MFHI leave sign-extended word results in A0 and A2. */
        live_a[0] = scale_source < 0 ? UINT64_MAX : 0u;
        live_a[2] = dcs_ui_sx32(high);
        if (scale == 0) __builtin_trap();
        elapsed = dcs_ui_sx32(delta / (uint32_t)scale);
        live_s1 = elapsed;
        count_entry_r2 = dcs_ui_sx32(delta);
    }

    gdl_guest_regs second_count = { 0 };
    dcs_ui_gpr_seed_a64(&second_count, live_a);
    second_count.use_s0_64 = 1u;
    second_count.s0_64 = live_s0;
    second_count.use_s1_64 = 1u;
    second_count.s1_64 = live_s1;
    gdl_guest_call_at(0x80010FBCu, &second_count, count_entry_r2,
                      0x800DA624u, frame);
    dcs_ui_gpr_capture_a64(live_a, &second_count);
    live_s0 = second_count.s0_64;
    live_s1 = second_count.s1_64;
    count_result = second_count.v0_64;

    /* The raw JAL delay slot publishes the CP0 result before DcsSetTimer. */
    W(0x8020FF9Cu) = second_count.v0;
    live_a[0] = live_s1; /* 0x800DA628: move A0,S1 */
    {
        gdl_guest_regs timer_regs = { 0 };
        dcs_ui_gpr_seed_a64(&timer_regs, live_a);
        timer_regs.use_s0_64 = 1u;
        timer_regs.s0_64 = live_s0;
        timer_regs.use_s1_64 = 1u;
        timer_regs.s1_64 = live_s1;
        gdl_guest_call_at(0x800C90E0u, &timer_regs, count_result,
                          0x800DA634u, frame);
        dcs_ui_gpr_capture_a64(live_a, &timer_regs);
        live_s0 = timer_regs.s0_64;
        live_s1 = timer_regs.s1_64;
        elapsed = live_s1;
    }

    if (W(0x8020FFA8u) != 0u) {
        const gaddr tick = (gaddr)W(0x8020FFA8u);
        W(tick)++;
    }

    if (W(0x8021D310u) != 0u) {
        gdl_guest_regs first_callback_regs = { 0 };
        dcs_ui_gpr_seed_a64(&first_callback_regs, live_a);
        first_callback_regs.use_s0_64 = 1u;
        first_callback_regs.s0_64 = live_s0;
        first_callback_regs.use_s1_64 = 1u;
        first_callback_regs.s1_64 = elapsed;
        const gaddr callback = (gaddr)W(0x8021D310u);
        gdl_guest_call_at(callback, &first_callback_regs,
                          dcs_ui_sx32(callback),
                          0x800DA66Cu, frame);
        dcs_ui_gpr_capture_a64(live_a, &first_callback_regs);
        live_s0 = first_callback_regs.s0_64;
        elapsed = first_callback_regs.s1_64;
    } else if ((W(0x8021D2FCu) & 0xFu) == 0u) {
        W(0x8021D294u)++;
    }

    if (W(0x8021D3CCu) != 0u) {
        gdl_guest_regs second_callback_regs = { 0 };
        dcs_ui_gpr_seed_a64(&second_callback_regs, live_a);
        second_callback_regs.use_s0_64 = 1u;
        second_callback_regs.s0_64 = live_s0;
        second_callback_regs.use_s1_64 = 1u;
        second_callback_regs.s1_64 = elapsed;
        const gaddr callback = (gaddr)W(0x8021D3CCu);
        gdl_guest_call_at(callback, &second_callback_regs,
                          dcs_ui_sx32(callback),
                          0x800DA6ACu, frame);
        dcs_ui_gpr_capture_a64(live_a, &second_callback_regs);
        result = second_callback_regs.v0_64;
    }

    gdl_guest_frame_release();
    dcs_ui_gpr_publish_a64(live_a);
    return result;
}

/* 0x800DA6C4: acknowledge the board's periodic interrupt and run its tick. */
void dcs_driver_800da6c4(void)
{
    (void)gdl_guest_frame(0x18u);
    if ((gdl_hw_read32(0xBFA00090u) & 0x00200000u) != 0) {
        gaddr tick = W(0x8021D2F8u);
        gdl_hw_write32(0xBFA000A0u, 0x20u);
        (void)call1(tick ? tick : 0x800DA59Cu, 1u);
    }
    gdl_guest_frame_release();
}

/* 0x800DA728 body: append `node` (A1) to the singly linked queue `list` (A0) under the interrupt
 * mask.  Returns the list head when the node was already queued (and repairs its back link), the
 * node's previous queue when it is linked elsewhere, else 0.  `l` is the live state at entry. */
static uint64_t dcs_ui_da728_live(dcs_ui_live *l, uint64_t ra)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW s0 s1 s2 of 0x800DA728 (this body also runs inline from prc_q_ast) */
    const gaddr sp = gdl_guest_frame(0x20u);
    GVAR(uint32_t, sp + 0x18u) = (uint32_t)l->s[2];
    GVAR(uint32_t, sp + 0x14u) = (uint32_t)l->s[1];
    GVAR(uint32_t, sp + 0x10u) = (uint32_t)l->s[0];
    GVAR(uint32_t, sp + 0x1Cu) = (uint32_t)ra;
    const uint64_t list = l->a[0];
    const uint64_t node = l->a[1];
    l->s[2] = list;
    l->s[1] = node;
    l->s[0] = 0u;
    if (node == 0u || list == 0u) {
        l->r2 = 0u;
        dcs_ui_live_restore_s(l, sp + 0x10u);
        gdl_guest_frame_release();
        return 0u;
    }
    l->r2 = 0u;
    l->a[0] = 0x7F00u;
    const uint64_t irq = dcs_ui_live_call(FN_OS_SETSR, l, 0x800DA774u, sp);
    const uint64_t queued = dcs_ui_live_sx32(W((gaddr)node + 4u));
    if (queued != 0u) {
        l->r2 = queued ^ list;
        if (l->r2 != 0u) l->s[0] = queued;
    } else {
        uint64_t tail = list;
        for (;;) {
            const uint64_t next = dcs_ui_live_sx32(W((gaddr)tail));
            l->r2 = next;
            if (next == node) {
                W((gaddr)next + 4u) = (uint32_t)list;
                l->s[0] = list;
                break;
            }
            if (next == 0u) {
                W((gaddr)node) = 0u;
                W((gaddr)node + 4u) = (uint32_t)list;
                W((gaddr)tail) = (uint32_t)node;
                l->s[0] = 0u;
                break;
            }
            tail = next;
        }
    }
    l->a[0] = irq;
    (void)dcs_ui_live_call(FN_OS_SETSR, l, 0x800DA7B0u, sp);
    const uint64_t result = l->s[0];
    l->r2 = result;
    dcs_ui_live_restore_s(l, sp + 0x10u);
    gdl_guest_frame_release();
    return result;
}

/* 0x800DA728: append a node to the singly linked queue under the interrupt mask. */
int64_t dcs_driver_800da728(uint64_t list_arg, uint64_t node_arg)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    (void)list_arg;
    (void)node_arg;
    dcs_ui_live l;
    dcs_ui_live_entry(&l);
    return (int64_t)dcs_ui_da728_live(&l, gdl_guest_gpr_read64(31u));
}

/* 0x800DA83C: drain the AST callback list, allowing callbacks to replace its head. */
uint64_t dcs_driver_800da83c(uint64_t old_mask, uint64_t new_mask,
                             uint64_t raw_a2, uint64_t raw_a3)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x38u);
    /* Preserve the caller return PC from the raw prologue's frame slot. */
    W(frame + 0x30u) = (uint32_t)gdl_guest_gpr_read64(31u);
    const gaddr saved_head = frame + 0x10u;
    uint32_t head = W(0x80258060u);
    uint64_t live_a3 = raw_a3;
    uint64_t live_s0 = dcs_ui_sx32(0u);
    uint64_t live_s1 = 0u;
    uint64_t live_a[4] = { old_mask, new_mask,
                           dcs_ui_sx32(0x80260000u), raw_a3 };

    /* Raw instruction 0x800DA83C overwrites A2 immediately; A3 survives. */
    (void)raw_a2;

    W(0x8021D2B4u) = W(0x8021D2A4u);
    W(saved_head) = head;
    if (head == 0u) {
        live_a[0] = 0u;
        gdl_guest_frame_release();
        dcs_ui_gpr_publish_a64(live_a);
        return (uint64_t)(int64_t)(int32_t)0x80220000u;
    }

    for (;;) {
        const gaddr node = (gaddr)W(saved_head);
        const gaddr next = (gaddr)W(node);
        const gaddr fn = (gaddr)W(node + 8u);
        const uint64_t callback_arg = (uint64_t)(int64_t)(int32_t)W(node + 12u);

        live_a[0] = dcs_ui_sx32(node);
        live_a[1] = dcs_ui_sx32(node);
        live_a[2] = dcs_ui_sx32(0x80260000u);

        W(0x80258060u) = next;
        W(node) = 0u;
        W(node + 4u) = 0u;
        W(0x8020FFA0u) = fn;
        if (fn != 0u) {
            gdl_guest_regs status_regs = { 0 };
            status_regs.a64[0] = new_mask;
            status_regs.a64[1] = (uint64_t)(int64_t)(int32_t)node;
            status_regs.a64[2] = (uint64_t)(int64_t)(int32_t)0x80260000u;
            status_regs.a64[3] = live_a3;
            status_regs.a64_mask = 15u;
            status_regs.capture_a64 = 1u;
            status_regs.use_s0_64 = 1u;
            status_regs.s0_64 = dcs_ui_sx32(fn);
            status_regs.use_s1_64 = 1u;
            status_regs.s1_64 = callback_arg;
            gdl_guest_call_at(FN_OS_SETSR, &status_regs,
                              (uint64_t)(int64_t)(int32_t)node,
                              0x800DA8CCu, frame);
            dcs_ui_gpr_capture_a64(live_a, &status_regs);
            live_s0 = status_regs.s0_64;
            live_s1 = status_regs.s1_64;
            live_a3 = live_a[3];
            gaddr callback_fn = (gaddr)live_s0;
            uint64_t callback_entry_r2 = live_s0;
            if (W(0x8020FFA0u) != callback_fn) {
                gdl_guest_regs fatal_regs = { 0 };
                fatal_regs.a64[0] = (uint64_t)(int64_t)(int32_t)0x8014AF14u;
                fatal_regs.a64[1] = live_a[1];
                fatal_regs.a64[2] = live_a[2];
                fatal_regs.a64[3] = live_a[3];
                fatal_regs.a64_mask = 15u;
                fatal_regs.capture_a64 = 1u;
                fatal_regs.use_s0_64 = 1u;
                fatal_regs.s0_64 = live_s0;
                fatal_regs.use_s1_64 = 1u;
                fatal_regs.s1_64 = live_s1;
                gdl_guest_call_at(0x800116D0u, &fatal_regs,
                                  (uint64_t)(int64_t)(int32_t)W(0x8020FFA0u),
                                  0x800DA8E0u, frame);
                callback_entry_r2 = fatal_regs.v0_64;
                dcs_ui_gpr_capture_a64(live_a, &fatal_regs);
                live_s0 = fatal_regs.s0_64;
                live_s1 = fatal_regs.s1_64;
                callback_fn = (gaddr)live_s0;
            }
            {
                gdl_guest_regs callback_regs = { 0 };
                callback_regs.a64[0] = callback_arg;
                callback_regs.a64[1] = live_a[1];
                callback_regs.a64[2] = live_a[2];
                callback_regs.a64[3] = live_a[3];
                callback_regs.a64_mask = 15u;
                callback_regs.capture_a64 = 1u;
                callback_regs.use_s1_64 = 1u;
                callback_regs.s1_64 = callback_arg;
                callback_regs.use_s0_64 = 1u;
                callback_regs.s0_64 = live_s0;
                gdl_guest_call_at(callback_fn, &callback_regs, callback_entry_r2,
                                  0x800DA8E8u, frame);
                dcs_ui_gpr_capture_a64(live_a, &callback_regs);
                live_s0 = callback_regs.s0_64;
                live_s1 = callback_regs.s1_64;
                gdl_guest_regs restore_regs = { 0 };
                restore_regs.a64[0] = old_mask;
                restore_regs.a64[1] = callback_regs.a64[1];
                restore_regs.a64[2] = callback_regs.a64[2];
                restore_regs.a64[3] = callback_regs.a64[3];
                restore_regs.a64_mask = 15u;
                restore_regs.capture_a64 = 1u;
                restore_regs.use_s0_64 = 1u;
                restore_regs.s0_64 = live_s0;
                restore_regs.use_s1_64 = 1u;
                restore_regs.s1_64 = live_s1;
                gdl_guest_call_at(FN_OS_SETSR, &restore_regs,
                                  callback_regs.v0_64,
                                  0x800DA8F0u, frame);
                dcs_ui_gpr_capture_a64(live_a, &restore_regs);
                live_s0 = restore_regs.s0_64;
                live_s1 = restore_regs.s1_64;
                live_a[2] = dcs_ui_sx32(0x80260000u);
                live_a3 = live_a[3];
            }
        }

        head = W(0x80258060u);
        W(saved_head) = head;
        if (head == 0u) break;
    }

    gdl_guest_frame_release();
    dcs_ui_gpr_publish_a64(live_a);
    return 0;
}

/* 0x800DA92C: service callback queues in a caller-owned table. */
void dcs_driver_800da92c(gaddr context)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    (void)gdl_guest_frame(0x30u);
    uint32_t *ctx = GPTR(uint32_t, context);
    gaddr *queue;
    int32_t index;
    W(0x8021D2B4u) = ctx[1];
restart:
    index = 0;
    queue = GPTR(gaddr, ctx[0]);
    while (index < (int32_t)ctx[5]) {
        for (;;) {
            gaddr node = *queue;
            if (node == 0) break;
            *queue = W(node);
            gaddr fn = W(node + 8u);
            uint32_t arg = W(node + 12u);
            W(node) = 0;
            W(node + 4u) = 0;
            if (fn != 0) {
                int32_t prior = *(int32_t *)GPTR(int32_t, ctx[2]);
                *(int32_t *)GPTR(int32_t, ctx[2]) = index;
                (void)call1(FN_OS_SETSR, ctx[4]);
                (void)callback1(fn, arg);
                (void)call1(FN_OS_SETSR, ctx[3]);
                *(int32_t *)GPTR(int32_t, ctx[2]) = prior;
                goto restart;
            }
        }
        ++index;
        queue += 4;
    }
    gdl_guest_frame_release();
}

/* 0x800DAA20: current AST/interrupt depth. */
uint32_t get_8021d2e0_aa20(void) { return W(0x8021D2E0u); }

/* Model DAACC's nested JAL to DA92C at its actual raw callsite. */
static void dcs_ui_daacc_capture_args(uint32_t old_mask, uint32_t new_mask,
                                      uint64_t args[4], uint32_t caller_ra,
                                      uint64_t *live_s0, uint64_t *live_s1)
{
    const gaddr frame = gdl_guest_frame(0x30u);
    W(frame + 0x10u) = 0x80258070u;
    W(frame + 0x14u) = W(0x8021D2B8u);
    W(frame + 0x18u) = 0x8021D2E0u;
    W(frame + 0x1Cu) = old_mask;
    W(frame + 0x20u) = new_mask;
    W(frame + 0x24u) = 1u;
    W(frame + 0x28u) = caller_ra;

    gdl_guest_regs regs = { 0 };
    regs.a64[0] = dcs_ui_sx32(frame + 0x10u);
    regs.a64[1] = dcs_ui_sx32(new_mask);
    regs.a64[2] = args[2];
    regs.a64[3] = args[3];
    regs.a64_mask = 15u;
    regs.capture_a64 = 1u;
    regs.use_s0_64 = 1u;
    regs.s0_64 = live_s0 ? *live_s0 : gdl_guest_gpr_read64(16u);
    regs.use_s1_64 = 1u;
    regs.s1_64 = live_s1 ? *live_s1 : gdl_guest_gpr_read64(17u);
    gdl_guest_call_at(0x800DA92Cu, &regs, 1u, 0x800DAB10u, frame);
    dcs_ui_gpr_capture_a64(args, &regs);
    if (live_s0) *live_s0 = regs.s0_64;
    if (live_s1) *live_s1 = regs.s1_64;
    gdl_guest_frame_release();
}

/* 0x800DAACC: configure the fixed eight-vector callback table. */
void dcs_driver_800daacc(uint32_t old_mask, uint32_t new_mask)
{
    uint64_t args[4] = {
        dcs_ui_sx32(old_mask), dcs_ui_sx32(new_mask),
        gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u)
    };
    uint64_t live_s0 = gdl_guest_gpr_read64(16u);
    uint64_t live_s1 = gdl_guest_gpr_read64(17u);
    dcs_ui_daacc_capture_args(old_mask, new_mask, args,
                              (uint32_t)gdl_guest_gpr_read64(31u),
                              &live_s0, &live_s1);
    dcs_ui_gpr_publish_a64(args);
    gdl_guest_gpr_out_set(16u, live_s0);
    gdl_guest_gpr_out_set(17u, live_s1);
}

/* 0x800DAB1C: build the common exception record from a saved CPU context. */
void dcs_driver_800dab1c(gaddr context, int32_t vector)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    (void)gdl_guest_frame(0x28u);
    int32_t i;
    gaddr record = 0x80000408u;
    uint32_t *ctx = GPTR(uint32_t, context);
    for (i = 2; i <= 32; ++i) W(record + 0x70u + (uint32_t)(i - 2) * 4u) = ctx[i * 2 - 2];
    W(record + 0x6Cu) = 0;
    W(record + 0xECu) = ctx[0x48];
    W(record + 0x50u) = ctx[0x3A];
    W(record + 0x54u) = W(0x80000024u);
    W(record + 0x58u) = call0(FN_STACK_SIZE);
    W(record + 0x5Cu) = W(record + 0x50u);
    W(record + 0x64u) = ctx[0x4A];
    W(record + 0x68u) = ctx[0x40];
    (void)call2(FN_EXCEPTION_REGISTER, record, W(0x8014AF28u + (uint32_t)vector * 4u));
    uint32_t fpu_control = gdl_hw_read32(0xBFA000B8u);
    W(0x80000404u) = record;
    W(record + 0xF0u) = fpu_control;
    (void)call0(FN_EXCEPTION_RETURN);
    gdl_guest_frame_release();
}

/* 0x800DACC8: current interrupt nesting count. */
uint32_t get_8021d2d0_acc8(void) { return W(0x8021D2D0u); }

/* 0x800DB07C: initialize the exception record from the saved CPU context. */
void dcs_driver_800db07c(gaddr context)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    int32_t i;
    gaddr record = 0x80000408u;
    uint32_t *ctx = GPTR(uint32_t, context);
    for (i = 2; i <= 32; ++i) W(record + 0x70u + (uint32_t)(i - 2) * 4u) = ctx[i * 2 - 2];
    W(record + 0x6Cu) = 0;
    W(record + 0xECu) = ctx[0x48];
    W(record + 0x50u) = ctx[0x3A];
    W(record + 0x54u) = W(0x80000024u);
    W(record + 0x58u) = call0(FN_STACK_SIZE);
    W(record + 0x5Cu) = W(record + 0x50u);
    W(record + 0xF0u) = ctx[0x46];
    W(record + 0x64u) = ctx[0x4Au];
    W(record + 0x68u) = ctx[0x40];
    W(0x80000404u) = call2(0x800DB038u, ctx[0x48], 0x80000468u);
}

/* 0x800DB038: index the 32-entry exception vector table. */
int64_t dcs_driver_800db038(uint64_t vector, gaddr out_index)
{
    uint32_t index = ((uint32_t)vector & 0x7Cu) >> 2;
    if (out_index != 0u) W(out_index) = index + 0x27u;
    return (int64_t)(int32_t)W(0x8014AFF0u + index * 4u);
}

/* 0x800DA7E8: set software interrupt pending bit 9 in CP0 Cause. */
uint32_t dcs_driver_800da7e8(void)
{
    uint32_t cause = gdl_guest_cp0_read32(13u) | 0x200u;
    gdl_guest_cp0_write32(13u, cause);
    return cause;
}

/* 0x800DA7FC: queue an AST record or call the installed two-argument hook. */
uint64_t dcs_driver_800da7fc(uint64_t node)
{
    (void)gdl_guest_frame(0x18u);
    gaddr hook = W(0x8021D2F4u);
    gdl_guest_regs regs = {0};
    regs.a64[0] = hook ? node : UINT64_C(0xFFFFFFFF80258060);
    regs.a64[1] = node;
    regs.a64_mask = 3u;
    gdl_guest_call(hook ? hook : 0x800DA728u, &regs);
    gdl_guest_frame_release();
    return regs.v0_64;
}

/* 0x800DAA2C: dispatch an AST through the installed callback or queue. */
uint64_t prc_q_ast(int64_t state_arg, int64_t argument_arg)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    (void)state_arg;
    (void)argument_arg;
    const uint64_t caller_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t caller_ra = gdl_guest_gpr_read64(31u);
    const gaddr sp = gdl_guest_frame(0x18u);
    GVAR(uint32_t, sp + 0x14u) = (uint32_t)caller_ra;
    GVAR(uint32_t, sp + 0x10u) = (uint32_t)caller_s0;
    dcs_ui_live l;
    dcs_ui_live_entry(&l);
    const int64_t state = (int64_t)l.a[0];
    uint64_t result;

    const uint64_t callback = dcs_ui_live_sx32(W(0x8021D2D4u));
    if (callback != 0u) {
        l.r2 = callback;
        result = dcs_ui_live_call((gaddr)callback, &l, 0x800DAA48u, sp);
    } else if (state < 0) {
        result = 1u;
    } else if (state > 0) {
        result = 2u;
    } else {
        /* Queue on the default AST list; S0 holds 2 from the two delay slots at the call. */
        l.s[0] = 2u;
        l.r2 = 0u;
        l.a[0] = dcs_ui_live_sx32(0x80258070u);
        result = dcs_ui_da728_live(&l, 0x800DAA7Cu) != 0u ? 3u : 0u;
    }
    l.s[0] = result;
    if (result == 0u) {
        l.r2 = 0u;
        if (dcs_ui_live_call(0x800DACC8u, &l, 0x800DAA90u, sp) == 0u) {
            l.r2 = dcs_ui_live_sx32(W(0x8021D2E0u));
            if ((int64_t)l.r2 < 0)
                (void)dcs_ui_live_call(0x800DA7E8u, &l, 0x800DAAB0u, sp);
        }
    }
    gdl_guest_frame_release();
    return result;
}

/* 0x800DAC04: dispatch the board's level-0x8000 interrupt vector. */
uint64_t dcs_driver_800dac04(uint64_t context, uint64_t live_a3)
{
    gaddr frame = gdl_guest_frame(0x20u); /* 0x800DAC04 frame */
    uint64_t live_a[4] = { context, gdl_guest_gpr_read64(5u), context, live_a3 };
    uint32_t status = gdl_hw_read32(0xBFA00090u);
    if ((status & 0x8000u) != 0u) {
        uint32_t control = gdl_hw_read32(0xBFA000E4u);
        uint32_t vector = (control & 0xE0u) >> 5;
        live_a[1] = vector;
        if (vector == 0u) {
            W(0x8020FFACu)++;
        } else {
            W(frame + 0x10u) = 0x80000000u;
            gaddr exception_base = W(frame + 0x10u);
            live_a[0] = dcs_ui_sx32(exception_base);
            W(exception_base + 0x30u) = W(0x8014AF28u + vector * 4u);
            gaddr dispatch = W(exception_base + 0x1Cu);
            uint32_t callback = dispatch == 0u ? 0u : W(dispatch + 0x18u);
            if (dispatch == 0u) {
                gdl_guest_regs fallback_regs = { 0 };
                live_a[0] = context;
                dcs_ui_gpr_seed_a64(&fallback_regs, live_a);
                gdl_guest_call_at(0x800DAB1Cu, &fallback_regs, 0u,
                                  0x800DAC94u, frame);
                dcs_ui_gpr_capture_a64(live_a, &fallback_regs);
            } else if (callback != 0u) {
                gdl_guest_regs regs = { 0 };
                live_a[0] = context;
                regs.a64[0] = context;
                regs.a64[1] = vector;
                regs.a64[2] = context;
                regs.a64[3] = live_a3;
                regs.a64_mask = 15u;
                regs.capture_a64 = 1u;
                gdl_guest_call_at(callback, &regs, dcs_ui_sx32(callback),
                                  0x800DAC84u, frame);
                dcs_ui_gpr_capture_a64(live_a, &regs);
            }
        }
        gdl_hw_write32(0xBFA000A0u, 0x8000u);
    }
    gdl_guest_frame_release();
    dcs_ui_gpr_publish_a64(live_a);
    return status & 0x8000u;
}


/* 0x800DACD4: dispatch deferred callbacks with the raw full-width S1 state. */
int64_t dcs_driver_800dacd4(uint64_t context)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const gaddr frame = gdl_guest_frame(0x20u);
    uint64_t live_a[4] = { context, gdl_guest_gpr_read64(5u),
                           gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u) };
    const uint64_t caller_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t caller_s1 = gdl_guest_gpr_read64(17u);
    uint64_t live_s0 = dcs_ui_sx32(W(0xA000001Cu));
    uint64_t live_s1 = context;

    if ((gaddr)live_s0 != 0u) {
        gdl_guest_regs cause_regs = { 0 };
        dcs_ui_gpr_seed_a64(&cause_regs, live_a);
        cause_regs.use_s0_64 = 1u;
        cause_regs.s0_64 = live_s0;
        cause_regs.use_s1_64 = 1u;
        cause_regs.s1_64 = live_s1;
        gdl_guest_call_at(0x800110C4u, &cause_regs, gdl_guest_entry_r2(),
                          0x800DACFCu, frame);
        dcs_ui_gpr_capture_a64(live_a, &cause_regs);
        live_s0 = cause_regs.s0_64;
        live_s1 = cause_regs.s1_64;

        if ((cause_regs.v0_64 & 0x4000u) != 0u) {
            const uint32_t first = W((gaddr)live_s0 + 0x1Cu);
            if (first != 0u) {
                gdl_guest_regs first_regs = { 0 };
                uint64_t first_args[4] = { 0u, live_a[1], live_a[2], live_a[3] };
                dcs_ui_gpr_seed_a64(&first_regs, first_args);
                first_regs.use_s0_64 = 1u;
                first_regs.s0_64 = live_s0;
                first_regs.use_s1_64 = 1u;
                first_regs.s1_64 = live_s1;
                gdl_guest_call_at(first, &first_regs, dcs_ui_sx32(first),
                                  0x800DAD1Cu, frame);
                dcs_ui_gpr_capture_a64(live_a, &first_regs);
                live_s0 = first_regs.s0_64;
                live_s1 = first_regs.s1_64;

                if (first_regs.v0_64 != 0u) {
                    const uint32_t second = W((gaddr)live_s0 + 0x18u);
                    gdl_guest_regs second_regs = { 0 };
                    uint64_t second_args[4] = { live_s1, live_a[1],
                                                live_a[2], live_a[3] };
                    dcs_ui_gpr_seed_a64(&second_regs, second_args);
                    second_regs.use_s0_64 = 1u;
                    second_regs.s0_64 = live_s0;
                    second_regs.use_s1_64 = 1u;
                    second_regs.s1_64 = live_s1;
                    gdl_guest_call_at(second, &second_regs,
                                      dcs_ui_sx32(second), 0x800DAD30u, frame);
                    dcs_ui_gpr_capture_a64(live_a, &second_regs);
                    live_s0 = second_regs.s0_64;
                    live_s1 = second_regs.s1_64;
                } else {
                    /* Raw DACD4 increments 0x8021D2EC when callback one returns zero. */
                    W(0x8021D2ECu)++;
                }
            }
        }
    }

    gdl_guest_frame_release();
    dcs_ui_gpr_publish_a64(live_a);
    gdl_guest_gpr_out_set(16u, caller_s0);
    gdl_guest_gpr_out_set(17u, caller_s1);
    return (int64_t)(int32_t)(gaddr)live_s0;
}

static uint64_t dcs_ui_guest_call_capture_args(gaddr fn, uint64_t args[4])
{
    gdl_guest_regs regs = { 0 };
    dcs_ui_gpr_seed_a64(&regs, args);
    gdl_guest_call(fn, &regs);
    dcs_ui_gpr_capture_a64(args, &regs);
    return regs.v0_64;
}

static uint64_t dcs_ui_guest_call_at_capture_args(gaddr fn, uint64_t args[4],
                                                  uint64_t entry_r2,
                                                  gaddr return_pc, gaddr frame)
{
    gdl_guest_regs regs = { 0 };
    dcs_ui_gpr_seed_a64(&regs, args);
    gdl_guest_call_at(fn, &regs, entry_r2, return_pc, frame);
    dcs_ui_gpr_capture_a64(args, &regs);
    return regs.v0_64;
}

static uint64_t dcs_ui_guest_call_at_capture_args_s(gaddr fn, uint64_t args[4],
                                                    uint64_t entry_r2,
                                                    gaddr return_pc, gaddr frame,
                                                    uint64_t s0, uint64_t s1,
                                                    uint64_t *out_s0,
                                                    uint64_t *out_s1)
{
    gdl_guest_regs regs = { 0 };
    dcs_ui_gpr_seed_a64(&regs, args);
    regs.use_s0_64 = 1u;
    regs.s0_64 = s0;
    regs.use_s1_64 = 1u;
    regs.s1_64 = s1;
    gdl_guest_call_at(fn, &regs, entry_r2, return_pc, frame);
    dcs_ui_gpr_capture_a64(args, &regs);
    if (out_s0) *out_s0 = regs.s0_64;
    if (out_s1) *out_s1 = regs.s1_64;
    return regs.v0_64;
}

/* 0x800DAD5C: service the interrupt-status vector table. */
void dcs_driver_800dad5c(uint64_t context)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    const gaddr ctx = (gaddr)context;
    const gaddr frame = gdl_guest_frame(0x40u);
    const uint32_t table = W(0x80000020u);
    const uint64_t entry_s0 = gdl_guest_gpr_read64(16u);
    const uint64_t entry_s1 = gdl_guest_gpr_read64(17u);
    uint64_t live_s0 = entry_s0;
    uint64_t live_s1 = entry_s1;
    uint64_t args[4] = { context, gdl_guest_gpr_read64(5u),
                         gdl_guest_gpr_read64(6u), gdl_guest_gpr_read64(7u) };
    uint32_t prior_depth = W(0x8021D2D0u);
    W(0x8021D2D8u)++;
    if (prior_depth == 0u) W(0x8021D2E8u) = W(ctx + 0x128u);
    W(frame + 0x10u) = table;
    W(0x8021D2D0u) = prior_depth + 1u;

    uint32_t first_vector = 0u;
    for (;;) {
        /* JAL DACD4's delay slot computes Cause & context->status before the
         * helper runs; it is the pending vector mask for this pass. */
        const uint32_t cause = (uint32_t)dcs_ui_guest_call_at_capture_args(
            0x800110C4u, args, (uint64_t)(prior_depth + 1u),
            0x800DADD8u, frame);
        const uint32_t pending = cause & W(ctx + 0x100u);
        /* DACD4 can leave callback-written A0..A3 live for the dispatch. */
        args[0] = context;
        live_s0 = pending;
        const uint32_t active = (uint32_t)dcs_ui_guest_call_at_capture_args_s(
            0x800DACD4u, args, cause, 0x800DADE8u, frame,
            live_s0, live_s1, &live_s0, &live_s1);

        if (active != 0u && (pending & 0x4000u) != 0u) {
            const uint32_t callback = W(table + 0x18u);
            args[2] = dcs_ui_sx32(table);
            if (callback == 0u) {
                W(0x8021D2D0u)--;
                gdl_guest_frame_release();
                dcs_ui_gpr_publish_a64(args);
                gdl_guest_gpr_out_set(16u, entry_s0);
                gdl_guest_gpr_out_set(17u, entry_s1);
                return;
            }
            live_s0 = dcs_ui_sx32(callback);
            (void)dcs_ui_guest_call_at_capture_args_s(
                callback, args, 0x4000u, 0x800DAE18u, frame,
                live_s0, live_s1, &live_s0, &live_s1);
            break;
        }

        int callback_invoked = 0;
        for (uint32_t index = first_vector; index < 8u; ++index) {
            const uint32_t bit = 0x100u << index;
            if (active != 0u && index == 6u) continue;
            if ((pending & bit) == 0u) continue;

            if (index < 2u) {
                const uint32_t cause = call0(0x800110C4u);
                const uint32_t cause_after = cause & ~bit;
                (void)call1(0x800110D4u, cause_after);
                args[0] = (uint64_t)(int64_t)(int32_t)cause_after;
                W(ctx + 0x120u) &= ~bit;
            }

            uint32_t callback = W(table + index * 4u);
            if ((bit & 0x400u) != 0u) {
                args[0] = context;
                (void)dcs_ui_guest_call_capture_args(0x800DAC04u, args);
            }

            if (callback != 0u) {
                (void)dcs_ui_guest_call_capture_args(callback, args);
                callback_invoked = 1;
            } else if (index >= 2u) {
                const uint32_t status = call0(0x80011198u);
                const uint32_t status_after = status & ~bit;
                args[0] = (uint64_t)(int64_t)(int32_t)status_after;
                (void)dcs_ui_guest_call_at_capture_args(0x800111C8u, args,
                                                        (uint64_t)(int64_t)(int32_t)status,
                                                        0x800DAEC0u, frame);
                W(ctx + 0x100u) &= ~bit;
            }
        }

        if (!callback_invoked) break;
        first_vector = 2u;
    }

    /* The branch through DAEF0 sets A2 to zero in its delay slot, so the
     * apparent active+0x20 callback block at DAF00 is unreachable. */
    args[2] = 0u;
    if (W(0x8021D2D0u) == 1u) {
        const uint32_t status = call0(0x80011198u);
        const uint32_t callback = W(0x8021D2C4u);
        if (callback != 0u) {
            args[0] = (uint64_t)(int64_t)(int32_t)status;
            args[1] = (uint64_t)(int64_t)(int32_t)(status | 1u);
            args[2] = 0u;
            (void)dcs_ui_guest_call_capture_args(callback, args);
        } else {
            args[0] = (uint64_t)(int64_t)(int32_t)status;
            args[1] = (uint64_t)(int64_t)(int32_t)(status | 1u);
            (void)dcs_ui_guest_call_at_capture_args(0x800DA83Cu, args, 0u,
                                                     0x800DAF64u, frame);
        }
    }

    W(0x8021D2D0u)--;
    if (W(0x8021D2D0u) == 0u && (int32_t)W(0x8021D2E0u) < 0) {
        /* JAL at 0x800DAF90; the preceding LUI seeds R2=0x80220000. */
        const uint32_t status = (uint32_t)dcs_ui_guest_call_at_capture_args_s(
            0x80011198u, args, 0x80220000u, 0x800DAF98u, frame,
            live_s0, live_s1, &live_s0, &live_s1);
        const uint32_t callback = W(0x8021D2F0u);
        if (callback != 0u) {
            args[0] = (uint64_t)(int64_t)(int32_t)status;
            args[1] = (uint64_t)(int64_t)(int32_t)(status | 1u);
            args[2] = 0u;
            (void)dcs_ui_guest_call_at_capture_args_s(
                callback, args, dcs_ui_sx32(callback), 0x800DAFB4u, frame,
                live_s0, live_s1, &live_s0, &live_s1);
        } else {
            dcs_ui_daacc_capture_args(status, status | 1u, args,
                                      0x800DAFC4u, &live_s0, &live_s1);
        }
    }

    uint8_t ioasic = gdl_hw_read8(0xA4204000u);
    if (W(0x8021D2D0u) != 0u) ioasic &= 0xFEu;
    else ioasic |= 1u;
    gdl_hw_write8(0xA4204000u, ioasic);
    gdl_guest_frame_release();
    dcs_ui_gpr_publish_a64(args);
    gdl_guest_gpr_out_set(16u, entry_s0);
    gdl_guest_gpr_out_set(17u, entry_s1);
}
