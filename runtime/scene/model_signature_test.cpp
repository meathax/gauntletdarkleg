// model_set_signature: an in-place model reload (MBOX_LoadModel 0x800A7168 with a reserved model: same
// index, same base, same count, new directory) must change the signature; identical RAM must not.
#include "scene_geometry.h"

#include <cstdio>
#include <cstring>
#include <vector>

using namespace gdl::scene;

namespace {
constexpr uint32_t kCount = 0x8021D1E8, kBase = 0x80247F30, kNames = 0x80244F40;
void put32(std::vector<uint8_t>& r, uint32_t a, uint32_t v) { std::memcpy(&r[a - kGuestBase], &v, 4); }
void name(std::vector<uint8_t>& r, uint32_t m, const char* s) {
    std::memset(&r[kNames + m * 0x30 - kGuestBase], 0, 0x30);
    std::memcpy(&r[kNames + m * 0x30 - kGuestBase], s, std::strlen(s));
}
int failures = 0;
void check(bool ok, const char* what) { if (!ok) { std::printf("FAIL: %s\n", what); ++failures; } }
}

int main() {
    std::vector<uint8_t> ram(kGuestRamSize, 0);
    put32(ram, kCount, 3);
    for (uint32_t m = 0; m < 3; ++m) put32(ram, kBase + 4 * m, 0x80400000 + m * 0x40000);
    name(ram, 0, "/levels/forest1");
    name(ram, 1, "players/jester/1");        // player slot: reserved model
    name(ram, 2, "players/jester/sfx1");
    const uint64_t a = model_set_signature(GuestRam(ram.data()));
    check(a == model_set_signature(GuestRam(ram.data())), "identical RAM keeps the signature");

    // bytes after the terminator are leftovers of an older, longer name: ignored like model_dir() does
    ram[kNames + 0x30 + 0x2F - kGuestBase] = 'x';
    check(a == model_set_signature(GuestRam(ram.data())), "bytes after the name terminator are ignored");

    // continue with another hero: same index, base and count, new directory
    std::vector<uint8_t> swapped = ram;
    name(swapped, 1, "players/sorceres/1");
    const uint64_t b = model_set_signature(GuestRam(swapped.data()));
    check(a != b, "a hero reloaded in place changes the signature");

    // same hero, other colour (also a different directory)
    std::vector<uint8_t> colour = ram;
    name(colour, 1, "players/jester/2");
    check(a != model_set_signature(GuestRam(colour.data())), "another colour changes the signature");

    // a model above the count does not count
    std::vector<uint8_t> above = ram;
    name(above, 5, "players/dwarf/1");
    check(a == model_set_signature(GuestRam(above.data())), "names above the model count are ignored");

    // a moved base or a new model count changes it
    std::vector<uint8_t> moved = ram;
    put32(moved, kBase + 4, 0x80500000);
    check(a != model_set_signature(GuestRam(moved.data())), "a moved base changes the signature");
    std::vector<uint8_t> more = ram;
    put32(more, kCount, 4);
    check(a != model_set_signature(GuestRam(more.data())), "a new model count changes the signature");

    std::printf(failures ? "model_signature_test: %d FAILED\n" : "model_signature_test: PASS\n", failures);
    return failures ? 1 : 0;
}
