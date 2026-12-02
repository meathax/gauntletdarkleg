// Hall of Heroes screen: see hall_of_heroes_screen.h.
#include "hall_of_heroes_screen.h"
#include "code_char_art.h"
#include "hero_roster.h"
#include "import/texture_cache.h"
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
    std::array<ClassProgress, 16> classes{};
};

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
        if (c.level > 0 || c.xp > 0 || c.plays > 0) {
            ++p.classes_played;
            p.highest_level = std::max(p.highest_level, std::max(c.level, 1));
        }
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
// leaving pure full-body portrait art at 100:260 aspect ratio -> 240 x 624 pixels.
constexpr int kPortW = 240, kPortH = 624;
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
    ImTextureData *tex = nullptr;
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

ImTextureData *make_portrait_texture() {
    auto *t = IM_NEW(ImTextureData)();
    t->Create(ImTextureFormat_RGBA32, kPortW, kPortH);
    ImGui::RegisterUserTexture(t);
    return t;
}

void upload_portrait(ImTextureData *t, const R::Image &im) {
    if (!t || im.w != kPortW || im.h != kPortH || im.rgba.size() < size_t(kPortW) * size_t(kPortH)) return;
    for (int y = 0; y < kPortH; ++y)
        std::memcpy(t->GetPixelsAt(0, y), &im.rgba[size_t(y) * size_t(kPortW)], size_t(kPortW) * 4);
    if (t->Status == ImTextureStatus_OK) {
        ImTextureRect r{0, 0, uint16_t(kPortW), uint16_t(kPortH)};
        t->Updates.push_back(r);
        t->UpdateRect = r;
        t->SetStatus(ImTextureStatus_WantUpdates);
    } else if (t->Status != ImTextureStatus_WantCreate) {
        t->SetStatus(ImTextureStatus_WantCreate);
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
    for (auto &s : c.slots) { s.ready = false; s.fallback_base = false; s.loaded_at = 0.0; }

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

void pump_portraits(int priority_slot) {
    if (!ImGui::GetCurrentContext()) return;
    auto &c = portrait_cache();
    c.priority_slot.store(priority_slot, std::memory_order_relaxed);
    const uint64_t rev = textures::revision.load(std::memory_order_acquire);
    if (c.started_revision != rev) {
        start_portrait_worker(rev, pc_menu_host_info().disk_image);
    }
    // Upload at most 2 decoded portraits per frame so scrolling stays locked at full refresh rate.
    for (int n = 0; n < 2; ++n) {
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
            if (!slot.tex) slot.tex = make_portrait_texture();
            upload_portrait(slot.tex, item.image);
            slot.fallback_base = false;
            slot.ready = true;
            slot.loaded_at = ImGui::GetTime();
        }
    }
}

constexpr const char *kTabs[4] = {"All", "Heroes", "Alter Egos", "Secret"};

}  // namespace

HallOfHeroesScreen::HallOfHeroesScreen() {
    // Default to the active Continue hero save if present.
    const auto saves = profile::heroes();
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
    snap_to_selected_ = true;
    play(UiSound::Move);
}

void HallOfHeroesScreen::step_selection(int delta) {
    const int count = filtered_count();
    if (count <= 0) return;
    const int next = std::clamp(selected_ + delta, 0, count - 1);
    if (next != selected_) {
        selected_ = next;
        snap_to_selected_ = true;
        play(UiSound::Move);
    }
}

void HallOfHeroesScreen::cycle_save(int delta) {
    const auto saves = profile::heroes();
    if (saves.size() <= 1) return;
    save_index_ = (save_index_ + delta + int(saves.size())) % int(saves.size());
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
        case SDL_GAMEPAD_BUTTON_BACK:
            play(UiSound::Back);
            done_ = true;
            break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
            step_selection(-1);
            break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
            step_selection(1);
            break;
        case SDL_GAMEPAD_BUTTON_DPAD_UP:
            cycle_save(-1);
            break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
        case SDL_GAMEPAD_BUTTON_WEST:
            cycle_save(1);
            break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
            set_tab(tab_ - 1);
            break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
            set_tab(tab_ + 1);
            break;
        default:
            break;
        }
        return true;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX || event.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHTX) {
            const float norm = std::clamp(float(event.gaxis.value) / 32767.0f, -1.0f, 1.0f);
            if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) {
                stick_x_ = norm;
                if (std::fabs(norm) > 0.20f) {
                    gamepad_last_ = true;
                    pad_style_ = prompt_style_override() >= 0 ? prompt_style_override() : style_of(event.gaxis.which);
                }
            }
        }
        return true;
    }
    case SDL_EVENT_KEY_DOWN: {
        gamepad_last_ = false;
        switch (event.key.scancode) {
        case SDL_SCANCODE_ESCAPE:
        case SDL_SCANCODE_BACKSPACE:
            play(UiSound::Back);
            done_ = true;
            break;
        case SDL_SCANCODE_LEFT:
        case SDL_SCANCODE_A:
            step_selection(-1);
            break;
        case SDL_SCANCODE_RIGHT:
        case SDL_SCANCODE_D:
            step_selection(1);
            break;
        case SDL_SCANCODE_UP:
        case SDL_SCANCODE_W:
            cycle_save(-1);
            break;
        case SDL_SCANCODE_DOWN:
        case SDL_SCANCODE_S:
            cycle_save(1);
            break;
        case SDL_SCANCODE_Q:
            set_tab(tab_ - 1);
            break;
        case SDL_SCANCODE_E:
        case SDL_SCANCODE_TAB:
            set_tab(tab_ + 1);
            break;
        case SDL_SCANCODE_PAGEUP:
            step_selection(-4);
            break;
        case SDL_SCANCODE_PAGEDOWN:
            step_selection(4);
            break;
        case SDL_SCANCODE_HOME:
            step_selection(-100);
            break;
        case SDL_SCANCODE_END:
            step_selection(100);
            break;
        default:
            break;
        }
        return true;
    }
    case SDL_EVENT_MOUSE_WHEEL: {
        gamepad_last_ = false;
        const float delta = (std::fabs(event.wheel.x) > std::fabs(event.wheel.y)) ? event.wheel.x : -event.wheel.y;
        if (delta != 0.0f) {
            snap_to_selected_ = false;
            target_ = std::clamp(target_ + delta * step_px_ * 0.85f, 0.0f, max_scroll_);
            const int nearest = step_px_ > 1.0f ? int(std::round(target_ / step_px_)) : 0;
            const int count = filtered_count();
            if (count > 0) selected_ = std::clamp(nearest, 0, count - 1);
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
        if (event.button.button == SDL_BUTTON_LEFT) {
            dragging_ = true;
            drag_last_x_ = event.button.x;
        }
        return false; // let ImGui hover/click checks in draw() see left clicks on tabs/cards
    }
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        if (event.button.button == SDL_BUTTON_LEFT) dragging_ = false;
        return false;
    }
    case SDL_EVENT_MOUSE_MOTION: {
        if (dragging_) {
            const float dx = event.motion.x - drag_last_x_;
            drag_last_x_ = event.motion.x;
            if (std::fabs(dx) > 0.5f) {
                snap_to_selected_ = false;
                target_ = std::clamp(target_ - dx, 0.0f, max_scroll_);
                scroll_ = target_;
                const int count = filtered_count();
                if (count > 0 && step_px_ > 1.0f) selected_ = std::clamp(int(std::round(scroll_ / step_px_)), 0, count - 1);
            }
        }
        return false;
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

    L::begin("hall_of_heroes", display);
    ImDrawList *bg = ImGui::GetBackgroundDrawList();
    ImDrawList *list = ImGui::GetForegroundDrawList();
    L::backdrop(bg, display, 232);

    const L::Frame f = L::make_frame(display, s, 126, 42);
    const ImRect head = L::column(f.header, 1280, s);
    const ImRect body = f.body; // full safe width so large hero portraits fill the showcase!
    const ImRect foot = L::column(f.footer, 1280, s);
    L::region("header", head);
    L::region("body", body);
    L::region("footer", foot);
    const float cx = std::round((head.Min.x + head.Max.x) * 0.5f);

    // ---- Current save game data.
    const auto saves = profile::heroes();
    SaveProgress save;
    if (!saves.empty()) {
        save_index_ = std::clamp(save_index_, 0, int(saves.size()) - 1);
        save = decode_save(saves[size_t(save_index_)]);
    }

    // ---- Header: title, active save summary, and category filter pill bar.
    {
        const ImVec2 e = L::heading(list, "header", "title", cx, head.Min.y, "Hall of Heroes", std::round(40 * s), head.GetWidth() * 0.72f);
        float y = head.Min.y + e.y + std::round(6 * s);

        std::string sub;
        if (!saves.empty()) {
            sub = save.name;
            if (saves.size() > 1) sub = "<  " + sub + "  >";
            if (save.valid) {
                sub += "   \xC2\xB7   " + thousands(save.gold) + " Gold   \xC2\xB7   " +
                       std::to_string(save.classes_played) + " / 16 Classes   \xC2\xB7   Best Lv. " +
                       std::to_string(std::max(save.highest_level, 1));
            } else {
                sub += "   \xC2\xB7   New Save (no level data yet)";
            }
        } else {
            sub = "No saved game yet   \xC2\xB7   Start a New Game to record hero progress";
        }
        const ImVec2 se = ui::text_size(sub.c_str(), ui::Font::Semibold, ui::size::kBody);
        const ImVec2 sub_pos(std::round(cx - std::min(se.x, head.GetWidth()) * 0.5f), y);
        L::text(list, "header", "save_summary", sub_pos, sub, ui::Font::Semibold, ui::size::kBody,
                saves.empty() ? c.tertiary : c.secondary, head.GetWidth());
        if (saves.size() > 1 && ImGui::IsMouseHoveringRect(sub_pos, ImVec2(sub_pos.x + se.x, sub_pos.y + se.y)) && ImGui::IsMouseClicked(0)) {
            cycle_save(1);
        }
        y += se.y + std::round(12 * s);

        // Segmented category filter bar: All | Heroes | Alter Egos | Secret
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
                list->AddRectFilledMultiColor(r.Min, r.Max, ui::fade(c.accent, 0.34f), ui::fade(c.accent, 0.34f),
                                              ui::fade(c.accent, 0.14f), ui::fade(c.accent, 0.14f));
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

    // ---- Filtered character list & carousel geometry.
    const auto shown = filtered_roster(tab_);
    const int count = int(shown.size());
    selected_ = count > 0 ? std::clamp(selected_, 0, count - 1) : 0;

    // Pump async tall portrait loader, prioritizing the currently focused hero.
    pump_portraits(count > 0 ? shown[size_t(selected_)]->slot : 0);

    const float body_h = std::max(160.0f, body.GetHeight());
    const float track_reserve = std::round(24 * s);
    const float top_pad = std::round(12 * s);
    const float card_h = std::max(220.0f * s, body_h - top_pad - track_reserve);
    const float card_w = std::round(std::clamp(card_h * 0.44f, 210.0f * s, 320.0f * s));
    const float gap = std::round(22 * s);
    step_px_ = card_w + gap;
    max_scroll_ = count > 1 ? float(count - 1) * step_px_ : 0.0f;

    // ---- Smooth left analog stick scrolling!
    constexpr float kDeadzone = 0.20f;
    if (std::fabs(stick_x_) > kDeadzone && count > 1) {
        const float mag = (std::fabs(stick_x_) - kDeadzone) / (1.0f - kDeadzone);
        // Quadratic curve: gentle push for slow browsing, full push for swift gliding across all 42 heroes.
        const float speed = step_px_ * (1.8f + 7.2f * mag * mag);
        const float dir = stick_x_ > 0.0f ? 1.0f : -1.0f;
        snap_to_selected_ = false;
        stick_active_ = true;
        target_ = std::clamp(target_ + dir * speed * dt, 0.0f, max_scroll_);
        scroll_ += (target_ - scroll_) * std::min(1.0f, dt * 18.0f);
        const int nearest = std::clamp(int(std::round(scroll_ / step_px_)), 0, count - 1);
        if (nearest != selected_) {
            selected_ = nearest;
            play(UiSound::Move);
        }
    } else {
        if (stick_active_) {
            // Stick returned to center: gently settle onto the nearest card.
            stick_active_ = false;
            selected_ = count > 0 ? std::clamp(int(std::round(target_ / step_px_)), 0, count - 1) : 0;
            snap_to_selected_ = true;
        }
        if (snap_to_selected_) target_ = float(selected_) * step_px_;
        target_ = std::clamp(target_, 0.0f, max_scroll_);
        scroll_ += (target_ - scroll_) * std::min(1.0f, dt * 12.0f);
        if (std::fabs(target_ - scroll_) < 0.35f) scroll_ = target_;
    }

    // ---- Draw tall hero cards centered around `cx`.
    const float card_top = std::round(body.Min.y + top_pad);
    const ImRect clip_rect(ImVec2(body.Min.x, body.Min.y), ImVec2(body.Max.x, body.Max.y - track_reserve + std::round(4 * s)));
    list->PushClipRect(clip_rect.Min, clip_rect.Max, true);

    const auto &cache = portrait_cache();
    const double now = ImGui::GetTime();
    const float focus_pulse = 0.85f + 0.15f * float(std::sin(now * 2.8));

    for (int i = 0; i < count; ++i) {
        const float card_cx = cx + float(i) * step_px_ - scroll_;
        const float dist_cards = std::fabs(card_cx - cx) / std::max(1.0f, step_px_);
        if (card_cx + card_w * 0.55f < body.Min.x || card_cx - card_w * 0.55f > body.Max.x) continue;

        const RosterEntry &entry = *shown[size_t(i)];
        const R::ClassInfo &ci = R::class_info(entry.class_id);
        const ClassProgress &cp = save.classes[size_t(entry.class_id)];
        const bool played = save.valid && (cp.level > 0 || cp.xp > 0 || cp.plays > 0);
        const int shown_level = played ? std::max(cp.level, 1) : 1;
        const bool focused = (i == selected_);
        const float focus_k = std::clamp(1.0f - dist_cards * 0.75f, 0.0f, 1.0f);

        // Focused card rises slightly and gets a subtle scale boost for a rich showcase feel.
        const float lift = std::round(focus_k * 8.0f * s);
        const float grow = std::round(focus_k * 6.0f * s);
        const ImVec2 a(std::round(card_cx - card_w * 0.5f - grow * 0.5f), card_top - lift);
        const ImVec2 b(std::round(card_cx + card_w * 0.5f + grow * 0.5f), card_top + card_h - lift * 0.35f);
        const float cw = b.x - a.x, ch = b.y - a.y;
        const float rounding = std::round(8 * s);
        const ImU32 class_col = rgb_col(ci.colour, 1.0f);

        // Warm outer halo behind the focused card.
        if (focus_k > 0.05f) {
            const float pad_g = std::round(6 * s);
            list->AddRectFilled(ImVec2(a.x - pad_g, a.y - pad_g), ImVec2(b.x + pad_g, b.y + pad_g),
                                ui::fade(c.accent, 0.14f * focus_k * focus_pulse), rounding + pad_g);
        }

        // Carved stone card panel.
        theme::stone_panel(list, a, b, rounding, focused, focused ? 0.98f : 0.90f);

        // ---- Portrait region (top ~62% of the card).
        const float pad_in = std::round(10 * s);
        const float info_h = std::round(std::clamp(ch * 0.36f, 156.0f * s, 214.0f * s));
        const ImVec2 pa(a.x + pad_in, a.y + pad_in);
        const ImVec2 pb(b.x - pad_in, b.y - info_h);
        const float pw = pb.x - pa.x, ph = pb.y - pa.y;
        const float pr = std::round(5 * s);

        // Dark recessed portrait well with subtle class-colour atmospheric glow.
        list->AddRectFilled(pa, pb, IM_COL32(10, 8, 12, 255), pr);
        list->AddRectFilledMultiColor(pa, pb, rgb_col(ci.colour, 0.14f), rgb_col(ci.colour, 0.14f),
                                      IM_COL32(8, 6, 10, 220), IM_COL32(8, 6, 10, 220));

        // Resolve portrait texture (code characters fall back to their base class portrait if HD pack is off).
        int tex_slot = entry.slot;
        const PortraitSlot *ps = &cache.slots[size_t(tex_slot)];
        if (ps->fallback_base && entry.category == Category::Secret) {
            tex_slot = entry.class_id;
            ps = &cache.slots[size_t(tex_slot)];
        }
        if (ps->ready && ps->tex && ps->tex->GetTexID() != ImTextureID_Invalid) {
            const float fade_in = std::clamp(float((now - ps->loaded_at) / 0.22), 0.0f, 1.0f);
            // Aspect-fill crop keeping the hero's head near the top (bias_y = 0.12).
            const float src_aspect = float(kPortW) / float(kPortH);
            const float dst_aspect = pw / std::max(1.0f, ph);
            ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
            if (dst_aspect > src_aspect) {
                const float keep_v = src_aspect / dst_aspect;
                const float spare = 1.0f - keep_v;
                uv0.y = spare * 0.12f;
                uv1.y = uv0.y + keep_v;
            } else {
                const float keep_u = dst_aspect / src_aspect;
                const float spare = 1.0f - keep_u;
                uv0.x = spare * 0.5f;
                uv1.x = 1.0f - spare * 0.5f;
            }
            const float dim = focused ? 1.0f : 0.84f;
            const int tint_v = int(255.0f * dim);
            list->AddImageRounded(ps->tex->GetTexRef(), pa, pb, uv0, uv1,
                                  IM_COL32(tint_v, tint_v, tint_v, int(255.0f * fade_in)), pr);
        } else {
            // Classy placeholder while decoding in the background.
            const ImVec2 pc((pa.x + pb.x) * 0.5f, (pa.y + pb.y) * 0.5f);
            theme::gem(list, pc, std::round(14 * s), rgb_col(ci.colour, 0.35f));
        }

        // Soft bottom vignette over the portrait so the transition into the score/XP card is seamless.
        list->AddRectFilledMultiColor(ImVec2(pa.x, pb.y - ph * 0.26f), pb,
                                      IM_COL32(14, 10, 12, 0), IM_COL32(14, 10, 12, 0),
                                      IM_COL32(14, 10, 12, 235), IM_COL32(14, 10, 12, 235));
        list->AddRect(pa, pb, focused ? ui::fade(c.accent, 0.65f) : IM_COL32(82, 68, 56, 170), pr, std::max(1.0f, s));

        // Top-left category badge for Alter Egos and Secret Code Characters.
        if (entry.category != Category::Base) {
            const char *tag = entry.category == Category::AlterEgo ? "ALTER EGO" : "SECRET";
            const ImU32 tag_col = entry.category == Category::AlterEgo ? IM_COL32(218, 152, 255, 255) : IM_COL32(248, 200, 92, 255);
            const float tpx = std::round(11 * s);
            const ImVec2 te = ui::text_size(tag, ui::Font::Semibold, tpx);
            const ImVec2 ta(pa.x + std::round(7 * s), pa.y + std::round(7 * s));
            const ImVec2 tb(ta.x + te.x + std::round(12 * s), ta.y + te.y + std::round(6 * s));
            list->AddRectFilled(ta, tb, IM_COL32(10, 7, 12, 210), std::round(4 * s));
            list->AddRect(ta, tb, with_alpha(tag_col, 0.65f), std::round(4 * s), std::max(1.0f, s));
            L::text(list, "body", "tag:" + std::to_string(i), ImVec2(ta.x + std::round(6 * s), ta.y + std::round(3 * s)),
                    tag, ui::Font::Semibold, tpx, tag_col, te.x + 2);
        }

        // Top-right Level badge over the portrait.
        {
            const std::string lv_str = (played && shown_level >= 99) ? "MAX" : ("LV " + std::to_string(shown_level));
            const float lpx = std::round(12 * s);
            const ImVec2 le = ui::text_size(lv_str.c_str(), ui::Font::Semibold, lpx);
            const float bw = le.x + std::round(14 * s), bh = le.y + std::round(6 * s);
            const ImVec2 lb(pb.x - std::round(7 * s), pa.y + std::round(7 * s) + bh);
            const ImVec2 la(lb.x - bw, pa.y + std::round(7 * s));
            list->AddRectFilled(la, lb, played ? IM_COL32(22, 16, 12, 225) : IM_COL32(12, 10, 12, 195), std::round(4 * s));
            list->AddRect(la, lb, played ? c.accent : IM_COL32(100, 90, 82, 160), std::round(4 * s), std::max(1.0f, s));
            L::text(list, "body", "lvbadge:" + std::to_string(i), ImVec2(la.x + std::round(7 * s), la.y + std::round(3 * s)),
                    lv_str, ui::Font::Semibold, lpx, played ? c.accent : c.tertiary, le.x + 2);
        }

        // ---- Score / Experience Card underneath the portrait.
        const float ix = a.x + std::round(14 * s);
        const float iw = cw - std::round(28 * s);
        float iy = pb.y + std::round(10 * s);

        // Character name in FONT32 title lettering (gold gradient when focused).
        const float name_px = std::round(22 * s);
        ImFont *tfont = theme::title_font();
        ImVec2 ne = tfont->CalcTextSizeA(name_px, FLT_MAX, 0, entry.name);
        const float draw_name_w = std::min(ne.x, iw);
        const ImVec2 nat(std::round(card_cx - draw_name_w * 0.5f), iy);
        const int vtx_first = list->VtxBuffer.Size;
        L::title(list, "body", "name:" + std::to_string(i), nat, entry.name, name_px,
                 focused ? IM_COL32_WHITE : IM_COL32(232, 220, 198, 255), iw);
        if (focused) {
            const int vtx_n = list->VtxBuffer.Size - vtx_first;
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, vtx_first + vtx_n / 2, list->VtxBuffer.Size,
                                                          ImVec2(0, nat.y + ne.y * 0.2f), ImVec2(0, nat.y + ne.y * 0.95f),
                                                          IM_COL32(255, 238, 190, 255), IM_COL32(226, 160, 62, 255));
        }
        iy += std::min(ne.y, name_px * 1.15f) + std::round(3 * s);

        // Subtitle: focus + class / alter ego / secret code.
        std::string sub_line;
        if (entry.category == Category::Base) {
            sub_line = std::string(focus_name(ci.focus)) + "  \xC2\xB7  Base Hero";
        } else if (entry.category == Category::AlterEgo) {
            sub_line = std::string(focus_name(ci.focus)) + "  \xC2\xB7  " + R::class_info(entry.class_id - 8).name + " Twin";
        } else {
            sub_line = std::string(entry.code) + "  \xC2\xB7  " + ci.name;
        }
        const float sub_px = ui::size::kDetail;
        const ImVec2 sue = ui::text_size(sub_line.c_str(), ui::Font::Regular, sub_px);
        L::text(list, "body", "sub:" + std::to_string(i),
                ImVec2(std::round(card_cx - std::min(sue.x, iw) * 0.5f), iy),
                sub_line, ui::Font::Regular, sub_px, c.secondary, iw);
        iy += sue.y + std::round(8 * s);

        // Thin gold rule separating identity from XP/stats.
        theme::rule(list, ix, ix + iw, iy, focused ? ui::fade(c.accent, 0.72f) : ui::fade(c.separator, 0.75f));
        iy += std::round(10 * s);

        // Score / Experience + Level row.
        const std::string lv_label = played ? ("Level " + std::to_string(shown_level)) : "Level 1";
        const std::string xp_label = thousands(cp.xp) + " XP";
        const float stat_px = ui::size::kBody;
        const ImVec2 lve = ui::text_size(lv_label.c_str(), ui::Font::Semibold, stat_px);
        const ImVec2 xpe = ui::text_size(xp_label.c_str(), ui::Font::Semibold, stat_px);
        L::text(list, "body", "lv:" + std::to_string(i), ImVec2(ix, iy), lv_label,
                ui::Font::Semibold, stat_px, played ? c.text : c.tertiary, iw * 0.45f);
        L::text(list, "body", "xp:" + std::to_string(i), ImVec2(ix + iw - std::min(xpe.x, iw * 0.55f), iy), xp_label,
                ui::Font::Semibold, stat_px, played ? c.accent : c.tertiary, iw * 0.55f);
        iy += std::max(lve.y, xpe.y) + std::round(6 * s);

        // XP progress bar toward next level.
        const float bar_h = std::round(6 * s);
        const ImVec2 ba(ix, iy), bb(ix + iw, iy + bar_h);
        list->AddRectFilled(ba, bb, IM_COL32(28, 21, 20, 255), bar_h * 0.5f);
        list->AddRect(ba, bb, IM_COL32(84, 66, 48, 190), bar_h * 0.5f, 1.0f);
        float xp_frac = 0.0f;
        if (played) {
            if (shown_level >= 99) {
                xp_frac = 1.0f;
            } else {
                const int32_t cur_floor = level_xp(shown_level);
                const int32_t next_floor = level_xp(shown_level + 1);
                if (next_floor > cur_floor)
                    xp_frac = std::clamp(float(cp.xp - cur_floor) / float(next_floor - cur_floor), 0.0f, 1.0f);
            }
        }
        if (xp_frac > 0.0f) {
            const float fill_w = std::max(bar_h, iw * xp_frac);
            list->AddRectFilledMultiColor(ba, ImVec2(ba.x + fill_w, bb.y),
                                          IM_COL32(176, 110, 40, 255), IM_COL32(252, 208, 98, 255),
                                          IM_COL32(252, 208, 98, 255), IM_COL32(176, 110, 40, 255));
        }
        iy = bb.y + std::round(10 * s);

        // Bottom strip: 4 compact stat columns (STR / ARM / MAG / SPD) if played, else a quiet unplayed note.
        if (played) {
            static constexpr const char *kStatAbbr[4] = {"STR", "ARM", "MAG", "SPD"};
            const float col_w = iw * 0.25f;
            const float lbl_px = std::round(10.5f * s);
            const float val_px = std::round(13.0f * s);
            for (int k = 0; k < 4; ++k) {
                const float x0 = ix + float(k) * col_w;
                const float xmid = x0 + col_w * 0.5f;
                const ImVec2 ke = ui::text_size(kStatAbbr[k], ui::Font::Regular, lbl_px);
                L::text(list, "body", "sk:" + std::to_string(i) + ":" + std::to_string(k),
                        ImVec2(std::round(xmid - ke.x * 0.5f), iy), kStatAbbr[k],
                        ui::Font::Regular, lbl_px, c.tertiary, col_w);
                const std::string vs = std::to_string(cp.stats[size_t(k)]);
                const ImVec2 ve = ui::text_size(vs.c_str(), ui::Font::Semibold, val_px);
                L::text(list, "body", "sv:" + std::to_string(i) + ":" + std::to_string(k),
                        ImVec2(std::round(xmid - ve.x * 0.5f), iy + ke.y + std::round(1 * s)), vs,
                        ui::Font::Semibold, val_px, k == ci.focus ? c.accent : c.text, col_w);
            }
        } else {
            const char *note = save.valid ? "Not yet played in this save" : "No save data yet";
            const ImVec2 nte = ui::text_size(note, ui::Font::Regular, ui::size::kDetail);
            L::text(list, "body", "unplayed:" + std::to_string(i),
                    ImVec2(std::round(card_cx - std::min(nte.x, iw) * 0.5f), iy + std::round(4 * s)),
                    note, ui::Font::Regular, ui::size::kDetail, c.tertiary, iw);
        }

        // Focused card border + gold filigree corners.
        if (focused) {
            list->AddRect(a, b, ui::fade(c.accent, 0.88f * focus_pulse), rounding, std::max(1.5f, 1.8f * s));
            const float fl = std::round(14 * s);
            const ImU32 fc = ui::fade(c.accent, 0.92f);
            theme::filigree(list, ImVec2(a.x + 2, a.y + 2), ImVec2(1, 1), fl, fc);
            theme::filigree(list, ImVec2(b.x - 2, a.y + 2), ImVec2(-1, 1), fl, fc);
            theme::filigree(list, ImVec2(a.x + 2, b.y - 2), ImVec2(1, -1), fl, fc);
            theme::filigree(list, ImVec2(b.x - 2, b.y - 2), ImVec2(-1, -1), fl, fc);
        } else {
            list->AddRect(a, b, with_alpha(class_col, 0.28f), rounding, std::max(1.0f, s));
        }

        // Clicking any card smoothly centers it into focus.
        if (ImGui::IsMouseHoveringRect(a, b) && ImGui::IsMouseClicked(0)) {
            if (selected_ != i) {
                selected_ = i;
                snap_to_selected_ = true;
                play(UiSound::Move);
            }
        }
    }
    list->PopClipRect();

    // ---- Soft side fades at left & right edges of the carousel.
    const float fade_w = std::round(std::min(72.0f * s, body.GetWidth() * 0.08f));
    if (scroll_ > 1.0f) {
        list->AddRectFilledMultiColor(clip_rect.Min, ImVec2(clip_rect.Min.x + fade_w, clip_rect.Max.y),
                                      IM_COL32(7, 5, 6, 230), IM_COL32(7, 5, 6, 0),
                                      IM_COL32(7, 5, 6, 0), IM_COL32(7, 5, 6, 230));
    }
    if (max_scroll_ - scroll_ > 1.0f) {
        list->AddRectFilledMultiColor(ImVec2(clip_rect.Max.x - fade_w, clip_rect.Min.y), clip_rect.Max,
                                      IM_COL32(7, 5, 6, 0), IM_COL32(7, 5, 6, 230),
                                      IM_COL32(7, 5, 6, 230), IM_COL32(7, 5, 6, 0));
    }

    // ---- Horizontal scroll track & counter under the carousel.
    if (count > 0) {
        const float ty = body.Max.y - std::round(12 * s);
        const float track_w = std::min(body.GetWidth() * 0.45f, std::round(420 * s));
        const float track_h = std::round(4 * s);
        const ImVec2 ta(std::round(cx - track_w * 0.5f), ty), tb(ta.x + track_w, ty + track_h);
        list->AddRectFilled(ta, tb, IM_COL32(34, 26, 24, 220), track_h * 0.5f);
        if (max_scroll_ > 0.0f) {
            const float thumb_w = std::max(std::round(36 * s), track_w / float(count) * 2.5f);
            const float frac = std::clamp(scroll_ / max_scroll_, 0.0f, 1.0f);
            const float tx0 = ta.x + (track_w - thumb_w) * frac;
            list->AddRectFilled(ImVec2(tx0, ta.y), ImVec2(tx0 + thumb_w, tb.y), c.accent, track_h * 0.5f);
        }
        const std::string counter = std::to_string(selected_ + 1) + " / " + std::to_string(count);
        const ImVec2 ce = ui::text_size(counter.c_str(), ui::Font::Semibold, ui::size::kDetail);
        L::text(list, "body", "counter", ImVec2(tb.x + std::round(12 * s), ty + track_h * 0.5f - ce.y * 0.5f),
                counter, ui::Font::Semibold, ui::size::kDetail, c.secondary, ce.x + 2);
    }

    // ---- Footer: centered prompts for the active input device.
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
    if (saves.size() > 1) {
        prompts.insert(prompts.begin(), {theme::Prompt::Alternate, -1, "Up", "Down", "Switch Save"});
    }
    const float ph = std::round(24 * s);
    const float used = L::prompts(nullptr, ImVec2(), ph, foot.GetWidth(), prompts, dev);
    L::prompts(list, ImVec2(std::round(cx - used * 0.5f), foot.Min.y + std::round((foot.GetHeight() - ph) * 0.5f)),
               ph, foot.GetWidth(), prompts, dev);
    L::end();
}

}  // namespace gdl
