/* Player module: starting a player (module player). */
#include "gdl_fp.h"
#include "game/camera.h" /* camera module called as C (harness owner round 5) */
#include "player.h"

#define W(off) GVAR(uint32_t, rec + (off))
#define H(off) GVAR(uint16_t, rec + (off))

/* 0x8001E094
 * Start player index: load the record (PlayerLoad) and reset its state.
 * mode 0: a player whose game goes on (PlayerSlotsDropKind9, no level
 * reset); otherwise a new game, or a continue when mode is 2 (inventory,
 * gold, statistics and experience kept).  A record that holds a saved
 * character (+0x7B4 non-zero) is a continue (mode 1, or 2 when asked) and
 * keeps its level when it is the same character (+0x7B4 >> 4).  Then the
 * rune stone (5 in game state 0x4011, else 1, not in state 0x400A with
 * G_PLAYER_FLAGS_D454 bit 0), and in a running world the position: the
 * start point (effects_tables_HirokoKoike_84b8), the creatures around a
 * continuing player cleared, the orientation from the angles at +0xA4, the
 * floor, the shadow at the model, and in state 0x8006 the start missile. */
void PlayerStart(int32_t index, int32_t mode)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr rec = PlayerAddr(index);
    gaddr data = G_PLAYER_DATA + (uint32_t)index * 4u;
    gaddr frame = gdl_guest_frame(0x60); /* sp+0x10: the orientation matrix */
    int cont = 0, keep;
    int32_t k;

    if (W(0x7B4) != 0) {
        mode = mode == 2 ? mode : 1;
        cont = 1;
    }
    keep = mode == 2;
    W(0x0C) = 0;
    W(0x40) = 0;
    W(0x00) = (uint32_t)index;
    PlayerLoad(index, rec);

    W(0x228) = 0;
    W(0x22C) = 0;
    W(0x224) = 0;
    W(0x894) = 0;
    W(0x610) = 0;
    W(0x614) = 0;
    W(0x7C8) = 0;
    W(0x7D0) = 0;
    W(0x7D4) = 0;
    W(0x7CC) = GVAR(uint32_t, GVAR(gaddr, data) + 0x4C);
    W(0x7DC) = 0; W(0x7E8) = 0; W(0x7EC) = 0; W(0x7F0) = 0; W(0x800) = 0; W(0x804) = 0; W(0x808) = 0;
    W(0x818) = 0; W(0x81C) = 0; W(0x820) = 0; W(0x828) = 0; W(0x82C) = 0;
    W(0x85C) = 0; W(0x860) = 0; W(0x864) = 0; W(0x868) = 0; W(0x86C) = 0; W(0x870) = 0;
    W(0x7D8) = GVAR(uint32_t, GVAR(gaddr, data) + 0x50);
    W(0x874) = 0;
    W(0x878) = 0;
    GVAR(float, rec + 0x830) = 256.0f;
    GVAR(float, rec + 0x834) = 192.0f;
    W(0x734) = 0;
    H(0x8F4) = 0;
    W(0x7E0) = GVAR(uint32_t, GVAR(gaddr, data) + 0x48);
    H(0x1AC) = 0;
    H(0x1B6) = 0;
    H(0x1B8) = 0;
    H(0x1BA) = 0;
    GVAR(float, rec + 0x7E4) = GVAR(float, GVAR(gaddr, data) + 0x44) * 0.5f;
    H(0x1B4) = 0;
    if (mode != 0 || GVAR(int32_t, G_GAME_STATE) == 0x400B)
        H(0x1B4) = 0xF0;
    H(0x8F2) = 0x10;
    W(0x880) = 0; W(0x884) = 0; W(0x88C) = 0; W(0x888) = 0; W(0x890) = 0; W(0x898) = 0; W(0x8C4) = 0;
    H(0x8F0) = 0;
    H(0x8F6) = 0;
    H(0x8E8) = 0;
    W(0x908) = 0;
    GVAR(float, rec + 0x924) = 1.0f;
    GVAR(float, rec + 0x928) = 1.0f;
    GVAR(float, rec + 0x92C) = 1.0f;
    GVAR(float, rec + 0x930) = 1.0f;
    H(0x8EA) = 0;
    W(0x838) = 0; W(0x900) = 0; W(0x904) = 0;
    H(0x8EC) = 0;
    W(0x940) = 0; W(0x948) = 0; W(0x8D4) = 0; W(0x8D8) = 0; W(0x83C) = 0; W(0x934) = 0;
    W(0x8C8) = W(0x8CC);
    H(0x8EE) = 1;
    W(0x90C) = GVAR(uint8_t, G_DRAIN_PERIODS + ((GVAR(uint32_t, G_MAIN_OPTIONS) & 0x600u) >> 9));
    W(0x938) = 0;
    H(0x8F8) = 0; H(0x8FA) = 0; H(0x8FC) = 0; H(0x8FE) = 0;
    W(0x8D0) = 0;
    for (k = 4; k >= 0; k--)
        GVAR(int32_t, rec + 0x910 + (uint32_t)k * 4u) = -1;
    W(0xF4) = 0; W(0xF8) = 0; W(0xFC) = 0; W(0x100) = 0; W(0x104) = 0;

    if (mode == 0) {
        gdl_call_i4(FN_SLOTS_DROP_KIND9, rec, 0, 0, 0);
        W(0x850) = 0;
    } else {
        if (W(0x7B4) == 0) {
            W(0x850) = 0;
            if (!keep) {
                W(0x7B0) = 0; W(0x7B8) = 0; W(0x7BC) = 0; W(0x7C0) = 0;
            }
            W(0x778) = 0;
            for (k = 8; k >= 0; k--)
                W(0x77C + (uint32_t)k * 4u) = 0;
            if (!keep) {
                W(0x1BC) = 0; W(0x1C0) = 0; W(0x1C4) = 0; W(0x1CC) = 0; W(0x1D0) = 0; W(0x1D4) = 0; W(0x1D8) = 0; W(0x1DC) = 0;
                H(0x1E0) = 0; H(0x1E2) = 0;
                W(0x1E4) = 0; W(0x1E8) = 0; W(0x1EC) = 0; W(0x1F0) = 0;
            }
            if (GVAR(int32_t, G_GAME_STATE) == 0x400F && GVAR(int32_t, G_CAMERA_FREEZE_P) == 0)
                H(0x8EC) = 1;
            W(0x8B0) = 0; W(0x89C) = 0; W(0x8A0) = 0; W(0x8AC) = 0; W(0x8A4) = 0; W(0x8A8) = 0;
            gdl_call_i4(FN_SLOTS_CLEAR, rec, 0, 0, 0);
        }
        if (!keep && (W(0x7B4) == 0 || (uint32_t)GVAR(int32_t, rec + 8) != (uint32_t)(GVAR(int32_t, rec + 0x7B4) >> 4))) {
            W(0x7A0) = 1;
            W(0x7A8) = (uint32_t)LevelXp(2);
            W(0x7A4) = 0;
            W(0x7AC) = 0;
            PlayerStatsInit(rec);
        } else {
            PlayerStatsReload(rec);
        }
        W(0x7B4) = 0;
        W(0x764) = 0;
        W(0x774) = 0;
        H(0x1B2) = 0;
        W(0x75C) = 0;
        W(0x760) = 0;
        if (GVAR(int32_t, G_GAME_STATE) == 0x4011)
            W(0x944) = 100;
    }

    if (!((GVAR(uint32_t, G_PLAYER_FLAGS_D454) & 1u) && GVAR(int32_t, G_GAME_STATE) == 0x400A))
        gdl_call_i4(FN_BK_RUNESTONE, (uint32_t)index, GVAR(int32_t, G_GAME_STATE) == 0x4011 ? 5u : 1u, 0, 0);
    if (GVAR(int32_t, G_WORLD_RUNNING) == 0) {
        gdl_guest_frame_release();
        return;
    }
    {
        gdl_call_i4(FN_PLAYER_START_POINT, (uint32_t)index, 0, 0, 0);
        if (cont && GVAR(int32_t, G_ENEMY_CBD0) == 0)
            PlayerClearCreaturesNear(rec + 0x34);
        gdl_call_i4(FN_MAT_FROM_ANGLES, frame + 0x10, rec + 0xA4, 0, 0);
        gdl_call_i4(FN_MAT_COPY3X3, frame + 0x10, rec + 0x10, 0, 0);
        W(0x824) = W(0xA8);
        W(0x840) = W(0x38);
        W(0x80C) = W(0x34);
        W(0x810) = W(0x38);
        W(0x814) = W(0x3C);
        gdl_call_i4(FN_PLAYER_FLOOR_ATTACH, rec, 1, 0, 0);
        GVAR(uint32_t, GVAR(gaddr, rec + 0x620) + 0x60) = GVAR(uint32_t, W(0x0C) + 0x60);
        GVAR(uint32_t, GVAR(gaddr, rec + 0x620) + 0x64) = GVAR(uint32_t, W(0x0C) + 0x64);
        GVAR(uint32_t, GVAR(gaddr, rec + 0x620) + 0x68) = GVAR(uint32_t, W(0x0C) + 0x68);
        if (mode != 0 && GVAR(int32_t, G_GAME_STATE) == 0x8006)
            gdl_call_i4(FN_MISSILE_EVENT, 0x19, (uint32_t)index, rec + 0x44, 0);
    }
    gdl_guest_frame_release();
}
#undef W
#undef H

/* 0x8001EA64
 * Take player index out of the game: attached effects killed, camera told,
 * state and health cleared, the held pick-up released, its pop-ups cleared;
 * keys it carried (+0x774: 1 a KEY, more a KEYRING with the count at +0xC8)
 * are dropped where it stands while a level is loading (G_LEVEL_STATE < 0),
 * else lost; its position becomes the drop point (0x80220A60), the record is
 * unloaded and the slot gets the default model again; then the rune stone,
 * state 11 (the continue count-down from 15 fields of 59), the passport is
 * saved or started, and the player's coin counter is checked (IOASIC). */
void PlayerLeave(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr rec = PlayerAddr(index);
    Player *p = PlayerAt(index);
    gaddr frame = gdl_guest_frame(0x50), m = frame + 0x10; /* a 3x4 matrix at sp+0x10 */

    gdl_call_i4(FN_EFFECTS_KILL_ATTACHED, p->node, 1, (uint32_t)index, 0);
    CameraTrackRemove(rec + 0xC);
    p->state = 0;
    p->health = 0.0f;
    PlayerHeldRelease(index);
    gdl_call_i4(FN_POPUPS_CLEAR_PLAYER, (uint32_t)index, 0, 0, 0);
    if (GVAR(int32_t, rec + 0x774) > 0) {
        gdl_call_i4(FN_MAT_COPY3X4, G_IDENTITY_3X4, m, 0, 0);
        GVAR(uint32_t, m + 0x24) = GVAR(uint32_t, G_DROP_POINT);
        GVAR(uint32_t, m + 0x28) = GVAR(uint32_t, G_DROP_POINT + 4);
        GVAR(uint32_t, m + 0x2C) = GVAR(uint32_t, G_DROP_POINT + 8);
        gdl_call_i4(FN_MAT_COPY3X4, rec + 0x10, m, 0, 0); /* overwrites the point just set */
        if (GVAR(int32_t, G_LEVEL_STATE) < 0) {
            gaddr item = gdl_call_i4(FN_ITEM_ADD_BY_NAME, 1, 2, GVAR(int32_t, rec + 0x774) == 1 ? STR_KEY : STR_KEYRING, m);
            if (item != 0)
                GVAR(int32_t, item + 0xC8) = GVAR(int32_t, rec + 0x774);
        }
        GVAR(int32_t, rec + 0x774) = 0;
    }
    GVAR(uint32_t, G_DROP_POINT) = GVAR(uint32_t, rec + 0x34);
    GVAR(uint32_t, G_DROP_POINT + 4) = GVAR(uint32_t, rec + 0x38);
    GVAR(uint32_t, G_DROP_POINT + 8) = GVAR(uint32_t, rec + 0x3C);
    PlayerUnload(index);
    gdl_call_i4(FN_SOUND_47B94, 0, 0, 0, 0);
    gdl_call_i4(FN_LEVEL_LOGIC_24170, (uint32_t)index, 0, 0, 0);
    GVAR(gaddr, rec + 0x74C) = PlayerDefaultModelLoad(index);
    gdl_call_i4(FN_BK_RUNESTONE, (uint32_t)index, 0, 0, 0);
    p->state = 11;
    GVAR(int32_t, rec + 0x94C) = 0xF;
    GVAR(int32_t, rec + 0x950) = 0x3B;
    GVAR(int32_t, rec + 0x954) = 0;
    if (gdl_call_i4(FN_PASSPORT_65048, rec, 0, 0, 0) != 0) {
        gdl_call_i4(FN_PASSPORT_64A8C, rec, 0, 0, 0);
    } else {
        gdl_call_i4(FN_PASSPORT_64034, rec, 0, 0, 0);
        gdl_call_i4(FN_PASSPORT_640EC, rec, 0, 0, 0);
    }
    gdl_call_i4(FN_IOASIC_22A0, 1u << (index & 31), 0, 0, 0);
    if (gdl_call_i4(FN_IOASIC_1C5C, 0, 0, 0, 0) != 0 && ((int32_t)gdl_call_i4(FN_IOASIC_1D08, 1, 0, 0, 0) >> 16) == 0)
        gdl_call_i4(FN_SOUND_484D8, (uint32_t)index, 0, 0, 0);
    gdl_guest_frame_release();
}
