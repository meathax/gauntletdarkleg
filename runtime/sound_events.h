#pragma once
// Host-side tap of the game's sound calls (audio overhaul phase 1, docs/audio/SOUND_EVENTS.md).
//
// Every game sound goes through AudioPlaySound (0x800461A8, src/audio/game_sound_core.c), which pushes
// (DCS index, sound id, game time) onto the game's own sound log ring (G_GS_LOG 0x8018E6C0, 0x400 entries of
// 12 bytes, write position G_GS_LOG_POS 0x801540FC) after sending the DCS command. The tap drains that ring
// from guest RAM, resolves the bank and sound names from the loaded sound index and, when the cue that
// played the sound is still pending, its volume, pan and world position. It only reads guest RAM: the
// replay gate, saves and game timing cannot change.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace gdl {

struct SoundEvent {
    int32_t id = -1;          // (bank << 16) | index, as the game names it
    int32_t dcs_index = 0;    // sound number sent to the DCS board (index + bank base)
    float game_time = 0;      // G_GS_GAME_TIME at the call, seconds
    std::string bank;         // bank name from the sound index ("" if unresolved)
    std::string name;         // sound name from the sound index ("" if unresolved)
    bool has_cue = false;     // the pending cue was found: vol/pan/prio/position below are valid
    int32_t volume = 0, pan = 0, priority = 0;
    bool has_pos = false;
    uint32_t pos_addr = 0;    // guest address of the position (the entity's live position while it exists)
    float pos[3] = {0, 0, 0};
    uint32_t game_state = 0, realm = 0;
    int32_t level = 0;
};

// Guest addresses (src/audio/game_sound.h).
namespace sound_tap {
inline constexpr uint32_t kLog = 0x8018E6C0u, kLogPos = 0x801540FCu, kLogEntries = 0x400u;
inline constexpr uint32_t kSounds = 0x8021CDDCu, kGameTime = 0x8021CF58u;
inline constexpr uint32_t kCues = 0x8022B200u, kCueCount = 32u, kCueStride = 0x3Cu;
inline constexpr uint32_t kGameState = 0x8021CC00u, kRealm = 0x8021CE90u, kLevel = 0x8021D16Cu;
}  // namespace sound_tap

class SoundEventTap {
public:
    // Reads new log entries from `ram` (guest physical RAM, little-endian) and appends the sounds played to `out`.
    // The first call only synchronises to the current write position, and so does the first call after the machine's
    // state was replaced (attract demo, castle checkpoint, party state, board reset): the ring then no longer holds the
    // entry read last, and what lies between the two positions is another session's history, not new sounds.
    // Returns the number appended.
    size_t drain(const uint8_t *ram, size_t size, std::vector<SoundEvent> &out);
    void reset() { synced_ = false; }

private:
    bool synced_ = false;
    uint32_t read_pos_ = 0;
    uint32_t last_[3] = {};   // the ring entry before read_pos_, as it was read
};

// Optional JSONL event log (GDL_SOUND_EVENT_LOG=path) and in-process subscriber. Both are off by default;
// sound_events_active() is false then and the PCM callback skips the tap entirely.
using SoundEventSink = std::function<void(const SoundEvent &)>;
void set_sound_event_sink(SoundEventSink sink);
bool sound_events_active();
void sound_events_poll(const uint8_t *ram, size_t size);  // simulation thread, once per DCS PCM block
std::string sound_event_json(const SoundEvent &e);

}  // namespace gdl
