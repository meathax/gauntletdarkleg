#pragma once
// SceneDriver: turns the stream of captured logic frames into displayed frames at the display
// rate. It keeps the last three captures (history, A, B) with their vblank times, chooses the
// pair and the interpolation factor for a display time given by the caller, applies the cut and
// gap rules, pairs the objects of the displayed frame with those of the previously displayed one
// (motion vectors) and calls SceneRenderer. See docs/scene_render.md section 12.
//
// Time: everything is in fields of the guest's vertical blank (the counter 0x8021CC94; one field
// is 4,140,000 CPU cycles, 60.39 per second of game time). A capture is stamped with the counter
// at its capture event. The caller supplies the display time on the same clock, as a double, so
// that the presentation layer can call present() once per display refresh with
// `fields = counter at some reference + (host time since the reference) * field rate`.
//
// One thread (the render thread). submit() is called with what SceneLive::acquire() returns.

#include "scene_capture.h"
#include "scene_interp.h"
#include "scene_renderer.h"
#include "hit_reaction.h"
#include "title_camera.h"
#include "player_camera.h"
#include "first_person_camera.h"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace gdl::scene_render {

struct DriverOptions {
    // true: display runs one logic frame behind and moves from capture A to capture B.
    // false (low latency): every call shows the newest capture, t = 1.
    bool interpolate = true;
    // Distance in fields between the display time and the content time. 0 = automatic: the longer
    // of the last two capture intervals (2 at 30 logic frames per second, 3 at 20).
    float latency_fields = 0.0f;
    // A capture more than this many fields after the previous one is a gap (frames were presented
    // in between that did not pass the capture point), as is one with gaps_before != 0.
    uint32_t gap_fields = 6;
    // Port-side cull for wide aspect ratios, applied to every submitted capture (needs a capture made
    // with include_culled = true and guest RAM at submit()).
    bool wide_cull = false;
    float aspect = 4.0f / 3.0f;
    float cull_margin = 1.15f;
    // Widescreen with the HUD in its 4:3 layout (RenderOptions::fill_hud_band): the cull also covers the rows below the
    // game's 3D window, which the side areas beside the HUD show (as the live scene source does).
    bool fill_hud_band = false;
    // Draw distance (scene_draw_distance.h): > 0 replaces the wide cull by select_draw_distance() at any aspect (needs a
    // capture made with include_culled and guest RAM at submit()). 0 arcade.
    int draw_distance = 0;
    // Ray-traced world geometry (docs/raytracing.md section 11): > 0 collects, from a capture made with include_culled, the
    // culled objects within this many world units of the camera (at most rt_world_max) into SceneFrame::rt_world. The
    // live source does it on its preparation thread instead (then leave this 0).
    float rt_world_radius = 0.0f;
    uint32_t rt_world_max = 1536;
    // Pace by the field at which the game presented each capture (the 0x800FB548 event, passed to submit()
    // as prev_present_vbl) instead of the field of its capture event, when that is known.
    bool use_present_time = false;
    // Comparison only: t is rounded down to a capture, so the content keeps the game's own cadence
    // with the same latency as the interpolated path.
    bool snap_to_captures = false;
    gdl::scene::InterpOptions interp;     // require_consecutive is forced on
};

struct DisplayedFrame {
    enum Kind : uint8_t {
        kNothing = 0,        // no capture yet: nothing was rendered (show source A of the integration plan)
        kCapture = 1,        // one capture, unmodified (t = 0 or 1, a cut, a gap, low latency, start-up)
        kInterpolated = 2,   // between A and B at t
    };
    uint8_t kind = kNothing;
    bool cut = false;              // the pair is not interpolated (InterpResult::cut): A until t = 0.5, then B
    bool gap = false;              // first frame after presented frames without a capture
    bool reset_history = false;    // tell a temporal upscaler / frame generation to drop its history; no motion vectors
    bool repeat = false;           // same content as the previously displayed frame (same pair and t)
    uint32_t game_state = 0;       // state of the picture drawn, which can lag the newest capture
    bool player_view = false;      // the gameplay camera has taken over from the level intro
    float t = 1.0f;                // position between A and B (1 for a single capture)
    uint64_t sequence_a = 0, sequence_b = 0;   // capture sequence numbers of the pair (a = 0: single capture b)
    uint32_t cut_reasons = 0;      // gdl::scene::CutReason bits of the pair
    double content_fields = 0;     // the game time shown, in fields
    double latency_fields = 0;     // display time minus content time
    uint32_t objects = 0, objects_with_history = 0;   // objects drawn / with a partner in the previous displayed frame
    FrameInfo info;                // from SceneRenderer::render (jitter, matrices, window): pass on to the upscaler
};

struct DriverStats {
    uint64_t submitted = 0, gaps = 0, pairs = 0, pairs_cut = 0;
    uint64_t cut_reason[10] = {};          // per pair, by CutReason bit
    uint64_t object_kind[6] = {};          // per pair at t = 0.5, by ObjectInterp
    uint64_t exclude_reason[5] = {};       // per pair, by ExcludeReason (index 0 unused)
    // objects drawn in only one frame of a pair whose bounding sphere touches the displayed view (aspect,
    // margin 1): these appear or vanish on screen (spawns, removals, and pop-in at the edge of the cull)
    uint64_t one_sided_in_view = 0;
    uint64_t presented = 0, nothing = 0, interpolated = 0, single = 0, repeats = 0, resets = 0, starved = 0;
    uint64_t t_histogram[10] = {};         // displayed frames with 0 < t < 1, by floor(t * 10)
    uint64_t t_zero = 0, t_one = 0;        // displayed frames exactly at a capture
};

// Where an object of a displayed frame came from: the capture serial and object index on each side
// of the pair (0 = none), and its node identity. Used to find the same object in the previously
// displayed frame, whatever pair that one was made from.
struct ObjectOrigin { uint64_t key_a = 0, key_b = 0; uint32_t node = 0, generation = 0; };
// Origins of the objects of `frame`. info = SceneInterpolator::object_info() of the interpolate()
// call that produced it from the captures with serials serial_a and serial_b; info = null: the
// frame is the capture serial_b itself.
void object_origins(const gdl::scene::SceneFrame& frame, const std::vector<gdl::scene::ObjectInterpInfo>* info, uint64_t serial_a,
                    uint64_t serial_b, std::vector<ObjectOrigin>& out);
// Per object of the current displayed frame, its index in the previous displayed frame or -1 (the
// prev_index argument of SceneRenderer::render). Returns the number of objects found.
uint32_t pair_with_previous(const std::vector<ObjectOrigin>& cur, const std::vector<ObjectOrigin>& prev, std::vector<int>& index);

// PaneFrame index of "the previous displayed frame for pane i": kPanePrevious + i (posed only, nothing else changes).
constexpr int kPanePrevious = 16;

class SceneDriver {
public:
    // renderer may be null: advance() still works (statistics, tests), present() renders nothing.
    SceneDriver(SceneRenderer* renderer, const DriverOptions& options);

    // A new capture. vbl_count and gaps_before as in SceneLive::Published. ram is needed only for
    // the wide cull. Captures must be submitted in order.
    // prev_present_vbl: SceneLive::Published::prev_present_vbl (the field at which the capture submitted before
    // this one was presented; 0 = unknown).
    void submit(const gdl::scene::SceneFrame& frame, uint64_t sequence, uint32_t vbl_count, uint32_t gaps_before,
                const gdl::scene::GuestRam* ram = nullptr, uint32_t prev_present_vbl = 0);
    // Forget every capture and the previous displayed frame (level change; the caller also calls
    // SceneRenderer::flush_caches()).
    void reset();

    // Chooses and builds the frame for display time `display_fields` without rendering it. Returns
    // the scene to draw (valid until the next advance / submit / reset) or null when there is no
    // capture yet. `shown` is filled except for `info`.
    const gdl::scene::SceneFrame* advance(double display_fields, DisplayedFrame& shown);
    // advance() + SceneRenderer::render into `out`. Returns false when nothing was rendered.
    bool present(double display_fields, const gdl::scene::GuestRam& ram, const OutputTargets& out, DisplayedFrame& shown);

    // Motion-vector pairing of the frame returned by the last advance(): the previous displayed
    // frame (null after a reset of history) and, per object, its index there or -1.
    const gdl::scene::SceneFrame* previous() const { return have_prev_ && !last_reset_ ? &prev_ : nullptr; }
    const std::vector<int>& previous_index() const { return prev_index_; }

    const DriverStats& stats() const { return stats_; }
    DriverOptions& options() { return opt_; }
    // Interpolation and latency changed while running (frame rate setting): the display servo finds its place again at
    // the next capture; captures, the renderer and its histories stay.
    void set_timing(bool interpolate, float latency_fields) {
        opt_.interpolate = interpolate; opt_.latency_fields = latency_fields;
        offset_valid_ = false; cur_valid_ = false;
    }
    uint32_t captures_held() const { return count_; }
    // [title camera] Cinematic title camera (title_camera.h): enable / target set by the caller; applied to each displayed
    // frame in present() with the display time in seconds (display_fields / field rate).
    TitleCamera& title_camera() { return title_camera_; }
    // [player camera] Smoothing and right-stick zoom / pan (player_camera.h): stepped once per displayed frame in present();
    // the unsplit picture is posed there, split panes by the pane source (pose of each pane's player).
    PlayerCameraRig& player_camera() { return player_camera_; }
    // A level began: every view starts as the level's own camera looks.
    void start_round() {
        player_camera_.reset();
        for (FirstPersonCamera& eye : first_person_) eye.reset();
    }
    // What players chose to look at, for the driver of a replacement renderer.
    struct Cameras { PlayerCameraRig rig; std::array<FirstPersonCamera, 4> eyes; };
    Cameras cameras() const {
        Cameras c{player_camera_, first_person_};
        for (FirstPersonCamera& eye : c.eyes) eye.suspend();
        return c;
    }
    void set_cameras(const Cameras& c) { player_camera_ = c.rig; first_person_ = c.eyes; }
    const FirstPersonCamera& first_person(int k,bool previous) const {
        return previous ? previous_eye_[k] : first_person_[k];
    }
    bool smoothing_allowed() const { return opt_.interpolate && !opt_.snap_to_captures; }
    // Called by present() after advance() and before rendering, with the captures the displayed frame is built from
    // (sequence_a 0 = B alone). The caller installs state that belongs to those captures (scene_source: the code
    // characters' HUD aliases of exactly these captures; the display can be up to two captures behind the newest).
    using BeforeRender = void (*)(void* user, uint64_t sequence_a, uint64_t sequence_b);
    void set_before_render(BeforeRender f, void* user) { before_render_ = f; before_render_user_ = user; }
    // Split screen (split_view.h): when set and the shown frame is split, present() renders the frame once per pane.
    // pane(user, i, shown, out) builds pane i's frame into out (false: no more panes); rendered(user, i) follows each
    // render (the caller copies the pane out of the colour target). The panes have no motion-vector history.
    using PaneFrame = bool (*)(void* user, int index, const gdl::scene::SceneFrame& shown, gdl::scene::SceneFrame& out);
    using PaneRendered = void (*)(void* user, int index);
    void set_panes(PaneFrame f, PaneRendered r, void* user) { pane_frame_ = f; pane_rendered_ = r; pane_user_ = user; }
    // Panes the last present() drew (0: a normal frame).
    int panes_drawn() const { return panes_drawn_; }

private:
    PaneFrame pane_frame_ = nullptr;
    PaneRendered pane_rendered_ = nullptr;
    void* pane_user_ = nullptr;
    int panes_drawn_ = 0, last_panes_ = 0;
    gdl::scene::SceneFrame pane_prev_;   // the previous displayed frame as the pane being drawn saw it (motion vectors)
    gdl::scene::SceneFrame pane_;
    BeforeRender before_render_ = nullptr;
    void* before_render_user_ = nullptr;
    // time: when the capture is shown on the field clock: its present field when known, else its capture
    // field plus the offset between the two last seen
    struct Held { gdl::scene::SceneFrame frame; uint64_t sequence = 0; uint32_t vbl = 0; double time = 0; };
    double present_offset_ = 0;

    Held& held(int age) { return held_[(newest_ + 3 - age) % 3]; }   // age 0 = B (newest), 1 = A, 2 = history
    void evaluate_pair();

    SceneRenderer* renderer_;
    DriverOptions opt_;
    Held held_[3];
    uint32_t newest_ = 0, count_ = 0;
    bool pending_gap_ = false;             // the newest capture follows a gap and has not been shown yet
    uint32_t cut_ab_ = 0, cut_ha_ = 0;     // cut reasons of (A, B) and of (history, A)
    std::vector<double> boundaries_;       // content times at which the picture switches without interpolation (cuts)
    bool cur_valid_ = false;               // cur_ holds the frame of the last advance()
    gdl::scene::SceneInterpolator interp_, pair_interp_;
    HitReactor hit_reactor_;           // victim hit-stop and squash on the displayed frame (hit_reaction.h)
    TitleCamera title_camera_;         // [title camera] presentation-only title drift (title_camera.h)
    PlayerCameraRig player_camera_;    // [player camera] presentation-only smoothing, zoom and pan (player_camera.h)
    std::array<FirstPersonCamera, 4> first_person_, previous_eye_;
    gdl::scene::SceneFrame cur_, prev_, scratch_;
    std::vector<ObjectOrigin> cur_origin_, prev_origin_;
    std::vector<int> prev_index_;
    bool have_prev_ = false, last_reset_ = false;
    SceneRenderer::LookAhead look_ahead_;  // of cur_ (advance)
    double content_ = -1e300;              // content time of the last displayed frame
    // Interpolation display servo (GDL_SCENE_DISPLAY_SERVO, default on): the display clock is placed so that the newest
    // capture is reached when it arrives, whatever the game speed and capture timing; without it a display clock that
    // runs a few fields behind the captures pins the picture to whole captures (no interpolation at all below full speed).
    double display_offset_ = 0;
    bool offset_valid_ = false, arrived_ = false;
    uint64_t last_seq_a_ = 0, last_seq_b_ = 0;
    float last_t_ = -1.0f;
    uint8_t last_kind_ = 0;
    DriverStats stats_;
};

} // namespace gdl::scene_render
