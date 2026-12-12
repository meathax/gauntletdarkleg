#pragma once
#include "scene_capture.h"
#include "scene_geometry.h"
#include <array>

namespace gdl::scene {
// Each capture owns a different model table. Cache hits and misses only
// within one immutable snapshot, including across its separate FX passes.
class ParticleTextureLookup {
    struct Entry { uint32_t address, models, tid; };
    std::array<Entry, 257> entries{};
public:
    void reset() { entries.fill({}); }
    uint32_t find(const GuestRam& ram, uint32_t address, uint32_t models) {
        if (!models) return kNoTexture;
        auto& e = entries[address % entries.size()];
        if (e.address == address && e.models == models) return e.tid;
        e = {address, models, kNoTexture};
        for (uint32_t m = 0; m < models && m < 0x700; ++m) {
            const uint32_t base = ram.u32(0x80247F30 + 4 * m);
            if (!ram.ok(base, 0x68)) continue;
            const uint32_t table = ram.u32(0x80249B30 + 4 * m);
            const int32_t n = ram.i32(base + 0x64);
            if (n > 0 && address >= table && address < table + uint32_t(n) * 0x50 &&
                (address - table) % 0x50 == 0) {
                e.tid = (m << 16) | ((address - table) / 0x50);
                break;
            }
        }
        return e.tid;
    }
};
}
