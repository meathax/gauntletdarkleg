/* Module "items" (0x8003A6B0 .. 0x8003D6D4, link order): the item objects of
 * a level (chests, keys, generators, triggers, transporters, generators ...), the locators (transmitters,
 * milestones, lookouts), their
 * definitions and placements, the transmitter (teleporter) table and the
 * item object files.
 *
 * Structures below are proposed for gdl_structs.h; every field is used by the
 * verified code of this module ([C]) or only stored/copied by it ([I]).  The
 * object table is the one collision.h calls G_ITEMS (stride 0xD8). */
#ifndef GDL_ITEMS_H
#define GDL_ITEMS_H
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_structs.h"
#include "anim.h"

/* ---- item definition: level header +0x64, stride 0x50 ---- */
typedef struct ItemDef {
    int32_t type;          /* +00 [C] item class (1 chest/treasure, 2 powerup, 5 trigger, 10 generator, 11 transporter ...); -1 = random choice */
    int32_t subtype;       /* +04 [C] class-specific kind; for type -1 the number of choices */
    uint16_t pad_08;       /* +08 */
    uint16_t def_flags;    /* +0A [C] bit 0: not placed on the floor (ItemSnapToFloor) */
    float size_x;          /* +0C [C] the larger of size_x and size_z, doubled, is the item radius */
    float size_z;          /* +10 [C] */
    uint8_t pad_14[0x08];
    float offset[3];       /* +1C [C] copied to Item.offset (y raised by 1.0) */
    char name[0x10];       /* +28 [C] object name (AtreeMatch, sprintf of the damage models) */
    uint32_t build_flags;  /* +38 [C] flags passed to AtreeBuild / MBNodeSetFlags */
    uint32_t value_3c;     /* +3C [I] copied by ItemInit (types 7 and 8) */
    int16_t value_40;      /* +40 [I] */
    uint8_t stage_default; /* +42 [C] reset value of Item.dead_flag */
    uint8_t pad_43;
    int16_t strength;      /* +44 [C] full strength; damage stage 2 above this, 3 above twice this */
    uint16_t item_flags;   /* +46 [C] initial Item.flags */
    int16_t spread;        /* +48 [C] timer spread (ItemSpread) */
    int16_t value_4a;      /* +4A [I] */
    gaddr tree;            /* +4C [C] matched atree (ItemBindDefinitionTrees) */
} ItemDef;
GDL_OFFSET(ItemDef, subtype, 0x04); GDL_OFFSET(ItemDef, def_flags, 0x0A); GDL_OFFSET(ItemDef, size_x, 0x0C);
GDL_OFFSET(ItemDef, offset, 0x1C); GDL_OFFSET(ItemDef, name, 0x28); GDL_OFFSET(ItemDef, build_flags, 0x38);
GDL_OFFSET(ItemDef, stage_default, 0x42); GDL_OFFSET(ItemDef, strength, 0x44); GDL_OFFSET(ItemDef, item_flags, 0x46);
GDL_OFFSET(ItemDef, spread, 0x48); GDL_OFFSET(ItemDef, tree, 0x4C);
GDL_SIZE(ItemDef, 0x50);
#define ITEMDEF_STRIDE 0x50u

/* ---- item placement in the level file: level header +0x68, stride 0x3C ---- */
typedef struct ItemPlacement {
    int16_t def_index;     /* +00 [C] index into the definitions */
    uint8_t value_02;      /* +02 [I] */
    uint8_t place_flags;   /* +03 [I] */
    uint16_t value_04;     /* +04 [I] */
    uint16_t value_06;     /* +06 [I] */
    char name[0x10];       /* +08 [I] */
    float pos[3];          /* +18 [C] */
    float angles[3];       /* +24 [C] */
    uint8_t param[0x0C];   /* +30 [I] class-specific */
} ItemPlacement;
GDL_OFFSET(ItemPlacement, name, 0x08); GDL_OFFSET(ItemPlacement, pos, 0x18); GDL_OFFSET(ItemPlacement, angles, 0x24);
GDL_SIZE(ItemPlacement, 0x3C);
#define PLACEMENT_STRIDE 0x3Cu

/* ---- item object: *G_ITEMS, stride 0xD8 ---- */
typedef struct Item {
    gaddr def;             /* +00 [C] ItemDef */
    gaddr node;            /* +04 [C] MBNode */
    float matrix[12];      /* +08 [C] 3x4, translation (the position) at +2C */
    int32_t value_38;      /* +38 [I] 0, or 2 for an item standing at the origin of its definition */
    uint8_t pad_3c[0x18];
    Atree atree;           /* +54 [C] animation tree (AtreeBuild fills it, AtreeFreeTree frees atree.root) */
    float offset[3];       /* +9C [I] */
    int16_t value_a8;      /* +A8 [I] -1 after ItemAlloc */
    int16_t value_aa;      /* +AA [I] */
    uint16_t flags;        /* +AC [C] 0xFFFF = free slot; bit 0 drawn/solid, 0x100 timer running */
    int16_t timer;         /* +AE [C] set by ItemSetTimer */
    uint8_t value_b0[3];   /* +B0 [I] */
    int8_t value_b3;       /* +B3 [I] */
    int8_t min_players;    /* +B4 [C] item exists only with more players than this (ItemCheck) */
    uint8_t value_b5;      /* +B5 [I] */
    uint8_t value_b6;      /* +B6 [I] */
    uint8_t dead_flag;     /* +B7 [C] 0xFF once destroyed (ItemUpdateDamage) */
    int16_t strength;      /* +B8 [C] */
    int16_t grid_link;     /* +BA [C] collision grid list (kept by ItemAlloc) */
    float radius;          /* +BC [I] */
    uint8_t pad_c0[4];
    union {                /* +C4 class-specific */
        struct {           /* generators, breakables */
            int16_t kind;  /* +C4 [C] 41 = special generator (ItemFindGenerators) */
            int16_t stage; /* +C6 [C] damage stage shown, -1 none */
        } gen;
        struct {           /* class 5 (triggers) */
            gaddr owner;   /* +C4 [C] object the trigger is attached to */
            uint16_t flags;/* +C8 [C] 0x200 has a predecessor, 0x400 attached, 0x100 attached to the floor object */
            int8_t id;     /* +CA [C] */
            int8_t next_id;/* +CB [C] */
            gaddr next;    /* +CC [C] next trigger of the chain (TriggerLink) */
        } trig;
        struct {           /* class 11 (transporters) */
            int32_t id;    /* +C4 [C] transporter id */
            int32_t dest;  /* +C8 [C] id of the destination */
            gaddr link;    /* +CC [C] the destination item (TransporterLink) */
        } transporter;
        uint8_t raw[0x14];
    } u;
} Item;
GDL_OFFSET(Item, node, 0x04); GDL_OFFSET(Item, matrix, 0x08); GDL_OFFSET(Item, value_38, 0x38); GDL_OFFSET(Item, atree, 0x54); GDL_OFFSET(Item, atree.anim.looping, 0x8C);
GDL_OFFSET(Item, offset, 0x9C); GDL_OFFSET(Item, flags, 0xAC); GDL_OFFSET(Item, timer, 0xAE); GDL_OFFSET(Item, min_players, 0xB4);
GDL_OFFSET(Item, dead_flag, 0xB7); GDL_OFFSET(Item, strength, 0xB8); GDL_OFFSET(Item, grid_link, 0xBA); GDL_OFFSET(Item, radius, 0xBC);
GDL_OFFSET(Item, u.gen.stage, 0xC6); GDL_OFFSET(Item, u.trig.flags, 0xC8); GDL_OFFSET(Item, u.trig.id, 0xCA);
GDL_OFFSET(Item, u.trig.next, 0xCC); GDL_OFFSET(Item, u.transporter.link, 0xCC);
GDL_SIZE(Item, 0xD8);
#define ITEM_STRIDE 0xD8u
#define ITEM_FREE 0xFFFFu
static inline Item *ItemAt(gaddr a) { return GPTR(Item, a); }
static inline ItemDef *ItemDefAt(gaddr a) { return GPTR(ItemDef, a); }

/* ---- milestones (locator type 5): 0x80226C50, stride 0x50 ---- */
typedef struct Milestone {
    gaddr node;            /* +00 [C] marker MBNode, flag 2 toggled by ItemNearbyMilestones */
    float matrix[12];      /* +04 [C] 3x4 copied from the locator; translation (the position) at +28 */
    int32_t active;        /* +34 [C] 1 */
    float pos_copy[2][3];  /* +38 [C] two copies of the position */
} Milestone;
GDL_OFFSET(Milestone, matrix, 0x04); GDL_OFFSET(Milestone, active, 0x34); GDL_OFFSET(Milestone, pos_copy, 0x38); GDL_SIZE(Milestone, 0x50);
#define G_MILESTONES 0x80226C50u      /* Milestone[128] */
#define G_MILESTONE_COUNT 0x8021CDC4u /* int */
#define MILESTONE_MAX 128

/* ---- lookouts (locator type 8): 0x8022AB90, stride 0x54 ---- */
typedef struct Lookout {
    gaddr node;            /* +00 [C] */
    float matrix[12];      /* +04 [C] translation at +28 */
    int32_t active;        /* +34 [C] 1 */
    float pos_copy[2][3];  /* +38 [C] */
    int32_t param;         /* +50 [C] locator +2; -1 = unused (TransmitterAdd) */
} Lookout;
GDL_OFFSET(Lookout, active, 0x34); GDL_OFFSET(Lookout, param, 0x50); GDL_SIZE(Lookout, 0x54);
#define G_LOOKOUTS 0x8022AB90u        /* Lookout[12] */
#define G_LOOKOUT_COUNT 0x8021CD8Cu   /* int */
#define LOOKOUT_MAX 12

/* ---- transmitters (locator types 1..4): 0x80229480, stride 0x1C, 1-based ---- */
typedef struct Transmitter {
    int16_t kind;          /* +00 [C] 0 for types 1/2, 1 for types 3/4 */
    int16_t active;        /* +02 [C] 1 */
    float pos[3];          /* +04 [C] */
    float angles[3];       /* +10 [C] y turned half round (types 1/2) or x negated (types 3/4) */
} Transmitter;
GDL_SIZE(Transmitter, 0x1C);
#define G_TRANSMITTERS 0x80229464u    /* Transmitter[]; entry n (1..200) at G_TRANSMITTERS + n * 0x1C */
#define G_TRANSMITTER_COUNT 0x8021CDC8u
#define TRANSMITTER_MAX 200
#define G_TRANSMITTER_A 0x8021CD9Cu   /* gaddr: the type-1 transmitter */
#define G_TRANSMITTER_B 0x8021CDB8u   /* gaddr: the type-3 transmitter */
#define G_TRANSMITTER_ALL 0x8021CEF0u /* int: transmitters of types 1/2 */
#define G_LOCATOR_DEBUG 0x8021D034u   /* int: 0 or 1, selects which transmitter types show markers */
#define G_SHOW_TRANSMITTERS 0x8021D49Cu /* int: non-zero shows transmitter markers */
#define G_GAME_STATE 0x8021CC00u      /* int: g_gameState (0x400A: type-6 locators are skipped) */
#define G_LOCATOR7_POS_A 0x80220A60u  /* float[3] */
#define G_LOCATOR7_POS_B 0x80220BA0u  /* float[3] */
#define G_LOCATOR7_ANGLE 0x8021CD18u  /* float */
#define STR_TOO_MANY_TRANSMITTERS 0x801289A8u /* "> %d TRANSMITTERS" */
#define STR_TOO_MANY_MILESTONES 0x801289BCu   /* "> %d MILESTONES" */
#define STR_TOO_MANY_LOOKOUTS 0x801289CCu     /* "> %d LOOKOUTS" */
#define STR_BAD_LOCATOR 0x801289DCu           /* "Bad Locator (%d)" */
#define G_LOCATOR_MARKERS 0x80154044u         /* gaddr[4]: marker object names "RED_ARROWL1", "BLU_..", "YEL_..", "GRE_.." */

/* ---- level header (collision.h: G_WORLD_BOUNDS) ---- */
#define G_LEVEL_HEADER 0x8022BFF0u    /* +0x5C int wobj count, +0x60 gaddr wobjs (stride 0x3C), +0x64 gaddr ItemDef[], +0x68 gaddr ItemPlacement[],
                                       * +0x6C gaddr transmitters (stride 0x1C), +0x70 int defs, +0x74 int placements, +0x78 int transmitters */
#define LH_ITEM_DEFS 0x64u
#define LH_PLACEMENTS 0x68u
#define LH_DEF_COUNT 0x70u
#define LH_PLACEMENT_COUNT 0x74u

/* ---- object table (collision.h names the first two) ---- */
#define G_ITEM_COUNT 0x8021CDA0u      /* int: used slots (= G_OBJECT_COUNT) */
#define G_ITEMS 0x8021CDA8u           /* gaddr: Item[] */
#define G_ITEM_CAPACITY 0x8021CDA4u   /* int: slots allocated by ItemCheck */
#define G_ITEM_SEARCH 0x8021CD84u     /* int: lowest slot that may be free */
#define G_ITEM_SEED 0x8021CD64u       /* uint32: ItemRandom seed */

/* ---- item files ---- */
#define G_LEVEL_STATE 0x8021D16Cu        /* int: current level (37, 38, 40 have events); negative: load the common items */
#define G_ITEM_PATH 0x8015C490u          /* char[]: path buffer */
#define G_ITEMS_TREE_COMMON 0x8021CD7Cu  /* gaddr: atree file "items/%s" */
#define G_ITEMS_TEXMOD_COMMON 0x8021CD94u /* int: its texture-animation set */
#define G_ITEMS_TREE_LEVEL 0x8021CD78u   /* gaddr: atree file "items/level%s" */
#define G_ITEMS_TEXMOD_LEVEL 0x8021CD68u /* int */
#define G_WEAPONS_TREE 0x8021CD90u       /* gaddr: "weapons" */
#define G_WEAPONS_TEXMOD 0x8021CD50u     /* int: -1 = not loaded */
#define G_POWERUPS_TREE 0x8021CD48u      /* gaddr: "powerups" */
#define G_POWERUPS_TEXMOD 0x8021CDB0u    /* int: -1 = not loaded */
#define G_DEATH_ICON_DEF 0x8021CD58u     /* gaddr: the ItemDef of type 2 subtype 0x2F */
#define G_CHEST_TREE 0x8021CDBCu         /* gaddr: AtreeMatch(common, "CHESTSG") */
#define G_DEATH_ICON_TREE 0x8021CDC0u    /* gaddr: AtreeMatch(powerups, "DEATH_ICON") */
#define G_ITEM_ROOT_NODE 0x8021CD5Cu     /* gaddr: MBNode the item nodes hang from */
#define G_PLAYER_HELD_FROM 0x80226C40u       /* gaddr[4]: per-player nodes made by ItemBindDefinitionTrees */
#define G_PLAYER_SEETHRU 0x80229470u     /* gaddr[4]: per-player "SEETHRU" nodes */
#define G_PLAYER_ITEM_A 0x8022AB80u      /* int[4] [I] cleared */
#define G_PLAYER_ITEM_B 0x8022AA60u      /* int, stride 0x48 [I] cleared */
#define G_PLAYER_ITEM_C 0x8022AF80u      /* int[4] [I] cleared */
#define G_PLAYER_ITEM_D 0x8022AF90u      /* int[4] [I] cleared */
#define G_MARKERS_SHOW 0x8021D474u       /* int: non-zero shows the markers (milestone history of player 0, lookouts, milestones) */
#define G_FRAME_COUNT 0x8021CC18u     /* int32: frame counter of GameStateUpdate (its only store is +1 at 0x80013A34; was G_FRAME_COUNT) */
#define G_PLAYER_COUNT 0x8021CC8Cu       /* int */
#define G_TREASURE_COUNT 0x8015C4B0u     /* int: type 1/1 items created by ItemCheck */
#define G_LEVEL_EVENT_COUNT 0x8021CD6Cu  /* int: level 38 event counter */
#define G_IDENTITY_MATRIX 0x80158D60u    /* float[12] (data) */
#define G_FLOOR_HIT 0x8022FEF4u          /* gaddr: surface found by the last floor probe (G_COLL_PROBE_RESULT + 0x34) */

/* ---- item wobjs (world objects bound to items) ---- */
#define G_WOBJ_COUNT 0x8021CD60u         /* int, at most 150 */
#define G_WOBJS 0x8022AFA0u              /* gaddr[150] */
#define G_WOBJ_A 0x8015BD80u             /* float[150] */
#define G_WOBJ_B 0x8015B8D0u             /* float[150] */
#define G_WOBJ_C 0x8015BFD8u             /* float[150] */
#define G_WOBJ_D 0x8015C230u             /* float[150] */
#define G_WOBJ_E 0x8015BB28u             /* float[150]: node +0x64 */

/* creatures (collision.h) and players (frame_misc.h) */
#define G_CREATURES 0x80220BB0u    /* stride 0x368: +0x9C in use (1), +0x274 gaddr target */
#define G_ITEMS_CREATURE_COUNT 0x8021CD28u
#define G_PLAYERS 0x8021E3F0u      /* stride 0x964: +0xC8 state, +0x850 gaddr target */

/* strings (rodata) */
#define STR_ITEMS_FMT 0x80128920u        /* "items/%s" */
#define STR_ITEMS_LEVEL_FMT 0x8012892Cu  /* "items/level%s" */
#define STR_OBJECTS_ROM 0x8012893Cu      /* "objects.rom" */
#define STR_WEAPONS 0x80128948u          /* "weapons" */
#define STR_POWERUPS 0x80128950u         /* "powerups" */
#define STR_CHESTSG 0x8012895Cu          /* "CHESTSG" */
#define STR_DEATH_ICON 0x80128964u       /* "DEATH_ICON" */
#define STR_SEETHRU 0x80128970u          /* "SEETHRU" */
#define STR_SUFFIX_L1 0x80128A10u        /* "L1" */
#define STR_SUFFIX_ROOT 0x80128A14u      /* "ROOT" */
#define STR_BOSSGEN 0x80128A1Cu          /* "BOSSGEN" */
#define STR_GEN_SPECIAL 0x80128A24u      /* "GEN_SPECIAL%d" */
#define STR_GEN_KIND 0x80128A34u         /* "GEN_%s%d" */
#define STR_WOBJ_NO_NODE 0x80128A4Cu     /* "TARGET WOBJ %s HAS NO NODE" */
#define STR_WOBJ_TYPES_DIFFER 0x80128A68u /* "ITEM WOBJ %s TRIGGER TYPES DIFFER: 0x%x != 0x%x" */
#define STR_TOO_MANY_WOBJS 0x80128A98u   /* "TOO MANY ITEM WOBJS" */
#define STR_NAME_STAGE 0x80128B78u       /* "%s%d" */
#define STR_TRANSPORTER_NO_DEST 0x80128C00u /* "Transporter id %d: no dest %d" */
#define STR_TRIGGERS_SAME_ID 0x80128C20u /* "%d triggers with id = %d" */
#define STR_TRIGGERS_LOOP 0x80128C3Cu    /* "Triggers loop, id=%d->id=%d" */
#define STR_TRIGGER_NO_NEXT 0x80128C60u  /* "Trigger id %d: no next %d" */
#define STR_TOO_MANY_ITEMS 0x80128C7Cu   /* "> %d ITEMS" */
#define STR_NEWITEM_BAD_INDEX 0x80128C88u /* "NewItem: bad index: %d" */
#define STR_BAD_FLOOR_POS 0x80128CA0u
#define STR_CHECK_ITEM 0x80128CD0u       /* "CHECK ITEM %d, idx=%d, '%s' (%.1f %.1f %.1f)" */
#define STR_EMPTY_NAME 0x80128D00u       /* "" */
#define STR_LEVEL37_OBJECT 0x80128D04u
#define STR_LEVEL40_OBJECT 0x80128D10u   /* "H4NSFFXL_PURPLE" */
#define STR_OBELISK_AT 0x80128AACu       /* "Obelisk at %.2f %.2f %.2f" */
#define STR_SCROLL_AT 0x80128AC8u        /* "Scroll at %.2f %.2f %.2f" */
#define STR_GOL_STATUE 0x80128AE4u       /* "GOL_STATUE" */
#define STR_DEATH_STATUE 0x80128AF0u     /* "DEATH_STATUE" */
#define STR_WOBJ_INDEX 0x80128B00u       /* "Item has wobjidx > max: %d" */
#define STR_WOBJ_NOT_FOUND 0x80128B1Cu   /* "ITEM TARGET WOBJ %s: OBJECT NOT FOUND" */
#define STR_GENERATOR_STRENGTH 0x80128B44u /* "Generator at %.1f %.1f %.1f has strength %d" */
#define STR_CAT 0x80128B70u              /* "CAT" */
#define STR_HEL 0x80128B74u              /* "HEL" */
#define STR_SETITEM_FAILED 0x80128B80u   /* "SetItem: %s failed" */
#define STR_NAME_NULL1 0x80128B94u       /* "%sNULL1" */
#define STR_UNABLE_TO_ADD 0x80128D20u    /* "Unable to AddItem '%s'" */

/* ItemInit state */
#define G_ACTIVE_PLAYERS 0x8021CC30u     /* int: players for classes 3, 4 and 8 (clamped to 1..4) */
#define G_FORCED_PLAYERS 0x8021D4ACu     /* int: non-zero: items exist only for min_players == value + 1 */
#define G_RANDOM_LEVELS 0x8021D488u      /* int: non-zero: generator levels from the kind table */
#define G_KIND_LEVEL_TABLE 0x80153CB4u   /* u8 per creature kind, stride 4: default level */
#define G_STATUE_FILES 0x80226590u       /* +0x68 gaddr GOL_STATUE file, +0x6C DEATH_STATUE file */
#define G_GENERATOR_RATES 0x80128A40u    /* int[3] (rodata): 10, 5, 2 by generator strength */
#define G_LEVEL_MODE 0x8021CE90u         /* int: 5 and 6 rename generators "CAT" / "HEL" */
#define G_CTYPE 0x80150D41u              /* newlib _ctype_ + 1: bit 1 = lower case */
#define G_EXIT_POS 0x80229450u           /* float[3]: position of the class-1 subtype-10 item */
#define G_EXIT_ITEM 0x8021CDACu          /* gaddr: that item */
#define G_CLASS7_COUNT 0x8021CE8Cu       /* int */
#define G_KEY_TEX_A 0x8021CF90u          /* texture override for class-1 subtype-6 items with bit 0x100000 */
#define G_KEY_TEX_B 0x8021CF98u          /* ... with bit 0x10000 */

/* guest routines that are not decompiled */
#define FN_KIND_FROM_NAME 0x8002453Cu    /* int level_logic_8002453c(const char *name) */
#define FN_ENEMY_TYPE_LOOKUP 0x800255D8u /* int EnemyTypeLookup(int kind, int level) */
#define FN_ITEM_CLASS9_LOOKUP 0x8004F540u /* int world_8004f540(const void *) */
#define FN_AUDIO_FIND_SOUND 0x80044934u  /* int AudioFindSound(const char *name, int len, int report) */
#define FN_SOUND_EMITTER_NEW 0x8004E30Cu /* gaddr ItemsInitLevel_helper_e30c(const float *pos, float radius) */
#define FN_ATREE_BUILD_I 0x8006D7A0u     /* gaddr AtreeBuild(gaddr set, gaddr atree, const char *name, u32 flags) */
#define FN_SPRINTF 0x8011BA20u           /* int sprintf(char *, const char *, ...) */
#define FN_FILE_EXISTS 0x800C52A4u       /* int FileExists(const char *dir, const char *file) */
#define FN_ATREE_FILE_LOAD 0x8004E708u   /* int world_Anim_e708(name, gaddr *tree_out, int scroll, int texmod) */
#define FN_ITEM_DIR_COMMON 0x8004F62Cu   /* const char *ItemLoadFiles_helper_f62c(void) */
#define FN_ITEM_DIR_LEVEL 0x8004F63Cu    /* const char *ItemLoadFiles_helper_f63c(void) */
#define FN_PLAYER_WEAPON_INIT 0x8001D280u /* void player_8001d280(int player) */
#define FN_MB_NEW_GROUP_NODE_I 0x800A6BC0u /* gaddr mb_assets_800a6bc0(name, int, parent, flags) */
#define FN_MBOX_FIND_OBJECT_I 0x800A67B8u /* int MBOX_FindObject(name, -1, -1, -1) */
#define FN_GEN_KIND_NAME 0x80024634u     /* const char *level_logic_80024634(int kind) */
#define FN_PLAYER_GET_POS 0x8001E87Cu    /* void player_8001e87c(int player, float *out) */
#define FN_DEBUG_PRINTF_I 0x800C4784u
#define FN_FATAL_ERROR_I 0x800C486Cu
#define FN_EFFECT_AT 0x80075050u         /* void collision_80075050(int kind, const float *pos) */
#define FN_FIND_WORLD_OBJECT 0x8004D590u /* gaddr world_8004d590(const char *name) */
#define FN_PLAYER_ACTIVE 0x8001FFA8u     /* int player_8001ffa8(int player) */
#define FN_ITEM_PLACEMENT_CHECK 0x8007B488u /* int ItemCheck_helper_b488(placement) */
#define FN_GAME_MISC_PER_FRAME 0x800148E8u
#define FN_ALLOC 0x800C54A0u             /* gaddr game_services_800c54a0(int bytes) */
#define FN_ENEMY_LEVEL_INIT 0x8003E518u  /* void enemy_update_8003e518(void) */

/* functions */
void ItemLoadFiles(void);                                            /* 0x8003A6B0 */
void ItemFilesTexmodsAdd(void);                                      /* 0x8003A770 */
void ItemLoadWeapons(void);                                          /* 0x8003A7B8 */
void ItemLoadPowerups(gaddr name);                                   /* 0x8003A800 */
void ItemWeaponTexmodsAdd(void);                                     /* 0x8003A84C */
uint32_t ItemRandom(uint32_t salt, uint32_t range, int32_t advance); /* 0x8003A8B8 */
void ItemBindDefinitionTrees(void);                                  /* 0x8003A904 */
gaddr TransmitterSetup(int32_t kind, int32_t node_mode, int32_t turn, gaddr src, gaddr angles, gaddr matrix); /* 0x8003AB5C */
void TransmitterAdd(void);                                           /* 0x8003ACB0 */
void ItemNearbyMilestones(gaddr player);                             /* 0x8003B28C */
void MilestoneGetPos(int32_t index, float *out);                     /* 0x8003B4BC */
int32_t ItemFindModel(gaddr name);                                   /* 0x8003B4F0 */
int32_t ItemSpread(int32_t value, int32_t fallback);                 /* 0x8003B570 */
void ItemGeneratorName(gaddr buf, gaddr item);                       /* 0x8003B5B4 */
int32_t ItemWobjBind(gaddr wobj, uint32_t trigger, int32_t a, int32_t b, int32_t c); /* 0x8003B63C */
void ItemInit(gaddr item, gaddr placement, gaddr def, gaddr matrix);  /* 0x8003B898 */
void TransporterLink(void);                                            /* 0x8003C6E0 */
void TriggerLink(void);                                              /* 0x8003C824 */
gaddr ItemAlloc(void);                                               /* 0x8003CABC */
gaddr NewItem(gaddr placement, gaddr pos, gaddr angles);             /* 0x8003CBC0 */
void ItemSnapToFloor(gaddr item);                                    /* 0x8003CC70 */
void ItemCheck(void);                                                /* 0x8003CDCC */
int32_t ItemFindGenerators(int32_t *out, int32_t max, int32_t hide); /* 0x8003CFB0 */
void ItemUpdateDamage(gaddr item);                                   /* 0x8003D0B4 */
void ItemRestore(int32_t index);                                     /* 0x8003D198 */
int32_t ItemIsAlive(int32_t index);                                  /* 0x8003D210 */
void ItemLevelEvent(void);                                           /* 0x8003D254 */
gaddr ItemNode(int32_t index);                                       /* 0x8003D2F0 */
void ItemFree(gaddr item);                                           /* 0x8003D318 */
void ItemSetTimer(gaddr item, int32_t ticks);                        /* 0x8003D3A0 */
int32_t ItemDefFind(int32_t type, int32_t subtype, gaddr name);      /* 0x8003D3C0 */
gaddr ItemSpawn(gaddr def, gaddr matrix);                            /* 0x8003D48C */
gaddr ItemAddByName(int32_t type, int32_t subtype, gaddr name, gaddr matrix); /* 0x8003D50C */
void CopyVec48(const float *obj, float *out);                        /* 0x8003D580 */
void CopyVec20(const float *obj, float *out);                        /* 0x8003D59C */
int32_t ItemIsTargeted(gaddr item, int32_t with_creatures);          /* 0x8003D5B8 */

#endif
