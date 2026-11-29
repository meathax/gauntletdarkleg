// Deterministic tests of the ray-traced world admission rule (rt_world_policy.h). No GPU. Exit code 0 = pass.
//   gdl_rt_world_tests
// 1. a caster in a widescreen side strip is admitted, and the 4:3 view does not admit it (the sphere alone missed it);
// 2. a caster that leaves the screen sideways stays in the structure for as long as it can shadow what is shown, and
//    leaves exactly once (no add / drop alternation);
// 3. a camera that jitters across the radius boundary toggles the object every frame without hysteresis and never with it;
// 4. the admitted region is bounded (the structure stays finite) and grows with the aspect ratio.
#include "rt_world_policy.h"

#include <cstdio>

using namespace gdl::scene_render;

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++g_fail; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static gdl::scene::ViewState arcade_view() {
    gdl::scene::ViewState v;
    v.xscale = 512.0f; v.yscale = 512.0f; v.xcenter = 256.0f; v.ycenter = 192.0f;
    v.tan_h = 0.5f; v.tan_v = 0.375f;
    v.clip_xmin = 0.0f; v.clip_xmax = 512.0f; v.clip_ymin = 0.0f; v.clip_ymax = 384.0f;
    v.near_z = 1.0f;
    return v;
}

int main() {
    const gdl::scene::ViewState v = arcade_view();
    constexpr float R = 140.0f;
    const rtw::Region g43 = rtw::make_region(v, 4.0f / 3.0f, R), g169 = rtw::make_region(v, 16.0f / 9.0f, R), g329 = rtw::make_region(v, 32.0f / 9.0f, R);
    CHECK(std::abs(g43.tl - 0.5f) < 1e-4f && g43.tt > 0.37f, "4:3 tangents %f %f", g43.tl, g43.tt);
    CHECK(g169.tl > 0.66f && g329.tl > 1.33f && g329.tr > 1.33f, "wide tangents %f %f", g169.tl, g329.tl);

    // 1. side strip
    const float strip[3] = {-200.0f, 0.0f, 130.0f};      // 238 units from the eye: outside the sphere
    CHECK(!rtw::relevant(g43, strip, 5.0f), "4:3 view must not admit the side-strip caster");
    CHECK(rtw::relevant(g329, strip, 5.0f), "32:9 view must admit the side-strip caster");
    const float far_strip[3] = {-200.0f, 0.0f, 400.0f};  // beyond the depth limit of the volume part
    CHECK(!rtw::relevant(g329, far_strip, 5.0f), "beyond the depth limit nothing is admitted");

    // 1b. light sweep: a tall caster beside the eye (outside the sphere and every margin) shadows the picture when the key light
    //     lies toward it; without the sweep (no light) it is not admitted, and a light on the far side does not admit it either
    {
        const float toward_left[3] = {-1.0f, 0.0f, 0.0f}, toward_right[3] = {1.0f, 0.0f, 0.0f};
        const rtw::Region sl = rtw::make_region(v, 32.0f / 9.0f, R, 1.0f, toward_left), sr = rtw::make_region(v, 32.0f / 9.0f, R, 1.0f, toward_right);
        const float beside[3] = {-170.0f, 0.0f, 10.0f};
        CHECK(!rtw::relevant(g329, beside, 30.0f), "no light, no sweep: the caster beside the eye is not admitted");
        CHECK(rtw::relevant(sl, beside, 30.0f), "light toward the caster: admitted");
        CHECK(!rtw::relevant(sr, beside, 30.0f), "light on the other side: it cannot shadow the view");
        CHECK(!rtw::relevant(sl, beside, 1.0f), "a small prop that far away shadows nothing in view: not admitted (its sweep is short)");
    }
    // 1c. the key light derivation matches the shader constants: a flat horizon light is lifted to 35 degrees above the horizon
    {
        gdl::scene::Mat34 id{}; id[0] = id[4] = id[8] = 1.0f;
        const float lv[3] = {1.0f, 0.0f, 0.0f}, cy[3] = {0.0f, 1.0f, 0.0f};
        float out[3];
        rtw::key_light_view(lv, id, cy, out);
        CHECK(std::abs(out[1] - 0.574f) < 1e-3f && std::abs(out[0] * out[0] + out[1] * out[1] + out[2] * out[2] - 1.0f) < 1e-3f, "key light %f %f %f", out[0], out[1], out[2]);
    }

    // 2. a caster walks out of the screen to the left at 1 unit per frame, 16:9, at depth 150 (outside the sphere)
    {
        const rtw::Region strict = g169, relaxed = rtw::make_region(v, 16.0f / 9.0f, R, rtw::kRelaxed);
        bool resident = true;           // it was on screen: drawn
        int transitions = 0, frames_kept_outside = 0, last = 1;
        for (int f = 0; f < 600; ++f) {
            const float c[3] = {-60.0f - f * 1.0f, 0.0f, 150.0f};
            const bool in = rtw::admit(strict, relaxed, resident, c, 4.0f);
            if (in != (last != 0)) ++transitions;
            last = in ? 1 : 0;
            resident = in;
            const bool on_screen = (c[0] + c[2] * g169.tl) * g169.cl > 0.0f;
            if (in && !on_screen) ++frames_kept_outside;
        }
        CHECK(transitions == 1, "leaving caster must be dropped exactly once, got %d transitions", transitions);
        CHECK(frames_kept_outside >= 30, "caster must keep shadowing for a while after it leaves the view (%d frames)", frames_kept_outside);
        CHECK(last == 0, "a caster far outside must be dropped");
        std::printf("leaving caster: kept %d frames after leaving the screen, %d transition(s)\n", frames_kept_outside, transitions);
    }

    // 3. jitter across the sphere boundary (object behind the eye: no volume part)
    {
        const rtw::Region strict = g43, relaxed = rtw::make_region(v, 4.0f / 3.0f, R, rtw::kRelaxed);
        int toggles_plain = 0, toggles_hyst = 0;
        bool prev_plain = false, prev_hyst = false, resident = false;
        for (int f = 0; f < 240; ++f) {
            const float c[3] = {0.0f, 0.0f, -(R + ((f & 1) ? 0.5f : -0.5f))};   // +-0.5 unit around the radius
            const bool plain = rtw::relevant(strict, c, 0.0f);
            const bool hyst = rtw::admit(strict, relaxed, resident, c, 0.0f);
            if (f > 0 && plain != prev_plain) ++toggles_plain;
            if (f > 0 && hyst != prev_hyst) ++toggles_hyst;
            prev_plain = plain; prev_hyst = hyst; resident = hyst;
        }
        CHECK(toggles_plain >= 200, "without hysteresis the jittering object toggles every frame (%d)", toggles_plain);
        CHECK(toggles_hyst <= 1, "with hysteresis it toggles at most once (%d)", toggles_hyst);
        std::printf("jitter toggles over 240 frames: plain %d, hysteresis %d\n", toggles_plain, toggles_hyst);
    }
    // 4. bounded and aspect dependent
    {
        int n43 = 0, n329 = 0;
        for (int x = -600; x <= 600; x += 20) for (int z = -300; z <= 700; z += 20) {
            const float c[3] = {static_cast<float>(x), 0.0f, static_cast<float>(z)};
            n43 += rtw::relevant(g43, c, 0.0f); n329 += rtw::relevant(g329, c, 0.0f);
        }
        CHECK(n329 > n43 && n329 < 2000, "grid counts %d / %d", n43, n329);
        std::printf("grid cells admitted (20 unit grid): 4:3 %d, 32:9 %d\n", n43, n329);
    }
    std::printf(g_fail ? "FAILED (%d)\n" : "PASS\n", g_fail);
    return g_fail ? 1 : 0;
}
