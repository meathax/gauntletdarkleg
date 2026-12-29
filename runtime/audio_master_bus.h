#pragma once
// The one place where every host sound meets before the audio device (see audio_master_limiter.h).
//
// SDL sums the streams of a device itself and hard-clamps the sum at full scale, and each of our layers (the arcade DCS
// stream, the HD sound engine, the title theme, the menu sounds) is limited on its own, so their sum could clip. The bus
// owns ONE logical SDL device and does the mixing itself, in float without any clamp, inside the device's post-mix
// callback (the SDL audio thread): it pulls every registered stream (SDL converts each to the device format: rate, channels,
// the per-stream gain and frequency ratio all still apply), adds them, and runs the sum through the MasterLimiter. Streams are
// plain SDL_AudioStreams that are NOT bound to a device (SDL_GetAudioStreamData is called on them here), so their owners
// keep using SDL_PutAudioStreamData / SDL_ClearAudioStream / SDL_SetAudioStreamGain exactly as before.
//
// Pause: streams added as `pausable` (the game's DCS stream and the HD engine) are skipped while paused, which freezes
// their queues like SDL_PauseAudioStreamDevice did; the others (menu sounds, title theme) keep playing.
// A stream must be remove()d before it is destroyed; close() drops them all (call it before destroying streams at exit).
#include "audio_master_limiter.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>
#if defined(__SSE__) || defined(_M_X64) || defined(_M_AMD64)
#include <xmmintrin.h>
#endif

namespace gdl {

class MasterBus {
public:
    static MasterBus &get() { static MasterBus bus; return bus; }

    // Opens (or switches to) the playback device `wanted` (SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK or a physical id).
    // Idempotent for the device already open. Returns the logical device id, 0 on failure. Any thread.
    SDL_AudioDeviceID open(SDL_AudioDeviceID wanted) {
        std::lock_guard<std::mutex> og(open_m_);
        return open_locked(wanted);
    }
    // The device already open, else the system default (menu sounds that may come before the game's audio).
    SDL_AudioDeviceID open_current() {
        std::lock_guard<std::mutex> og(open_m_);
        if (const SDL_AudioDeviceID d = dev_.load()) return d;
        return open_locked(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
    }
    SDL_AudioDeviceID device() const { return dev_.load(); }
    // SDL migrates a logical default output automatically. An explicitly
    // opened endpoint instead keeps draining the mix silently after removal.
    // SDL sends a removal for its logical id as well as the physical one.
    bool output_changed(const SDL_AudioDeviceEvent &event, const std::string &preferred) {
        if (event.recording || preferred.empty()) return false;
        std::lock_guard<std::mutex> og(open_m_);
        if (event.type == SDL_EVENT_AUDIO_DEVICE_REMOVED)
            return event.which && event.which == dev_.load();
        if (event.type != SDL_EVENT_AUDIO_DEVICE_ADDED || wanted_ == event.which) return false;
        const char *name = SDL_GetAudioDeviceName(event.which);
        return name && preferred == name;
    }
    // The format streams must convert to (float, the device's channels and rate); false before a device is open.
    // Acquires open_m_ before m_ so a concurrent device switch cannot expose the transient dev_ == 0 window.
    bool mix_spec(SDL_AudioSpec &out) const {
        std::lock_guard<std::mutex> og(open_m_);
        std::lock_guard<std::mutex> lk(m_);
        if (!dev_.load() || mix_.freq <= 0) return false;
        out = mix_;
        return true;
    }
    // The device's native sample format (S16, F32, ...), channels and rate.
    bool native_spec(SDL_AudioSpec &out) const {
        std::lock_guard<std::mutex> og(open_m_);
        std::lock_guard<std::mutex> lk(m_);
        if (!dev_.load() || native_.freq <= 0) return false;
        out = native_;
        return true;
    }
    // Moves on each time the device starts to play in another format. SDL carries a default output over to the new system
    // default (headphones plugged in, a receiver switched on) without a word to us but the format of the next block, so
    // whoever keeps a copy of native_spec() takes it again when this has changed. Any thread.
    unsigned format_serial() const { return format_serial_.load(std::memory_order_acquire); }
    void add(SDL_AudioStream *stream, bool pausable, bool active = true) {
        if (!stream) return;
        std::lock_guard<std::mutex> lk(m_);
        for (auto &s : src_) if (s.stream == stream) { s.pausable = pausable; s.active = active; return; }
        if (mix_.freq > 0) SDL_SetAudioStreamFormat(stream, nullptr, &mix_);
        src_.push_back(Source{stream, pausable, active});
    }
    // Waits for a running mix block to finish, so the stream may be destroyed afterwards.
    void remove(SDL_AudioStream *stream) {
        std::lock_guard<std::mutex> lk(m_);
        for (size_t i = 0; i < src_.size(); ++i)
            if (src_[i].stream == stream) { src_.erase(src_.begin() + std::ptrdiff_t(i)); return; }
    }
    void set_active(SDL_AudioStream *stream, bool active) {
        std::lock_guard<std::mutex> lk(m_);
        for (auto &s : src_) if (s.stream == stream) s.active = active;
    }
    // Optional observer of the final, limited bus output (what the device receives), called on the SDL audio thread
    // with the bus mutex held (it must not call back into the bus). Unset = one relaxed atomic load per block.
    using Tap = void (*)(void *user, const float *interleaved, size_t frames, int channels, int freq);
    void set_tap(Tap fn, void *user) {
        std::lock_guard<std::mutex> lk(m_);
        tap_user_ = user;
        tap_.store(fn, std::memory_order_release);
    }
    void set_paused(bool paused) { paused_.store(paused, std::memory_order_release); }
    // The player closed the game: everything (arcade sound, HD music and loops, menu sounds) fades out within 60 ms and
    // stays silent until close(), while the hidden game still saves and shuts down. Any thread.
    void silence_for_exit() { silenced_.store(true, std::memory_order_release); }
    // Drops every stream and closes the device (before the streams are destroyed at exit).
    void close() {
        std::lock_guard<std::mutex> og(open_m_);
        const SDL_AudioDeviceID d = dev_.exchange(0);
        wanted_ = 0;
        if (d && (SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO)) SDL_CloseAudioDevice(d);
        std::lock_guard<std::mutex> lk(m_);
        src_.clear();
        paused_.store(false);
        silenced_.store(false);
        exit_gain_ = 1.0f;
        mix_ = SDL_AudioSpec{};
        native_ = SDL_AudioSpec{};
        cfg_channels_ = cfg_freq_ = 0;
    }
    MasterLimiter::Stats limiter_stats() const { std::lock_guard<std::mutex> lk(m_); return limiter_.stats(); }
    // Look-ahead delay the limiter adds to everything, in milliseconds.
    double latency_ms() const {
        std::lock_guard<std::mutex> lk(m_);
        return mix_.freq > 0 ? 1000.0 * double(limiter_.latency_frames()) / double(mix_.freq) : 0.0;
    }

private:
    MasterBus() = default;
    SDL_AudioDeviceID open_locked(SDL_AudioDeviceID wanted) {
        if (dev_.load() && wanted_ == wanted) return dev_.load();
        const SDL_AudioDeviceID d = SDL_OpenAudioDevice(wanted, nullptr);
        if (!d) return 0;
        // Keep the old output working until the replacement can pull audio.
        // Never let two device threads consume the same stream concurrently.
        if (!SDL_PauseAudioDevice(d) || !SDL_SetAudioPostmixCallback(d, &MasterBus::postmix, this)) {
            SDL_CloseAudioDevice(d);
            return 0;
        }
        SDL_AudioSpec native{};
        int frames = 0;
        if (!SDL_GetAudioDeviceFormat(d, &native, &frames) || native.freq <= 0 || native.channels <= 0) {
            native.format = SDL_AUDIO_F32; native.channels = 2; native.freq = 48000;   // corrected by the first block
        }
        if (const SDL_AudioDeviceID old = dev_.exchange(0)) SDL_CloseAudioDevice(old);   // m_ is not held
        wanted_ = 0;
        {
            std::lock_guard<std::mutex> lk(m_);
            native_ = native;
            cfg_channels_ = cfg_freq_ = 0;   // the next block reconfigures (and clears) the limiter
            mix_ = native;
            mix_.format = SDL_AUDIO_F32;
            for (auto &s : src_) SDL_SetAudioStreamFormat(s.stream, nullptr, &mix_);
        }
        if (!SDL_ResumeAudioDevice(d)) {
            SDL_CloseAudioDevice(d);
            return 0;
        }
        wanted_ = wanted;
        dev_.store(d);
        return d;
    }
    struct Source {
        SDL_AudioStream *stream = nullptr;
        bool pausable = false, active = true;
        bool had_signal = false, was_dry = false;
        float last[16] = {};
    };

    static void SDLCALL postmix(void *userdata, const SDL_AudioSpec *spec, float *buffer, int buflen) {
#if defined(__SSE__) || defined(_M_X64) || defined(_M_AMD64)
        struct ScopedFtzDaz {
            unsigned int saved = _mm_getcsr();
            ScopedFtzDaz() { _mm_setcsr(saved | 0x8040u); }
            ~ScopedFtzDaz() { _mm_setcsr(saved); }
        } ftz_daz_guard;
#endif
        auto &b = *static_cast<MasterBus *>(userdata);
        const int channels = spec->channels > 0 ? spec->channels : 2;
        const size_t samples = size_t(buflen > 0 ? buflen : 0) / sizeof(float);
        const size_t frames = samples / size_t(channels);
        if (!frames) return;
        std::lock_guard<std::mutex> lk(b.m_);
        if (channels != b.cfg_channels_ || spec->freq != b.cfg_freq_) {   // first block, or the device changed format
            b.cfg_channels_ = channels;
            b.cfg_freq_ = spec->freq;
            b.mix_ = *spec;
            b.mix_.format = SDL_AUDIO_F32;
            b.native_.channels = channels;
            b.native_.freq = spec->freq;
            b.format_serial_.fetch_add(1, std::memory_order_release);
            b.limiter_.configure(unsigned(channels), double(spec->freq));
            for (auto &s : b.src_) {
                SDL_SetAudioStreamFormat(s.stream, nullptr, &b.mix_);
                s.had_signal = false;
                s.was_dry = false;
                std::fill_n(s.last, 16, 0.0f);
            }
        }
        if (b.scratch_.size() < samples) b.scratch_.resize(samples);
        const bool paused = b.paused_.load(std::memory_order_acquire);
        float *tmp = b.scratch_.data();
        const int cap_ch = std::min(channels, 16);
        const size_t fade_len = std::max<size_t>(1, size_t(spec->freq > 0 ? spec->freq / 500 : 96));   // 2 ms raised-cosine
        auto emit_tail = [&](Source &s) {
            if (!s.had_signal) return;
            const size_t nfade = std::min(frames, fade_len);
            for (size_t f = 0; f < nfade; ++f) {
                const float u = float(f + 1) / float(nfade + 1);
                const float k = 0.5f + 0.5f * std::cos(3.14159265358979323846f * u);
                for (int c = 0; c < cap_ch; ++c) buffer[f * size_t(channels) + size_t(c)] += s.last[c] * k;
            }
            s.had_signal = false;
            s.was_dry = true;
            std::fill_n(s.last, cap_ch, 0.0f);
        };
        for (auto &s : b.src_) {
            if (!s.active || (s.pausable && paused)) { emit_tail(s); continue; }
            const int got = SDL_GetAudioStreamData(s.stream, tmp, int(samples * sizeof(float)));
            const size_t got_frames = got > 0 ? size_t(got) / (sizeof(float) * size_t(channels)) : 0;
            if (!got_frames) { emit_tail(s); continue; }
            const size_t n = got_frames * size_t(channels);
            for (size_t i = 0; i < n; ++i) if (!std::isfinite(tmp[i])) tmp[i] = 0.0f;
            if (s.was_dry) {   // smooth resume after underrun, pause, or deactivation
                const size_t nfade = std::min(got_frames, fade_len);
                for (size_t f = 0; f < nfade; ++f) {
                    const float u = float(f) / float(nfade);
                    const float k = 0.5f - 0.5f * std::cos(3.14159265358979323846f * u);
                    for (int c = 0; c < channels; ++c) tmp[f * size_t(channels) + size_t(c)] *= k;
                }
                s.was_dry = false;
            }
            if (got_frames < frames) {   // the stream ran dry inside this block: end with a 2 ms raised-cosine fade instead of a step
                const size_t nfade = std::min(got_frames, fade_len);
                for (size_t f = 0; f < nfade; ++f) {
                    const float u = float(f + 1) / float(nfade + 1);
                    const float k = 0.5f + 0.5f * std::cos(3.14159265358979323846f * u);
                    for (int c = 0; c < channels; ++c) tmp[(got_frames - nfade + f) * size_t(channels) + size_t(c)] *= k;
                }
                s.had_signal = false;
                s.was_dry = true;
                std::fill_n(s.last, cap_ch, 0.0f);
            } else {
                const size_t last_base = (got_frames - 1) * size_t(channels);
                for (int c = 0; c < cap_ch; ++c) s.last[c] = tmp[last_base + size_t(c)];
                s.had_signal = true;
            }
            for (size_t i = 0; i < n; ++i) buffer[i] += tmp[i];
        }
        b.limiter_.process(buffer, frames);
        if (b.silenced_.load(std::memory_order_acquire)) {
            const float step = spec->freq > 0 ? 1.0f / (0.06f * float(spec->freq)) : 1.0f;
            for (size_t f = 0; f < frames; ++f) {
                b.exit_gain_ = std::max(0.0f, b.exit_gain_ - step);
                for (int c = 0; c < channels; ++c) buffer[f * size_t(channels) + size_t(c)] *= b.exit_gain_;
            }
        }
        if (const Tap tap = b.tap_.load(std::memory_order_acquire)) tap(b.tap_user_, buffer, frames, channels, spec->freq);
    }

    mutable std::mutex m_;      // sources, formats, limiter (held by the audio thread for one block)
    mutable std::mutex open_m_;         // device open/close (never held together with m_ while waiting on the device thread)
    std::atomic<SDL_AudioDeviceID> dev_{0};
    SDL_AudioDeviceID wanted_ = 0;
    SDL_AudioSpec native_{}, mix_{};
    int cfg_channels_ = 0, cfg_freq_ = 0;   // what the limiter is configured for (audio thread, under m_)
    std::vector<Source> src_;
    std::vector<float> scratch_;
    std::atomic<bool> paused_{false}, silenced_{false};
    std::atomic<unsigned> format_serial_{0};
    float exit_gain_ = 1.0f;   // under m_
    std::atomic<Tap> tap_{nullptr};
    void *tap_user_ = nullptr;
    MasterLimiter limiter_;
};

}  // namespace gdl
