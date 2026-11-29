/* Module game_debug (0x80079F44 .. 0x80080B70), part 7 (wave 2 round 3): the item check of the running level
 * (0x8007C7F8, called by the item table screen game_debug_8007dc48).  It clears the counters (game_debug_8007afc0), then
 * sorts every entity of the level (216-byte records at 0x8021CDA8, count at 0x8021CDA0) into the same counters as
 * game_debug_8007b488 does for the placed items (game_debug_itemcheck.c, which holds the shared helpers); an item that no
 * counter takes is reported with FatalError ("CHECK ITEM %X", entity number) after its record.
 *
 * Entity fields used: +0 item definition, +4 a node (position at +96..), +172 halfword (-1 = no item; 0x40 = flag), +176
 * byte (2 = a pick-up that is not counted), +180 byte (player count), +196 halfword (second definition / enemy kind),
 * +198 / +199 / +202 / +203 bytes (enemy mode and AI). */
#include "gdl_fp.h"
#include "debug_a.h"
#include "libc/gdl_libc.h"

#define G_IW_DEFS        0x8022C054u /* gaddr: table of item definitions, 80 bytes each */
#define G_IW_CHECKED     0x802013ACu /* u16: items checked */
#define G_IW_UNKNOWN     0x802014F0u /* u16: items not recognised */
#define STR_BAROBJ       0x8012EBB0u /* "BAROBJ" */
#define STR_CHECK_ITEM_X 0x8012ED0Cu /* "CHECK ITEM %X" */
#define STR_CHECK_4      0x8012ECBCu /* "(4)CHECK ITEM %02X" */
#define STR_CHECK_6      0x8012ECF8u /* "(6)CHECK ITEM %02X" */
#define STR_BAD_AI       0x8012ECD0u /* "CHECK ITEM: BAD ENEMYINFO AI, %d, ai=%d" */
#define FN_IW_DEBUG_PRINTF 0x800C4784u
#define FN_IW_FATAL_ERROR  0x800C486Cu

int32_t EnemyAiForKind(uint32_t kind, int32_t mode, int32_t ai); /* 0x8002681C (src/game/enemy.h) */
void ItemDefDescribe(gaddr def, int32_t *type, int32_t *subtype, int32_t *amount, uint32_t *flags, gaddr *name); /* 0x80043CDC */

#define CNT(a) GVAR(uint16_t, (a))

static void count_up(uint32_t a) { CNT(a) = (uint16_t)(CNT(a) + 1u); }

/* 0x8007C7F8 */
void game_debug_8007c7f8(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr fr = gdl_guest_frame(104);
    gaddr ent;
    int32_t number = 0;

#define DESCRIBE(def) ItemDefDescribe((def), GPTR(int32_t, fr + 40), GPTR(int32_t, fr + 44), GPTR(int32_t, fr + 48), \
                                      GPTR(uint32_t, fr + 52), GPTR(gaddr, fr + 56))
    game_debug_8007afc0();
    ent = DBG_U32(G_HUD_ENTITY_LIST);
    if (DBG_I32(G_HUD_ENTITY_COUNT) <= 0) {
        gdl_guest_frame_release();
        return;
    }
    do {
        if (GVAR(int16_t, ent + 172) != -1) {
            int32_t from, type, sub, val;
            uint32_t flags;
            int second = 0;

            /* (the original copies the position of the entity's node, +96..+104 of the word at +4, into three frame locals
             * that nothing reads) */
            count_up(G_IW_CHECKED);
            from = GVAR(int8_t, ent + 180);
            if (from > 0) from--;
            DESCRIBE(DBG_U32(ent));
            if (GVAR(int32_t, fr + 40) == 2) { /* a container: it counts as itself and the item it holds */
                gaddr def = DBG_U32(ent);

                if (gdl_strcmp(GPTR(const char, def + 40), GPTR(const char, STR_BAROBJ)) != 0) {
                    uint32_t s = DBG_I32(def + 4) == 48;

                    game_debug_bump(0x802013B0u + 8u * s, from);
                } else if (DBG_I32(def + 4) == 48) {
                    game_debug_bump(0x80201698u, from);
                }
                second = 1;
                DESCRIBE(DBG_U32(G_IW_DEFS) + (uint32_t)(int32_t)GVAR(int16_t, ent + 196) * 80u);
            }
            type = GVAR(int32_t, fr + 40);
            sub = GVAR(int32_t, fr + 44);
            val = GVAR(int32_t, fr + 48);
            flags = GVAR(uint32_t, fr + 52);

            if ((uint32_t)(type + 1) >= 15u || type == 2) {
                /* class 2 again, or no class: a definition that is not an item */
                gdl_call_i4(FN_IW_DEBUG_PRINTF, STR_CHECK_6, (uint32_t)number, 0, 0);
                count_up(G_IW_UNKNOWN);
            } else {
                switch (type) {
                case -1:
                case 0:
                    if (!second) count_up(G_IW_UNKNOWN);
                    else game_debug_bump(0x80201680u, from);
                    break;
                case 1: /* power-up */
                    if (second && GVAR(int8_t, ent + 176) == 2) break;
                    if (sub == -1 || sub == 0) break;
                    if (sub == 8 || sub == 11 || (uint32_t)(sub + 1) >= 16u) {
                        gdl_call_i4(FN_IW_DEBUG_PRINTF, STR_CHECK_4, (uint32_t)number, 0, 0);
                        count_up(G_IW_UNKNOWN);
                    } else {
                        game_debug_powerup(sub, val, flags, 1, from);
                    }
                    break;
                case 3: { /* enemy generator: the AI of the kind in +196, counted by the player count */
                    int32_t mode = GVAR(int8_t, ent + 202), ai = EnemyAiForKind((uint32_t)(int32_t)GVAR(int16_t, ent + 196),
                                                                               GVAR(int8_t, ent + 202), GVAR(int8_t, ent + 203)), i;

                    if (mode > 0) mode--;
                    if ((uint32_t)ai < 50u) count_up(0x802015D8u + 2u * (uint32_t)ai);
                    for (i = from; i < 4; i++) {
                        count_up(0x80201400u + 8u * (uint32_t)mode + 2u * (uint32_t)i);
                        if (GVAR(uint16_t, ent + 172) & 0x40u) count_up(0x80201420u + 2u * (uint32_t)i);
                        else count_up(0x80201418u + 2u * (uint32_t)i);
                    }
                    break;
                }
                case 4: { /* enemy: the row of the AI class (or of the kind if the item had a second definition) */
                    int32_t ai = EnemyAiForKind((uint32_t)(int32_t)GVAR(int16_t, ent + 196), GVAR(int8_t, ent + 198),
                                                GVAR(int8_t, ent + 199)), row;

                    if ((uint32_t)ai < 50u) count_up(0x802015D8u + 2u * (uint32_t)ai);
                    row = second ? game_debug_type_row((int32_t)GVAR(int16_t, ent + 196)) : game_debug_ai_row(ai);
                    if (row < 0) {
                        gdl_call_i4(FN_IW_DEBUG_PRINTF, STR_BAD_AI, (uint32_t)number, (uint32_t)ai, 0);
                    } else {
                        game_debug_bump(0x80201508u + 8u * (uint32_t)row, from);
                    }
                    break;
                }
                case 5: game_debug_bump(0x80201580u, from); break;
                case 6: game_debug_bump(0x80201640u, from); break;
                case 7: game_debug_bump(0x802013C8u, from); break;
                case 8: game_debug_bump(0x802014B0u + 8u * (uint32_t)sub, from); break;
                case 9:
                    if (DBG_I32(DBG_U32(ent) + 4) == 50) game_debug_bump(0x80201678u, from);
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
            }
            if ((int16_t)CNT(G_IW_UNKNOWN) != 0) gdl_call_i4(FN_IW_FATAL_ERROR, STR_CHECK_ITEM_X, (uint32_t)number, 0, 0);
        }
        number++;
        ent += 216;
    } while (number < DBG_I32(G_HUD_ENTITY_COUNT));
    gdl_guest_frame_release();
#undef DESCRIBE
}
