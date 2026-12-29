// Music / voice stems: command classification and the shadow's command filter. See dcs_stems.h.
#include "dcs_stems.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

namespace gdl {
namespace {
constexpr uint32_t kSounds = 0x8021CDDCu, kGsLoading = 0x8021CDD0u;

// GDL_DCS_CMD_LOG=path: the Identity shadow logs every command word it is given and every reply (protocol study).
FILE *cmd_log() {
    static FILE *file = nullptr;
    static bool checked = false;
    if (!checked) { checked = true; if (const char *p = std::getenv("GDL_DCS_CMD_LOG"); p && *p) file = std::fopen(p, "w"); }
    return file;
}

bool starts(const std::string &s, const char *p) { return s.rfind(p, 0) == 0; }
bool ends(const std::string &s, const char *p) {
    const size_t n = std::strlen(p);
    return s.size() >= n && s.compare(s.size() - n, n, p) == 0;
}
}  // namespace

SoundClass classify_sound(const char *bank_c, const char *name_c) {
    const std::string bank = bank_c ? bank_c : "", name = name_c ? name_c : "";
    // Music: the map screen, shop and select-screen songs and the cathedral organ. (The level music is a file
    // stream played by the board's stream driver; it is not a sound index and the Music shadow keeps all streams.)
    if (starts(name, "S_MAP_") || starts(name, "S_SHOP_") || name == "S_SELECTMUS" || name == "S_SELECTWORLDMU" ||
        name == "S_ORGANIST" || ends(name, "MUS"))
        return SoundClass::Music;
    // Narrator: the VOICE bank, level name and "entering" announcements, other *VOX lines.
    if (bank == "VOICE" || ends(name, "NAME") || starts(name, "S_ENTERING") || ends(name, "VOX")) return SoundClass::Narrator;
    // Character voices: player pain / death shouts and the hero lines.
    if (starts(name, "S_PLYRDMG") || name == "S_PLAYERDIES" || name == "S_SUICIDE_YELL" || starts(name, "S_MIGHTYHERO") ||
        (starts(name, "S_") && name.find("PAIN") != std::string::npos))
        return SoundClass::Character;
    return SoundClass::Other;
}

namespace {
struct Ram {
    const uint8_t *p;
    size_t n;
    bool ok(uint32_t a, size_t len) const { const size_t o = a & 0x1FFFFFFFu; return a >= 0x80000000u && o + len <= n; }
    uint32_t u32(uint32_t a) const { uint32_t v = 0; if (ok(a, 4)) std::memcpy(&v, p + (a & 0x1FFFFFFFu), 4); return v; }
    uint16_t u16(uint32_t a) const { uint16_t v = 0; if (ok(a, 2)) std::memcpy(&v, p + (a & 0x1FFFFFFFu), 2); return v; }
    int16_t s16(uint32_t a) const { return int16_t(u16(a)); }
    std::string name(uint32_t a) const {
        std::string s;
        for (unsigned i = 0; i < 16 && ok(a + i, 1); ++i) { const char c = char(p[(a + i) & 0x1FFFFFFFu]); if (!c) break; s += c; }
        return s;
    }
};
}  // namespace

void stems_poll(const uint8_t *ram, size_t size) {
    static uint64_t signature = 0;
    static bool published = false;
    const Ram r{ram, size};
    const uint32_t root = r.u32(kSounds);
    const int32_t banks = int32_t(r.u32(root + 4));
    const uint32_t bank_arr = r.u32(root + 0x10), snd_arr = r.u32(root + 0x14);
    const bool loading = r.u32(kGsLoading) != 0;
    const bool valid = !loading && root >= 0x80000000u && banks > 0 && banks < 256 && r.ok(bank_arr, size_t(banks) * 0x2C) &&
                       r.ok(snd_arr, 0x1C);
    if (!valid) { dcs_stem_routes.armed.store(false, std::memory_order_release); return; }
    uint64_t sig = 1469598103934665603ull ^ root ^ (uint64_t(uint32_t(banks)) << 32);
    for (int32_t b = 0; b < banks; ++b) {
        const uint32_t bank = bank_arr + uint32_t(b) * 0x2C;
        sig = (sig ^ r.u16(bank + 0x2A)) * 1099511628211ull;
        sig = (sig ^ uint16_t(r.s16(bank + 0x24))) * 1099511628211ull;
    }
    if (!published || sig != signature) {
        std::array<uint64_t, 64> music{}, narrator{}, character{};
        for (int32_t b = 0; b < banks; ++b) {
            const uint32_t bank = bank_arr + uint32_t(b) * 0x2C;
            const std::string bank_name = r.name(bank + 0x10);
            const uint16_t base = r.u16(bank + 0x2A);
            const int16_t n = r.s16(bank + 0x24), first = r.s16(bank + 0x26);
            if (base == 0 || base == 0xFFFF || n <= 0 || first < 0) continue;
            for (int16_t s = 0; s < n; ++s) {
                const unsigned idx = unsigned(s) + base;
                if (idx >= 4096) break;
                const uint32_t sound = snd_arr + uint32_t(first + s) * 0x1C;
                if (!r.ok(sound, 0x1C)) break;
                const std::string name = r.name(sound);
                switch (classify_sound(bank_name.c_str(), name.c_str())) {
                    case SoundClass::Music: music[idx >> 6] |= 1ull << (idx & 63); break;
                    case SoundClass::Narrator: narrator[idx >> 6] |= 1ull << (idx & 63); break;
                    case SoundClass::Character: character[idx >> 6] |= 1ull << (idx & 63); break;
                    default: break;
                }
            }
        }
        dcs_stem_routes.publish(music, narrator, character);
        signature = sig;
        published = true;
    }
    dcs_stem_routes.armed.store(true, std::memory_order_release);
}

DcsStemFilter::VoiceOwner DcsStemFilter::class_of_index(unsigned index) const {
    if (!dcs_stem_routes.armed.load(std::memory_order_acquire)) return VoiceOwner::Other;
    const auto &bank = dcs_stem_routes.current();
    if (bank.is_music(index)) return VoiceOwner::Music;
    if (bank.is_voice(index)) return VoiceOwner::Voice;
    return VoiceOwner::Other;
}

bool DcsStemFilter::allows_index(unsigned index) const { return wants_owner(class_of_index(index)); }

uint16_t DcsStemFilter::feed(uint16_t w, bool active) {
    if (!active) { if (active_) pending_.clear_all(); active_ = false; return w; }
    if (!active_) { active_ = true; synced_ = true; remaining_ = 0; }  // arming happens between commands
    if (remaining_ == 0) {
        const unsigned len = dcs_command_length(w);
        if (!synced_) {
            if (len == 0 || w < 0x55A9u) return w;  // only a known 0x55xx command re-establishes the framing
            synced_ = true;
        }
        if (len == 0) {
            synced_ = false;
            if (tracker_) return w;
            dcs_stem_stats.unsynced.fetch_add(1, std::memory_order_relaxed);
            if (role_ == StemRole::Identity) if (FILE *f = cmd_log()) { std::fprintf(f, "%llu U %04x\n", (unsigned long long)dcs_stem_clock.load(std::memory_order_relaxed), w); std::fflush(f); }
            return w;
        }
        remaining_ = len - 1;
        argument_ = 0;
        command_ = w;
        play_ = w < 0x1000u;
        allowed_ = play_ ? allows_index(w) : true;
        if (play_) pending_.push(uint8_t(1u | (unsigned(class_of_index(w)) << 1)));   // only plays are answered in the normal command mode
        if (tracker_) return w;
        if (role_ == StemRole::Identity) if (FILE *f = cmd_log()) { std::fprintf(f, "%llu C %04x len %u\n", (unsigned long long)dcs_stem_clock.load(std::memory_order_relaxed), w, len); std::fflush(f); }
        if (play_) {
            dcs_stem_stats.plays.fetch_add(1, std::memory_order_relaxed);
            if (role_ == StemRole::Voice && dcs_stem_routes.armed.load(std::memory_order_acquire)) {
                const auto &bank = dcs_stem_routes.current();
                if (bank.is_voice(w)) {
                    dcs_stem_stats.voice_plays.fetch_add(1, std::memory_order_relaxed);
                    if (bank.is_narrator(w)) {
                        ++narrator_plays_;
                        dcs_stem_stats.narrator_plays.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            }
        }
        return w;
    }
    --remaining_;
    const unsigned arg = argument_++;
    if (tracker_) return w;
    if (role_ == StemRole::Identity) { if (FILE *f = cmd_log()) std::fprintf(f, "  a%u %04x\n", arg, w); return w; }
    if (play_ && arg == 0 && !allowed_) {
        dcs_stem_stats.muted.fetch_add(1, std::memory_order_relaxed);
        return (w >> 8) ? uint16_t((w & 0x00FFu) | kMuteVolume) : w;   // near-silent, a4 unchanged (preserve intentional volume 0)
    }
    if (command_ == 0x55ABu && arg == 0) {   // voice volume: (voice mask << 8) | volume
        dcs_stem_stats.volume_cmds.fetch_add(1, std::memory_order_relaxed);
        if ((((w >> 8) & 0x7Fu) & wanted_mask()) == 0) {
            dcs_stem_stats.volume_muted.fetch_add(1, std::memory_order_relaxed);
            return (w & 0xFFu) ? uint16_t((w & 0xFF00u) | 1u) : w;
        }
        return w;
    }
    if (command_ == 0x55B3u && arg == 0) {   // stream start: volume
        dcs_stem_stats.stream_starts.fetch_add(1, std::memory_order_relaxed);
        if (role_ != StemRole::Music) {
            dcs_stem_stats.stream_muted.fetch_add(1, std::memory_order_relaxed);
            return (w & 0xFFu) ? 1u : w;
        }
    }
    return w;
}

void DcsStemFilter::reply(uint16_t w) {
    uint8_t v;
    if (role_ == StemRole::Identity && !tracker_) if (FILE *f = cmd_log()) { std::fprintf(f, "%llu R %04x\n", (unsigned long long)dcs_stem_clock.load(std::memory_order_relaxed), w); std::fflush(f); }
    if ((w & 0xFFu) != 0 || !pending_.pop(v)) return;   // a play's reply is the voice mask in the high byte
    if (!tracker_) dcs_stem_stats.replies.fetch_add(1, std::memory_order_relaxed);
    if (!(v & 1u)) return;
    const unsigned mask = (w >> 8) & 0x7Fu;
    for (unsigned voice = 0; voice < 8; ++voice) if ((mask >> voice) & 1u) owner_[voice] = VoiceOwner(v >> 1);
}

}  // namespace gdl
