/* Player module: damage and healing of a player (module player). */
#include "gdl_fp.h"
#include "player.h"

static void sound1(gaddr fn, int32_t index) { gdl_call_i4(fn, (uint32_t)index, 0, 0, 0); }

/* 0x8001EC5C
 * Damage player index by amount (negative: healing).  flags 0x8000 marks
 * damage that ignores the protections (and the god modes of
 * G_PLAYER_DAMAGE_MODE); otherwise nothing happens to a waiting player
 * (state 6), while G_WORLD_CE9C is set, or during a boss fight whose boss
 * (G_BOSS_CREATURE) is not active, and in a level the pace scales damage
 * above 1.  Some animations (+0x228 0x47..0x49, 0x6F..0x7A), flag 0x10 of
 * +0x8FE and a link (+0x610) make the player immune.  The missile code
 * adjusts amount and flags (missiles_8008d234); flag 0x40000000 does nothing
 * to a player with power-up flag 1.  Damage above 1 is first taken from
 * the rage when a rage power (+0x8FE 0x700) is on, else a hit of more than
 * 15 that rage could pay starts the rage missile after a minute of play.
 * Health, the totals and the hit direction (vec, optional) are updated; at
 * 0 the player dies (returns 1).  Crossing 200, 150 or 50 health starts a
 * warning (IOASIC coin-door state picks the 200 message) and its sound;
 * otherwise sound selects the hurt sound: 2 always, 3 the other one, 1 by
 * damage taken (60 at once or every 30), and for 1 the grunt with its kind
 * (flags 0x20000 / 0x40000) at most every 30 frames.  Returns 0. */
int32_t PlayerDamage(int32_t index, float amount, int32_t sound, uint32_t flags, gaddr vec)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr rec = PlayerAddr(index);
    Player *p = PlayerAt(index);
    gaddr frame = gdl_guest_frame(0x40);
    gaddr a_amount = frame + 0x44, a_flags = frame + 0x4C; /* the argument home slots: missiles_8008d234 changes them */
    int32_t mode = GVAR(int32_t, G_PLAYER_DAMAGE_MODE), before, after, result = 0;
    float old_health, h;

    if (mode < 2)
        mode = (0 < mode && !(amount == -1.0f)) ? 1 : 0;
    GVAR(float, a_amount) = amount;
    GVAR(uint32_t, a_flags) = flags;
    if (!(flags & 0x8000u)) {
        if (!(mode < 3) || p->state == 6 || GVAR(int32_t, G_WORLD_CE9C) != 0)
            goto out;
        if (GVAR(int32_t, G_LEVEL_STATE) >= 0) {
            int32_t boss = GVAR(int32_t, G_BOSS_CREATURE);
            if (boss >= 0 && GVAR(int32_t, G_CREATURES + (uint32_t)boss * CREATURE_RECORD_STRIDE + 0x9C) != 1)
                goto out;
        }
        if (1.0f < GVAR(float, a_amount) && GVAR(int32_t, G_LEVEL_STATE) < 0) {
            float pace = p->pace;
            if (0.0f <= pace && pace <= 0.8f)
                GVAR(float, a_amount) = GVAR(float, a_amount) * pace;
            else if (2.5f <= p->pace)
                GVAR(float, a_amount) = GVAR(float, a_amount) + GVAR(float, a_amount);
            else if (1.5f < p->pace)
                GVAR(float, a_amount) = GVAR(float, a_amount) * (p->pace - 0.5f);
        }
    }
    {
        uint32_t anim = GVAR(uint32_t, rec + 0x228);
        if (anim - 0x47u < 3u || anim - 0x6Fu < 0xCu)
            goto out;
    }
    if ((GVAR(uint16_t, rec + 0x8FE) & 0x10u) != 0 || p->link != 0)
        goto out;
    gdl_call_i4(FN_MISSILE_DAMAGE_ADJUST, a_amount, a_flags, p->flags_f8, gdl_fbits(p->stat_scale[1]));
    if ((GVAR(uint32_t, a_flags) & 0x40000000u) && (p->flags_fc & 1u))
        GVAR(uint32_t, a_amount) = 0;

    amount = GVAR(float, a_amount);
    if (1.0f < amount) {
        uint16_t f8fe = GVAR(uint16_t, rec + 0x8FE);
        if (f8fe & 0x700u) {
            float rage = p->rage;
            if (amount * 0.5f <= rage) {
                float paid = rage, rest, s;
                if (amount <= rage)
                    paid = amount;
                p->rage = rage - paid;
                rest = amount - paid;
                if (!(GVAR(int16_t, rec + 0x1BA) > 0)) {
                    s = paid * 0.01f;
                    if (s < 0.333f)
                        s = 0.333f;
                    else
                        s = s <= 1.0f ? s : 1.0f;
                    gdl_call_i4(FN_RAGE_BURST, (uint32_t)p->index, gdl_fbits(s), 0, 0);
                    GVAR(uint16_t, rec + 0x8FE) |= 0x2000u;
                    GVAR(int16_t, rec + 0x1BA) = (int16_t)(int32_t)(s * 60.0f);
                }
                GVAR(float, a_amount) = rest;
            }
        } else if (15.0f < amount && amount * 0.5f <= p->rage && !(f8fe & 0x2000u) && !(p->play_time < 0xE11)) {
            gdl_call_i4(FN_MISSILE_EVENT, 0x7D, (uint32_t)p->index, rec + 0x44, 0);
        }
    }

    amount = GVAR(float, a_amount);
    old_health = p->health;
    if (amount < 0.0f) {
        p->health = old_health - amount;
        p->pace_8b4 = p->pace_8b4 - amount;
        GVAR(float, rec + 0x8BC) = GVAR(float, rec + 0x8BC) + amount;
        if (GVAR(uint32_t, a_flags) & 0x8000u) {
            if (GVAR(uint32_t, a_flags) & 0xFu)
                GVAR(uint32_t, rec + 0x860) &= ~0xFu;
            GVAR(uint32_t, rec + 0x860) |= GVAR(uint32_t, a_flags);
            if (vec != 0) {
                GVAR(float, rec + 0x868) = GVAR(float, vec) + GVAR(float, rec + 0x868);
                GVAR(float, rec + 0x86C) = GVAR(float, vec + 4) + GVAR(float, rec + 0x86C);
                GVAR(float, rec + 0x870) = GVAR(float, vec + 8) + GVAR(float, rec + 0x870);
            }
        }
    } else {
        if (mode == 0 && !(GVAR(uint32_t, a_flags) & 0x8000u)) {
            p->health = old_health - amount;
            p->pace_8b8 = p->pace_8b8 + amount;
            GVAR(float, rec + 0x8BC) = GVAR(float, rec + 0x8BC) + amount;
            if (GVAR(int32_t, G_BOSS_FIGHT) != 0)
                GVAR(float, G_BOSS_DAMAGE + (uint32_t)index * 4u) = GVAR(float, G_BOSS_DAMAGE + (uint32_t)index * 4u) + amount;
        }
        GVAR(float, rec + 0x85C) = GVAR(float, rec + 0x85C) + GVAR(float, a_amount);
        if (mode < 2) {
            if (GVAR(uint32_t, a_flags) & 0xFu)
                GVAR(uint32_t, rec + 0x860) &= ~0xFu;
            if (GVAR(float, a_amount) <= 2.0f)
                GVAR(uint32_t, a_flags) &= 0xFFFEFF8Fu;
            GVAR(uint32_t, rec + 0x860) |= GVAR(uint32_t, a_flags);
            if (vec != 0) {
                GVAR(float, rec + 0x868) = GVAR(float, vec) + GVAR(float, rec + 0x868);
                GVAR(float, rec + 0x86C) = GVAR(float, vec + 4) + GVAR(float, rec + 0x86C);
                GVAR(float, rec + 0x870) = GVAR(float, vec + 8) + GVAR(float, rec + 0x870);
            }
            if (0.0f < GVAR(float, a_amount)) {
                if (GVAR(uint32_t, a_flags) & 0x800u)
                    GVAR(float, rec + 0x828) = GVAR(float, G_GAME_TIME) + 1.0f;
                if (GVAR(uint32_t, a_flags) & 0x1000u)
                    GVAR(float, rec + 0x828) = GVAR(float, G_GAME_TIME) + 0.06666667f;
            }
        }
    }

    h = p->health;
    if (h <= 0.0f) {
        PlayerDie(index);
        result = 1;
        goto out;
    }
    before = (int32_t)(old_health + 0.5f);
    after = (int32_t)(h + 0.5f);
    if (0.0f < GVAR(float, a_amount))
        GVAR(float, rec + 0x8D0) = GVAR(float, rec + 0x8D0) + GVAR(float, a_amount);
    if (!(before < 201) && after < 201) {
        int32_t ev;
        gdl_call_i4(FN_IOASIC_22A0, 1u << (index & 31), 0, 0, 0);
        if (gdl_call_i4(FN_IOASIC_1C5C, 0, 0, 0, 0) == 0 || ((int32_t)gdl_call_i4(FN_IOASIC_1D08, 1, 0, 0, 0) >> 16) != 0)
            ev = 0x37;
        else
            ev = 0xC;
        if (gdl_call_i4(FN_MISSILE_EVENT, (uint32_t)ev, (uint32_t)index, rec + 0x44, 0) == 0)
            gdl_call_i4(FN_SOUND_WARNING, 0, (uint32_t)index, 0, 0);
        goto grunt;
    }
    if (!(before < 151) && after < 151) {
        if (gdl_call_i4(FN_MISSILE_EVENT, 0xD, (uint32_t)index, rec + 0x44, 0) == 0)
            gdl_call_i4(FN_SOUND_WARNING, 1, (uint32_t)index, 0, 0);
        goto grunt;
    }
    if (!(before < 51) && after < 51) {
        gdl_call_i4(FN_SOUND_WARNING, (GVAR(uint32_t, G_GAME_TIME_MS) & 1u) ? 3u : 2u, (uint32_t)index, 0, 0);
        goto grunt;
    }
    if (sound == 2) {
        if (0.0f < GVAR(float, a_amount))
            sound1(FN_SOUND_HURT, index);
        GVAR(float, rec + 0x8D0) = 0.0f;
    } else if (sound == 3) {
        sound1(FN_SOUND_HURT3, index);
        GVAR(uint32_t, rec + 0x8D0) = 0;
    } else if (sound != 0) {
        if (!(before - after < 0x3D)) {
            if (0.0f < GVAR(float, a_amount))
                sound1(FN_SOUND_HURT, index);
            sound = 0;
            GVAR(float, rec + 0x8D0) = 0.0f;
        } else {
            float t = GVAR(float, rec + 0x8D0);
            if (30.0f <= t) {
                GVAR(float, rec + 0x8D0) = t - 30.0f;
                if (0.0f < GVAR(float, a_amount))
                    sound1(FN_SOUND_HURT, index);
                sound = 0;
            }
        }
    }
grunt:
    if (sound != 1)
        goto out;
    if (GVAR(uint32_t, a_flags) & 0x800u) {
        if (0.0f < GVAR(float, a_amount))
            sound1(FN_SOUND_BURN, index);
        goto out;
    }
    if (GVAR(int16_t, rec + 0x1AC) > 0)
        goto out;
    {
        uint32_t kind = (GVAR(uint32_t, a_flags) & 0x20000u) ? 1u : ((GVAR(uint32_t, a_flags) & 0x40000u) ? 2u : 0u);
        if (0.0f < GVAR(float, a_amount))
            gdl_call_i4(FN_SOUND_GRUNT, (uint32_t)index, kind, 0, 0);
        GVAR(int16_t, rec + 0x1AC) = 30;
    }
out:
    gdl_guest_frame_release();
    return result;
}
