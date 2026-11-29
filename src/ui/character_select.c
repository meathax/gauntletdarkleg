/* Module "character_select", first part (0x80082B50 .. 0x80087D28): the
 * character select screen, the join and health-purchase bookkeeping of the
 * players and the realm level table.  See character_select.h. */
#include "gdl_fp.h"
#include "character_select.h"
#include "input/moves.h" /* InputLatchSwitch100 */
#include "game/player.h"

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define AT4(base, i) GPTR(int32_t, (base) + (uint32_t)(i) * 4u)
#define PLAYER_AT(i) ((gaddr)(G_PLAYERS + (uint32_t)(i) * PLAYER_STRIDE))
#define REC(r) GPTR(Player, r)
#define LEVEL(i) GPTR(CsLevel, CS_LEVELS + (uint32_t)(i) * sizeof(CsLevel))

/* 0x80083374  The character select count-down starts at 20:59. */
void CsSelectTimerReset(void)
{
    I32(CS_SELECT_MINUTES) = 20;
    I32(CS_SELECT_SECONDS) = 59;
}

/* 0x80083390  Player state for a choice of the select screen: 1 -> 5,
 * 2 -> 4, 3 -> 7, anything else 6. */
int32_t CsChoiceState(int32_t choice)
{
    if (choice == 1)
        return 5;
    if (choice >= 2) {
        if (choice == 2)
            return 4;
        if (choice == 3)
            return 7;
    }
    return 6;
}

/* 0x80083860  Exit destination a joining player takes: that of the first
 * other player who is playing (state 1, 6 or 7), else the player's own. */
int32_t PlayerSharedExitDest(int32_t player)
{
    for (int32_t i = 0; i < 4; i++) {
        int32_t state;
        if (i == player)
            continue;
        state = REC(PLAYER_AT(i))->state;
        if (state == 1 || state == 7 || state == 6)
            return REC(PLAYER_AT(i))->exit_dest;
    }
    return REC(PLAYER_AT(player))->exit_dest;
}

/* 0x80083FE0  A player joins (state 5) at the others' exit destination; below
 * game mode 2 a sound greets a new player (no experience) or a returning one. */
void PlayerJoinStart(int32_t player)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Player *p = REC(PLAYER_AT(player));

    gdl_guest_frame(0x20);
    p->state = 5;
    p->exit_dest = PlayerSharedExitDest(player);
    if (GVAR(int32_t, G_GAME_MODE) < 2) {
        if (p->xp == 0)
            gdl_call_i4(FN_CS_JOIN_SOUND_NEW, (uint32_t)player, 0, 0, 0);
        else
            gdl_call_i4(FN_CS_JOIN_SOUND_BACK, (uint32_t)player, 0, 0, 0);
    }
    gdl_guest_frame_release();
}

/* 0x80084478  Level bits of the first nine levels whose required bits are
 * all in `mask`. */
uint32_t LevelBitsFromMask(uint32_t mask)
{
    uint32_t bits = 0;

    for (int32_t i = 0; i < CS_LEVEL_MASKED; i++) {
        CsLevel *l = LEVEL(i);
        if ((mask & l->need) == l->need)
            bits |= l->bit;
    }
    return bits;
}

/* 0x800844B4  Bit of level `level` (0 when it is not in the table). */
uint32_t LevelBit(int32_t level)
{
    for (int32_t i = 0; i < CS_LEVEL_COUNT; i++)
        if (LEVEL(i)->id == level)
            return LEVEL(i)->bit;
    return 0;
}

/* 0x800844EC  Word +0x10 of level `level` (0 when it is not in the table). */
int32_t LevelInfoA(int32_t level)
{
    for (int32_t i = 0; i < CS_LEVEL_COUNT; i++)
        if (LEVEL(i)->id == level)
            return LEVEL(i)->info10;
    return 0;
}

/* 0x80084524  Word +0x14 of level `level` (0 when it is not in the table). */
int32_t LevelInfoB(int32_t level)
{
    for (int32_t i = 0; i < CS_LEVEL_COUNT; i++)
        if (LEVEL(i)->id == level)
            return LEVEL(i)->info14;
    return 0;
}

/* 0x8008455C  Clear the 13 blit words at CS_BLITS_13 (last first). */
void CsClearBlits(void)
{
    for (int32_t i = 12; i >= 0; i--)
        *AT4(CS_BLITS_13, i) = 0;
}

/* 0x800862C8  Move CS_SLOT_CUR to the next slot that is not negative
 * (itself included): 1 when there is one, else 0 and CS_SLOT_CUR = -1.
 * A negative CS_SLOT_CUR returns 0 and changes nothing. */
int32_t CsNextSlot(void)
{
    int32_t i = I32(CS_SLOT_CUR);

    if (i < 0)
        return 0;
    while (i < 4 && *AT4(CS_SLOTS, i) < 0)
        i++;
    if (i == 4) {
        I32(CS_SLOT_CUR) = -1;
        return 0;
    }
    I32(CS_SLOT_CUR) = i;
    return 1;
}

/* 0x800879B8  No health purchases waiting, no purchase timer running. */
void HealthBuyReset(void)
{
    for (int32_t i = 0; i < 4; i++) {
        *AT4(CS_BOUGHT, i) = 0;
        *AT4(CS_BUY_TIMER, i) = 0;
    }
}

/* 0x800879F0  Per frame: latch switch 0x100, then for each player (only the
 * first when G_GAME_FLAGS bit 2 is set) whose port counts, run the purchase
 * timer down; once it has run out a latched switch 0x100 is taken (cleared)
 * and restarts the timer at 125 fields, and it counts as a purchase unless
 * the player is shown "please wait". */
void HealthBuyTick(void)
{
    uint32_t off, waiting;
    int32_t players = 4;

    gdl_guest_frame(0x18);
    InputLatchSwitch100();
    off = U32(CS_PORTS_OFF);
    waiting = U32(CS_PLAYERS_WAITING);
    if (U32(G_GAME_FLAGS) & 4)
        players = 1;
    for (int32_t i = 0; i < players; i++) {
        int32_t *timer = AT4(CS_BUY_TIMER, i);
        uint32_t *latch = GPTR(uint32_t, G_PLAYER_D710 + (uint32_t)i * 4u);
        if (off & (1u << i))
            continue;
        if (--*timer > 0)
            continue;
        *timer = 0;
        if (*latch == 0)
            continue;
        if ((((int32_t)waiting >> i) & 1) == 0)
            (*AT4(CS_BOUGHT, i))++;
        *timer = 0x7D;
        *latch = 0;
    }
    gdl_guest_frame_release();
}

/* 0x80087AC8  Take one waiting health purchase of `player`: returns the count
 * before (the count does not go below 0). */
int32_t HealthBuyTake(int32_t player)
{
    int32_t *bought = AT4(CS_BOUGHT, player);
    int32_t before = *bought;

    *bought = before - 1;
    if (before - 1 < 0)
        *bought = 0;
    return before;
}
