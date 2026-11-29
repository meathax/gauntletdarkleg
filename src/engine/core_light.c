/* Light table of the MB renderer: up to 16 lights plus a default light. */
#include "gdl_fp.h"
#include "mb_core.h"
#include "math/gdl_math.h"
#include "gdl_guest_fp_ops.h" /* every FP instruction is reported at its raw PC (precise FP traps) */

/* 0x800A5AE8
 * Fill a light record.  pos == 0 puts it at the origin.  dir == 0 selects a
 * default direction: (-0.3, -1.4, 1) for a directional light, (0, 0, 1)
 * otherwise.  The direction is normalised in place; the object-space copies
 * start as copies of the world-space values.  The light becomes active; the
 * directional flag is set or cleared. */
void MBLightInit(gaddr light, const float *pos, const float *dir, float intensity, float range, int32_t directional)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    MBLight *l = GPTR(MBLight, light);
    float x, y, z;
    uint32_t flags;

    if (pos != 0) {
        l->pos[0] = pos[0];
        l->pos[1] = pos[1];
        l->pos[2] = pos[2];
    } else {
        *(uint32_t *)&l->pos[0] = 0;
        *(uint32_t *)&l->pos[1] = 0;
        *(uint32_t *)&l->pos[2] = 0;
    }
    x = l->pos[0]; y = l->pos[1]; z = l->pos[2];
    l->pos_local[0] = x; l->pos_local[1] = y; l->pos_local[2] = z;
    if (dir != 0) {
        l->dir[0] = dir[0];
        l->dir[1] = dir[1];
        l->dir[2] = dir[2];
    } else {
        const float *def = GPTR(const float, directional ? G_MB_LIGHT_DIR_DIRECTIONAL : G_MB_LIGHT_DIR_POINT);

        x = def[0]; y = def[1]; z = def[2];
        l->dir[0] = x; l->dir[1] = y; l->dir[2] = z;
    }
    gdl_call_i4(FN_VEC_NORMALIZE, light + 0x1C, 0, 0, 0);
    x = l->dir[0]; y = l->dir[1]; z = l->dir[2];
    flags = l->flags;
    l->intensity = intensity;
    l->range = range;
    l->dir_local[0] = x; l->dir_local[1] = y; l->dir_local[2] = z;
    l->flags = flags | MB_LIGHT_ACTIVE;
    if (directional)
        l->flags = flags | MB_LIGHT_ACTIVE | MB_LIGHT_DIRECTIONAL;
    else
        l->flags = (flags | MB_LIGHT_ACTIVE) & ~MB_LIGHT_DIRECTIONAL;
}

/* 0x800A5C08
 * Add a light to the table.  Returns the record, or 0 (after the message
 * "Attempt to add > %d lights") when all 16 are in use. */
gaddr MBLightAdd(const float *pos, const float *dir, float intensity, float range, int32_t directional)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    int32_t count = GVAR(int32_t, G_MB_LIGHT_COUNT);
    gaddr light;

    if (!(count < 16)) {
        gdl_call_i4(FN_DEBUG_PRINTF, 0x801334B4u /* "Attempt to add > %d lights" */, (uint32_t)count, 0, 0);
        return 0;
    }
    light = G_MB_LIGHTS + (uint32_t)count * 0x40;
    GVAR(int32_t, G_MB_LIGHT_COUNT) = count + 1;
    MBLightInit(light, pos, dir, intensity, range, directional);
    return light;
}

/* 0x800A5C98
 * Horizontal (x, z) distance from a position to a light, by the engine
 * length approximation; -1 for a directional light and for a light with a
 * positive range that the position is outside of. */
float MBLightDistance(const MBLight *light, const float *pos)
{
    GDL_SAVED_OWN(0x00010000u); /* raw SW/LW: s0 (saved_width_own.py) */
    float dist, range;

    if (light->flags & MB_LIGHT_DIRECTIONAL)
        dist = -1.0f;
    else
        dist = ApproxLength2D(gfp_sub(pos[0], light->pos_local[0], 0x800A5CCCu), gfp_sub(pos[2], light->pos_local[2], 0x800A5CDCu));
    range = light->range;
    if (gfp_lt(0.0f, range, 0x800A5CECu) && gfp_lt(range, dist, 0x800A5CF8u))
        dist = -1.0f;
    return dist;
}

/* 0x800A5D20
 * Light that applies at a position: the default light when the table is
 * empty; otherwise the active light with the smallest non-negative
 * MBLightDistance, or, when no light is in range, the last active light
 * tested while the best distance was still negative.  0 when no light is
 * active. */
gaddr MBLightSelect(const float *pos)
{
    GDL_SAVED_OWN(0x001F0000u); /* raw SW/LW: s0 s1 s2 s3 s4 (saved_width_own.py) */
    float best = -1.0f;
    gaddr best_light = 0;
    gaddr light;
    int32_t i;

    if (GVAR(int32_t, G_MB_LIGHT_COUNT) == 0)
        return G_MB_DEFAULT_LIGHT;
    light = G_MB_LIGHTS;
    for (i = 0; i < GVAR(int32_t, G_MB_LIGHT_COUNT); i++, light += 0x40) {
        const MBLight *l = GPTR(const MBLight, light);
        float dist;

        if (!(l->flags & MB_LIGHT_ACTIVE))
            continue;
        dist = MBLightDistance(l, pos);
        if (best_light == 0 || gfp_lt(best, 0.0f, 0x800A5DA4u)) {
            best = dist;
            best_light = light;
        } else if (gfp_le(0.0f, dist, 0x800A5DB0u) && gfp_lt(dist, best, 0x800A5DBCu)) {
            best = dist;
            best_light = light;
        }
    }
    return best_light;
}

/* 0x800A5E10
 * Clear the light table, set up the default light (directional, default
 * direction, intensity 0.5, no range) and the default shading constants. */
void MBLightsInit(void)
{
    MBLight *l = GPTR(MBLight, G_MB_LIGHTS);
    int32_t i, k;

    for (i = 0; i < 16; i++, l++) {
        l->flags = 0;
        for (k = 0; k < 3; k++) {
            *(uint32_t *)&l->pos[k] = 0;
            *(uint32_t *)&l->pos_local[k] = 0;
            *(uint32_t *)&l->dir[k] = 0;
            *(uint32_t *)&l->dir_local[k] = 0;
        }
        l->intensity = 0.5f;
        l->range = -1.0f;
    }
    GVAR(int32_t, G_MB_LIGHT_COUNT) = 0;
    MBLightInit(G_MB_DEFAULT_LIGHT, 0, 0, 0.5f, -1.0f, 1);
    MBSetShadeLitScale(1.0f);
    MBSetShadeLitOffset(gdl_bits_float(0x3ECCCCCDu)); /* 0.4 */
    MBSetShadePrelitScale(1.0f);
    MBSetShadePrelitOffset(gdl_bits_float(0x3ECCCCCDu));
    MBSetType7Color1(1.0f);
    MBSetType7Color0(0.0f);
    MBSetShadeFlatB(0.0f);
    MBSetShadeFlatA(1.0f);
    MBSetShade4EBC(1.0f);
}

/* 0x800A5F34
 * Bring the lights into the space of a 3x4 matrix (object or camera space):
 * direction and position of every non-directional light are taken through
 * the inverse rotation, the position relative to the matrix translation.
 * The effective intensity of every light is its intensity times the ambient
 * scale of the current view.  With an empty table only the default light is
 * rescaled. */
void MBLightsToView(const float *matrix)
{
    GDL_SAVED_OWN(0x00FF0000u); /* raw SW/LW: s0 s1 s2 s3 s4 s5 s6 s7 (saved_width_own.py) */
    MBLight *l;
    int32_t i;

    if (GVAR(int32_t, G_MB_LIGHT_COUNT) == 0) {
        l = GPTR(MBLight, G_MB_DEFAULT_LIGHT);
        l->intensity_scaled = l->intensity * GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW))->ambient_scale;
        return;
    }
    l = GPTR(MBLight, G_MB_LIGHTS);
    for (i = 0; i < GVAR(int32_t, G_MB_LIGHT_COUNT); i++, l++) {
        if (!(l->flags & MB_LIGHT_DIRECTIONAL)) {
            float rel[3];

            MatRotateVecInverse(l->dir, l->dir_local, matrix);
            rel[0] = l->pos[0] - matrix[9];
            rel[1] = l->pos[1] - matrix[10];
            rel[2] = l->pos[2] - matrix[11];
            MatRotateVecInverse(rel, l->pos_local, matrix);
        }
        l->intensity_scaled = l->intensity * GPTR(const MBView, GVAR(gaddr, G_MB_CUR_VIEW))->ambient_scale;
    }
}

/* 0x800A5A60
 * Set a light's direction: world direction from dir, normalised in place,
 * object-space copy equal to it; the light becomes active and directional or
 * not as given.  (MBLightInit without the position and the intensity.) */
void MBLightSetDirection(MBLight *light, const float *dir, int32_t directional)
{
    GDL_SAVED_OWN(0x00030000u); /* raw SW/LW: s0 s1 (saved_width_own.py) */
    uint32_t flags;
    float x, y, z;

    light->dir[0] = dir[0];
    light->dir[1] = dir[1];
    light->dir[2] = dir[2];
    VecNormalizeApprox(light->dir);
    x = light->dir[0]; y = light->dir[1]; z = light->dir[2];
    flags = light->flags;
    light->dir_local[0] = x; light->dir_local[1] = y; light->dir_local[2] = z;
    light->flags = flags | MB_LIGHT_ACTIVE;
    if (directional == 0)
        light->flags = (flags | MB_LIGHT_ACTIVE) & ~MB_LIGHT_DIRECTIONAL;
    else
        light->flags = flags | MB_LIGHT_ACTIVE | MB_LIGHT_DIRECTIONAL;
}
