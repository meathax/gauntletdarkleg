// Hall of Heroes screen: see hall_of_heroes_screen.h.
#include "hall_of_heroes_screen.h"
#include "code_char_art.h"
#include "hero_roster.h"
#include "import/texture_cache.h"
#include "achievements/achievements.h"
#include "layout.h"
#include "menu_theme.h"
#include "pc_menu.h"
#include "save_profile.h"
#include "ui.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace gdl {
namespace theme = menu_theme;
namespace R = hero_roster;

namespace {

enum class Category { Base = 0, AlterEgo = 1, Secret = 2 };

struct RosterEntry {
    int slot = 0;             // 0..41 (index in portrait cache)
    Category category = Category::Base;
    int class_id = 0;         // 0..15 (for Secret, its base class 0..7)
    const char *dir = "";     // code character model directory, empty for Base / AlterEgo
    const char *name = "";
    const char *code = "";    // e.g. "ICE · 600" for Secret
};

// P1 yellow column index in /select/objects.rom for each class 0..15 (base is col + 76).
// Matches tools/textures/hd_select_art.py (COLOURS = blu, gre, red, yel -> +3 for yel).
constexpr int kSelectColYel[16] = {
    70, // 0 WAR
    66, // 1 VAL
    74, // 2 WIZ
    3,  // 3 ARC
    10, // 4 DWF
    31, // 5 KNI
    52, // 6 SOR
    27, // 7 JES
    43, // 8 MIN
    14, // 9 FAL
    23, // 10 JAC
    58, // 11 TIG
    47, // 12 OGR
    62, // 13 UNI
    35, // 14 MED
    19, // 15 HYE
};

const char *focus_name(int focus) {
    static constexpr const char *kNames[4] = {"Strength", "Armor", "Magic", "Speed"};
    return kNames[focus & 3];
}

const std::vector<RosterEntry> &full_roster() {
    static const std::vector<RosterEntry> list = [] {
        std::vector<RosterEntry> out;
        out.reserve(42);
        // 8 Base Heroes (0..7)
        for (int c = 0; c < 8; ++c)
            out.push_back({int(out.size()), Category::Base, c, "", R::class_info(c).name, ""});
        // 8 Alter Egos (8..15)
        for (int c = 8; c < 16; ++c)
            out.push_back({int(out.size()), Category::AlterEgo, c, "", R::class_info(c).name, ""});
        // 26 Secret Code Characters (G_PASSPORT_MODELS order; portraits_base/code_characters/index.csv)
        struct CodeDef { const char *dir; int base_class; const char *code; };
        static constexpr CodeDef kCodes[26] = {
            {"gei", 4, "ICE \xC2\xB7 600"}, {"snm", 4, "NUD \xC2\xB7 069"}, {"stk", 7, "STX \xC2\xB7 222"}, {"kjh", 7, "KJH \xC2\xB7 105"},
            {"pnk", 7, "PNK \xC2\xB7 666"}, {"geb", 5, "BAT \xC2\xB7 900"}, {"nin", 5, "TAK \xC2\xB7 118"}, {"stg", 5, "STG \xC2\xB7 333"},
            {"wtr", 5, "KAO \xC2\xB7 292"}, {"css", 5, "CSS \xC2\xB7 222"}, {"riz", 5, "RIZ \xC2\xB7 721"}, {"arv", 5, "ARV \xC2\xB7 984"},
            {"dib", 5, "DIB \xC2\xB7 626"}, {"sjb", 5, "SJB \xC2\xB7 742"}, {"nud", 1, "NAK \xC2\xB7 069"}, {"get", 1, "TWN \xC2\xB7 300"},
            {"sch", 1, "AYA \xC2\xB7 555"}, {"cel", 1, "CEL \xC2\xB7 721"}, {"gec", 0, "CAS \xC2\xB7 400"}, {"gem", 0, "MTN \xC2\xB7 200"},
            {"rat", 0, "RAT \xC2\xB7 333"}, {"ga2", 2, "GAM \xC2\xB7 666"}, {"gam", 2, "GAM \xC2\xB7 666"}, {"ged", 2, "DES \xC2\xB7 700"},
            {"gep", 2, "SKY \xC2\xB7 100"}, {"sum", 2, "SUM \xC2\xB7 224"},
        };
        for (const auto &cd : kCodes) {
            const char *n = code_char_art::name_of(cd.dir);
            out.push_back({int(out.size()), Category::Secret, cd.base_class, cd.dir, (n && *n) ? n : cd.dir, cd.code});
        }
        return out;
    }();
    return list;
}

bool matches_tab(const RosterEntry &e, int tab) {
    if (tab == 0) return true;
    if (tab == 1) return e.category == Category::Base;
    if (tab == 2) return e.category == Category::AlterEgo;
    return e.category == Category::Secret;
}

std::vector<const RosterEntry *> filtered_roster(int tab) {
    std::vector<const RosterEntry *> out;
    for (const auto &e : full_roster())
        if (matches_tab(e, tab)) out.push_back(&e);
    return out;
}

// ---- Save-game PassportBlock decoding (src/game/passport.h, passport.c).
uint32_t be32(const std::vector<uint8_t> &b, size_t o) {
    return o + 4 <= b.size() ? (uint32_t(b[o]) << 24) | (uint32_t(b[o + 1]) << 16) | (uint32_t(b[o + 2]) << 8) | b[o + 3] : 0;
}
int be16(const std::vector<uint8_t> &b, size_t o) {
    return o + 2 <= b.size() ? int(int16_t(uint16_t((b[o] << 8) | b[o + 1]))) : 0;
}

struct ClassProgress {
    int level = 0;       // 0 = not yet played in this save; 1..99 = current level
    int32_t xp = 0;      // experience / score
    int32_t plays = 0;   // games played with this class
    std::array<int, 4> stats{}; // Strength, Armor, Magic, Speed
};

struct SaveProgress {
    bool valid = false;
    std::string name;
    int32_t gold = 0;
    int classes_played = 0;
    int highest_level = 0;
    // Whole-hero totals the arcade keeps in the passport block (passport.c PassportClassStore).
    int32_t kills = 0, generators = 0, treasure = 0, keys = 0, potions = 0;
    int runes = 0, skorne = 0;
    int stat_peak = 0;   // largest attribute of any class (bar scale)
    std::array<ClassProgress, 16> classes{};
};

bool played(const ClassProgress &c) { return c.xp > 0 || c.plays > 0; }   // unplayed classes still read level 1

// Exact arcade formula from src/game/player.c LevelXp (0x80021B48).
int32_t level_xp(int32_t level) {
    if (level <= 1) return 0;
    if (level < 61) return int32_t((uint32_t(level) * 30u + 1000u) * uint32_t(level - 1));
    return int32_t((uint32_t(level - 60) * 4600u + 165200u));
}

SaveProgress decode_save(const profile::Hero &hero) {
    SaveProgress p;
    p.name = hero.name;
    if (!profile::valid_block(hero.block)) return p;
    p.valid = true;
    p.gold = int32_t(be32(hero.block, 0x04));
    for (uint32_t bits = be32(hero.block, 0x08) & 0x1FFFu; bits; bits &= bits - 1) ++p.runes;
    p.kills = std::max<int32_t>(0, int32_t(be32(hero.block, 0x18)));
    p.generators = std::max<int32_t>(0, int32_t(be32(hero.block, 0x1C)));
    p.treasure = std::max<int32_t>(0, int32_t(be32(hero.block, 0x20)));
    p.keys = std::max<int32_t>(0, int32_t(be32(hero.block, 0x24)));
    p.potions = std::max<int32_t>(0, int32_t(be32(hero.block, 0x28)));
    p.skorne = std::max(0, be16(hero.block, 0x34));
    for (int i = 0; i < 16; ++i) {
        const size_t o = 0x40 + size_t(i) * 0x14;
        ClassProgress &c = p.classes[size_t(i)];
        c.level = std::clamp(be16(hero.block, o + 0x00), 0, 99);
        c.xp = std::max<int32_t>(0, int32_t(be32(hero.block, o + 0x04)));
        c.plays = std::max<int32_t>(0, int32_t(be32(hero.block, o + 0x08)));
        c.stats[0] = std::max(0, be16(hero.block, o + 0x0C)); // Strength
        c.stats[1] = std::max(0, be16(hero.block, o + 0x0E)); // Armor
        c.stats[2] = std::max(0, be16(hero.block, o + 0x10)); // Magic
        c.stats[3] = std::max(0, be16(hero.block, o + 0x12)); // Speed
        if (played(c)) {
            ++p.classes_played;
            p.highest_level = std::max(p.highest_level, std::max(c.level, 1));
        }
        for (int v : c.stats) p.stat_peak = std::max(p.stat_peak, v);
    }
    return p;
}

std::string thousands(int64_t v) {
    const bool neg = v < 0;
    std::string s = std::to_string(neg ? -v : v);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), ",");
    return neg ? "-" + s : s;
}

ImU32 rgb_col(uint32_t c, float a = 1.0f) {
    return IM_COL32((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, int(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f));
}

ImU32 with_alpha(ImU32 c, float a) {
    const unsigned v = unsigned(std::clamp(a, 0.0f, 1.0f) * float((c >> IM_COL32_A_SHIFT) & 0xFF) + 0.5f);
    return (c & ~IM_COL32_A_MASK) | (v << IM_COL32_A_SHIFT);
}

int style_of(SDL_JoystickID id) {
    switch (SDL_GetGamepadTypeForID(id)) {
    case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: return 1;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT: case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return 2;
    default: return 0;
    }
}

// ---- Tall character portrait cache (async background decode, cached for process lifetime).
// Source select art is 112x320 texels: column (128x256, x 0..111) + base (128x64, x 0..111).
// Cropping x in [6, 106), y in [44, 304) removes the "PLAYER 1" header and outer frame edges,
// leaving the full-body portrait art: 100 x 260 texels. Portraits are kept at 4x (the HD pack's own scale).
// The screen draws them only at whole multiples of 100 x 260 pixels, never cropped.
constexpr int kArtW = 100, kArtH = 260;
constexpr int kPortW = kArtW * 4, kPortH = kArtH * 4;
// All 42 small portraits share ONE texture (2x cells) and the dossier has one more for the focused hero: the
// presenter has 24 overlay texture slots in all, and a texture per hero used them up, after which a regrown
// font atlas got no slot and every panel, fill and letter of the menu vanished, leaving only the portraits.
constexpr int kThumbScale = 2, kAtlasCols = 14, kAtlasRows = 3;
constexpr int kCellW = kArtW * kThumbScale, kCellH = kArtH * kThumbScale;
constexpr float kCropX0 = 6.0f, kCropX1 = 106.0f;
constexpr float kCropY0 = 44.0f, kCropY1 = 304.0f;

// Area-average (box-filter) resample from column (y 0..256) + base (y 256..320) into kPortW x kPortH.
R::Image compose_portrait(const uint32_t *colm, int cw, int ch, const uint32_t *base, int bw, int bh) {
    R::Image out;
    if (!colm || cw <= 0 || ch <= 0) return out;
    out.w = kPortW;
    out.h = kPortH;
    out.rgba.resize(size_t(kPortW) * size_t(kPortH));
    const float scx = float(cw) / 128.0f, scy = float(ch) / 256.0f;
    const float sbx = (base && bw > 0) ? float(bw) / 128.0f : 0.0f;
    const float sby = (base && bh > 0) ? float(bh) / 64.0f : 0.0f;
    const float tx_step = (kCropX1 - kCropX0) / float(kPortW);
    const float ty_step = (kCropY1 - kCropY0) / float(kPortH);

    for (int dy = 0; dy < kPortH; ++dy) {
        const float ty0 = kCropY0 + float(dy) * ty_step;
        const float ty1 = ty0 + ty_step;
        const bool in_base = ty0 >= 256.0f && base && bw > 0 && bh > 0;
        const uint32_t *src = in_base ? base : colm;
        const int sw = in_base ? bw : cw;
        const int sh = in_base ? bh : ch;
        const float sx_scale = in_base ? sbx : scx;
        const float sy_scale = in_base ? sby : scy;
        const float local_y0 = (in_base ? (ty0 - 256.0f) : ty0) * sy_scale;
        const float local_y1 = (in_base ? (ty1 - 256.0f) : std::min(ty1, 256.0f)) * sy_scale;
        const int sy0 = std::clamp(int(std::floor(local_y0)), 0, sh - 1);
        const int sy1 = std::clamp(int(std::ceil(local_y1)), sy0 + 1, sh);

        for (int dx = 0; dx < kPortW; ++dx) {
            const float tx0 = kCropX0 + float(dx) * tx_step;
            const float tx1 = tx0 + tx_step;
            const int sx0 = std::clamp(int(std::floor(tx0 * sx_scale)), 0, sw - 1);
            const int sx1 = std::clamp(int(std::ceil(tx1 * sx_scale)), sx0 + 1, sw);
            uint32_t r = 0, g = 0, b = 0, count = 0;
            for (int sy = sy0; sy < sy1; ++sy) {
                const uint32_t *row = src + size_t(sy) * size_t(sw);
                for (int sx = sx0; sx < sx1; ++sx) {
                    const uint32_t p = row[sx];
                    r += p & 0xFFu;
                    g += (p >> 8) & 0xFFu;
                    b += (p >> 16) & 0xFFu;
                    ++count;
                }
            }
            if (!count) count = 1;
            out.rgba[size_t(dy) * size_t(kPortW) + size_t(dx)] = IM_COL32(r / count, g / count, b / count, 255);
        }
    }
    return out;
}

struct PortraitSlot {
    R::Image image;             // kPortW x kPortH, kept for the dossier
    bool ready = false;
    bool fallback_base = false; // code character with no HD art -> draw its base class portrait
    double loaded_at = 0.0;
};

struct DecodedPortrait {
    int slot = -1;
    uint64_t revision = 0;
    R::Image image;
    bool fallback_base = false;
};

struct PortraitCache {
    std::array<PortraitSlot, 42> slots{};
    ImTextureData *thumbs = nullptr;   // kAtlasCols x kAtlasRows cells of kCellW x kCellH
    ImTextureData *big = nullptr;      // kPortW x kPortH: the focused hero
    int big_slot = -1;
    double big_at = 0.0;
    uint64_t started_revision = 0;
    std::atomic<uint64_t> active_revision{0};
    std::atomic<int> priority_slot{0};
    std::mutex queue_mutex;
    std::vector<DecodedPortrait> ready_queue;
    std::thread worker;
};

PortraitCache &portrait_cache() {
    static PortraitCache &c = *new PortraitCache; // immortal: matches hero_overlay / texture_cache pattern
    return c;
}

ImTextureData *make_texture(int w, int h) {
    auto *t = IM_NEW(ImTextureData)();
    t->Create(ImTextureFormat_RGBA32, w, h);
    ImGui::RegisterUserTexture(t);
    return t;
}

// The whole picture changed. A texture the backend already has keeps its id (and its presenter slot).
void touch_texture(ImTextureData *t) {
    if (t->Status == ImTextureStatus_OK || t->Status == ImTextureStatus_WantUpdates) {
        ImTextureRect r{0, 0, uint16_t(t->Width), uint16_t(t->Height)};
        t->Updates.resize(0);
        t->Updates.push_back(r);
        t->UpdateRect = r;
        t->SetStatus(ImTextureStatus_WantUpdates);
    } else if (t->Status != ImTextureStatus_WantCreate) {
        t->SetStatus(ImTextureStatus_WantCreate);
    }
}

bool texture_usable(const ImTextureData *t) { return t && t->GetTexID() != ImTextureID_Invalid; }

// Exact 2:1 box reduction of a portrait into its atlas cell.
void write_thumb(ImTextureData *atlas, int slot, const R::Image &im) {
    if (!atlas || im.w != kPortW || im.h != kPortH || im.rgba.size() < size_t(kPortW) * size_t(kPortH)) return;
    const int k = kPortW / kCellW, ox = (slot % kAtlasCols) * kCellW, oy = (slot / kAtlasCols) * kCellH;
    for (int y = 0; y < kCellH; ++y) {
        auto *dst = static_cast<uint32_t *>(atlas->GetPixelsAt(ox, oy + y));
        for (int x = 0; x < kCellW; ++x) {
            uint32_t r = 0, g = 0, b = 0;
            for (int j = 0; j < k; ++j) {
                const uint32_t *src = &im.rgba[size_t(y * k + j) * size_t(kPortW) + size_t(x * k)];
                for (int i = 0; i < k; ++i) { r += src[i] & 0xFFu; g += (src[i] >> 8) & 0xFFu; b += (src[i] >> 16) & 0xFFu; }
            }
            const uint32_t n = uint32_t(k * k);
            dst[x] = IM_COL32((r + n / 2) / n, (g + n / 2) / n, (b + n / 2) / n, 255);
        }
    }
}

void start_portrait_worker(uint64_t revision, const std::string &disk_image) {
    auto &c = portrait_cache();
    if (c.worker.joinable()) {
        c.active_revision.store(0, std::memory_order_release);
        c.worker.join();
    }
    c.started_revision = revision;
    c.active_revision.store(revision, std::memory_order_release);
    {
        std::lock_guard lock(c.queue_mutex);
        c.ready_queue.clear();
    }
    for (auto &s : c.slots) { s.ready = false; s.fallback_base = false; s.loaded_at = 0.0; s.image = {}; }
    c.big_slot = -1;

    c.worker = std::thread([revision, disk_image]() {
        auto &cache = portrait_cache();
        auto cancelled = [&]() { return cache.active_revision.load(std::memory_order_acquire) != revision; };
        const auto &roster = full_roster();

        // 1. Read all 16 base + alter-ego /select columns and bases from the disk image in one pass.
        std::vector<std::string> bank_names;
        bank_names.reserve(32);
        for (int cls = 0; cls < 16; ++cls) {
            bank_names.push_back("#" + std::to_string(kSelectColYel[cls]));
            bank_names.push_back("#" + std::to_string(kSelectColYel[cls] + 76));
        }
        std::vector<theme::BankPicture> bank_pics;
        theme::read_bank_pictures(disk_image, "/select", bank_names, bank_pics);
        if (cancelled()) return;

        // 2. Load codechars.txt from the HD HUD pack if available.
        std::vector<code_char_art::Art> code_table;
        const auto pack = textures::pack_path(true);
        if (!pack.empty()) {
            std::ifstream in(pack / "codechars.txt");
            if (in) code_table = code_char_art::parse_table(in);
        }
        if (cancelled()) return;

        // 3. Decode all 42 portraits in priority order (nearest to current scroll position first).
        std::array<bool, 42> done{};
        for (int iter = 0; iter < 42; ++iter) {
            if (cancelled()) return;
            const int pri = std::clamp(cache.priority_slot.load(std::memory_order_relaxed), 0, 41);
            int pick = -1, best_dist = 1000;
            for (int i = 0; i < 42; ++i) {
                if (done[size_t(i)]) continue;
                const int d = std::abs(i - pri);
                if (d < best_dist) { best_dist = d; pick = i; }
            }
            if (pick < 0) break;
            done[size_t(pick)] = true;

            const RosterEntry &entry = roster[size_t(pick)];
            DecodedPortrait result;
            result.slot = pick;
            result.revision = revision;

            if (entry.category != Category::Secret) {
                const int cls = entry.class_id;
                const size_t ci = size_t(cls) * 2, bi = ci + 1;
                if (bi < bank_pics.size() && !bank_pics[ci].rgba.empty()) {
                    const auto &cp = bank_pics[ci];
                    const auto &bp = bank_pics[bi];
                    std::vector<uint8_t> hd_c, hd_b;
                    uint32_t sc = 4, sb = 4;
                    const bool got_hc = textures::replacement(reinterpret_cast<const uint8_t *>(cp.rgba.data()), uint32_t(cp.w), uint32_t(cp.h), hd_c, true, &sc);
                    const bool got_hb = !bp.rgba.empty() && textures::replacement(reinterpret_cast<const uint8_t *>(bp.rgba.data()), uint32_t(bp.w), uint32_t(bp.h), hd_b, true, &sb);
                    const uint32_t *c_ptr = got_hc ? reinterpret_cast<const uint32_t *>(hd_c.data()) : cp.rgba.data();
                    const int cw = got_hc ? int(uint32_t(cp.w) * sc) : cp.w;
                    const int ch = got_hc ? int(uint32_t(cp.h) * sc) : cp.h;
                    const uint32_t *b_ptr = got_hb ? reinterpret_cast<const uint32_t *>(hd_b.data()) : (bp.rgba.empty() ? nullptr : bp.rgba.data());
                    const int bw = got_hb ? int(uint32_t(bp.w) * sb) : bp.w;
                    const int bh = got_hb ? int(uint32_t(bp.h) * sb) : bp.h;
                    result.image = compose_portrait(c_ptr, cw, ch, b_ptr, bw, bh);
                }
            } else {
                // Code character: look up player 1 (or any player) colm + base in codechars.txt.
                std::string colm_key, base_key;
                for (const auto &a : code_table) {
                    if (a.dir != entry.dir) continue;
                    if (a.kind == "colm" && (a.player == 1 || colm_key.empty())) colm_key = a.alias;
                    if (a.kind == "base" && (a.player == 1 || base_key.empty())) base_key = a.alias;
                }
                std::vector<uint8_t> hd_c, hd_b;
                uint32_t sc = 8, sb = 8;
                const bool got_c = !colm_key.empty() && textures::replacement_key(colm_key, 128, 256, hd_c, true, &sc) && sc > 0;
                const bool got_b = !base_key.empty() && textures::replacement_key(base_key, 128, 64, hd_b, true, &sb) && sb > 0;
                if (got_c) {
                    result.image = compose_portrait(
                        reinterpret_cast<const uint32_t *>(hd_c.data()), int(128u * sc), int(256u * sc),
                        got_b ? reinterpret_cast<const uint32_t *>(hd_b.data()) : nullptr, got_b ? int(128u * sb) : 0, got_b ? int(64u * sb) : 0);
                } else {
                    result.fallback_base = true;
                }
            }

            if (cancelled()) return;
            std::lock_guard lock(cache.queue_mutex);
            cache.ready_queue.push_back(std::move(result));
        }
    });
}

// The slot whose picture stands for this hero (a code character without art of its own shows its base class).
int art_slot(const RosterEntry &e) {
    const auto &cache = portrait_cache();
    return cache.slots[size_t(e.slot)].fallback_base && e.category == Category::Secret ? e.class_id : e.slot;
}

void pump_portraits(const RosterEntry *focused) {
    if (!ImGui::GetCurrentContext()) return;
    auto &c = portrait_cache();
    c.priority_slot.store(focused ? focused->slot : 0, std::memory_order_relaxed);
    const uint64_t rev = textures::revision.load(std::memory_order_acquire);
    if (c.started_revision != rev) {
        start_portrait_worker(rev, pc_menu_host_info().disk_image);
    }
    if (!c.thumbs) c.thumbs = make_texture(kAtlasCols * kCellW, kAtlasRows * kCellH);
    if (!c.big) c.big = make_texture(kPortW, kPortH);
    // A few decoded portraits per frame; the atlas goes to the GPU once for all of them.
    bool dirty = false;
    for (int n = 0; n < 4; ++n) {
        DecodedPortrait item;
        {
            std::lock_guard lock(c.queue_mutex);
            if (c.ready_queue.empty()) break;
            item = std::move(c.ready_queue.back());
            c.ready_queue.pop_back();
        }
        if (item.revision != rev || item.slot < 0 || item.slot >= 42) continue;
        PortraitSlot &slot = c.slots[size_t(item.slot)];
        if (item.fallback_base) {
            slot.fallback_base = true;
            slot.ready = true;
            slot.loaded_at = ImGui::GetTime();
        } else if (!item.image.rgba.empty()) {
            write_thumb(c.thumbs, item.slot, item.image);
            slot.image = std::move(item.image);
            slot.fallback_base = false;
            slot.ready = true;
            slot.loaded_at = ImGui::GetTime();
            dirty = true;
            if (c.big_slot == item.slot) c.big_slot = -1;
        }
    }
    if (dirty) touch_texture(c.thumbs);

    // The dossier portrait follows the focus.
    const int want = focused ? art_slot(*focused) : -1;
    if (want >= 0 && want != c.big_slot) {
        const PortraitSlot &src = c.slots[size_t(want)];
        if (src.ready && src.image.w == kPortW && src.image.h == kPortH) {
            for (int y = 0; y < kPortH; ++y)
                std::memcpy(c.big->GetPixelsAt(0, y), &src.image.rgba[size_t(y) * size_t(kPortW)], size_t(kPortW) * 4);
            touch_texture(c.big);
            c.big_slot = want;
            c.big_at = ImGui::GetTime();
        }
    }
}

constexpr const char *kTabs[4] = {"All", "Heroes", "Alter Egos", "Secret"};
constexpr ImU32 kAlterCol = IM_COL32(218, 152, 255, 255);
constexpr ImU32 kSecretCol = IM_COL32(248, 200, 92, 255);
constexpr ImU32 kShade = IM_COL32(9, 7, 8, 255);
constexpr const char *kDash = "\xE2\x80\x94";

std::string battle_time(double secs) {
    const int64_t m = int64_t(secs / 60.0);
    if (m <= 0) return secs >= 1.0 ? "< 1m" : kDash;
    if (m < 60) return std::to_string(m) + "m";
    return std::to_string(m / 60) + "h " + std::to_string(m % 60) + "m";
}

// The whole small portrait of a hero into [a, b] (a whole multiple of kArtW x kArtH pixels, on whole pixels).
bool draw_thumb(ImDrawList *list, const RosterEntry &e, ImVec2 a, ImVec2 b, float bright, double now) {
    const auto &cache = portrait_cache();
    const int slot = art_slot(e);
    const PortraitSlot &ps = cache.slots[size_t(slot)];
    if (!ps.ready || ps.image.rgba.empty() || !texture_usable(cache.thumbs)) return false;
    const float u = float(slot % kAtlasCols) / float(kAtlasCols), v = float(slot / kAtlasCols) / float(kAtlasRows);
    const float fade_in = std::clamp(float((now - ps.loaded_at) / 0.25), 0.0f, 1.0f);
    const int k = int(std::clamp(bright, 0.0f, 1.0f) * 255.0f);
    list->AddImage(cache.thumbs->GetTexRef(), a, b, ImVec2(u, v), ImVec2(u + 1.0f / float(kAtlasCols), v + 1.0f / float(kAtlasRows)),
                   IM_COL32(k, k, k, int(255.0f * fade_in)));
    return true;
}

// The whole large portrait of the focused hero.
bool draw_big(ImDrawList *list, const RosterEntry &e, ImVec2 a, ImVec2 b, float bright, float alpha, double now) {
    const auto &cache = portrait_cache();
    if (cache.big_slot != art_slot(e) || !texture_usable(cache.big)) return false;
    const float fade_in = std::clamp(float((now - cache.big_at) / 0.18), 0.0f, 1.0f);
    const int k = int(std::clamp(bright, 0.0f, 1.0f) * 255.0f);
    list->AddImage(cache.big->GetTexRef(), a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32(k, k, k, int(255.0f * fade_in * alpha)));
    return true;
}

// A small framed label ("ALTER EGO"); returns its size. Measures only when list is null.
ImVec2 chip(ImDrawList *list, const std::string &id, ImVec2 at, const std::string &label, ImU32 col, float s) {
    const ImVec2 te = ui::text_size(label.c_str(), ui::Font::Semibold, ui::size::kSmall);
    const ImVec2 b(at.x + te.x + std::round(12 * s), at.y + te.y + std::round(4 * s));
    if (list) {
        list->AddRectFilled(at, b, IM_COL32(10, 7, 12, 215), std::round(3 * s));
        list->AddRect(at, b, with_alpha(col, 0.70f), std::round(3 * s), std::max(1.0f, s));
    }
    ui_layout::text(list, "body", id, ImVec2(at.x + std::round(6 * s), at.y + std::round(2 * s)), label, ui::Font::Semibold,
                    ui::size::kSmall, col, te.x + 2);
    return ImVec2(b.x - at.x, b.y - at.y);
}

void gold_bar(ImDrawList *list, ImVec2 a, ImVec2 b, float frac, ImU32 lo, ImU32 hi) {
    const float h = b.y - a.y;
    list->AddRectFilled(a, b, IM_COL32(26, 19, 18, 255), h * 0.5f);
    if (frac > 0.0f) {
        const float x1 = a.x + std::max(h, (b.x - a.x) * std::clamp(frac, 0.0f, 1.0f));
        list->AddRectFilledMultiColor(a, ImVec2(x1, b.y), lo, hi, hi, lo);
        list->AddRectFilled(a, ImVec2(x1, a.y + std::max(1.0f, h * 0.35f)), IM_COL32(255, 246, 214, 60));
    }
    list->AddRect(a, b, IM_COL32(92, 72, 50, 200), h * 0.5f, 1.0f);
}

float xp_fraction(const ClassProgress &cp, int lv) {
    if (lv >= 99) return 1.0f;
    const int32_t lo = level_xp(lv), hi = level_xp(lv + 1);
    return hi > lo ? std::clamp(float(cp.xp - lo) / float(hi - lo), 0.0f, 1.0f) : 0.0f;
}

void corners(ImDrawList *list, ImVec2 a, ImVec2 b, float size, ImU32 col) {
    theme::filigree(list, ImVec2(a.x + 2, a.y + 2), ImVec2(1, 1), size, col);
    theme::filigree(list, ImVec2(b.x - 2, a.y + 2), ImVec2(-1, 1), size, col);
    theme::filigree(list, ImVec2(a.x + 2, b.y - 2), ImVec2(1, -1), size, col);
    theme::filigree(list, ImVec2(b.x - 2, b.y - 2), ImVec2(-1, -1), size, col);
}

// The saved heroes, copied and sorted again only when the save changed (draw() ran this every frame).
const std::vector<profile::Hero> &cached_heroes() {
    static std::vector<profile::Hero> list;
    static uint64_t generation = 0;
    static bool have = false;
    if (!have || generation != profile::generation()) {
        generation = profile::generation();
        list = profile::heroes();
        have = true;
    }
    return list;
}

}  // namespace

HallOfHeroesScreen::HallOfHeroesScreen() {
    // Default to the active Continue hero save if present.
    const auto &saves = cached_heroes();
    if (const auto active = profile::last()) {
        for (size_t i = 0; i < saves.size(); ++i)
            if (saves[i].name == active->name) { save_index_ = int(i); break; }
    }
}

int HallOfHeroesScreen::filtered_count() const {
    return int(filtered_roster(tab_).size());
}

void HallOfHeroesScreen::set_tab(int next) {
    const int wrapped = (next % 4 + 4) % 4;
    if (wrapped == tab_) return;
    tab_ = wrapped;
    selected_ = 0;
    scroll_ = target_ = 0.0f;
    follow_selection_ = true;
    selected_at_ = -1.0;
    play(UiSound::Move);
}

void HallOfHeroesScreen::move_selection(int delta) {
    const int count = filtered_count();
    if (count <= 0) return;
    const int next = std::clamp(selected_ + delta, 0, count - 1);
    follow_selection_ = true;
    if (next != selected_) {
        selected_ = next;
        selected_at_ = -1.0;
        play(UiSound::Move);
    }
}

void HallOfHeroesScreen::cycle_save(int delta) {
    const auto &saves = cached_heroes();
    if (saves.size() <= 1) return;
    save_index_ = (save_index_ + delta + int(saves.size())) % int(saves.size());
    selected_at_ = -1.0;
    play(UiSound::Move);
}

bool HallOfHeroesScreen::process_event(const SDL_Event &event) {
    switch (event.type) {
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: {
        gamepad_last_ = true;
        pad_style_ = prompt_style_override() >= 0 ? prompt_style_override() : style_of(event.gbutton.which);
        switch (SDL_GamepadButton(event.gbutton.button)) {
        case SDL_GAMEPAD_BUTTON_EAST:
        case SDL_GAMEPAD_BUTTON_START:
        case SDL_GAMEPAD_BUTTON_BACK: play(UiSound::Back); done_ = true; break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: move_selection(-1); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: move_selection(1); break;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: move_selection(-cols_); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: move_selection(cols_); break;
        case SDL_GAMEPAD_BUTTON_WEST: cycle_save(1); break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: set_tab(tab_ - 1); break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: set_tab(tab_ + 1); break;
        default: break;
        }
        return true;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        const float norm = std::clamp(float(event.gaxis.value) / 32767.0f, -1.0f, 1.0f);
        if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) stick_x_ = norm;
        else if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) stick_y_ = norm;
        else return true;
        if (std::fabs(norm) > 0.5f) {
            gamepad_last_ = true;
            pad_style_ = prompt_style_override() >= 0 ? prompt_style_override() : style_of(event.gaxis.which);
        }
        return true;
    }
    case SDL_EVENT_KEY_DOWN: {
        gamepad_last_ = false;
        switch (event.key.scancode) {
        case SDL_SCANCODE_ESCAPE:
        case SDL_SCANCODE_BACKSPACE: play(UiSound::Back); done_ = true; break;
        case SDL_SCANCODE_LEFT: case SDL_SCANCODE_A: move_selection(-1); break;
        case SDL_SCANCODE_RIGHT: case SDL_SCANCODE_D: move_selection(1); break;
        case SDL_SCANCODE_UP: case SDL_SCANCODE_W: move_selection(-cols_); break;
        case SDL_SCANCODE_DOWN: case SDL_SCANCODE_S: move_selection(cols_); break;
        case SDL_SCANCODE_Q: set_tab(tab_ - 1); break;
        case SDL_SCANCODE_E: case SDL_SCANCODE_TAB: set_tab(tab_ + 1); break;
        case SDL_SCANCODE_F: cycle_save(1); break;
        case SDL_SCANCODE_PAGEUP: move_selection(-cols_ * rows_visible_); break;
        case SDL_SCANCODE_PAGEDOWN: move_selection(cols_ * rows_visible_); break;
        case SDL_SCANCODE_HOME: move_selection(-1000); break;
        case SDL_SCANCODE_END: move_selection(1000); break;
        default: break;
        }
        return true;
    }
    case SDL_EVENT_MOUSE_WHEEL: {
        gamepad_last_ = false;
        if (event.wheel.y != 0.0f) {
            follow_selection_ = false;
            target_ = std::clamp(target_ - event.wheel.y * row_step_, 0.0f, max_scroll_);
        }
        return true;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        gamepad_last_ = false;
        if (event.button.button == SDL_BUTTON_RIGHT) {
            play(UiSound::Back);
            done_ = true;
            return true;
        }
        return false; // let ImGui hover/click checks in draw() see left clicks on tabs/cards
    }
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
    case SDL_EVENT_KEY_UP:
        return true;
    default:
        return false;
    }
}

void HallOfHeroesScreen::draw(float ui_scale) {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    if (display.x <= 0 || display.y <= 0) return;
    namespace L = ui_layout;

    theme::ensure_loaded(pc_menu_host_info().disk_image);
    theme::apply();
    ui::set_dark(true);
    const float s = L::scale_for(display, ui_scale);
    ui::apply_style(s);
    const float dt = std::min(ImGui::GetIO().DeltaTime, 0.05f);
    ui::begin_frame(dt);
    const auto &c = ui::palette();
    const double now = ImGui::GetTime();
    const float pulse = 0.86f + 0.14f * float(std::sin(now * 2.6));

    L::begin("hall_of_heroes", display);
    ImDrawList *bg = ImGui::GetBackgroundDrawList();
    ImDrawList *list = ImGui::GetForegroundDrawList();
    L::backdrop(bg, display, 255);   // as the other full screens: the arcade picture must not read through

    const L::Frame f = L::make_frame(display, s, 112, 44);
    const ImRect head = L::column(f.header, 1500, s);
    const ImRect body = L::column(f.body, 1720, s);
    const ImRect foot = L::column(f.footer, 1500, s);
    L::region("header", head);
    L::region("body", body);
    L::region("footer", foot);
    const float cx = std::round((head.Min.x + head.Max.x) * 0.5f);

    // ---- Current save game data.
    const auto &saves = cached_heroes();
    SaveProgress save;
    if (!saves.empty()) {
        save_index_ = std::clamp(save_index_, 0, int(saves.size()) - 1);
        save = decode_save(saves[size_t(save_index_)]);
    }

    // ---- Header: title, active save summary and the category filter.
    {
        const ImVec2 e = L::heading(list, "header", "title", cx, head.Min.y, "Hall of Heroes", std::round(40 * s), head.GetWidth() * 0.72f);
        float y = head.Min.y + e.y + std::round(4 * s);
        std::string sub;
        if (!saves.empty()) {
            sub = save.name;
            if (saves.size() > 1) sub = "<  " + sub + "  >";
            if (save.valid) {
                sub += "   \xC2\xB7   " + thousands(save.gold) + " Gold   \xC2\xB7   " + std::to_string(save.classes_played) +
                       " of 16 Classes Played   \xC2\xB7   Best Level " + std::to_string(std::max(save.highest_level, 1));
            } else {
                sub += "   \xC2\xB7   New hero, no battles yet";
            }
        } else {
            sub = "No profile yet   \xC2\xB7   Start a New Profile to record hero progress";
        }
        const ImVec2 se = ui::text_size(sub.c_str(), ui::Font::Semibold, ui::size::kBody);
        const ImVec2 sub_pos(std::round(cx - std::min(se.x, head.GetWidth()) * 0.5f), y);
        L::text(list, "header", "save_summary", sub_pos, sub, ui::Font::Semibold, ui::size::kBody,
                saves.empty() ? c.tertiary : c.secondary, head.GetWidth());
        if (saves.size() > 1 && ImGui::IsMouseHoveringRect(sub_pos, ImVec2(sub_pos.x + se.x, sub_pos.y + se.y)) && ImGui::IsMouseClicked(0))
            cycle_save(1);
        y += se.y + std::round(10 * s);

        static constexpr int kTabCounts[4] = {42, 8, 8, 26};
        const float th = std::round(34 * s), pad = std::round(16 * s);
        std::string labels[4];
        float widths[4], tw = 0.0f;
        for (int i = 0; i < 4; ++i) {
            labels[i] = std::string(kTabs[i]) + " (" + std::to_string(kTabCounts[i]) + ")";
            widths[i] = ui::text_size(labels[i].c_str(), ui::Font::Semibold, ui::size::kBody).x + 2.0f * pad;
            tw += widths[i];
        }
        const ImRect seg(ImVec2(std::round(cx - tw * 0.5f) - std::round(4 * s), y),
                         ImVec2(std::round(cx + tw * 0.5f) + std::round(4 * s), y + th));
        list->AddRectFilled(seg.Min, seg.Max, IM_COL32(12, 9, 10, 230), th * 0.5f);
        list->AddRect(seg.Min, seg.Max, ui::fade(c.separator, 0.9f), th * 0.5f, std::max(1.0f, s));
        float tx = seg.Min.x + std::round(4 * s);
        for (int i = 0; i < 4; ++i) {
            const ImRect r(ImVec2(tx, y + std::round(4 * s)), ImVec2(tx + widths[i], y + th - std::round(4 * s)));
            const bool on = tab_ == i;
            if (on) {
                // Rounded like its outline (a plain gradient rectangle showed square corners outside the pill).
                list->AddRectFilled(r.Min, r.Max, ui::fade(c.accent, 0.24f), r.GetHeight() * 0.5f);
                list->AddRect(r.Min, r.Max, c.accent, r.GetHeight() * 0.5f, std::max(1.0f, 1.2f * s));
            }
            const ImVec2 le = ui::text_size(labels[i].c_str(), ui::Font::Semibold, ui::size::kBody);
            L::text(list, "header", std::string("tab:") + kTabs[i],
                    ImVec2(r.Min.x + pad, r.Min.y + std::round((r.GetHeight() - le.y) * 0.5f)),
                    labels[i], ui::Font::Semibold, ui::size::kBody, on ? IM_COL32(255, 244, 222, 255) : c.secondary, widths[i]);
            if (ImGui::IsMouseHoveringRect(r.Min, r.Max) && ImGui::IsMouseClicked(0)) set_tab(i);
            tx += widths[i];
        }
    }

    // ---- Body: the hero grid on the left, the focused hero's dossier on the right.
    const auto shown = filtered_roster(tab_);
    const int count = int(shown.size());
    selected_ = count > 0 ? std::clamp(selected_, 0, count - 1) : 0;
    pump_portraits(count > 0 ? shown[size_t(selected_)] : nullptr);
    if (selected_at_ < 0.0) selected_at_ = now;

    // Whole tall portraits at a whole multiple of their 100 x 260 texels, as many as the left side holds. Under each
    // one a caption (name, and level when a second line still leaves the same number of rows).
    ImFont *tfont = theme::title_font();
    const float gap_mid = std::round(22 * s), halo = std::round(7 * s), lane = std::round(12 * s);
    const float gap_x = std::round(9 * s), bw = std::max(2.0f, std::round(2 * s));
    const float dos_w = std::round(std::clamp(body.GetWidth() * 0.37f, 360.0f * s, 540.0f * s));
    const float name_px = std::round(14.5f * s);
    const float name_h = std::ceil(tfont->CalcTextSizeA(name_px, FLT_MAX, 0, "Ag").y);
    const float meta_h = std::ceil(ui::text_size("Ag", ui::Font::Semibold, ui::size::kSmall).y);
    const float bar_h = std::max(2.0f, std::round(3 * s));
    const float cap_name = std::round(4 * s) + name_h + std::round(5 * s);              // name only
    const float cap_small = cap_name + bar_h + std::round(5 * s);                        // + progress bar
    const float cap_full = cap_small + meta_h + std::round(1 * s);                       // + level line
    const float avail_h = std::max(80.0f, body.GetHeight() - 2.0f * halo);
    const float avail_w = std::max(80.0f, body.GetWidth() - dos_w - gap_mid - 2.0f * halo - lane);
    const float min_gap = std::round(10 * s);
    auto rows_for = [&](int n, float cap) { return int((avail_h + min_gap) / (float(kArtH * n) + 2.0f * bw + cap + min_gap)); };
    auto cols_for = [&](int n) { return int((avail_w + gap_x) / (float(kArtW * n) + 2.0f * bw + gap_x)); };
    int px = 6;   // pixels per portrait texel
    while (px > 1 && (rows_for(px, cap_name) < 2 || cols_for(px) < 4)) --px;
    const int rows = std::max(1, rows_for(px, cap_name));
    const bool two_lines = rows_for(px, cap_full) >= rows, with_bar = two_lines || rows_for(px, cap_small) >= rows;
    const float cap_h = two_lines ? cap_full : with_bar ? cap_small : cap_name;
    const float art_w = float(kArtW * px), art_h = float(kArtH * px);
    const float card_w = art_w + 2.0f * bw, card_h = art_h + 2.0f * bw + cap_h;
    const int cols = std::clamp(cols_for(px), 1, 14);
    // Spare height opens the rows a little; the rest comes off both panels so they share a top and a bottom.
    const float gap = rows > 1 ? std::min(std::round(34 * s), std::floor((avail_h - card_h * float(rows)) / float(rows - 1))) : min_gap;
    const float block_w = card_w * float(cols) + gap_x * float(cols - 1);
    const float block_h = std::min(avail_h, card_h * float(rows) + gap * float(rows - 1));
    const float used_w = block_w + 2.0f * halo + lane + gap_mid + dos_w;
    const float left = std::round(body.Min.x + std::max(0.0f, body.GetWidth() - used_w) * 0.5f);
    const float top = std::round(body.Min.y + (body.GetHeight() - block_h - 2.0f * halo) * 0.5f);
    const ImRect grid(ImVec2(left, top), ImVec2(left + block_w + 2.0f * halo + lane, top + block_h + 2.0f * halo));
    const ImRect inner(ImVec2(grid.Min.x + halo, grid.Min.y + halo), ImVec2(grid.Min.x + halo + block_w, grid.Max.y - halo));
    // The dossier stands as tall as the grid when the grid nearly fills the body, else it takes the whole body.
    const bool level = block_h >= avail_h * 0.90f;
    const ImRect dos(ImVec2(grid.Max.x + gap_mid, level ? inner.Min.y : body.Min.y + halo),
                     ImVec2(grid.Max.x + gap_mid + dos_w, level ? inner.Max.y : body.Max.y - halo));
    cols_ = cols;
    rows_visible_ = rows;
    row_step_ = card_h + gap;
    const int total_rows = count > 0 ? (count + cols - 1) / cols : 1;
    max_scroll_ = std::max(0.0f, float(total_rows - rows) * row_step_);

    // Left stick: one step at once, then a steady repeat while held.
    {
        int dir = 0;
        if (std::fabs(stick_x_) > 0.5f && std::fabs(stick_x_) >= std::fabs(stick_y_)) dir = stick_x_ > 0 ? 1 : -1;
        else if (std::fabs(stick_y_) > 0.5f) dir = stick_y_ > 0 ? cols : -cols;
        if (dir != stick_dir_) {
            stick_dir_ = dir;
            stick_timer_ = 0.34f;
            if (dir) move_selection(dir);
        } else if (dir) {
            stick_timer_ -= dt;
            if (stick_timer_ <= 0.0f) { stick_timer_ = 0.11f; move_selection(dir); }
        }
    }
    if (selected_at_ < 0.0) selected_at_ = now;

    if (follow_selection_ && row_step_ > 1.0f) {
        const int sel_row = selected_ / cols;
        int first = int(std::round(target_ / row_step_));
        if (sel_row < first) first = sel_row;
        if (sel_row >= first + rows) first = sel_row - rows + 1;
        target_ = float(first) * row_step_;
    }
    target_ = std::clamp(target_, 0.0f, max_scroll_);
    scroll_ = std::clamp(scroll_, 0.0f, max_scroll_);
    scroll_ += (target_ - scroll_) * std::min(1.0f, dt * 14.0f);
    if (std::fabs(target_ - scroll_) < 0.5f) scroll_ = target_;

    // ---- Hero cards.
    list->PushClipRect(grid.Min, grid.Max, true);
    const bool mouse_in_grid = ImGui::IsMouseHoveringRect(grid.Min, grid.Max);
    for (int i = 0; i < count; ++i) {
        const int row = i / cols, col = i % cols;
        const float y = std::round(inner.Min.y + float(row) * row_step_ - scroll_);
        if (y + card_h < grid.Min.y || y > grid.Max.y) continue;
        const float x = std::round(inner.Min.x + float(col) * (card_w + gap_x));
        const ImVec2 a(x, y), b(x + card_w, y + card_h);
        const RosterEntry &entry = *shown[size_t(i)];
        const R::ClassInfo &ci = R::class_info(entry.class_id);
        const ClassProgress &cp = save.classes[size_t(entry.class_id)];
        const bool has = save.valid && played(cp);
        const int lv = has ? std::max(cp.level, 1) : 1;
        const bool focused = i == selected_;
        const bool hovered = mouse_in_grid && ImGui::IsMouseHoveringRect(a, b);
        const float r = std::round(3 * s);
        const std::string id = std::to_string(i);
        const ImU32 kind = entry.category == Category::Base ? rgb_col(ci.colour) : entry.category == Category::AlterEgo ? kAlterCol : kSecretCol;

        if (focused) {
            list->AddRectFilled(ImVec2(a.x - halo, a.y - halo), ImVec2(b.x + halo, b.y + halo), ui::fade(c.accent, 0.10f * pulse), r + halo);
            list->AddRectFilled(ImVec2(a.x - halo * 0.5f, a.y - halo * 0.5f), ImVec2(b.x + halo * 0.5f, b.y + halo * 0.5f),
                                ui::fade(c.accent, 0.13f * pulse), r + halo * 0.5f);
        }
        theme::stone_panel(list, a, b, r, focused, focused ? 1.0f : 0.94f);

        // The portrait: every texel a whole number of screen pixels, nothing cropped, nothing drawn over it.
        const ImVec2 pa(a.x + bw, a.y + bw), pb(pa.x + art_w, pa.y + art_h);
        list->AddRectFilled(pa, pb, IM_COL32(10, 8, 12, 255));
        const float bright = focused ? 1.0f : hovered ? 0.94f : has ? 0.84f : 0.60f;
        if (!draw_thumb(list, entry, pa, pb, bright, now)) {
            list->AddRectFilledMultiColor(pa, pb, rgb_col(ci.colour, 0.20f), rgb_col(ci.colour, 0.20f), IM_COL32(8, 6, 10, 0), IM_COL32(8, 6, 10, 0));
            theme::gem(list, ImVec2((pa.x + pb.x) * 0.5f, (pa.y + pb.y) * 0.45f), std::round(9 * s), rgb_col(ci.colour, 0.40f));
        }
        // A line in the colour of the hero's kind closes the picture.
        list->AddRectFilled(ImVec2(pa.x, pb.y), ImVec2(pb.x, pb.y + std::max(1.0f, std::round(1.5f * s))), with_alpha(kind, focused ? 0.95f : has ? 0.70f : 0.40f));

        // Caption.
        const float cx0 = a.x + std::round(5 * s), cx1 = b.x - std::round(5 * s), cw = cx1 - cx0, mid = std::round((a.x + b.x) * 0.5f);
        float ty = pb.y + std::round(4 * s);
        const ImVec2 ne = tfont->CalcTextSizeA(name_px, FLT_MAX, 0, entry.name);
        const float nscale = ne.x > cw ? cw / ne.x : 1.0f, nw = ne.x * nscale;
        const ImVec2 nat(std::round(mid - nw * 0.5f), std::round(ty + (name_h - ne.y * nscale) * 0.5f));
        const int v0 = list->VtxBuffer.Size;
        L::title(list, "body", "name:" + id, nat, entry.name, name_px, focused ? IM_COL32_WHITE : has ? IM_COL32(236, 224, 202, 255) : IM_COL32(168, 158, 146, 255), cw);
        if (focused)
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, v0 + (list->VtxBuffer.Size - v0) / 2, list->VtxBuffer.Size, ImVec2(0, nat.y),
                                                          ImVec2(0, nat.y + ne.y * nscale), IM_COL32(255, 238, 190, 255), IM_COL32(226, 160, 62, 255));
        ty += name_h;
        if (two_lines) {
            const std::string meta = has ? "Level " + std::to_string(lv) : std::string("Unplayed");
            const ImVec2 me = ui::text_size(meta.c_str(), ui::Font::Semibold, ui::size::kSmall);
            L::text(list, "body", "meta:" + id, ImVec2(std::round(mid - std::min(me.x, cw) * 0.5f), ty + std::round(1 * s)), meta,
                    ui::Font::Semibold, ui::size::kSmall, has ? (focused ? c.accent : ui::fade(c.accent, 0.85f)) : c.tertiary, cw);
            ty += meta_h + std::round(1 * s);
        }
        ty += std::round(4 * s);
        if (with_bar) gold_bar(list, ImVec2(cx0, ty), ImVec2(cx1, ty + bar_h), has ? xp_fraction(cp, lv) : 0.0f, IM_COL32(176, 110, 40, 255), IM_COL32(252, 208, 98, 255));

        if (focused) {
            list->AddRect(a, b, ui::fade(c.accent, 0.92f * pulse), r, std::max(1.5f, 2.0f * s));
            corners(list, a, b, std::round(9 * s), ui::fade(c.accent, 0.95f));
        } else {
            list->AddRect(a, b, hovered ? ui::fade(c.accent, 0.50f) : with_alpha(kind, 0.26f), r, std::max(1.0f, s));
        }
        if (hovered && ImGui::IsMouseClicked(0) && selected_ != i) {
            selected_ = i;
            selected_at_ = now;
            follow_selection_ = true;
            play(UiSound::Move);
        }
    }
    list->PopClipRect();

    // Edges: rows above / below fade into the backdrop; a slim scroll rail on the right.
    const float fade_h = std::round(22 * s);
    if (scroll_ > 1.0f)
        list->AddRectFilledMultiColor(grid.Min, ImVec2(grid.Max.x, grid.Min.y + fade_h), with_alpha(kShade, 0.95f),
                                      with_alpha(kShade, 0.95f), with_alpha(kShade, 0.0f), with_alpha(kShade, 0.0f));
    if (max_scroll_ - scroll_ > 1.0f)
        list->AddRectFilledMultiColor(ImVec2(grid.Min.x, grid.Max.y - fade_h), grid.Max, with_alpha(kShade, 0.0f),
                                      with_alpha(kShade, 0.0f), with_alpha(kShade, 0.95f), with_alpha(kShade, 0.95f));
    if (max_scroll_ > 0.0f) {
        const float rx = std::round(grid.Max.x - lane * 0.5f), rw = std::max(2.0f, std::round(3 * s));
        const ImVec2 ta(rx - rw * 0.5f, inner.Min.y), tb(rx + rw * 0.5f, inner.Max.y);
        list->AddRectFilled(ta, tb, IM_COL32(40, 30, 26, 220), rw);
        const float len = tb.y - ta.y, thumb = std::max(std::round(28 * s), len * float(rows) / float(total_rows));
        const float ty = ta.y + (len - thumb) * std::clamp(scroll_ / max_scroll_, 0.0f, 1.0f);
        list->AddRectFilled(ImVec2(ta.x, ty), ImVec2(tb.x, ty + thumb), c.accent, rw);
    }

    // ---- Dossier of the focused hero.
    if (count > 0) {
        const RosterEntry &entry = *shown[size_t(selected_)];
        const R::ClassInfo &ci = R::class_info(entry.class_id);
        const ClassProgress &cp = save.classes[size_t(entry.class_id)];
        const bool has = save.valid && played(cp);
        const int lv = has ? std::max(cp.level, 1) : 1;
        const auto record = save.valid ? achievements::tracker().hero_record(save.name, entry.class_id) : achievements::HeroRecord{};
        const float t = std::clamp(float((now - selected_at_) / 0.22), 0.0f, 1.0f), ease = 1.0f - (1.0f - t) * (1.0f - t);
        const float r = std::round(8 * s), pad = std::round(16 * s);
        const ImU32 fc = ui::fade(c.accent, 0.80f);

        theme::stone_panel(list, dos.Min, dos.Max, r, true, 0.97f);
        list->AddRect(dos.Min, dos.Max, ui::fade(c.accent, 0.40f), r, std::max(1.0f, s));
        corners(list, dos.Min, dos.Max, std::round(16 * s), fc);
        const ImRect ca(ImVec2(dos.Min.x + pad, dos.Min.y + pad), ImVec2(dos.Max.x - pad, dos.Max.y - pad));

        // Legacy strip (whole-hero totals from the passport) along the foot of the dossier.
        const float small_h = ui::text_size("Ag", ui::Font::Semibold, ui::size::kSmall).y;
        const float lead_h = ui::text_size("Ag", ui::Font::Semibold, ui::size::kLead).y;
        const float legacy_h = std::round(small_h * 2.0f + lead_h + 18 * s);
        const ImRect legacy(ImVec2(ca.Min.x, ca.Max.y - legacy_h), ca.Max);
        {
            list->AddRectFilled(legacy.Min, legacy.Max, IM_COL32(12, 9, 10, 200), std::round(5 * s));
            list->AddRect(legacy.Min, legacy.Max, ui::fade(c.separator, 0.8f), std::round(5 * s), std::max(1.0f, s));
            const std::string cap = save.valid ? "LEGACY OF " + save.name : std::string("LEGACY");
            L::text(list, "body", "legacy:title", ImVec2(legacy.Min.x + std::round(10 * s), legacy.Min.y + std::round(5 * s)), cap,
                    ui::Font::Semibold, ui::size::kSmall, c.accent, legacy.GetWidth() * 0.6f);
            const char *hint = "all classes";
            const ImVec2 he = ui::text_size(hint, ui::Font::Regular, ui::size::kSmall);
            L::text(list, "body", "legacy:hint", ImVec2(legacy.Max.x - std::round(10 * s) - std::min(he.x, legacy.GetWidth() * 0.38f),
                    legacy.Min.y + std::round(5 * s)), hint, ui::Font::Regular, ui::size::kSmall, c.tertiary, legacy.GetWidth() * 0.38f);
            struct Cell { std::string value; const char *label; };
            const bool v = save.valid;
            const bool boss = v && save.skorne > 0;
            const Cell cells[5] = {
                {v ? thousands(save.kills) : kDash, "Foes Slain"},
                {v ? thousands(save.generators) : kDash, "Generators"},
                {v ? thousands(save.treasure) : kDash, "Treasure"},
                {v ? thousands(boss ? save.skorne : save.potions) : kDash, boss ? "Skorne Slain" : "Potions"},
                {v ? std::to_string(save.runes) + " / 13" : kDash, "Runestones"},
            };
            const float cw = (legacy.GetWidth() - std::round(8 * s)) / 5.0f;
            const float vy = legacy.Min.y + std::round(9 * s) + small_h;
            for (int k = 0; k < 5; ++k) {
                const float mx = legacy.Min.x + std::round(4 * s) + cw * (float(k) + 0.5f);
                const ImVec2 ve = ui::text_size(cells[k].value.c_str(), ui::Font::Semibold, ui::size::kLead);
                L::text(list, "body", "legacy:v" + std::to_string(k), ImVec2(std::round(mx - std::min(ve.x, cw) * 0.5f), vy), cells[k].value,
                        ui::Font::Semibold, ui::size::kLead, v ? c.text : c.tertiary, cw);
                const ImVec2 le = ui::text_size(cells[k].label, ui::Font::Regular, ui::size::kSmall);
                L::text(list, "body", "legacy:l" + std::to_string(k), ImVec2(std::round(mx - std::min(le.x, cw - 4) * 0.5f), vy + ve.y),
                        cells[k].label, ui::Font::Regular, ui::size::kSmall, c.tertiary, cw - 4);
                if (k > 0) {
                    const float sx = std::round(mx - cw * 0.5f);
                    list->AddLine(ImVec2(sx, vy + std::round(2 * s)), ImVec2(sx, legacy.Max.y - std::round(7 * s)), ui::fade(c.separator, 0.7f));
                }
            }
        }

        // Portrait column: the whole portrait at a whole multiple of its texels, framed.
        const ImRect upper(ca.Min, ImVec2(ca.Max.x, legacy.Min.y - std::round(12 * s)));
        const float fr = std::max(2.0f, std::round(3 * s));
        const int big_px = std::clamp(std::min(int((upper.GetHeight() - 2.0f * fr) / float(kArtH)), int((upper.GetWidth() * 0.45f - 2.0f * fr) / float(kArtW))), 1, 8);
        const float pw = float(kArtW * big_px), ph = float(kArtH * big_px);
        const ImVec2 fa(upper.Min.x, upper.Min.y), fb(fa.x + pw + 2.0f * fr, fa.y + ph + 2.0f * fr);
        const ImVec2 pa(fa.x + fr, fa.y + fr), pb(pa.x + pw, pa.y + ph);
        list->AddRectFilled(fa, fb, IM_COL32(10, 8, 12, 255), std::round(3 * s));
        if (!draw_big(list, entry, pa, pb, has ? 1.0f : 0.82f, 0.35f + 0.65f * ease, now)) {
            list->AddRectFilledMultiColor(pa, pb, rgb_col(ci.colour, 0.26f), rgb_col(ci.colour, 0.26f), IM_COL32(8, 6, 10, 0), IM_COL32(8, 6, 10, 0));
            draw_thumb(list, entry, pa, pb, has ? 1.0f : 0.82f, now);   // until the large picture is in
        }
        list->AddRect(fa, fb, ui::fade(c.accent, 0.70f), std::round(3 * s), std::max(1.0f, 1.4f * s));
        corners(list, fa, fb, std::round(11 * s), fc);

        // Information column, laid out once to measure and once to draw (the description and row spacing give way
        // on short screens so nothing is ever cut).
        const float x0 = std::round(fb.x + std::round(18 * s) + (1.0f - ease) * 14.0f * s);
        const float iw = upper.Max.x - x0;
        const float k_alpha = 0.25f + 0.75f * ease;
        auto col = [&](ImU32 v) { return with_alpha(v, k_alpha); };
        auto info = [&](ImDrawList *dl, bool with_desc, float row_h) -> float {
            float y = upper.Min.y;
            // Category (+ code) chips, and the position in the list.
            const char *cat = entry.category == Category::Base ? "BASE HERO" : entry.category == Category::AlterEgo ? "ALTER EGO" : "SECRET CHARACTER";
            const ImU32 cat_col = entry.category == Category::Base ? rgb_col(ci.colour) : entry.category == Category::AlterEgo ? kAlterCol : kSecretCol;
            const ImVec2 ce = chip(dl, "dossier:cat", ImVec2(x0, y), cat, col(cat_col), s);
            if (entry.category == Category::Secret)
                chip(dl, "dossier:code", ImVec2(x0 + ce.x + std::round(6 * s), y), entry.code, col(c.secondary), s);
            const std::string pos = std::to_string(selected_ + 1) + " / " + std::to_string(count);
            const ImVec2 pe = ui::text_size(pos.c_str(), ui::Font::Semibold, ui::size::kSmall);
            L::text(dl, "body", "dossier:pos", ImVec2(upper.Max.x - pe.x, y + std::round(2 * s)), pos, ui::Font::Semibold, ui::size::kSmall,
                    c.tertiary, pe.x + 2);
            y += ce.y + std::round(8 * s);

            // Name in the title lettering with a gold gradient.
            const float npx = std::round(36 * s);
            ImVec2 ne = tfont->CalcTextSizeA(npx, FLT_MAX, 0, entry.name);
            if (ne.x > iw) ne = ImVec2(iw, ne.y * iw / ne.x);
            const int v0 = dl ? dl->VtxBuffer.Size : 0;
            L::title(dl, "body", "dossier:name", ImVec2(x0, y), entry.name, npx, col(IM_COL32_WHITE), iw);
            if (dl)
                ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, v0 + (dl->VtxBuffer.Size - v0) / 2, dl->VtxBuffer.Size, ImVec2(0, y + ne.y * 0.15f),
                                                              ImVec2(0, y + ne.y), IM_COL32(255, 238, 190, 255), IM_COL32(222, 152, 58, 255));
            y += ne.y + std::round(2 * s);
            std::string sub;
            if (entry.category == Category::Base) sub = std::string(focus_name(ci.focus)) + " Hero";
            else if (entry.category == Category::AlterEgo) sub = std::string(focus_name(ci.focus)) + "  \xC2\xB7  Alter ego of the " + R::class_info(entry.class_id - 8).name;
            else sub = std::string("Fights as the ") + ci.name + "  \xC2\xB7  " + focus_name(ci.focus);
            y += L::text(dl, "body", "dossier:sub", ImVec2(x0, y), sub, ui::Font::Semibold, ui::size::kBody, col(c.secondary), iw).y;
            if (with_desc && ci.description && *ci.description) {
                y += std::round(6 * s);
                const ImVec2 de = ui::text_size(ci.description, ui::Font::Regular, ui::size::kDetail, iw);
                if (dl) {
                    ui::push_font(ui::Font::Regular, ui::size::kDetail);
                    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(x0, y), col(c.tertiary), ci.description, nullptr, iw);
                    ui::pop_font();
                }
                L::item("body", "dossier:desc", ImRect(ImVec2(x0, y), ImVec2(x0 + std::min(de.x, iw), y + de.y)));
                y += de.y;
            }
            y += std::round(10 * s);
            if (dl) theme::rule(dl, x0, x0 + iw, y, ui::fade(c.accent, 0.6f * k_alpha));
            y += std::round(10 * s);

            // Experience.
            const std::string xp = thousands(cp.xp) + " XP";
            const ImVec2 xe = ui::text_size(xp.c_str(), ui::Font::Semibold, ui::size::kLead);
            const std::string lvl = !has ? std::string("Unplayed") : lv >= 99 ? std::string("Level 99  \xC2\xB7  MAX") : "Level " + std::to_string(lv);
            L::text(dl, "body", "dossier:lv", ImVec2(x0, y), lvl, ui::Font::Semibold, ui::size::kLead, col(has ? c.text : c.tertiary),
                    iw - xe.x - std::round(8 * s));
            L::text(dl, "body", "dossier:xp", ImVec2(x0 + iw - xe.x, y), xp, ui::Font::Semibold, ui::size::kLead, col(has ? c.accent : c.tertiary), iw * 0.6f);
            y += xe.y + std::round(5 * s);
            std::string next;
            if (!has) next = save.valid ? "Not yet played in this save" : "No save data yet";
            else if (lv >= 99) next = "Maximum level reached";
            else next = thousands(std::max<int32_t>(0, level_xp(lv + 1) - cp.xp)) + " XP to Level " + std::to_string(lv + 1);
            if (dl) gold_bar(dl, ImVec2(x0, y), ImVec2(x0 + iw, y + std::round(7 * s)), has ? xp_fraction(cp, lv) * ease : 0.0f,
                             IM_COL32(170, 104, 36, 255), IM_COL32(255, 214, 104, 255));
            y += std::round(11 * s);
            y += L::text(dl, "body", "dossier:next", ImVec2(x0, y), next, ui::Font::Regular, ui::size::kSmall, col(c.secondary), iw).y;
            y += std::round(12 * s);

            // Attributes.
            L::text(dl, "body", "dossier:attr", ImVec2(x0, y), "ATTRIBUTES", ui::Font::Semibold, ui::size::kSmall, col(c.tertiary), iw);
            y += small_h + std::round(4 * s);
            const float peak = float(std::max(save.stat_peak, 400));
            const float lab_w = std::round(iw * 0.34f), val_w = std::round(44 * s);
            for (int k = 0; k < 4; ++k) {
                const bool fk = k == ci.focus;
                const std::string val = has ? std::to_string(cp.stats[size_t(k)]) : std::string(kDash);
                const ImVec2 ve = ui::text_size(val.c_str(), ui::Font::Semibold, ui::size::kDetail);
                const float ty = y + std::round((row_h - ve.y) * 0.5f);
                L::text(dl, "body", "dossier:sl" + std::to_string(k), ImVec2(x0, ty), focus_name(k), ui::Font::Semibold, ui::size::kDetail,
                        col(fk ? c.accent : c.secondary), lab_w);
                L::text(dl, "body", "dossier:sv" + std::to_string(k), ImVec2(x0 + iw - std::min(ve.x, val_w), ty), val, ui::Font::Semibold,
                        ui::size::kDetail, col(fk ? c.accent : c.text), val_w);
                if (dl) {
                    const float by = std::round(y + row_h * 0.5f - 3 * s);
                    gold_bar(dl, ImVec2(x0 + lab_w, by), ImVec2(x0 + iw - val_w - std::round(8 * s), by + std::round(5 * s)),
                             has ? float(cp.stats[size_t(k)]) / peak * ease : 0.0f,
                             fk ? IM_COL32(170, 104, 36, 255) : rgb_col(ci.colour, 0.55f),
                             fk ? IM_COL32(255, 214, 104, 255) : rgb_col(ci.colour, 0.95f));
                }
                y += row_h;
            }
            y += std::round(10 * s);

            // Battle record of this hero with this class (kept by this PC).
            L::text(dl, "body", "dossier:rec", ImVec2(x0, y), "BATTLE RECORD", ui::Font::Semibold, ui::size::kSmall, col(c.tertiary), iw * 0.5f);
            const std::string note = entry.category == Category::Secret ? std::string("shared with the ") + ci.name : std::string("this class");
            const ImVec2 noe = ui::text_size(note.c_str(), ui::Font::Regular, ui::size::kSmall);
            L::text(dl, "body", "dossier:recnote", ImVec2(x0 + iw - std::min(noe.x, iw * 0.5f), y), note, ui::Font::Regular, ui::size::kSmall,
                    col(c.tertiary), iw * 0.5f);
            y += small_h + std::round(4 * s);
            const bool rec = record.any();
            auto num = [&](uint64_t v) { return rec ? thousands(int64_t(v)) : std::string(kDash); };
            const std::pair<const char *, std::string> lines[6] = {
                {"Games Played", has ? thousands(cp.plays) : std::string(kDash)},
                {"Enemies Slain", num(record.kills)},
                {"Generators Destroyed", num(record.generators)},
                {"Treasure Found", num(record.treasure)},
                {"Levels Cleared", num(record.levels)},
                {"Time in Battle", rec ? battle_time(record.seconds) : std::string(kDash)},
            };
            for (int k = 0; k < 6; ++k) {
                const ImVec2 ve = ui::text_size(lines[k].second.c_str(), ui::Font::Semibold, ui::size::kDetail);
                const float ty = y + std::round((row_h - ve.y) * 0.5f);
                if (dl && (k & 1) == 0)
                    dl->AddRectFilled(ImVec2(x0 - std::round(4 * s), y), ImVec2(x0 + iw, y + row_h), IM_COL32(255, 230, 190, 10), std::round(3 * s));
                L::text(dl, "body", "dossier:rl" + std::to_string(k), ImVec2(x0, ty), lines[k].first, ui::Font::Regular, ui::size::kDetail,
                        col(c.secondary), iw - std::min(ve.x, iw * 0.45f) - std::round(10 * s));
                const bool live = k == 0 ? has : rec;
                L::text(dl, "body", "dossier:rv" + std::to_string(k), ImVec2(x0 + iw - std::min(ve.x, iw * 0.45f), ty), lines[k].second,
                        ui::Font::Semibold, ui::size::kDetail, col(live ? c.text : c.tertiary), iw * 0.45f);
                y += row_h;
            }
            return y;
        };
        bool with_desc = true;
        float row_h = std::round(24 * s);
        for (int attempt = 0; attempt < 6; ++attempt) {
            const size_t mark = L::mark();
            const float end = info(nullptr, with_desc, row_h);
            L::truncate(mark);
            if (end <= upper.Max.y) break;
            if (with_desc) with_desc = false;
            else row_h = std::max(std::round(16 * s), row_h - std::round(2 * s));
        }
        info(list, with_desc, row_h);
    }

    // ---- Footer: prompts for the active input device.
    L::Device dev = L::current_device();
    if (dev != L::Device::Keyboard) {
        const int st = prompt_style_override() >= 0 ? prompt_style_override() : pad_style_;
        dev = st == 1 ? L::Device::PlayStation : st == 2 ? L::Device::Nintendo : L::Device::Xbox;
    }
    L::forced_device(dev);
    std::vector<L::Prompt> prompts = {
        {theme::Prompt::PagePrev, int(theme::Prompt::PageNext), "Q", "E", "Filter"},
        {theme::Prompt::Back, -1, "Esc", nullptr, "Back"},
    };
    if (saves.size() > 1) prompts.insert(prompts.begin(), {theme::Prompt::Alternate, -1, "F", nullptr, "Switch Hero"});
    const float fph = std::round(24 * s);
    const float used = L::prompts(nullptr, ImVec2(), fph, foot.GetWidth(), prompts, dev);
    L::prompts(list, ImVec2(std::round(cx - used * 0.5f), foot.Min.y + std::round((foot.GetHeight() - fph) * 0.5f)), fph, foot.GetWidth(), prompts, dev);
    L::end();
}

}  // namespace gdl
