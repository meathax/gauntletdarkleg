#pragma once
// Music / voice stems (docs/audio/STEMS.md).
//
// The DCS board mixes music streams, narrator and character voices and every effect inside the DSP, so the host only
// ever receives one stereo stream. To treat the parts separately the board is run again as a "shadow": a second
// Dcs2 that is fed the exact same call sequence (dcs2.h, stem journal) with one change, in the words the host writes:
// every play command whose sound the shadow's role does not want is written with volume 0, the same trick the sound
// engine uses to silence replaced effects (dcs_command_filter.h). The board still receives, schedules and
// acknowledges the command, so voice allocation and timing are identical; only the sample is mixed at zero level.
// The shadow's output is the stem (music or voice); the remainder is mix minus stems, so a misclassified sound can
// only land in the wrong stem, never get lost.
#include "dcs_command_filter.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace gdl {

enum class StemRole : uint8_t {
    Identity,   // every command passes unchanged (self-test: the shadow must reproduce the mix exactly)
    Music,      // music streams and music sounds
    Voice,      // narrator and character voices
    Rest,       // everything else (self-test: music + voice + rest must reproduce the mix)
};

// Which DCS sound indices are music / narrator / character voice for the banks that are loaded now. Published by
// stems_poll() from guest RAM once per PCM block; read by the shadows' filters while the host writes commands.
// Double-buffered so a publish while armed never exposes a torn half-old/half-new bitset to ShadowWorker threads.
struct DcsStemRoutes {
    struct RouteBank {
        std::array<std::atomic<uint64_t>, 64> music{}, narrator{}, character{};
        static bool bit(const std::array<std::atomic<uint64_t>, 64> &a, unsigned index) {
            return index < 4096 && ((a[index >> 6].load(std::memory_order_relaxed) >> (index & 63)) & 1u);
        }
        bool is_music(unsigned i) const { return bit(music, i); }
        bool is_narrator(unsigned i) const { return bit(narrator, i); }
        bool is_voice(unsigned i) const { return bit(narrator, i) || bit(character, i); }
    };
    std::atomic<bool> armed{false};   // classification is valid (sound index readable, no bank load in progress)
    RouteBank banks_[2]{};
    std::atomic<uint32_t> active_{0};

    const RouteBank &current() const {
        return banks_[active_.load(std::memory_order_acquire) & 1u];
    }
    bool is_music(unsigned i) const { return current().is_music(i); }
    bool is_narrator(unsigned i) const { return current().is_narrator(i); }
    bool is_voice(unsigned i) const { return current().is_voice(i); }
    void publish(const std::array<uint64_t, 64> &m, const std::array<uint64_t, 64> &n, const std::array<uint64_t, 64> &c) {
        const uint32_t next = (active_.load(std::memory_order_relaxed) + 1u) & 1u;
        auto &bank = banks_[next];
        for (size_t i = 0; i < 64; ++i) {
            bank.music[i].store(m[i], std::memory_order_relaxed);
            bank.narrator[i].store(n[i], std::memory_order_relaxed);
            bank.character[i].store(c[i], std::memory_order_relaxed);
        }
        active_.store(next, std::memory_order_release);
    }
};
inline DcsStemRoutes dcs_stem_routes;

struct DcsStemStats {
    std::atomic<uint64_t> plays{0}, muted{0}, replies{0}, volume_cmds{0}, volume_muted{0}, stream_starts{0},
        stream_muted{0}, unsynced{0}, narrator_plays{0}, voice_plays{0};
};
inline DcsStemStats dcs_stem_stats;
// DSP cycle count of the board when the current word is written (for the diagnostic command log).
inline std::atomic<uint64_t> dcs_stem_clock{0};

// Classification names (also used by the tests): names are those of the game's sound index.
enum class SoundClass : uint8_t { Other, Music, Narrator, Character };
SoundClass classify_sound(const char *bank, const char *name);

// Reads the loaded sound index from guest RAM (little-endian physical RAM image) and publishes the class sets.
void stems_poll(const uint8_t *ram, size_t size);

// Command framing follower for one shadow. Same framing rules as DcsCommandFilter.
// The level a shadow gives the plays it does not want (volume byte << 8). Not 0: a voice at volume 0 stops being played
// out by the board (it never finishes and keeps its slot), which makes the shadow's voice allocation diverge from the
// primary's within a minute. 1/255 is -48 dB.
constexpr uint16_t kMuteVolume = kDcsMuteVolume;

class DcsStemFilter {
public:
    explicit DcsStemFilter(StemRole role = StemRole::Identity) : role_(role) {}
    // The primary board's own follower: rewrites, logs and counts nothing. It only knows, at any moment, which class of
    // sound holds each voice and where in a command the host is, for a shadow that starts later (adopt).
    static DcsStemFilter tracker() { DcsStemFilter f(StemRole::Identity); f.tracker_ = true; return f; }
    // Continue from the tracker's framing, unanswered plays and voice owners; the role stays.
    void adopt(const DcsStemFilter &tracker) {
        const StemRole role = role_;
        *this = tracker;
        role_ = role; tracker_ = false;
    }
    bool mid_command() const { return active_ && remaining_ != 0; }
    // Voices (0..6) that hold a sound this role does not want.
    unsigned unwanted_voices() const { return ~wanted_mask() & 0x7Fu; }
    StemRole role() const { return role_; }
    void reset() { active_ = false; pending_.clear_all(); owner_.fill(VoiceOwner::Unknown); }
    // One word written to the DCS data port. active: no board transfer in progress.
    uint16_t feed(uint16_t w, bool active);
    // One reply word read from the board (a non-empty read): attributes voices to the command it answers.
    void reply(uint16_t w);
    // Voices (bit v) that hold a sound this role wants, from the replies seen so far.
    unsigned owned_voices() const {
        unsigned mask = 0;
        for (unsigned v = 0; v < 8; ++v) if (owner_[v] != VoiceOwner::Unknown && wants_owner(owner_[v])) mask |= 1u << v;
        return mask;
    }
    // Test hook: DCS-time of the last narrator play passed to this filter (the host cycle counter value is supplied
    // by the board when it feeds words; see Dcs2::data_write).
    uint64_t narrator_plays() const { return narrator_plays_; }
private:
    // Who a voice belongs to, learned from the reply to the play that took it. A voice with no play (the music stream's)
    // is Unknown and counts as music: only the music shadow lets its volume updates through.
    enum class VoiceOwner : uint8_t { Unknown, Music, Voice, Other };
    bool wants_owner(VoiceOwner o) const {
        switch (role_) {
            case StemRole::Identity: return true;
            case StemRole::Music: return o == VoiceOwner::Music || o == VoiceOwner::Unknown;
            case StemRole::Voice: return o == VoiceOwner::Voice;
            case StemRole::Rest: return o == VoiceOwner::Other;
        }
        return true;
    }
    unsigned wanted_mask() const {
        unsigned mask = 0;
        for (unsigned v = 0; v < 8; ++v) if (wants_owner(owner_[v])) mask |= 1u << v;
        return mask;
    }
    VoiceOwner class_of_index(unsigned index) const;
    bool allows_index(unsigned index) const;
    StemRole role_;
    bool tracker_ = false;
    bool active_ = false, synced_ = false;
    unsigned remaining_ = 0, argument_ = 0;
    uint16_t command_ = 0;
    bool play_ = false, allowed_ = false;
    struct Pending {   // commands waiting for their reply (one reply word per command)
        std::array<uint8_t, 32> q{};
        unsigned head = 0, count = 0;   // bit0 = a play command, bit1 = allowed
        void push(uint8_t v) { if (count < q.size()) { q[(head + count) % q.size()] = v; ++count; } else { head = (head + 1) % q.size(); q[(head + count - 1) % q.size()] = v; } }
        bool pop(uint8_t &v) { if (!count) return false; v = q[head]; head = (head + 1) % q.size(); --count; return true; }
        void clear_all() { head = count = 0; }
    } pending_;
    std::array<VoiceOwner, 8> owner_{};
    uint64_t narrator_plays_ = 0;
};

}  // namespace gdl
