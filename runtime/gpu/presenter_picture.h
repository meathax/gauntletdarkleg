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
// Scene source (source B): the newest capture taken for display, its game state and field counter.
inline std::atomic<uint32_t> state{0},field{0};
inline std::atomic<uint64_t> takes{0};
inline std::atomic<int64_t> taken_ns{0};
// Presents that showed source B, and the state of the newest capture taken when the latest of them was drawn.
inline std::atomic<uint32_t> shown_state{0};
inline std::atomic<uint64_t> shown_b{0};
inline void note_shown_b(){shown_state.store(state.load(std::memory_order_relaxed),std::memory_order_relaxed);shown_b.fetch_add(1,std::memory_order_release);}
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
inline void note_take(uint32_t game_state,uint32_t field_count){
    state.store(game_state,std::memory_order_relaxed);field.store(field_count,std::memory_order_relaxed);
    taken_ns.store(now_ns(),std::memory_order_relaxed);takes.fetch_add(1,std::memory_order_release);
}
}
#endif
