/* Module "enemy" (0x800255D8 .. 0x80033D14): the per-frame creature update, 0x800285F8 (master name EnemyDebugDraw,
 * but it draws nothing except a debug text block: it is the update of every creature record of the level).  See
 * enemy.h. */
#include "gdl_fp.h"
#include "game/enemy.h"
#include "game/world.h"       /* WorldAttachFromNode, WorldAttachToNode */
#include "engine/mb_tree.h"   /* MBNodeSetFlags, MBNodeClearFlags, MBNodeSetTransparency */
#include "engine/gdl_engine.h" /* MBSphereInView */
/* level_logic.h is not included (macro clashes): the creature-type routine is declared here */
int32_t EnemyTypeBand(int32_t type, float range); /* 0x8002550C (level_logic.c) */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define I16(a) GVAR(int16_t, a)
#define U16(a) GVAR(uint16_t, a)
#define F32(a) GVAR(float, a)

/* guest routines called as the original does (their tests: the module of each; here the call is the claim) */
#define FN_EF_CRITTER_UPDATE 0x80098E1Cu  /* CritterUpdateAll() */
#define FN_EF_SELECT_TARGET 0x80024974u   /* CreatureSelectTarget(index) */
#define FN_EF_ATTACK_RESOLVE 0x80027CD0u  /* EnemyAttackResolve(creature) */
#define FN_EF_HIT_REACT 0x80028170u       /* EnemyHitReact(creature) */
#define FN_EF_THINK_STEP 0x80028434u      /* EnemyThinkStep(index): non-zero ends the creature's turn */
#define FN_EF_MOVE 0x80030314u            /* EnemyMove(index) */
#define FN_EF_ANIMATE 0x80070AF8u         /* EnemyActionAnimate(creature): the creature's current action */
#define FN_EF_DELETE 0x80027118u          /* EnemyDelete(index) */
#define FN_EF_HELP 0x8008B014u            /* HelpMessageShow(message, player, position) */
#define FN_EF_FLASH 0x800764DCu           /* FlashEffectStep(state, node, guard) */
#define FN_EF_SOUND_STRUCK 0x80047B94u    /* game_sound_80047b94() */
#define FN_EF_SOUND_CLAW_A 0x80048680u    /* game_sound_80048680(killer) */
#define FN_EF_SOUND_CLAW_B 0x800486ECu    /* game_sound_800486ec(killer) */
#define FN_EF_RAND_INT 0x800C7E38u        /* RandInt(n) */
#define FN_EF_TEXT_MODE 0x800C3F58u       /* game_services_800c3f58(0x800) */
#define FN_EF_DEBUG_LINE 0x800C41B8u      /* DebugTextLine(column, row, format, ...) */
#define FN_EF_TEXT_PRINTF 0x8004C1C4u     /* TextPrintf(x, y, font, colour, format, ...) */
#define FN_EF_REMOVE_NODE 0x800AB924u     /* MBRemoveNode(node, free_children) */

#define EF_NAMES_KIND 0x8015336Cu         /* char *[] (data): creature kind names */
#define EF_NAMES_STATE 0x80153410u        /* char *[] (data): record state names */
#define EF_NAMES_ITEM 0x80154BDCu         /* char *[] (data): item type names */
#define EF_NAMES_SEQ 0x8012CF60u          /* char *[] (data): animation sequence names (the action names) */
#define EF_STR_NO_ITEM 0x801284B8u        /* the item column when the creature has none */
#define EF_STR_COUNT 0x801284DCu          /* the creature count text */

/* DebugTextLine(30, row, format, a3, stack words): the arguments after the first four go to the argument area */
static void ef_debug_line(int32_t row, gaddr fmt, uint32_t a3, uint32_t nstack, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3,
                          uint32_t w4)
{
    gdl_guest_regs r = { { 0x1E, (uint32_t)row, fmt, a3 } };
    r.stack[0] = w0;
    r.stack[1] = w1;
    r.stack[2] = w2;
    r.stack[3] = w3;
    r.stack[4] = w4;
    r.stack_words = nstack;
    gdl_guest_call(FN_EF_DEBUG_LINE, &r);
}

static inline float ef_bits(uint32_t u) { float f; __builtin_memcpy(&f, &u, 4); return f; }

/* the debug text of the creature EN_DEBUG_CREATURE (flag 2 of the game flags): nine lines of its record */
static void ef_debug_text(int32_t index, gaddr cr)
{
    int32_t yaw_deg, want_deg, px, py, pz;
    int32_t item_type = 0;
    gaddr item = U32(cr + 0x268);
    float a = F32(cr + 0x228) * ef_bits(0x43340000u), b = F32(cr + 0x230) * ef_bits(0x43340000u);
    a = a * ef_bits(0x3EA2F983u);
    b = b * ef_bits(0x3EA2F983u);
    yaw_deg = (int32_t)a;
    want_deg = (int32_t)b;
    py = (int32_t)F32(cr + 0x30);
    px = (int32_t)F32(cr + 0x2C);
    pz = (int32_t)F32(cr + 0x34);
    if (item != 0) {
        item_type = I32(U32(item));
        if (!(-1 < item_type))
            item_type = 0;
    }
    gdl_call_i4(FN_EF_TEXT_MODE, 0x800, 0, 0, 0);
    {
        int32_t band = EnemyTypeBand(I32(cr), F32(cr + 0x1E4));
        ef_debug_line(0x20, 0x801283A4u, (uint32_t)index, 4, (uint32_t)band, U32(EF_NAMES_KIND + 4u * U32(cr)),
                      (uint32_t)(int32_t)I16(cr + 0x2EC), U32(EF_NAMES_STATE + 4u * U32(cr + 0x9C)), 0);
    }
    ef_debug_line(0x21, 0x801283C4u, U32(EF_NAMES_SEQ + 4u * U32(cr + 0xB4)), 1, U32(EF_NAMES_SEQ + 4u * U32(cr + 0xB8)), 0, 0, 0, 0);
    ef_debug_line(0x22, 0x801283E4u, (uint32_t)GVAR(uint8_t, cr + 0x32C), 3, (uint32_t)px, (uint32_t)py, (uint32_t)pz, 0, 0);
    ef_debug_line(0x23, 0x80128404u, (uint32_t)yaw_deg, 1, (uint32_t)want_deg, 0, 0, 0, 0);
    ef_debug_line(0x24, 0x80128420u, (uint32_t)(int32_t)I16(cr + 0x2F2), 5, (uint32_t)(int32_t)I16(cr + 0x2F4), U32(cr + 0x2F8),
                  U32(cr + 0x2FC), U32(cr + 0x300), U32(cr + 0x304));
    ef_debug_line(0x25, 0x8012844Cu, U32(cr + 0x33C), 2, U32(cr + 0x348), (uint32_t)(int32_t)I16(cr + 0x1DE), 0, 0, 0);
    ef_debug_line(0x26, 0x80128470u, (uint32_t)(int32_t)I16(cr + 0x25C), 2, U32(cr + 0x340), U32(cr + 0x338), 0, 0, 0);
    ef_debug_line(0x27, 0x80128498u, U32(cr + 0x260), 2, U32(cr + 0x264),
                  U32(cr + 0x268) != 0 ? U32(EF_NAMES_ITEM + 4u * (uint32_t)item_type) : EF_STR_NO_ITEM, 0, 0, 0);
    ef_debug_line(0x29, 0x801284C0u, U32(cr + 0x318), 1, U32(cr + 0x31C), 0, 0, 0, 0);
}

/* 0x800285F8 EnemyDebugDraw: the update of all creature records of the level, once per logic frame.
 *   1. the critters are updated (CritterUpdateAll); the boss record is made active (state 1); nothing more while the
 *      game is paused or a help message pauses it;
 *   2. debug camera variant (EN_DEBUG_CAMERA, with the camera freeze): every record in state 1 that is not the
 *      level boss kind only takes the requested action by kind (0x1A: 1, 0: 3, else 0) and animates;
 *   3. the normal update: the speed of the four players (seconds to the target x 60 over the frames, at least 60), the
 *      kind speed table scaled by the fields of the frame (and by the game pace up to 2), the leader (EnemyLeaderFind),
 *      the view test of every creature (EN_CR_SEEN_NEAR for its radius, EN_CR_SEEN_FAR for the radius times pace + 1,
 *      the near ones are counted), then every record by its state:
 *        1 and 9 (alive): attach the model from its node, pick the target, resolve attacks, react to hits, think and
 *          move (EnemyThinkStep returns non-zero when the turn is over), animate, step the flash, put the matrix back
 *          into the node; with the items frozen only the hit reaction and the flash run;
 *        8: attach the model from its node only;
 *        10 (dying): a kind-0x1B creature fades its node by 4 per field and is deleted once opaque (help message 0x18 when
 *          it has a life counter); other kinds react to hits, turn, move, animate and are deleted when the action is not
 *          the 0x1C / 0x1D pair with the flash still running (kind 0x1A plays one of two sounds first);
 *      the debug text of the creature EN_DEBUG_CREATURE, the AI word hand-over (+0x2EE -> +0x2EC, +0x2EC -> +0x2F0),
 *      the age counter, the decay of the acceleration table by 0.8 with a dead zone of 0.01, the gravity step, and (in a
 *      level) the scale of the node and the extra node by the game clock;
 *   after the records: the struck sound when no creature was struck, and the creature count text. */
void EnemyFrameUpdate(void)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x80);
    int32_t counted = 0; /* sp+0x28: records that were in state 1 / 9 (not the boss kind), 8 or 10 */
    int32_t i;

    gdl_call_i4(FN_EF_CRITTER_UPDATE, 0, 0, 0, 0);
    if (-1 < I32(EN_BOSS_CREATURE))
        I32(EN_CREATURE(I32(EN_BOSS_CREATURE)) + EN_CR_STATE) = 1;
    if ((U32(EN_PAUSED) | U32(EN_HELP_PAUSE)) != 0) {
        gdl_guest_frame_release();
        return;
    }

    if (I32(EN_DEBUG_CAMERA) != 0) {
        /* the debug camera holds the players: the records only take their requested action and animate */
        if (I32(EN_CAMERA_FREEZE) == 0) {
            gdl_guest_frame_release();
            return;
        }
        i = 0;
        if (0 < I32(EN_CREATURE_COUNT)) {
            gaddr cr = EN_CREATURES;
            do {
                if (I32(cr + EN_CR_STATE) == 1 && I32(cr) != I32(EN_KIND_D16C)) {
                    int32_t kind = I32(cr);
                    if (kind == 0x1A)
                        I32(cr + EN_CR_ACTION_NEXT) = 1;
                    else if (kind == 0)
                        I32(cr + EN_CR_ACTION_NEXT) = 3;
                    else
                        I32(cr + EN_CR_ACTION_NEXT) = 0;
                    if (U32(cr + EN_CR_TREE) != 0)
                        I32(cr + EN_CR_ACTION) = (int32_t)gdl_call_i4(FN_EF_ANIMATE, cr, 0, 0, 0);
                }
                i++;
                cr += EN_CREATURE_SIZE;
            } while (i < I32(EN_CREATURE_COUNT));
        }
        gdl_guest_frame_release();
        return;
    }

    /* the speed of the players: the seconds to their target x 60 over the frames (at least 60) */
    for (i = 0; i < 4; i++) {
        gaddr p = EN_PLAYER(i);
        if (I32(p + EN_PL_STATE) == 1) {
            float d = F32(p + EN_PL_CLOCK_1C8) - F32(p + EN_PL_CLOCK_758);
            int32_t frames = I32(p + EN_PL_FRAMES_89C);
            if (!(0.0f <= d))
                d = 0.0f;
            d = d * 60.0f;
            if (!(59 < frames))
                frames = 60;
            I32(p + EN_PL_SPEED_900) = 0;
            F32(p + EN_PL_SPEED_904) = d / (float)frames;
        }
    }

    /* the kind speed table of the frame: the table times the fields, then (pace above 1) the pace factor */
    {
        float fields = (float)I32(EN_FIELDS);
        float pace = F32(EN_PACE_SPEED);
        int32_t fast = 1.0f < pace; /* only a pace above 1 scales the table: by the pace, at most 2 */
        int32_t le2 = pace <= 2.0f;
        I32(EN_STRUCK_FLAG) = 0;
        for (uint32_t k = 0; k < 41; k++) {
            float v = F32(EN_KIND_RECIP_TABLE + 4u * k) * fields;
            F32(EN_WALK_SPEED + 4u * k) = v;
            if (fast) {
                float g = le2 ? pace : 2.0f;
                g = g - 1.0f;
                g = g * 0.5f + 1.0f;
                F32(EN_WALK_SPEED + 4u * k) = F32(EN_WALK_SPEED + 4u * k) * g;
            }
        }
    }

    EnemyLeaderFind();

    /* which creatures are in view: the radius, and the radius times (pace up to 2) + 1 */
    {
        float pace = F32(EN_PACE_SPEED);
        float p2 = pace < 2.0f ? pace : 2.0f;
        gaddr cr = EN_CREATURES;
        I32(EN_VISIBLE_COUNT) = 0;
        i = 0;
        if (0 < I32(EN_CREATURE_COUNT)) {
            do {
                if (I32(cr + EN_CR_STATE) != 0) {
                    float r = F32(cr + EN_CR_RADIUS);
                    int32_t near_ = MBSphereInView(GPTR(const float, cr + EN_CR_SPHERE_POS), r);
                    r = r * (p2 + 1.0f);
                    I16(cr + EN_CR_SEEN_NEAR) = (int16_t)near_;
                    I16(cr + EN_CR_SEEN_FAR) = (int16_t)MBSphereInView(GPTR(const float, cr + EN_CR_SPHERE_POS), r);
                    if (I16(cr + EN_CR_SEEN_NEAR) != 0)
                        I32(EN_VISIBLE_COUNT) = I32(EN_VISIBLE_COUNT) + 1;
                }
                i++;
                cr += EN_CREATURE_SIZE;
            } while (i < I32(EN_CREATURE_COUNT));
        }
    }

    i = 0;
    if (0 < I32(EN_CREATURE_COUNT)) {
        gaddr cr = EN_CREATURES;
        do {
            gaddr ctx = cr + EN_CR_NODE;
            gaddr attach_a = cr + 0x210u, attach_b = cr + EN_CR_ATTACH_B, flash = cr + EN_CR_FLASH;
            int32_t fields = I32(EN_FIELDS);
            int32_t state;
            U16(cr + EN_CR_AI_NEXT) = U16(cr + EN_CR_AI);
            I32(cr + EN_CR_AGE_350) = I32(cr + EN_CR_AGE_350) + fields;
            if (0 < I32(cr + EN_CR_TIMER_35C))
                I32(cr + EN_CR_TIMER_35C) = I32(cr + EN_CR_TIMER_35C) - fields;
            if (I32(cr) == 0)
                I32(cr + EN_CR_ACTION_NEXT) = 3;
            else
                I32(cr + EN_CR_ACTION_NEXT) = 0;

            state = I32(cr + EN_CR_STATE);
            if ((uint32_t)state > 10u)
                goto after_switch;
            switch (state) {
            case 1:
            case 9:
                counted++;
                if (I32(cr) == I32(EN_KIND_D16C))
                    goto after_switch;
                if (I32(EN_ITEMS_FROZEN) == 0) {
                    WorldAttachFromNode(ctx, attach_a, attach_b);
                    gdl_call_i4(FN_EF_SELECT_TARGET, (uint32_t)i, 0, 0, 0);
                    gdl_call_i4(FN_EF_ATTACK_RESOLVE, cr, 0, 0, 0);
                    gdl_call_i4(FN_EF_HIT_REACT, cr, 0, 0, 0);
                    if (gdl_call_i4(FN_EF_THINK_STEP, (uint32_t)i, 0, 0, 0) != 0)
                        goto after_switch;
                    if (U32(cr + EN_CR_TREE) != 0)
                        I32(cr + EN_CR_ACTION) = (int32_t)gdl_call_i4(FN_EF_ANIMATE, cr, 0, 0, 0);
                    if (I32(cr + EN_CR_ACTION) != I32(cr + EN_CR_ACTION_NEXT))
                        I32(cr + EN_CR_ACTION_SAME) = 0;
                    else
                        I32(cr + EN_CR_ACTION_SAME) = -1;
                    gdl_call_i4(FN_EF_FLASH, flash, U32(ctx), 0, 0);
                    WorldAttachToNode(ctx);
                } else {
                    WorldAttachFromNode(ctx, attach_a, attach_b);
                    F32(cr + EN_CR_ANIM_AGE) = F32(cr + EN_CR_ANIM_AGE) + F32(EN_DT);
                    gdl_call_i4(FN_EF_HIT_REACT, cr, 0, 0, 0);
                    gdl_call_i4(FN_EF_FLASH, flash, U32(ctx), 0, 0);
                }
                break;
            case 8:
                WorldAttachFromNode(ctx, attach_a, attach_b);
                counted++;
                goto after_switch;
            case 10: {
                int32_t kind;
                WorldAttachFromNode(ctx, attach_a, attach_b);
                counted++;
                kind = I32(cr);
                if (kind == I32(EN_KIND_D16C))
                    goto move_extra_node;
                if (kind == 0x1B) {
                    int32_t alpha = (int32_t)I16(U32(ctx) + 2) + I32(EN_FIELDS) * 4;
                    if (U32(cr + EN_CR_NODE_1C0) != 0) {
                        gdl_call_i4(FN_EF_REMOVE_NODE, U32(cr + EN_CR_NODE_1C0), 0, 0, 0);
                        U32(cr + EN_CR_NODE_1C0) = 0;
                    }
                    if (alpha < 0xFF) {
                        MBNodeSetTransparency(U32(ctx), (int16_t)alpha, 1);
                        F32(cr + EN_CR_POS + 4) = F32(cr + EN_CR_POS + 4) + F32(EN_DT) * 10.0f;
                        goto attach_to_node;
                    }
                    if (I32(cr + EN_CR_AI_2FC) != 0)
                        gdl_call_i4(FN_EF_HELP, 0x18, U32(cr + 0x260u), cr + EN_CR_SPHERE_POS, 0);
                } else {
                    float yaw;
                    gdl_call_i4(FN_EF_HIT_REACT, cr, 0, 0, 0);
                    I32(cr + EN_CR_ACTION_NEXT) = 0x1D;
                    yaw = EnemyTurnToWant(cr);
                    F32(cr + EN_CR_YAW) = yaw;
                    gdl_call_i4(FN_EF_MOVE, (uint32_t)i, 0, 0, 0);
                    if (U32(cr + EN_CR_TREE) != 0) {
                        if (I32(cr) != I32(EN_KIND_D16C))
                            I32(cr + EN_CR_ACTION) = (int32_t)gdl_call_i4(FN_EF_ANIMATE, cr, 0, 0, 0);
                        if (I32(cr + EN_CR_ACTION) != I32(cr + EN_CR_ACTION_NEXT))
                            I32(cr + EN_CR_ACTION_SAME) = 0;
                        else
                            I32(cr + EN_CR_ACTION_SAME) = -1;
                    }
                    gdl_call_i4(FN_EF_FLASH, flash, U32(ctx), 0, 0);
                    if ((uint32_t)(I32(cr + EN_CR_ACTION) - 0x1C) < 2u && !(F32(flash) <= 0.0f))
                        goto attach_to_node;
                    if (I32(cr) == 0x1A) {
                        if (gdl_call_i4(FN_EF_RAND_INT, 2, 0, 0, 0) == 0)
                            gdl_call_i4(FN_EF_SOUND_CLAW_A, (uint32_t)(int32_t)I16(cr + EN_CR_KILLER), 0, 0, 0);
                        else
                            gdl_call_i4(FN_EF_SOUND_CLAW_B, (uint32_t)(int32_t)I16(cr + EN_CR_KILLER), 0, 0, 0);
                    }
                }
                gdl_call_i4(FN_EF_DELETE, (uint32_t)i, 0, 0, 0);
                goto after_switch;
            attach_to_node:
                WorldAttachToNode(ctx);
            move_extra_node:
                if (U32(cr + EN_CR_NODE_1BC) != 0) {
                    F32(U32(cr + EN_CR_NODE_1BC) + EN_CR_NODE_POS) = F32(cr + EN_CR_POS);
                    F32(U32(cr + EN_CR_NODE_1BC) + EN_CR_NODE_POS + 4) = F32(cr + EN_CR_POS + 4);
                    F32(U32(cr + EN_CR_NODE_1BC) + EN_CR_NODE_POS + 8) = F32(cr + EN_CR_POS + 8);
                }
                break;
            }
            default:
                break;
            }
        after_switch:
            if (i == I32(EN_DEBUG_CREATURE) && (U32(EN_CTRL_FLAGS) & 2u) != 0)
                ef_debug_text(i, cr);
            {
                uint16_t ai = U16(cr + EN_CR_AI), next = U16(cr + EN_CR_AI_NEXT);
                U16(cr + EN_CR_AI_PREV) = ai;
                if (!(I32(cr + EN_CR_AGE_350) < I32(cr + EN_CR_AGE_LIMIT)))
                    I32(cr + EN_CR_AGE_350) = I32(cr + EN_CR_AGE_350) - I32(cr + EN_CR_AGE_LIMIT);
                U16(cr + EN_CR_AI) = next;
            }
            {   /* the acceleration table decays by 0.8 (to 0 below 0.01); the gravity step on its vertical part */
                float k = ef_bits(0x3F4CCCCDu), dead = ef_bits(0x3C23D70Au);
                float ax = F32(cr + EN_CR_ACCEL) * k, ay = F32(cr + EN_CR_ACCEL_Y) * k, az = F32(cr + EN_CR_ACCEL + 8) * k;
                float vy;
                F32(cr + EN_CR_ACCEL) = ax;
                F32(cr + EN_CR_ACCEL_Y) = ay;
                F32(cr + EN_CR_ACCEL + 8) = az;
                if ((ax < 0.0f ? -ax : ax) < dead)
                    I32(cr + EN_CR_ACCEL) = 0;
                vy = F32(cr + EN_CR_ACCEL_Y);
                if ((vy < 0.0f ? -vy : vy) < dead)
                    I32(cr + EN_CR_ACCEL_Y) = 0;
                vy = F32(cr + EN_CR_ACCEL + 8);
                if ((vy < 0.0f ? -vy : vy) < dead)
                    I32(cr + EN_CR_ACCEL + 8) = 0;
                vy = F32(cr + EN_CR_ACCEL_Y);
                if (0.0f < vy) {
                    float g = -(F32(EN_DT) * 100.0f - vy);
                    F32(cr + EN_CR_ACCEL_Y) = g;
                    if (g < 0.0f)
                        F32(cr + EN_CR_ACCEL_Y) = 0.0f;
                }
            }
            if (I32(EN_KIND_D16C) < 0) {
                /* the node and the extra node take the scale of the game clock (the flag 8 is set when it is not 1) */
                if (F32(EN_GAME_CLOCK) == 1.0f) {
                    if (U32(ctx) != 0) {
                        MBNodeClearFlags(U32(ctx), 8, 0);
                        F32(U32(ctx) + 0x30) = 1.0f;
                        F32(U32(ctx) + 0x34) = 1.0f;
                        F32(U32(ctx) + 0x38) = 1.0f;
                    }
                    if (U32(cr + EN_CR_NODE_1BC) != 0) {
                        MBNodeClearFlags(U32(cr + EN_CR_NODE_1BC), 8, 0);
                        F32(U32(cr + EN_CR_NODE_1BC) + 0x30) = 1.0f;
                        F32(U32(cr + EN_CR_NODE_1BC) + 0x34) = 1.0f;
                        F32(U32(cr + EN_CR_NODE_1BC) + 0x38) = 1.0f;
                    }
                } else {
                    if (U32(ctx) != 0) {
                        MBNodeSetFlags(U32(ctx), 8, 0);
                        F32(U32(ctx) + 0x30) = F32(EN_GAME_CLOCK);
                        F32(U32(ctx) + 0x34) = F32(EN_GAME_CLOCK);
                        F32(U32(ctx) + 0x38) = F32(EN_GAME_CLOCK);
                    }
                    if (U32(cr + EN_CR_NODE_1BC) != 0) {
                        MBNodeSetFlags(U32(cr + EN_CR_NODE_1BC), 8, 0);
                        F32(U32(cr + EN_CR_NODE_1BC) + 0x30) = F32(EN_GAME_CLOCK);
                        F32(U32(cr + EN_CR_NODE_1BC) + 0x34) = F32(EN_GAME_CLOCK);
                        F32(U32(cr + EN_CR_NODE_1BC) + 0x38) = F32(EN_GAME_CLOCK);
                    }
                }
            }
            i++;
            cr += EN_CREATURE_SIZE;
        } while (i < I32(EN_CREATURE_COUNT));
    }

    if (I32(EN_STRUCK_FLAG) == 0)
        gdl_call_i4(FN_EF_SOUND_STRUCK, 0, 0, 0, 0);
    if (I32(EN_SPAWN_D470) != 0 || (U32(EN_CTRL_FLAGS) & 2u) != 0) {
        gdl_guest_regs r = { { (uint32_t)-0x100, 0x144, 0, 0x00FFFFFFu } };
        r.stack[0] = EF_STR_COUNT;
        r.stack[1] = (uint32_t)counted;
        r.stack_words = 2;
        gdl_guest_call(FN_EF_TEXT_PRINTF, &r);
    }
    (void)frame;
    gdl_guest_frame_release();
}
