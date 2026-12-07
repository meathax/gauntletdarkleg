// Offline renderer for the host audio path (docs/AUDIO_ENHANCEMENTS.md).
// Runs the exact runtime code headlessly: "sdl" = host_pcm_to_stereo + SDL's
// audio stream (the unenhanced playback path), "enh" = host_pcm_to_stereo_unity
// + AudioEnhancer (+ SDL's stream when the enhancer leaves resampling to SDL).
// Input is a GDLPCM1 capture or a synthetic DCS-rate signal.
//   gdl_audio_render IN OUT.wav [--mode sdl|enh] [--resampler R] [--dynamics D]
//     [--spatial S] [--reverb V] [--room open|hall|cavern|chamber] [--gain DB]
//     [--rate HZ] [--channels N] [--start S] [--dur S]
//     [--music original|enhanced] [--voice original|enhanced] [--ducking off|on]
//     [--music-file STEM.gdlpcm] [--voice-file STEM.gdlpcm]   (stems captured with GDL_STEM_CAPTURE, docs/audio/STEMS.md)
// IN: file.gdlpcm | tone:HZ[:DBFS] | sweep | impulse   (synthetic: 31250 Hz, 240-frame blocks)
#include "audio_enhance.h"
#include "audio_output.h"
#include "dcs_stems.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
struct Block { uint32_t num, den; std::vector<int16_t> pcm; };  // pcm: DCS ch0=right, ch1=left

std::vector<Block> load(const std::string &in) {
    std::vector<Block> blocks;
    auto synth = [&](size_t frames, auto fn) {
        const double fs = 31250;
        for (size_t at = 0; at < frames; at += 240) {
            Block b{16000000, 512, std::vector<int16_t>(240 * 2)};
            for (size_t i = 0; i < 240; ++i) {
                const double l = fn(double(at + i) / fs, at + i), r = l;
                b.pcm[2 * i] = int16_t(std::lround(std::clamp(r, -1.0, 32767.0 / 32768) * 32768));
                b.pcm[2 * i + 1] = int16_t(std::lround(std::clamp(l, -1.0, 32767.0 / 32768) * 32768));
            }
            blocks.push_back(std::move(b));
        }
    };
    if (in.rfind("tone:", 0) == 0) {
        double hz = std::stod(in.substr(5)), db = -6;
        if (auto c = in.find(':', 5); c != std::string::npos) db = std::stod(in.substr(c + 1));
        const double a = std::pow(10, db / 20);
        synth(31250 * 5, [&](double t, size_t) { return a * std::sin(2 * 3.14159265358979 * hz * t); });
    } else if (in == "sweep") {   // log sweep 20 Hz .. 15.5 kHz, -6 dBFS, 10 s
        const double T = 10, f0 = 20, f1 = 15500, k = std::log(f1 / f0);
        synth(31250 * 10, [&](double t, size_t) { return 0.5 * std::sin(2 * 3.14159265358979 * f0 * T / k * (std::exp(t / T * k) - 1)); });
    } else if (in == "impulse") {
        synth(31250 * 3, [&](double, size_t n) { return n == 31250 ? 0.5 : 0.0; });
    } else {
        std::ifstream f(in, std::ios::binary);
        std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
        if (b.size() < 24 || std::memcmp(b.data(), "GDLPCM1\0", 8)) throw std::runtime_error("not a GDLPCM1 file: " + in);
        size_t i = 24;
        while (i + 12 <= b.size()) {
            uint32_t h[3]; std::memcpy(h, &b[i], 12); i += 12;
            if (!h[1] || size_t(h[2]) * 4 > b.size() - i) throw std::runtime_error("truncated GDLPCM1 file: " + in);
            Block blk{h[0], h[1], std::vector<int16_t>(size_t(h[2]) * 2)};
            std::memcpy(blk.pcm.data(), &b[i], size_t(h[2]) * 4); i += size_t(h[2]) * 4;
            blocks.push_back(std::move(blk));
        }
    }
    return blocks;
}

void write_wav(const std::string &path, const std::vector<float> &x, unsigned ch, unsigned rate) {
    std::ofstream f(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<char *>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<char *>(&v), 2); };
    const uint32_t bytes = uint32_t(x.size() * 4);
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8); u32(16); u16(3); u16(uint16_t(ch)); u32(rate);
    u32(rate * ch * 4); u16(uint16_t(ch * 4)); u16(32); f.write("data", 4); u32(bytes);
    f.write(reinterpret_cast<const char *>(x.data()), std::streamsize(bytes));
}
}  // namespace

int main(int argc, char **argv) try {
    if (argc < 3) { std::cerr << "usage: see source header\n"; return 2; }
    std::string in = argv[1], outp = argv[2], mode = "sdl", rs = "standard", dy = "full", sp = "stereo", rv = "off", room;
    std::string mu = "original", vo = "original", du = "off", music_file, voice_file;
    double gain = 12, start = 0, dur = 1e9; unsigned rate = 48000, channels = 2;
    for (int i = 3; i + 1 < argc; i += 2) {
        const std::string k = argv[i], v = argv[i + 1];
        if (k == "--mode") mode = v; else if (k == "--resampler") rs = v; else if (k == "--dynamics") dy = v;
        else if (k == "--spatial") sp = v; else if (k == "--reverb") rv = v; else if (k == "--room") room = v;
        else if (k == "--gain") gain = std::stod(v); else if (k == "--rate") rate = unsigned(std::stoul(v));
        else if (k == "--channels") channels = unsigned(std::stoul(v)); else if (k == "--start") start = std::stod(v);
        else if (k == "--dur") dur = std::stod(v);
        else if (k == "--music") mu = v; else if (k == "--voice") vo = v; else if (k == "--ducking") du = v;
        else if (k == "--music-file") music_file = v; else if (k == "--voice-file") voice_file = v; else throw std::runtime_error("unknown option " + k);
    }
    using R = gdl::AudioRoom;
    gdl::set_host_audio_room(room == "open" ? R::OpenAir : room == "hall" ? R::Hall : room == "cavern" ? R::Cavern : room == "chamber" ? R::Chamber : R::Unknown);
    gdl::set_host_output_gain_db(float(gain));
    const auto blocks = load(in);
    const auto music_blocks = music_file.empty() ? std::vector<Block>() : load(music_file);
    const auto voice_blocks = voice_file.empty() ? std::vector<Block>() : load(voice_file);
    if ((!music_blocks.empty() && music_blocks.size() != blocks.size()) || (!voice_blocks.empty() && voice_blocks.size() != blocks.size()))
        throw std::runtime_error("stem capture and mix capture have different block counts");
    const auto opt = gdl::AudioEnhanceOptions::from_settings(rs, dy, sp, rv, mu, vo, du);
    gdl::AudioEnhancer enh;
    enh.configure(opt, rate, channels, 0);
    unsigned oc = mode == "enh" ? enh.output_channels() : 2;
    SDL_AudioStream *stream = nullptr; unsigned stream_rate = 0, stream_ch = 0;
    std::vector<float> out, tmp, enh_out;
    auto drain = [&]() {
        for (;;) {
            const int avail = SDL_GetAudioStreamAvailable(stream);
            if (avail <= 0) break;
            tmp.resize(size_t(avail) / 4);
            const int got = SDL_GetAudioStreamData(stream, tmp.data(), avail);
            if (got <= 0) break;
            out.insert(out.end(), tmp.begin(), tmp.begin() + got / 4);
        }
    };
    auto via_sdl = [&](const float *x, size_t frames, unsigned src_rate, float ratio, unsigned ch) {
        if (!stream || src_rate != stream_rate || ch != stream_ch) {
            SDL_AudioSpec s{SDL_AUDIO_F32, int(ch), int(src_rate)}, d{SDL_AUDIO_F32, int(ch), int(rate)};
            if (!stream) stream = SDL_CreateAudioStream(&s, &d); else SDL_SetAudioStreamFormat(stream, &s, nullptr);
            if (!stream) throw std::runtime_error(SDL_GetError());
            stream_rate = src_rate; stream_ch = ch;
        }
        SDL_SetAudioStreamFrequencyRatio(stream, ratio);
        SDL_PutAudioStreamData(stream, x, int(frames * ch * 4));
        drain();
    };
    double sdl_seconds = 0, in_seconds = 0;
    size_t block_no = 0;
    for (const auto &b : blocks) {
        const size_t frames = b.pcm.size() / 2;
        const size_t this_block = block_no++;
        const double src = double(b.num) / b.den;
        in_seconds += frames / src;
        const auto r = gdl::host_audio_rate(b.num, b.den);
        if (mode == "sdl") {
            auto st = gdl::host_pcm_to_stereo(b.pcm.data(), frames, src);
            const auto t0 = std::chrono::steady_clock::now();
            via_sdl(st.data(), frames, r.nominal_hz, r.frequency_ratio, 2);
            sdl_seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        } else {
            auto st = gdl::host_pcm_to_stereo_unity(b.pcm.data(), frames, src);
            enh_out.clear();
            std::vector<float> sm, sv;
            if (!music_blocks.empty()) sm = gdl::host_pcm_to_stereo_unity(music_blocks[this_block].pcm.data(), frames, src);
            if (!voice_blocks.empty()) sv = gdl::host_pcm_to_stereo_unity(voice_blocks[this_block].pcm.data(), frames, src);
            gdl::dcs_stem_stats.voice_plays.fetch_add(1);   // offline there is no command stream: keep the voice gate open
            enh.process_stems(st.data(), sm.empty() ? nullptr : sm.data(), sv.empty() ? nullptr : sv.data(), frames, src, float(gain), enh_out);
            if (enh.resamples()) out.insert(out.end(), enh_out.begin(), enh_out.end());
            else if (!enh_out.empty()) via_sdl(enh_out.data(), enh_out.size() / oc, r.nominal_hz, r.frequency_ratio, oc);
        }
    }
    if (stream) { SDL_FlushAudioStream(stream); drain(); SDL_DestroyAudioStream(stream); }
    const size_t total = out.size() / oc;
    const size_t a = std::min(total, size_t(start * rate)), e = std::min(total, a + size_t(std::min(dur, 1e7) * rate));
    std::vector<float> clip(out.begin() + std::ptrdiff_t(a * oc), out.begin() + std::ptrdiff_t(e * oc));
    write_wav(outp, clip, oc, rate);
    const auto s = enh.stats();
    std::printf("frames_out=%zu channels=%u rate=%u input_seconds=%.3f\n", total, oc, rate, in_seconds);
    if (mode == "enh")
        std::printf("enhancer: %.4f ms per 10 ms of audio (process %.3f s), limited_frames=%llu, peak_out=%.4f, latency_frames=%u\n",
                    s.process_seconds / in_seconds * 10.0, s.process_seconds, (unsigned long long)s.limited_frames, s.peak_out, enh.latency_frames());
    else std::printf("sdl stream: %.4f ms per 10 ms of audio\n", sdl_seconds / in_seconds * 10.0);
    return 0;
} catch (const std::exception &e) { std::cerr << "error: " << e.what() << '\n'; return 1; }
