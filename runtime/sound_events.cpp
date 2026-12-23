#include "sound_events.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>

namespace gdl {
namespace {
using namespace sound_tap;

struct Ram {
    const uint8_t *p;
    size_t n;
    bool ok(uint32_t a, size_t w) const { const size_t o = a & 0x1FFFFFFFu; return a >= 0x80000000u && o + w <= n; }
    uint32_t u32(uint32_t a) const { uint32_t v = 0; if (ok(a, 4)) std::memcpy(&v, p + (a & 0x1FFFFFFFu), 4); return v; }
    int32_t i32(uint32_t a) const { return static_cast<int32_t>(u32(a)); }
    int16_t s16(uint32_t a) const { uint16_t v = 0; if (ok(a, 2)) std::memcpy(&v, p + (a & 0x1FFFFFFFu), 2); return static_cast<int16_t>(v); }
    float f32(uint32_t a) const { float v = 0; if (ok(a, 4)) std::memcpy(&v, p + (a & 0x1FFFFFFFu), 4); return v; }
    std::string str(uint32_t a, size_t max) const {
        std::string s;
        for (size_t i = 0; i < max && ok(a + uint32_t(i), 1); ++i) {
            const char c = static_cast<char>(p[(a + uint32_t(i)) & 0x1FFFFFFFu]);
            if (c == 0) break;
            s.push_back((c >= 0x20 && c < 0x7F) ? c : '?');
        }
        return s;
    }
};

// Bank record 0x2C bytes: +0x10 name[16], +0x24 sound count, +0x26 first sound record. Sound record 0x1C bytes:
// +0 name[16], +0x10 id (AudioFindSound, src/audio/game_sound_banks.c).
void resolve_names(const Ram &r, SoundEvent &e) {
    const uint32_t root = r.u32(kSounds);
    if (!r.ok(root, 0x18) || e.id < 0) return;
    const int32_t banks = r.i32(root + 4u), bank_no = e.id >> 16, idx = e.id & 0xFFF;
    if (bank_no >= banks || banks > 4096) return;
    const uint32_t bank = r.u32(root + 0x10u) + uint32_t(bank_no) * 0x2Cu;
    if (!r.ok(bank, 0x2C)) return;
    e.bank = r.str(bank + 0x10u, 16);
    if (idx >= r.s16(bank + 0x24u)) return;
    const uint32_t snd = r.u32(root + 0x14u) + uint32_t(int32_t(r.s16(bank + 0x26u)) + idx) * 0x1Cu;
    if (r.ok(snd, 0x1C)) e.name = r.str(snd, 16);
}

// Pending cue (AudioCueSet): +0 sound, +4 priority (use word; 0 = free), +8 volume, +0xC position (float[3]), +0x10 pan.
void resolve_cue(const Ram &r, SoundEvent &e) {
    for (uint32_t s = kCueCount; s-- > 0;) {
        const uint32_t c = kCues + s * kCueStride;
        if (r.i32(c + 4u) == 0 || r.i32(c) != e.id) continue;
        e.has_cue = true;
        e.priority = r.i32(c + 4u);
        e.volume = r.i32(c + 8u);
        e.pan = r.i32(c + 0x10u);
        const uint32_t pos = r.u32(c + 0xCu);
        if (pos != 0 && r.ok(pos, 12)) {
            e.pos_addr = pos;
            for (int k = 0; k < 3; ++k) e.pos[k] = r.f32(pos + 4u * uint32_t(k));
            e.has_pos = std::isfinite(e.pos[0]) && std::isfinite(e.pos[1]) && std::isfinite(e.pos[2]);
        }
        return;
    }
}
}  // namespace

size_t SoundEventTap::drain(const uint8_t *ram, size_t size, std::vector<SoundEvent> &out) {
    const Ram r{ram, size};
    const uint32_t write = r.u32(kLogPos);
    if (write >= kLogEntries) { synced_ = false; return 0; }
    const auto entry_before = [&](uint32_t pos, uint32_t (&words)[3]) {
        for (uint32_t k = 0; k < 3; ++k) words[k] = r.u32(kLog + (pos + kLogEntries - 1u) % kLogEntries * 12u + 4u * k);
    };
    if (synced_) {
        uint32_t now[3];
        entry_before(read_pos_, now);
        // A play holds one of the 32 cue slots, so one poll never sees more than that many: a longer stretch is a
        // write position that went back over a ring not cleared yet (a restarted board).
        if (std::memcmp(now, last_, sizeof last_) != 0 || (write + kLogEntries - read_pos_) % kLogEntries > 2u * kCueCount)
            synced_ = false;
    }
    if (!synced_) { synced_ = true; read_pos_ = write; entry_before(write, last_); return 0; }
    size_t added = 0;
    const uint32_t state = r.u32(kGameState), realm = r.u32(kRealm);
    const int32_t level = r.i32(kLevel);
    while (read_pos_ != write) {
        const uint32_t entry = kLog + read_pos_ * 12u;
        SoundEvent e;
        read_pos_ = (read_pos_ + 1u) % kLogEntries;
        e.dcs_index = r.i32(entry);
        e.id = r.i32(entry + 4u);
        // AudioLoadBank logs every bank load in the same ring as (-255, bank number). Read as a play, that is sound
        // number <bank> of bank 0: a potion, a chest or a dying hero at every level load. A play's index is at least 1.
        if (e.dcs_index <= 0) continue;
        e.game_time = r.f32(entry + 8u);
        e.game_state = state; e.realm = realm; e.level = level;
        resolve_names(r, e);
        resolve_cue(r, e);
        out.push_back(std::move(e));
        ++added;
    }
    entry_before(read_pos_, last_);
    return added;
}

std::string sound_event_json(const SoundEvent &e) {
    auto esc = [](const std::string &s) {
        std::string o;
        for (char c : s) { if (c == '"' || c == '\\') o.push_back('\\'); o.push_back(c); }
        return o;
    };
    auto clamp_n = [](int n, size_t cap) -> size_t {
        if (n <= 0) return 0;
        const size_t u = static_cast<size_t>(n);
        return u < cap ? u : cap - 1;
    };
    char buf[512];
    int n = std::snprintf(buf, sizeof buf,
        "{\"id\":%d,\"bank_no\":%d,\"index\":%d,\"dcs\":%d,\"t\":%.4f,\"bank\":\"%s\",\"name\":\"%s\","
        "\"state\":%u,\"realm\":%u,\"level\":%d",
        e.id, e.id >> 16, e.id & 0xFFF, e.dcs_index, double(e.game_time), esc(e.bank).c_str(), esc(e.name).c_str(),
        e.game_state, e.realm, e.level);
    std::string s(buf, clamp_n(n, sizeof buf));
    if (e.has_cue) {
        n = std::snprintf(buf, sizeof buf, ",\"vol\":%d,\"pan\":%d,\"prio\":%d", e.volume, e.pan, e.priority);
        s.append(buf, clamp_n(n, sizeof buf));
        if (e.has_pos) {
            n = std::snprintf(buf, sizeof buf, ",\"pos\":[%.3f,%.3f,%.3f]", double(e.pos[0]), double(e.pos[1]), double(e.pos[2]));
            s.append(buf, clamp_n(n, sizeof buf));
        }
    }
    s += "}";
    return s;
}

namespace {
struct Global {
    std::mutex m;
    SoundEventSink sink;
    std::FILE *log = nullptr;
    bool log_checked = false;
    SoundEventTap tap;
    std::vector<SoundEvent> scratch;
};
Global &global() { static Global g; return g; }
bool open_log(Global &g) {
    if (!g.log_checked) {
        g.log_checked = true;
        if (const char *path = std::getenv("GDL_SOUND_EVENT_LOG"); path && *path) g.log = std::fopen(path, "ab");
    }
    return g.log != nullptr;
}
}  // namespace

void set_sound_event_sink(SoundEventSink sink) {
    auto &g = global();
    std::lock_guard<std::mutex> lock(g.m);
    g.sink = std::move(sink);
}

bool sound_events_active() {
    auto &g = global();
    std::lock_guard<std::mutex> lock(g.m);
    return open_log(g) || static_cast<bool>(g.sink);
}

void sound_events_poll(const uint8_t *ram, size_t size) {
    auto &g = global();
    std::lock_guard<std::mutex> lock(g.m);
    if (!open_log(g) && !g.sink) { g.tap.reset(); return; }  // nobody listens: what is logged now is not news later
    g.scratch.clear();
    if (g.tap.drain(ram, size, g.scratch) == 0) return;
    for (const auto &e : g.scratch) {
        if (g.log) { const std::string line = sound_event_json(e); std::fprintf(g.log, "%s\n", line.c_str()); }
        if (g.sink) g.sink(e);
    }
    if (g.log) std::fflush(g.log);
}

}  // namespace gdl
