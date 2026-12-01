// Ambience preview (docs/audio/AMBIENCE.md): runs the host sound engine for one level with nothing else playing and
// writes what the player would hear from the ambience alone - beds and spots - as a 48 kHz stereo WAV, plus its level.
//   gdl_ambience_preview MAP_OR_PACK LEVEL_ID[,LEVEL_ID...] SECONDS OUT_PATTERN   (printf pattern, e.g. out_%X.wav; "" = none)
// LEVEL_ID is the 0x8021CBE8 value (realm << 8 | index, e.g. 0x403 = forest level 4). Prints the RMS (dBFS) after the
// 2.5 s fade-in, the sample peak and the number of spot one-shots started.
#include "sound_engine.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

int main(int argc, char **argv) {
    if (argc != 5) { std::fprintf(stderr, "usage: gdl_ambience_preview MAP LEVEL_ID[,LEVEL_ID...] SECONDS OUT_PATTERN\n"); return 2; }
    gdl::SoundEngine e;
    std::string err;
    std::vector<std::string> warn;
    if (!e.load_map(argv[1], err, &warn)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    for (const auto &w : warn) std::fprintf(stderr, "warning: %s\n", w.c_str());
    std::printf("loaded: %u beds, %.1f MB of clip data in memory\n", e.stats().beds, double(e.stats().clip_bytes) / 1048576.0);
    const double seconds = std::atof(argv[3]);
    std::vector<uint8_t> ram(0x800000, 0);
    auto w32 = [&](uint32_t a, uint32_t v) { std::memcpy(ram.data() + (a & 0x7FFFFFu), &v, 4); };
    const size_t block = 1024;
    std::vector<float> buf(block * 2);
    auto run = [&](size_t total, std::vector<float> *out) {
        for (size_t f = 0; f < total; f += block) {
            e.update(ram.data(), ram.size());
            const size_t n = std::min(block, total - f);
            std::fill(buf.begin(), buf.end(), 0.f);
            e.mix(buf.data(), n, gdl::SoundEngine::kRate);
            if (out) out->insert(out->end(), buf.begin(), buf.begin() + std::ptrdiff_t(n * 2));
        }
    };
    std::string list = argv[2];
    for (size_t at = 0; at <= list.size();) {
        const size_t comma = std::min(list.find(',', at), list.size());
        const uint32_t level = uint32_t(std::strtoul(list.substr(at, comma - at).c_str(), nullptr, 0));
        at = comma + 1;
        w32(0x8021CC00u, 0x400D);  // out of play: previous beds fade out
        run(size_t(3.0 * gdl::SoundEngine::kRate), nullptr);
        const uint64_t spots0 = e.stats().started;
        w32(0x8021CC00u, 0x400F);       // in play
        w32(0x8021CDD0u, 0);            // no bank load
        w32(0x8021CE90u, level >> 8);   // realm
        w32(0x8021CBE8u, level);        // level id
        std::vector<float> mix;
        run(size_t(seconds * gdl::SoundEngine::kRate), &mix);
        double acc = 0; float peak = 0;
        const size_t from = std::min(mix.size(), size_t(3.0 * gdl::SoundEngine::kRate) * 2);
        for (size_t i = from; i < mix.size(); ++i) { acc += double(mix[i]) * mix[i]; peak = std::max(peak, std::fabs(mix[i])); }
        const double rms = std::sqrt(acc / double(std::max<size_t>(1, mix.size() - from)));
        std::printf("level 0x%X rms %.1f dBFS peak %.1f dBFS spots %llu\n", level, 20 * std::log10(std::max(rms, 1e-9)),
                    20 * std::log10(std::max<double>(peak, 1e-9)), (unsigned long long)(e.stats().started - spots0));
        std::fflush(stdout);
        char path[1024];
        std::snprintf(path, sizeof path, argv[4], level);
        if (!*argv[4]) continue;
        std::ofstream o(path, std::ios::binary);
        auto u32 = [&](uint32_t v) { o.write(reinterpret_cast<const char *>(&v), 4); };
        auto u16 = [&](uint16_t v) { o.write(reinterpret_cast<const char *>(&v), 2); };
        const uint32_t bytes = uint32_t(mix.size() * 2);
        o.write("RIFF", 4); u32(36 + bytes); o.write("WAVEfmt ", 8); u32(16); u16(1); u16(2); u32(gdl::SoundEngine::kRate);
        u32(gdl::SoundEngine::kRate * 4); u16(4); u16(16); o.write("data", 4); u32(bytes);
        for (float v : mix) { const int16_t q = int16_t(std::lround(std::fmax(-1.f, std::fmin(1.f, v)) * 32767.f)); o.write(reinterpret_cast<const char *>(&q), 2); }
    }
    return 0;
}
