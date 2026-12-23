// Audio file decoding for the host sound engine: WAV, FLAC, MP3 (third_party/miniaudio, pinned in
// third_party/dependency_downloads.json) and Ogg Vorbis (third_party/stb_vorbis, compiled in stb_vorbis_impl.c).
// Not miniaudio's own copy of stb_vorbis: that is 1.22, which frees wild pointers on a damaged file, and with both
// copies in the library the linker took it for the HD sound packs too.
#include "audio_decode.h"

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#endif
#define STB_VORBIS_HEADER_ONLY
#include "../third_party/stb_vorbis/stb_vorbis.c"
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DEVICE_IO
#define MA_NO_THREADING
#define MA_NO_ENGINE
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_GENERATION
#define MA_NO_ENCODING
#include "../third_party/miniaudio/miniaudio.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include <filesystem>
#include <fstream>
#include <algorithm>

namespace gdl {
namespace {
#if __cplusplus >= 202002L
std::filesystem::path utf8_path(const std::string &s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
#else
std::filesystem::path utf8_path(const std::string &s) { return std::filesystem::u8path(s); }
#endif
}  // namespace

bool decode_audio_file(const std::string &path, DecodedAudio &out, std::string &error, unsigned rate, unsigned channels,
                       uint64_t max_frames) {
    ma_decoder_config config = ma_decoder_config_init(ma_format_f32, channels, rate);
    config.resampling.linear.lpfOrder = MA_MAX_FILTER_ORDER;  // steepest anti-alias filter of the built-in resampler
    ma_decoder dec;
#ifdef _WIN32
    // Library paths can pass MAX_PATH (260): open through the \\?\ prefix, which needs an absolute, normalised path.
    std::error_code ec;
    std::filesystem::path fs = std::filesystem::absolute(utf8_path(path), ec).lexically_normal();
    if (ec) fs = utf8_path(path);
    fs.make_preferred();
    if (fs.native().size() >= 240 && fs.native().rfind(L"\\\\?\\", 0) != 0 && fs.is_absolute())
        fs = std::filesystem::path(L"\\\\?\\" + fs.native());
    const ma_result opened = ma_decoder_init_file_w(fs.c_str(), &config, &dec);
#else
    const std::filesystem::path fs = utf8_path(path);
    const ma_result opened = ma_decoder_init_file(fs.c_str(), &config, &dec);
#endif
    if (opened != MA_SUCCESS) {
        error = (std::filesystem::exists(fs) ? "unsupported or corrupt audio file " : "cannot open ") + path;
        return false;
    }
    out.channels = dec.outputChannels;
    out.rate = dec.outputSampleRate;
    out.pcm.clear();
    out.truncated = false;
    if (out.channels == 0 || out.channels > 8 || out.rate < 4000 || out.rate > 384000) {
        ma_decoder_uninit(&dec);
        error = "unusable audio format in " + path;
        return false;
    }
    const uint64_t limit = max_frames ? max_frames : uint64_t(out.rate) * 600;  // 10 minutes
    std::vector<float> chunk(size_t(4096) * out.channels);
    uint64_t frames = 0;
    for (;;) {
        ma_uint64 got = 0;
        const uint64_t want = std::min<uint64_t>(4096, limit - frames);
        if (want == 0) {
            ma_uint64 probe = 0;
            ma_decoder_read_pcm_frames(&dec, chunk.data(), 1, &probe);
            out.truncated = probe > 0;
            if (out.truncated && !max_frames) { ma_decoder_uninit(&dec); error = "audio file longer than 10 minutes: " + path; return false; }
            break;
        }
        const ma_result r = ma_decoder_read_pcm_frames(&dec, chunk.data(), want, &got);
        out.pcm.insert(out.pcm.end(), chunk.begin(), chunk.begin() + std::ptrdiff_t(got * out.channels));
        frames += got;
        if (r != MA_SUCCESS || got == 0) break;
    }
    ma_decoder_uninit(&dec);
    if (out.pcm.empty()) { error = "no audio frames in " + path; return false; }
    return true;
}

}  // namespace gdl
