// SPDX-License-Identifier: BSD-3-Clause
// Source B live (runtime/gpu/scene_source.cpp). No Direct3D or Windows types.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
namespace gdl::gpu {
// Path of the game disk image the scene source reads textures from (the --disk
// argument). Call before the window is created; without it the source falls
// back to roms/gauntdl.img in the working directory. GDL_SCENE_DISK overrides both.
void set_scene_disk_path(const char* path);
// Creates the scene source if GDL_SCENE_SOURCE is set (to anything but 0). Call once, after the
// settings have been written to the GDL_SCENE_* / GDL_HUD_* variables and before the window exists.
void start_scene_source();
// GDL_SCENE_OFFSCREEN runs only: stop the offscreen presenter thread (its last frame finishes, then it is joined).
// Call before returning from main. Otherwise it is stopped from std::atexit, which can run after function-local
// statics the renderer still uses have been destroyed (exit crash 0xC0000005/0xC0000374, traces never written).
void stop_offscreen_presenter();
// Yield speculative asset prewarming while simulation deadlines are at risk.
void set_scene_pacing_pressure(bool late);
// Menu Apply: GDL_HUD_STYLE / GDL_HUD_SCALE / GDL_HUD_FILTER from the list take effect at the next frame.
void scene_source_apply(const std::vector<std::pair<std::string, std::string>>& variables);
// Whether the graphics card can trace rays (DXR 1.1, shader model 6.6, resource binding tier 3), known once the scene source
// has created its first renderer: -1 not known yet, 0 not supported (reason says why), 1 supported. Any thread. The host
// reports it to the menu with set_pc_menu_ray_tracing.
int scene_source_ray_tracing(std::string* reason);
// Option preview capture runs (GDL_PREVIEW_JOB): true while the director holds the frozen picture; the host pauses the
// guest then (main.cpp poll_host). Always false otherwise. Any thread.
bool scene_preview_pause_requested();
// Options menu performance readout (runtime/pc_menu.cpp via platform.cpp): the 3D scene's GPU time per drawn frame (a
// running mean over the frames drawn, not over repeats of an unchanged picture; paused, it follows what the menu
// previews) and this process's local video memory use and budget (0 when DXGI cannot tell). False until the scene source
// has drawn a frame. Any thread; null pointers are skipped.
bool scene_source_frame_stats(double* gpu_ms, uint64_t* vram_used, uint64_t* vram_budget);
// True while changed graphics options are being built into a new renderer on a background thread (the current one keeps
// drawing until it is swapped in). The options menu says so. Any thread.
bool scene_source_rebuilding();
// [title camera] The host's title screen is shown over the running attract sequence (scene_render/title_camera.h): the 3D
// scene behind it drifts while this is true and the setting GDL_SCENE_TITLE_CAMERA is on; false eases it back (0.5 s).
// Call every frame from the UI thread; any thread.
void scene_source_set_title_camera(bool shown);
}
