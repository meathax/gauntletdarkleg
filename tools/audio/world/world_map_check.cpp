// World emitter check (docs/audio/WORLD_SOUNDS.md "Checks"). Not part of the CMake build; link it against the game build's
// audio libraries (B = build/seamless/native, after building gdl_port):
//   clang++ -O2 -std=gnu++17 -Iruntime tools/audio/world/world_map_check.cpp $B/libgdl_audio_output.a $B/libgdl_output_paths.a \
//           $B/libgdl_opus.a -o build/agent_world/world_map_check.exe
//   world_map_check.exe MAP LEVEL_HEX [LEVEL_HEX ...]   (MAP: "master_gain_db -3" + emitters.world_lines(prefix=<absolute sfx/>))
// Loads the map with the real engine (every emitter loop and one-shot decoded), then per level: a fake guest RAM in play
// (0x8021CC00 = 0x400F) on that level, and for every source kind one source published through world_sound_hints.h 3 units
// from the listener (boats and movers moving at 6 u/s, the wind edge fully exposed). Per kind it prints the loops that
// started, the one-shots fired and the output level over 4 s. Negative controls: the same source published for another
// level and 500 units away must add nothing (under 1/30 of the power of the level's air layer, which the engine always plays
// in play), outside play the output must be silent. Exit 1 when a control plays or the map does not load.
#include "sound_engine.h"
#include "world_sound_hints.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace gdl;

struct Ram {
    std::vector<uint8_t> b = std::vector<uint8_t>(0x800000, 0);
    void w32(uint32_t a, uint32_t v) { std::memcpy(b.data() + (a & 0x7FFFFFu), &v, 4); }
};

static world_sound::Source make(unsigned kind, float dist) {
    world_sound::Source s;
    s.kind = uint8_t(kind);
    s.id = uint16_t(100 + kind);
    for (int k = 0; k < 3; ++k) { s.lo[k] = -1; s.hi[k] = 1; }
    s.lo[0] += dist; s.hi[0] += dist;
    if (kind == world_sound::kBoat || kind == world_sound::kMover) { s.flags = world_sound::kDynamic; s.vel[2] = 6; s.speed = 6; }
    if (kind == world_sound::kWindEdge) { s.flags = world_sound::kDynamic; s.speed = 1; s.id = 0xFFFF; }
    return s;
}

// Runs SECONDS of updates and mixes; returns the output level in dBFS (RMS over the last half).
static double run(SoundEngine &e, Ram &g, double seconds) {
    std::vector<float> blk(2 * 960);
    double acc = 0;
    size_t n = 0;
    const int blocks = int(seconds * 50);
    for (int i = 0; i < blocks; ++i) {
        e.update(g.b.data(), g.b.size());
        std::fill(blk.begin(), blk.end(), 0.f);
        e.mix(blk.data(), 960, 48000);
        if (i >= blocks / 2) for (float v : blk) { acc += double(v) * v; ++n; }
    }
    return n && acc > 0 ? 10 * std::log10(acc / double(n)) : -200.0;
}

int main(int argc, char **argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: world_map_check MAP LEVEL_HEX [LEVEL_HEX ...]\n"); return 2; }
    SoundEngine e;
    std::string err;
    std::vector<std::string> warn;
    if (!e.load_map(argv[1], err, &warn)) { std::fprintf(stderr, "load_map failed: %s\n", err.c_str()); return 1; }
    for (const auto &w : warn) std::printf("WARNING %s\n", w.c_str());
    const auto st0 = e.stats();
    std::printf("map loaded: %u rules, %u beds, %u emitter rules, %.1f MB of clips, %zu warnings\n", st0.rules, st0.beds, st0.emitter_rules,
                double(st0.clip_bytes) / 1048576.0, warn.size());
    int bad = 0;
    for (int a = 2; a < argc; ++a) {
        const uint32_t level = uint32_t(std::strtoul(argv[a], nullptr, 16));
        Ram g;
        g.w32(0x8021CC00u, 0x400F);
        g.w32(0x8021CE90u, level >> 8);
        g.w32(0x8021CBE8u, level);
        world_sound::publish(level, nullptr, 0);
        const double base = run(e, g, 12);                              // the level in play with no source (the engine's air layer)
        const double pb = std::pow(10.0, base / 10);
        auto over = [&](double lvl) { const double p = std::pow(10.0, lvl / 10) - pb; return p > pb * 1e-3 ? 10 * std::log10(p) : -200.0; };
        std::printf("level 0x%X (baseline without sources %.1f dBFS; levels below are the emitters' own share)\n", level, base);
        for (unsigned k = 1; k < world_sound::kKindCount; ++k) {
            world_sound::publish(level, nullptr, 0);
            run(e, g, 7);                                              // let the previous kind and its reverb tail fade out
            const auto s = make(k, 3);
            world_sound::publish(level, &s, 1);
            const auto before = e.stats();
            double peak_voices = 0;
            double lvl = -200;
            {
                std::vector<float> blk(2 * 960);
                double acc = 0; size_t n = 0;
                for (int i = 0; i < 200; ++i) {                        // 4 s
                    e.update(g.b.data(), g.b.size());
                    std::fill(blk.begin(), blk.end(), 0.f);
                    e.mix(blk.data(), 960, 48000);
                    peak_voices = std::max(peak_voices, double(e.stats().emitters));
                    if (i >= 100) for (float v : blk) { acc += double(v) * v; ++n; }
                }
                lvl = acc > 0 ? 10 * std::log10(acc / double(n)) : -200.0;
            }
            const auto after = e.stats();
            std::printf("  %-9s loops %.0f  one-shots %llu  level %7.1f dBFS\n", world_sound::kind_name(k), peak_voices,
                        (unsigned long long)(after.emitter_shots - before.emitter_shots), over(lvl));
        }
        // negative controls on the lava/torch/waterfall kinds (every scope has them)
        const world_sound::Source src[3] = {make(world_sound::kLava, 3), make(world_sound::kTorch, 2), make(world_sound::kWaterfall, 4)};
        world_sound::publish(level, nullptr, 0); run(e, g, 7);
        // a control passes when no loop is selected and no one-shot fires (the level share is printed for information: the
        // air layer's own swell makes small shares noisy)
        uint64_t shots = 0;
        unsigned loops = 0;
        auto ctl = [&](double secs) {
            const auto b = e.stats();
            const double l = run(e, g, secs);
            shots = e.stats().emitter_shots - b.emitter_shots;
            loops = e.stats().emitters;
            return l;
        };
        world_sound::publish(level ^ 0x1, src, 3);
        const double other = ctl(12);
        const bool ok_other = !shots && !loops;
        world_sound::publish(level, nullptr, 0); run(e, g, 7);
        world_sound::publish(level, src, 3);
        g.w32(0x8021CC00u, 0x4001);
        const double menu = ctl(12);
        const bool ok_menu = !shots && !loops && menu < -150;
        g.w32(0x8021CC00u, 0x400F);
        world_sound::Source far[3] = {make(world_sound::kLava, 500), make(world_sound::kTorch, 500), make(world_sound::kWaterfall, 500)};
        world_sound::publish(level, nullptr, 0); run(e, g, 7);
        world_sound::publish(level, far, 3);
        const double distant = ctl(12);
        const bool ok_far = !shots && !loops;
        world_sound::publish(level, src, 3);
        const double pos = ctl(8);
        const bool ok_pos = loops >= 3 && over(pos) > base - 6;
        std::printf("  controls: other level %s (share %.1f), outside play %s (total %.1f), 500 u away %s (share %.1f), "
                    "positive %s (%u loops, share %.1f dBFS)\n", ok_other ? "silent" : "PLAYS", over(other), ok_menu ? "silent" : "PLAYS", menu,
                    ok_far ? "silent" : "PLAYS", over(distant), ok_pos ? "plays" : "SILENT", loops, over(pos));
        if (!ok_other || !ok_menu || !ok_far || !ok_pos) { std::printf("  CONTROL FAILED\n"); ++bad; }
    }
    return bad ? 1 : 0;
}
