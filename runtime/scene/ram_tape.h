#pragma once
// RAM tape: every captured guest RAM image of a run, stored as the 4 KiB pages that changed since the capture before it.
// Written by the live game (ram_tape.cpp, GDL_RAM_TAPE=<file>) and played by the offline effects bench (gdl_fx_bench), which
// runs the capture and the gore tracker again on it: the same fight, frame for frame, after any change to the effects.
//
//   header   char magic[8] = "GDLTAPE1"; u32 page_bytes (4096); u32 ram_bytes
//   records  TapeRecord; u16 page_index[pages]; page_bytes[pages]     (the first record holds every page that is not zero)

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace gdl::scene {

inline constexpr char kTapeMagic[8] = {'G', 'D', 'L', 'T', 'A', 'P', 'E', '1'};
inline constexpr uint32_t kTapePage = 4096;

struct TapeRecord {
    uint32_t tag = 0x45504154u;    // "TAPE"
    uint32_t vbl = 0;              // 0x8021CC94
    uint32_t game_state = 0;       // 0x8021CC00
    float game_time = 0.0f;        // 0x8021CF58
    uint32_t pages = 0;
};
static_assert(sizeof(TapeRecord) == 20);

class TapeReader {
public:
    ~TapeReader() { if (f_) std::fclose(f_); }
    bool open(const std::string& path) {
        f_ = std::fopen(path.c_str(), "rb");
        if (f_) std::setvbuf(f_, nullptr, _IOFBF, 8 << 20);      // before the first read
        char magic[8];
        uint32_t head[2];
        if (!f_ || std::fread(magic, 1, 8, f_) != 8 || std::memcmp(magic, kTapeMagic, 8) || std::fread(head, 4, 2, f_) != 2 ||
            head[0] != kTapePage || !head[1] || head[1] > (64u << 20)) return false;
        ram.assign(head[1], 0);
        return true;
    }
    // Applies the next record to `ram`. False at the end of the tape (or at a truncated record).
    bool next() {
        TapeRecord r;
        if (std::fread(&r, sizeof r, 1, f_) != 1 || r.tag != TapeRecord{}.tag || r.pages > ram.size() / kTapePage) return false;
        index_.resize(r.pages);
        if (r.pages && std::fread(index_.data(), 2, r.pages, f_) != r.pages) return false;
        for (uint16_t p : index_)
            if ((size_t{p} + 1) * kTapePage > ram.size() || std::fread(ram.data() + size_t{p} * kTapePage, kTapePage, 1, f_) != 1) return false;
        record = r;
        ++count;
        return true;
    }
    std::vector<uint8_t> ram;
    TapeRecord record;
    uint64_t count = 0;            // records read so far

private:
    std::FILE* f_ = nullptr;
    std::vector<uint16_t> index_;
};

} // namespace gdl::scene
