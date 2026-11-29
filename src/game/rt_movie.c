/* Module "rt_movie" (0x8009C044 .. 0x8009D1C8): real-time movies (debug
 * cut-scene player) and boss-fight helpers.  See rt_movie.h. */
#include "math/fp_precise_single.h"
#include "gdl_fp.h"
#include "game/critter.h" /* CritterTypeLookup, CritterAimNearest called as C (harness owner round 5) */
#include "game/world.h" /* world module called as C (harness owner round 5) */
#include "game/rt_movie.h"
#include "game/anim.h"
#include "engine/mb_tree.h"
#include "engine/mb_core.h"
#include "engine/mb_assets.h"
#include "engine/gdl_engine.h"
#include "math/gdl_math.h"
#include "libm/gdl_libm.h"
#include "os/gdl_os.h"

static inline float fbits(uint32_t u) { return gdl_bits_float(u); }
#define F_PI     fbits(0x40490FDBu) /* pi */
#define F_2PI    fbits(0x40C90FDBu) /* 2 pi */
#define F_DEG    fbits(0x3BB60B61u) /* 1/180 */
#define F_1000   fbits(0x447A0000u) /* 1000 */

#define I32(a) GVAR(int32_t, a)
#define U32(a) GVAR(uint32_t, a)
#define F32(a) GVAR(float, a)

/* element i of an array of `size`-byte records (address arithmetic of the original: 32-bit, no check) */
static inline gaddr at(gaddr base, int32_t i, uint32_t size) { return base + (uint32_t)i * size; }
/* the Atree of tree record `i` */
static inline const Atree *atree_of(gaddr atrees, int32_t i) { return GPTR(const Atree, at(atrees, i, 0x50u) + 4u); }
static inline int32_t sub32(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }

/* Window state of an element at movie time `time`: 0 before `start` or after a closed window,
 * 1 inside [start, end], 2 after `start` when the window is open (end < 0). */
static int32_t window_state(int32_t time, int16_t start, int16_t end)
{
    if (time < start)
        return 0;
    if (end < time)
        return -1 < end ? 0 : 2;
    return 1;
}

/* ======================================================================== */
/* loading and start                                                        */
/* ======================================================================== */

/* 0x8009C044  Load the real-time movie `name` into `movie` (0: G_RTMOVIE):
 * clear the record, load the animation file `name` (its model set is the
 * result), read the resource file "<name>" with extension "movie.wad" and
 * parse its chunks, and look up the textures "xlu" and "aaawhite" used by
 * the flip-books.  Returns the model set. */
int32_t RTMovieLoad(gaddr movie, gaddr name)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20);
    RTMovie *m;
    gaddr data;
    int32_t set;

    (void)frame;
    if (movie == 0)
        movie = G_RTMOVIE;
    m = GPTR(RTMovie, movie);
    OsMemset(m, 0, 0x4C);
    m->model_set = (int32_t)gdl_call_i4(FN_RTM_ATREE_FILE_LOAD, name, movie + 0x1Cu, 1, 0xFFFFFFFFu);
    data = gdl_call_i4(FN_RTM_FILE_LOAD, name, STR_RTM_WAD, 0, 0);
    gdl_call_i4(FN_RTM_PARSE, movie, data, 0, 0);
    I32(G_RTM_TEX_NONE) = MBOX_FindTextureQuiet(STR_RTM_XLU, 0);
    I32(G_RTM_TEX_DEBUG) = MBOX_FindTextureQuiet(STR_RTM_WHITE, 0);
    set = m->model_set;
    gdl_guest_frame_release();
    return set;
}

/* 0x8009C0F4  Build the animation trees of the ANIM entries: an array of
 * `count` RTMovieAtree records from the game heap, cleared.  For each entry
 * the atree set of the same name in `file` is built (AtreeBuild, flags 0) and
 * its root is hung under a new node of `parent`; a set that is missing is
 * reported and its record keeps a null tree.  Returns the array. */
gaddr RTMovieAtreesBuild(gaddr defs, int32_t count, gaddr file, gaddr parent)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38);
    int32_t size = (int32_t)((uint32_t)count * 0x50u);
    gaddr array, rec = 0, def = defs;
    int32_t i;

    (void)frame;
    array = gdl_call_i4(FN_RTM_ALLOC, (uint32_t)size, 0, 0, 0);
    OsMemset(GPTR(void, array), 0, size);
    rec = array;
    for (i = 0; i < count; i++) {
        RTMovieAtree *r = GPTR(RTMovieAtree, rec);
        gaddr set;

        r->def = def;
        set = AtreeMatch(file, def, 1);
        if (set == 0) {
            gdl_call_i4(FN_RTM_DEBUG_PRINTF, STR_RTM_NO_ATREE, def, 0, 0);
        } else {
            r->atree.root = gdl_call_i4(FN_RTM_ATREE_BUILD, set, rec + 4u, 0, 0);
            r->node = MBNewNode(parent, G_MAT3_IDENTITY, 1);
            MBNodeReparent(GPTR(AtreeNode, r->atree.root)->mbnode, r->node);
        }
        rec += 0x50u;
        def += 0x18u;
    }
    gdl_guest_frame_release();
    return array;
}

/* 0x8009C21C  Find the node of every PROP entry in its tree (name compared
 * over 16 characters).  The list ends at the count or at an entry with a
 * negative tree index. */
void RTMoviePropsBind(gaddr props, int32_t count, gaddr atrees)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x28);
    gaddr p = props;
    int32_t i;

    (void)frame;
    for (i = 0; i < count; i++) {
        RTMovieProp *pr = GPTR(RTMovieProp, p);

        if (pr->atree < 0)
            break;
        pr->node = AtreeFindMBNode(atree_of(atrees, pr->atree), p, 0x10);
        p += 0x1Cu;
    }
    gdl_guest_frame_release();
}

/* 0x8009C2A0  Find the node of every CAMS entry in its tree and show it as
 * the object "BLU_ARROWL1" (a camera marker).  The list ends as the PROP
 * list does.  Returns 1 when the list has at least one camera. */
int32_t RTMovieCamerasBind(gaddr cams, int32_t count, gaddr atrees)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x30);
    gaddr c = cams;
    int32_t i, found = 0;

    (void)frame;
    for (i = 0; i < count; i++) {
        RTMovieCamera *cam = GPTR(RTMovieCamera, c);
        gaddr node;

        if (cam->atree < 0)
            break;
        found = 1;
        node = AtreeFindMBNode(atree_of(atrees, cam->atree), c, 0x10);
        cam->node = node;
        if (node != 0)
            MBSetObjectByName(node, STR_RTM_CAM_OBJECT);
        c += 0x34u;
    }
    gdl_guest_frame_release();
    return found;
}

/* 0x8009C354  Load the world of the movie: the first WRLD entry, from
 * "levels/<name>" (more entries are reported and ignored), its number and
 * animation file kept in the entry; the world's nodes go under `parent`. */
void RTMovieWorldLoad(gaddr worlds, int32_t count, gaddr parent)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x40);
    gaddr path = frame + 0x10u; /* char[0x20] in the original's frame */
    RTMovieWorld *w = GPTR(RTMovieWorld, worlds);

    if (count > 0) {
        if (!(count < 2))
            gdl_call_i4(FN_RTM_DEBUG_PRINTF, STR_RTM_WORLDS, 0, 0, 0);
        WorldReset();
        gdl_call_i4(FN_RTM_SPRINTF, path, STR_RTM_LEVELS, worlds, 0);
        w->world = (int32_t)gdl_call_i4(FN_RTM_WORLD_LOAD, path, 1, 0xFFFFFFFFu, 0);
        w->anim_file = U32(G_RTM_WORLD_TREE);
        gdl_call_i4(FN_RTM_WORLD_NODES, parent, 0, 0, 0);
        gdl_call_i4(FN_RTM_WORLD_START, 0, 0, 0, 0);
    }
    gdl_guest_frame_release();
}

/* 0x8009C3E4  Prepare the TEXM flip-books: frame 0 is the texture after
 * `first` (MBOX_FindTextureQuiet + 1), the target texture is looked up in
 * the movie's model set and gets a copy of frame 0's record, and the node
 * of the same name is found in the entry's tree (no check of the tree
 * index).  The shown frame starts at 0. */
void RTMovieTexturesBind(gaddr texs, int32_t count, int32_t model_set, gaddr atrees)
{
    GDL_SAVED_OWN(0x007F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38);
    gaddr t = texs;
    int32_t i;

    (void)frame;
    for (i = 0; i < count; i++) {
        RTMovieTex *tx = GPTR(RTMovieTex, t);
        int32_t tree = tx->atree;

        tx->base = MBOX_FindTextureQuiet(t + 0x10u, 0) + 1;
        tx->target_id = MBOX_FindTexture(t + 0x20u, 0, model_set, model_set, 1);
        MBTextureRecordCopy(tx->base, tx->target_id);
        tx->node = AtreeFindMBNode(atree_of(atrees, tree), t, 0x10);
        tx->frame = 0;
        t += 0x4Cu;
    }
    gdl_guest_frame_release();
}

/* 0x8009C4C4  Start the movie `movie` (0: G_RTMOVIE) under the scene node
 * `parent`: build its trees, bind props, cameras and flip-books and load its
 * world.  A movie with a camera takes over the game camera
 * (G_MOVIE_CAMERA).  Nothing happens for a movie without ANIM entries. */
void RTMovieStart(gaddr movie, gaddr parent)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20);
    RTMovie *m;
    gaddr atrees;
    int32_t camera;

    (void)frame;
    if (movie == 0)
        movie = G_RTMOVIE;
    m = GPTR(RTMovie, movie);
    if (m->anim_count != 0) {
        atrees = RTMovieAtreesBuild(m->anims, m->anim_count, m->anim_file, parent);
        m->atrees = atrees;
        RTMoviePropsBind(m->props, m->prop_count, atrees);
        camera = RTMovieCamerasBind(m->cameras, m->camera_count, m->atrees);
        RTMovieWorldLoad(m->worlds, m->world_count, parent);
        RTMovieTexturesBind(m->texs, m->tex_count, m->model_set, m->atrees);
        if (camera != 0)
            I32(G_MOVIE_CAMERA) = 1;
    }
    gdl_guest_frame_release();
}

/* 0x8009C574  Give the camera back to the game. */
void RTMovieCameraRelease(void)
{
    I32(G_MOVIE_CAMERA) = 0;
}

/* ======================================================================== */
/* one step                                                                 */
/* ======================================================================== */

/* 0x8009C580  Pose the trees for movie time `time`.  Inside its window a
 * tree shows frame time - start of its sequence 0 (wrapped by the sequence
 * length); before the window it shows frame 0 with flag 1, after a closed
 * window its frame `end` with flag 2; otherwise its node is hidden (node
 * flag 2).  The walk stops at the first record without a node.  Returns 0
 * while a tree is inside a closed window, 1 otherwise (the trees are done).
 * A sequence of 0 frames traps (division by zero), as in the original. */
int32_t RTMovieAtreesUpdate(int32_t time, gaddr defs, int32_t count, gaddr atrees)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38);
    gaddr d = defs, a = atrees;
    int32_t i, done = 1;

    (void)frame;
    for (i = 0; i < count; i++) {
        const RTMovieAnimDef *def = GPTR(const RTMovieAnimDef, d);
        RTMovieAtree *r = GPTR(RTMovieAtree, a);
        int32_t state = window_state(time, def->start, def->end);
        int32_t f = -1;

        if (r->node == 0)
            break;
        if (state != 0) {
            int32_t frames;

            if (state == 1)
                done = 0;
            f = sub32(time, def->start);
            frames = r->atree.anim.frames;
            if (!(f < frames))
                f = f % frames;
        } else if (time < def->start && (def->flags & 1u) != 0) {
            f = 0;
        } else if (def->end < time && (def->flags & 2u) != 0) {
            f = def->end;
        }
        if (f >= 0) {
            MBNodeClearFlags(r->node, 2, 0);
            AtreeSetFrame(&r->atree, 0, f, 2);
        } else {
            MBNodeSetFlags(r->node, 2, 0);
        }
        a += 0x50u;
        d += 0x18u;
    }
    gdl_guest_frame_release();
    return done;
}

/* 0x8009C720  Flag the PROP nodes: inside its window (or after an open one)
 * a prop's node gets the flags of its mask (prop flag 2: node flag 1, 1:
 * flags 3, 4: 0x200000), outside it they are cleared.  The walk stops at
 * the first entry without a node.  Returns 0 while a prop is inside a
 * closed window, 1 otherwise. */
int32_t RTMoviePropsUpdate(int32_t time, gaddr props, int32_t count)
{
    GDL_SAVED_OWN(0x40FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 fp (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38);
    gaddr p = props;
    int32_t i, done = 1;

    (void)frame;
    for (i = 0; i < count; i++) {
        const RTMovieProp *pr = GPTR(const RTMovieProp, p);
        int32_t state;
        uint32_t mask = 0, flags;

        if (pr->node == 0)
            break;
        state = window_state(time, pr->start, pr->end);
        flags = pr->flags;
        if ((flags & 2u) != 0)
            mask |= 1u;
        if ((flags & 1u) != 0)
            mask |= 3u;
        if ((flags & 4u) != 0)
            mask |= 0x200000u;
        if (state != 0) {
            MBNodeSetFlags(pr->node, mask, 0);
            if (state == 1)
                done = 0;
        } else {
            MBNodeClearFlags(pr->node, mask, 0);
        }
        p += 0x1Cu;
    }
    gdl_guest_frame_release();
    return done;
}

/* 0x8009C848  Drive the camera from the CAMS entries.  Every camera inside its
 * window (or after an open one) computes its view: the world matrix of its
 * node (the identity without a node), the angles of that matrix plus the
 * entry's angle offset and its position plus the entry's position offset;
 * the last such camera wins, a field of view of 1 degree or more is kept.
 * While the movie owns the camera (G_MOVIE_CAMERA) that view becomes the
 * game camera: pitch negated, yaw turned by pi (into -pi..pi), roll 0, plus
 * the offsets G_RTM_CAM_ROT / G_RTM_CAM_POS (with the free camera, G_GAME_FLAGS
 * bit 2, those alone), then the field of view, and the camera is printed
 * on debug line 0x2A.  Returns 0 while a camera is inside a closed window,
 * 1 otherwise. */
int32_t RTMovieCamerasUpdate(int32_t time, gaddr cams, int32_t count)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0xE8);
    gaddr c = cams;
    float m[12], rot[9], ang[3], pos[3], cam_rot[3], cam_pos[3];
    int32_t i, done = 1, active = 0, fov = 0;

    for (i = 0; i < count; i++) {
        const RTMovieCamera *cam = GPTR(const RTMovieCamera, c);
        int32_t state = window_state(time, cam->start, cam->end);

        if (state != 0) {
            if (state == 1)
                done = 0;
            active = 1;
            if (cam->node != 0) {
                MatCopy3x4(GPTR(MBNode, cam->node)->matrix, m);
                MBNodeWorldMatrix(cam->node, m, 0);
            } else {
                MatCopy3x4(GPTR(const float, G_MAT3_IDENTITY), m);
            }
            MatCopy3x3(m, rot);
            MatToAngles(m, ang);
            ang[0] = ang[0] + cam->angles[0];
            ang[1] = ang[1] + cam->angles[1];
            ang[2] = ang[2] + cam->angles[2];
            pos[0] = m[9] + cam->pos[0];
            pos[1] = m[10] + cam->pos[1];
            pos[2] = m[11] + cam->pos[2];
            if (!(cam->fov < 1))
                fov = cam->fov;
        }
        c += 0x34u;
    }
    if (I32(G_MOVIE_CAMERA) == 0)
        active = 0;
    if (active) {
        const float *offr = GPTR(const float, G_RTM_CAM_ROT), *offp = GPTR(const float, G_RTM_CAM_POS);
        float yaw = ang[1] + F_PI;
        float pitch = -ang[0];

        ang[0] = pitch;
        ang[1] = yaw;
        if (F_PI < yaw)
            ang[1] = yaw - F_2PI;
        ang[2] = 0.0f;
        if ((U32(G_GAME_FLAGS) & 4u) != 0) {
            cam_rot[0] = offr[0];
            cam_rot[1] = offr[1];
            cam_rot[2] = offr[2];
            cam_pos[0] = offp[0];
            cam_pos[1] = offp[1];
            cam_pos[2] = offp[2];
        } else {
            cam_rot[0] = pitch + offr[0];
            cam_rot[1] = ang[1] + offr[1];
            cam_rot[2] = offr[2] + ang[2];
            cam_pos[0] = pos[0] + offp[0];
            cam_pos[1] = pos[1] + offp[1];
            cam_pos[2] = pos[2] + offp[2];
        }
        MatFromAngles(rot, cam_rot);
        MBSetCamera(cam_pos, rot);
        if (fov > 0)
            MBSetFov((float)fov * F_PI * F_DEG);
        {
            gdl_guest_regs r = { { 2, 0x2A, STR_RTM_CAM_POS, gdl_fbits(cam_pos[0]) } };

            r.stack[0] = gdl_fbits(cam_pos[1]);
            r.stack[1] = gdl_fbits(cam_pos[2]);
            r.stack[2] = gdl_fbits(cam_rot[0]);
            r.stack[3] = gdl_fbits(cam_rot[1]);
            r.stack[4] = gdl_fbits(cam_rot[2]);
            r.stack_words = 5;
            gdl_guest_call(FN_RTM_DEBUG_TEXT, &r);
        }
    }
    (void)frame;
    gdl_guest_frame_release();
    return done;
}

/* 0x8009CB80  Run the texture animations of the movie's world (the first
 * WRLD entry, when it has an animation file).  The time is not used. */
void RTMovieWorldUpdate(int32_t time, gaddr worlds, int32_t count)
{
    gaddr frame = gdl_guest_frame(0x18);
    gaddr file;

    (void)frame;
    (void)time;
    if (count > 0) {
        file = GPTR(const RTMovieWorld, worlds)->anim_file;
        if (file != 0)
            AnimFileTexAnimsTick(file);
    }
    gdl_guest_frame_release();
}

/* 0x8009CBAC  Show the TEXM flip-books.  Frame time - start inside the
 * window (or after an open one); before it 0 with flag 1, after a closed
 * window the last frame with flag 2; a frame past the end wraps with flag
 * 0x1000, else becomes the last frame (flag 2) or none.  The texture shown
 * is base + frame, "xlu" for none, "aaawhite" while G_GAME_FLAGS bit 1;
 * with a node it overrides the node's texture (selector: low half of the
 * target id), without one it replaces the target texture's record.  Entries
 * with a negative tree index are skipped.  Returns 0 while a flip-book is
 * inside a closed window, 1 otherwise. */
int32_t RTMovieTexturesUpdate(int32_t time, gaddr texs, int32_t count)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x28);
    gaddr t = texs;
    int32_t i, done = 1;

    (void)frame;
    for (i = 0; i < count; i++) {
        RTMovieTex *tx = GPTR(RTMovieTex, t);
        int32_t f, tex;

        if (tx->atree < 0) {
            t += 0x4Cu;
            continue;
        }
        if (time < tx->start) {
            f = (tx->flags & 1u) != 0 ? 0 : -1;
        } else if (!(tx->end < time)) {
            f = sub32(time, tx->start);
            done = 0;
        } else if (tx->end < 0) {
            f = sub32(time, tx->start);
        } else {
            f = (tx->flags & 2u) != 0 ? tx->count - 1 : -1;
        }
        if (!(f < tx->count)) {
            if ((tx->flags & 0x1000u) != 0)
                f = f % tx->count;
            else
                f = (tx->flags & 2u) != 0 ? tx->count + -1 : -1;
        }
        if ((U32(G_GAME_FLAGS) & 2u) != 0) {
            tx->frame = f;
            tex = I32(G_RTM_TEX_DEBUG);
        } else {
            tx->frame = f;
            tex = f < 0 ? I32(G_RTM_TEX_NONE) : tx->base + f;
        }
        if (tx->node != 0)
            MBNodeSetTexOverride(tx->node, (int16_t)GPTR(uint16_t, t + 0x40u)[0], (uint32_t)tex, 1);
        else
            MBTextureRecordSet(tx->target_id, GPTR(const MBTexture, MBTextureRecord(tex)));
        t += 0x4Cu;
    }
    gdl_guest_frame_release();
    return done;
}

/* 0x8009CD4C  Play one step of the movie `movie` (0: G_RTMOVIE) at its
 * current time: texture animations of its animation file and its world,
 * trees, props, cameras and flip-books.  When none of them is inside a
 * closed window any more the movie has ended: `ended` 1, the pass counted
 * and the time back to 0; otherwise the time advances by `step`.  Returns
 * the new time (0 for a movie without ANIM entries). */
float RTMovieUpdate(gaddr movie, int32_t step)
{
    GDL_SAVED_OWN(0x000F0000u); /* raw SW/LW: s0 s1 s2 s3 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x28);
    RTMovie *m;
    int32_t time, done;
    float result = 0.0f;

    (void)frame;
    if (movie == 0)
        movie = G_RTMOVIE;
    m = GPTR(RTMovie, movie);
    if (m->anim_count != 0) {
        time = m->time;
        AnimFileTexAnimsTick(m->anim_file);
        RTMovieWorldUpdate(time, m->worlds, m->world_count);
        done = RTMovieAtreesUpdate(time, m->anims, m->anim_count, m->atrees);
        done &= RTMoviePropsUpdate(time, m->props, m->prop_count);
        done &= RTMovieCamerasUpdate(time, m->cameras, m->camera_count);
        done &= RTMovieTexturesUpdate(time, m->texs, m->tex_count);
        if (done != 0) {
            m->ended = 1;
            m->time = 0;
            m->passes = (int16_t)(m->passes + 1);
        } else {
            m->ended = 0;
            m->time = (int32_t)((uint32_t)m->time + (uint32_t)step);
        }
        result = (float)m->time;
    }
    gdl_guest_frame_release();
    return result;
}

/* ======================================================================== */
/* boss helpers                                                             */
/* ======================================================================== */

/* 0x8009CE58  Boss state of a new level: no boss camera follow or hold, no
 * boss fight, not defeated, no camera effect (-1), no loot, and the health
 * meter blit tables (3 meters x 2 segments, background and bar) empty. */
void BossStateReset(void)
{
    int32_t meter, seg;

    I32(G_BOSS_FOLLOW) = 0;
    U32(G_BOSS_FIGHT) = 0;
    I32(G_BOSS_DEFEATED) = 0;
    I32(G_BCAM_HOLD) = 0;
    I32(G_BCAM_EFFECT) = -1;
    I32(G_BOSS_LOOT_COUNT) = 0;
    for (meter = 0; meter < 3; meter++) {
        for (seg = 0; seg < 2; seg++) {
            U32(G_HM_BG + (uint32_t)meter * 8u + (uint32_t)seg * 4u) = 0;
            U32(G_HM_FG + (uint32_t)meter * 8u + (uint32_t)seg * 4u) = 0;
        }
    }
}

/* 0x8009CEE0  Boss locator (TransmitterAdd, locator type 6) at `matrix`
 * (3x4): its position is kept in G_BOSS_SPAWN_POS and, when the level has
 * boss critter type 4 / subtype 0 loaded, the boss is created there and
 * becomes G_BOSS_FIGHT (0 otherwise). */
void BossLocatorAdd(gaddr matrix)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x20);
    const float *mtx = GPTR(const float, matrix);
    float *pos = GPTR(float, G_BOSS_SPAWN_POS);

    (void)frame;
    U32(G_BOSS_FIGHT) = 0;
    pos[0] = mtx[9];
    pos[1] = mtx[10];
    pos[2] = mtx[11];
    if (CritterTypeLookup(4, 0) != 0)
        U32(G_BOSS_FIGHT) = gdl_call_i4(FN_RTM_CRITTER_CREATE, 4, 0, matrix, 0);
    gdl_guest_frame_release();
}

/* 0x8009CF54 (unanalysed, no caller)  Address of word 2 of the boss record
 * during a boss fight, 0 otherwise. */
gaddr BossFightRecordPos(void)
{
    gaddr boss = U32(G_BOSS_FIGHT);

    if (boss == 0)
        return 0;
    return boss + 8u;
}

/* 0x8009CF74  Aim at the boss (PlayerGetTarget): during a boss fight the
 * direction from `pos` to the nearest boss part and its distance
 * (critter_8009960c) when that distance is between 0 and 1000; otherwise
 * the direction `facing` itself and distance 1000.  `out` receives the
 * direction, the result is the distance. */
float BossAimDirection(gaddr pos, gaddr facing, gaddr out)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x38);
    float *dist = GPTR(float, frame + 0x20u); /* the original's local at sp+0x20 */
    const float *f = GPTR(const float, facing);
    float *o = GPTR(float, out);
    float d;

    if (U32(G_BOSS_FIGHT) != 0) {
        CritterAimNearest(pos, facing, out, frame + 0x20u);
        if (!(*dist < 0.0f) && !(F_1000 < *dist)) {
            d = *dist;
            gdl_guest_frame_release();
            return d;
        }
    }
    o[0] = f[0];
    o[1] = f[1];
    {
        float z = f[2];

        *dist = F_1000;
        o[2] = z;
    }
    d = *dist;
    gdl_guest_frame_release();
    return d;
}

/* 0x8009D004  In level 0x28 (an effect with flag 0x4000000 at its end or
 * trigger, EffectsUpdate): two creatures of kind 0x18, level 3, 3 units in
 * front of `matrix` (its third row turned by +pi/4 and -pi/4), each facing
 * along its direction and with the matrix position as its home.  The
 * spawn result is used as the creature index without a check (the
 * original writes into record -n when the spawn fails). */
void BossSpawnGuards(gaddr matrix)
{
    GDL_SAVED_OWN(0x003F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 (saved_width_own.py) */
    gaddr frame = gdl_guest_frame(0x68);
    gaddr posp = frame + 0x20u, dirp = frame + 0x30u; /* the original's locals */
    const float *mtx = GPTR(const float, matrix);
    float *pos = GPTR(float, posp), *dir = GPTR(float, dirp);
    int32_t i;

    if (I32(G_LEVEL_STATE) == 0x28) {
        for (i = 0; i < 2; i++) {
            gdl_guest_regs r = { { posp, 0x18, 3, dirp } };
            gaddr cr;
            float heading;

            VecRotateY(mtx + 6, dir, GPTR(const float, G_RTM_SPAWN_ANGLES)[i]);
            pos[0] = dir[0] * 3.0f + mtx[9];
            pos[1] = dir[1] * 3.0f + mtx[10];
            pos[2] = dir[2] * 3.0f + mtx[11];
            r.stack[0] = gdl_fbits(1.0f);
            r.stack[1] = 0xFFFFFFFFu;
            r.stack[2] = 0;
            r.stack[3] = 1;
            r.stack_words = 4;
            gdl_guest_call(FN_RTM_SPAWN, &r);
            cr = G_CREATURES + r.v0 * 0x368u;
            heading = gdl_atan2f(dir[0], dir[2]);
            F32(cr + 0x230) = heading;
            F32(cr + 0x234) = heading;
            U32(cr + 0x224) = 0;
            U32(cr + 0x22C) = 0;
            F32(cr + 0x228) = heading;
            F32(cr + 0x2C8) = mtx[9];
            F32(cr + 0x2CC) = mtx[10];
            F32(cr + 0x2D0) = mtx[11];
        }
    }
    gdl_guest_frame_release();
}

/* 0x8009D164 (unanalysed, no caller)  out = dist / t - accel / 2 * t, per
 * component (dist * (1 / t) - (accel * 0.5) * t): the start velocity that
 * covers `dist` in time t under the constant acceleration `accel`.  t = 0
 * traps (division by zero). */
void LaunchVelocity(float *out, const float *dist, const float *accel, float t)
{
    /* precise FP contract (math/fp_precise_single.h): the division and the three FP instructions of each component are
     * reported at their PCs; at a trap the loop registers (v1 i, a0/a1/a2 the advancing pointers, v0 the loop test) and
     * f0 (1.0, then the last result or dist[i]), f2 (1 / t) and f4 (0.5) are published */
    FpBank b;
    const uint32_t out0 = (uint32_t)gdl_guest_gpr_read64(4u), dist0 = (uint32_t)gdl_guest_gpr_read64(5u);
    const uint32_t accel0 = (uint32_t)gdl_guest_gpr_read64(6u);
    float inv;
    int32_t i;

    fpb_begin(&b, 0x15u, 0x7Cu);
    fpb_gw(&b, 3, 0);
    fpb_f(&b, 0, 1.0f);
    fpb_f(&b, 4, 0.5f);
    inv = fpb_div(&b, 2, 1.0f, t, 0x8009D17Cu);
    for (i = 0; i < 3; i++) {
        float h;

        fpb_gw(&b, 4, out0 + 4u * (uint32_t)i);
        fpb_gw(&b, 5, dist0 + 4u * (uint32_t)i);
        fpb_gw(&b, 6, accel0 + 4u * (uint32_t)i);
        h = fpb_mul(&b, 1, accel[i], 0.5f, 0x8009D184u);
        fpb_gw(&b, 6, accel0 + 4u * (uint32_t)i + 4u);
        fpb_f(&b, 0, dist[i]);
        h = fpb_mul(&b, 1, h, t, 0x8009D190u);
        fpb_gw(&b, 5, dist0 + 4u * (uint32_t)i + 4u);
        fpb_gw(&b, 3, (uint32_t)i + 1u);
        fpb_gw(&b, 2, i + 1 < 3 ? 1u : 0u);
        out[i] = fpb_msub(&b, 0, dist[i], inv, h, 0x8009D1A0u);
    }
}

/* 0x8009D1B8  Hold the boss camera's look-at point (G_BCAM_HOLD). */
void BossCamHoldSet(void)
{
    I32(G_BCAM_HOLD) = 1;
}
