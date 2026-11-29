/* Module "boss_hud" (0x8009D1C8 .. 0x8009E820): boss fight start and end,
 * boss health meters, boss loot and helpers of the boss camera.  See
 * boss_hud.h. */
#include "gdl_fp.h"
#include "gdl_guest_fp_ops.h" /* precise FP: every FP instruction that can trap reports at its original address */
#include "game/saved_width.h" /* registers saved by a child on some paths only (save width) */
#include "ui/character_select.h" /* character_select module called as C (harness owner round 5) */
#include "game/world.h" /* world module called as C (harness owner round 5) */
#include "game/camera.h" /* camera module called as C (harness owner round 5) */
#include "game/effects.h"
#include "game/collision.h"
#include "game/items.h"
#include "game/boss_hud.h"
#include "engine/mb_tree.h"
#include "ui/hiscore.h"
#include "math/gdl_math.h"
#include "os/gdl_os.h"

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
#define F_0_1   fbits(0x3DCCCCCDu) /* 0.1 */
#define F_0_15  fbits(0x3E19999Au) /* 0.15 */
#define F_0_2   fbits(0x3E4CCCCDu) /* 0.2 */
#define F_0_4   fbits(0x3ECCCCCDu) /* 0.4 */
#define F_0_8   fbits(0x3F4CCCCDu) /* 0.8 */
#define F_0_667 fbits(0x3F2AC083u) /* 0.667 */
#define F_PI    fbits(0x40490FDBu) /* pi */
#define F_M_PI  fbits(0xC0490FDBu) /* -pi */
#define F_2PI   fbits(0x40C90FDBu) /* 2 pi */
#define F_1E20  fbits(0x60AD78ECu) /* 1e20 */
#define F_M1E20 fbits(0xE0AD78ECu) /* -1e20 */
#define F_1_256 fbits(0x3B800000u) /* 1/256 */

#define W32(a) GVAR(uint32_t, a)
#define I32(a) GVAR(int32_t, a)
#define F32(a) GVAR(float, a)

static inline gaddr player_rec(int32_t i) { return G_PLAYERS + (uint32_t)i * 0x964u; }
static inline gaddr meter_blit(gaddr table, int32_t meter, int32_t seg) { return table + (uint32_t)meter * 8u + (uint32_t)seg * 4u; }

/* ======================================================================== */
/* start and end of a boss fight                                            */
/* ======================================================================== */

/* 0x8009D1C8  The boss is dead.  Players take no more damage and the boss
 * counts as defeated.  Every player in play or in a continue (state 1, 10,
 * 11) gets the passport stamp of the level; in levels 0x27 and 0x28 the
 * player's Skorne / Garm kill count (+0x1E0 / +0x1E2) goes up and the player is
 * entered as a hero.  Below level 0x26 the boss key (effects "BOSSKEY" with
 * "BOSSKEY2" spinning at 30) appears at the boss node position plus the
 * record's offset +0x208, with its sound.  Finally every health meter blit is
 * hidden. */
void BossDefeated(void)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x78);
    float *pos = GPTR(float, frame + 0x18);
    gaddr boss, node;
    int32_t i, k;

    I32(G_WORLD_CE9C) = 1;
    I32(G_BOSS_DEFEATED) = 1;
    for (i = 0; i < 4; i++) {
        gaddr p = player_rec(i);
        int32_t st = I32(p + BH_PL_STATE);
        if (st != 1 && st != 10 && st != 11)
            continue;
        gdl_call_i4(FN_PASSPORT_STAMP, p, LevelBit((int32_t)W32(G_LEVEL_MODE)), 0, 0);
        if (I32(G_LEVEL_STATE) == 0x27) {
            GVAR(uint16_t, p + PLR_HS_SKORNE) = (uint16_t)(GVAR(uint16_t, p + PLR_HS_SKORNE) + 1);
            HiscoreHeroAdd(i);
        }
        if (I32(G_LEVEL_STATE) == 0x28) {
            GVAR(uint16_t, p + PLR_HS_GARM) = (uint16_t)(GVAR(uint16_t, p + PLR_HS_GARM) + 1);
            HiscoreHeroAdd(i);
        }
    }
    boss = W32(G_BOSS_FIGHT);
    {
        float ox = F32(boss + 0x208), oy = F32(boss + 0x20C), oz = F32(boss + 0x210);
        pos[0] = ox;
        pos[1] = oy;
        pos[2] = oz;
        node = W32(boss);
        pos[0] = gfp_add(F32(node + 0xB4), ox, 0x8009D2D4u);
        node = W32(boss);
        pos[1] = gfp_add(F32(node + 0xB8), oy, 0x8009D2E4u);
        node = W32(boss);
        pos[2] = gfp_add(F32(node + 0xBC), oz, 0x8009D2F8u);
    }
    if (I32(G_LEVEL_STATE) < 0x26) {
        int32_t key = EffectAddCustom(W32(G_ITEMS_TREE_LEVEL), 0x80132F8Cu /* "BOSSKEY" */, 0, 0);
        int32_t spin = EffectAddCustom(W32(G_ITEMS_TREE_LEVEL), 0x80132F94u /* "BOSSKEY2" */, 0, 0);
        int32_t id = EffectStart((uint32_t)key, frame + 0x18, 0.0f, 0x40, 0x80);
        I32(G_BOSS_KEY_FX) = id;
        EffectSetSpin(id, spin, 0, fbits(0x41F00000u) /* 30 */);
        gdl_call_i4(FN_BOSS_KEY_SOUND, frame + 0x18, 0, 0, 0);
    }
    for (i = 0; i < 3; i++)
        for (k = 0; k < 2; k++) {
            gaddr b = W32(meter_blit(G_HM_BG, i, k));
            if (b != 0)
                GPTR(MBBlit, b)->hidden = 1;
            b = W32(meter_blit(G_HM_FG, i, k));
            if (b != 0)
                GPTR(MBBlit, b)->hidden = 1;
        }
    gdl_guest_frame_release();
}

/* 0x8009D410  A boss fight begins: creatures of the level give rewards; the
 * first time since the camera update cleared G_CAMERA_CF20 the boss
 * (critter + 8) is added to the tracked camera objects.  With `ambience`
 * the ambience priority and mode words are set to 1. */
void BossFightStart(gaddr critter, int32_t ambience)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    I32(G_BOSS_FOLLOW) = 1;
    if (I32(G_CAMERA_CF20) == 0) {
        I32(G_CAMERA_CF20) = 1;
        CameraTrackAdd(critter + 8u);
    }
    if (ambience != 0) {
        I32(G_AMBIENT_PRIO) = 1;
        I32(G_AMBIENT_MODE) = 1;
    }
    gdl_guest_frame_release();
}

/* ======================================================================== */
/* health meters                                                             */
/* ======================================================================== */

/* 0x8009D470  No health meters; the next one starts at x = 0. */
void HealthMetersReset(void)
{
    I32(G_HM_COUNT) = 0;
    I32(G_HM_X) = 0;
    I32(G_HM_NEXT_X) = 0;
}

/* MBAddBlitByName (0x800ADA2C) through the bridge.  Returns the blit. */
static gaddr meter_blit_add(gaddr name, int32_t x)
{
    gdl_guest_regs r = { { name, (uint32_t)x, 0x17Fu } };

    gdl_guest_call(0x800ADA2Cu, &r);
    return r.v0;
}

/* 0x8009D48C  Adds a health meter of `segments` segments (blits 256 wide,
 * at y 383) for a creature named `name` and returns its index, or -1 (and a
 * debug message) when three are in use.  With `with_background` the meter
 * takes the next free x (the following one starts `width` further) and gets
 * the background blits "<name>_METER_BG<n>" ("METER_BG<n>" for an empty
 * name); the foreground blits "<name>_METER_FG<n>" are always added, at the x
 * of the last meter that had a background.  Both kinds get transparency
 * 0x70.  Shown and full health start at `health`.  Segments beyond two
 * overwrite the next meter's blits (the tables hold two per meter). */
int32_t HealthMeterAdd(gaddr name, int32_t segments, int32_t width, int32_t pad_a, int32_t pad_b,
                       int32_t with_background, float health)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x68);
    gaddr buf = frame + 0x18;
    int32_t meter = I32(G_HM_COUNT), i;
    if (meter >= 3) {
        gdl_call_i4(FN_DEBUG_PRINTF, 0x80132FA0u /* "Too many health meters: %d" */, (uint32_t)meter, 0, 0);
        gdl_guest_frame_release();
        return -1;
    }
    I32(G_HM_COUNT) = meter + 1;
    if (with_background != 0) {
        int32_t x = I32(G_HM_NEXT_X);
        I32(G_HM_X) = x;
        I32(G_HM_NEXT_X) = x + width;
        for (i = 0; i < segments; i++) {
            gdl_guest_regs r = { { buf, 0x80132FBCu /* "%s%sMETER_BG%d" */, name,
                                   GVAR(int8_t, name) != 0 ? 0x80132FCCu /* "_" */ : 0x80132FD0u /* "" */ } };
            gaddr blit;
            r.stack[0] = (uint32_t)(i + 1);
            r.stack_words = 1;
            gdl_guest_call(FN_BH_SPRINTF, &r);
            blit = meter_blit_add(buf, I32(G_HM_X) + (i << 8));
            W32(meter_blit(G_HM_BG, meter, i)) = blit;
            GPTR(MBBlit, blit)->transparency = 0x70;
        }
    }
    for (i = 0; i < segments; i++) {
        gdl_guest_regs r = { { buf, 0x80132FD4u /* "%s%sMETER_FG%d" */, name,
                               GVAR(int8_t, name) != 0 ? 0x80132FCCu /* "_" */ : 0x80132FD0u /* "" */ } };
        gaddr blit;
        r.stack[0] = (uint32_t)(i + 1);
        r.stack_words = 1;
        gdl_guest_call(FN_BH_SPRINTF, &r);
        blit = meter_blit_add(buf, I32(G_HM_X) + (i << 8));
        W32(meter_blit(G_HM_FG, meter, i)) = blit;
        GPTR(MBBlit, blit)->transparency = 0x70;
    }
    I32(G_HM_SEGMENTS + (uint32_t)meter * 4u) = segments;
    /* SWXC1 $f20 (`health`, the stack argument) at 0x8009D65C and 0x8009D668 (MIPS IV: fs in bits 15:11).
     * Until 2026-11-26 the port, like MAME 0.289's mips3 interpreter, stored $f0 in both. */
    F32(G_HM_MAX + (uint32_t)meter * 4u) = health;
    F32(G_HM_SHOWN + (uint32_t)meter * 4u) = health;
    I32(G_HM_PAD_A + (uint32_t)meter * 4u) = pad_a;
    I32(G_HM_PAD_B + (uint32_t)meter * 4u) = pad_b;
    gdl_guest_frame_release();
    return meter;
}

/* 0x8009D6C8  Per frame: the shown health of `meter` moves towards `health`
 * (negative counts as 0) by 3 per video field, without passing it.  The
 * foreground width follows shown / full: a two-segment meter fills segment 1
 * (texels pad_a..256) for the first half and segment 2 (0..256 - pad_b) for
 * the second (width -1 = whole texture when segment 1 is full); a
 * one-segment meter uses 256 - pad_a - pad_b texels.  The texture extent
 * +0x20 is the width / 256.  The background blits are tinted red (0xFF8080FF)
 * while the boss record's +0x280 is positive, white otherwise.  Nothing but
 * the shown health changes when a needed foreground blit is missing. */
void HealthMeterUpdate(int32_t meter, float health)
{
    gaddr shown = G_HM_SHOWN + (uint32_t)meter * 4u;
    float cur = F32(shown);
    float target = health;
    int32_t pad_a, pad_b, i;

    if (!(0.0f <= health))
        target = 0.0f;
    if (target < cur) {
        float v = cur - (float)(I32(G_FIELDS_THIS_FRAME) * 3);
        F32(shown) = v;
        if (v < target)
            F32(shown) = target;
    } else if (cur < target) {
        float v = cur + (float)(I32(G_FIELDS_THIS_FRAME) * 3);
        F32(shown) = v;
        if (target < v)
            F32(shown) = target;
    }
    pad_a = I32(G_HM_PAD_A + (uint32_t)meter * 4u);
    pad_b = I32(G_HM_PAD_B + (uint32_t)meter * 4u);
    if (I32(G_HM_SEGMENTS + (uint32_t)meter * 4u) == 2) {
        gaddr fg = meter_blit(G_HM_FG, meter, 0);
        float half, rest;
        int32_t w1 = -1, w2 = 0;
        MBBlit *b;
        if (W32(fg) == 0 || W32(fg + 4) == 0)
            return;
        half = F32(G_HM_SHOWN + (uint32_t)meter * 4u) / F32(G_HM_MAX + (uint32_t)meter * 4u);
        half = half + half;
        if (!(1.0f <= half))
            w1 = (int32_t)(half * (float)(0x100 - pad_a) + (float)pad_a);
        rest = half - 1.0f;
        if (!(rest <= 0.0f))
            w2 = (int32_t)(rest * (float)(0x100 - pad_b));
        GPTR(MBBlit, W32(fg))->width = (int16_t)w1;
        b = GPTR(MBBlit, W32(fg));
        b->tex_rect[3] = w1 >= 0 ? (float)w1 * F_1_256 : 1.0f;
        GPTR(MBBlit, W32(fg + 4))->width = (int16_t)w2;
        GPTR(MBBlit, W32(fg + 4))->tex_rect[3] = (float)w2 * F_1_256;
    } else {
        gaddr fg = meter_blit(G_HM_FG, meter, 0);
        float ratio;
        int32_t w = 0;
        if (W32(fg) == 0)
            return;
        ratio = F32(G_HM_SHOWN + (uint32_t)meter * 4u) / F32(G_HM_MAX + (uint32_t)meter * 4u);
        if (!(ratio <= 0.0f))
            w = (int32_t)(ratio * (float)(0x100 - (pad_a + pad_b)));
        GPTR(MBBlit, W32(fg))->width = (int16_t)w;
        GPTR(MBBlit, W32(fg))->tex_rect[3] = (float)w * F_1_256;
    }
    if (I32(G_HM_SEGMENTS + (uint32_t)meter * 4u) <= 0)
        return;
    {
        gaddr boss = W32(G_BOSS_FIGHT);
        for (i = 0; i < I32(G_HM_SEGMENTS + (uint32_t)meter * 4u); i++) {
            gaddr b = W32(meter_blit(G_HM_BG, meter, i));
            if (b == 0)
                continue;
            GPTR(MBBlit, b)->colour[0] = GVAR(int16_t, boss + 0x280) <= 0 ? 0xFFFFFFFFu : 0xFF8080FFu;
        }
    }
}

/* ======================================================================== */
/* boss loot                                                                 */
/* ======================================================================== */

/* 0x8009D9D4  Adds an item (ItemAddByName with the identity orientation at
 * `pos`) to the boss loot with `velocity` and returns its loot index, or -1
 * when the 32 entries are used or the item could not be made (the entry
 * then keeps 0).  Type 1 items get +0xC8 = c8, +0xC4 = c4, +0xCC = cc. */
int32_t BossLootAdd(int32_t type, int32_t subtype, gaddr name, int32_t c8, int32_t c4, float cc,
                    const float *pos, const float *velocity)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x60);
    float *m = GPTR(float, frame + 0x10);
    gaddr entry, item;
    int32_t n;

    if (I32(G_BOSS_LOOT_COUNT) >= 0x20) {
        gdl_guest_frame_release();
        return -1;
    }
    MatCopy3x4(GPTR(float, G_MB_IDENTITY_MATRIX), m);
    m[9] = pos[0];
    m[10] = pos[1];
    m[11] = pos[2];
    item = ItemAddByName(type, subtype, name, frame + 0x10);
    entry = G_BOSS_LOOT + (uint32_t)I32(G_BOSS_LOOT_COUNT) * BOSS_LOOT_STRIDE;
    W32(entry) = item;
    if (item == 0) {
        gdl_guest_frame_release();
        return -1;
    }
    F32(entry + 4) = velocity[0];
    F32(entry + 8) = velocity[1];
    F32(entry + 12) = velocity[2];
    if (type == 1) {
        I32(W32(entry) + 0xC8) = c8;
        I32(W32(entry) + 0xC4) = c4;
        F32(W32(entry) + 0xCC) = cc;
    }
    n = I32(G_BOSS_LOOT_COUNT);
    I32(G_BOSS_LOOT_COUNT) = n + 1;
    gdl_guest_frame_release();
    return n;
}

/* 0x8009DAF4  Per frame: moves every boss loot item by its velocity.  An
 * item whose +0xAC has 0x100 (taken) leaves the list.  Falling items that
 * come within 0.1 of one above the floor (CollFloorHeight) land there and
 * bounce with 0.4 of their speed (below 0.1: they stop); others fall with
 * gravity 32.  The horizontal speed loses dt / 2 of itself per frame (4 dt
 * on a bounce) and stops below that.  The item's node follows its matrix. */
void BossLootUpdate(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gdl_guest_frame(0x50);
    int32_t i;
    saved_width sw; /* s5..s7 / fp come back sign-extended once CollFloorHeight (it saves them) ran */
    saved_width_begin(&sw, 0x40E00000u);

    for (i = 0; i < I32(G_BOSS_LOOT_COUNT); i++) {
        gaddr e = G_BOSS_LOOT + (uint32_t)i * BOSS_LOOT_STRIDE;
        gaddr item = W32(e);
        float *vel = GPTR(float, e + 4);
        float dt, y, damp, above = 10.0f;

        if (item == 0)
            continue;
        if (GVAR(uint16_t, item + 0xAC) & 0x100) {
            W32(e) = 0;
            continue;
        }
        dt = F32(G_DT);
        F32(item + 0x2C) = vel[0] * dt + F32(item + 0x2C);
        F32(item + 0x30) = vel[1] * dt + F32(item + 0x30);
        y = F32(item + 0x30);
        F32(item + 0x34) = vel[2] * dt + F32(item + 0x34);
        damp = dt * 0.5f;
        if (vel[1] <= 0.0f) {
            float floor = CollFloorHeight(item + 0x2C, F32(G_FLOOR_DEFAULT_Y), 1.0f, 0) + 1.0f;
            saved_width_sext(&sw, 0x40E00000u);
            above = y - floor;
            if (above < F_0_1) {
                float vy = -vel[1] * F_0_4;
                vel[1] = vy;
                if (vy < F_0_1)
                    vel[1] = 0.0f;
                damp = F32(G_DT) * 4.0f;
                F32(item + 0x30) = floor;
            }
        }
        if (F_0_1 <= above)
            vel[1] = -(F32(G_DT) * 32.0f - vel[1]);
        if (damp < vel[0] || vel[0] < -damp)
            vel[0] = -(damp * vel[0] - vel[0]);
        else
            vel[0] = 0.0f;
        if (damp < vel[2] || vel[2] < -damp)
            vel[2] = -(damp * vel[2] - vel[2]);
        else
            vel[2] = 0.0f;
        WorldAttachToNode(W32(e) + 4u);
    }
    saved_width_end(&sw);
    gdl_guest_frame_release();
}

/* 0x8009DD08  The loot of a dead boss: a 5 s effect at `pos`, then, with
 * players in the game, silver coins (3 per player; none in level 0x27) and
 * gold coins (2 per player, 5 in level 0x27) thrown in a fan of +-spread
 * radians around `velocity`.  Each coin draws three random factors (0.8..1
 * silver, 0.75..0.9 gold) for the velocity; a silver coin then takes the
 * rotated unscaled `velocity` (the factors are lost, original quirk), a gold
 * coin the rotated scaled one.  Level 0x26 throws the four boss icons
 * instead of coins. */
void BossLootDrop(gaddr pos, gaddr velocity, float spread)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x78);
    float *vel = GPTR(float, frame + 0x20);
    const float *v = GPTR(float, velocity);
    int32_t n, players, i;
    float step, angle, r;

    {
        int32_t fx = EffectStart(0, pos, fbits(0x40A00000u) /* 5 */, 0x22, 0);
        EffectSetParams(fx, fbits(0x447A0000u) /* 1000 */, 0, fbits(0x447A0000u), 0.0f, 0);
    }
    if (I32(G_LEVEL_STATE) == 0x26) {
        BossIconsDrop(pos, velocity, spread);
        gdl_guest_frame_release();
        return;
    }
    players = I32(G_PLAYERS_IN_GAME_N);
    if (players == 0) {
        gdl_guest_frame_release();
        return;
    }
    n = I32(G_LEVEL_STATE) == 0x27 ? 0 : players * 3;
    if (n != 0) {
        step = (spread + spread) / (float)n;
        angle = step * 0.5f + -spread;
        for (i = 0; i < n; i++) {
            r = RandFloat(F_0_2);
            vel[0] = v[0] * (r + F_0_8);
            r = RandFloat(F_0_2);
            vel[1] = v[1] * (r + F_0_8);
            r = RandFloat(F_0_2);
            vel[2] = v[2] * (r + F_0_8);
            VecRotateY(v, vel, angle);
            angle = angle + step;
            BossLootAdd(1, 1, 0x80132FE4u /* "COIN_SILVER" */, 100, 0, 0.0f, GPTR(float, pos), vel);
        }
    }
    n = I32(G_LEVEL_STATE) == 0x27 ? I32(G_PLAYERS_IN_GAME_N) * 5 : I32(G_PLAYERS_IN_GAME_N) * 2;
    if (n != 0) {
        step = (spread + spread) / (float)n;
        angle = step * 0.5f + -spread;
        for (i = 0; i < n; i++) {
            r = RandFloat(F_0_15);
            vel[0] = v[0] * (r + 0.75f);
            r = RandFloat(F_0_15);
            vel[1] = v[1] * (r + 0.75f);
            r = RandFloat(F_0_15);
            vel[2] = v[2] * (r + 0.75f);
            VecRotateY(vel, vel, angle);
            angle = angle + step;
            BossLootAdd(1, 1, 0x80132FF0u /* "COIN_GOLD" */, 500, 0, 0.0f, GPTR(float, pos), vel);
        }
    }
    gdl_guest_frame_release();
}

/* 0x8009DFE8  The four boss icons (table G_BOSS_ICONS: BOSSGNTR, BOSSMASK,
 * BOSSHORN, BOSSGNTL) thrown from `pos` in a fan of +-spread around
 * `velocity`, as type 1 / subtype 9 items with the table's values. */
void BossIconsDrop(gaddr pos, gaddr velocity, float spread)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x58);
    float *vel = GPTR(float, frame + 0x20);
    float step = (spread + spread) * 0.25f;
    float angle = step * 0.5f + -spread;
    gaddr e = G_BOSS_ICONS;
    int32_t i;

    for (i = 0; i < 4; i++) {
        VecRotateY(GPTR(float, velocity), vel, angle);
        angle = angle + step;
        BossLootAdd(1, 9, e, I32(e + 0x10), I32(e + 0x14), F32(e + 0x18), GPTR(float, pos), vel);
        e += 0x1C;
    }
    gdl_guest_frame_release();
}

/* ======================================================================== */
/* boss camera helpers                                                       */
/* ======================================================================== */

/* 0x8009E0C4  Moves `value` towards `target` with a speed *speed that
 * changes by at most accel * dt per frame and stays within [min_speed,
 * max_speed]; returns value + speed * dt.  With `wrap` the difference is
 * taken modulo 2 pi into (-pi, pi].  With rest > 0, speed and difference
 * both below rest * max_speed * dt stop the motion.  A difference reachable
 * this frame is taken exactly (speed = difference / dt); otherwise the speed
 * brakes towards 0 when |difference| / |speed| <= |speed| / accel and
 * accelerates towards the target else. */
float BossCamApproach(float value, float target, float *speed, float min_speed, float max_speed,
                      float accel, int32_t wrap, float rest)
{
    /* Every FP instruction reports at its address (gdl_guest_fp_ops.h): a NaN, an overflow or a zero speed in the
     * |difference| / |speed| test traps where the original does.  The operations are in the original's order. */
    float diff = gfp_sub(target, value, 0x8009E0C8u);
    float dv = gfp_mul(accel, F32(G_DT), 0x8009E0E8u);
    float v, adiff, aspeed, near, reach, brake;

    if (wrap != 0) {
        if (gfp_lt(F_PI, diff, 0x8009E0F8u))
            diff = gfp_sub(diff, F_2PI, 0x8009E114u);
        else if (gfp_le(diff, F_M_PI, 0x8009E124u))
            diff = gfp_add(diff, F_2PI, 0x8009E13Cu);
    }
    v = *speed;
    near = gfp_mul(rest, max_speed, 0x8009E150u);
    adiff = __builtin_fabsf(diff);
    aspeed = __builtin_fabsf(v);
    if (gfp_lt(0.0f, rest, 0x8009E15Cu)) {
        near = gfp_mul(near, F32(G_DT), 0x8009E164u);
        if (!gfp_lt(aspeed, near, 0x8009E168u))
            reach = gfp_add(aspeed, dv, 0x8009E170u);
        else if (!gfp_lt(adiff, near, 0x8009E174u))
            reach = gfp_add(aspeed, dv, 0x8009E17Cu);
        else {
            v = 0.0f;               /* both below rest * max_speed * dt: stop */
            goto store;
        }
    } else {
        near = gfp_mul(near, F32(G_DT), 0x8009E164u); /* the branch delay slot: computed, not used */
        reach = gfp_add(aspeed, dv, 0x8009E188u);
    }
    if (gfp_lt(adiff, gfp_mul(reach, F32(G_DT), 0x8009E194u), 0x8009E198u)) {
        v = gfp_mul(diff, F32(G_INV_DT), 0x8009E1ACu); /* reachable this frame */
        goto store;
    }
    brake = gfp_div(aspeed, accel, 0x8009E1B0u);       /* |speed| / accel is divided first */
    if (gfp_le(gfp_div(adiff, aspeed, 0x8009E1B4u), brake, 0x8009E1B8u)) {
        if (gfp_lt(0.0f, v, 0x8009E1C8u)) {
            v = gfp_sub(v, dv, 0x8009E1D4u);
            if (!gfp_le(0.0f, v, 0x8009E1D8u))
                v = 0.0f;
        } else {
            v = gfp_add(v, dv, 0x8009E1D0u);
            if (!gfp_le(v, 0.0f, 0x8009E1E4u))
                v = 0.0f;
        }
    } else if (gfp_lt(0.0f, diff, 0x8009E1F4u))
        v = gfp_add(v, dv, 0x8009E200u);
    else
        v = gfp_sub(v, dv, 0x8009E1FCu);
    if (gfp_lt(v, min_speed, 0x8009E208u))
        v = min_speed;
    else if (!gfp_le(v, max_speed, 0x8009E218u))
        v = max_speed;
store:
    *speed = v;
    return gfp_madd(v, F32(G_DT), value, 0x8009E234u);
}

/* 0x8009E238  BossCamApproach with the speed limited to [-max_speed,
 * max_speed]. */
float BossCamApproachSym(float value, float target, float *speed, float max_speed, float accel,
                         int32_t wrap, float rest)
{
    return BossCamApproach(value, target, speed, -max_speed, max_speed, accel, wrap, rest);
}

/* 0x8009E278  Boss camera reset: the screen-edge limiter on, the first
 * 0xBC bytes of the game camera record (its camera-to-world matrix first)
 * zeroed, the two scale words at 1. */
void BossCamBlockReset(void)
{
    gdl_guest_frame(0x18);
    W32(G_BOSS_CAM_ACTIVE) = 0;
    OsMemset(GPTR(void, G_GAME_CAMERA_MATRIX), 0, 0xBC);
    F32(G_BOSS_CAM_CEB8) = 1.0f;
    F32(G_BOSS_CAM_CF18) = 1.0f;
    gdl_guest_frame_release();
}

/* 0x8009E2C0  Chooses the transmitter (type 0 entries of the table) the boss
 * camera uses for `pos` and returns its address, 0 when there are none.
 * The nearest one other than the current choice (ApproxLength2D in x/z)
 * replaces the current one only when it is no farther than 2/3 of the
 * current distance; with no current choice it is taken (none at all gives
 * index -1 and the address before the table). */
gaddr BossCamPickTransmitter(const float *pos)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    float best_d = 0.0f;
    int32_t best = -1, i, cur;

    if (I32(G_TRANSMITTER_COUNT) <= 0)
        return 0;
    for (i = 0; i < I32(G_TRANSMITTER_COUNT); i++) {
        gaddr t = BOSS_TRANSMITTER_TABLE + (uint32_t)i * 0x1Cu;
        float d;
        if (GVAR(int16_t, t) != 0)
            continue;
        if (i == I32(G_BOSS_CAM_TRANSMITTER))
            continue;
        d = ApproxLength2D(pos[0] - F32(t + 4), pos[2] - F32(t + 0xC));
        if (best < 0) {
            best_d = d;
            best = i;
        } else if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    cur = I32(G_BOSS_CAM_TRANSMITTER);
    if (cur < 0)
        I32(G_BOSS_CAM_TRANSMITTER) = best;
    else {
        gaddr t = BOSS_TRANSMITTER_TABLE + (uint32_t)cur * 0x1Cu;
        float d = ApproxLength2D(pos[0] - F32(t + 4), pos[2] - F32(t + 0xC)) * F_0_667;
        if (best_d <= d)
            I32(G_BOSS_CAM_TRANSMITTER) = best;
    }
    return BOSS_TRANSMITTER_TABLE + (uint32_t)I32(G_BOSS_CAM_TRANSMITTER) * 0x1Cu;
}

/* 0x8009E440  (no caller)  Sum over the players in play of (player
 * position - pos) into `out`; returns their number.  The position is +0xBC
 * while the player's +0x8FE has 0x20, +0x34 otherwise. */
float PlayersOffsetSum(float *out, const float *pos)
{
    float count = 0.0f;
    int32_t i;

    out[0] = 0.0f;
    out[1] = 0.0f;
    out[2] = 0.0f;
    for (i = 0; i < 4; i++) {
        gaddr p = player_rec(i);
        const float *pp;
        float dx, dy, dz;
        if (I32(p + BH_PL_STATE) != 1)
            continue;
        pp = GPTR(float, p + ((GVAR(uint16_t, p + BH_PL_FLAGS_8FE) & 0x20) ? BH_PL_POS_ALT : BH_PL_POS));
        dx = pp[0] - pos[0];
        dy = pp[1] - pos[1];
        dz = pp[2] - pos[2];
        out[0] = dx + out[0];
        out[1] = dy + out[1];
        out[2] = dz + out[2];
        count = count + 1.0f;
    }
    return count;
}

/* 0x8009E53C  (no list entry, no caller)  Moves `out` towards the boss
 * record's position +0x40 seen from `pos`: with lag <= 0 it is set to
 * (boss - pos), otherwise out = out * (lag / (lag + 1)) + (boss - pos) /
 * (lag + 1), the lag fraction computed as ((lag + 1) - 1) * (1 / (lag + 1)). */
void BossCamBlendTarget(float *out, const float *pos, float lag)
{
    gaddr boss = W32(G_BOSS_FIGHT);
    float dx = F32(boss + 0x40) - pos[0];
    float dy = F32(boss + 0x44) - pos[1];
    float dz = F32(boss + 0x48) - pos[2];

    if (lag <= 0.0f) {
        out[0] = dx;
        out[1] = dy;
        out[2] = dz;
    } else {
        float n = lag + 1.0f;
        float inv = 1.0f / n;
        float keep = (n - 1.0f) * inv;
        float x = out[0] * keep, y = out[1] * keep, z = out[2] * keep;
        out[0] = x;
        out[1] = y;
        out[2] = z;
        out[0] = dx * inv + x;
        out[1] = dy * inv + y;
        out[2] = dz * inv + out[2];
    }
}

/* 0x8009E614  The players in play (position as in PlayersOffsetSum): with
 * box == 0 `out` is their mean position, otherwise the centre of their
 * bounding box; returns 1 / their number.  With none `out` is
 * G_LOCATOR7_POS_A and the result 0.  `min` / `max` (if given) receive the
 * box (+-1e20 when it was not computed). */
float PlayersBounds(float *out, float *min, float *max, int32_t box)
{
    float lo[3] = { F_1E20, F_1E20, F_1E20 }, hi[3] = { F_M1E20, F_M1E20, F_M1E20 };
    float count = 0.0f, inv;
    int32_t i, k;

    out[0] = 0.0f;
    out[1] = 0.0f;
    out[2] = 0.0f;
    for (i = 0; i < 4; i++) {
        gaddr p = player_rec(i);
        const float *pp;
        if (I32(p + BH_PL_STATE) != 1)
            continue;
        pp = GPTR(float, p + ((GVAR(uint16_t, p + BH_PL_FLAGS_8FE) & 0x20) ? BH_PL_POS_ALT : BH_PL_POS));
        if (box == 0) {
            out[0] = pp[0] + out[0];
            out[1] = pp[1] + out[1];
            out[2] = pp[2] + out[2];
        } else
            for (k = 0; k < 3; k++) {
                lo[k] = pp[k] <= lo[k] ? pp[k] : lo[k];
                hi[k] = hi[k] <= pp[k] ? pp[k] : hi[k];
            }
        count = count + 1.0f;
    }
    if (count == 0.0f) {
        out[0] = F32(G_LOCATOR7_POS_A);
        out[1] = F32(G_LOCATOR7_POS_A + 4);
        out[2] = F32(G_LOCATOR7_POS_A + 8);
        inv = 0.0f;
    } else {
        inv = 1.0f / count;
        if (box == 0) {
            float x = out[0] * inv, y = out[1] * inv, z = out[2] * inv;
            out[0] = x;
            out[1] = y;
            out[2] = z;
        } else
            for (k = 0; k < 3; k++)
                out[k] = (lo[k] + hi[k]) * 0.5f;
    }
    if (min != 0) {
        min[0] = lo[0];
        min[1] = lo[1];
        min[2] = lo[2];
    }
    if (max != 0) {
        max[0] = hi[0];
        max[1] = hi[1];
        max[2] = hi[2];
    }
    return inv;
}
