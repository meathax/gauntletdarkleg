#include "select3d_scene.h"
#include "hero_perform.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace gdl::select3d {

void build_stage_frame(HeroStore& store, FileSource& files, const Request::Column columns[4], float game_w, bool new_models, scene::SceneFrame& f, int shown[4],
                       scene::HeroPerformer* performer) {
    const Stage st = make_stage(5.6f);
    stage_state(f.state);
    // key light from the upper left and in front (view space: x right, y up, z into the picture)
    const float L[3] = {0.42f, -0.80f, 0.43f};
    const float n = std::sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
    for (int k = 0; k < 3; ++k) f.state.light_vec[k] = L[k] / n;
    const float band_h = kBandBottom - kBandTop;
    scene::ViewState& v = f.view;
    v.active = 1;
    v.xscale = st.xscale * game_w / 512.0f; v.yscale = st.yscale * 384.0f / band_h;
    v.xcenter = st.xcenter;   // the renderer adds (game_w - 512) / 2 for a target wider than 4:3
    v.ycenter = (st.ycenter - (384.0f - kBandBottom)) * 384.0f / band_h;
    v.near_z = 1.0f; v.far_z = 1e6f; v.width = game_w; v.height = 384.0f;
    v.clip_xmin = 0; v.clip_xmax = 512; v.clip_ymin = 0; v.clip_ymax = 384;
    stage_camera(st, 0.0f, 0.0f, v.view_matrix, v.cam_matrix);
    f.heroes_valid = true;
    for (int p = 0; p < 4; ++p) {
        const Request::Column& c = columns[p];
        shown[p] = -1;
        if (c.pose.cls < 0) { store.bind_player(p, nullptr); continue; }
        f.state.game_time = std::max(f.state.game_time, float(c.pose.anim_time));
        HeroRig* rig = store.hero(files, c.pose.cls, c.colour, c.level, c.skin);
        if (!rig) { store.bind_player(p, nullptr); continue; }
        store.bind_player(p, rig);
        const bool showcase = !c.pose.raw && new_models && c.skin.empty();
        int seq = rig->idle_seq;
        double at = showcase ? showcase_time(c.pose, p) : c.pose.anim_time;
        if (!showcase && c.pose.victory && rig->victory_seq >= 0) {
            // the chosen flourish: the game's own VICTORY sequence once, then the idle loop again
            const auto& vs = rig->seqs[size_t(rig->victory_seq)];
            if (at * vs.fps < vs.frames - 1) seq = rig->victory_seq;
            else at -= double(vs.frames - 1) / vs.fps;
        }
        const auto& sq = rig->seqs[size_t(seq)];
        double frame = at * sq.fps;
        if (seq == rig->idle_seq && sq.frames > 1) frame = std::fmod(frame, double(sq.frames - 1));
        else frame = std::min(frame, double(std::max(0, sq.frames - 1)));
        // the heroes face -z in their own space; the camera looks along +z
        Framing framing = c.pose.raw ? Framing{} : class_framing(c.pose.cls, showcase);
        if (showcase) {
            // Allow for the blue Wizard's robe, green Dwarf's gauntlet
            // and the yellow/blue Tigress tails without changing stature.
            if (c.pose.cls == 2 && c.colour == 1) framing.shift -= 3;
            if (c.pose.cls == 4 && c.colour == 3) framing.shift -= 1;
            if (c.pose.cls == 11 && (c.colour == 0 || c.colour == 1)) framing.shift -= 2;
            framing.turn *= 1.0f - 0.10f * c.pose.flare;
        }
        // Right-stick yaw rotates the hero about the same planted pivot at every angle.
        const float floor = showcase ? feet_world_y(st) + (st.feet_row - kShowcaseFloor) / st.units_px : feet_world_y(st);
        const float origin = floor - framing.sole_offset / st.units_px - rig->bounds_min[1] * framing.scale;
        const float yaw = c.pose.yaw + framing.turn * 0.0174532925f + 3.14159265f, s = framing.scale;
        const float cy = std::cos(yaw) * s, sy = std::sin(yaw) * s;
        const scene::Mat34 place{cy, 0, -sy, 0, s, 0, sy, 0, cy,
                                 column_world_x(st, p) + framing.shift / st.units_px, origin, 0.0f};
        store.pose(*rig, seq, float(frame), place);
        bool performed = false;
        if (performer && new_models && c.skin.empty()) { // the arcade's models keep the arcade's animation
            scene::HeroClock clock;
            clock.seq = seq; clock.frame = float(frame); clock.frames = float(std::max(1, int(sq.frames)));
            clock.tick = sq.fps > 0 ? float(1.0 / sq.fps) : 1 / 30.f;
            clock.now = float(c.pose.clock); clock.start = clock.now - clock.frame * clock.tick; clock.blend_end = clock.start;
            performed = store.perform(*performer, unsigned(p), *rig, clock);
        }
        if (showcase) {
            auto gesture = showcase_salute(c.pose);
            // The Archer's READY keys aim down the bow. Bring her gaze up
            // for the column, keeping the same nod relative to that stance.
            if (c.pose.cls == 3) gesture.head -= 8.0f;
            if (gesture.chest || gesture.head)
                store.salute(*rig, gesture.chest, gesture.head, c.pose.yaw + framing.turn * 0.0174532925f);
        }
        // Where the hero stands: cloth and hair fall to this floor, and the light in the player's colour follows him.
        scene::SceneHero& at_stage = f.heroes[p];
        at_stage.present = 1; at_stage.slot = uint8_t(p); at_stage.kind = int8_t(c.pose.cls & 7); at_stage.character = int8_t(c.pose.cls);
        at_stage.state = 1; at_stage.node = rig->player_node; at_stage.health = 500; at_stage.performed = performed;
        at_stage.height = rig->height * .5f;   // the record's body height: about half a model's
        at_stage.feet[0] = place[9]; at_stage.feet[1] = floor; at_stage.feet[2] = place[11];
        const size_t first = f.objects.size();
        store.collect(*rig, v.view_matrix, v.cam_matrix, f.objects);
        // the flourish also brightens the hero with the game's own node brightness (+0xE, as hit flashes do)
        const int16_t bright = int16_t(std::lround(70.0f * std::clamp(c.pose.flare, 0.0f, 1.0f)));
        for (size_t i = first; i < f.objects.size(); ++i) f.objects[i].bright = bright;
        shown[p] = c.pose.cls;
    }
    scene::rebuild_draw_order(f);
}

} // namespace gdl::select3d
