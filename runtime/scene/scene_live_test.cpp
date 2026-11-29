// Unit test of SceneLive with a fake caller: one thread plays the guest (capture events and
// presents, some presents without an event), one thread plays the renderer.
//
//   gdl_scene_live_test [final.snap] [iterations]
//
// Without a snapshot the guest RAM is empty (no scene), which still exercises the exchange.
// Exit code 0 = all checks passed.

#include "scene_live.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <new>
#include <thread>
#include <vector>

using namespace gdl::scene;

static std::atomic<uint64_t> g_allocs{0};
void* operator new(std::size_t n) {
    g_allocs.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

static void put32(std::vector<uint8_t>& ram, uint32_t address, uint32_t v) { std::memcpy(ram.data() + (address - kGuestBase), &v, 4); }
static void putf(std::vector<uint8_t>& ram, uint32_t address, float v) { std::memcpy(ram.data() + (address - kGuestBase), &v, 4); }

int main(int argc, char** argv) {
    std::vector<uint8_t> ram(kGuestRamSize, 0);
    if (argc > 1 && argv[1][0]) {
        std::ifstream f(argv[1], std::ios::binary);
        if (!f) { std::fprintf(stderr, "cannot open %s\n", argv[1]); return 2; }
        f.seekg(824);
        f.read(reinterpret_cast<char*>(ram.data()), kGuestRamSize);
    }
    put32(ram, 0x8021D1C8, 2);
    put32(ram, 0x802446A0, 1);
    putf(ram, 0x802446A0 + 0x10, 3.0f); putf(ram, 0x802446A0 + 0x14, 4.0f); putf(ram, 0x802446A0 + 0x18, 5.0f);
    putf(ram, 0x802446A0 + 0x38, 0.75f); putf(ram, 0x802446A0 + 0x3C, 80.0f);
    put32(ram, 0x802446E0, 3);
    putf(ram, 0x802446E0 + 0x28, 0.0f); putf(ram, 0x802446E0 + 0x2C, 0.5f); putf(ram, 0x802446E0 + 0x30, 1.0f);
    putf(ram, 0x802446E0 + 0x38, 0.4f); putf(ram, 0x802446E0 + 0x3C, -1.0f);
    const int iterations = argc > 2 ? std::atoi(argv[2]) : 200000;
    static SceneLive live;
    std::atomic<bool> done{false};
    std::atomic<uint64_t> produced{0};
    int failures = 0;
    uint64_t acquired = 0, dropped = 0, gap_frames = 0;

    std::thread consumer([&] {
        uint64_t last_seq = 0, last_serial = 0;
        while (true) {
            const bool finished = done.load(std::memory_order_acquire);
            const SceneLive::Published* p = live.acquire();
            if (!p) { if (finished) break; std::this_thread::yield(); continue; }
            ++acquired;
            dropped += p->dropped_before;
            // not torn: two globals written together by the fake guest must agree, and the copy in the header too
            if (p->frame.state.psys_tick != (p->frame.state.vbl_count ^ 0x5A5A5A5Au) || p->vbl_count != p->frame.state.vbl_count) ++failures;
            if (p->frame.lights.size() != 2 ||
                p->frame.lights[0].pos_local[0] != 3.0f || p->frame.lights[0].pos_local[1] != 4.0f ||
                p->frame.lights[0].range != 80.0f || p->frame.lights[0].intensity_scaled != 0.75f ||
                !(p->frame.lights[1].flags & 2) || p->frame.state.light_intensity != 0.4f) ++failures;
            if (p->sequence <= last_seq) ++failures;                               // strictly increasing
            if (p->dropped_before != p->sequence - last_seq - 1) ++failures;
            if (last_seq && p->dropped_before == 0) {
                // consecutive hand-over: serials are consecutive exactly when no present lacked an event
                const bool consecutive = p->frame.serial == last_serial + 1;
                if (consecutive != (p->gaps_before == 0)) ++failures;
            }
            if (p->gaps_before) ++gap_frames;
            last_seq = p->sequence;
            last_serial = p->frame.serial;
        }
    });

    // warm up, then count allocations of the producer side
    for (int i = 0; i < 16; ++i) { put32(ram, 0x8021CC94, i); put32(ram, 0x80157EE8, static_cast<uint32_t>(i) ^ 0x5A5A5A5Au); live.capture_event(ram.data()); live.on_present(); }
    const uint64_t allocs0 = g_allocs.load();
    double worst = 0, total = 0;
    uint64_t gaps_made = 0;
    for (int i = 16; i < iterations + 16; ++i) {
        if (i % 7 == 3) { live.on_present(); ++gaps_made; continue; }             // a presented frame without a capture event
        put32(ram, 0x8021CC94, static_cast<uint32_t>(i));
        put32(ram, 0x80157EE8, static_cast<uint32_t>(i) ^ 0x5A5A5A5Au);
        const auto t0 = std::chrono::steady_clock::now();
        SceneLive::pc_event(nullptr, ram.data(), SceneLive::kCapturePc, &live);
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        worst = us > worst ? us : worst; total += us;
        live.on_present();
        produced.fetch_add(1, std::memory_order_relaxed);
    }
    const uint64_t allocs1 = g_allocs.load();
    SceneLive::pc_event(nullptr, ram.data(), 0x80000000u, &live);                  // another PC: ignored
    const uint64_t caps = live.captures();
    done.store(true, std::memory_order_release);
    consumer.join();

    const uint64_t made = produced.load() + 16;
    if (caps != made) ++failures;
    if (live.gaps() != gaps_made) ++failures;
    if (allocs1 != allocs0) ++failures;
    if (acquired + dropped != made) ++failures;                                     // every capture was either seen or counted as dropped
    std::printf("captures %llu, acquired %llu, dropped %llu, presents without event %llu, frames flagged after a gap %llu, "
                "producer allocations %llu, capture mean %.1f us, worst %.1f us, failures %d\n",
                static_cast<unsigned long long>(made), static_cast<unsigned long long>(acquired), static_cast<unsigned long long>(dropped),
                static_cast<unsigned long long>(gaps_made), static_cast<unsigned long long>(gap_frames),
                static_cast<unsigned long long>(allocs1 - allocs0), total / (produced.load() ? produced.load() : 1), worst, failures);
    std::printf("RESULT: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
