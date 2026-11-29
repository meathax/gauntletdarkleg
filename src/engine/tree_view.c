/* MB renderer: view defaults, viewport and screen/world conversions. */
#include "gdl_fp.h"
#include "mb_tree.h"
#include "math/gdl_math.h"
#include "math/gdl_fpx.h"

#define G_SCREEN_W 0x8021D1F0u     /* int: frame-buffer width */
#define G_SCREEN_H 0x8021D1F8u     /* int: frame-buffer height */
#define G_MB_CLIP_STATE 0x80244F10u /* words +8 and +0xC are cleared whenever the projection changes */
#define G_MB_VIEWS 0x8024AF60u      /* MBView[4] */
#define G_MB_DEFAULT_CAMERA_POS 0x80158CF4u /* float[3] */
#define FN_MB_SET_CAMERA 0x800A5950u        /* MBSetCamera(pos, rot3x3) */
#define FN_MB_ASM_CTX_SYNC_VIEW 0x800B4410u /* copies view fields into the assembly mesh context */

static MBView *cur_view(void) { return GPTR(MBView, GVAR(gaddr, G_MB_CUR_VIEW)); }

/* 0x800AA9FC
 * Reset the current view to the whole frame buffer with the given full
 * fields of view: projection, near 1, far 16777200 (0x4B7FFF00), identity
 * view matrix.  A 400-line frame buffer gets a 384-line window (the 3D area
 * of the 512 x 400 mode), although the clip and viewport heights stay 400.
 * Returns the view. */
gaddr MBViewDefaults(float hfov, float vfov)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    gaddr view_addr = GVAR(gaddr, G_MB_CUR_VIEW);
    MBView *view = GPTR(MBView, view_addr);
    float w = (float)GVAR(int32_t, G_SCREEN_W);
    int32_t h_int = GVAR(int32_t, G_SCREEN_H);
    float h = 384.0f;
    float hf, zero;

    view->w = w;
    if (h_int != 400)
        h = (float)h_int;
    hf = (float)h_int;
    *(uint32_t *)view->pad_128 = 0;
    view->clip_xmax = w;
    view->vp_right = w;
    zero = *(float *)view->pad_128;
    view->h = h;
    view->clip_ymax = hf;
    view->vp_top = hf;
    view->clip_xmin = zero;
    view->vp_left = zero;
    view->clip_ymin = zero;
    view->vp_bottom = zero;
    view->xcenter_mesh = view->w * 0.5f;
    view->ycenter_mesh = h * 0.5f;
    MBViewComputeProjection(hfov, vfov);
    view->depth_bias = 0.0f;
    view->depth_func = 3;
    view->near_z = 1.0f;
    view->far_z = gdl_bits_float(0x4B7FFF00u);
    view->bias_scale = 32.0f;
    view->wscale = 1.0f;
    view->ambient_scale = 1.0f;
    view->lod_bias = -0.5f;
    MatCopy3x4(GPTR(const float, G_MB_IDENTITY_MATRIX), view->view_matrix);
    return view_addr;
}

/* 0x800AA56C
 * Initialise the four views: index, inactive, defaults with full fields of
 * view of pi/4 by 0.589 radians (45 x 33.75 degrees) and the default camera.
 * View 0 becomes current and active. */
void MBInitViews(void)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    gaddr view = G_MB_VIEWS;
    uint32_t i = 0;

    GVAR(uint32_t, G_MB_CLIP_STATE + 8) = 0;
    GVAR(uint32_t, G_MB_CLIP_STATE + 0xC) = 0;
    GVAR(gaddr, G_MB_CUR_VIEW) = view;
    while (1) {
        GPTR(MBView, view)->index = i;
        GPTR(MBView, view)->active = 0;
        view += 0x138;
        i++;
        MBViewDefaults(gdl_bits_float(0x3F490FDBu), gdl_bits_float(0x3F16CBE5u));
        gdl_call_i4(FN_MB_SET_CAMERA, G_MB_DEFAULT_CAMERA_POS, G_MB_IDENTITY_MATRIX, 0, 0);
        if (i >= 4)
            break;
        GVAR(gaddr, G_MB_CUR_VIEW) = view;
    }
    GVAR(gaddr, G_MB_CUR_VIEW) = G_MB_VIEWS;
    GPTR(MBView, G_MB_VIEWS)->active = 1;
}

/* 0x800AA65C
 * Set the viewport of the current view in frame-buffer pixels.  -1 for an
 * edge means the frame-buffer edge (left 0, right width, top height, bottom
 * 0).  The clip rectangle is the viewport grown by `border` horizontally and
 * by twice `border` vertically, as in the original.  The projection is
 * recomputed for the new window. */
void MBSetViewport(float left, float right, float top, float bottom, float border)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    FX_DECL(fx);
    MBView *view = cur_view();
    float width, height, twice, xmin, xmax, ymax, ymin;
    int no_bottom;

    /* the stores to the view follow the original's order between its FP instructions */
    if (FX_EQ(fx, 0x800AA698u, left, -1.0f))
        left = 0.0f;
    if (FX_EQ(fx, 0x800AA6A8u, right, -1.0f))
        right = FX_CVT_S_W(fx, 0x800AA6B8u, GVAR(int32_t, G_SCREEN_W));
    if (FX_EQ(fx, 0x800AA6BCu, top, -1.0f))
        top = FX_CVT_S_W(fx, 0x800AA6CCu, GVAR(int32_t, G_SCREEN_H));
    no_bottom = FX_EQ(fx, 0x800AA6D0u, bottom, -1.0f);
    width = FX_SUB(fx, 0x800AA6D8u, right, left);
    if (no_bottom)
        bottom = 0.0f;
    height = FX_SUB(fx, 0x800AA6E0u, top, bottom);
    xmin = FX_SUB(fx, 0x800AA6E4u, left, border);
    xmax = FX_ADD(fx, 0x800AA6E8u, right, border);
    twice = FX_ADD(fx, 0x800AA6ECu, border, border);
    view->vp_left = left;
    view->clip_xmin = xmin;
    ymax = FX_ADD(fx, 0x800AA700u, top, twice);
    view->vp_right = right;
    view->vp_top = top;
    view->vp_bottom = bottom;
    ymin = FX_SUB(fx, 0x800AA710u, bottom, twice);
    view->clip_xmax = xmax;
    view->w = width;
    view->h = height;
    view->clip_ymax = ymax;
    view->clip_ymin = ymin;
    FX_SYNC(fx);
    MBViewComputeProjection(view->hfov, view->vfov);

    {
        float halfw = FX_MUL(fx, 0x800AA738u, view->w, 0.5f);
        float cx = FX_ADD(fx, 0x800AA73Cu, left, right);
        float halfh = FX_MUL(fx, 0x800AA744u, view->h, 0.5f);
        float cy = FX_ADD(fx, 0x800AA748u, top, bottom);

        cx = FX_MUL(fx, 0x800AA750u, cx, 0.5f);
        *(uint32_t *)view->pad_128 = 0;
        view->wscale_mesh = view->wscale;
        cy = FX_MUL(fx, 0x800AA75Cu, cy, 0.5f);
        view->halfw = halfw;
        view->halfh = halfh;
        view->xcenter_mesh = cx;
        view->ycenter_mesh = cy;
    }
    FX_SYNC(fx);
    gdl_call_i4(FN_MB_ASM_CTX_SYNC_VIEW, 0, 0, 0, 0);
}

/* Project a camera-space point of the current view; z is clamped to 3. */
static void project(const float *world, const float *matrix, float *cam, float *sx, float *sy, float *inv_z)
{
    const MBView *view;
    float d[3];

    d[0] = world[0] - matrix[9];
    d[1] = world[1] - matrix[10];
    d[2] = world[2] - matrix[11];
    view = cur_view();
    MatRotateVecInverse(d, cam, matrix);
    if (cam[2] < 3.0f)
        cam[2] = 3.0f;
    *inv_z = 1.0f / cam[2];
    *sx = cam[0] * *inv_z * view->xscale + view->xcenter;
    *sy = cam[1] * *inv_z * view->yscale + view->ycenter;
}

/* 0x800AAC80
 * World position to screen coordinates of the current view, through the
 * camera matrix (rotation plus position in m[9..11]).  The screen position
 * is clamped to +-32767; cam_out (optional) receives the camera-space point
 * with z clamped to at least 3. */
/* project() and to_screen16() with precise FP events, for MBWorldToScreen: pc[0..8] are the three subtractions, the
 * z clamp compare, 1/z, the two products and the two multiply-adds (the original's order: both products first);
 * the clamp of each screen coordinate is its two compares and the conversion. */
static void project_fx(GdlFx *fx, const uint32_t *pc, const float *world, const float *matrix, float *cam, float *sx,
                       float *sy, float *inv_z)
{
    const MBView *view;
    float d[3], x, y;

    d[0] = FX_SUB(*fx, pc[0], world[0], matrix[9]);
    d[1] = FX_SUB(*fx, pc[1], world[1], matrix[10]);
    d[2] = FX_SUB(*fx, pc[2], world[2], matrix[11]);
    view = cur_view();
    FX_SYNC(*fx);
    MatRotateVecInverse(d, cam, matrix);
    if (FX_LT(*fx, pc[3], cam[2], 3.0f))
        cam[2] = 3.0f;
    *inv_z = FX_DIV(*fx, pc[4], 1.0f, cam[2]);
    x = FX_MUL(*fx, pc[5], cam[0], *inv_z);
    y = FX_MUL(*fx, pc[6], cam[1], *inv_z);
    *sx = FX_MADD(*fx, pc[7], x, view->xscale, view->xcenter);
    *sy = FX_MADD(*fx, pc[8], y, view->yscale, view->ycenter);
}

static int16_t to_screen16_fx(GdlFx *fx, const uint32_t *pc, float v)
{
    if (FX_LT(*fx, pc[0], v, -32767.0f))
        return -32767;
    if (FX_LT(*fx, pc[1], 32767.0f, v))
        return 32767;
    return (int16_t)FX_TRUNC_W(*fx, pc[2], v);
}

void MBWorldToScreen(const float *world, const float *matrix, float *cam_out, int16_t *screen)
{
    GDL_SAVED_OWN(0x00070000u); /* raw SW/LW: s0 s1 s2 (saved_width_own.py) */
    static const uint32_t proj_pc[9] = { 0x800AACA0u, 0x800AACB0u, 0x800AACD0u, 0x800AACF4u, 0x800AAD0Cu,
                                         0x800AAD14u, 0x800AAD24u, 0x800AAD28u, 0x800AAD44u };
    static const uint32_t sx_pc[3] = { 0x800AAD48u, 0x800AAD68u, 0x800AAD74u };
    static const uint32_t sy_pc[3] = { 0x800AAD90u, 0x800AADA8u, 0x800AADB4u };
    FX_DECL(fx);
    float cam[3], sx, sy, inv_z;

    project_fx(&fx, proj_pc, world, matrix, cam, &sx, &sy, &inv_z);
    screen[0] = to_screen16_fx(&fx, sx_pc, sx);
    screen[1] = to_screen16_fx(&fx, sy_pc, sy);
    if (cam_out != 0) {
        cam_out[0] = cam[0];
        cam_out[1] = cam[1];
        cam_out[2] = cam[2];
    }
    FX_SYNC(fx);
}

/* 0x800AADF4
 * Whether a sphere of the given radius around a world position falls inside
 * the viewport of the current view, tested on the screen.  (The projected
 * radius has the screen centre added, as in the original.) */
int32_t mb_tree_800aadf4(const float *world, const float *matrix, float radius)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    const MBView *view;
    float cam[3], sx, sy, inv_z, rx, ry;

    project(world, matrix, cam, &sx, &sy, &inv_z);
    view = cur_view();
    rx = radius * inv_z * view->xscale + view->xcenter;
    ry = radius * inv_z * view->yscale + view->ycenter;
    if (sx < view->vp_left - rx)
        return 0;
    if (view->vp_right + rx < sx)
        return 0;
    if (sy < view->vp_bottom - ry)
        return 0;
    if (view->vp_top + ry < sy)
        return 0;
    return 1;
}

/* 0x800AAF2C
 * Screen position at camera depth z back to a world position, through the
 * camera matrix. */
void MBScreenToWorld(const int16_t *screen, const float *matrix, float z, float *world)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    const MBView *view = cur_view();
    float v[3], r[3];

    v[0] = ((float)screen[0] - view->xcenter) * z / view->xscale;
    v[1] = ((float)screen[1] - view->ycenter) * z / view->yscale;
    v[2] = z;
    MatRotateVec(v, r, matrix);
    world[0] = r[0] + matrix[9];
    world[1] = r[1] + matrix[10];
    world[2] = r[2] + matrix[11];
}

/* 0x800AAB00 (screen dump)
 * Set the projection of the current view for one tile of a picture drawn
 * as tiles x tiles frame buffers: the centre is moved and the scales are
 * multiplied by tile_x and tile_y (the half sizes by tile_x only).  The tile
 * row used for the centre is tile_y - row_from_top - 1.  The tile is
 * recorded at G_MB_CLIP_STATE + 8 .. + 0x14 (tile_x, tile_y, tiles * width,
 * row * height). */
void MBSetTileViewport(int32_t tile_x, int32_t tile_y, int32_t tiles, int32_t row_from_top)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    MBView *view = cur_view();
    int32_t row = tile_y - row_from_top - 1;
    uint32_t *clip = GPTR(uint32_t, G_MB_CLIP_STATE);
    float w, left, bottom, h;

    MBViewComputeProjection(view->hfov, view->vfov);
    clip[2] = (uint32_t)tile_x;
    clip[3] = (uint32_t)tile_y;
    clip[4] = (uint32_t)tiles * (uint32_t)GVAR(int32_t, G_SCREEN_W);
    clip[5] = (uint32_t)row * (uint32_t)GVAR(int32_t, G_SCREEN_H);

    w = view->w;
    left = view->vp_left;
    bottom = view->vp_bottom;
    h = view->h;
    {
        float span_x = (float)tiles * (w + left);
        float span_y = (float)row * (h + bottom);
        float cx = (float)tile_x * (w * 0.5f + left) - span_x;
        float cy = (float)tile_y * (h * 0.5f + bottom) - span_y;
        view->xcenter = cx;
        view->ycenter = cy;
    }
    view->xscale = view->xscale * (float)(int32_t)clip[2];
    {
        float ys = view->yscale * (float)(int32_t)clip[3];
        float hw = view->w * 0.5f;
        view->one = 1.0f;
        view->yscale = ys;
        view->halfw = hw * (float)(int32_t)clip[2];
    }
    {
        float hh = view->h * 0.5f;
        float yc = view->ycenter;
        view->wscale_mesh = view->wscale;
        hh = hh * (float)(int32_t)clip[2];
        view->ycenter_mesh = yc;
        *(uint32_t *)view->pad_128 = 0;
        view->xcenter_mesh = view->xcenter;
        view->halfh = hh;
    }
    gdl_call_i4(FN_MB_ASM_CTX_SYNC_VIEW, 0, 0, 0, 0);
}
