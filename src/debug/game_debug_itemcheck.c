/* Module game_debug (0x80079F44 .. 0x80080B70), part 6 (wave 2 round 3): the item statistics.  The debug screen of the
 * item table (game_debug_8007dc48) shows counters of the items of a level, kept as halfword tables in 0x80201400 ..
 * 0x80201710: one counter per item kind and per player count (the table index runs over 4 counts; an item for n players
 * (n = byte +2 of the record, minus 1) counts for the player counts n .. 3).  0x8007B488 sorts one placed-item record
 * (the level's item list: halfword +0 = item definition, byte +2 = player count, +48 = a second definition) into those
 * counters through ItemDefDescribe (0x80043CDC) and returns 1 when every item was recognised.  Its twin for the entities
 * of the running level is game_debug_8007c7f8 (game_debug_itemwalk.c).  The helpers below are shared by both.
 *
 * Counter cells used here (halfwords): 0x802013AC items checked, 0x802014F0 items not recognised. */
#include "gdl_fp.h"
#include "debug_a.h"
#include "libc/gdl_libc.h"

#define G_IC_DEFS        0x8022C054u /* gaddr: table of item definitions, 80 bytes each */
#define G_IC_CHECKED     0x802013ACu /* u16: items checked */
#define G_IC_UNKNOWN     0x802014F0u /* u16: items not recognised */
#define STR_BAROBJ       0x8012EBB0u /* "BAROBJ" */
#define STR_TYPE_SUBTYPE 0x8012EBB8u /* "TYPE=0x%04X, SUBTYPE=0x%04X" */
#define FN_IC_DEBUG_PRINTF 0x800C4784u

/* the item classes (the first word of an item definition) */
enum { IC_RANDOM = -1, IC_NONE = 0, IC_POWERUP = 1, IC_CONTAINER = 2, IC_ENEMY_GEN = 3, IC_ENEMY = 4 };

int32_t EnemyTypeFromName(const char *name);               /* 0x8002453C (src/game/level_logic.h) */
int32_t EnemyAiForKind(uint32_t kind, int32_t mode, int32_t ai); /* 0x8002681C (src/game/enemy.h) */
int32_t WorldLevelCode(gaddr name);                        /* 0x8004F540 (src/game/world.h) */
void ItemDefDescribe(gaddr def, int32_t *type, int32_t *subtype, int32_t *amount, uint32_t *flags, gaddr *name); /* 0x80043CDC */

/* one counter of a table: halfword cells, wrapping at 16 bits */
#define CNT(a) GVAR(uint16_t, (a))

/* count the item for the player counts from .. 3 in the table at `base` */
void game_debug_bump(uint32_t base, int32_t from)
{
    int32_t i;

    for (i = from; i < 4; i++) CNT(base + 2u * (uint32_t)i) = (uint16_t)(CNT(base + 2u * (uint32_t)i) + 1u);
}

/* an item that no counter takes */
void game_debug_unknown(void)
{
    CNT(G_IC_UNKNOWN) = (uint16_t)(CNT(G_IC_UNKNOWN) + 1u);
}

/* power-up subtype 5 (a key / door item): its pick-up flags select the counter; the low four bits (if no flag of the higher
 * groups is set) select among the numbered kinds */
void game_debug_flags_5(uint32_t f, int32_t from)
{
    uint32_t kind = f & 0xFu;

    if (f & 0x80000u) game_debug_bump(0x80201558u, from);
    else if (f & 0x400000u) game_debug_bump(0x80201588u, from);
    else if (f & 0x200000u) game_debug_bump(0x80201560u, from);
    else if (f & 0x100000u) game_debug_bump(0x80201590u, from);
    else if (f & 0x10000000u) game_debug_bump(0x802016A0u, from);
    else if (f & 0x20000000u) game_debug_bump(0x802016A8u, from);
    else if (kind == 1) game_debug_bump(0x80201598u, from);
    else if (kind == 2) game_debug_bump(0x802015A0u, from);
    else if (kind == 3) game_debug_bump(0x802015A8u, from);
    else if (kind == 4) game_debug_bump(0x802015B0u, from);
    else game_debug_unknown();
}

/* power-up subtype 6: a counter for each flag that is set (the 0x100000 flag excludes the 0x10000 one) */
void game_debug_flags_6(uint32_t f, int32_t from)
{
    if (f & 0x100000u) game_debug_bump(0x802015D0u, from);
    else if (f & 0x10000u) game_debug_bump(0x80201568u, from);
    if (f & 0x80000u) game_debug_bump(0x802015C0u, from);
    if (f & 0x20000u) game_debug_bump(0x802015C8u, from);
    if (f & 0x200000u) game_debug_bump(0x802016D0u, from);
    if (f & 0x400000u) game_debug_bump(0x802016C8u, from);
    if (f & 0x800000u) game_debug_bump(0x802016F8u, from);
    if (f == 0) game_debug_unknown();
}

/* power-up subtype 9: one counter for each flag that is set */
void game_debug_flags_9(uint32_t f, int32_t from)
{
    if (f & 0x4u) game_debug_bump(0x80201548u, from);
    if (f & 0x2u) game_debug_bump(0x80201550u, from);
    if (f & 0x8u) game_debug_bump(0x802015B8u, from);
    if (f & 0x1u) game_debug_bump(0x80201648u, from);
    if (f & 0x10u) game_debug_bump(0x80201650u, from);
    if (f & 0x20u) game_debug_bump(0x80201658u, from);
    if (f & 0x40u) game_debug_bump(0x80201660u, from);
    if (f & 0x80u) game_debug_bump(0x80201668u, from);
    if (f & 0x100u) game_debug_bump(0x802016B0u, from);
    if (f & 0x200u) game_debug_bump(0x802016B8u, from);
    if (f & 0x400u) game_debug_bump(0x802016C0u, from);
    if (f & 0x20000u) game_debug_bump(0x802016F0u, from);
    if (f & 0x40000u) game_debug_bump(0x80201700u, from);
    if (f == 0) game_debug_unknown();
}

/* a power-up (class 1) by subtype.  `second` = the item was a container or had a second definition (subtype -1 / 0 then
 * count in a table of their own instead of being unknown). */
void game_debug_powerup(int32_t sub, int32_t val, uint32_t flags, int second, int32_t from)
{
    int32_t s0;

    switch (sub) {
    case -1:
    case 0:
        if (!second) game_debug_unknown();
        else game_debug_bump(0x80201680u, from);
        break;
    case 1: /* a slot of the slot table */
        s0 = game_debug_8007af54(val);
        game_debug_bump(0x80201428u + 10u * (uint32_t)s0, from);
        break;
    case 2: game_debug_bump(0x802013D0u, from); break;
    case 3:
        s0 = val == 0 ? 2 : val < 0 ? 3 : (val != 50);
        game_debug_bump(0x80201490u + 8u * (uint32_t)s0, from);
        break;
    case 4:
        s0 = flags == 0 ? 4 : (int32_t)flags - 1;
        game_debug_bump(0x802013D8u + 8u * (uint32_t)s0, from);
        break;
    case 5: game_debug_flags_5(flags, from); break;
    case 6: game_debug_flags_6(flags, from); break;
    case 7: game_debug_bump(0x80201540u, from); break;
    case 9: game_debug_flags_9(flags, from); break;
    case 10: game_debug_bump(0x80201670u, from); break;
    case 12: game_debug_bump(0x802016E0u, from); break;
    case 13: game_debug_bump(0x802016E8u, from); break;
    case 14: game_debug_bump(0x802016D8u, from); break;
    default: game_debug_unknown(); break; /* 8, 11 and everything else */
    }
}

/* the counter row of an enemy by its AI class (EnemyAiForKind result 3 .. 27), -1 = none */
int32_t game_debug_ai_row(int32_t ai)
{
    switch (ai) {
    case 3: return 0;
    case 15: return 2;
    case 16: case 23: return 3;
    case 17: case 26: return 4;
    case 18: return 5;
    case 19: return 1;
    case 27: return 6;
    default: return -1;
    }
}

/* the counter row of an enemy by its type (the second-definition variant of the lookup) */
int32_t game_debug_type_row(int32_t kind)
{
    if (kind == 27) return 0;
    if (kind < 28) return kind == 26 ? 1 : -1;
    return kind == 28 ? 6 : -1;
}

/* 0x8007B488
 * Sort the placed-item record `rec` into the counters.  Returns -1 when `rec` ends the list (negative definition), else
 * 1 if no item of it was unknown. */
int32_t game_debug_8007b488(gaddr rec)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr fr = gdl_guest_frame(80);
    int32_t unknown_before = (int16_t)CNT(G_IC_UNKNOWN);
    int32_t from, type, sub, val, i, ret;
    uint32_t flags;
    gaddr def, name;
    int second = 0, known = 0;

#define FRAME_OUT() GPTR(int32_t, fr + 24), GPTR(int32_t, fr + 28), GPTR(int32_t, fr + 32), GPTR(uint32_t, fr + 36), GPTR(gaddr, fr + 40)
    if ((int16_t)GVAR(int16_t, rec) < 0) {
        gdl_guest_frame_release();
        return -1;
    }
    def = DBG_U32(G_IC_DEFS) + (uint32_t)(int32_t)GVAR(int16_t, rec) * 80u;
    CNT(G_IC_CHECKED) = (uint16_t)(CNT(G_IC_CHECKED) + 1u);
    ItemDefDescribe(def, FRAME_OUT());
    from = GVAR(int8_t, rec + 2);
    if (from > 0) from--;

    if (GVAR(int32_t, fr + 24) == IC_CONTAINER) { /* a container: it counts as itself and the item it holds */
        if (gdl_strcmp(GPTR(const char, DBG_U32(fr + 40)), GPTR(const char, STR_BAROBJ)) != 0) {
            int32_t s0 = DBG_I32(def + 4) == 48;

            if (s0) known = 1;
            game_debug_bump(0x802013B0u + 8u * (uint32_t)s0, from);
        } else if (DBG_I32(def + 4) == 48) {
            known = 1;
            game_debug_bump(0x80201698u, from);
        }
        if (GVAR(int32_t, rec + 48) >= 0) {
            second = 1;
            ItemDefDescribe(DBG_U32(G_IC_DEFS) + (uint32_t)GVAR(int32_t, rec + 48) * 80u, FRAME_OUT());
        }
    }

    type = GVAR(int32_t, fr + 24);
    sub = GVAR(int32_t, fr + 28);
    val = GVAR(int32_t, fr + 32);
    flags = GVAR(uint32_t, fr + 36);
    name = GVAR(gaddr, fr + 40);

    if (type == -1) {
        game_debug_unknown();
    } else if ((uint32_t)(type + 1) < 15u && type != IC_NONE) {
        switch (type) {
        case IC_POWERUP:
            game_debug_powerup(sub, val, flags, second, from);
            break;
        case IC_CONTAINER:
            if (DBG_I32(def + 4) == 43) game_debug_bump(0x80201570u, from);
            break;
        case IC_ENEMY_GEN: { /* an enemy generator: its enemy type and AI, and a row by the player count of the record */
            int32_t kind, mode = (int16_t)GVAR(int16_t, rec + 48), s0 = mode, ai = (int16_t)GVAR(int16_t, rec + 50);
            uint32_t a;

            if (s0 > 0) s0--;
            if ((uint16_t)ai < 50u) {
                kind = EnemyTypeFromName(GPTR(const char, name));
                a = (uint32_t)EnemyAiForKind((uint32_t)kind, mode, ai);
                if (a < 50u) CNT(0x802015D8u + 2u * a) = (uint16_t)(CNT(0x802015D8u + 2u * a) + 1u);
            }
            for (i = from; i < 4; i++) {
                CNT(0x80201400u + 8u * (uint32_t)s0 + 2u * (uint32_t)i) = (uint16_t)(CNT(0x80201400u + 8u * (uint32_t)s0 + 2u * (uint32_t)i) + 1u);
                if (GVAR(uint8_t, rec + 3) & 1u)
                    CNT(0x80201420u + 2u * (uint32_t)i) = (uint16_t)(CNT(0x80201420u + 2u * (uint32_t)i) + 1u);
                else
                    CNT(0x80201418u + 2u * (uint32_t)i) = (uint16_t)(CNT(0x80201418u + 2u * (uint32_t)i) + 1u);
            }
            break;
        }
        case IC_ENEMY: { /* an enemy: the row of the AI class (or of the enemy type if the item had a second definition) */
            int32_t kind = EnemyTypeFromName(GPTR(const char, name)), ai, row;
            uint32_t a;

            ai = EnemyAiForKind((uint32_t)kind, (int16_t)GVAR(int16_t, rec + 48), (int16_t)GVAR(int16_t, rec + 50));
            a = (uint32_t)ai;
            if (a < 50u) CNT(0x802015D8u + 2u * a) = (uint16_t)(CNT(0x802015D8u + 2u * a) + 1u);
            row = second ? game_debug_type_row(kind) : game_debug_ai_row(ai);
            if (row >= 0) game_debug_bump(0x80201508u + 8u * (uint32_t)row, from);
            break;
        }
        case 5: game_debug_bump(0x80201580u, from); break;
        case 6: game_debug_bump(0x80201640u, from); break;
        case 7: game_debug_bump(0x802013C8u, from); break;
        case 8: game_debug_bump(0x802014B0u + 8u * (uint32_t)sub, from); break;
        case 9:
            if ((WorldLevelCode(rec + 52) >> 8) == 12) game_debug_bump(0x80201678u, from);
            else game_debug_bump(0x802014E8u, from);
            break;
        case 10:
            if (sub == 44) game_debug_bump(0x80201688u, from);
            else if (sub == 45) game_debug_bump(0x80201690u, from);
            else game_debug_bump(0x80201570u, from);
            break;
        case 11: game_debug_bump(0x802014F8u, from); break;
        case 12: game_debug_bump(0x80201500u, from); break;
        case 13: game_debug_bump(0x80201578u, from); break;
        }
    } else if (!known) { /* class 0 or an unknown class */
        if (second) {
            for (i = from; i < 4; i++) {
                CNT(0x80201680u + 2u * (uint32_t)i) = (uint16_t)(CNT(0x80201680u + 2u * (uint32_t)i) + 1u);
                CNT(0x80201698u + 2u * (uint32_t)i) = (uint16_t)(CNT(0x80201698u + 2u * (uint32_t)i) + 1u);
            }
        } else {
            CNT(G_IC_UNKNOWN) = (uint16_t)(CNT(G_IC_UNKNOWN) + 1u);
            gdl_call_i4(FN_IC_DEBUG_PRINTF, STR_TYPE_SUBTYPE, (uint32_t)type, (uint32_t)sub, 0);
        }
    }
    ret = (int16_t)CNT(G_IC_UNKNOWN) == unknown_before;
    gdl_guest_frame_release();
    return ret;
#undef FRAME_OUT
}
