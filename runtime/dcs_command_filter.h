#pragma once
// Host sound overhaul (docs/audio/SOUND_ENGINE.md): silences the DCS plays whose sound the host engine replaces.
//
// A play leaves the game as three words on the IOASIC sound port (AudioPlaySound 0x800461A8, DcsNbSend
// 0x800D4B38): DCS index (< 0x1000), volume << 8 | a4, channel. The filter follows the command framing that
// DcsNbSend emits and lowers the volume byte of a suppressed play to 1, so the board still receives, acknowledges and
// times the command exactly as before; only its sample is mixed at 1 of 255 (see feed). It never touches a word while a
// board transfer is active, while the engine is disarmed (bank loading, monitor mode, outside play), or after an
// unrecognised command word until the next known 0x55xx command re-establishes the framing.
#include <array>
#include <atomic>
#include <cstdint>

namespace gdl {

// The level given to a play that is silenced (volume byte << 8): 1/255, -48 dB.
constexpr uint16_t kDcsMuteVolume = 0x0100;

struct DcsSuppression {
    std::atomic<bool> armed{false};
    std::array<std::atomic<uint64_t>, 64> bits{};  // one bit per DCS index 0..4095
    std::atomic<uint64_t> plays{0}, suppressed{0}, unsynced{0};
    bool test(uint16_t index) const {
        return index < 4096 && ((bits[index >> 6].load(std::memory_order_relaxed) >> (index & 63)) & 1u);
    }
    void publish(const std::array<uint64_t, 64> &set) {
        for (size_t i = 0; i < set.size(); ++i) bits[i].store(set[i], std::memory_order_relaxed);
    }
};
inline DcsSuppression dcs_suppression;

// Words in the command, including the first; 0 = not a command DcsNbSend can emit.
inline unsigned dcs_command_length(uint16_t w) {
    if (w < 0x1000u) return 3;                                       // kind 3: play
    if (w >= 0x55E0u && w <= 0x55E3u) return 3;                      // kind 3: 0x55E0..E3
    if (w == 0x55D5u) return 5;                                      // kind 5
    if ((w >= 0x55AAu && w <= 0x55B3u) || w == 0x55E4u) return 2;    // kind 2
    if ((w >= 0x55D2u && w <= 0x55D4u) || (w >= 0x55D6u && w <= 0x55DDu) || (w >= 0x55E7u && w <= 0x55E9u) ||
        w == 0x55EEu)
        return 1;                                                    // kind 1
    return 0;
}

class DcsCommandFilter {
public:
    void reset() { active_ = false; }
    // One word written to the DCS data port. active: engine armed and no board transfer in progress.
    uint16_t feed(uint16_t w, bool active, DcsSuppression &s) {
        if (!active) { active_ = false; return w; }
        if (!active_) { active_ = true; synced_ = true; remaining_ = 0; }  // arming happens between commands
        if (remaining_ == 0) {
            const unsigned len = dcs_command_length(w);
            if (!synced_) {
                if (len == 0 || w < 0x55A9u) return w;  // only a known 0x55xx command re-establishes the framing
                synced_ = true;
            }
            if (len == 0) { synced_ = false; s.unsynced.fetch_add(1, std::memory_order_relaxed); return w; }
            remaining_ = len - 1;
            argument_ = 0;
            mute_ = w < 0x1000u && s.test(w);
            if (w < 0x1000u) s.plays.fetch_add(1, std::memory_order_relaxed);
            return w;
        }
        --remaining_;
        if (argument_++ == 0 && mute_) {
            s.suppressed.fetch_add(1, std::memory_order_relaxed);
            // Near-silent, never 0, and never louder than the game asked. A voice at volume 0 is not played out
            // by the board: it never finishes and keeps its slot, so the board's voice allocation and its replies
            // to the game then depend on this PC's sound setting (an online party went out of sync when one PC had
            // HD sound and another did not). At 1/255 the board runs the play exactly as the game's own.
            return (w >> 8) ? uint16_t((w & 0x00FFu) | kDcsMuteVolume) : w;  // a4 unchanged
        }
        return w;
    }
private:
    bool active_ = false, synced_ = false, mute_ = false;
    unsigned remaining_ = 0, argument_ = 0;
};

}  // namespace gdl
