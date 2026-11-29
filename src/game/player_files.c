/* Player module: sizes and buffers of the player files (module player). */
#include "gdl_fp.h"
#include "player.h"

static gaddr char_dir(int32_t character) { return STR_CHAR_DIRS + (uint32_t)character * 4u; }
static gaddr default_dir(void) { return GVAR(gaddr, G_DEFAULT_DIRS + (uint32_t)GVAR(int32_t, G_LOWRES) * 4u); }
static void sprintf4(gaddr fmt, uint32_t a2, uint32_t a3) { gdl_call_i4(FN_SPRINTF, G_PLAYER_PATH, fmt, a2, a3); }
static void sprintf_level(gaddr dir, gaddr colour, int32_t tens)
{
    gdl_guest_regs r = { { G_PLAYER_PATH, STR_PLAYERS_LEVEL_FMT, dir, colour } };
    r.stack[0] = (uint32_t)tens;
    r.stack_words = 1;
    gdl_guest_call(FN_SPRINTF, &r);
}
static int32_t file_size(gaddr name) { return (int32_t)gdl_call_i4(FN_FILE_SIZE, G_PLAYER_PATH, name, 0, 0); }
static int32_t file_exists(gaddr name) { return (int32_t)gdl_call_i4(FN_FILE_EXISTS, G_PLAYER_PATH, name, 0, 0); }
/* size rounded up to 32 bytes, kept in *slot when larger (signed) */
static void size_max(gaddr slot, int32_t size)
{
    int32_t r = (int32_t)((uint32_t)(size + 0x1F) & ~0x1Fu);
    if (GVAR(int32_t, slot) < r)
        GVAR(int32_t, slot) = r;
}

/* 0x8001C304
 * Size the buffers of the four player file slots once: for every character
 * (and every ten-level model of the characters that have them) in the slot's
 * colour, the largest objects.rom (+0x14) and animation file (+0x18,
 * characters 0..7); the model with the largest textures.rom is remembered in
 * +0x1C as (tens << 8) | character, or -1 when the default model's is larger.
 * Likewise for the effects models "sfx<colour>" of characters 0..7: objects
 * (+0x2C), animations (+0x30) and the character with the largest textures
 * (+0x34).  G_PLAYER_FILES_SIZED is set afterwards. */
void PlayerLoadFiles(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t slot;

    if (GVAR(int32_t, G_PLAYER_FILES_SIZED) != 0)
        return;
    for (slot = 0; slot < PLAYER_COUNT; slot++) {
        gaddr f = G_PLAYER_FILES + (uint32_t)slot * PLAYER_FILES_STRIDE;
        gaddr colour = GVAR(gaddr, G_COLOUR_NAMES + (uint32_t)slot * 4u);
        int32_t best = 0, k, sz;

        GVAR(int32_t, f + 0x14) = 0;
        GVAR(int32_t, f + 0x18) = 0;
        GVAR(int32_t, f + 0x1C) = 0;
        for (k = 0; k < 16; k++) {
            int32_t tens = 0;
            for (;;) {
                if (GVAR(int32_t, G_LEVELLED_MODELS + (uint32_t)k * 4u) != 0)
                    sprintf_level(char_dir(k), colour, tens);
                else
                    sprintf4(STR_PLAYERS_FMT, char_dir(k), colour);
                size_max(f + 0x14, file_size(STR_PLAYER_OBJECTS_ROM));
                sz = file_size(STR_TEXTURES_ROM);
                if (best < sz) {
                    best = sz;
                    GVAR(int32_t, f + 0x1C) = (tens << 8) | k;
                }
                if (GVAR(int32_t, G_LEVELLED_MODELS + (uint32_t)k * 4u) == 0)
                    break;
                if (!(++tens < 10))
                    break;
            }
            sprintf4(STR_PLAYERS_ANIM_FMT, char_dir(k), colour);
            if (k < 8 && file_exists(STR_ANIM_ROM) != 0)
                size_max(f + 0x18, file_size(STR_ANIM_ROM));
        }
        sprintf4(STR_PLAYERS_FMT, default_dir(), colour);
        if (best < file_size(STR_TEXTURES_ROM))
            GVAR(int32_t, f + 0x1C) = -1;

        best = 0;
        GVAR(int32_t, f + 0x2C) = 0;
        GVAR(int32_t, f + 0x30) = 0;
        GVAR(int32_t, f + 0x34) = 0;
        for (k = 0; k < 8; k++) {
            sprintf4(STR_PLAYERS_SFX_FMT, char_dir(k), colour);
            if (file_exists(STR_PLAYER_OBJECTS_ROM) == 0)
                continue;
            size_max(f + 0x2C, file_size(STR_PLAYER_OBJECTS_ROM));
            size_max(f + 0x30, file_size(STR_ANIM_ROM));
            sz = file_size(STR_TEXTURES_ROM);
            if (best < sz) {
                best = sz;
                GVAR(int32_t, f + 0x34) = k;
            }
        }
    }
    GVAR(int32_t, G_PLAYER_FILES_SIZED) = 1;
}

/* MBOX_LoadModel(path, image bytes, -2, 0, model) */
static gaddr model_load(int32_t bytes, int32_t model)
{
    gdl_guest_regs r = { { G_PLAYER_PATH, (uint32_t)bytes, (uint32_t)-2, 0 } };
    r.stack[0] = (uint32_t)model;
    r.stack_words = 1;
    gdl_guest_call(FN_MBOX_LOAD_MODEL, &r);
    return r.v0;
}

/* 0x8001C680
 * Allocate the four player file slots at their largest sizes (PlayerLoadFiles):
 * load the model with the largest textures into each slot (and the default
 * model over it, so the slot holds both sets of textures), the animation
 * buffer, and the effects model with the largest textures and its buffer.
 * The slots then hold no character (-1) and no animation trees (-1). */
void PlayerFileSlotsAlloc(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    int32_t slot;

    PlayerLoadFiles();
    for (slot = 0; slot < PLAYER_COUNT; slot++) {
        gaddr f = G_PLAYER_FILES + (uint32_t)slot * PLAYER_FILES_STRIDE;
        gaddr colour = GVAR(gaddr, G_COLOUR_NAMES + (uint32_t)slot * 4u);
        int32_t biggest = GVAR(int32_t, f + 0x1C), model;

        if (biggest == -1) {
            sprintf4(STR_PLAYERS_FMT, default_dir(), colour);
            model = (int32_t)model_load(GVAR(int32_t, f + 0x14), -1);
        } else {
            int32_t k = biggest & 0xFF;
            if (GVAR(int32_t, G_LEVELLED_MODELS + (uint32_t)k * 4u) != 0)
                sprintf_level(char_dir(k), colour, biggest >> 8);
            else
                sprintf4(STR_PLAYERS_FMT, char_dir(k), colour);
            model = (int32_t)model_load(GVAR(int32_t, f + 0x14), -1);
            sprintf4(STR_PLAYERS_FMT, default_dir(), colour);
            model = (int32_t)model_load(GVAR(int32_t, f + 0x14), model);
        }
        GVAR(int32_t, f) = -1;
        GVAR(gaddr, f + 0x08) = 0;
        GVAR(int32_t, f + 0x0C) = model;
        GVAR(gaddr, f + 0x20) = gdl_call_i4(FN_ALLOC_C54A0, GVAR(uint32_t, f + 0x18), 0, 0, 0);
        GVAR(int32_t, f + 0x10) = -1;
        sprintf4(STR_PLAYERS_SFX_FMT, char_dir(GVAR(int32_t, f + 0x34)), colour);
        GVAR(int32_t, f + 0x24) = (int32_t)model_load(GVAR(int32_t, f + 0x2C), -1);
        GVAR(gaddr, f + 0x38) = gdl_call_i4(FN_ALLOC_C54A0, GVAR(uint32_t, f + 0x30), 0, 0, 0);
        GVAR(int32_t, f + 0x28) = -1;
    }
}
