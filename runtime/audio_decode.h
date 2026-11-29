#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace gdl {
struct DecodedAudio {
    std::vector<float> pcm;  // interleaved
    unsigned channels = 0;
    unsigned rate = 0;
    bool truncated = false;  // the file is longer than max_frames
};
// Decodes a WAV/FLAC/MP3/OGG file (UTF-8 path) to float. rate 0 keeps the file's rate, channels 0 its channel
// count (1 downmixes); max_frames 0 reads the whole file (up to 10 minutes).
bool decode_audio_file(const std::string &path, DecodedAudio &out, std::string &error, unsigned rate = 0,
                       unsigned channels = 0, uint64_t max_frames = 0);
}  // namespace gdl
