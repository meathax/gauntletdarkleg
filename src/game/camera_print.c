/* Module "camera": the debug overlay of the camera (game flag 2).  See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"
#include "math/gdl_math.h"

int32_t EnemyTypeFromName(const char *name); /* 0x8002453C (level_logic.h) */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

static float from_bits(uint32_t u) { return gdl_bits_float(u); }

/* tables of names (pointers to strings) */
#define G_NAMES_TYPE 0x80154BDCu   /* char *[]: names of the object types */
#define G_NAMES_SUB 0x80154C14u    /* char *[]: names of the object kinds / powers (state tables) */
#define G_NAMES_ENEMY 0x8015336Cu  /* char *[]: names of the enemy types */
#define G_NAMES_ITEM 0x80154D00u   /* char *[]: names of the item classes */

#define STR_DBG_CAM 0x8012B89Cu    /* "CAM: %.2f %.2f %.2f    " */
#define STR_DBG_ATN 0x8012B8B4u    /* "ATN: %.2f %.2f %.2f    " */
#define STR_DBG_YAW 0x8012B8CCu    /* "YAW=%.1f(%.2f)    " */
#define STR_DBG_PITCH 0x8012B8E0u  /* "PITCH=%.1f(%.2f)    " */
#define STR_DBG_DIST 0x8012B8F8u   /* "DISTANCE:  %.2f    " */
#define STR_DBG_CAMEQ 0x8012B90Cu  /* "CAM=" */
#define STR_DBG_MODES 0x8012B914u  /* 13 mode names of 8 bytes: "OFF    ", ... */
#define STR_DBG_MODE_UNKNOWN 0x8012B97Cu /* "UNKNOWN" */
#define STR_DBG_ATNEQ 0x8012B984u  /* "ATN=" */
#define STR_DBG_FREE 0x8012B98Cu   /* "FREE        " */
#define STR_DBG_LOCK 0x8012B9BCu   /* "LOCK        " */
#define STR_DBG_OBJECT 0x8012B9CCu /* "OBJECT      " */
#define STR_DBG_TARGET 0x8012B9DCu /* "TARGET      " */
#define STR_DBG_POINT 0x8012B9ECu  /* "POINT       " */
#define STR_DBG_PLAYER 0x8012B9FCu /* "PLAYER %02X   " */
#define STR_DBG_ENEMY 0x8012BA0Cu  /* "ENEMY %02X    " */
#define STR_DBG_ENEMY2 0x8012BA1Cu /* "%s (AI=%d)                     " */
#define STR_DBG_MILESTONE 0x8012BA3Cu /* "MILESTONE %02X" */
#define STR_DBG_LOOKOUT 0x8012BA4Cu /* "LOOKOUT %02X  " */
#define STR_DBG_CAMERA 0x8012BA5Cu /* "CAMERA %02X   " */
#define STR_DBG_ITEM 0x8012BA6Cu   /* "ITEM %02X (%dP)" */
#define STR_DBG_OBJ_SS 0x8012BA7Cu /* "%s (%s)                        " */
#define STR_DBG_OBJ_ENEMY 0x8012BA9Cu /* "%s (%s-%d) Lv%d Max=%d   " */
#define STR_DBG_OBJ_DEF 0x8012BAB8u /* "%s (%s)                      " */
#define STR_DBG_OBJ_D 0x8012BAD8u  /* "%s (%d)                      " */
#define STR_DBG_OBJ_NAME 0x8012BAF8u /* "%s                          " */
#define STR_DBG_OBJ_HP 0x8012BB18u /* "%s (HP=%d)                    " */
#define STR_DBG_OBJ_S2 0x8012BB38u /* "%s (%s)            " */
#define STR_DBG_OBJ_GRP 0x8012BB4Cu /* "%s (GRP=%d)                  " */
#define STR_DBG_OBJ_RAD 0x8012BB6Cu /* "%s (%s: RAD=%d)             " */
#define STR_DBG_UNKNOWN 0x8012BB8Cu /* "UNKNOWN     " */
#define STR_DBG_BLANK 0x8012B99Cu  /* 31 blanks */
#define STR_DBG_MODE 0x8012BB9Cu   /* "MODE=%d " */

/* DebugTextLine (0x800C41B8, guest code): col, row, format, then a3 and `nstack` words from sp+0x10 */
static void debug_line(int32_t col, int32_t row, gaddr fmt, uint32_t a3, uint32_t nstack, uint32_t s0, uint32_t s1, uint32_t s2, uint32_t s3)
{
    gdl_guest_regs r = { { (uint32_t)col, (uint32_t)row, fmt, a3 } };
    r.stack[0] = s0;
    r.stack[1] = s1;
    r.stack[2] = s2;
    r.stack[3] = s3;
    r.stack_words = nstack;
    gdl_guest_call(FN_CAM_DEBUG_TEXT, &r);
}

static uint32_t name_of(gaddr table, int32_t index) { return GPTR(uint32_t, table)[index]; }

/* The line of the focus object (sub-mode 7): its kind and, by kind, a few details. */
static void print_object_line(int32_t row, int32_t cursor)
{
    gaddr obj = GVAR(gaddr, G_ITEMS) + (uint32_t)cursor * OBJECT_STRIDE;
    int32_t type = GVAR(int32_t, GVAR(gaddr, obj + OBJ_DEF));
    uint32_t a3;

    debug_line(0x12, row - 7, STR_DBG_ITEM, (uint32_t)cursor, 1, (uint32_t)(int32_t)GVAR(int8_t, obj + 0xB4), 0, 0, 0);
    if (!(-1 < type))
        type = 0;
    a3 = name_of(G_NAMES_TYPE, type);
    switch (type) {
    case 2: {
        gaddr rec = GVAR(gaddr, G_ENEMY_STATE) + (uint32_t)(int32_t)GVAR(int16_t, obj + 0xC4) * 0x50u;
        int32_t state = GVAR(int32_t, rec);
        uint32_t second;

        if (!(-1 < state))
            state = 0;
        if (state == 1) {
            second = name_of(G_NAMES_SUB, GVAR(int32_t, rec + 4));
        } else if (state == 4) {
            int32_t enemy = EnemyTypeFromName(GPTR(const char, rec + 0x28));
            second = name_of(G_NAMES_ENEMY, enemy);
        } else if (GVAR(int32_t, GVAR(gaddr, obj) + 4) == 0x30) {
            second = name_of(G_NAMES_TYPE, state);
        } else {
            second = name_of(G_NAMES_SUB, GVAR(int32_t, GVAR(gaddr, G_ENEMY_STATE) + (uint32_t)(int32_t)GVAR(int16_t, rec + 8) * 0x50u + 4));
        }
        debug_line(0xE, row - 6, STR_DBG_OBJ_SS, a3, 1, second, 0, 0, 0);
        break;
    }
    case 3:
        debug_line(0xE, row - 6, STR_DBG_OBJ_ENEMY, a3, 4,
                   name_of(G_NAMES_ENEMY, (int32_t)GVAR(int16_t, obj + 0xC4)),
                   (uint32_t)(int32_t)GVAR(int8_t, obj + 0xCB), (uint32_t)(int32_t)GVAR(int8_t, obj + 0xCA),
                   (uint32_t)(int32_t)GVAR(int8_t, obj + 0xC7));
        break;
    case 7:
        debug_line(0xE, row - 6, STR_DBG_OBJ_DEF, a3, 1, name_of(G_NAMES_ITEM, (int32_t)GVAR(int8_t, obj + 0xB0)), 0, 0, 0);
        break;
    case 8:
    case 9:
        debug_line(0xE, row - 6, STR_DBG_OBJ_NAME, a3, 0, 0, 0, 0, 0);
        break;
    case 10:
        if (GVAR(int8_t, obj + 0xB7) >= 0)
            debug_line(0xE, row - 6, STR_DBG_OBJ_HP, a3, 1, (uint32_t)(int32_t)GVAR(int16_t, obj + 0xB8), 0, 0, 0);
        else
            debug_line(0xE, row - 6, STR_DBG_OBJ_S2, a3, 1, GVAR(gaddr, obj) + 0x28, 0, 0, 0);
        break;
    case 11:
        debug_line(0xE, row - 6, STR_DBG_OBJ_D, a3, 1, GVAR(uint32_t, obj + 0xC4), 0, 0, 0);
        break;
    case 12:
        debug_line(0xE, row - 6, STR_DBG_OBJ_GRP, a3, 1, GVAR(uint32_t, GVAR(gaddr, obj) + 4), 0, 0, 0);
        break;
    case 13:
        debug_line(0xE, row - 6, STR_DBG_OBJ_RAD, a3, 2, GVAR(gaddr, obj) + 0x28,
                   (uint32_t)(int32_t)F32(obj + 0xC4), 0, 0);
        break;
    default: {
        int32_t kind = GVAR(int32_t, GVAR(gaddr, obj) + 4);

        if (!(-1 < kind))
            kind = 0;
        debug_line(0xE, row - 6, STR_DBG_OBJ_DEF, a3, 1, name_of(G_NAMES_SUB, kind), 0, 0, 0);
        break;
    }
    }
}

/* 0x80054254
 * Debug overlay of the current camera (game flag 2): position, look-at point, yaw and pitch in degrees, distance,
 * mode name and what the sub-mode looks at (player, enemy, object, milestone, ...), then the walk counter.  The
 * lines are drawn above the bottom of the screen (display height / 8 less 2 lines). */
void CameraDebugPrint(void)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame;
    gaddr cam;
    int32_t row, height, mode, sub;
    float yaw, pitch, f180, inv_pi;

    if ((U32(G_GAME_FLAGS) & 2) == 0)
        return;
    frame = gdl_guest_frame(0x50);
    (void)frame;
    cam = G_GAME_CAMERAS + (uint32_t)I32(G_CUR_CAMERA) * CAM_STRIDE;
    height = I32(G_SCREEN_HEIGHT);
    if (height < 0)
        height += 7;
    row = height >> 3;
    if (row != 0x20)
        row -= 2;
    f180 = from_bits(0x43340000u);
    inv_pi = from_bits(0x3EA2F983u);
    yaw = AngleWrap(from_bits(0x40C90FDBu) - F32(cam + 0x80)) * f180 * inv_pi;
    if (yaw < 0.0f)
        yaw = yaw + from_bits(0x43B40000u);
    if (!(yaw <= from_bits(0x43B3F99Au)))
        yaw = 0.0f;

    gdl_call_i4(FN_CAM_DEBUG_TEXT_COLOUR, 0x800, 0, 0, 0);
    debug_line(1, row - 12, STR_DBG_CAM, U32(cam + 0x4C), 2, U32(cam + 0x50), U32(cam + 0x54), 0, 0);
    debug_line(1, row - 11, STR_DBG_ATN, U32(cam + 0xF8), 2, U32(cam + 0xFC), U32(cam + 0x100), 0, 0);
    debug_line(1, row - 10, STR_DBG_YAW, gdl_fbits(yaw), 1, U32(cam + 0x80), 0, 0, 0);
    pitch = F32(cam + 0x7C);
    debug_line(1, row - 9, STR_DBG_PITCH, gdl_fbits(pitch * f180 * inv_pi), 1, U32(cam + 0x7C), 0, 0, 0);
    debug_line(1, row - 8, STR_DBG_DIST, U32(cam + 0x94), 0, 0, 0, 0, 0);
    debug_line(1, row - 7, STR_DBG_CAMEQ, 0, 0, 0, 0, 0, 0);

    mode = I32(cam + CAM_MODE);
    debug_line(5, row - 7, (uint32_t)mode <= 12u ? STR_DBG_MODES + 8u * (uint32_t)mode : STR_DBG_MODE_UNKNOWN, 0, 0, 0, 0, 0, 0);
    debug_line(0xE, row - 7, STR_DBG_ATNEQ, 0, 0, 0, 0, 0, 0);

    sub = I32(cam + CAM_SUBMODE);
    switch ((uint32_t)sub <= 10u ? sub : 11) {
    case 0:
    case 1:
    case 2:
    case 3:
    case 4: {
        static const gaddr names[5] = { STR_DBG_FREE, STR_DBG_LOCK, STR_DBG_TARGET, STR_DBG_OBJECT, STR_DBG_POINT };

        debug_line(0x12, row - 7, names[sub], 0, 0, 0, 0, 0, 0);
        debug_line(0xE, row - 6, STR_DBG_BLANK, 0, 0, 0, 0, 0, 0);
        break;
    }
    case 5:
        debug_line(0x12, row - 7, STR_DBG_PLAYER, U32(cam + CAM_CUR_PLAYER), 0, 0, 0, 0, 0);
        debug_line(0xE, row - 6, STR_DBG_BLANK, 0, 0, 0, 0, 0, 0);
        break;
    case 6: {
        gaddr cr = G_CREATURES + (uint32_t)I32(cam + CAM_CUR_CREATURE) * CREATURE_STRIDE;

        debug_line(0x12, row - 7, STR_DBG_ENEMY, U32(cam + CAM_CUR_CREATURE), 0, 0, 0, 0, 0);
        debug_line(0xE, row - 6, STR_DBG_ENEMY2, name_of(G_NAMES_ENEMY, I32(cr)), 1, (uint32_t)(int32_t)GVAR(int16_t, cr + 0x2EC), 0, 0, 0);
        break;
    }
    case 7:
        print_object_line(row, I32(cam + CAM_CUR_OBJECT));
        break;
    case 8:
        debug_line(0x12, row - 7, STR_DBG_MILESTONE, U32(cam + CAM_CUR_MILESTONE), 0, 0, 0, 0, 0);
        debug_line(0xE, row - 6, STR_DBG_BLANK, 0, 0, 0, 0, 0, 0);
        break;
    case 9:
        debug_line(0x12, row - 7, STR_DBG_LOOKOUT, U32(cam + CAM_CUR_LOOKOUT), 0, 0, 0, 0, 0);
        debug_line(0xE, row - 6, STR_DBG_BLANK, 0, 0, 0, 0, 0, 0);
        break;
    case 10:
        debug_line(0x12, row - 7, STR_DBG_CAMERA, U32(cam + CAM_CUR_TRANSMITTER), 0, 0, 0, 0, 0);
        debug_line(0xE, row - 6, STR_DBG_BLANK, 0, 0, 0, 0, 0, 0);
        break;
    default:
        debug_line(0x12, row - 7, STR_DBG_UNKNOWN, 0, 0, 0, 0, 0, 0);
        debug_line(0xE, row - 6, STR_DBG_BLANK, 0, 0, 0, 0, 0, 0);
        break;
    }
    debug_line(1, row - 6, STR_DBG_MODE, U32(cam + CAM_WALK_MILESTONE), 0, 0, 0, 0, 0);
    gdl_call_i4(FN_CAM_DEBUG_TEXT_COLOUR, (uint32_t)-1, 0, 0, 0);
    gdl_guest_frame_release();
}
