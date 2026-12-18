#ifndef GDL_OPTION_PREVIEWS_H
#define GDL_OPTION_PREVIEWS_H
// Off / strongest comparison thumbnails for the Enhancements options (docs/option_previews.md).
//
// The pictures come from the player's own game on the player's own machine: nothing derived from the game ships. A
// one-time background job ("Generate preview images", runtime/pc_menu.cpp) starts hidden, headless copies of the game
// (the same executable, --play --headless --no-saves, a private settings file, the auto-player of runtime/autoplay.cpp
// with an empty input replay, so never the player's saves or settings). Each copy plays into one fixed sample level,
// pauses there and renders every option of that level off and at its strongest value on the paused capture
// (runtime/gpu/scene_preview_capture.h); thumbnails of 320x180 go to <settings folder>/option_previews/. The job is
// resumable (a thumbnail that exists is not taken again) and cancellable; options that need hardware this PC lacks, or
// that can only be seen in motion, are skipped with the reason the menu shows.
//
// Cache key: option, value and a version that changes with the build (the renderer) and with this file's recipes, so a
// new build never shows pictures of an older renderer.
#include "graphics_options.h"
#include "preview_image.h"
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace gdl::previews {

constexpr int kThumbW=320,kThumbH=180;
constexpr int kRecipeVersion=2;     // bump when a scene or recipe changes
constexpr double kNoChangeShare=0.002; // fewer clearly changed pixels than this
constexpr double kNoChangeMean=1.2;    // and a smaller mean difference (0..255; a soft haze changes every pixel a little):
                                       // "no visible change in the sample level"

// A sample level: the auto-player script that reaches it and how long it plays before the picture is frozen.
struct SceneDef {
    const char *id,*label,*autoplay;unsigned play_fields;double timeout_seconds;
    double crop_x=0.1,crop_y=0.02,crop_w=0.8;   // part of the picture the thumbnails show (leaves the HUD band out)
};
enum class Kind {
    Still,   // turned off and on again on the paused picture
    Live,    // builds up during play (remains, effects): the level is played with it on, the "off" picture is taken last
    None     // cannot be shown on a still picture (reason given)
};
// zoom: width fraction of the picture shown, around the heroes (options seen on characters); 0: the scene's crop.
struct Recipe { const char *option,*scene;Kind kind;const char *reason;double zoom=0; };

const std::vector<SceneDef> &scenes();
const SceneDef *scene(const std::string &id);
const std::vector<Recipe> &recipes();
const Recipe *recipe(const std::string &option);

// What the capture needs from this PC. ray_tracing: -1 not known, 0 not supported, 1 supported.
struct Hardware { int ray_tracing=-1;std::string ray_tracing_reason; };
// Why an option gets no preview here (empty: it gets one). Unknown ray tracing counts as supported: the capture child
// finds out itself and the job records "not supported" then.
std::string skip_reason(const GraphicsOption &option,const Hardware &hardware);

std::string cache_version(const std::string &build);
std::string thumb_name(const std::string &option,const std::string &value,const std::string &version);
std::filesystem::path cache_folder(const std::string &settings_file);
// The two values compared: the baseline (choices[0]) and the strongest (choices.back()).
const char *off_value(const GraphicsOption &option);
const char *on_value(const GraphicsOption &option);

// Settings of a capture run: every table option at its baseline, the scene's Live options at their strongest, the 3D
// renderer on, no anti-aliasing or interpolation, widescreen. `option`/`value` (when given) are applied with the
// companions the menu sets with them (PBR for relief, ray-traced lighting for the fog).
PcSettings capture_settings(const std::string &scene_id,const std::string &option={},const std::string &value={});
void set_with_companions(PcSettings &settings,const std::string &option,const std::string &value);

struct Shot { std::string option,value,scene;std::filesystem::path file;std::vector<std::pair<std::string,std::string>> variables;bool ray_tracing=false;double zoom=0; };
struct Plan {
    std::vector<Shot> shots;                     // in capture order per scene
    std::map<std::string,std::string> skipped;   // option -> reason
};
Plan make_plan(const std::filesystem::path &folder,const std::string &version,const Hardware &hardware);
// Shots whose thumbnail is missing; the scenes they need, in order.
std::vector<Shot> pending(const Plan &plan);
std::vector<std::string> pending_scenes(const Plan &plan);

// manifest.txt: version, skipped options with reasons, options whose two pictures did not differ, failures.
struct Manifest {
    std::string version;
    std::map<std::string,std::string> skipped,no_change,failed;
    bool complete=false;
};
bool save_manifest(const std::filesystem::path &folder,const Manifest &manifest);
bool load_manifest(const std::filesystem::path &folder,Manifest &manifest);
// Removes thumbnails of other versions and stray temporary files; returns how many files were removed.
int remove_stale(const std::filesystem::path &folder,const std::string &version);

// ---- What the menu shows for an option.
struct FolderIndex {
    std::vector<std::string> files; // sorted filenames in `folder` ending with ".<version>.png"
    bool has(const std::string &filename) const;
};
FolderIndex scan_folder(const std::filesystem::path &folder,const std::string &version);

struct OptionPreview {
    enum class Status { None,Ready,Pending,Skipped,NoChange } status=Status::None;
    std::filesystem::path off,on;
    std::string off_label,on_label,note;
};
OptionPreview preview_for(const std::string &option,const std::filesystem::path &folder,const std::string &version,const Manifest &manifest,bool job_running,const FolderIndex *index=nullptr);

// ---- The background job (one at a time per process).
struct JobConfig {
    std::string executable,settings_file,build;
    Hardware hardware;
    std::string data_root;   // the session's data root (GDL_DATA_ROOT) or empty
    std::string disk_image,rom_archive; // the game files the session uses (the child is given the same ones)
};
enum class JobState { Idle,Running,Cancelling,Finished,Cancelled,Failed };
struct JobStatus { JobState state=JobState::Idle;int done=0,total=0;std::string message,scene; };
bool start_job(const JobConfig &config,std::string *error);
void cancel_job();
JobStatus job_status();
// Bumped whenever the job wrote new thumbnails or a manifest (the menu reloads its textures).
unsigned job_generation();
// The child process command line and environment (exposed for the tests).
std::vector<std::string> child_arguments(const JobConfig &config,const std::filesystem::path &work,const std::string &scene_id);
std::vector<std::pair<std::string,std::string>> child_environment(const std::filesystem::path &work,const std::string &scene_id);

}
#endif
