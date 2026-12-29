#ifndef GDL_GPU_PRESENTER_PICTURE_H
#define GDL_GPU_PRESENTER_PICTURE_H
// What the presenter is about to show, for host transitions that must not reveal a stale picture
// (front_end.cpp: the Start Game curtain lifts only once the game's new screen is on the screen) and
// for the GDL_PRESENT_DUMP measurement. Written by the presenter thread, read by any thread; steady-clock
// nanoseconds. Header-only so that the front end needs no link dependency on the GPU code.
#include <atomic>
#include <chrono>
#include <cstdint>

namespace gdl::gpu::picture {
// A cold build can span several attract cycles. Installation and the first
// actual scene present (shown_b below) are separate events.
enum class SceneStartup { Inactive, Preparing, Installed, Failed };
inline std::atomic<SceneStartup> scene_startup{SceneStartup::Inactive};
inline std::atomic<unsigned> shaders_remaining{0};
// Scene source (source B): the newest capture taken for display, its game state and field counter.
inline std::atomic<uint32_t> state{0},field{0};
inline std::atomic<uint64_t> takes{0};
inline std::atomic<int64_t> taken_ns{0};
// A cut can still show the previous scene after note_take has received the next one.
// Publish the rendered state and the number of distinct captures in this shot together.
struct ShownScene {
    uint32_t state=0;
    uint16_t captures=0;
    bool player_view=false;
};
inline std::atomic<ShownScene> shown_scene{};
// The arcade fallback can still be stretched while the scene renderer warms up.
inline std::atomic<bool> fitted_hud{false};
// While the title camera waits above a level, split panes can see the backs
// of foreground walls. The scene source clears this when the descent starts.
inline std::atomic<bool> split_intro_held{false};
inline std::atomic<uint64_t> shown_b{0};
inline void note_shown_b(uint32_t game_state,uint64_t sequence,bool player_view=false){
    static thread_local uint64_t previous_sequence=0;
    auto shot=shown_scene.load(std::memory_order_relaxed);
    if(!shot.captures||shot.state!=game_state||shot.player_view!=player_view)
        shot={game_state,1,player_view};
    else if(sequence!=previous_sequence&&shot.captures<UINT16_MAX)++shot.captures;
    previous_sequence=sequence;
    shown_scene.store(shot,std::memory_order_release);
    shown_b.fetch_add(1,std::memory_order_release);
}
// The arcade scanout path (source A, live_renderer.cpp): scanouts published since the guest swapped a new frame
// (every other scanout repeats the frame before: source A publishes at every refresh) and when the newest was.
inline std::atomic<uint64_t> a_generation{0};
inline std::atomic<int64_t> a_content_ns{0};
inline int64_t now_ns(){return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
// The first new frame after at least 0.15 s without one (a screen the game loaded is up).
inline std::atomic<int64_t> a_resume_ns{0};
inline void note_a_content(){
    const int64_t t=now_ns(),before=a_content_ns.load(std::memory_order_relaxed);
    if(before&&t-before>=150000000)a_resume_ns.store(t,std::memory_order_relaxed);
    a_content_ns.store(t,std::memory_order_relaxed);a_generation.fetch_add(1,std::memory_order_release);
}
// Picture hold (seamless screen changes): a host transition asks the presenter to keep a copy of the picture it is
// showing (the game picture with its 2D layer, before the menu overlay); the overlay then draws that copy over the
// live picture and cross-fades from it once the new screen is up, so a disk load never shows black or a hard cut.
// A request is a new number in hold_request; the presenter copies on its next present and answers in hold_ready.
// The overlay draws the copy as texture hold_texture_id. hold_supported: this presenter can do it (D3D12 path).
inline constexpr uint64_t hold_texture_id=0x47444C484F4C4401ull;
inline std::atomic<uint64_t> hold_request{0},hold_ready{0};
inline std::atomic<bool> hold_supported{false};
inline uint64_t request_hold(){return hold_supported.load(std::memory_order_relaxed)?hold_request.fetch_add(1,std::memory_order_acq_rel)+1:0;}
inline bool hold_valid(uint64_t id){return id&&hold_ready.load(std::memory_order_acquire)==id;}
inline void note_take(uint32_t game_state,uint32_t field_count){
    state.store(game_state,std::memory_order_relaxed);field.store(field_count,std::memory_order_relaxed);
    taken_ns.store(now_ns(),std::memory_order_relaxed);takes.fetch_add(1,std::memory_order_release);
}
// True while scene_source (source B) owns presentation and will not fall back to arcade scanouts (source A).
// Live::run() keeps VoodooState's CPU state/TMU RAM/CLUT/swap timing current without allocating or submitting
// background Voodoo D3D12 draws until source A is actually needed (e.g. F10 stock view or diagnostic pairs).
inline std::atomic<bool> b_suppresses_a{false};
}
#endif
