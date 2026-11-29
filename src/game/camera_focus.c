/* Module "camera": choosing what a debug camera looks at.  Each camera record
 * keeps one cursor per kind of thing (players +0xD0, creatures +0xD4, objects
 * +0xD8, milestones +0xDC, lookouts +0xE0, transmitters +0xE4); the routines
 * below step a cursor to the next / previous usable entry and return the
 * address of that entry's node word (milestones and lookouts: the record),
 * 0 when there is none.  Their only caller is the debug
 * camera of module frame_misc (0x800607A0 ..).  See camera.h. */
#include <stdint.h>
#include "gdl_guest.h"
#include "gdl_fp.h"
#include "camera.h"

#define I32(a) GVAR(int32_t, a)
#define I16(a) GVAR(int16_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

static gaddr cam_rec(int32_t cam) { return G_GAME_CAMERAS + (uint32_t)cam * CAM_STRIDE; }
static gaddr player(int32_t i) { return G_PLAYERS + (uint32_t)i * PLAYER_STRIDE; }
static gaddr creature(int32_t i) { return G_CREATURES + (uint32_t)i * CREATURE_STRIDE; }
static gaddr object(int32_t i) { return U32(G_ITEMS) + (uint32_t)i * OBJECT_STRIDE; }

static int player_usable(gaddr p) { int32_t s = I32(p + PL_STATE); return s == 1 || s == 6; }
static int creature_usable(gaddr c) { int32_t s = I32(c + CR_STATE); return s == 1 || s == 8; }

/* 0x80058A58  The first usable thing: a creature in states 1 / 8, an object
 * in use (+0xAC not -1) with a node, a player in states 1 / 6, else the first
 * milestone (0 without milestones). */
gaddr CameraFocusFirst(void)
{
    for (int32_t i = 0; i < CREATURE_COUNT; i++)
        if (creature_usable(creature(i)))
            return creature(i) + CR_POS_PTR;
    int32_t n = I32(G_OBJECT_COUNT);
    for (int32_t i = 0; i < n; i++) {
        gaddr o = object(i);
        if (I16(o + OBJ_SLOT) != -1 && U32(o + CAM_OBJ_NODE) != 0)
            return o + CAM_OBJ_NODE;
    }
    for (int32_t i = 0; i < 4; i++)
        if (player_usable(player(i)))
            return player(i) + PL_POS_PTR;
    return 0 < I32(G_MILESTONE_COUNT) ? G_MILESTONES : 0;
}

/* 0x80058B38  From the player cursor on, the first player in states 1 / 6
 * (cursor left there); four tries, wrapping after player 3. */
gaddr CameraFocusPlayerNext(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t i = I32(c + CAM_CUR_PLAYER);
    for (int32_t k = 4; k > 0; k--) {
        if (player_usable(player(i))) {
            I32(c + CAM_CUR_PLAYER) = i;
            return player(i) + PL_POS_PTR;
        }
        i++;
        if (!(i < 4))
            i = 0;
    }
    return 0;
}

/* 0x80058BC4  As CameraFocusPlayerNext, stepping backward (player 0 wraps to 3). */
gaddr CameraFocusPlayerPrev(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t i = I32(c + CAM_CUR_PLAYER);
    for (int32_t k = 4; k > 0; k--) {
        if (player_usable(player(i))) {
            I32(c + CAM_CUR_PLAYER) = i;
            return player(i) + PL_POS_PTR;
        }
        i--;
        if (!(-1 < i))
            i = 3;
    }
    return 0;
}

/* 0x80058C58  From the creature cursor on, the first creature in states 1 / 8;
 * 25 tries, wrapping after creature 24. */
gaddr CameraFocusCreatureNext(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t i = I32(c + CAM_CUR_CREATURE);
    for (int32_t k = CREATURE_COUNT; k > 0; k--) {
        if (creature_usable(creature(i))) {
            I32(c + CAM_CUR_CREATURE) = i;
            return creature(i) + CR_POS_PTR;
        }
        i++;
        if (!(i < CREATURE_COUNT))
            i = 0;
    }
    return 0;
}

/* 0x80058CE0  As CameraFocusCreatureNext, stepping backward (0 wraps to 24). */
gaddr CameraFocusCreaturePrev(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t i = I32(c + CAM_CUR_CREATURE);
    for (int32_t k = CREATURE_COUNT; k > 0; k--) {
        if (creature_usable(creature(i))) {
            I32(c + CAM_CUR_CREATURE) = i;
            return creature(i) + CR_POS_PTR;
        }
        i--;
        if (!(-1 < i))
            i = CREATURE_COUNT - 1;
    }
    return 0;
}

/* an object the debug camera may look at: one with a node that is either of
 * definition type 3 with a positive slot word, or in use (slot not -1) */
static int object_usable(gaddr o)
{
    if (U32(o + CAM_OBJ_NODE) == 0)
        return 0;
    if (I32(U32(o + OBJ_DEF)) == 3 && 0 < I16(o + OBJ_SLOT))
        return 1;
    return I16(o + OBJ_SLOT) != -1;
}

/* 0x80058D70  From the object cursor on (0 when it is past the count), the
 * first usable object; one try per object, wrapping to 0. */
gaddr CameraFocusObjectNext(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t n = I32(G_OBJECT_COUNT);
    int32_t i = I32(c + CAM_CUR_OBJECT);
    if (!(i < n))
        i = 0;
    if (n <= 0)
        return 0;
    for (int32_t k = n; k > 0; k--) {
        gaddr o = object(i);
        if (object_usable(o)) {
            I32(c + CAM_CUR_OBJECT) = i;
            return o + CAM_OBJ_NODE;
        }
        i++;
        if (!(i < n))
            i = 0;
    }
    return 0;
}

/* 0x80058E28  As CameraFocusObjectNext, stepping backward (below 0 wraps to
 * the last object); the cursor is not brought into range first. */
gaddr CameraFocusObjectPrev(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t n = I32(G_OBJECT_COUNT);
    int32_t i = I32(c + CAM_CUR_OBJECT);
    if (n <= 0)
        return 0;
    for (int32_t k = n; k > 0; k--) {
        gaddr o = object(i);
        if (object_usable(o)) {
            I32(c + CAM_CUR_OBJECT) = i;
            return o + CAM_OBJ_NODE;
        }
        i--;
        if (i < 0)
            i = n - 1;
    }
    return 0;
}

/* 0x80058EDC  The milestone at the cursor (0 when it is past the count), or 0
 * without milestones. */
gaddr CameraFocusMilestoneNext(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t i = I32(c + CAM_CUR_MILESTONE);
    int32_t n = I32(G_MILESTONE_COUNT);
    if (!(i < n))
        i = 0;
    if (!(0 < n))
        return 0;
    I32(c + CAM_CUR_MILESTONE) = i;
    return G_MILESTONES + (uint32_t)i * MILESTONE_STRIDE;
}

/* 0x80058F34  The milestone at the cursor (the last one when it is below 0),
 * or 0 without milestones. */
gaddr CameraFocusMilestonePrev(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t i = I32(c + CAM_CUR_MILESTONE);
    int32_t n = I32(G_MILESTONE_COUNT);
    if (i < 0)
        i = n - 1;
    if (!(0 < n))
        return 0;
    I32(c + CAM_CUR_MILESTONE) = i;
    return G_MILESTONES + (uint32_t)i * MILESTONE_STRIDE;
}

/* 0x80058F8C  As CameraFocusMilestoneNext for the lookouts. */
gaddr CameraFocusLookoutNext(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t i = I32(c + CAM_CUR_LOOKOUT);
    int32_t n = I32(G_LOOKOUT_COUNT);
    if (!(i < n))
        i = 0;
    if (!(0 < n))
        return 0;
    I32(c + CAM_CUR_LOOKOUT) = i;
    return G_LOOKOUTS + (uint32_t)i * LOOKOUT_STRIDE;
}

/* 0x80058FEC  As CameraFocusMilestonePrev for the lookouts. */
gaddr CameraFocusLookoutPrev(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t i = I32(c + CAM_CUR_LOOKOUT);
    int32_t n = I32(G_LOOKOUT_COUNT);
    if (i < 0)
        i = n - 1;
    if (!(0 < n))
        return 0;
    I32(c + CAM_CUR_LOOKOUT) = i;
    return G_LOOKOUTS + (uint32_t)i * LOOKOUT_STRIDE;
}

/* the debug camera's two points (+0x11C, +0x128) both become the position of transmitter `t` */
static void transmitter_copy(gaddr c, gaddr t)
{
    F32(c + CAM_DBG_POINT_A) = F32(t + 4);
    F32(c + CAM_DBG_POINT_A + 4) = F32(t + 8);
    F32(c + CAM_DBG_POINT_A + 8) = F32(t + 0xC);
    F32(c + CAM_DBG_POINT_B) = F32(t + 4);
    F32(c + CAM_DBG_POINT_B + 4) = F32(t + 8);
    F32(c + CAM_DBG_POINT_B + 8) = F32(t + 0xC);
}

/* 0x8005904C  Walks once over all transmitters from the cursor (0 when it is
 * past the count) and copies the position of every one whose type equals
 * G_LOCATOR_DEBUG into the debug camera's two points, so the last such one
 * wins.  The cursor itself is never written back (original behaviour). */
void CameraFocusTransmitterNext(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t n = I32(G_TRANSMITTER_COUNT);
    int32_t i = I32(c + CAM_CUR_TRANSMITTER);
    if (!(i < n))
        i = 0;
    if (n <= 0)
        return;
    int32_t type = I32(G_LOCATOR_DEBUG);
    for (int32_t k = n; k > 0; k--) {
        gaddr t = G_TRANSMITTER_1 + (uint32_t)i * TRANSMITTER_STRIDE;
        if (type == I16(t))
            transmitter_copy(c, t);
        i++;
        if (!(i < n))
            i = 0;
    }
}

/* 0x800590F8  As CameraFocusTransmitterNext, walking backward from the cursor
 * (the last transmitter when it is below 0). */
void CameraFocusTransmitterPrev(int32_t cam)
{
    gaddr c = cam_rec(cam);
    int32_t i = I32(c + CAM_CUR_TRANSMITTER);
    int32_t n = I32(G_TRANSMITTER_COUNT);
    if (i < 0)
        i = n - 1;
    if (n <= 0)
        return;
    int32_t type = I32(G_LOCATOR_DEBUG);
    for (int32_t k = n; k > 0; k--) {
        gaddr t = G_TRANSMITTER_1 + (uint32_t)i * TRANSMITTER_STRIDE;
        if (type == I16(t))
            transmitter_copy(c, t);
        i--;
        if (i < 0)
            i = n - 1;
    }
}
