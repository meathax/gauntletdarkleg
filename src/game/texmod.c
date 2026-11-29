/* Module texmod (0x8006F17C .. 0x800711BC): texture modifiers, the action sequence
 * table of an animation tree and the player / creature action animation state
 * machines.  See texmod.h. */
#include "gdl_fp.h"
#include "game/texmod.h"
#include "game/effects.h"   /* EffectsKillAttached, EffectSetParent */
#include "engine/mb_tree.h" /* MBNodeSetFlags, MBNodeClearFlags */
#include "engine/mb_core.h" /* MBTextureRecord* */
#include "engine/mb_assets.h"
#include "libc/gdl_libc.h"

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
#define F_3PI_4   fbits(0x4016CBE5u) /* 2.3561945 */
#define F_M3PI_4  fbits(0xC016CBE5u)
#define F_PI_3    fbits(0x3F860A92u) /* 1.0471976 */
#define F_MPI_3   fbits(0xBF860A92u)
#define F_BLEND_READY fbits(0x3D8888B5u) /* 0.0667: blend into READY */
#define F_0_1     fbits(0x3DCCCCCDu)
#define F_0_4     fbits(0x3ECCCCCDu)
#define F_1_3     fbits(0x3FA66666u)

#define W32(a) GVAR(uint32_t, a)
#define I32(a) GVAR(int32_t, a)
#define F32(a) GVAR(float, a)
#define U16(a) GVAR(uint16_t, a)
#define I16(a) GVAR(int16_t, a)
/* sequence word of action `a` in the {seq, frames} table of a player / a creature; the action can be any
 * word from memory, so the address wraps in 32 bits as on the original (sll + addu) */
#define PSEQ(a) I32(p + PA_SEQS + (uint32_t)(a) * 8u)
#define CSEQ(a) I32(cr + CA_SEQS + (uint32_t)(a) * 8u)
#define ACTION_NAME(a) W32(G_ACTION_NAMES + (uint32_t)(a) * 4u)

/* a word the original stores in its own frame at sp + off (stack argument of the next call) */
static inline void stack_word(gaddr frame, uint32_t off, uint32_t v) { GVAR(uint32_t, frame + off) = v; }

static void debug_printf(gaddr fmt, uint32_t a1, uint32_t a2)
{
    gdl_call_i4(FN_TM_DEBUG_PRINTF, fmt, a1, a2, 0);
}

/* ======================================================================== */
/* texture modifiers                                                         */
/* ======================================================================== */

/* 0x8006F17C  Make the free-running texture animations of a loaded animation file
 * live for texture set `model`.  For each entry: the replaced texture is looked up by
 * name (tex_target < 0) or is the stored index in set `model`; none found: report it
 * and mark the entry dead (-1).  Then by tex_base:
 *   >= 0   a texture cycle: an index without set takes `model`; the first texture of
 *          the cycle is copied over the replaced one;
 *   -1     a fixed replacement: the source texture (second name) is found quietly,
 *          copied over the replaced one and kept as tex_base;
 *   -2/-3  a scroll of a free-running entry (owner -1): the texture gets a UV scroll
 *          slot (once per texture: flag 0x20 and the slot in MBTexture +0x1A), reset to
 *          scale 1 and offset 0; at most 20 slots;
 *   other  nothing. */
static void body_TexmodAddScroll(gaddr frame, gaddr file, int32_t model)
{
    const AnimFile *f = GPTR(AnimFile, file);
    int32_t i;

    if (file == 0 || !(f->tex_anim_count > 0))
        return;
    for (i = 0; i < f->tex_anim_count; i++) {
        gaddr ea = f->tex_anims + (uint32_t)i * 0x58u;
        AnimTexAnim *e = GPTR(AnimTexAnim, ea);
        int32_t tex, base;

        if (e->tex_target < 0) {
            stack_word(frame, 0x10, 1);
            tex = MBOX_FindTexture(ea + TA_NAME, 0, model, model, 1);
        } else {
            tex = (int32_t)(((uint32_t)e->tex_target & 0xFFFFu) | ((uint32_t)model << 16));
        }
        if (tex == 0) {
            debug_printf(STR_TEXMOD_NO_TEX, ea + TA_NAME, ea + TA_SRC_NAME);
            e->tex_target = -1;
            continue;
        }
        base = e->tex_base;
        e->tex_target = tex;
        if (base >= 0) {
            if (((uint32_t)base & 0xFFFF0000u) == 0)
                U16(ea + 0x4A) = (uint16_t)model; /* upper half of tex_base: the texture set */
            /* tex_base is read again after that store */
            MBTextureRecordSet(tex, GPTR(MBTexture, MBTextureRecord(e->tex_base)));
        } else if (base == -1) {
            int32_t src = MBOX_FindTextureQuiet(ea + TA_SRC_NAME, 0);
            MBTextureRecordCopy(src, tex);
            e->tex_base = src;
        } else if ((uint32_t)(base + 3) < 2u && e->owner == -1) {
            gaddr ra = MBTextureRecord(tex);
            MBTexture *rec = GPTR(MBTexture, ra);
            int32_t n;

            if (rec->flags & 0x20) {
                e->slot = (int16_t)rec->uv_anim_slot;
                continue;
            }
            n = I32(G_TEXMOD_SCROLL_COUNT);
            if (!(n < TEXMOD_SCROLL_MAX)) {
                debug_printf(STR_TEXMOD_MAX_SCROLL, (uint32_t)n, 0);
                continue;
            }
            I32(G_TEXMOD_SCROLL_COUNT) = n + 1;
            rec->uv_anim_slot = (uint16_t)n;
            rec->flags |= 0x20;
            {
                gaddr s = G_UV_SCROLL_SLOTS + (uint32_t)n * 16u;
                W32(s + 4) = 0;
                W32(s + 0xC) = 0;
                F32(s + 0) = 1.0f;
                F32(s + 8) = 1.0f;
            }
            e->slot = (int16_t)n;
        }
    }
}
void TexmodAddScroll(gaddr file, int32_t model)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    body_TexmodAddScroll(frame, file, model);
    gdl_guest_frame_release();
}

/* 0x8006F384  Texture animation of a file by name (first 32 characters): returns its
 * tex_base (the scroll kind or texture), 0 when there is none; *out (if given)
 * receives the entry or 0.  The entry is stored before tex_base is read. */
static int32_t body_TexmodFind(gaddr file, gaddr name, gaddr out)
{
    if (file != 0) {
        const AnimFile *f = GPTR(AnimFile, file);
        int32_t i;
        for (i = 0; i < f->tex_anim_count; i++) {
            gaddr ea = f->tex_anims + (uint32_t)i * 0x58u;
            if (gdl_strncmp(GPTR(const char, ea + TA_NAME), GPTR(const char, name), 0x20) == 0) {
                if (out != 0)
                    W32(out) = ea;
                return GPTR(AnimTexAnim, ea)->tex_base;
            }
        }
    }
    if (out != 0)
        W32(out) = 0;
    return 0;
}
int32_t TexmodFind(gaddr file, gaddr name, gaddr out)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gdl_guest_frame(0x30);
    int32_t r = body_TexmodFind(file, name, out);
    gdl_guest_frame_release();
    return r;
}

/* 0x8006F438  Start a special texture cycle: texture `name` of set `model` shows, one
 * after the other, the `count` textures from `src_name` of set `src_model` on, changing
 * every `period` game ticks.  Takes the first free slot (tex_target < 0) or appends one
 * (at most 5: reported, -1).  Returns the slot.  The first lookup is stored before the
 * second is made. */
static int32_t body_TexmodAddSpecial(gaddr frame, int32_t model, gaddr name, int32_t src_model, gaddr src_name,
                                     int32_t count, int32_t period)
{
    int32_t n = I32(G_TEXMOD_SPECIAL_COUNT), i = 0;
    AnimTexAnim *e;

    if (n > 0) {
        for (i = 0; i < n; i++)
            if (GPTR(AnimTexAnim, G_TEXMOD_SPECIALS + (uint32_t)i * 0x58u)->tex_target < 0)
                break;
    }
    if (!(n > 0) || !(i < I32(G_TEXMOD_SPECIAL_COUNT))) {
        n = I32(G_TEXMOD_SPECIAL_COUNT);
        if (!(n < TEXMOD_SPECIAL_MAX)) {
            debug_printf(STR_TEXMOD_MAX_SPECIAL, (uint32_t)n, 0);
            return -1;
        }
        i = n;
        I32(G_TEXMOD_SPECIAL_COUNT) = n + 1;
    }
    e = GPTR(AnimTexAnim, G_TEXMOD_SPECIALS + (uint32_t)i * 0x58u);
    stack_word(frame, 0x10, 1);
    e->tex_target = MBOX_FindTexture(name, 0, model, model, 1);
    stack_word(frame, 0x10, 1);
    e->tex_base = MBOX_FindTexture(src_name, 0, src_model, src_model, 1);
    e->first_frame = 0;
    e->count = (int16_t)count;
    e->current = 0;
    e->step = period;
    return i;
}
int32_t TexmodAddSpecial(int32_t model, gaddr name, int32_t src_model, gaddr src_name, int32_t count, int32_t period)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x30);
    int32_t r = body_TexmodAddSpecial(frame, model, name, src_model, src_name, count, period);
    gdl_guest_frame_release();
    return r;
}

/* 0x8006F574  Free special texmod slot `slot` (PlayerUnload); out-of-range slots are ignored. */
void TexmodSpecialFree(int32_t slot)
{
    if (slot >= 0 && slot < I32(G_TEXMOD_SPECIAL_COUNT))
        GPTR(AnimTexAnim, G_TEXMOD_SPECIALS + (uint32_t)slot * 0x58u)->tex_target = -1;
}

/* 0x8006F5B8  Per frame: every special texmod whose period divides the game tick (or
 * whose period is not positive) shows its next texture (when the slot is in use) and
 * steps its counter, wrapping at count. */
static void body_TexmodSpecialsTick(void)
{
    int32_t i;

    for (i = 0; i < I32(G_TEXMOD_SPECIAL_COUNT); i++) {
        AnimTexAnim *e = GPTR(AnimTexAnim, G_TEXMOD_SPECIALS + (uint32_t)i * 0x58u);
        int32_t tex, src;

        if (e->step > 0 && W32(G_GAME_TICK) % (uint32_t)e->step != 0)
            continue;
        src = e->tex_base + e->current;
        tex = e->tex_target;
        if (tex >= 0)
            MBTextureRecordSet(tex, GPTR(MBTexture, MBTextureRecord(src)));
        e->current = e->current + 1;
        if (!(e->current < e->count))
            e->current = 0;
    }
}
void TexmodSpecialsTick(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    body_TexmodSpecialsTick();
    gdl_guest_frame_release();
}

/* 0x8006F694  Request creature action `action`: attacks (0x0C..0x14, 0x18..0x1A) are
 * not requested while the creature rests (CA_REST > 0); otherwise the request replaces
 * the pending one only when its priority (G_CREATURE_ACTION_PRIO) is higher. */
void EnemyActionRequest(gaddr creature, uint32_t action)
{
    if (action - 0x0Cu < 9u && I32(creature + CA_REST) > 0)
        return;
    if (action - 0x18u < 3u && I32(creature + CA_REST) > 0)
        return;
    if (I32(G_CREATURE_ACTION_PRIO + W32(creature + CA_ACTION_NEXT) * 4u) < I32(G_CREATURE_ACTION_PRIO + action * 4u))
        W32(creature + CA_ACTION_NEXT) = action;
}

/* 0x8006F700  Build the action table of an animation tree: for each name of the
 * null-terminated list `names`, the sequence index (-1 when there is no tree or no such
 * sequence) and the frame count of that sequence (0 for none).  The index is stored
 * before the sequence table is read. */
static void body_AnimSeqTableBuild(gaddr atree, gaddr out, gaddr names)
{
    if (W32(names) == 0)
        return;
    do {
        int32_t seq = -1;
        if (atree != 0)
            seq = AtreeFindSeq(GPTR(Atree, atree), GPTR(const char, W32(names)));
        I32(out) = seq;
        if (seq >= 0)
            I32(out + 4) = GPTR(AnimSeq, GPTR(Atree, atree)->anim.seqs + (uint32_t)seq * 0x30u)->frames;
        else
            I32(out + 4) = 0;
        names += 4;
        out += 8;
    } while (W32(names) != 0);
}
void AnimSeqTableBuild(gaddr atree, gaddr out, gaddr names)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    gdl_guest_frame(0x20);
    body_AnimSeqTableBuild(atree, out, names);
    gdl_guest_frame_release();
}

/* 0x8006F794  Class of a player action: 0 none, 1 defends and shove (1..8), 2 attack
 * start and the plain quick / slow attacks (0x17..0x1E), 3 directed quick attacks
 * (0x1F..0x2E), 4 step attacks (0x2F..0x37), 5 low attacks (0x38..0x3C), 6 throws
 * (0x4A..0x4F), 7 power attacks and other specials (0x3D..0x46, 0x50..0x5A), 8 combos
 * (0x47..0x49, 0x6F..0x7A). */
int32_t ActionClass(uint32_t action)
{
    if (action - 0x17u < 0x44u) {
        if (action < 0x1F) return 2;
        if (action < 0x2F) return 3;
        if (action < 0x38) return 4;
        if (action < 0x3D) return 5;
        if (action < 0x47) return 7;
        if (action < 0x4A) return 8;
        return action > 0x4F ? 7 : 6;
    }
    if (action - 0x6Fu < 0x0Cu)
        return 8;
    return action - 1u < 8u ? 1 : 0;
}

/* ======================================================================== */
/* player action animation                                                   */
/* ======================================================================== */

/* the attack chain: a new ATTSTART during a running attack queues the next step */
static void attack_chain(gaddr p, uint32_t next)
{
    if (next == ACT_ATTSTART) {
        if (I32(p + PA_ATTACKING) == 0)
            I32(p + PA_ATTACK_AGAIN) = 1;
    } else {
        I32(p + PA_ATTACKING) = 0;
    }
}

/* the directed variant of an attack by the angle to the target: behind on the right
 * (> 3pi/4) or the left (< -3pi/4), right (> pi/3), left (< -pi/3), else unchanged */
static uint32_t turn_attack(float angle, uint32_t act, uint32_t back_r, uint32_t back_l, uint32_t right, uint32_t left)
{
    if (F_3PI_4 < angle) return back_r;
    if (angle < F_M3PI_4) return back_l;
    if (F_PI_3 < angle) return right;
    if (!(F_MPI_3 <= angle)) return left;
    return act;
}

static void debug_line(int32_t line, gaddr fmt, uint32_t a3, const uint32_t *stack, uint32_t n)
{
    gdl_guest_regs r = { { 1, (uint32_t)line, fmt, a3 } };
    for (uint32_t k = 0; k < n; k++) r.stack[k] = stack[k];
    r.stack_words = n;
    gdl_guest_call(FN_TM_DEBUG_LINE, &r);
}

/* 0x8006F820  Per frame for a player: turn the requested action (PA_ACTION_NEXT) and the
 * running one (PA_ACTION) into the action shown and play its animation sequence.
 *
 * 1. Selection by the running action: most actions run to their end (their "R" recovery
 *    follows); the attack actions chain (ATTSTART -> quick 1/2/3 or slow, with the
 *    "again" flag of attack_chain), throws and shots go through their two phases, the
 *    walks and runs alternate their two steps.  Besides the action this sets the
 *    sequence mode (0 restart, 1 hold, 2 interrupt / blend, 3 restart from a fall), the
 *    loop flag (anim.looping) and, for some, a start frame.
 * 2. Adjustment of the chosen action: with the shield up (PA_FLAGS_F8 & 0x620000) READY
 *    and the walks show the shield animations; quick attacks and steps turn to the
 *    target (PA_TARGET_ANGLE); returning to READY blends.
 * 3. The sequence is played (AtreeUpdateEx); a missing power-attack sequence falls back
 *    to its alternative.  When it ends, the action's end events are posted
 *    (PA_ACT_EVENTS, PA_MOVE_EVENTS, PA_ANIM_FLAGS) and the next action becomes current.
 *    The speed and the movement factors of the running action are set every frame. */
static void body_PlayerActionAnimate(gaddr frame, gaddr p)
{
    Atree *at = GPTR(Atree, p + PA_ATREE);
    uint32_t next = W32(p + PA_ACTION_NEXT), cur = W32(p + PA_ACTION), act = next, sel, cls, cls_now, seq_act;
    int32_t mode, fall = 0, hold = 0, start = 0, done, seq;
    float blend = 0.0f, speed;

    cls = (uint32_t)ActionClass(next);
    sel = cur;
    if (!(next < 0x66)) /* a hit, fall or grab during a defend or an attack (classes 1..6) is taken as from READY */
        sel = (uint32_t)ActionClass(cur) - 1u > 5u ? cur : 0;
    mode = next - ACT_DEATHGRABS <= 2u ? 2 : 0;
    if (next - ACT_FALLDOWN < 0x12u) {
        mode = 2;
        fall = next == ACT_GRABBED ? 2 : 1;
    }

    /* ---- 1. selection by the running action ---- */
    switch (sel) {
    case ACT_READY: case ACT_SHIELD_READY:
        hold = 1;
        mode = 2;
        break;
    case 0x0F: case 0x10: case 0x63: /* PIVOTL, PIVOTR, INIT */
        mode = 2;
        break;
    case ACT_DEFEND1: case ACT_DEFEND2: case 4: case 5: case 6: case 7:
        mode = 2;
        if (next - 1u < 2u) {
            act = ACT_DEFEND2;
            hold = 1;
        } else if (next == sel) {
            hold = 1;
        } else if (next == ACT_READY) {
            act = ACT_DEFENDR;
        }
        break;
    case ACT_WALK1:
        if (!(next < ACT_ATTSTART) || cls != 0) mode = 2;
        if (next == ACT_WALK1) act = ACT_WALK2;
        break;
    case ACT_WALK2: /* (the original stores WALK1 again when it is requested) */
    case ACT_RUN2:  /* likewise RUN1 */
    case ACT_SHIELD_RUN:
        if (!(next < ACT_ATTSTART) || cls != 0) mode = 2;
        break;
    case ACT_RUN1:
        if (!(next < ACT_ATTSTART) || cls != 0) mode = 2;
        if (next == ACT_RUN1) act = ACT_RUN2;
        break;
    case ACT_SHOVE:
        hold = 1;
        if (!(next < ACT_ATTSTART)) mode = 2;
        break;
    case ACT_ATTSTART:
        if (next != ACT_ATTSTART)
            I32(p + PA_ATTACKING) = 0;
        if (!(cls < 6))
            goto start_at_frame;
        if (I32(p + PA_ATTACKING) != 0) {
            act = ACT_ATTSLOW1;
        } else {
            act = ACT_ATTQUICK1;
            if (!(at->anim.frame < 2.0f)) mode = 2;
        }
        break;
    case ACT_ATTSLOW1:
        attack_chain(p, next);
        if (!(cls < 7)) mode = 2;
        else if (cls != 3) act = ACT_ATTSLOW1R;
        break;
    case ACT_ATTSLOW1R:
        attack_chain(p, next);
        if (!(cls < 7) || cls == 1) mode = 2;
        break;
    case ACT_ATTQUICK1: case ACT_ATTQUICK2: case ACT_ATTQUICK3:
        attack_chain(p, next);
        if (!(cls < 7)) {
            mode = 2;
            break;
        }
        if (cls == 3)
            break;
        if (I32(p + PA_ATTACK_AGAIN) != 0 && I32(p + PA_ATTACKING) == 0)
            act = cur == ACT_ATTQUICK2 ? ACT_ATTQUICK3 : ACT_ATTQUICK2;
        else
            act = cur == ACT_ATTQUICK2 ? ACT_ATTQUICK2R : ACT_ATTQUICK3R;
        break;
    case ACT_ATTQUICK2R: case ACT_ATTQUICK3R:
        attack_chain(p, next);
        if (I32(p + PA_ATTACK_AGAIN) != 0 && I32(p + PA_ATTACKING) == 0 && at->anim.frame <= 2.0f) {
            act = cur == ACT_ATTQUICK2R ? ACT_ATTQUICK3 : ACT_ATTQUICK2;
            mode = 2;
        }
        if (!(cls < 7) || cls == 1) mode = 2;
        break;
    case 0x1F: if (!(cls < 7)) mode = 2; else act = 0x21; break;
    case 0x20: if (!(cls < 7)) mode = 2; else act = 0x22; break;
    case 0x23: if (!(cls < 7)) mode = 2; else act = 0x25; break;
    case 0x24: if (!(cls < 7)) mode = 2; else act = 0x26; break;
    case 0x27: if (!(cls < 7)) mode = 2; else act = 0x29; break;
    case 0x28: if (!(cls < 7)) mode = 2; else act = 0x2A; break;
    case 0x2B: if (!(cls < 7)) mode = 2; else act = 0x2D; break;
    case 0x2C: if (!(cls < 7)) mode = 2; else act = 0x2E; break;
    case 0x21: case 0x22: case 0x25: case 0x26: case 0x29: case 0x2A: case 0x2D: case 0x2E:
    case ACT_ATTSTEP2R: case ACT_ATTSTEP3R: case 0x34: case 0x35: case 0x36: case 0x37:
    case ACT_THROW1R: case ACT_THROW2R:
        if (!(cls < 7) || cls == 1) mode = 2;
        break;
    case ACT_ATTSTEP1: case ACT_ATTSTEP2: case ACT_ATTSTEP3:
        attack_chain(p, next);
        if (!(cls < 7)) {
            mode = 2;
            break;
        }
        if (next == ACT_ATTSTEP1)
            act = cur == ACT_ATTSTEP2 ? ACT_ATTSTEP3 : ACT_ATTSTEP2;
        else
            act = cur == ACT_ATTSTEP2 ? ACT_ATTSTEP2R : ACT_ATTSTEP3R;
        break;
    case ACT_ATTPWRALOW: if (!(1 < fall)) mode = 0; act = ACT_ATTPWRALOWR; break;
    case ACT_ATTPWRACLOSE: if (!(1 < fall)) mode = 0; act = ACT_ATTPWRACLOSER; break;
    case ACT_ATTPWRAMED: if (!(1 < fall)) mode = 0; act = ACT_ATTPWRAMEDR; break;
    case ACT_ATTPWRATHROW: if (!(1 < fall)) mode = 0; act = ACT_ATTPWRATHROWR; break;
    case ACT_COMBOACT1:
        mode = 1;
        if (PSEQ(ACT_COMBOACT2) >= 0) act = ACT_COMBOACT2;
        else if (PSEQ(ACT_COMBOACT3) >= 0) act = ACT_COMBOACT3;
        else if (!(1 < fall)) mode = 0;
        break;
    case ACT_ATTPWRB: case ACT_ATTPWRC: case ACT_COMBOACT3: case 0x6F: case 0x71: case 0x72: case 0x73:
    case 0x74: case 0x75: case 0x77: case 0x78: case 0x79: case 0x7A:
        if (!(1 < fall)) mode = 0;
        break;
    case ACT_COMBOACT2: case 0x70: case ACT_COMBODWF2: /* middle combo steps: on to the next if it exists */
        hold = 1;
        if (next == sel) {
            mode = 0;
            break;
        }
        if (PSEQ(sel + 1) >= 0)
            act = sel + 1;
        mode = 2;
        break;
    case ACT_ATTPWRALOWR: case ACT_ATTPWRACLOSER: case ACT_ATTPWRAMEDR: case ACT_ATTPWRATHROWR:
        if (fall == 0) mode = 0;
        break;
    case ACT_ATTLOW1: case ACT_ATTLOW2:
        if (!(cls < 7)) {
            mode = 2;
            break;
        }
        if (next != ACT_ATTLOW1)
            act = ACT_ATTLOWR;
        else
            act = cur == ACT_ATTLOW1 ? ACT_ATTLOW2 : ACT_ATTLOW1;
        break;
    case ACT_ATTLOWR:
        if (!(cls < 7) || cls == 1) {
            mode = 2;
            break;
        }
        if (next != ACT_ATTLOW1) {
            mode = 1;
            break;
        }
        act = PSEQ(ACT_ATTLOW2) > -1 ? ACT_ATTLOW2 : next;
        break;
    case ACT_ATTLOWK:
        if (!(cls < 7)) mode = 2;
        else act = ACT_ATTLOWKR;
        break;
    case ACT_ATTLOWKR:
        mode = !(cls < 7) || cls == 1 ? 2 : 1;
        break;
    case ACT_THROW1S: case ACT_THROW2S:
        if (!(cls < 2) && cls != 6)
            goto start_at_frame;
        if (next == ACT_MAGICS || next == ACT_THROWPOTIONS) {
            mode = 2;
            break;
        }
        if (next != ACT_THROW1S && 2.0f <= at->anim.frame)
            mode = 2;
        act = cur == ACT_THROW1S ? ACT_THROW1 : ACT_THROW2;
        break;
    case ACT_THROW1: case ACT_THROW2:
        if (!(cls < 7)) {
            mode = 2;
            break;
        }
        act = cur == ACT_THROW1 ? ACT_THROW1R : ACT_THROW2R;
        break;
    case ACT_SSHOT1: case ACT_SSHOT2:
        if (next == ACT_SSHOT1) {
            act = ACT_SSHOT2;
            hold = 1;
        } else {
            act = ACT_SSHOTR;
        }
        break;
    case ACT_ATTBREATHE: if (fall == 0) mode = 0; act = ACT_ATTBREATHER; break;
    case ACT_ATTCHOP: if (fall == 0) mode = 0; act = ACT_ATTCHOPR; break;
    case ACT_ATTFIREL: if (fall == 0) mode = 0; act = ACT_ATTFIRELR; break;
    case ACT_ATTFIRER: if (fall == 0) mode = 0; act = ACT_ATTFIRERR; break;
    case ACT_MAGICS: act = ACT_MAGICR; break;
    case ACT_THROWPOTIONS: act = ACT_THROWPOTIONR; break;
    case ACT_STUN2:
        hold = 1;
        if (next == ACT_READY) {
            mode = 0;
        } else {
            mode = 2;
            if (at->anim.frame < 10.0f && at->anim.status == 0)
                mode = 0;
        }
        break;
    case ACT_VICTORY:
        if (fall == 0) mode = 0;
        hold = 1;
        break;
    case 0x11: case 0x12: /* PUSH, PUSHED */
        if (next != ACT_READY) {
            mode = 2;
            hold = 1;
        }
        break;
    case ACT_START:
        mode = 0;
        break;
    case ACT_DEATH: case ACT_GETUP: case ACT_GETUP2:
        mode = 0;
        if (act == cur) act = ACT_READY;
        break;
    case ACT_DEATHGRABS: case ACT_DEATHGRAB:
        if (next == ACT_DEATHGRABS) {
            act = ACT_DEATHGRAB;
            hold = 1;
        } else {
            act = ACT_DEATHGRABR;
        }
        break;
    case ACT_HITREACT:
        mode = act < 0x69 ? 2 : 3;
        if (next == ACT_READY) mode = 0;
        break;
    case ACT_WEBREACT:
        hold = 1;
        if (next != ACT_READY) mode = 2;
        break;
    case ACT_STUN1: case ACT_HITREACT2: case ACT_HITREACT3:
        mode = act < 0x6A ? 0 : 3;
        if (act == cur) act = ACT_READY;
        break;
    case ACT_PICK:
        if (act == cur) act = ACT_READY;
        break;
    case ACT_FALLDOWN: case ACT_FLYUP:
        mode = 0;
        if (next != sel) {
            act = ACT_GETUP;
            mode = 1;
        }
        break;
    case ACT_FALLFRNT:
        mode = 0;
        if (next != ACT_FALLFRNT) {
            act = ACT_GETUP2;
            mode = 1;
        }
        break;
    case ACT_GRABBED:
        mode = 2;
        hold = 1;
        break;
    default:
        break;
    start_at_frame: /* keep the attack going from the current frame */
        start = (int32_t)(at->anim.frame + 0.5f);
        mode = 2;
        break;
    }

    /* ---- 2. adjustment of the chosen action ---- */
    switch (act < 0x4B ? act : 0xFFu) {
    case ACT_READY:
        if (W32(p + PA_FLAGS_F8) & 0x620000u) act = ACT_SHIELD_READY;
        if (cur != ACT_READY && !(cur - 0x3Du < 0x3Eu) && cur != ACT_HITREACT && cur != ACT_HITREACT2 && cur != ACT_HITREACT3)
            blend = F_BLEND_READY;
        break;
    case ACT_WALK1: case ACT_WALK2: case ACT_RUN1: case ACT_RUN2:
        if (W32(p + PA_FLAGS_F8) & 0x620000u) {
            act = ACT_SHIELD_RUN;
            if (cur == ACT_SHIELD_RUN) mode = 0;
            hold = 1;
        }
        break;
    case ACT_ATTSTART: case ACT_ATTSLOW1: case ACT_ATTQUICK1: case ACT_ATTQUICK3:
        act = turn_attack(F32(p + PA_TARGET_ANGLE), act, ACT_ATTQ2180, ACT_ATTQ2180L, ACT_ATTQ3RIGHT, ACT_ATTQ3LEFT);
        break;
    case ACT_ATTQUICK2:
        act = turn_attack(F32(p + PA_TARGET_ANGLE), act, ACT_ATTQ3180, ACT_ATTQ3180L, ACT_ATTQ2RIGHT, ACT_ATTQ2LEFT);
        break;
    case ACT_THROW1S:
        if (cur == ACT_WALK1 || cur == ACT_RUN1) act = ACT_THROW2S;
        break;
    case ACT_ATTSTEP1:
        if (cur == ACT_WALK2 || cur == ACT_RUN2) act = ACT_ATTWALK2;
        else if (cur == ACT_ATTQUICK1 || cur == ACT_ATTQUICK3) act = ACT_ATTQ3TOSTEP1;
        act = turn_attack(F32(p + PA_TARGET_ANGLE), act, ACT_ATTQ2180, ACT_ATTQ2180L, ACT_ATTQ3RIGHT, ACT_ATTQ3LEFT);
        break;
    case ACT_ATTSTEP3:
        act = turn_attack(F32(p + PA_TARGET_ANGLE), act, ACT_ATTQ2180, ACT_ATTQ2180L, ACT_ATTQ3RIGHT, ACT_ATTQ3LEFT);
        break;
    case ACT_ATTSTEP2:
        act = turn_attack(F32(p + PA_TARGET_ANGLE), act, ACT_ATTQ3180, ACT_ATTQ3180L, ACT_ATTQ2RIGHT, ACT_ATTQ2LEFT);
        break;
    default:
        break;
    }

    /* ---- 3. play the sequence ---- */
    seq_act = act;
    if (act == ACT_ATTPWRALOW) {
        seq_act = PSEQ(ACT_ATTPWRALOW) > -1 ? act : ACT_ATTPWRACLOSE;
    } else if (act < 0x3E) {
        if (act < 4 && act != ACT_READY && (W32(p + PA_FLAGS_F8) & 0x620000u))
            seq_act = ACT_SHIELD_READY; /* defends with the shield up */
    } else if (act == ACT_ATTPWRALOWR) {
        seq_act = PSEQ(ACT_ATTPWRALOWR) > -1 ? act : ACT_ATTPWRACLOSER;
    }
    at->anim.looping = (int16_t)hold;
    seq = PSEQ(seq_act);
    if (!(seq > -1)) seq = 0;
    if ((U16(p + PA_ANIM_FLAGS) & 0xD0u) != 0 || !(cls < 7) || cls == 1)
        at->anim.speed = 1.0f;
    stack_word(frame, 0x10, (uint32_t)mode);
    stack_word(frame, 0x14, 1);
    done = AtreeUpdateEx(p + PA_ATREE, seq, start, blend, mode, 1);
    cls_now = (uint32_t)ActionClass(done != 0 ? act : cur);
    I32(p + PA_ACTION_CLASS) = (int32_t)cls_now;
    if (act - ACT_COMBOACT1 < 3u || act - 0x6Fu < 0x0Cu)
        speed = 1.0f;
    else if ((W32(p + PA_FLAGS_860) & 0x8000u) && !(act < 0x69))
        speed = 2.0f;
    else if ((W32(p + PA_FLAGS_F4) & 0x20000000u) && cls_now == 6)
        speed = 0.5f;
    else if (W32(p + PA_FLAGS_FC) & 0x10000u)
        speed = 0.75f;
    else
        speed = 1.0f;
    at->anim.speed = speed;

    if (done != 0) {
        /* end events of the action that finished */
        I32(p + PA_ATTACK_AGAIN) = 0;
        F32(p + PA_ACTION_TIME) = -1.0f;
        switch (cur) {
        case ACT_ATTQUICK1: case ACT_ATTQUICK2: case ACT_ATTQUICK3: case ACT_ATTQ3RIGHT: case ACT_ATTQ2RIGHT:
        case ACT_ATTQ3LEFT: case ACT_ATTQ2LEFT: case ACT_ATTQ2180: case ACT_ATTQ3180: case ACT_ATTQ2180L:
        case ACT_ATTQ3180L: case ACT_ATTLOW1: case ACT_ATTLOW2:
            W32(p + PA_ACT_EVENTS) |= 2;
            break;
        case ACT_ATTSLOW1: case ACT_ATTSTEP1: case ACT_ATTSTEP2: case ACT_ATTSTEP3: case ACT_ATTQ3TOSTEP1:
        case ACT_ATTWALK2:
            W32(p + PA_ACT_EVENTS) |= 4;
            break;
        case ACT_ATTLOWK:
            W32(p + PA_ACT_EVENTS) |= 8;
            break;
        case ACT_ATTPWRACLOSE: case ACT_ATTPWRAMED:
            if (I32(p + PA_KIND) == 6)
                break;
            /* fall through */
        case ACT_ATTPWRALOW:
            W32(p + PA_ACT_EVENTS) |= 0x10;
            break;
        case ACT_ATTPWRATHROW:
            if (I32(p + PA_KIND) != 6 || !(I32(p + PA_THROWS) < 2))
                W32(p + PA_ACT_EVENTS) |= 0x1000;
            break;
        case ACT_THROW1: case ACT_THROW2:
            W32(p + PA_ACT_EVENTS) |= 0x100;
            break;
        case ACT_ATTPWRATHROWR: case ACT_THROW1R: case ACT_THROW2R: {
            gaddr node = W32(p + PA_WEAPON_NODE);
            if (node != 0 && I32(p + PA_KIND) != 2 && I32(p + PA_KIND) != 3)
                MBNodeClearFlags(node, 2, 0);
            break;
        }
        case ACT_SSHOT1: case ACT_SSHOT2:
            if (act - ACT_SSHOT2 < 2u)
                W32(p + PA_ACT_EVENTS) |= 0x800;
            break;
        case ACT_ATTFIREL:
            if (act == ACT_ATTFIRELR)
                W32(p + PA_ACT_EVENTS) |= 0x2000;
            break;
        case ACT_ATTFIRER:
            if (act == ACT_ATTFIRERR)
                W32(p + PA_ACT_EVENTS) |= 0x4000;
            break;
        case ACT_SHOVE: case ACT_WALK1: case ACT_RUN1: case ACT_SHIELD_RUN:
            U16(p + PA_MOVE_EVENTS) |= 1;
            break;
        case ACT_WALK2: case ACT_RUN2:
            U16(p + PA_MOVE_EVENTS) |= 2;
            break;
        default:
            break;
        }
        /* state of the action that starts */
        U16(p + PA_ANIM_FLAGS) &= 0xF8FDu;
        switch (act) {
        case ACT_ATTSTART: case ACT_ATTSLOW1: case ACT_ATTQUICK1: case ACT_ATTQUICK2: case ACT_ATTQUICK3:
        case ACT_ATTQ3RIGHT: case ACT_ATTQ2RIGHT: case ACT_ATTQ3LEFT: case ACT_ATTQ2LEFT: case ACT_ATTQ2180:
        case ACT_ATTQ3180: case ACT_ATTQ2180L: case ACT_ATTQ3180L: case ACT_ATTSTEP1: case ACT_ATTSTEP2:
        case ACT_ATTSTEP3: case ACT_ATTQ3TOSTEP1: case ACT_ATTWALK2: case ACT_ATTLOW1: case ACT_ATTLOW2:
        case ACT_ATTLOWK:
            I32(p + PA_ATTACKING) = 1;
            W32(p + PA_ACT_EVENTS) |= 1;
            break;
        case ACT_ATTSLOW1R: case ACT_ATTQUICK2R: case ACT_ATTQUICK3R: case 0x21: case 0x22: case 0x25: case 0x26:
        case 0x29: case 0x2A: case 0x2D: case 0x2E: case ACT_ATTSTEP2R: case ACT_ATTSTEP3R: case 0x35: case 0x37:
        case ACT_ATTLOWR: case ACT_ATTLOWKR:
            break; /* recoveries keep the chain */
        case ACT_THROW1R: case ACT_THROW2R: {
            gaddr node = W32(p + PA_WEAPON_NODE);
            if (node == 0 || I32(p + PA_KIND) == 2 || I32(p + PA_KIND) == 3) {
                I32(p + PA_ATTACKING) = 0;
                break;
            }
            MBNodeSetFlags(node, 2, 0);
            I32(p + PA_ATTACKING) = 0;
            break;
        }
        case ACT_THROW1S: case ACT_THROW2S: case ACT_SSHOT1: case ACT_SSHOT2:
            I32(p + PA_ATTACKING) = 0;
            W32(p + PA_ACT_EVENTS) |= 1;
            break;
        case ACT_ATTPWRATHROWR: {
            gaddr node = W32(p + PA_WEAPON_NODE);
            if (node != 0 && I32(p + PA_KIND) != 2 && I32(p + PA_KIND) != 3)
                MBNodeSetFlags(node, 2, 0);
            break;
        }
        case ACT_MAGICS:
            I32(p + PA_ATTACKING) = 0;
            W32(p + PA_ACT_EVENTS) |= 0x10000u | 0x20000u;
            break;
        case ACT_THROWPOTIONS: I32(p + PA_ATTACKING) = 0; W32(p + PA_ACT_EVENTS) |= 0x10000u; break;
        case ACT_THROWPOTIONR: I32(p + PA_ATTACKING) = 0; W32(p + PA_ACT_EVENTS) |= 0x40000u; break;
        case ACT_ATTBREATHE: I32(p + PA_ATTACKING) = 0; W32(p + PA_ACT_EVENTS) |= 0x1000000u; break;
        case ACT_ATTCHOPR: I32(p + PA_ATTACKING) = 0; W32(p + PA_ACT_EVENTS) |= 0x2000000u; break;
        case ACT_VICTORY:
            U16(p + PA_ANIM_FLAGS) |= 0x800;
            /* fall through */
        case ACT_DEATH: case ACT_FALLDOWN: case ACT_GETUP: case ACT_FALLFRNT: case ACT_GETUP2: case ACT_FLYUP:
            I32(p + PA_ATTACKING) = 0;
            U16(p + PA_ANIM_FLAGS) |= 2;
            break;
        case ACT_DEFEND1:
            U16(p + PA_ANIM_FLAGS) |= 0x100;
            break;
        case ACT_DEFEND2: case 4: case 5: case 6: case 7:
            U16(p + PA_ANIM_FLAGS) |= 0x200;
            break;
        case ACT_SHOVE:
            U16(p + PA_ANIM_FLAGS) |= 0x400;
            break;
        default:
            I32(p + PA_ATTACKING) = 0;
            break;
        }
    }

    /* movement factors of the running action */
    F32(p + PA_CAN_STEER) = 1.0f;
    if (cur - ACT_ATTSTART < 0x44u) {
        F32(p + PA_CAN_ACT) = 1.0f;
        if (!(cur < ACT_THROW1S)) {
            F32(p + PA_MOVE_SCALE) = cur - ACT_THROW1S < 2u ? 0.5f : 0.0f;
            F32(p + PA_TURN_SCALE) = 0.25f;
        } else if (!(cur < ACT_COMBOACT1)) {
            F32(p + PA_MOVE_SCALE) = 0.0f;
            F32(p + PA_TURN_SCALE) = 0.0f;
            F32(p + PA_CAN_STEER) = 0.0f;
        } else if (!(cur < ACT_ATTPWRC)) {
            if (I32(p + PA_KIND) == 4 || I32(p + PA_KIND) == 6) {
                F32(p + PA_TURN_SCALE) = 0.0f;
                F32(p + PA_MOVE_SCALE) = 0.0f;
            } else {
                F32(p + PA_TURN_SCALE) = 0.25f;
                F32(p + PA_MOVE_SCALE) = F_0_1;
            }
            F32(p + PA_CAN_STEER) = 0.0f;
        } else if (!(cur < ACT_ATTPWRB)) {
            F32(p + PA_CAN_STEER) = 0.0f;
            F32(p + PA_MOVE_SCALE) = F_0_1;
            F32(p + PA_TURN_SCALE) = 0.25f;
        } else if (!(cur < ACT_ATTPWRALOW)) {
            F32(p + PA_TURN_SCALE) = I32(p + PA_KIND) == 7 ? 0.0f : 0.25f;
            F32(p + PA_CAN_STEER) = 0.0f;
            F32(p + PA_MOVE_SCALE) = F_0_1;
        } else if (!(cur < ACT_ATTSTEP1)) { /* steps and low attacks */
            F32(p + PA_MOVE_SCALE) = 0.5f;
            F32(p + PA_TURN_SCALE) = 0.25f;
        } else if (!(cur < ACT_ATTQ2180)) {
            F32(p + PA_MOVE_SCALE) = 0.25f;
            F32(p + PA_TURN_SCALE) = 0.5f;
        } else if (!(cur < ACT_ATTQ3RIGHT)) {
            F32(p + PA_MOVE_SCALE) = 0.25f;
            F32(p + PA_TURN_SCALE) = 0.25f;
        } else {
            F32(p + PA_TURN_SCALE) = 0.0f;
            F32(p + PA_MOVE_SCALE) = 0.25f;
        }
    } else if (cur == ACT_WEBREACT) {
        F32(p + PA_CAN_ACT) = 1.0f;
        F32(p + PA_MOVE_SCALE) = F_0_4;
        F32(p + PA_TURN_SCALE) = 0.5f;
    } else if (cur - ACT_RUN1 < 2u || cur == ACT_SHIELD_RUN) {
        F32(p + PA_CAN_ACT) = 1.0f;
        F32(p + PA_TURN_SCALE) = 1.0f;
        F32(p + PA_MOVE_SCALE) = F_1_3;
    } else if (cur == ACT_COMBODWF2) {
        F32(p + PA_CAN_ACT) = 1.0f;
        F32(p + PA_MOVE_SCALE) = 1.5f;
        F32(p + PA_TURN_SCALE) = 0.5f;
    } else if (cur == ACT_SHOVE) {
        F32(p + PA_CAN_ACT) = 1.0f;
        F32(p + PA_TURN_SCALE) = 0.0f;
        F32(p + PA_MOVE_SCALE) = 1.5f;
    } else if (cur - 1u < 7u) {
        F32(p + PA_CAN_ACT) = 1.0f;
        F32(p + PA_TURN_SCALE) = 0.0f;
        F32(p + PA_MOVE_SCALE) = 0.5f;
    } else {
        F32(p + PA_CAN_ACT) = cur == ACT_VICTORY || cur < ACT_MAGICS ? 1.0f : 0.0f;
        F32(p + PA_MOVE_SCALE) = 1.0f;
        F32(p + PA_TURN_SCALE) = 1.0f;
    }

    if ((W32(G_GAME_FLAGS_TM) & 0xAu) == 0xAu && I32(p) == 0) {
        uint32_t s1[5], s2[2];
        s1[0] = ACTION_NAME(act);
        s1[1] = ACTION_NAME(next);
        s1[2] = (uint32_t)mode;
        s1[3] = (uint32_t)hold;
        s1[4] = (uint32_t)done;
        debug_line(0x1C, STR_ACTION_LINE, ACTION_NAME(cur), s1, 5);
        s2[0] = gdl_fbits(at->anim.frame);
        s2[1] = (uint32_t)(int32_t)at->anim.frames;
        debug_line(0x1D, STR_ACTION_SEQ_LINE, at->anim.seqs + (uint32_t)(int32_t)at->anim.seq * 0x30u, s2, 2);
    }
    W32(p + PA_ACTION) = done != 0 ? act : cur;
}
void PlayerActionAnimate(gaddr player)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x58);
    body_PlayerActionAnimate(frame, player);
    gdl_guest_frame_release();
}

/* ======================================================================== */
/* creature action animation                                                 */
/* ======================================================================== */

/* 0x80070AF8  Per frame for a creature: choose the action shown from the requested one
 * (CA_ACTION_NEXT) and the running one (CA_ACTION), play its sequence (AtreeUpdate) and
 * return the running action, or the chosen one when the sequence has ended.  Requests
 * 0x1C and above interrupt any action.  An action without a sequence falls back to its
 * partner (3 <-> 4, 0x0E.. -> 0x0C, 8 / 0x0A / 0x1B -> 0, 0x19 -> 0x18) and finally to
 * sequence 0 of the table.  When an attack ends the creature posts CA_EVENTS, starts or
 * kills the effects of kind 0x18 (fire) and rests (120 or 60 fields at a low game pace). */
static uint32_t body_EnemyActionAnimate(gaddr cr)
{
    Atree *at = GPTR(Atree, cr + CA_ATREE);
    uint32_t next = W32(cr + CA_ACTION_NEXT), cur = W32(cr + CA_ACTION), act = next, sel, alt;
    int32_t kind = I32(cr), mode = 2, hold = 1, seq, done;
    int interrupt = next - 0x1Cu < 3u;

    sel = next < 0x1C ? cur : 0;
    switch (sel < 0x21 ? sel : 0x20) {
    case 0:
        if (kind == 0x1A) {
            mode = interrupt ? 2 : 0;
            hold = 0;
        }
        if (kind == 0x18) {
            mode = 2;
        } else if (next == 3 && CSEQ(9) >= 0) {
            act = 9;
            mode = 0;
        } else if (next == 4 && CSEQ(0xB) >= 0) {
            act = 0xB;
            mode = 0;
        } else if (next == 0xC || next == 0xE || next == 0x10) {
            mode = 0;
        }
        break;
    case 1:
        mode = 0;
        hold = 0;
        if (kind == 1 || kind == 4 || kind == 0xA || kind == 7)
            act = CSEQ(3) < 0 ? 4 : 3;
        break;
    case 2: case 0x1C: case 0x1E: case 0x1F:
        mode = 0;
        hold = 0;
        break;
    case 3: case 5: case 6: case 7:
        if (next == 0) {
            if (kind == 0x1A) {
                mode = 0;
                hold = 0;
            }
            if (CSEQ(8) >= 0) {
                act = 8;
                mode = 0;
            }
        }
        break;
    case 4:
        if (next == 0 && CSEQ(0xA) >= 0) {
            act = 0xA;
            mode = 0;
        }
        break;
    case 8: case 0xA:
        if (!interrupt) {
            mode = 0;
            hold = 0;
            act = 0;
        }
        break;
    case 9:
        if (!interrupt) {
            mode = 0;
            hold = 0;
            act = CSEQ(3) < 0 ? 4 : 3;
        }
        break;
    case 0xB:
        if (!interrupt) {
            mode = 0;
            hold = 0;
            act = CSEQ(4) < 0 ? 3 : 4;
        }
        break;
    case 0xC: case 0xE: case 0x10: case 0x12: case 0x14: case 0x16: /* the first half of a two-part attack */
        mode = 0;
        hold = 0;
        if (interrupt)
            mode = 2;
        else if (sel != 0x16)
            act = sel + 1;
        else if (next == 0x16)
            act = 0x17;
        break;
    case 0xD:
        mode = 0;
        hold = 0;
        if (interrupt)
            mode = 2;
        else if (next == 0xC)
            act = CSEQ(0xE) > -1 ? 0xE : next;
        break;
    case 0xF: case 0x17: /* (the original stores 0x0C / 0x16 again when that is requested) */
        mode = 0;
        hold = 0;
        if (interrupt)
            mode = 2;
        break;
    case 0x11: case 0x1B:
        hold = 0;
        if (sel == 0x1B)
            act = 0;
        mode = interrupt ? 2 : 0;
        break;
    case 0x13: case 0x15:
        if (next == 0 && !(I32(cr + CA_WORD_260) < 0))
            act = 0xC;
        break;
    case 0x18:
        if (CSEQ(0x18) < 0) {
            act = 0x19;
            cur = 0x19; /* the running action becomes 0x19 as well */
        }
        /* fall through */
    case 0x19:
        mode = 0;
        hold = 0;
        if (interrupt)
            mode = 2;
        else
            act = 0x1A;
        break;
    case 0x1A:
        mode = 0;
        hold = 0;
        if (interrupt)
            mode = 2;
        else if (next == 0x18)
            act = 0x19;
        else if (next == 0)
            act = 0x1B;
        break;
    case 0x1D:
        mode = 0;
        hold = 0;
        if (!(CSEQ(0x1F) < 0))
            act = 0x1F;
        break;
    default:
        break;
    }

    /* an action without a sequence takes its partner */
    alt = act;
    switch (act - 3u < 0x19u ? act : 0u) {
    case 0xE: case 0x10: case 0x12: case 0x14: alt = 0xC; goto partner;
    case 3: case 0xB: alt = 4; goto partner;
    case 4: case 9: alt = 3; goto partner;
    case 0x19: alt = 0x18; goto partner;
    case 8: case 0xA: case 0x1B: alt = 0;
    partner:
        if (!(CSEQ(act) > -1))
            act = alt;
        break;
    default:
        break;
    }

    seq = CSEQ(act);
    if (seq >= 0) {
        at->anim.looping = (int16_t)hold;
    } else {
        hold = 1;
        mode = 2;
        seq = CSEQ(0) < 0 ? 0 : CSEQ(0);
        at->anim.looping = (int16_t)hold;
    }
    done = AtreeUpdate(cr + CA_ATREE, seq, mode);
    if (done == 0)
        return cur;

    switch (cur < 0x1A ? cur : 0u) {
    case 0xC: case 0xE: case 0x12: case 0x14:
        if (act == 0xD || act == 0xF || act == 0x13 || act == 0x15)
            W32(cr + CA_EVENTS) |= 1;
        break;
    case 0x10:
        if (act == 0x11)
            W32(cr + CA_EVENTS) |= 2;
        break;
    case 0x16:
        if (act == 0x17)
            W32(cr + CA_EVENTS) |= 0x10;
        break;
    case 0x18: case 0x19:
        if (act == 0x1A)
            W32(cr + CA_EVENTS) |= 0x10;
        break;
    default:
        break;
    }

    switch (act) {
    case 0xC: case 0xE: case 0x10:
        if (kind == 0x18)
            EffectSetParent((int32_t)gdl_call_i4(FN_TM_CREATURE_FX, 0, act == 0x10 ? 1u : 0u, 0, 0), W32(cr + CA_NODE));
        break;
    case 0xD: case 0xF: case 0x11: case 0x1D:
        break;
    default:
        if (kind == 0x18)
            EffectsKillAttached(W32(cr + CA_NODE), 0, -1);
        break;
    }

    if (act - 0xCu < 9u) {
        int32_t row = I32(G_PACE_INDEX_TM);
        float pace = F32(G_PACE_SPEED_TM);
        if (pace < GPTR(const float, G_CR_REST_SLOW_A)[row])
            I32(cr + CA_REST) = 0x78;
        else if (pace < GPTR(const float, G_CR_REST_FAST_A)[row])
            I32(cr + CA_REST) = 0x3C;
    } else if (act - 0x18u < 3u) {
        int32_t row = I32(G_PACE_INDEX_TM);
        float pace = F32(G_PACE_SPEED_TM);
        if (pace < GPTR(const float, G_CR_REST_SLOW_B)[row])
            I32(cr + CA_REST) = 0x78;
        else if (pace < GPTR(const float, G_CR_REST_FAST_B)[row])
            I32(cr + CA_REST) = 0x3C;
    }
    return act;
}
uint32_t EnemyActionAnimate(gaddr creature)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gdl_guest_frame(0x28);
    uint32_t r = body_EnemyActionAnimate(creature);
    gdl_guest_frame_release();
    return r;
}
