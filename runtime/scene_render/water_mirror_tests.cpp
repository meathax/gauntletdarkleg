#include "scene_water_view.h"
#include "scene_interp.h"
#include <cstdio>

using namespace gdl::scene;
using gdl::scene_render::mirror_intersects;

int main() {
    int failures = 0;
    auto check = [&](bool ok, const char* message) {
        if (!ok) { std::fprintf(stderr, "FAIL %s\n", message); ++failures; }
    };
    auto frame = [](uint64_t serial) {
        SceneFrame f;
        f.serial = serial;
        f.state.game_state = 0x400F;
        f.state.fields = 2;
        f.view.active = 1;
        f.view.hfov = 1.0f;
        f.view.cam_matrix = f.view.view_matrix = Mat34{1,0,0,0,1,0,0,0,1,0,0,0};
        return f;
    };
    auto object = [](uint32_t node, float x) {
        SceneObject o;
        o.node = node;
        o.world = o.model_view = o.mv_raw = Mat34{1,0,0,0,1,0,0,0,1,x,0,0};
        return o;
    };
    SceneFrame a, b, out;
    SceneInterpolator interp;
    // A water-only capture at arcade distance must not turn the rest of the
    // level into main-view draws. Wide culling still needs its candidates.
    a = frame(50);
    auto visible = object(1, 1);
    visible.vis = 0x10;
    auto hidden = object(2, 2);
    hidden.lodrec = 0x100;
    hidden.deferred = true;
    a.objects = {hidden, visible, object(3, 3)};
    a.retain_water_world(true);
    check(a.objects.size() == 1 && a.objects[0].node == 1 && a.draw_order.size() == 1 && a.draw_order[0] == 0,
          "reflection candidates stay outside the main draw order");
    check(a.water_world && a.water_world->size() == 1 && a.water_world->front().node == 2,
          "hidden cutouts survive and invalid meshes are ignored");
    b = frame(51);
    hidden.world[9] = 9;
    b.objects = {visible, hidden};
    b.retain_water_world(false);
    check(b.objects.size() == 2 && b.water_world && b.water_world->size() == 1,
          "preserving reflection models leaves wide-cull candidates available");
    b.objects.pop_back();
    interp.interpolate(a, b, 0.25f, out);
    check(out.water_world == a.water_world, "first half retains A's offscreen poses");
    interp.interpolate(a, b, 0.75f, out);
    check(out.water_world == b.water_world, "second half retains B's offscreen poses");
    out.clear();
    check(!out.water_world, "a reused frame releases the previous level's reflection models");

    // Camera five units above the pool looking down 45 degrees. The top
    // of the tower is above the screen, its reflection is dead centre.
    ViewState v{};
    constexpr float c = 0.70710678f;
    v.view_matrix = Mat34{1,0,0,0,c,-c,0,c,c,0,-5*c,5*c};
    v.cam_matrix = mat_rigid_inverse(v.view_matrix);
    v.xcenter = 256; v.ycenter = 192; v.xscale = v.yscale = 384; v.near_z = 1;
    auto tower = object(4, 0);
    tower.world[10] = 7; tower.world[11] = 12;
    float q[3];
    mat_xform(v.view_matrix, &tower.world[9], q);
    check(q[1] * v.yscale > q[2] * v.ycenter && mirror_intersects(v, tower, 0, 512),
          "a model above the screen is visible in the pool");
    check(!mirror_intersects(v, tower, 9, 512), "the same model is under a higher pool");
    tower.world[9] = 15;
    check(!mirror_intersects(v, tower, 0, 512) && mirror_intersects(v, tower, 0, 768),
          "horizontal visibility follows the pane aspect");
    tower.world[9] = 0; tower.world[11] = -30;
    check(!mirror_intersects(v, tower, 0, 512), "objects behind the reflected camera stay culled");
    using gdl::scene_render::MirrorBounds;
    using gdl::scene_render::mirror_bounds;
    auto rejected = [&](const MirrorBounds& box, float width = 512) {
        return outside_mirror(box, v, 0, width, 1.0f/1920, 1.0f/1080);
    };
    const float centre[3] = {0, 7, 12}, half[3] = {0.2f, 0.2f, 0.2f};
    check(!rejected(mirror_bounds(centre, half, v.view_matrix)),
          "the tower's lightmapped batch stays visible in the mirror alone");
    check(!rejected(MirrorBounds{}), "unknown bounds never discard an animated draw");
    v.cam_matrix = v.view_matrix = frame(0).view.cam_matrix;
    check(rejected({{0,-3,10},{1,1,1}}) && !rejected({{0,-1,10},{1,2,1}}),
          "reject submerged batches but keep triangles crossing the waterline");
    check(rejected({{0,0,-2},{1,1,1}}) && !rejected({{0,0,0},{1,1,2}}),
          "the whole reflected box must be behind the near plane");
    check(!rejected({{7,0,10},{0,0,0}}), "retain the mirror's extra border for ripples");
    const MirrorBounds edge{{9,0,10},{0.1f,0.1f,0.1f}};
    check(rejected(edge) && !rejected(edge, 768), "batch clipping respects widescreen");
    const Mat34 scaled{0,1,0,-3,0,0,0,0,1,9,0,10};
    const float origin[3]{}, unit[3]{1,1,1};
    check(!rejected(mirror_bounds(origin, unit, scaled)),
          "rotation and nonuniform scale can bring an offscreen corner into view");
    if (!failures) std::puts("Water mirror tests passed");
    return failures ? 1 : 0;
}
