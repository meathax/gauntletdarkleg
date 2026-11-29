/* Level presentation helpers at the end of the collision module: clear colour
 * and the level's light.  They only forward to the MB renderer (core_shade.c,
 * core_light.c). */
#include "gdl_fp.h"
#include "collision.h"
#include "engine/mb_core.h"

/* 0x80079D84
 * Set the frame-buffer clear colour from a packed 0xRRGGBB value.  (The
 * original also copies a constant (1, 1, 1) at 0x8012E3F4 into its frame and
 * never uses it.) */
void LevelSetClearColor(uint32_t rgb)
{
    MBSetClearColor((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

/* 0x80079DD4
 * Add the default level light: a directional light at the origin vector
 * G_LEVEL_LIGHT_POS with the direction stored at G_LEVEL_DEFAULT_LIGHT_DIR
 * (-0.3, -1.4, 1), intensity 0.5, no range.  Returns the light record (0 when
 * the table is full), as MBLightAdd. */
gaddr LevelAddDefaultLight(void)
{
    const float *src = GPTR(float, G_LEVEL_DEFAULT_LIGHT_DIR);
    float dir[3];

    dir[0] = src[0];
    dir[1] = src[1];
    dir[2] = src[2];
    return MBLightAdd(GPTR(float, G_LEVEL_LIGHT_POS), dir, 0.5f, -1.0f, 1);
}

/* 0x80079E28
 * Add a level light along `dir` with the given intensity, at G_LEVEL_LIGHT_POS,
 * without range and with the directional flag clear (the default light sets
 * it); a zero vector (either sign of zero in
 * every component) selects the default light instead and ignores the
 * intensity.  Returns the light record, as MBLightAdd. */
gaddr LevelAddLight(const float *dir, float intensity)
{
    if (dir[0] == 0.0f && dir[1] == 0.0f && dir[2] == 0.0f)
        return LevelAddDefaultLight();
    return MBLightAdd(GPTR(float, G_LEVEL_LIGHT_POS), dir, intensity, -1.0f, 0);
}
