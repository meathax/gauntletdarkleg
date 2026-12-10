// SPDX-License-Identifier: BSD-3-Clause
// Option preview capture, child side (runtime/ui/option_previews.h is the menu side; docs/option_previews.md).
// The menu starts a hidden, headless copy of the game (GDL_PREVIEW_JOB=TASKS with GDL_SCENE_OFFSCREEN): the auto-player
// walks into a level, this director waits until the level has played for a while, pauses the guest (the scene source keeps
// redrawing the last capture, as the options menu's live preview does), then for every shot sends that shot's renderer
// variables through scene_source_apply, waits until the picture is stable and stores a thumbnail. No Direct3D types:
// the scene source supplies the hooks, and the tests drive it with fakes.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace gdl::gpu::preview_capture {

using Variables = std::vector<std::pair<std::string, std::string>>;

struct Shot {
    std::string file;      // thumbnail path (PNG)
    Variables variables;   // what scene_source_apply receives before the picture is taken
    bool ray_tracing = false; // skipped (progress "skip FILE ray tracing") when the card cannot trace rays
    double crop_w = 0, crop_x = 0, crop_y = 0; // crop_w > 0: this shot's own crop (else the task's)
};
struct Tasks {
    std::string scene;
    unsigned play_fields = 600;   // captures in game state "playing a level" (0x400F) before the freeze
    double timeout_seconds = 900; // give up (host seconds) when the level is not reached
    // Part of the 16:9 picture the thumbnail shows (fractions of the width / height; width fraction, the height follows):
    // the sample levels crop the HUD band at the bottom and come a little closer to the action.
    double crop_x = 0, crop_y = 0, crop_w = 1;
    std::string cancel_file, progress_file;
    std::vector<Shot> shots;
};
// "GDL_PREVIEW_TASKS 1" then `key value` lines: scene, play_fields, timeout, crop ("X Y W"), cancel, progress, and
// `shot FILE K=V;K=V [FLAGS]` (tab separated; a lone "-" for no variables; FLAGS: comma separated "rt" (needs ray
// tracing) and "crop=X:Y:W"). False with `error` on a malformed file.
bool parse_tasks(const std::string& text, Tasks& out, std::string* error);
std::string format_tasks(const Tasks& tasks);
std::string format_variables(const Variables& variables);
Variables parse_variables(const std::string& text);

struct Hooks {
    // Saves the presented back buffer as a binary PPM; false when nothing could be captured.
    std::function<bool(const std::string& ppm)> capture;
    std::function<uint64_t()> creations;          // renderer creations so far
    std::function<bool()> rebuilding;             // optional: a new renderer is being built in the background (scene_source_rebuilding)
    std::function<unsigned()> last_result;        // trace code of the last presented frame (0 and 5: the 3D scene)
    std::function<void(uint32_t& game_state, uint32_t& vbl, uint64_t& captures)> capture_state;
    std::function<void(const Variables&)> apply;  // scene_source_apply
    std::function<void(bool)> pause;              // pause / resume the guest
    std::function<bool()> stopping;               // the presenter is shutting down
    std::function<void(double seconds)> sleep;
    std::function<int(std::string* reason)> ray_tracing; // scene_source_ray_tracing: -1 unknown, 0 no, 1 yes
    std::function<double()> now;                  // host seconds
    // Settling limits (tests shorten them).
    double settle_min = 1.2, settle_max = 14.0, first_picture_max = 90.0, settle_step = 0.4, stable_difference = 0.35;
    double freeze_quiet = 1.0;
};
enum class Result { done, cancelled, timeout, stopped };
// Runs the whole job. Progress lines are appended to tasks.progress_file: "waiting", "frozen VBL", "ok FILE",
// "fail FILE REASON", "ray_tracing STATE REASON", "skip FILE REASON", then "done" / "cancelled" / "timeout".
Result run(const Tasks& tasks, const Hooks& hooks);

}
