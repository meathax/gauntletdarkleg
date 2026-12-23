// Live RAM tape recorder (ram_tape.h). It registers itself from a static object, like scene_record.cpp, and does nothing
// without its variable.
//
//   GDL_RAM_TAPE=<file>           write a record at every capture event (0x80015528)
//   GDL_RAM_TAPE_WINDOW=<a>:<b>   only captures whose vblank counter / 60 is in this window (seconds); default everything
//   GDL_RAM_TAPE_STATE=<hex>      only this game state; default 400F (a level), 0 = every state
//
// The pages are compared with the last recorded image and written on the guest thread: about a millisecond per capture. A
// diagnostic, never on in play.
#include "ram_tape.h"
#include "scene_capture.h"

#include <cstdlib>

extern "C" void gdl_set_pc_event_handler(void (*handler)(struct recomp_context*, uint8_t*, uint32_t, void*), void* user);

namespace {

using namespace gdl::scene;

class RamTape {
public:
    RamTape() {
        const char* path = std::getenv("GDL_RAM_TAPE");
        if (!path || !*path) return;
        file_ = std::fopen(path, "wb");
        if (!file_) { std::fprintf(stderr, "ram tape: cannot write %s\n", path); return; }
        std::setvbuf(file_, nullptr, _IOFBF, 16 << 20);
        if (const char* w = std::getenv("GDL_RAM_TAPE_WINDOW")) std::sscanf(w, "%lf:%lf", &from_, &to_);
        if (const char* s = std::getenv("GDL_RAM_TAPE_STATE")) state_ = static_cast<uint32_t>(std::strtoul(s, nullptr, 16));
        const uint32_t head[2] = {kTapePage, kGuestRamSize};
        std::fwrite(kTapeMagic, 1, 8, file_);
        std::fwrite(head, 4, 2, file_);
        last_.assign(kGuestRamSize, 0);
        gdl_set_pc_event_handler(&RamTape::event, this);
    }
    ~RamTape() {
        if (!file_) return;
        std::fprintf(stderr, "ram tape: %llu captures, %.1f MB%s\n", static_cast<unsigned long long>(records_), bytes_ / 1048576.0, std::ferror(file_) ? ", WRITE ERROR" : "");
        std::fclose(file_);
    }

private:
    static uint32_t word(const uint8_t* ram, uint32_t address) { uint32_t v; std::memcpy(&v, ram + (address - 0x80000000u), 4); return v; }
    static void event(recomp_context*, uint8_t* ram, uint32_t pc, void* user) {
        if (pc == 0x80015528u && ram) static_cast<RamTape*>(user)->capture(ram);
    }
    void capture(const uint8_t* ram) {
        TapeRecord r;
        r.vbl = word(ram, 0x8021CC94u);
        r.game_state = word(ram, 0x8021CC00u);
        const uint32_t time = word(ram, 0x8021CF58u);
        std::memcpy(&r.game_time, &time, 4);
        if (state_ && r.game_state != state_) return;
        if (to_ > from_ && (r.vbl / 60.0 < from_ || r.vbl / 60.0 > to_)) return;
        uint16_t pages[kGuestRamSize / kTapePage];
        for (uint32_t p = 0; p < kGuestRamSize / kTapePage; ++p)
            if (std::memcmp(ram + size_t{p} * kTapePage, last_.data() + size_t{p} * kTapePage, kTapePage)) pages[r.pages++] = static_cast<uint16_t>(p);
        std::fwrite(&r, sizeof r, 1, file_);
        std::fwrite(pages, 2, r.pages, file_);
        for (uint32_t k = 0; k < r.pages; ++k) {
            const size_t at = size_t{pages[k]} * kTapePage;
            std::memcpy(last_.data() + at, ram + at, kTapePage);
            std::fwrite(last_.data() + at, kTapePage, 1, file_);
        }
        ++records_;
        bytes_ += sizeof r + uint64_t{r.pages} * (2 + kTapePage);
    }

    std::FILE* file_ = nullptr;
    std::vector<uint8_t> last_;
    double from_ = 0.0, to_ = 0.0;
    uint32_t state_ = 0x400Fu;
    uint64_t records_ = 0, bytes_ = 0;
};

RamTape g_ram_tape;

} // namespace
