// Boss sound map check (boss audio, 2026-11-28). Not part of the CMake build; compile by hand next to the engine:
//   clang++ -O2 -std=gnu++17 -Iruntime tools/audio/boss_map_check.cpp runtime/sound_engine.cpp runtime/audio_decode.cpp \
//           runtime/sound_events.cpp runtime/stb_vorbis_impl.c -o boss_map_check.exe
//   boss_map_check.exe tools/audio/maps/sound_design.map CUES.txt
// CUES.txt: one BANK/NAME per line. Loads the map with the real engine (SoundEngine::load_map: every file decoded),
// then raises one synthetic SoundEvent per cue exactly as runtime/sound_events.cpp would and checks that the engine
// matched it iff the map has a rule for the key, that a matched cue starts at least one voice, and that unknown keys
// (negative controls) do not match. Prints one line per cue and a summary; exit code 1 on any mismatch.
#include "sound_engine.h"
#include "sound_events.h"

#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace gdl;

static std::string upper(std::string s) {
    for (auto &c : s) c = char(std::toupper((unsigned char)c));
    return s;
}

int main(int argc, char **argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: boss_map_check MAP CUES.txt\n"); return 2; }
    // Keys the map defines (first token of each rule line).
    std::set<std::string> mapped;
    {
        std::ifstream m(argv[1]);
        std::string line;
        while (std::getline(m, line)) {
            if (line.empty() || line[0] == '#' || line.rfind("master_gain_db", 0) == 0 || line.rfind("ambience", 0) == 0) continue;
            std::istringstream is(line);
            std::string key;
            is >> key;
            mapped.insert(upper(key));
        }
    }
    SoundEngine engine;
    std::string err;
    std::vector<std::string> warn;
    if (!engine.load_map(argv[1], err, &warn)) { std::fprintf(stderr, "load_map failed: %s\n", err.c_str()); return 1; }
    for (const auto &w : warn) std::printf("WARNING %s\n", w.c_str());
    std::printf("map loaded: %u rules, %u clips, %.1f MB, %zu warnings\n", engine.stats().rules, engine.stats().clips,
                double(engine.stats().clip_bytes) / 1048576.0, warn.size());
    std::ifstream cues(argv[2]);
    std::string key;
    int failures = 0, matched = 0, silent = 0;
    float t = 1.0f;
    std::vector<float> sink(2 * 2048);
    auto fire = [&](const std::string &k, bool &hit, uint64_t &started, uint64_t &skipped) {
        const auto slash = k.find('/');
        SoundEvent e;
        e.bank = k.substr(0, slash);
        e.name = k.substr(slash + 1);
        e.game_time = t += 1.0f;  // clear of the 30 ms retrigger window
        const auto before = engine.stats();
        engine.event(e);
        const auto after = engine.stats();
        hit = after.matched == before.matched + 1;
        started = after.started - before.started;
        skipped = after.skipped_chance - before.skipped_chance;
        engine.mix(sink.data(), 2048, 48000);  // let voices advance so the 64-voice pool never stalls the check
    };
    while (std::getline(cues, key)) {
        if (key.empty()) continue;
        bool hit = false;
        uint64_t started = 0, skipped = 0;
        fire(key, hit, started, skipped);
        const bool want = mapped.count(upper(key)) != 0;
        const bool ok = hit == want && (!want || started + skipped >= 1);
        if (!ok) ++failures;
        matched += hit;
        silent += !want;
        std::printf("%s %-28s mapped=%d matched=%d voices_started=%llu\n", ok ? "ok  " : "FAIL", key.c_str(), want, hit,
                    (unsigned long long)started);
    }
    // Negative controls: cues the map must not know.
    for (const char *neg : {"YETI/S_NOSUCHCUE", "NOSUCHBANK/S_YETIDEATH", "LICH/S_LICHDETH2"}) {
        bool hit = false;
        uint64_t started = 0, skipped = 0;
        fire(neg, hit, started, skipped);
        if (hit || started) { ++failures; std::printf("FAIL negative control %s matched\n", neg); }
        else std::printf("ok   negative control %s does not match\n", neg);
    }
    std::printf("cues matched %d, without a rule %d, failures %d\n", matched, silent, failures);
    return failures ? 1 : 0;
}
