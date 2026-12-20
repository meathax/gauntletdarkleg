// SceneDriver: captures in, displayed frames out. See scene_driver.h and docs/scene_render.md section 12.
#include "scene_driver.h"
#include "camera_rig_signal.h"
#include "split_view.h"
#include "scene_draw_distance.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace gdl::scene_render {

using namespace gdl::scene;

namespace {
inline uint64_t origin_key(uint64_t serial, int index) { return ((serial + 1) << 16) | static_cast<uint64_t>(index & 0xFFFF); }
}

void object_origins(const SceneFrame& f, const std::vector<ObjectInterpInfo>* info, uint64_t serial_a, uint64_t serial_b,
                    std::vector<ObjectOrigin>& out) {
    out.resize(f.objects.size());
    for (size_t i = 0; i < f.objects.size(); ++i) {
        ObjectOrigin o;
        o.node = f.objects[i].node;
        o.generation = f.objects[i].generation;
        if (info && i < info->size()) {
            if ((*info)[i].index_a >= 0) o.key_a = origin_key(serial_a, (*info)[i].index_a);
            if ((*info)[i].index_b >= 0) o.key_b = origin_key(serial_b, (*info)[i].index_b);
        } else {
            o.key_b = origin_key(serial_b, static_cast<int>(i));
        }
        out[i] = o;
    }
}

uint32_t pair_with_previous(const std::vector<ObjectOrigin>& cur, const std::vector<ObjectOrigin>& prev, std::vector<int>& index) {
    // Once per displayed frame on the presenter thread: sorted (key, index) tables in reused storage instead of three
    // hash maps rebuilt with one node allocation per object. A key held by several objects resolves to the lowest
    // index, as the first emplace() into a map did.
    using Entry = std::pair<uint64_t, int>;
    static thread_local std::vector<Entry> map_a, map_b, map_node;
    map_a.clear(); map_b.clear(); map_node.clear();
    for (size_t i = 0; i < prev.size(); ++i) {
        const ObjectOrigin& o = prev[i];
        if (o.key_a) map_a.emplace_back(o.key_a, static_cast<int>(i));
        if (o.key_b) map_b.emplace_back(o.key_b, static_cast<int>(i));
        map_node.emplace_back((static_cast<uint64_t>(o.node) << 32) | o.generation, static_cast<int>(i));
    }
    std::sort(map_a.begin(), map_a.end()); std::sort(map_b.begin(), map_b.end()); std::sort(map_node.begin(), map_node.end());
    auto find = [](const std::vector<Entry>& m, uint64_t key) {
        if (!key) return -1;
        const auto it = std::lower_bound(m.begin(), m.end(), key, [](const Entry& e, uint64_t k) { return e.first < k; });
        return it != m.end() && it->first == key ? it->second : -1;
    };
    index.assign(cur.size(), -1);
    uint32_t found = 0;
    for (size_t i = 0; i < cur.size(); ++i) {
        const ObjectOrigin& o = cur[i];
        int j = find(map_b, o.key_b);                  // same capture on the newer side (same pair, or the same single capture)
        if (j < 0) j = find(map_b, o.key_a);           // this pair starts where the previous one ended
        if (j < 0) j = find(map_a, o.key_a);           // same pair, object only in A
        if (j < 0) j = find(map_a, o.key_b);
        if (j < 0) j = find(map_node, (static_cast<uint64_t>(o.node) << 32) | o.generation);   // consecutive single captures
        index[i] = j;
        if (j >= 0) ++found;
    }
    return found;
}

SceneDriver::SceneDriver(SceneRenderer* renderer, const DriverOptions& options) : renderer_(renderer), opt_(options) {
    for (Held& h : held_) h.frame.reserve_default();
    cur_.reserve_default(); prev_.reserve_default(); scratch_.reserve_default();
}

void SceneDriver::reset() {
    count_ = 0;
    pending_gap_ = false;
    cut_ab_ = cut_ha_ = 0;
    boundaries_.clear();
    have_prev_ = cur_valid_ = false;
    hit_reactor_.reset();
    for(auto& eye:first_person_)eye.reset();
    for(auto& eye:previous_eye_)eye.reset();
    fp::active.store(0);
    fp::available.store(0);
    content_ = -1e300;
    last_seq_a_ = last_seq_b_ = 0;
    last_t_ = -1.0f;
    last_kind_ = 0;
}

void SceneDriver::submit(const SceneFrame& frame, uint64_t sequence, uint32_t vbl_count, uint32_t gaps_before, const GuestRam* ram,
                         uint32_t prev_present_vbl) {
    ++stats_.submitted;
    if (count_ > 0 && prev_present_vbl && opt_.use_present_time) {
        // the capture submitted before this one was shown at that field
        Held& b = held(0);
        present_offset_ = static_cast<double>(prev_present_vbl) - static_cast<double>(b.vbl);
        b.time = prev_present_vbl;
    }
    if (count_ > 0) {
        const Held& b = held(0);
        if (gaps_before != 0 || vbl_count - b.vbl > opt_.gap_fields || frame.serial != b.frame.serial + 1) {
            // frames were presented between the two captures that did not pass the capture point:
            // nothing pairs across it, the older captures are of no use any more
            ++stats_.gaps;
            if (renderer_) renderer_->rt_world_gap();
            count_ = 0;
            pending_gap_ = true;
            boundaries_.clear();
            content_ = -1e300;
        }
    }
    newest_ = (newest_ + 1) % 3;
    Held& h = held(0);
    h.frame = frame;
    h.sequence = sequence;
    h.vbl = vbl_count;
    h.time = static_cast<double>(vbl_count) + present_offset_;
    arrived_ = true;
    if (opt_.rt_world_radius > 0.0f) collect_rt_world(ram, h.frame, opt_.rt_world_radius, opt_.rt_world_max, false, opt_.aspect);
    if (opt_.draw_distance > 0 && ram) {
        select_draw_distance(*ram, h.frame, opt_.wide_cull ? opt_.aspect : 4.0f / 3.0f, opt_.wide_cull ? opt_.cull_margin : 1.0f, opt_.wide_cull && opt_.fill_hud_band,
                             opt_.draw_distance);
    } else if (opt_.wide_cull && ram) {
        select_wide(*ram, h.frame, opt_.aspect, nullptr, opt_.cull_margin, opt_.fill_hud_band);
    } else {
        // a capture made with include_culled carries the objects the game culled; without the port-side
        // cull only what the game drew is kept (the renderer draws every object it is given)
        size_t w = 0;
        for (size_t i = 0; i < h.frame.objects.size(); ++i)
            if (h.frame.objects[i].vis & 0x10) { if (w != i) h.frame.objects[w] = h.frame.objects[i]; ++w; }
        if (w != h.frame.objects.size()) { h.frame.objects.resize(w); rebuild_draw_order(h.frame); }
    }
    count_ = std::min<uint32_t>(count_ + 1, 3);
    cut_ha_ = cut_ab_;
    cut_ab_ = 0;
    if (count_ >= 2) evaluate_pair();
}

// Once per pair of consecutive captures: the whole-frame exclusion test and the per-object rules.
void SceneDriver::evaluate_pair() {
    const Held &a = held(1), &b = held(0);
    pair_interp_.options = opt_.interp;
    pair_interp_.options.require_consecutive = true;
    ++stats_.pairs;
    // Fast path for live rendering when tracing is off: compute cut reasons directly without building a full
    // interpolated SceneFrame (which otherwise deep-copies GoreState and interpolates every object on every capture).
    // The cut bits are the same (interpolate() takes them from cut_reasons()), but object_kind, exclude_reason and
    // one_sided_in_view are only counted on the full path: GDL_SCENE_PAIR_STATS=1 (or GDL_SCENE_TRACE) selects it for
    // diagnostics and benchmark reports, at the cost of one interpolation per capture on the presenter thread.
    static const bool full_pair = std::getenv("GDL_SCENE_TRACE") != nullptr ||
                                  (std::getenv("GDL_SCENE_PAIR_STATS") && std::atoi(std::getenv("GDL_SCENE_PAIR_STATS")) != 0);
    if (renderer_ && !full_pair) {
        cut_ab_ = pair_interp_.cut_reasons(a.frame, b.frame);
        if (cut_ab_) {
            ++stats_.pairs_cut;
            for (int k = 0; k < 10; ++k) if (cut_ab_ & (1u << k)) ++stats_.cut_reason[k];
            boundaries_.push_back(a.time + 0.5 * (b.time - a.time));
        }
        return;
    }
    const InterpResult r = pair_interp_.interpolate(a.frame, b.frame, 0.5f, scratch_);
    cut_ab_ = r.cut;
    if (r.cut) {
        ++stats_.pairs_cut;
        for (int k = 0; k < 10; ++k) if (r.cut & (1u << k)) ++stats_.cut_reason[k];
        boundaries_.push_back(a.time + 0.5 * (b.time - a.time));
        return;
    }
    const ViewState& v = scratch_.view;
    const float game_w = 512.0f * opt_.aspect / (4.0f / 3.0f);
    const float tan_h = v.xscale > 0 ? (game_w * 0.5f) / v.xscale : v.tan_h, cos_h = 1.0f / std::sqrt(1.0f + tan_h * tan_h);
    const std::vector<ObjectInterpInfo>& infos = pair_interp_.object_info();
    for (size_t k = 0; k < infos.size() && k < scratch_.objects.size(); ++k) {
        if (infos[k].kind != kObjOnlyA && infos[k].kind != kObjOnlyB) continue;
        const SceneObject& o = scratch_.objects[k];
        const float x = o.model_view[9], y = o.model_view[10], z = o.model_view[11], rad = o.radius, fx = z * tan_h, fy = z * v.tan_v;
        if (z + rad > v.near_z && (x + fx) * cos_h > -rad && (fx - x) * cos_h > -rad && (y + fy) * v.cos_v > -rad && (fy - y) * v.cos_v > -rad) ++stats_.one_sided_in_view;
    }
    for (const ObjectInterpInfo& i : infos) {
        if (i.kind < 6) ++stats_.object_kind[i.kind];
        if (i.reason && i.reason < 5) ++stats_.exclude_reason[i.reason];
    }
}

const SceneFrame* SceneDriver::advance(double display_fields, DisplayedFrame& shown) {
    shown = DisplayedFrame();
    ++stats_.presented;
    if (cur_valid_) {
        std::swap(prev_, cur_);
        std::swap(prev_origin_, cur_origin_);
        have_prev_ = true;
        cur_valid_ = false;
    }
    if (count_ == 0) { ++stats_.nothing; return nullptr; }

    // ---- which captures, and where between them
    const Held* a = nullptr;
    const Held* b = &held(0);
    double content = b->time, t = 1.0;
    uint32_t cut = 0;
    if (opt_.interpolate && count_ >= 2) {
        const Held &A = held(1), &B = held(0);
        const double interval = B.time - A.time;
        double latency = opt_.latency_fields;
        if (latency <= 0.0) latency = std::max(interval, count_ >= 3 ? A.time - held(2).time : 0.0);
        static const bool servo = [] { const char* s = std::getenv("GDL_SCENE_DISPLAY_SERVO"); return !s || !*s || std::atoi(s) != 0; }();
        if (servo && arrived_) {
            // At a capture's arrival the display should stand at that capture (it then shows the one before, t = 0,
            // and moves on to it over the next interval). Follow the error slowly; jump on a large one.
            arrived_ = false;
            const double err = B.time - (display_fields + display_offset_);
            if (!offset_valid_ || std::fabs(err) > 8.0) { display_offset_ += err; offset_valid_ = true; }
            else display_offset_ += 0.1 * err;
        }
        double tau = (servo ? display_fields + display_offset_ : display_fields) - latency;
        if (tau > B.time) ++stats_.starved;                 // the display ran past the newest capture: it is held
        tau = std::min(std::max(tau, content_), B.time);    // never backwards, never beyond B
        if (tau >= B.time || interval <= 0.0) {
            content = B.time;                                // B as it is
        } else if (tau >= A.time) {
            a = &A; b = &B; t = (tau - A.time) / interval; cut = cut_ab_; content = tau;
        } else if (count_ >= 3 && tau >= held(2).time && A.time > held(2).time) {
            a = &held(2); b = &A; t = (tau - a->time) / (A.time - a->time); cut = cut_ha_; content = tau;
        } else {
            b = count_ >= 3 ? &held(2) : &A;                 // the display is behind everything held: the oldest capture
            content = b->time;
        }
    }
    if (opt_.snap_to_captures && a && t < 1.0) { t = 0.0; content = a->time; }
    const float tf = static_cast<float>(t);

    // ---- the frame
    bool interpolated = false;
    look_ahead_ = {};
    if (a && !cut) {
        interp_.options = opt_.interp;
        interp_.options.require_consecutive = true;
        const InterpResult r = interp_.interpolate(a->frame, b->frame, tf, cur_);
        cut = r.cut;
        if (!r.cut) cur_.rt_world = b->frame.rt_world;      // the interpolated frame is built without it; the newest capture's world is current
        object_origins(cur_, &interp_.object_info(), a->frame.serial, b->frame.serial, cur_origin_);
        interpolated = !r.cut && tf > 0.0f && tf < 1.0f;
        if (!r.cut) {
            const float ga = a->frame.state.game_time, gb = b->frame.state.game_time;
            look_ahead_.next[0] = &b->frame;
            look_ahead_.clock = ga + (gb - ga) * tf;
            if (b != &held(0) && !cut_ab_) look_ahead_.next[1] = &held(0).frame;
        }
    } else {
        const Held* src = (a && tf < 0.5f) ? a : b;         // a cut shows A until the middle, then B
        cur_ = src->frame;
        if (opt_.interpolate) apply_key_shapes(cur_);      // the keyframe shape the interpolated frames around it show
        object_origins(cur_, nullptr, 0, src->frame.serial, cur_origin_);
    }
    cur_valid_ = true;

    shown.kind = interpolated ? DisplayedFrame::kInterpolated : DisplayedFrame::kCapture;
    shown.cut = cut != 0;
    shown.cut_reasons = cut;
    shown.t = tf;
    shown.sequence_a = a ? a->sequence : 0;
    shown.sequence_b = b->sequence;
    shown.content_fields = content;
    shown.latency_fields = display_fields - content;
    shown.objects = static_cast<uint32_t>(cur_.objects.size());
    shown.game_state = cur_.state.game_state;
    shown.player_view = camera_in_gameplay(cur_) && !title_camera_.moving();

    // ---- history: a gap or a cut passed since the previous displayed frame resets it
    bool reset = !have_prev_;
    if (pending_gap_) { shown.gap = true; reset = true; pending_gap_ = false; }
    for (size_t i = 0; i < boundaries_.size();) {
        if (boundaries_[i] <= content) { if (boundaries_[i] > content_) reset = true; boundaries_.erase(boundaries_.begin() + static_cast<std::ptrdiff_t>(i)); }
        else ++i;
    }
    shown.reset_history = reset;
    shown.repeat = !reset && shown.kind == last_kind_ && shown.sequence_a == last_seq_a_ && shown.sequence_b == last_seq_b_ && tf == last_t_;
    last_reset_ = reset;
    last_kind_ = shown.kind; last_seq_a_ = shown.sequence_a; last_seq_b_ = shown.sequence_b; last_t_ = tf;
    content_ = content;

    // ---- objects of this frame in the previous displayed frame (motion vectors)
    prev_index_.assign(cur_.objects.size(), -1);
    if (have_prev_ && !reset) shown.objects_with_history = pair_with_previous(cur_origin_, prev_origin_, prev_index_);

    if (interpolated) { ++stats_.interpolated; ++stats_.t_histogram[std::min(9, static_cast<int>(tf * 10.0f))]; }
    else { ++stats_.single; if (a && tf <= 0.0f) ++stats_.t_zero; else if (!a || tf >= 1.0f) ++stats_.t_one; }
    if (shown.repeat) ++stats_.repeats;
    if (reset) ++stats_.resets;
    return &cur_;
}

bool SceneDriver::present(double display_fields, const GuestRam& ram, const OutputTargets& out, DisplayedFrame& shown) {
    const SceneFrame* f = advance(display_fields, shown);
    if (!f || !renderer_) return false;
    if (f == &cur_) {
        hit_reactor_.set_weight_scaling(renderer_ && renderer_->special_fx_level() > 0);   // special_fx: hit-stop / squash by move weight
        hit_reactor_.apply(ram, cur_);
    }
    // [title camera] after every other change to the displayed frame; the result is next frame's motion-vector history.
    // Camera cuts are found by the title camera itself (a driver cut can be a time step or state change with no new shot).
    if (f == &cur_ && title_camera_.moving()) {
        title_camera_.apply(cur_, display_fields / 60.3864734, false, renderer_ ? renderer_->game_width() : 512.0f, opt_.fill_hud_band);
        shown.repeat = false;                  // the picture moves even on the same capture
    }
    if (renderer_) renderer_->set_title_finish(title_camera_.weight());
    // [player camera] after the title camera (never both: the title is not level play). The unsplit picture is posed here,
    // in place, so that it is next frame's motion-vector history; split panes are posed by the pane source.
    if (f == &cur_) {
        float sx[4], sy[4];
        for (int k = 0; k < 4; ++k) {
            const uint32_t sg = camrig::g_seed_gen[k].load(std::memory_order_acquire);
            if (sg != cam_seed_gen_[k]) {
                cam_seed_gen_[k] = sg;
                player_camera_.set_zoom(k, camrig::g_seed_zoom[k].load(std::memory_order_relaxed));
                cam_pub_zoom_[k] = player_camera_.target_zoom(k);
            }
            sx[k] = camrig::g_stick_x[k].load(std::memory_order_relaxed);
            sy[k] = camrig::g_stick_y[k].load(std::memory_order_relaxed);
        }
        const bool panes=split::active(cur_);
        const bool shared=!panes&&!title_camera_.moving();
        const unsigned selected=fp::requested.load();
        const unsigned visible=panes ? cur_.split_mask & split::view_mask() :
            (fp::split_required.load() || (selected & (selected-1)) ? 0u : split::view_mask());
        unsigned available=0, first=0, last=0;
        for(int k=0;k<4;++k){
            const unsigned bit=1u<<k;
            auto& eye=first_person_[k];
            previous_eye_[k]=eye;
            if(eye.owner()==k)last|=bit;
            const auto& h=cur_.heroes[k];
            if(shown.player_view && cur_.heroes_valid && (visible&bit) &&
               h.present && h.node && h.state==1 && h.health>0)available|=bit;
            if((selected&available&bit) && eye.update(cur_,k,display_fields/60.3864734,sx[k],sy[k],
                                                    panes ? cur_.split_cam[k] : cur_.view.cam_matrix)){
                first|=bit;
                sx[k]=sy[k]=0;
                auto& v=fp::views[k];
                v.yaw.store(eye.yaw());
                v.pitch.store(eye.pitch());
                if(shared){
                    v.cx.store(.5f);v.cy.store(.5f);v.height.store(1);
                    eye.project(ram,cur_,renderer_->game_width());
                }
                shown.repeat=false;
            } else eye.reset();
        }
        fp::available.store(available);
        fp::active.store(first);
        if(last!=first){
            last_reset_=shown.reset_history=true;
            shown.repeat=false;
        }
        const bool stick_on = camrig::g_stick_enabled.load(std::memory_order_relaxed);
        player_camera_.set_smoothing(camrig::g_smoothing.load(std::memory_order_relaxed));
        player_camera_.set_stick_enabled(stick_on);
        player_camera_.set_fov_scale(camrig::g_fov.load(std::memory_order_relaxed));
        const auto state = shown.game_state & 0xFFFFu;
        // Camera 2 can already be visible in 400B. Preserve its last pose
        // when the state and the camera index switch on the same frame.
        const bool flying_in = camera_flying_in(cur_);
        player_camera_.begin_frame(display_fields / 60.3864734, sx, sy, shown.reset_history, state == 0x400Fu || flying_in);
        for (int k = 0; k < 4; ++k) {
            if (stick_on && cam_stick_prev_) {
                const float z = player_camera_.target_zoom(k);
                if (std::fabs(z - cam_pub_zoom_[k]) >= 1e-4f) {
                    cam_pub_zoom_[k] = z;
                    camrig::g_zoom[k].store(z, std::memory_order_relaxed);
                    camrig::g_zoom_gen[k].fetch_add(1, std::memory_order_release);
                }
            } else if (!stick_on) {
                cam_pub_zoom_[k] = 1.0f;
            }
        }
        cam_stick_prev_ = stick_on;
        if (shared && !first) {
            const uint32_t own = split::g_view_mask.load(std::memory_order_relaxed) & 0xFu;
            int k = camrig::g_shared_player.load(std::memory_order_relaxed) & 3;
            if (split::own_view()) for (int i = 0; i < 4; ++i) if (own >> i & 1u) k = i;   // online: this PC's one seat
            const float game_w = renderer_ ? renderer_->game_width() : 512.0f;
            // camera_init.c / CameraTitleHold: camera 2 approaches the live
            // follow camera. Read its actual distance for this level and party.
            const float landing = flying_in ? ram.f32(0x8022C290u + 0x94u) : 0.f;
            const RigPose& rp = player_camera_.pose_shared(k, cur_.view.cam_matrix, camera_focus_depth(cur_),
                                                    cur_.view.xscale > 0.0f ? 0.5f * game_w / cur_.view.xscale : 0.0f,
                                                    shown.player_view, smoothing_allowed(), landing);
            if (!rp.identity) { TitleCamera::transform(cur_, rp.cn, rp.zoom); cur_.view.xcenter -= rp.shift * 0.5f * game_w; }
        }
    }
    const SceneFrame* prev = previous();
    if (before_render_) before_render_(before_render_user_, shown.sequence_a, shown.sequence_b);
    panes_drawn_ = 0;
    renderer_->set_look_ahead(look_ahead_);
    struct Forget { SceneRenderer* r; ~Forget() { r->set_look_ahead({}); } } forget{renderer_};   // submit() reuses the captures
    if (pane_frame_) {
        bool pane_reset = false;
        for (int i = 0; i < 4 && pane_frame_(pane_user_, i, *f, pane_); ++i) {
            // the previous displayed frame from the same player's camera: motion vectors, so temporal history holds
            const bool paired = prev && pane_frame_(pane_user_, kPanePrevious + i, *prev, pane_prev_);
            if (!paired) pane_reset = true;
            renderer_->render(ram, pane_, paired ? &pane_prev_ : nullptr, paired ? &prev_index_ : nullptr, out, &shown.info);
            if (pane_rendered_) pane_rendered_(pane_user_, i);
            panes_drawn_ = i + 1;
        }
        const bool panes_changed = panes_drawn_ != last_panes_;
        last_panes_ = panes_drawn_;
        if (panes_changed) shown.reset_history = true;   // split <-> whole picture, another number of panes
        if (panes_drawn_) { if (pane_reset) shown.reset_history = true; if (player_camera_.moving()) shown.repeat = false; return true; }
        // index -1: a shared (unsplit) frame while split screen is on, with the frame the pane source made of it
        if (pane_frame_(pane_user_, -1, *f, pane_)) {
            renderer_->render(ram, pane_, prev, prev ? &prev_index_ : nullptr, out, &shown.info);
            return true;
        }
    }
    if (player_camera_.moving()) shown.repeat = false;   // [player camera] the picture moves even on the same capture
    renderer_->render(ram, *f, prev, prev ? &prev_index_ : nullptr, out, &shown.info);
    return true;
}

} // namespace gdl::scene_render
