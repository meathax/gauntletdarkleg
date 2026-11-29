/* Player records: power-ups, statistics, experience and gold, and the small
 * queries over the four player records of module player (0x8001A6C4 .. 0x80021FE0). */
#include "gdl_fp.h"
#include "gdl_guest_fp_ops.h" /* precise FP events at raw PCs */
#include "player.h"
#include "texmod.h" /* texmod module called as C (harness owner round 5) */

static gaddr player_data(int32_t index) { return GVAR(gaddr, G_PLAYER_DATA + (uint32_t)index * 4u); }
static float stat_scale(gaddr fn, float stat) { return gdl_call_f1(fn, stat); }
static void stat_add_all(gaddr player, int32_t delta)
{
    gdl_call_i4(FN_STAT_ADD_D4, player, (uint32_t)delta, 0, 0);
    gdl_call_i4(FN_STAT_ADD_E0, player, (uint32_t)delta, 0, 0);
    gdl_call_i4(FN_STAT_ADD_D8, player, (uint32_t)delta, 0, 0);
    gdl_call_i4(FN_STAT_ADD_DC, player, (uint32_t)delta, 0, 0);
}

/* 0x8001A6C4
 * Give a player a timed power-up.  The amount is scale times the character's
 * power factor; kinds 5, 6 and 9 count half inside a level.  A slot with the
 * same kind and flags is extended (time added, half the amount added, or a
 * negative amount replaces it); otherwise the amount goes into a free slot, an
 * expired slot (one of the same kind first) or the weakest one. */
void PlayerPowerAdd(gaddr player, int32_t kind, float time, uint32_t flags, float scale)
{
    Player *p = GPTR(Player, player);
    float amount = scale * GVAR(float, player_data(p->index) + CHR_POWER_SCALE);
    float best = -2.0f;
    int32_t pick = 0, i;

    if (GVAR(int32_t, G_LEVEL_STATE) >= 0 && GVAR(int32_t, G_GAME_STATE) != 0x4011) {
        if (kind == 6 && 0.0f < amount)
            amount = amount * 0.5f;
        if (kind == 5 && 0.0f < amount)
            amount = amount * 0.5f;
        if (kind == 9 && 0.0f < amount)
            amount = amount * 0.5f;
    }
    for (i = 0; i < PLAYER_POWER_COUNT; i++) {
        PlayerPower *s = &p->powers[i];
        if (s->kind != kind || s->flags != flags)
            continue;
        if (0.0f < time)
            s->time = s->time + time;
        if (0.0f < amount)
            s->amount = amount * 0.5f + s->amount;
        else if (amount < 0.0f)
            s->amount = amount;
        if (flags & 8)
            GVAR(float, G_POWER_SHOWN) = s->amount;
        return;
    }
    /* no slot of this kind: the first slot, then any empty one, else the
     * smallest non-negative amount; an expired slot of the same kind ranks -1 */
    for (i = 0; i < PLAYER_POWER_COUNT; i++) {
        float a = p->powers[i].amount;
        if (a < 0.0f)
            a = p->powers[i].kind == kind ? -1.0f : -2.0f;
        if (best == -2.0f || a == 0.0f || (0.0f <= a && a < best)) {
            best = a;
            pick = i;
        }
        if (best == 0.0f)
            break;
    }
    p->powers[pick].amount = amount;
    p->powers[pick].kind = kind;
    p->powers[pick].time = time;
    p->powers[pick].flags = flags;
    if (flags & 8)
        GVAR(float, G_POWER_SHOWN) = amount;
}

/* 0x8001A8DC
 * Use up dt seconds of the first active power-up of this kind whose flags
 * share a bit with mask (a negative dt ends it); a slot whose time runs out
 * is freed. */
void PlayerPowerUse(gaddr player, int32_t kind, uint32_t mask, float dt)
{
    Player *p = GPTR(Player, player);
    PlayerPower *s;
    int32_t i;

    for (i = 0; i < PLAYER_POWER_COUNT; i++) {
        s = &p->powers[i];
        if (s->amount != 0.0f && s->kind == kind && (s->flags & mask) != 0)
            break;
    }
    if (i >= PLAYER_POWER_COUNT)
        return;
    s = &p->powers[i];
    s->time = dt < 0.0f ? 0.0f : s->time - dt;
    if (s->time <= 0.0f)
        s->amount = 0.0f;
}

/* 0x8001C2E4
 * Texture-modifier handle of the first file loaded for player slot index. */
int32_t PlayerFileTexmod(int32_t index)
{
    return GVAR(int32_t, G_PLAYER_FILES + (uint32_t)index * PLAYER_FILES_STRIDE + 0x0Cu);
}

/* 0x8001D244
 * Copy a whole player record (0x964 bytes), sixteen bytes at a time
 * (four loads, then four stores), then the last word. */
void PlayerCopy(gaddr src, gaddr dst)
{
    gaddr end = src + 0x960u;
    while (src != end) {
        uint32_t w0 = GVAR(uint32_t, src), w1 = GVAR(uint32_t, src + 4), w2 = GVAR(uint32_t, src + 8), w3 = GVAR(uint32_t, src + 12);
        GVAR(uint32_t, dst) = w0;
        GVAR(uint32_t, dst + 4) = w1;
        GVAR(uint32_t, dst + 8) = w2;
        GVAR(uint32_t, dst + 12) = w3;
        src += 16;
        dst += 16;
    }
    GVAR(uint32_t, dst) = GVAR(uint32_t, src);
}

/* 0x8001D280
 * Register the texture scrolls of the two files of player slot index. */
void PlayerFilesTexmodsAdd(int32_t index)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr f = G_PLAYER_FILES + (uint32_t)index * PLAYER_FILES_STRIDE;
    if (GVAR(int32_t, f) < 0)
        return;
    TexmodAddScroll(GVAR(gaddr, f + 0x20), GVAR(int32_t, f + 0x0C));
    TexmodAddScroll(GVAR(gaddr, f + 0x38), GVAR(int32_t, f + 0x24));
}

/* 0x8001D2D8
 * Advance the texture animations of the two files of player slot index. */
void PlayerFilesTexAnimsTick(int32_t index)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr f = G_PLAYER_FILES + (uint32_t)index * PLAYER_FILES_STRIDE;
    if (GVAR(int32_t, f) < 0)
        return;
    gdl_call_i4(FN_TEXANIMS_TICK, GVAR(gaddr, f + 0x20), 0, 0, 0);
    gdl_call_i4(FN_TEXANIMS_TICK, GVAR(gaddr, f + 0x38), 0, 0, 0);
}

/* 0x8001DEF0
 * Start a player's statistics at the minimum of each character range and
 * compute their scaled values.  (The character-data pointer is read again for
 * every statistic.) */
void PlayerStatsInit(gaddr player)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    Player *p = GPTR(Player, player);
    gaddr slot = G_PLAYER_DATA + (uint32_t)p->index * 4u;

    p->stats[0] = GVAR(float, GVAR(gaddr, slot) + CHR_STAT0_MIN);
    p->stats[1] = GVAR(float, GVAR(gaddr, slot) + CHR_STAT1_MIN);
    p->stats[2] = GVAR(float, GVAR(gaddr, slot) + CHR_STAT2_MIN);
    p->stats[3] = GVAR(float, GVAR(gaddr, slot) + CHR_STAT3_MIN);
    p->stat_scale[0] = stat_scale(FN_STAT_SCALE0, p->stats[0]);
    p->stat_scale[1] = stat_scale(FN_STAT_SCALE1, p->stats[1]);
    p->stat_scale[2] = stat_scale(FN_STAT_SCALE2, p->stats[2]);
    p->stat_scale[3] = stat_scale(FN_STAT_SCALE3, p->stats[3]);
}

/* clamp a statistic into [lo, hi]: below lo gives lo, otherwise at most hi; the c.lt.s / c.le.s of each inlined
 * copy report at their raw PCs (a NaN statistic or limit traps there) */
static float stat_clamp(float v, gaddr range, uint32_t lt_pc, uint32_t le_pc)
{
    float r = GVAR(float, range);
    if (!gfp_lt(v, r, lt_pc)) {
        r = GVAR(float, range + 4);
        if (gfp_le(v, r, le_pc))
            r = v;
    }
    return r;
}

/* 0x8001DF84
 * Reload the character data of a player and clamp its statistics into the
 * (possibly changed) ranges, then recompute their scaled values. */
void PlayerStatsReload(gaddr player)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Player *p = GPTR(Player, player);
    int32_t index = p->index;
    gaddr cd;

    gdl_call_i4(FN_PLAYER_DATA_LOAD, (uint32_t)index, (uint32_t)p->character, 0, 0);
    cd = player_data(index);
    p->stats[0] = stat_clamp(p->stats[0], cd + CHR_STAT0_MIN, 0x8001DFC8u, 0x8001DFD8u);
    p->stats[1] = stat_clamp(p->stats[1], cd + CHR_STAT1_MIN, 0x8001DFECu, 0x8001DFFCu);
    p->stats[2] = stat_clamp(p->stats[2], cd + CHR_STAT2_MIN, 0x8001E010u, 0x8001E020u);
    p->stats[3] = stat_clamp(p->stats[3], cd + CHR_STAT3_MIN, 0x8001E034u, 0x8001E044u);
    p->stat_scale[0] = stat_scale(FN_STAT_SCALE0, p->stats[0]);
    p->stat_scale[1] = stat_scale(FN_STAT_SCALE1, p->stats[1]);
    p->stat_scale[2] = stat_scale(FN_STAT_SCALE2, p->stats[2]);
    p->stat_scale[3] = stat_scale(FN_STAT_SCALE3, p->stats[3]);
}

/* 0x8001E87C
 * Copy player index's position (+0x34) to out. */
void PlayerGetPos(int32_t index, gaddr out)
{
    gaddr p = PlayerAddr(index);
    GVAR(uint32_t, out) = GVAR(uint32_t, p + 0x34);
    GVAR(uint32_t, out + 4) = GVAR(uint32_t, p + 0x38);
    GVAR(uint32_t, out + 8) = GVAR(uint32_t, p + 0x3C);
}

/* 0x8001E8C0
 * Copy player index's direction (+0x50) to out. */
void PlayerGetDir(int32_t index, gaddr out)
{
    gaddr p = PlayerAddr(index);
    GVAR(uint32_t, out) = GVAR(uint32_t, p + 0x50);
    GVAR(uint32_t, out + 4) = GVAR(uint32_t, p + 0x54);
    GVAR(uint32_t, out + 8) = GVAR(uint32_t, p + 0x58);
}

/* 0x8001E904
 * A player dies: sound, state 10, rage cleared, pick-up pop-ups removed, and
 * the player's blit freed if it owns it. */
void PlayerDie(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Player *p = PlayerAt(index);
    gdl_call_i4(FN_SOUND_498DC, (uint32_t)index, 0, 0, 0);
    p->state = 10;
    p->kill_8cc = 4;
    p->health = 0.0f;
    p->rage = 0.0f;
    gdl_call_i4(FN_POPUPS_CLEAR_PLAYER, (uint32_t)index, 0, 0, 0);
    if (GVAR(int32_t, G_IT_PLAYER) == index) {
        gaddr blit = GVAR(gaddr, G_IT_BLIT);
        GVAR(int32_t, G_IT_PLAYER) = -1;
        if (blit != 0) {
            gdl_call_i4(FN_MB_FREE_BLIT, blit, 0, 0, 0);
            GVAR(gaddr, G_IT_BLIT) = 0;
        }
    }
}

/* 0x8001E9A4
 * A player's game ends: statistics recorded, the passport updated, the
 * record reset to state 0 and the player removed from G_PLAYERS_IN_GAME. */
void PlayerGameOver(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Player *p = PlayerAt(index);
    gaddr rec = PlayerAddr(index);

    gdl_call_i4(FN_STAT_END_GAME, (uint32_t)index, (uint32_t)p->credits, 0, 0);
    if (gdl_call_i4(FN_PASSPORT_65048, rec, 0, 0, 0) != 0) {
        gdl_call_i4(FN_PASSPORT_64A8C, rec, 1, 0, 0);
        p->timer_1b0 = (uint16_t)(p->timer_1b0 + 120); /* overwritten just below (original dead store) */
    }
    p->timer_1b0 = 180;
    p->state = 0;
    p->credits = 0;
    p->play_time = 0;
    p->over_89c[0] = 0;
    p->over_89c[1] = 0;
    GVAR(uint32_t, G_PLAYERS_IN_GAME) &= ~(1u << ((uint32_t)index & 31u));
    gdl_call_i4(FN_BK_RUNESTONE, (uint32_t)index, 0, 0, 0);
}

/* 0x8001F4BC
 * Is another playing player bound to a different object that has a node and
 * flag 0x4000? */
int32_t PlayerOtherOnSolidTarget(int32_t index, gaddr target)
{
    int32_t i;
    for (i = 0; i < PLAYER_COUNT; i++) {
        Player *p = PlayerAt(i);
        gaddr t;
        if (i == index || p->state != 1)
            continue;
        t = p->target;
        if (t == 0 || t == target || GVAR(gaddr, t + OBJ_NODE) == 0)
            continue;
        if (GVAR(uint32_t, t + OBJ_FLAGS) & 0x4000u)
            return 1;
    }
    return 0;
}

/* 0x8001F52C
 * In game state 0x400F: 1 + the number of the first playing player bound to
 * an object with a node whose flags (with its parent's) contain 0x08001000
 * and one of 0x00300000; 0 if none. */
int32_t PlayerCameraTargetIndex(void)
{
    int32_t i;
    if (GVAR(int32_t, G_GAME_STATE) != 0x400F)
        return 0;
    for (i = 0; i < PLAYER_COUNT; i++) {
        Player *p = PlayerAt(i);
        gaddr t = p->target, parent;
        uint32_t flags;
        if (p->state != 1 || t == 0 || GVAR(gaddr, t + OBJ_NODE) == 0)
            continue;
        parent = GVAR(gaddr, t + OBJ_PARENT);
        flags = GVAR(uint32_t, t + OBJ_FLAGS);
        if (parent != 0)
            flags |= GVAR(uint32_t, parent + OBJ_FLAGS);
        if ((flags & 0x08001000u) == 0x08001000u && (flags & 0x00300000u) != 0)
            return i + 1;
    }
    return 0;
}

/* 0x8001F5D4
 * 1 if some player is playing (state 1) or dead (state 10), unless
 * G_CAMERA_FREEZE2 is set. */
int32_t PlayersAnyAlive(void)
{
    int32_t i;
    if (GVAR(int32_t, G_CAMERA_FREEZE2) != 0)
        return 0;
    for (i = 0; i < PLAYER_COUNT; i++) {
        int32_t s = PlayerAt(i)->state;
        if (s == 1 || s == 10)
            return 1;
    }
    return 0;
}

/* 0x8001FB18
 * When no player is playing: the item_effects_80043730 value that all
 * waiting players (state 6) share, or 0 if they differ.  Outside the attract
 * stages from 14 on it needs G_CHARACTER_SELECT. */
int32_t PlayersWaitingCommon(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    int32_t common = 0, i;
    if (GVAR(int32_t, G_ATTRACT_STAGE) < 14 && GVAR(int32_t, G_CHARACTER_SELECT) == 0)
        return 0;
    for (i = 0; i < PLAYER_COUNT; i++) {
        Player *p = PlayerAt(i);
        if (p->state == 1)
            return 0;
        if (p->state != 6)
            continue;
        if (common == 0)
            common = (int32_t)gdl_call_i4(FN_ITEM_EFFECTS_43730, PlayerAddr(i), 0, 0, 0);
        else if ((int32_t)gdl_call_i4(FN_ITEM_EFFECTS_43730, PlayerAddr(i), 0, 0, 0) != common)
            return 0;
    }
    return common;
}

/* 0x8001FFA8
 * Is player index in states 2..5? */
int32_t PlayerIsJoining(int32_t index)
{
    return (uint32_t)(PlayerAt(index)->state - 2) < 4u;
}

/* 0x8001FFE0
 * -1 if another player is in a state other than 0, 2, 3, 4, 5 and 11; else 0. */
int32_t PlayerOthersActive(int32_t index)
{
    int32_t i;
    for (i = 0; i < PLAYER_COUNT; i++) {
        int32_t s;
        if (i == index)
            continue;
        s = PlayerAt(i)->state;
        if (s == 0 || s == 4 || s == 5 || s == 2 || s == 3 || s == 11)
            continue;
        return -1;
    }
    return 0;
}

/* 0x80021A10
 * Entry *record of one of two per-character word tables. */
int32_t CharTableA(gaddr record, int32_t flag)
{
    gaddr table = flag == 0 ? G_CHAR_TABLE_A0 : G_CHAR_TABLE_A1;
    return GVAR(int32_t, table + (uint32_t)GVAR(int32_t, record) * 4u);
}

/* 0x80021A4C
 * Entry (s16 at record+0xC4) of one of two word tables. */
int32_t CharTableB(gaddr record, int32_t flag)
{
    gaddr table = flag == 0 ? G_CHAR_TABLE_B0 : G_CHAR_TABLE_B1;
    return GVAR(int32_t, table + (uint32_t)(int32_t)GVAR(int16_t, record + 0xC4) * 4u);
}

/* MADD.S fd = a * b + c at pc (product rounded first): the host causes of both steps, and Invalid for a NaN in any
 * operand (the guest FPU's rule, which a quiet NaN does not raise on the host) */
static inline float player_fp_madd(float a, float b, float c, uint32_t pc)
{
    uint32_t k = (gfp_isnan(a) || gfp_isnan(b) || gfp_isnan(c)) ? GDL_FP_INVALID : 0u;
    const float prod = gfp_host(gfp_h_mul, a, b, &k);
    const float r = gfp_host(gfp_h_add, prod, c, &k);

    gfp_report(k, pc);
    return r;
}

/* 0x80021A88
 * Count a gold change: its magnitude goes into gold_total; a negative delta
 * (gold picked up) adds its magnitude to the gold, at most 99999, and to
 * gold_got, both through single-precision arithmetic.  Every FP instruction
 * reports at its raw PC (gdl_guest_fp_ops.h): a sum of 2^31 or more makes the
 * TRUNC.W.S Invalid, which traps before the result is stored. */
void PlayerAddGold(int32_t index, int32_t delta)
{
    Player *p = PlayerAt(index);
    uint32_t mag = delta < 0 ? 0u - (uint32_t)delta : (uint32_t)delta;
    p->gold_total = (int32_t)((uint32_t)p->gold_total + mag);
    if (delta < 0) {
        float d = gfp_cvt_s_w((int32_t)(0u - (uint32_t)delta), 0x80021AD4u);
        int32_t g = gfp_trunc_w(gfp_add(gfp_cvt_s_w(p->gold, 0x80021ADCu), d, 0x80021AE0u), 0x80021AECu);
        p->gold = g;
        if (99999 < g)
            p->gold = 99999;
        p->gold_got = gfp_trunc_w(gfp_add(gfp_cvt_s_w(p->gold_got, 0x80021B08u), d, 0x80021B0Cu), 0x80021B10u);
    }
}

/* 0x80021B20
 * Experience step of a level (60 more per level, 4600 from level 61). */
int32_t LevelXpStep(int32_t level)
{
    if (level < 61)
        return (int32_t)((uint32_t)(level - 1) * 60u + 1000u);
    return 4600;
}

/* 0x80021B48
 * Experience needed to reach a level. */
int32_t LevelXp(int32_t level)
{
    if (level < 61)
        return (int32_t)(((uint32_t)level * 30u + 1000u) * (uint32_t)(level - 1));
    return (int32_t)((uint32_t)(level - 60) * 4600u + 165200u);
}

/* 0x80021BA4
 * Level for an amount of experience (1..99). */
int32_t LevelFromXp(int32_t xp)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    int32_t level = 99;
    do {
        if (!(xp < LevelXp(level)))
            return level;
        level--;
    } while (level > 0);
    return 1;
}

/* 0x80021BF4
 * Add experience to a player record (never below 0) and move its level up
 * (to 99) or down (to 1), changing each statistic by 5 per level.  Returns 1
 * after a level-up, -1 after a level-down, else 0. */
int32_t PlayerXpAdd(gaddr player, int32_t delta)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Player *p = GPTR(Player, player);
    int32_t result = 0, xp = (int32_t)((uint32_t)p->xp + (uint32_t)delta);

    p->xp = xp;
    if (xp < 0)
        p->xp = 0;
    if (delta > 0) {
        while (!(p->xp < p->xp_next)) {
            int32_t level = p->level;
            if (level >= 99)
                break;
            p->level = level + 1;
            p->xp_next = LevelXp(level + 2);
            stat_add_all(player, 5);
            result = 1;
        }
    } else if (delta < 0) {
        while (p->level >= 2) {
            int32_t need = LevelXp(p->level);
            if (!(p->xp < need))
                break;
            p->xp_next = need;
            p->level = p->level - 1;
            stat_add_all(player, -5);
            result = -1;
        }
    }
    return result;
}

/* 0x80021D38
 * Give player index experience.  kind -2: amount times 1% of the level's
 * experience step; otherwise amount doubled (and five times that in game
 * mode 3).  Kind 1 also raises rage (up to 100).  A level change plays its
 * event; for kind >= 0 the linked player gets the same experience as kind -1. */
int32_t PlayerXpGain(int32_t index, int32_t amount, int32_t kind)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    Player *p = PlayerAt(index);
    gaddr rec = PlayerAddr(index);
    int32_t changed;

    if (kind == -2) {
        const float step = gfp_mul(gfp_cvt_s_w(LevelXpStep(p->level), 0x80021DACu), 0.01f, 0x80021DB0u);

        amount = (int32_t)((uint32_t)amount * (uint32_t)gfp_trunc_w(step, 0x80021DB4u));
    } else {
        float a = gfp_cvt_s_w(amount, 0x80021DD0u);
        amount = gfp_trunc_w(gfp_add(a, a, 0x80021DD4u), 0x80021DE4u);
        if (GVAR(int32_t, G_GAME_MODE) == 3)
            amount = gfp_trunc_w(gfp_mul(gfp_cvt_s_w(amount, 0x80021E00u), 5.0f, 0x80021E04u), 0x80021E08u);
    }
    changed = PlayerXpAdd(rec, amount);
    if (kind == 1) {
        if (p->action_class < 7)
            p->rage = player_fp_madd(gfp_cvt_s_w(amount, 0x80021E4Cu), 0.025f, p->rage, 0x80021E50u);
        if (gfp_lt(100.0f, p->rage, 0x80021E64u))
            p->rage = 100.0f;
    }
    if (changed != 0) {
        if (amount < 0) {
            gdl_call_i4(FN_SOUND_4BAE8, (uint32_t)index, 0xFFFFFFFFu, 0, 0);
        } else if (amount > 0) {
            gdl_call_i4(FN_MISSILE_EVENT, 0x22, (uint32_t)index, rec + 0x44, 0);
            gdl_call_i4(FN_EFFECT_SET_PARENT, gdl_call_i4(FN_COLL_759D4, 0, (uint32_t)index, 0, 0), p->node, 0, 0);
        }
    }
    if (kind >= 0 && p->link != 0)
        PlayerXpGain(GVAR(int32_t, p->link), amount, -1);
    return changed;
}

/* 0x80021F00
 * Raise player index by a number of levels; returns the new level. */
int32_t PlayerLevelsAdd(int32_t index, int32_t levels)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    Player *p = PlayerAt(index);
    int32_t need = LevelXp(p->level + levels);
    PlayerXpAdd(PlayerAddr(index), need - p->xp + 1);
    return p->level;
}

/* 0x80021F94
 * 3 for a player in state 2, 4 in state 3, else 0. */
int32_t PlayerStateCode(int32_t index)
{
    int32_t s = PlayerAt(index)->state;
    if (s == 2)
        return 3;
    return s == 3 ? 4 : 0;
}
