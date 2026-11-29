/* Player module: the per-frame update of the four players (module player). */
#include "gdl_fp.h"
#include "ui/character_select.h" /* character_select module called as C (harness owner round 5) */
#include "game/world.h" /* world module called as C (harness owner round 5) */
#include "game/camera.h" /* camera module called as C (harness owner round 5) */
#include "player.h"
#include "texmod.h" /* texmod module called as C (harness owner round 5) */

#define W(r, off) GVAR(uint32_t, (r) + (off))
#define I(r, off) GVAR(int32_t, (r) + (off))
#define F(r, off) GVAR(float, (r) + (off))
#define H(r, off) GVAR(int16_t, (r) + (off))

static uint32_t call0(gaddr fn) { return gdl_call_i4(fn, 0, 0, 0, 0); }
static uint32_t call1(gaddr fn, uint32_t a) { return gdl_call_i4(fn, a, 0, 0, 0); }
static void node_flags(gaddr fn, gaddr node) { gdl_call_i4(fn, node, 2, 0, 0); }
static int in_states(int32_t st, const int32_t *list, int n)
{
    int k;
    for (k = 0; k < n; k++)
        if (st == list[k])
            return 1;
    return 0;
}
static const int32_t no_play[4] = { 0x4011, 0x400C, 0x400E, 0x4016 };

/* the shadow node (+0x620) at the position words at rec+off */
static void shadow_at(gaddr rec, uint32_t off)
{
    W(I(rec, 0x620), 0x60) = W(rec, off);
    W(I(rec, 0x620), 0x64) = W(rec, off + 4);
    W(I(rec, 0x620), 0x68) = W(rec, off + 8);
}
/* a field timer (s16) counted down while positive */
static void count_down(gaddr rec, uint32_t off)
{
    if (H(rec, off) > 0)
        GVAR(uint16_t, rec + off) = (uint16_t)(GVAR(uint16_t, rec + off) - GVAR(uint16_t, G_FIELDS_THIS_FRAME));
}
/* the longest count-down shown on the character-select screen */
static void best_time(int32_t minutes, int32_t seconds)
{
    if (GVAR(int32_t, G_SELECT_MINUTES) < minutes ||
        (minutes == GVAR(int32_t, G_SELECT_MINUTES) && GVAR(int32_t, G_SELECT_SECONDS) < seconds)) {
        GVAR(int32_t, G_SELECT_MINUTES) = minutes;
        GVAR(int32_t, G_SELECT_SECONDS) = seconds;
    }
}

/* 0x80020280
 * Per-frame update of the players.  Outside the menu states 0x4011, 0x400C,
 * 0x400E and 0x4016: the pace, the missiles, the floor and node of every
 * player in the game; nothing more while paused; the debug camera states;
 * the camera choice (G_CUR_CAMERA_SEL: player 0 under the transmitter); the
 * recoil vectors (+0x7F4.. clamped to half of stat 3, kept at +0x7E8.., then
 * decayed by 0.667); flag 4 of +0x8FE moves to 8; the playing player with the
 * least health gets the heartbeat; and the transmitter debug line.  Then the
 * screen position of every player's initials, and per player its state:
 * 0 rune stone timer, 1 playing, 2/3 passport entry, 4 continue count-down,
 * 5 character select, 6 waiting at the exit, 7 hidden, 10 dying, 11 the
 * continue offer.  Afterwards the floor of everybody, the pick-up use of
 * +0x83C (from a rotating start player), the danger sound of the first
 * player with +0x8E8 and the camera, pop-ups and sound updates.  Returns
 * non-zero while players are in the game and nobody is playing. */
int32_t PlayerUpdate(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xA0);
    int32_t waiting = 0, beat = -1, ret = GVAR(int32_t, G_PLAYERS_IN_GAME) != 0, i;
    int32_t gs = GVAR(int32_t, G_GAME_STATE);
    float least = 9999.0f;
    (void)frame;

    if (!in_states(gs, no_play, 4)) {
        PlayersPaceUpdate();
        call0(FN_MISSILES_B6F8);
        for (i = 0; i < PLAYER_COUNT; i++) {
            gaddr rec = PlayerAddr(i);
            int32_t st = I(rec, 0xC8);
            if (st == 0 || st == 11 || PlayerIsJoining(i) != 0)
                continue;
            WorldAttachFromNode(rec + 0xC, rec + 0x7D4, rec + 0x7C8);
            if (I(rec, 0x5C) != 0 && GVAR(gaddr, I(rec, 0x5C)) != 0) {
                float x, y, z;
                gdl_call_i4(FN_MAT_ROTATE_VEC, GVAR(gaddr, I(rec, 0x5C)) + 0x60, rec + 0xB0, rec + 0x10, 0);
                x = F(rec, 0x34) + F(rec, 0xB0);
                W(rec, 0xB4) = 0;
                y = F(rec, 0x38) + F(rec, 0xB4);
                z = F(rec, 0x3C) + F(rec, 0xB8);
                F(rec, 0xB0) = x;
                F(rec, 0xB4) = y;
                F(rec, 0xB8) = z;
            }
            if (I(G_PLAYER_HUD_A50, (uint32_t)i * 4u) >= 0)
                gdl_call_i4(FN_MB_TEXTURE_RECORD_SET, W(G_PLAYER_HUD_A50, (uint32_t)i * 4u), W(G_PLAYER_HUD_980, (uint32_t)i * 4u), 0, 0);
        }
        if ((GVAR(uint32_t, G_PAUSED) | GVAR(uint32_t, G_HELP_PAUSE)) != 0) {
            gdl_call_i4(FN_LEVEL_LOGIC_23F04, (uint32_t)-1, 0, 0, 0);
            gdl_guest_frame_release();
            return 0;
        }
        if (GVAR(int32_t, G_DEBUG_CAMERA) != 0) {
            if (GVAR(int32_t, G_CAMERA_FREEZE_P) != 0) {
                for (i = 0; i < PLAYER_COUNT; i++) {
                    gaddr rec = PlayerAddr(i);
                    if (I(rec, 0x8C8) != 0)
                        I(rec, 0x8C8) = I(rec, 0x8C8) - 1;
                    if (I(rec, 0xC8) == 1 && I(rec, 0x5C) != 0)
                        PlayerActionAnimate(rec);
                    W(rec, 0x22C) = 0;
                    gdl_call_i4(FN_PLAYER_FLOOR_ATTACH, rec, 0, 0, 0);
                }
            }
            gdl_call_i4(FN_LEVEL_LOGIC_23F04, (uint32_t)-1, 0, 0, 0);
            ret = 0;
        }
        if (GVAR(int32_t, G_CAMERA_FREEZE_P) == 0) {
            uint32_t fl = GVAR(uint32_t, G_GAME_FLAGS);
            int32_t select_late;
            if (!(fl & 4u)) {
                int32_t st0 = I(G_PLAYERS, 0xC8);
                if (st0 == 1 && (fl & 0x80u) && GVAR(int32_t, G_TRANSMITTER_ALL) != 0) {
                    if (!(fl & 0x40u))
                        GVAR(int32_t, G_CUR_CAMERA_SEL) = st0;
                } else if (!(GVAR(uint32_t, G_GAME_FLAGS) & 0x40u)) {
                    GVAR(int32_t, G_CUR_CAMERA_SEL) = 0;
                }
            }
            select_late = !(GVAR(int32_t, G_CHARACTER_SELECT) < 3);
            GVAR(int32_t, G_PLAYERS_LOCKED) = 0;
            for (i = 0; i < PLAYER_COUNT; i++) {
                gaddr rec = PlayerAddr(i);
                float lim = F(rec, 0xF0) * 0.5f, v, a, b, c;
                int32_t st;
                uint16_t f8fe;

                v = F(rec, 0x7F4);
                if (v < -lim)
                    v = -lim;
                else if (lim < v)
                    v = lim;
                a = F(rec, 0x7FC);
                F(rec, 0x7F4) = v;
                W(rec, 0x7F8) = 0;
                if (a < -lim)
                    a = -lim;
                else if (lim < a)
                    a = lim;
                b = F(rec, 0x7F4) * 0.667f;
                F(rec, 0x7FC) = a;
                c = F(rec, 0x7F8) * 0.667f;
                F(rec, 0x7E8) = F(rec, 0x7F4);
                F(rec, 0x7EC) = F(rec, 0x7F8);
                F(rec, 0x7F0) = F(rec, 0x7FC);
                F(rec, 0x7F4) = b;
                a = F(rec, 0x7FC) * 0.667f;
                F(rec, 0x7F8) = c;
                F(rec, 0x7FC) = a;
                if (__builtin_fabsf(F(rec, 0x7F4)) < 0.01f)
                    W(rec, 0x7F4) = 0;
                if (__builtin_fabsf(F(rec, 0x7F8)) < 0.01f)
                    W(rec, 0x7F8) = 0;
                if (__builtin_fabsf(F(rec, 0x7FC)) < 0.01f)
                    W(rec, 0x7FC) = 0;
                f8fe = GVAR(uint16_t, rec + 0x8FE);
                GVAR(uint16_t, rec + 0x8FE) = (f8fe & 4u) ? (uint16_t)((f8fe | 8u) & ~4u) : (uint16_t)(f8fe & ~8u);
                st = I(rec, 0xC8);
                if (st == 1 && F(rec, 0x758) < least) {
                    beat = i;
                    least = F(rec, 0x758);
                    st = I(rec, 0xC8);
                }
                if ((st == 6 && (W(G_PLAYER_SWITCHES, (uint32_t)i * 4u) & 0xAAu) == 0) || select_late)
                    GVAR(int32_t, G_PLAYERS_LOCKED) = 1;
            }
            GVAR(int32_t, G_CAMERA_CEE0) = 0;
            GVAR(int32_t, G_CAMERA_CEE8) = 1;
            GVAR(int32_t, G_CAMERA_CEB0) = 0;
            waiting = PlayersWaitingCommon();
            if (!(GVAR(uint32_t, G_GAME_FLAGS) & 1u)) {
                gdl_guest_regs r = { { 2, 2, STR_TRANSMITTER_FMT, GVAR(uint32_t, G_TRANSMITTER_CT) } };
                r.stack[0] = GVAR(uint32_t, G_TRANSMITTER_C1);
                r.stack[1] = GVAR(uint32_t, G_TRANSMITTER_C2);
                r.stack[2] = GVAR(uint32_t, G_TRANSMITTER_RATIO);
                r.stack_words = 3;
                gdl_guest_call(FN_DEBUG_LINE, &r);
            }
        }
    }

    for (i = 0; i < PLAYER_COUNT; i++) {
        gaddr rec = PlayerAddr(i);
        gdl_call_i4(FN_VIEW_WORLD_TO_SCREEN_F, 0, rec + 0x830, rec + 0x834, rec + 0x44);
        if (F(rec, 0x830) < -2000.0f)
            F(rec, 0x830) = -2000.0f;
        else if (2000.0f < F(rec, 0x830))
            F(rec, 0x830) = 2000.0f;
        if (F(rec, 0x834) < -2000.0f)
            F(rec, 0x834) = -2000.0f;
        else if (2000.0f < F(rec, 0x834))
            F(rec, 0x834) = 2000.0f;
    }

    for (i = 0; i < PLAYER_COUNT; i++) {
        gaddr rec = PlayerAddr(i), sw = G_PLAYER_SELECT_FLAGS + (uint32_t)i * 4u;
        int32_t st;

        gs = GVAR(int32_t, G_GAME_STATE);
        if ((gs == 0x400A || gs == 0x400E) && I(rec, 0xC8) != 2 && I(rec, 0xC8) != 3)
            continue;
        if (PlayerIsJoining(i) == 0 && I(rec, 0xC8) != 11) {
            gs = GVAR(int32_t, G_GAME_STATE);
            if (in_states(gs, no_play, 4))
                continue;
            if (GVAR(int32_t, G_CAMERA_FREEZE_P) != 0) {
                if (I(rec, 0xC8) != 1)
                    continue;
                PlayerPowersUpdate(rec);
                call1(FN_EFFECTS_380E0, rec);
                PlayerFlashUpdate(rec);
                gdl_call_i4(FN_PLAYER_FLOOR_ATTACH, rec, 0, 0, 0);
                shadow_at(rec, 0x34);
                continue;
            }
        }
        if (I(rec, 0x8C8) != 0)
            I(rec, 0x8C8) = I(rec, 0x8C8) - 1;
        count_down(rec, 0x1AC);
        count_down(rec, 0x1B6);
        count_down(rec, 0x1B8);
        count_down(rec, 0x1BA);
        st = I(rec, 0xC8);
        switch (st) {
        case 0:
            if (H(rec, 0x1B0) > 0) {
                uint16_t t = (uint16_t)(GVAR(uint16_t, rec + 0x1B0) - GVAR(uint16_t, G_FIELDS_THIS_FRAME));
                GVAR(uint16_t, rec + 0x1B0) = t;
                if (!((int16_t)t > 0))
                    gdl_call_i4(FN_BK_RUNESTONE, (uint32_t)i, 0, 0, 0);
            }
            goto store;
        case 6:
            ret = 0;
            if (I(rec, 0xCC) != 6) {
                node_flags(FN_MB_NODE_CLEAR_FLAGS, I(rec, 0xC));
                if (I(rec, 0x620) != 0)
                    node_flags(FN_MB_NODE_SET_FLAGS, I(rec, 0x620));
            }
            if ((waiting != 0 || GVAR(int32_t, G_CAMERA_FREEZE2) != 0) && PlayersAnyAlive() == 0) {
                PlayerFlashUpdate(rec);
                PlayerExitTick(rec, waiting);
                goto store;
            }
            if (!(H(rec, 0x8E8) < 600)) {
                GVAR(uint16_t, rec + 0x8E8) = (uint16_t)(GVAR(uint16_t, rec + 0x8E8) - 0x21C);
                call1(FN_SOUND_487FC, (uint32_t)i);
            }
            /* fall through: the waiting player is updated like a playing one */
        case 1:
            if ((uint32_t)GVAR(int32_t, G_STUMP_MODE) - 2u < 2u) {
                if (I(rec, 0x7C4) == 0) {
                    F(rec, 0x754) = 0.8f;
                } else {
                    if (I(rec, 0x7C4) == 1)
                        I(rec, 0x7C4) = 2;
                    F(rec, 0x754) = 2.0f;
                }
            }
            CameraTrackAdd(rec + 0xC);
            if (H(rec, 0x1B4) > 0 && (GVAR(uint32_t, G_PAUSED) | GVAR(uint32_t, G_HELP_PAUSE)) == 0) {
                uint16_t t = (uint16_t)(GVAR(uint16_t, rec + 0x1B4) - GVAR(uint16_t, G_FIELDS_THIS_FRAME));
                GVAR(uint16_t, rec + 0x1B4) = t;
                if (!((int16_t)t > 0))
                    H(rec, 0x1B4) = 0;
                PlayerDrawInitials(rec);
            }
            if (I(rec, 0xCC) != 1) {
                node_flags(FN_MB_NODE_CLEAR_FLAGS, I(rec, 0xC));
                if (I(rec, 0x620) != 0)
                    node_flags(FN_MB_NODE_CLEAR_FLAGS, I(rec, 0x620));
            }
            call1(FN_ITEM_NEARBY_MILESTONES, rec);
            PlayerPowersUpdate(rec);
            if ((GVAR(uint32_t, G_GAME_FLAGS) & 2u) && i == 0 && GVAR(int32_t, G_LEVEL_STATE) < 0)
                call1(FN_ITEM_EFFECTS_3EF8, rec + 0x34);
            call1(FN_EFFECTS_33D14, rec);
            PlayerFlashUpdate(rec);
            PlayerHealthTick(rec, i == beat);
            ret = 0;
            I(rec, 0x8A4) = I(rec, 0x8A4) + GVAR(int32_t, G_FIELDS_THIS_FRAME);
            I(rec, 0x8A0) = I(rec, 0x8A0) + GVAR(int32_t, G_FIELDS_THIS_FRAME);
            goto store;
        case 7:
            gs = GVAR(int32_t, G_GAME_STATE);
            if (gs == 0x4012 || gs == 0x4017) {
                if (I(rec, 0xC) == 0) {
                    ret = 0;
                    goto store;
                }
                node_flags(FN_MB_NODE_CLEAR_FLAGS, I(rec, 0xC));
                PlayerActionAnimate(rec);
                shadow_at(rec, 0x34);
                PlayerAuraUpdate(rec);
                PlayerSizeUpdate(rec, 0, 0);
                ret = 0;
                goto store;
            }
            if (I(rec, 0xC) != 0)
                node_flags(FN_MB_NODE_SET_FLAGS, I(rec, 0xC));
            if (!(1 < GVAR(int32_t, G_CAMERA_FREEZE2)))
                ret = 0;
            goto store;
        case 10:
            PlayerPowersUpdate(rec);
            call1(FN_ENEMY_3168C, rec);
            if (I(rec, 0x8CC) > 0) {
                I(rec, 0x22C) = 100;
                if (I(rec, 0x228) == 100)
                    I(rec, 0x8CC) = I(rec, 0x8CC) - 1;
            }
            PlayerActionAnimate(rec);
            if (!(I(rec, 0x8CC) > 0) && I(rec, 0x228) == 100)
                I(rec, 0x22C) = 0;
            shadow_at(rec, 0xB0);
            W(I(rec, 0x620), 0x64) = W(rec, 0x38);
            PlayerFlashUpdate(rec);
            ret = 0;
            if (!(I(rec, 0x8CC) > 0) && I(rec, 0x228) != 100) {
                PlayerLeave(i);
                ret = 0;
            }
            goto store;
        case 2:
        case 3: {
            uint32_t toff = st == 2 ? 0x200u : 0x218u;
            int32_t t, q;
            call1(FN_ENEMY_3168C, rec);
            if (GVAR(int32_t, G_GAME_STATE) == 0x400A) {
                t = H(rec, toff);
                q = t / 60;
                best_time((int16_t)q, (int16_t)(t - q * 60));
            }
            t = H(rec, toff);
            gdl_call_i4(FN_HUD_DRAW_PLAYER_NUMBER, (uint32_t)i, (uint32_t)(int32_t)(int16_t)(t / 60), 0, 0);
            if (st == 2) {
                int32_t v = (int32_t)call1(FN_PASSPORT_6594C, (uint32_t)i);
                if (v == 0)
                    goto others;
                if (v >= 0 && (GVAR(uint32_t, G_MAIN_OPTIONS) & 0x1000000u)) {
                    call1(FN_PASSPORT_65B98, (uint32_t)i);
                    gdl_call_i4(FN_SLOTS_CLEAR, rec, 0, 0, 0);
                    gdl_call_i4(FN_BK_RUNESTONE, (uint32_t)i, 4, 0, 0);
                } else if (!(GVAR(uint32_t, G_PLAYER_FLAGS_D454) & 1u)) {
                    gdl_call_i4(FN_SLOTS_CLEAR, rec, 0, 0, 0);
                    goto to_four;
                } else {
                    I(rec, 4) = CsChoiceState(i);
                    W(rec, 0x7A4) = 0;
                    gdl_call_i4(FN_SLOTS_CLEAR, rec, 0, 0, 0);
                    PlayerJoinStart(i);
                }
            } else {
                int32_t v = (int32_t)call1(FN_PASSPORT_66048, (uint32_t)i);
                if (v == 0)
                    goto others;
                if (v > 0)
                    call1(FN_PASSPORT_64B20, rec);
            to_four:
                I(rec, 0xC8) = 4;
                GVAR(int32_t, G_ITEM_ICON_TIMER) = 300;
                gdl_call_i4(FN_BK_RUNESTONE, (uint32_t)i, 0, 0, 0);
            }
            GVAR(uint32_t, sw) &= ~0xE00u;
            goto others;
        }
        case 4: {
            int32_t t;
            call1(FN_ENEMY_3168C, rec);
            t = I(rec, 0x95C) - GVAR(int32_t, G_FIELDS_THIS_FRAME);
            I(rec, 0x95C) = t;
            if (t < 0) {
                int32_t m = I(rec, 0x958) - 1;
                I(rec, 0x958) = m;
                if (m < 0) {
                    I(rec, 0x95C) = 0;
                    I(rec, 0x958) = 0;
                } else {
                    I(rec, 0x95C) = I(rec, 0x95C) + 60;
                }
            }
            gs = GVAR(int32_t, G_GAME_STATE);
            if (gs == 0x400A || gs == 0x4013) {
                int32_t m = I(rec, 0x958);
                if (GVAR(int32_t, G_SELECT_MINUTES) < m ||
                    (m == GVAR(int32_t, G_SELECT_MINUTES) && GVAR(int32_t, G_SELECT_SECONDS) < I(rec, 0x95C))) {
                    GVAR(int32_t, G_SELECT_MINUTES) = m;
                    GVAR(int32_t, G_SELECT_SECONDS) = I(rec, 0x95C);
                }
            }
            gdl_call_i4(FN_HUD_DRAW_PLAYER_NUMBER, (uint32_t)i, W(rec, 0x958), 0, 0);
            goto others;
        }
        case 5:
            call1(FN_ENEMY_3168C, rec);
            if (call0(FN_MB_BG_MODEL_PLUS_ONE) == 0 && (gs = GVAR(int32_t, G_GAME_STATE)) != 0x4012 && gs != 0x4017) {
                uint32_t v = call1(FN_PASSPORT_65048, rec);
                gdl_call_i4(FN_CHARSEL_83CFC, (uint32_t)i, v != 0 ? 2u : 1u, 0, 0);
                call1(FN_PASSPORT_642F4, rec);
            } else if (GVAR(int32_t, G_PLAYER_FLAGS_D454) == 0 || !(gs = GVAR(int32_t, G_GAME_STATE), gs == 0x400A || gs == 0x400C || gs == 0x400E || gs == 0x4016)) {
                PlayerPanelSetup(i);
                call1(FN_LEVEL_LOGIC_23F04, (uint32_t)i);
            }
            goto others;
        case 11: {
            int offer = 0;
            call1(FN_ENEMY_3168C, rec);
            if (!(GVAR(uint32_t, G_GAME_FLAGS) & 8u) && HealthBuyTake(i) != 0 &&
                F(rec, 0x758) < (float)GVAR(int32_t, G_CONTINUE_HEALTH)) {
                call1(FN_IOASIC_22A0, 1u << (i & 31));
                if (call1(FN_IOASIC_1E90, 1) != 0)
                    offer = 1;
                else
                    call0(FN_SOUND_4B270);
            }
            if (offer) {
                float base;
                gdl_guest_regs r = { { 0, 0, 0, 0 } };
                GVAR(int32_t, G_ITEM_ICON_TIMER) = 300;
                GVAR(uint32_t, sw) &= ~0x100u;
                W(G_PLAYER_D710, (uint32_t)i * 4u) = 0;
                I(rec, 0xC8) = 4;
                gdl_guest_call(FN_MAIN_16888, &r);
                base = gdl_bits_float(r.f0);
                I(rec, 0x958) = 0xF;
                I(rec, 0x95C) = 0x3B;
                F(rec, 0x758) = base;
                W(rec, 0x8A0) = 0;
                W(rec, 0x960) = 0;
                GVAR(int32_t, G_CONTINUES) = GVAR(int32_t, G_CONTINUES) + 1;
                I(rec, 0x76C) = I(rec, 0x76C) + 1;
                GVAR(int32_t, G_CONTINUES_B) = GVAR(int32_t, G_CONTINUES_B) + 1;
                I(rec, 0x7B4) = I(rec, 8) * 16 + 1;
                F(rec, 0x1C8) = F(rec, 0x1C8) + base;
                F(rec, 0x8B4) = F(rec, 0x8B4) + base;
                call1(FN_SOUND_4B29C, (uint32_t)i);
                gdl_call_i4(FN_BK_RUNESTONE, (uint32_t)i, 0, 0, 0);
                PlayerPanelSetup(i);
                CsSelectTimerReset();
                goto others;
            }
            if ((GVAR(uint32_t, sw) & 0xE00u) && I(rec, 0x94C) > 0) {
                I(rec, 0x94C) = I(rec, 0x94C) - 1;
                I(rec, 0x950) = 0x3B;
            }
            {
                int32_t t = I(rec, 0x950) - GVAR(int32_t, G_FIELDS_THIS_FRAME), m;
                I(rec, 0x950) = t;
                if (t < 0) {
                    m = I(rec, 0x94C) - 1;
                    I(rec, 0x950) = t + 60;
                    I(rec, 0x94C) = m;
                    if (m < 0) {
                        I(rec, 0x94C) = 0;
                        I(rec, 0x950) = 0;
                    }
                }
            }
            if ((W(rec, 0x94C) | W(rec, 0x950)) == 0) {
                call1(FN_HISCORE_62158, (uint32_t)i);
                PlayerGameOver(i);
            } else {
                uint32_t font = (GVAR(int32_t, G_TEXT_LANGUAGE) == 1 || GVAR(int32_t, G_LOWRES) != 0) ? 4u : 0u;
                uint32_t x = GVAR(uint16_t, G_HUD_NUMBER_X_P + (uint32_t)i * 2u);
                uint32_t colour = W(G_HUD_TEXT_COLOURS, (uint32_t)i * 4u);
                gdl_guest_regs r = { { (uint32_t)-(int32_t)x, 0x1160, font, 1 } };
                gdl_call_i4(FN_HUD_DRAW_PLAYER_NUMBER, (uint32_t)i, W(rec, 0x94C), 0, 0);
                call1(FN_IOASIC_22A0, 1u << (i & 31));
                r.stack[0] = colour;
                r.stack_words = 2;
                if (call0(FN_IOASIC_1C5C) == 0 || ((int32_t)call1(FN_IOASIC_1D08, 1) >> 16) != 0) {
                    r.stack[1] = 0xAF;
                } else {
                    int32_t credits = (int32_t)call1(FN_STATS_18EAC, (uint32_t)i);
                    if (!(credits < 2)) {
                        r.stack[1] = 0xAE;
                        r.stack[2] = (uint32_t)credits;
                        r.stack_words = 3;
                    } else {
                        r.stack[1] = 0xAD;
                    }
                }
                gdl_guest_call(FN_DRAW_STRING_TEXT_M_LINES, &r);
            }
            goto others;
        }
        default: /* 8, 9 and anything else */
            goto store;
        }
    others:
        if (PlayerOthersActive(i) == 0)
            ret = 0;
    store:
        I(rec, 0xCC) = st;
    }

    gs = GVAR(int32_t, G_GAME_STATE);
    if (gs != 0x400A && gs != 0x400C && gs != 0x4011 && gs != 0x400E && gs != 0x4016) {
        for (i = 0; i < PLAYER_COUNT; i++) {
            gaddr rec = PlayerAddr(i);
            int32_t st = I(rec, 0xC8);
            if (st != 0 && st != 2 && st != 3 && (GVAR(uint16_t, rec + 0x8FE) & 1u))
                gdl_call_i4(FN_PLAYER_FLOOR_ATTACH, rec, 0, 0, 0);
        }
    }

    {
        int32_t n = GVAR(int32_t, G_PICKUP_TURN), first = n % 4, k;
        GVAR(int32_t, G_PICKUP_TURN) = n + 1;
        for (k = 0; k < PLAYER_COUNT; k++) {
            int32_t j = (first + k) % 4;
            gaddr rec = PlayerAddr(j);
            if (W(rec, 0x83C) == 0)
                continue;
            if (I(rec, 0xC8) == 1 && GVAR(int32_t, G_GAME_STATE) == 0x400F) {
                int32_t o;
                call1(FN_ITEM_EFFECTS_41D70, rec);
                for (o = 0; o < PLAYER_COUNT; o++) {
                    gaddr other = PlayerAddr(o);
                    if (o != j && W(other, 0x83C) == W(rec, 0x83C))
                        W(other, 0x83C) = 0;
                }
            }
            W(rec, 0x83C) = 0;
        }
    }

    for (i = 0; i < PLAYER_COUNT; i++) {
        gaddr rec = PlayerAddr(i);
        if ((I(rec, 0xC8) == 1 || I(rec, 0xC8) == 6) && H(rec, 0x8E8) != 0)
            break;
    }
    if (i < PLAYER_COUNT && GVAR(int32_t, G_GAME_STATE) != 0x4011)
        gdl_call_i4(FN_SOUND_4AF80, 0, PlayerAddr(i) + 0x44, 0, 0);
    else
        gdl_call_i4(FN_SOUND_4AF80, 2, 0, 0, 0);

    gs = GVAR(int32_t, G_GAME_STATE);
    if (gs != 0x400C && gs != 0x4011 && gs != 0x4016 && GVAR(int32_t, G_CAMERA_FREEZE_P) == 0) {
        if (GVAR(int32_t, G_CAMERA_CEE0) == 0 && !(GVAR(int32_t, G_CAMERA_CF08) > 0))
            GVAR(int32_t, G_CAMERA_CEFC) = 0;
        gdl_call_i4(FN_LEVEL_LOGIC_23F04, (uint32_t)-1, 0, 0, 0);
        call0(FN_POPUPS_UPDATE);
        call0(FN_SOUND_47E14);
    }
    gdl_guest_frame_release();
    return ret;
}
#undef W
#undef I
#undef F
#undef H
