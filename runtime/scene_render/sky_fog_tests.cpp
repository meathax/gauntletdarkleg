// Host check of the height fog / aerial perspective contract (scene_sky.h, scene_sky_shaders.h sky_aerial): the fog never touches the
// playfield and never exceeds the realm's cap, in every realm, tier and draw-distance mode. A mirror of the shader's optical depth
// (worst case: the bank noise at its maximum) over the constants SkyPass::make_constants hands the GPU.
//   gdl_sky_fog_tests          exit status 0 = pass
#include "scene_sky.h"

#include <cstdio>

using namespace gdl::scene_render;

namespace {
float layer_od(float h0, float dy, float len, float k) {
    const float dh = dy * len * k;
    const float rel = std::fabs(dh) > 1e-3f ? (1.0f - std::exp(-dh)) / dh : 1.0f - 0.5f * dh;
    return std::exp(-std::max(h0 * k, -1.5f)) * len * std::max(rel, 0.0f);
}
// largest channel opacity of the fog on a surface `dist` away (in world units) along elevation dy, camera cam_h above the floor
float opacity(const SkyConstants& k, float dist, float dy, float cam_h) {
    const float start = k.haze_tint[3];
    const float len = std::max(dist - start, 0.0f);
    const float h0 = (cam_h + dy * std::min(dist, start));
    const float fw0 = len / (len + 2.0f / k.screen[3]);
    const float fw = fw0 * fw0;
    const float oda = (1.0f - k.fogp[0]) * layer_od(h0, dy, len, 0.4f * k.screen[3]);
    const float odg = k.fogp[0] * layer_od(h0, dy, len, k.haze[1]) * (1.0f + k.fogp[2]);          // bank noise at its peak
    float worst = 0.0f;
    for (int c = 0; c < 3; ++c) {
        const float od = k.haze[0] * fw * (oda * k.haze_tint[c] + odg);
        worst = std::max(worst, std::min(1.0f - std::exp(-od), k.haze[3]));
    }
    return worst;
}
int failures = 0;
void check(bool ok, const char* what, int realm, int quality, bool max_mode, float value) {
    if (ok) return;
    ++failures;
    std::printf("FAIL realm %d quality %d %s: %s (%.4f)\n", realm, quality, max_mode ? "draw max" : "arcade distance", what, value);
}
} // namespace

int main() {
    for (int realm = 1; realm <= 12; ++realm)
        for (int quality = 1; quality <= 2; ++quality)
            for (int max_mode = 0; max_mode <= 1; ++max_mode)
                for (int game_fog = 0; game_fog <= 1; ++game_fog) {
                    SkyFrame f;
                    f.view_to_world[0] = f.view_to_world[5] = f.view_to_world[10] = 1.0f;
                    f.ref_depth = 40.0f; f.floor_y = 0.0f; f.has_floor = true; f.realm = realm;
                    f.game_fog = game_fog != 0; f.distance_max = max_mode != 0;
                    f.view_to_world[7] = 0.8f * f.ref_depth;
                    const SkyConstants k = SkyPass::make_constants(f, quality, 2560, 1440);
                    const float ref = 1.0f / k.screen[3];
                    float worst_near = 0.0f, worst_play = 0.0f, worst_all = 0.0f, worst_start = 1.0f;
                    for (float cam_h : {0.3f, 0.8f, 1.5f})
                        for (float dy = -1.0f; dy <= 0.3f; dy += 0.05f) {
                            for (float d = 0.1f; d <= 60.0f; d += 0.1f) {
                                const float o = opacity(k, d * ref, dy, cam_h * ref);
                                if (d <= 1.3f) worst_near = std::max(worst_near, o);          // inside the playfield (it ends at 1.4 reference depths in draw max, 2 otherwise)
                                if (d <= 1.9f) worst_play = std::max(worst_play, o);          // enemies at the far edge of the arena
                                worst_all = std::max(worst_all, o);
                            }
                        }
                    (void)worst_start;
                    check(worst_near == 0.0f, "fog inside the playfield (<= 1.3 reference depths)", realm, quality, max_mode, worst_near);
                    check(worst_play <= 0.02f, "fog on enemies at the arena's far edge (<= 1.9 reference depths) stays under 2 percent", realm, quality, max_mode, worst_play);
                    check(worst_all <= 0.30f + 1e-4f, "fog opacity cap", realm, quality, max_mode, worst_all);
                }
    // the level-change reset: realm keys differ, constants follow the new realm at once
    {
        SkyFrame a, b;
        a.view_to_world[0] = a.view_to_world[5] = a.view_to_world[10] = 1.0f; b = a;
        a.realm = 3; b.realm = 9;
        const SkyConstants ka = SkyPass::make_constants(a, 2, 1920, 1080), kb = SkyPass::make_constants(b, 2, 1920, 1080);
        check(std::fabs(ka.fogm[0] - kb.fogm[0]) > 0.1f, "realm mood colours differ (desert / ice)", 3, 2, false, ka.fogm[0] - kb.fogm[0]);
        check(ka.haze[3] <= 0.30f && kb.haze[3] <= 0.30f, "caps", 3, 2, false, ka.haze[3]);
    }
    std::printf(failures ? "sky fog tests: %d failures\n" : "sky fog tests: all passed\n", failures);
    return failures ? 1 : 0;
}
