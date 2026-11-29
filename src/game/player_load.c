/* Player module: model and animation files of the four player slots (module player). */
#include "gdl_fp.h"
#include "player.h"
#include "texmod.h" /* texmod module called as C (harness owner round 5) */

static gaddr files_of(int32_t index) { return G_PLAYER_FILES + (uint32_t)index * PLAYER_FILES_STRIDE; }
static gaddr char_dir(int32_t character) { return STR_CHAR_DIRS + (uint32_t)character * 4u; }
static gaddr colour_name(int32_t colour) { return GVAR(gaddr, G_COLOUR_NAMES + (uint32_t)colour * 4u); }

/* MBOX_LoadModel(path, slot, 0, 0, old) */
static gaddr model_load(gaddr slot, gaddr old)
{
    gdl_guest_regs r = { { G_PLAYER_PATH, slot, 0, 0 } };
    r.stack[0] = old;
    r.stack_words = 1;
    gdl_guest_call(FN_MBOX_LOAD_MODEL, &r);
    return r.v0;
}
static void sprintf4(gaddr fmt, uint32_t a2, uint32_t a3) { gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, fmt, a2, a3); }

/* 0x8001D328
 * Load the default model of player slot index ("players/<dir>/<colour>", the
 * directory chosen by G_LOWRES) and mark the slot as holding no
 * character.  Returns the model. */
gaddr PlayerDefaultModelLoad(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr f = files_of(index), model;
    sprintf4(STR_PLAYERS_FMT, GVAR(gaddr, G_DEFAULT_DIRS + (uint32_t)GVAR(int32_t, G_LOWRES) * 4u), colour_name(index));
    model = model_load(GVAR(gaddr, f + 0x14), GVAR(gaddr, f + 0x0C));
    GVAR(gaddr, f + 0x0C) = model;
    GVAR(int32_t, f) = -1;
    GVAR(int32_t, f + 8) = 0;
    return model;
}

/* 0x8001D3DC
 * Load the model of a player record into a slot of files: the character's
 * model in the given colour (a negative colour: the player's own), the
 * levelled model "<colour><level/10>0" for characters that have them, or the
 * model named by name; then the character's animation file "anim.rom" (into
 * the slot's buffer when it has a size) and its animation tree.  Characters 8
 * and above share the animations of character - 8.  Returns the model. */
gaddr PlayerModelLoad(int32_t index, gaddr player, int32_t colour, gaddr name, gaddr files)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    Player *p = GPTR(Player, player);
    int32_t character = p->character, anim_char = character, tens = p->level / 10;
    gaddr model;

    if (!(-1 < colour))
        colour = index;
    if (character >= 8)
        anim_char = character - 8;
    if (name != 0) {
        sprintf4(STR_PLAYERS_FMT, char_dir(character), name);
    } else if (GVAR(int32_t, G_LEVELLED_MODELS + (uint32_t)character * 4u) != 0) {
        gdl_guest_regs r = { { G_PLAYER_PATH, STR_PLAYERS_LEVEL_FMT, char_dir(character), colour_name(colour) } };
        r.stack[0] = (uint32_t)tens;
        r.stack_words = 1;
        gdl_guest_call(FN_SPRINTF, &r);
    } else {
        sprintf4(STR_PLAYERS_FMT, char_dir(character), colour_name(colour));
    }
    model = model_load(GVAR(gaddr, files + 0x14), GVAR(gaddr, files + 0x0C));
    GVAR(gaddr, files + 0x0C) = model;
    GVAR(int32_t, files) = character;
    GVAR(gaddr, files + 8) = name;
    sprintf4(STR_PLAYERS_ANIM_FMT, char_dir(anim_char), 0);
    if (GVAR(int32_t, files + 0x18) > 0)
        gdl_call_i4(FN_FILE_LOAD_INTO, G_PLAYER_PATH, STR_ANIM_ROM, GVAR(uint32_t, files + 0x18), GVAR(gaddr, files + 0x20));
    else
        GVAR(gaddr, files + 0x20) = gdl_call_i4(FN_FILE_LOAD, G_PLAYER_PATH, STR_ANIM_ROM, 0, 0);
    GVAR(gaddr, files + 0x10) = gdl_call_i4(FN_ATREE_ALLOC, GVAR(gaddr, files + 0x20), model, GVAR(gaddr, files + 0x10), 0);
    return model;
}

/* 0x8001D5B8
 * Load both files of player slot index: the model (PlayerModelLoad) and the
 * effects model "players/<dir>/sfx<colour>" with its animations, then
 * register the texture scrolls of both.  A colour outside 0..3 means the
 * slot's own.  Returns the model. */
gaddr PlayerModelsLoad(int32_t index, gaddr player, int32_t colour, gaddr name)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    Player *p = GPTR(Player, player);
    gaddr f = files_of(index), model, sfx;
    int32_t anim_char;

    model = PlayerModelLoad(index, player, colour, name, f);
    anim_char = p->character;
    if (anim_char >= 8)
        anim_char -= 8;
    if (!((uint32_t)colour < 4u))
        colour = index;
    sprintf4(STR_PLAYERS_SFX_FMT, char_dir(anim_char), colour_name(colour));
    sfx = model_load(GVAR(gaddr, f + 0x2C), GVAR(gaddr, f + 0x24));
    GVAR(gaddr, f + 0x24) = sfx;
    gdl_call_i4(FN_FILE_LOAD_INTO, G_PLAYER_PATH, STR_ANIM_ROM, GVAR(uint32_t, f + 0x30), GVAR(gaddr, f + 0x38));
    GVAR(gaddr, f + 0x28) = gdl_call_i4(FN_ATREE_ALLOC, GVAR(gaddr, f + 0x38), sfx, GVAR(gaddr, f + 0x28), 0);
    TexmodAddScroll(GVAR(gaddr, f + 0x20), GVAR(int32_t, f + 0x0C));
    TexmodAddScroll(GVAR(gaddr, f + 0x38), GVAR(int32_t, f + 0x24));
    return model;
}

/* MBOX_FindObject(G_PLAYER_PATH, model, model, mode) */
static int32_t find_object(gaddr model, int32_t mode)
{
    return (int32_t)gdl_call_i4(FN_MBOX_FIND_OBJECT, G_PLAYER_PATH, model, model, (uint32_t)mode);
}
/* the first node of the player's tree that shows object obj, or 0 */
static gaddr tree_node(gaddr rec, int32_t obj)
{
    gaddr n = gdl_call_i4(FN_ATREE_NODE_FIND_BY_OBJECT, GVAR(gaddr, rec + 0x5C), (uint32_t)obj, 0, 0);
    return n != 0 ? GVAR(gaddr, n) : 0;
}

/* 0x8001D6E4
 * Load player index into record rec: the model (a passport entry that names
 * this player, character and initials gives a special model when passports
 * are on; the slot's model is kept when it is already the right character
 * and ten-level group), the character data, the missiles, the node under
 * G_PLAYERS_NODE, the animation tree "<dir>_<colour>" (fatal when missing),
 * its texture modifiers, the nodes of the wrists, the glow, head and dummy
 * objects, the hand-glow texture of class 2, the held weapon object (with the
 * BOMB texture modifier for class 7), cleared attachments and the shadow node. */
void PlayerLoad(int32_t index, gaddr rec)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    Player *p = GPTR(Player, rec);
    gaddr frame = gdl_guest_frame(0x50), buf = frame + 0x18;
    gaddr files = G_PLAYER_FILES + (uint32_t)index * PLAYER_FILES_STRIDE;
    int32_t character, obj;
    gaddr n;

    if (p->node != 0)
        gdl_call_i4(FN_FATAL_ERROR, STR_NODE_EXISTS, 0, 0, 0);
    GVAR(gaddr, rec + 0xD0) = 0;
    if (GVAR(int32_t, G_PASSPORTS_ON) > 0) {
        uint32_t k;
        for (k = 0; k < 26; k++) {
            gaddr e = G_PASSPORT_MODELS + k * 0x24u;
            if (p->character != GVAR(int32_t, e + 4) || index != GVAR(int32_t, e))
                continue;
            if (gdl_call_i4(FN_STRNCMP, rec + 0x208, e + 8, 3, 0) != 0)
                continue;
            if (gdl_call_i4(FN_STRNCMP, rec + 0x220, e + 0xC, 3, 0) != 0)
                continue;
            if (GVAR(int32_t, e + 0x20) == 0 || !(GVAR(int32_t, G_PASSPORTS_ON) < 2)) {
                GVAR(gaddr, rec + 0xD0) = e + 0x10;
                break;
            }
        }
    }
    if (GVAR(gaddr, rec + 0xD0) != 0) {
        GVAR(gaddr, rec + 0x74C) = PlayerModelsLoad(index, rec, index, GVAR(gaddr, rec + 0xD0));
    } else if (GVAR(int32_t, files) == p->character && GVAR(gaddr, files + 8) == 0 && GVAR(int32_t, files + 4) == p->level / 10) {
        GVAR(gaddr, rec + 0x74C) = GVAR(gaddr, files + 0x0C);
    } else {
        GVAR(gaddr, rec + 0x74C) = PlayerModelsLoad(index, rec, -1, 0);
    }
    gdl_call_i4(FN_PLAYER_DATA_LOAD, (uint32_t)index, (uint32_t)p->character, 0, 0);
    if (GVAR(gaddr, G_WEAPONS_TREE) != 0)
        gdl_call_i4(FN_MISSILE_LOAD_PLAYER, rec, 0, 0, 0);

    /* colour name: the passport's in capitals, else the slot's */
    character = p->character;
    if (GVAR(gaddr, rec + 0xD0) != 0) {
        gaddr c;
        gdl_call_i4(FN_STRCPY, buf, GVAR(gaddr, rec + 0xD0), 0, 0);
        for (c = buf; GVAR(int8_t, c) != 0; c++) {
            uint8_t ch = GVAR(uint8_t, c);
            if (GVAR(uint8_t, G_CTYPE + (uint32_t)(int32_t)GVAR(int8_t, c)) & 2u) /* lower case */
                ch = (uint8_t)(ch - 0x20);
            GVAR(uint8_t, c) = ch;
        }
    } else {
        gdl_call_i4(FN_STRCPY, buf, GVAR(gaddr, G_COLOUR_NAMES_UC + (uint32_t)index * 4u), 0, 0);
    }
    gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, STR_TREE_NAME_FMT, STR_CHAR_NAMES_UC + (uint32_t)character * 4u, buf);
    gdl_call_i4(FN_STRNCPY, rec + 0x618, G_PLAYER_PATH, 8, 0);
    p->node = gdl_call_i4(FN_MB_NEW_NODE, GVAR(gaddr, G_PLAYERS_NODE), G_IDENTITY_3X4, 1, 0);
    GVAR(uint32_t, rec + 0x40) = 0;
    {
        gdl_guest_regs r = { { GVAR(gaddr, files + 0x20), STR_CHAR_NAMES_UC + (uint32_t)GVAR(int32_t, rec + 4) * 4u, rec + 0x5C, G_PLAYER_PATH } };
        r.stack[0] = 0x800;
        r.stack_words = 1;
        gdl_guest_call(FN_ATREE_BUILD_FROM_FILE, &r);
        GVAR(gaddr, rec + 0x5C) = r.v0;
    }
    if (GVAR(gaddr, rec + 0x5C) == 0)
        gdl_call_i4(FN_FATAL_ERROR, STR_ATREE_NOT_FOUND, STR_CHAR_NAMES_UC + (uint32_t)GVAR(int32_t, rec + 4) * 4u, 0, 0);
    gdl_call_i4(FN_MB_NODE_REPARENT, GVAR(gaddr, GVAR(gaddr, rec + 0x5C)), p->node, 0, 0);
    AnimSeqTableBuild(rec + 0x5C, rec + 0x230, G_ACTION_NAMES);
    {
        int32_t st = GVAR(int32_t, G_GAME_STATE);
        if (st != 0x4011 && st != 0x400C && st != 0x400E && st != 0x4016)
            gdl_call_i4(FN_PLAYER_DATA_LOAD, (uint32_t)index, (uint32_t)p->character, 1, 0);
    }
    GVAR(uint32_t, rec + 0x69C) = 0;

    gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, STR_NAME_CAT_FMT, rec + 0x618, GVAR(gaddr, G_R_WRIST_NAMES + (uint32_t)character * 4u));
    GVAR(gaddr, rec + 0x628) = tree_node(rec, find_object(GVAR(gaddr, rec + 0x74C), 1));
    gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, STR_NAME_CAT_FMT, rec + 0x618, GVAR(gaddr, G_L_WRIST_NAMES + (uint32_t)character * 4u));
    GVAR(gaddr, rec + 0x624) = tree_node(rec, find_object(GVAR(gaddr, rec + 0x74C), 1));
    gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, STR_CFGLOW_FMT, rec + 0x618, 0);
    obj = find_object(GVAR(gaddr, rec + 0x74C), -1);
    n = obj < 0 ? 0 : gdl_call_i4(FN_ATREE_NODE_FIND_BY_OBJECT, GVAR(gaddr, rec + 0x5C), (uint32_t)obj, 0, 0);
    if (n == 0) {
        GVAR(gaddr, rec + 0x630) = 0;
    } else {
        GVAR(gaddr, rec + 0x630) = GVAR(gaddr, n);
        gdl_call_i4(FN_MB_NODE_SET_FLAGS, GVAR(gaddr, n), 0x80890u, 0, 0);
    }
    gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, STR_HEAD_FMT, rec + 0x618, 0);
    GVAR(gaddr, rec + 0x62C) = tree_node(rec, find_object(GVAR(gaddr, rec + 0x74C), 1));
    gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, STR_DUMMY_FMT, rec + 0x618, 0);
    GVAR(gaddr, rec + 0x634) = tree_node(rec, find_object(GVAR(gaddr, rec + 0x74C), 1));

    GVAR(uint32_t, G_PLAYER_HUD_980 + (uint32_t)p->index * 4u) = 0;
    GVAR(int32_t, G_PLAYER_HUD_A50 + (uint32_t)p->index * 4u) = -1;
    if (GVAR(gaddr, G_WEAPONS_TREE) != 0) {
        if (GVAR(int32_t, rec + 4) == 2) {
            gaddr tex;
            gdl_guest_regs r = { { G_PLAYER_PATH, 0, GVAR(gaddr, rec + 0x74C), GVAR(gaddr, rec + 0x74C) } };
            gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, STR_HANDGLOW_FMT, buf, 0);
            r.stack[0] = 1;
            r.stack_words = 1;
            gdl_guest_call(FN_MBOX_FIND_TEXTURE, &r);
            tex = r.v0;
            r = (gdl_guest_regs){ { G_PLAYER_PATH, 0, GVAR(gaddr, G_WEAPONS_TEXMOD), GVAR(gaddr, G_WEAPONS_TEXMOD) } };
            r.stack[0] = 1;
            r.stack_words = 1;
            gdl_guest_call(FN_MBOX_FIND_TEXTURE, &r);
            GVAR(gaddr, G_PLAYER_HUD_980 + (uint32_t)p->index * 4u) = gdl_call_i4(FN_MB_TEXTURE_RECORD, r.v0, 0, 0, 0);
            GVAR(gaddr, G_PLAYER_HUD_A50 + (uint32_t)p->index * 4u) = tex;
            gdl_call_i4(FN_MB_TEXTURE_RECORD_SET, GVAR(gaddr, G_PLAYER_HUD_A50 + (uint32_t)p->index * 4u),
                        GVAR(gaddr, G_PLAYER_HUD_980 + (uint32_t)p->index * 4u), 0, 0);
        }
        if (GVAR(gaddr, G_WEAPONS_TREE) != 0) {
            int32_t grade = p->level < 50 ? (p->level < 10 ? 0 : 1) : 2;
            if (GVAR(int32_t, G_LEVELLED_MODELS + (uint32_t)p->character * 4u) != 0 || !(p->character < 8) || GVAR(gaddr, rec + 0xD0) != 0)
                gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, STR_WEAP_HOLD, 0, 0);
            else
                gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, STR_WEAP_HD_FMT, GVAR(gaddr, G_COLOUR_NAMES_UC + (uint32_t)index * 4u), (uint32_t)(grade + 1));
            obj = find_object(GVAR(gaddr, rec + 0x74C), 1);
            GVAR(gaddr, rec + 0x638) = gdl_call_i4(FN_MB_NEW_OBJECT_NODE, (uint32_t)obj, 0, GVAR(gaddr, rec + 0x628), 0x810);
            GVAR(int32_t, rec + 0x750) = -1;
            if (GVAR(int32_t, rec + 4) == 7) {
                GVAR(uint32_t, GVAR(gaddr, rec + 0x638) + 4) |= 0x4000000u;
                GVAR(int32_t, rec + 0x750) = TexmodAddSpecial(GVAR(int32_t, rec + 0x74C), STR_BOMB, GVAR(int32_t, files + 0x24), STR_BOMB00, 5, 1);
            }
        }
    }
    GVAR(gaddr, rec + 0x688) = 0;
    GVAR(gaddr, rec + 0x684) = 0;
    GVAR(gaddr, rec + 0x68C) = 0;
    GVAR(gaddr, rec + 0x6A0) = 0;
    GVAR(gaddr, rec + 0x6E8) = 0;
    GVAR(gaddr, rec + 0x63C) = 0;
    GVAR(gaddr, rec + 0x694) = 0;
    GVAR(gaddr, rec + 0x690) = 0;
    GVAR(gaddr, rec + 0x698) = 0;
    obj = (int32_t)gdl_call_i4(FN_MBOX_FIND_OBJECT, STR_SHADOWL1, GVAR(gaddr, rec + 0x74C), GVAR(gaddr, rec + 0x74C), 1);
    n = gdl_call_i4(FN_MB_NEW_OBJECT_NODE, (uint32_t)obj, G_IDENTITY_3X4, 0, 0x880);
    GVAR(gaddr, rec + 0x620) = n;
    GVAR(int16_t, n + 0xC) = -0x20;
    GVAR(uint32_t, rec + 0x754) = 0;
    GVAR(int32_t, G_VBL_AT_LAST_FRAME) = -1;
    gdl_call_i4(FN_PSYS_PUSH_FIRST, rec, 0, 0, 0);
    gdl_guest_frame_release();
}

static void node_remove(gaddr node, int32_t recurse) { gdl_call_i4(FN_MB_REMOVE_NODE, node, (uint32_t)recurse, 0, 0); }
static void tree_free(gaddr slot) { gdl_call_i4(FN_ATREE_FREE_TREE, slot, 0, 0, 0); }

/* 0x8001E5D8
 * Unload player index: particle systems, texture slot, the attached nodes
 * and animation trees, the model node (its extra children are moved up first,
 * with a debug message if any remain), attached effects, and the player's data. */
void PlayerUnload(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Player *p = PlayerAt(index);
    gaddr rec = PlayerAddr(index);
    static const uint16_t attached[] = { 0x688, 0x684, 0x68C, 0x694, 0x698, 0x690, 0x698 };
    unsigned k;

    gdl_call_i4(FN_PSYS_REMOVE_ALL, rec, 0, 0, 0);
    if (GVAR(int32_t, rec + 0x750) >= 0)
        TexmodSpecialFree(GVAR(int32_t, rec + 0x750));
    if (GVAR(gaddr, rec + 0x638) != 0) {
        node_remove(GVAR(gaddr, rec + 0x638), 0);
        GVAR(gaddr, rec + 0x638) = 0;
    }
    if (p->aura != 0)
        tree_free(rec + 0x6A0);
    if (GVAR(gaddr, rec + 0x6E8) != 0)
        tree_free(rec + 0x6E8);
    if (GVAR(gaddr, rec + 0x63C) != 0)
        tree_free(rec + 0x63C);
    /* attached nodes (+0x698 is checked twice, the second time already cleared) */
    for (k = 0; k < sizeof attached / sizeof attached[0]; k++) {
        gaddr n = GVAR(gaddr, rec + attached[k]);
        if (n != 0) {
            node_remove(n, 0);
            GVAR(gaddr, rec + attached[k]) = 0;
        }
    }
    /* move the siblings of the model node's first child up to the model's parent */
    if (p->node != 0 && GVAR(gaddr, p->node + 0x1C) != 0) {
        while (GVAR(gaddr, GVAR(gaddr, p->node + 0x1C) + 0x20) != 0)
            gdl_call_i4(FN_MB_NODE_REPARENT, GVAR(gaddr, GVAR(gaddr, p->node + 0x1C) + 0x20), GVAR(gaddr, p->node + 0x18), 0, 0);
    }
    gdl_call_i4(FN_EFFECTS_KILL_ATTACHED, p->node, 1, (uint32_t)index, 0);
    tree_free(rec + 0x5C);
    if (p->node != 0) {
        if (GVAR(gaddr, p->node + 0x1C) != 0)
            gdl_call_i4(FN_DEBUG_PRINTF, STR_NODE_HAS_KIDS, 0, 0, 0);
        node_remove(p->node, 1);
        p->node = 0;
    }
    node_remove(GVAR(gaddr, rec + 0x620), 0);
    GVAR(gaddr, rec + 0x620) = 0;
    gdl_call_i4(FN_PLAYER_DATA_UNLOAD, (uint32_t)index, 0, 0, 0);
}

/* 0x8001E7E4 (no callers in the game)
 * Unload and load player index again, standing still at the origin. */
void PlayerReload(int32_t index)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    Player *p = PlayerAt(index);
    gaddr rec = PlayerAddr(index);

    PlayerUnload(index);
    PlayerLoad(index, rec);
    p->resp_7c8 = 0;
    p->resp_7d0 = 0;
    p->move_a4[0] = 0;
    p->move_a4[1] = 0;
    p->move_a4[2] = 0;
    GVAR(uint32_t, rec + 0x34) = 0;
    GVAR(uint32_t, rec + 0x38) = 0;
    GVAR(uint32_t, rec + 0x3C) = 0;
    p->resp_7cc = 4.0f;
    gdl_call_i4(FN_PLAYER_FLOOR_ATTACH, rec, 1, 0, 0);
}

/* 0x8001CFB0
 * Level start for the players: no blit owner, the HUD blits of the four
 * players (PlayerHudBlitsCreate), two cleared counter blocks, the S3_MID and
 * S4_MID blits (hidden in the attract/demo states 0x8000..0x8002, 0x8007,
 * 0x8008, and in 0x400A when G_PLAYER_FLAGS_D454 bit 0 is set), the players'
 * world node (identity matrix), the pick-up pop-ups, and the player data file. */
void PlayersLevelStart(void)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t i, st;
    int hide;

    GVAR(int32_t, G_IT_PLAYER) = -1;
    GVAR(gaddr, G_IT_BLIT) = 0;
    for (i = 0; i < PLAYER_COUNT; i++)
        PlayerHudBlitsCreate(i);
    for (i = 3; i >= 0; i--)
        GVAR(uint32_t, G_PLAYER_COUNTERS_A + (uint32_t)i * 4u) = 0;
    for (i = 1; i >= 0; i--)
        GVAR(uint32_t, G_PLAYER_COUNTERS_B + (uint32_t)i * 4u) = 0;
    GVAR(gaddr, G_MID_BLITS) = gdl_call_i4(FN_MB_ADD_BLIT_BY_NAME, STR_S3_MID, 0xE0, 0x50, 0);
    GVAR(gaddr, G_MID_BLITS + 4) = gdl_call_i4(FN_MB_ADD_BLIT_BY_NAME, STR_S4_MID, 0xE0, 0x40, 0);
    st = GVAR(int32_t, G_GAME_STATE);
    if ((uint32_t)(st - 0x8007) < 2u || st == 0x8000 || st == 0x8002 || st == 0x8001)
        hide = 1;
    else
        hide = st == 0x400A && (GVAR(uint32_t, G_PLAYER_FLAGS_D454) & 1u) != 0;
    if (hide) {
        gaddr a = GVAR(gaddr, G_MID_BLITS), b = GVAR(gaddr, G_MID_BLITS + 4);
        GVAR(uint8_t, b + 4) = 1;
        GVAR(uint8_t, a + 4) = 1;
    }
    GVAR(gaddr, G_PLAYERS_NODE) = gdl_call_i4(FN_MB_NEW_NODE, GVAR(gaddr, G_MB_LAYER_WORLD_P), G_IDENTITY_3X4, 1, 0);
    gdl_call_i4(FN_POPUPS_RESET, 0, 0, 0, 0);
    GVAR(int32_t, G_ITEM_ICON_TIMER) = 0;
    gdl_call_i4(FN_PLAYER_DATA_OPEN, 0, 0, 0, 0);
    GVAR(int32_t, G_MAIN_2DE8) = 0;
}
