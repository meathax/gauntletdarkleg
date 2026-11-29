// gdl_sound_pack MAP OUT.gdlsnd: load a sound map exactly as the player does and write it as an HD sound pack
// (runtime/sound_engine.h). Fails on any warning, so a pack never silently lacks a sound the map names.
#include "sound_engine.h"

#include <cstdio>
#include <string>
#include <vector>

int main(int argc, char **argv) {
    if (argc != 3) { std::fprintf(stderr, "usage: gdl_sound_pack MAP OUT.gdlsnd\n"); return 2; }
    gdl::SoundEngine engine;
    std::string error;
    std::vector<std::string> warnings;
    if (!engine.load_map(argv[1], error, &warnings)) { std::fprintf(stderr, "%s\n", error.c_str()); return 1; }
    for (const auto &w : warnings) std::fprintf(stderr, "warning: %s\n", w.c_str());
    if (!warnings.empty()) { std::fprintf(stderr, "%zu warning(s): fix the map before packing\n", warnings.size()); return 1; }
    if (!engine.save_pack(argv[2], error)) { std::fprintf(stderr, "%s\n", error.c_str()); return 1; }
    gdl::SoundEngine check;  // the pack must load back to the same design
    if (!check.load_pack(argv[2], error)) { std::fprintf(stderr, "reload failed: %s\n", error.c_str()); return 1; }
    const auto a = engine.stats(), b = check.stats();
    if (a.rules != b.rules || a.clips != b.clips || a.beds != b.beds || a.clip_bytes != b.clip_bytes) {
        std::fprintf(stderr, "reload mismatch\n");
        return 1;
    }
    std::printf("%u rules, %u clips, %u beds, %.0f MB, %zu warnings -> %s\n", a.rules, a.clips, a.beds,
                double(a.clip_bytes) / 1048576.0, warnings.size(), argv[2]);
    return 0;
}
