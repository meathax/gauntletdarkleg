#pragma once
// Host sound engine (audio overhaul, docs/audio/SOUND_ENGINE.md).
//
// Plays new sound designs for the game's sound events (sound_events.h). A sound map lists rules: a game sound
// (BANK/NAME, as in docs/audio/sound_catalogue.md), whether the rule replaces the original (the DCS play is muted by
// dcs_command_filter.h) or layers over it, a gain, a pitch variation, options and a pool of files picked at random.
// Several rules may name the same sound: each is a layer (a death = creature voice + gore + bone, say). Clips are
// decoded at the engine rate, trimmed, length-capped and loudness-normalised at load, so libraries recorded at very
// different levels sit together. Positional sounds are placed relative to the game camera (equal-power pan, head
// shadow behind the listener, air absorption and distance roll-off) and follow their entity while it moves.
//
// The player renders the engine on its own 48 kHz device stream (platform.cpp), so new sounds keep their full
// bandwidth instead of passing through the 31.25 kHz DCS path; voices start after the DCS queue latency so layers
// land with the original. "ambience SCOPE" lines add looping beds per realm or level (L<id>), crossfaded as it changes;
// "ambspot SCOPE" lines add one-shots placed at random around the listener (birds, drips, distant howls).
// Guest RAM is only read; with no map nothing is armed, filtered or mixed.
#include "sound_events.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace gdl {

struct SoundEngineStats {
    uint64_t events = 0, matched = 0, started = 0, skipped_retrigger = 0, skipped_chance = 0, stolen = 0;
    uint64_t boss_cues = 0;       // host-side boss cues raised by the move tap (silent ROAR/TAUNT moves)
    uint64_t death_cues = 0;      // enemy deaths, independent of the number of accompanying layers
    uint64_t gore_cues = 0;       // host-side 3D HD gore/gib cues from Blood & Guts
    uint64_t footstep_cues = 0;   // host-side material-aware player gear & enemy footstep cues
    uint64_t idle_voice_cues = 0; // host-side random/ambient enemy vocalizations
    unsigned voices = 0, rules = 0, clips = 0, suppressed_indices = 0, beds = 0;
    unsigned emitter_rules = 0, emitters = 0;  // world emitter rules + one-shot rules; loops playing (docs/audio/WORLD_SOUNDS.md)
    uint64_t emitter_shots = 0;                // world one-shots started
    int ambience_realm = -1, ambience_level = -1;
    size_t clip_bytes = 0;
    bool armed = false;
};

class SoundEngine {
public:
    static constexpr unsigned kMaxVoices = 64, kMaxPerRule = 4;
    static constexpr unsigned kRate = 48000;
    SoundEngine();
    ~SoundEngine();
    // Parses the map and decodes every file it names. Rules whose files all fail are dropped (with a message in
    // warnings); returns false only when the map itself cannot be read or has a syntax error.
    // A path whose file starts with the pack magic is loaded as an HD sound pack (load_pack).
    bool load_map(const std::string &path, std::string &error, std::vector<std::string> *warnings = nullptr);
    // HD sound pack (.gdlsnd): the loaded design with every clip already conditioned, as 16-bit PCM at kRate.
    bool save_pack(const std::string &path, std::string &error) const;
    // Reads pack version 1 (raw PCM) and version 2 (each clip Ogg Vorbis, decoded back to the same 16-bit PCM in
    // parallel at load, tools/audio/compress_sound_pack.py). save_pack writes version 1.
    bool load_pack(const std::string &path, std::string &error);
    // The loaded clips then bed clips, interleaved 16-bit PCM (tests and pack tools).
    struct ClipAudio { unsigned channels = 0; bool bed = false; const std::vector<int16_t> *pcm = nullptr; };
    std::vector<ClipAudio> clip_audio() const;
    void event(const SoundEvent &e);                      // from the sound-event sink
    // Host-side cue for a moment the arcade data leaves silent. Runs the rules of BANK/NAME exactly as event() would, at
    // `pos` (or following the float[3] at guest address `pos_addr` while it moves plausibly). Returns whether a rule
    // exists for the key. update() calls it from the boss move tap (docs/audio/BOSS_AUDIO.md, "Silent moves").
    bool trigger(const std::string &bank, const std::string &name, const float pos[3], uint32_t pos_addr, float game_time);
    // Destruction layer (destruction_audio.h): like trigger(), but the clip pick, chance and detune come from `seed`, the
    // pitch / gain / start delay are scaled, and the layer never steals a voice or claims the rule's retrigger window, so
    // the game's own sounds always play as before. Returns whether the key has rules.
    struct HostLayer { uint32_t seed = 0; float pitch = 1.f, gain = 1.f, delay = 0.f; };
    bool trigger_layer(const std::string &bank, const std::string &name, const float pos[3], float game_time, const HostLayer &shape);
    void update(const uint8_t *ram, size_t size);         // listener, moving sources, suppression set, arming
    void mix(float *stereo, size_t frames, double rate);  // adds to interleaved L,R
    void set_listener(const float pos[3], float yaw);     // tests; update() overwrites it from the camera
    void set_start_delay(double seconds);                 // added before new voices (the DCS queue latency)
    SoundEngineStats stats() const;
    std::array<uint64_t, 64> suppression_set() const;     // DCS indices to mute for the current bank layout
    bool replaces(const std::string &key) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Process-wide engine for the player. configure() names the map to load ("" = off); the map loads on a worker
// thread and replaces the previous engine when ready. GDL_SOUND_MAP in the environment overrides configure().
void sound_engine_configure(const std::string &map_path);
void sound_engine_poll(const uint8_t *ram, size_t size);  // simulation thread, once per DCS PCM block
void sound_engine_mix(float *stereo, size_t frames, double rate);  // the engine's output stream
void sound_engine_set_start_delay(double seconds);
void sound_engine_set_ambience_volume(float percent);    // 0..100: beds and ambience spots, gain (p/100)^1.45
void sound_engine_shutdown();                              // before the program's static destructors: waits for a map still loading
bool sound_engine_active();                                // a map is loaded
SoundEngineStats host_sound_engine_stats();

}  // namespace gdl
