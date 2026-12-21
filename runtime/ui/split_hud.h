#pragma once
// Split-screen HUD (experimental, branch `splitscreen`; runtime/splitscreen.h): one minimal strip at the bottom of each
// player's pane, drawn with the host's real fonts over a light black underlay. It carries what the arcade's bottom HUD
// plate shows for that player (hero and level, health, gold, keys, potions, runes, the turbo gauge, the status
// captions of a defeated / leaving player). The arcade's pickup cards (GOLD, KEY, FOOD, MAGIC, SPECIAL ITEMS) are not
// shown at all with this HUD (user, 2026-12-10): the strip's own numbers change instead. The level name, free play and the join prompt for empty slots sit
// in one small box in the last pane. The arcade's own HUD plates and cards are left out of split frames by the scene
// source (split_pane_frame), so nothing is shown twice.
//
// Threads: publish() on the simulation thread (guest RAM, every host poll); wanted() / draw() on the UI thread.
// Header-only.
#include "hero_roster.h"
#include "bestiary/enemy_roster.h"
#include "imgui.h"
#include "menu_theme.h"
#include "scene_render/split_layout.h"
#include "scene_render/split_signal.h"
#include "ui.h"
#include "ui_gdl.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

namespace gdl::split_hud {

struct Player {
    bool present = false;            // has a pane (in the split mask)
    int state = 0;                   // record +0xC8: 1 playing, 10 dying, 11 / 4 continue offer, 6 at the exit, ...
    int cls = 0, level = 1, health = 0, gold = 0, keys = 0, potions = 0, runes = 0, continue_seconds = 0;
    float rage = 0.0f;               // 0..100: +0x760, the arcade gauge's eased value of +0x75C
    bool quest = false;              // +0x7C4: the quest item / exit taken (the arcade's QUEST_ICON)
    bool it = false;                 // G_IT_PLAYER 0x8021CD14: the enemies go for this player (the arcade's "IT")
    bool played = false;             // has played (state 1) since joining: state 4 is then a defeat, else still joining
    // timed power-ups (the record's ten slots at +0x108, src/game/player_powers.c): detail::IconId, seconds left (< 0:
    // untimed), left / the most seen since it began, charges (hammer, super shot; -1 none)
    struct Power { int icon = 0; float left = 0.0f, fraction = 1.0f; int charges = -1; };
    std::array<Power, 6> powers{}; int npowers = 0;
};
struct Snapshot {
    bool split = false;
    bool shared = false;             // split screen is on but this stretch is one shared view (boss, intro, one player)
    bool minimal = false;            // the Minimal HUD of the standard game (not split screen)
    uint32_t mask = 0, in_game = 0;
    bool free_play = false;
    std::string level;
    std::array<Player, 4> players{};
};

namespace detail {
inline std::mutex g_mutex;
inline Snapshot g_snap;
inline std::array<std::array<float, 10>, 4> g_power_total{};      // publish(): per player and slot, the most seconds seen
inline std::array<std::array<uint32_t, 10>, 4> g_power_key{};     // publish(): kind and flags of that slot when it began
inline std::array<bool, 4> g_played{};   // publish(): per player, played since the in-game bit was last set
inline uint32_t rd32(const uint8_t* ram, size_t size, uint32_t a) {
    const uint32_t p = a & 0x1FFFFFFFu; uint32_t v = 0;
    if (size_t(p) + 4 <= size) std::memcpy(&v, ram + p, 4);
    return v;
}
inline float rdf(const uint8_t* ram, size_t size, uint32_t a) { const uint32_t v = rd32(ram, size, a); float f; std::memcpy(&f, &v, 4); return f; }
inline ImU32 alpha(ImU32 c, float a) {
    const float k = std::clamp(a, 0.0f, 1.0f);
    return (c & ~IM_COL32_A_MASK) | (ImU32(float((c >> IM_COL32_A_SHIFT) & 0xFF) * k + 0.5f) << IM_COL32_A_SHIFT);
}
// The arcade's player colours: yellow, blue, red, green.
constexpr ImU32 kHero[4] = {IM_COL32(246, 206, 70, 255), IM_COL32(92, 140, 236, 255), IM_COL32(228, 72, 58, 255), IM_COL32(86, 190, 100, 255)};
// UI thread: what draw() remembers between frames (change feedback, idle dimming, fades).
struct Track {
    bool init = false;
    int gold = 0, keys = 0, potions = 0, runes = 0, delta = 0;   // delta: the health change shown beside HEALTH
    bool quest = false, full = false;
    float health_ref = 0.0f, gold_shown = 0.0f;
    uint64_t t_health = 0, t_gold = 0, t_keys = 0, t_potions = 0, t_runes = 0, active = 0;
    // the strip itself: how far it is shown (0..1: a player joins, leaves, or is hidden while a level opens or closes),
    // where its left edge is drawn in the shared row (eased, so the row re-centres smoothly) and what it showed last
    float vis = 0.0f, x_shown = 0.0f;
    bool placed = false;
    Player last;
};
inline bool g_split_prev = false;
inline std::array<Track, 4> g_track{};
inline Snapshot g_last;                           // the last live snapshot: what the fade out draws
inline bool g_was_on = false;
inline uint64_t g_prev_now = 0, g_on_since = 0, g_off_since = 0;
inline float g_vis = 0.0f;
inline std::atomic<uint64_t> g_out_until{0};      // steady_ms(): the fade out still wants frames until then
constexpr uint64_t kFadeIn = 260, kFadeOut = 220, kIdleAfter = 4000, kIdleFade = 700;
constexpr float kIdleAlpha = 0.78f;
inline ImU32 mix(ImU32 a, ImU32 b, float k) {
    k = std::clamp(k, 0.0f, 1.0f);
    ImU32 out = 0;
    for (int sh = 0; sh < 32; sh += 8) out |= ImU32(float((a >> sh) & 0xFF) * (1.0f - k) + float((b >> sh) & 0xFF) * k + 0.5f) << sh;
    return out;
}
// Everything drawn since vertex v0, with its alpha scaled (a strip fading or dimmed as a whole).
inline void fade(ImDrawList* list, int v0, float a) {
    if (a >= 0.999f) return;
    for (int i = std::max(0, v0); i < list->VtxBuffer.Size; ++i) list->VtxBuffer[i].col = alpha(list->VtxBuffer[i].col, a);
}
// Painted icon cells of assets/hud/minimal_items.rgba (tools/textures/hd_minimal_hud_icons.py ICONS order). The drawn
// symbols are the fallback for the first three when the sheet is missing.
enum IconId { IconKey = 1, IconPotion, IconRune, IconGold, IconHeart, IconQuest,
              IconShot3, IconShot5, IconSuperShot, IconHammer, IconReflectShot, IconRapidFire, IconElemShot,
              IconInvuln, IconInvulnGold, IconReflectShield, IconFireShield, IconLightShield, IconHalo,
              IconSpeed, IconMagic, IconLevitate, IconXray, IconInvis, IconStopTime, IconFireBreath, IconAcidBreath,
              IconElecBreath, IconPhoenix, IconGrowth, IconBossHorns, IconBossMask, IconBossGauntR, IconBossGauntL };
// A power-up slot's kind (5..9) and flags (+0xC) as its icon; 0: not shown (instant rage, unknown bits). Flag meanings:
// src/game/player_powers.c, missiles.c, item_effects.c; reflect shot 0x200000 / rapid fire 0x20000000 by the shop's
// prices (CS_SHOP_PRICES items 2 and 11: 450 and 1400 gold).
inline int power_icon(uint32_t kind, uint32_t f) {
    switch (kind) {
    case 5:
        if (f & 0x10000000u) return IconHammer;
        if (f & 0x100000u) return IconSuperShot;
        if (f & 0x400000u) return IconShot5;
        if (f & 0x80000u) return IconShot3;
        if (f & 0x20000000u) return IconRapidFire;
        if (f & 0x200000u) return IconReflectShot;
        return (f & 0xFu) ? IconElemShot : 0;
    case 6:
        if (f & 0x100000u) return IconInvulnGold;
        if (f & 0x10000u) return IconInvuln;
        if (f & 0x20000u) return IconReflectShield;
        if (f & 0x200000u) return IconFireShield;
        if (f & 0x400000u) return IconLightShield;
        return (f & 0x80000u) ? IconHalo : 0;
    case 7: return IconSpeed;
    case 8: return IconMagic;
    case 9: {
        static constexpr int bits[16] = {IconLevitate, IconXray, IconInvis, IconStopTime, IconFireBreath, IconAcidBreath,
                                         IconElecBreath, IconPhoenix, IconGrowth, 0, 0, 0,
                                         IconBossHorns, IconBossMask, IconBossGauntR, IconBossGauntL};
        for (int b = 0; b < 16; ++b) if ((f >> b & 1u) && bits[b]) return bits[b];
        return 0;
    }
    default: return 0;
    }
}
inline void icon(ImDrawList* l, int kind, ImVec2 at, float w, float h, ImU32 c) {
    const ImU32 a = c & IM_COL32_A_MASK;
    const auto sheet = menu_theme::image(menu_theme::Art::HudItems);
    const int cells = sheet.valid ? int(sheet.width / 80.0f + 0.5f) : 0;
    if (sheet.valid && kind >= 1 && kind <= cells) {
        const ImVec2 uv0(float(kind - 1) / float(cells), 0.0f), uv1(float(kind) / float(cells), 1.0f);
        const float shadow = h * 0.06f;
        menu_theme::draw_image(l, sheet, ImVec2(at.x + shadow, at.y + shadow),
                               ImVec2(at.x + w + shadow, at.y + h + shadow), a, uv0, uv1);
        menu_theme::draw_image(l, sheet, at, ImVec2(at.x + w, at.y + h),
                               (IM_COL32_WHITE & ~IM_COL32_A_MASK) | a, uv0, uv1);
        return;
    }
    if (kind < IconKey || kind > IconRune) return;
    const float t = std::max(1.5f, h * 0.12f);
    const auto pass = [&](float o, ImU32 col) {
        const float x = at.x + o, y = at.y + o, cx = x + w * 0.5f;
        if (kind == 1) {          // key: the bow on top, the shaft, two bits
            const float r = w * 0.36f;
            l->AddCircle(ImVec2(cx, y + r + t * 0.5f), r, col, 20, t);
            l->AddLine(ImVec2(cx, y + 2.0f * r + t * 0.5f), ImVec2(cx, y + h), col, t);
            l->AddLine(ImVec2(cx, y + h - t * 0.5f), ImVec2(cx + w * 0.36f, y + h - t * 0.5f), col, t);
            l->AddLine(ImVec2(cx, y + h * 0.72f), ImVec2(cx + w * 0.27f, y + h * 0.72f), col, t);
        } else if (kind == 2) {   // potion: stopper, neck, round flask
            const float r = w * 0.47f;
            l->AddRectFilled(ImVec2(cx - w * 0.25f, y), ImVec2(cx + w * 0.25f, y + h * 0.13f), col, t * 0.3f);
            l->AddRectFilled(ImVec2(cx - w * 0.14f, y + h * 0.13f), ImVec2(cx + w * 0.14f, y + h - r * 1.6f), col);
            l->AddCircleFilled(ImVec2(cx, y + h - r), r, col, 24);
        } else {                  // rune stone: a tall six-sided stone
            const ImVec2 pts[6] = {ImVec2(cx, y), ImVec2(x + w, y + h * 0.25f), ImVec2(x + w, y + h * 0.75f),
                                   ImVec2(cx, y + h), ImVec2(x, y + h * 0.75f), ImVec2(x, y + h * 0.25f)};
            l->AddConvexPolyFilled(pts, 6, col);
        }
    };
    pass(h * 0.07f, a);   // shadow (black at the icon's alpha)
    pass(0.0f, c);
    const float cx = at.x + w * 0.5f;
    const ImU32 cut = IM_COL32(28, 20, 44, 0) | a;
    if (kind == 2) l->AddCircleFilled(ImVec2(cx - w * 0.17f, at.y + h - w * 0.6f), w * 0.1f, IM_COL32(255, 255, 255, 0) | a, 10);   // glass glint
    if (kind == 3) {              // the mark cut into the stone
        l->AddLine(ImVec2(cx, at.y + h * 0.27f), ImVec2(cx, at.y + h * 0.73f), cut, t * 0.8f);
        l->AddLine(ImVec2(cx, at.y + h * 0.42f), ImVec2(cx + w * 0.24f, at.y + h * 0.3f), cut, t * 0.8f);
        l->AddLine(ImVec2(cx, at.y + h * 0.58f), ImVec2(cx + w * 0.24f, at.y + h * 0.46f), cut, t * 0.8f);
    }
}
inline std::string thousands(int v) {
    char b[32]; std::snprintf(b, sizeof b, "%d", v);
    std::string s(b), out;
    const size_t start = s[0] == '-' ? 1 : 0;
    for (size_t i = 0; i < s.size(); ++i) {
        out += s[i];
        const size_t left = s.size() - 1 - i;
        if (i >= start && left && left % 3 == 0) out += ',';
    }
    return out;
}
}  // namespace detail

// Simulation thread: the guest state this HUD shows. free_play: console::free_play().
inline void publish(const uint8_t* ram, size_t size, bool free_play) {
    using detail::rd32; using detail::rdf;
    Snapshot s;
    const uint32_t state = rd32(ram, size, 0x8021CC00u) & 0xFFFFu;
    const bool header = rd32(ram, size, 0x8000E000u) == 0x314C5053u;
    const bool fresh = rd32(ram, size, 0x8021CC18u) - rd32(ram, size, 0x8000E014u) <= 2u &&
                       !rd32(ram, size, 0x8021CC4Cu) && !rd32(ram, size, 0x80157168u);   // shared movie or boss camera
    // online: this PC's own seats only (split_signal.h view_mask)
    if (header && fresh && state == 0x400Fu) s.mask = rd32(ram, size, 0x8000E008u) & gdl::scene_render::split::view_mask();
    s.split = __builtin_popcount(s.mask) >= 2;
    s.in_game = rd32(ram, size, 0x8021CC44u) & 0xFu;
    // shared stretches of a split-screen game (header +0x10): the same strips, side by side along the bottom
    // (online with one own seat the picture is a standard one: the Minimal HUD below if the player chose it)
    s.shared = !s.split && !gdl::scene_render::split::own_view() && header && rd32(ram, size, 0x8000E010u) == 1u && state == 0x400Fu && s.in_game != 0;
    // Minimal HUD (option minimal_hud) in the standard game: the same strips, one centred row for the players in the game
    if (!s.split && !s.shared && gdl::scene_render::split::g_minimal_hud.load(std::memory_order_relaxed) && state == 0x400Fu && s.in_game != 0)
        s.shared = s.minimal = true;
    s.free_play = free_play;
    for (int p = 0; p < 4; ++p) {   // a fresh join passes state 4 too (the arcade's credit count-down before the hero)
        bool& played = detail::g_played[size_t(p)];
        if (!(s.in_game >> p & 1u)) played = false;
        else if (rd32(ram, size, 0x8021E3F0u + 0x964u * uint32_t(p) + 0xC8) == 1u) played = true;
        s.players[size_t(p)].played = played;
    }
    if (s.split || s.shared) {
        for (int p = 0; p < 4; ++p) {
            Player& pl = s.players[size_t(p)];
            const uint32_t r = 0x8021E3F0u + 0x964u * uint32_t(p);
            pl.present = ((s.split ? s.mask : s.in_game) >> p) & 1u;
            pl.state = int(rd32(ram, size, r + 0xC8));
            pl.cls = int(rd32(ram, size, r + 0x08));
            { const float hp = rdf(ram, size, r + 0x758); pl.health = std::isfinite(hp) ? int(std::clamp(hp, 0.0f, 9999.0f)) : 0; }   // guest garbage (NaN) must not reach int()
            pl.rage = std::clamp(rdf(ram, size, r + 0x760), 0.0f, 100.0f);
            pl.quest = rd32(ram, size, r + 0x7C4) != 0;
            pl.it = int32_t(rd32(ram, size, 0x8021CD14u)) == p;
            pl.level = int(rd32(ram, size, r + 0x7A0));
            pl.gold = int(rd32(ram, size, r + 0x7B0));
            pl.keys = int(rd32(ram, size, r + 0x774));
            pl.potions = int(rd32(ram, size, r + 0x778));
            pl.runes = __builtin_popcount(rd32(ram, size, r + 0x7B8) & 0x1FFFu);
            pl.continue_seconds = int(rd32(ram, size, r + 0x94C));
            for (uint32_t k = 0; k < 10; ++k) {   // slot: +0 seconds left (0 free, < 0 untimed), +4 kind, +8 charges, +0xC flags
                const uint32_t b = r + 0x108 + 0x10 * k;
                const float left = rdf(ram, size, b);
                float& total = detail::g_power_total[size_t(p)][k];
                uint32_t& key = detail::g_power_key[size_t(p)][k];
                const uint32_t kind = rd32(ram, size, b + 4), flags = rd32(ram, size, b + 0xC);
                const int id = std::isfinite(left) && left != 0.0f ? detail::power_icon(kind, flags) : 0;
                if (!id) { total = 0.0f; key = 0; continue; }
                const uint32_t now_key = kind << 28 ^ flags;
                if (key != now_key || left > total) { key = now_key; total = left; }
                const float ch = rdf(ram, size, b + 8);
                const bool counted = kind == 5 && (flags & 0x10100000u) && std::isfinite(ch);
                Player::Power pw{id, left, left > 0.0f && total > 0.0f ? std::clamp(left / total, 0.0f, 1.0f) : 1.0f,
                                 counted ? int(std::clamp(ch, 0.0f, 99.0f) + 0.5f) : -1};
                int same = -1;
                for (int j = 0; j < pl.npowers; ++j) if (pl.powers[size_t(j)].icon == id) same = j;
                if (same >= 0) { if (left > pl.powers[size_t(same)].left) pl.powers[size_t(same)] = pw; }
                else if (pl.npowers < int(pl.powers.size())) pl.powers[size_t(pl.npowers++)] = pw;
            }
        }
        // the level's display name: *(0x80154624) + 0x14
        const uint32_t lv = rd32(ram, size, 0x80154624u);
        if (lv >= 0x80000000u && (lv & 0x1FFFFFFFu) + 0x34 <= size) {
            const char* n = reinterpret_cast<const char*>(ram + (lv & 0x1FFFFFFFu) + 0x14);
            size_t len = 0; while (len < 31 && n[len] >= ' ' && n[len] <= '~') ++len;
            s.level.assign(n, len);
        }
    }
    std::lock_guard lock(detail::g_mutex);
    detail::g_snap = std::move(s);
}

// UI thread: a split picture is on screen (the scene source drew one within the last 300 ms) and the guest is split.
inline bool wanted() {
    const uint64_t last = gdl::scene_render::split::g_last_split_ms.load(std::memory_order_relaxed);
    const uint64_t t = gdl::scene_render::split::steady_ms();
    if (t < detail::g_out_until.load(std::memory_order_relaxed)) return true;   // fading out: a few more frames
    if (!last || t > last + 300) return false;
    std::lock_guard lock(detail::g_mutex);
    return detail::g_snap.split || detail::g_snap.shared;
}

// UI thread: the HUD over the window rectangle (pos, size). Returns, for the Minimal HUD only, the players whose
// strip shows HEALTH (bit n = player n+1); health_anchor[n] is then the centre x of that HEALTH column and the
// strip's top y (where the Buy health hint sits, ui/health_hint.h).
inline unsigned draw(ImDrawList* list, ImVec2 pos, ImVec2 size, uint64_t now, std::array<ImVec2, 4>* health_anchor = nullptr) {
    if (!list || size.x <= 0 || size.y <= 0) return 0;
    Snapshot s;
    { std::lock_guard lock(detail::g_mutex); s = detail::g_snap; }
    // Fade in when the HUD comes on (a level starts, a menu closes), fade out over its last picture when it goes.
    const uint64_t before = detail::g_prev_now;
    const bool resumed = !before || now < before || now - before > 500;   // not drawn for a while: nothing carries over
    const float dt = resumed ? 0.0f : float(now - before) / 1000.0f;
    detail::g_prev_now = now;
    const bool on = s.split || s.shared;
    float vis = 1.0f;
    if (on) {
        if (!detail::g_was_on || resumed || s.split != detail::g_split_prev) detail::g_on_since = now;   // split <-> one view: fade in afresh
        detail::g_split_prev = s.split;
        const float k = std::clamp(float(now - detail::g_on_since) / float(detail::kFadeIn), 0.0f, 1.0f);
        vis = 1.0f - (1.0f - k) * (1.0f - k);
        detail::g_last = s; detail::g_was_on = true; detail::g_vis = vis;
        detail::g_out_until.store(gdl::scene_render::split::steady_ms() + detail::kFadeOut + 20, std::memory_order_relaxed);
    } else {
        if (detail::g_was_on) { detail::g_was_on = false; detail::g_off_since = now; }
        if (resumed || !detail::g_off_since || now - detail::g_off_since >= detail::kFadeOut) return 0;
        vis = detail::g_vis * (1.0f - float(now - detail::g_off_since) / float(detail::kFadeOut));
        s = detail::g_last;
    }
    const float opacity = std::clamp(gdl::scene_render::split::g_hud_opacity.load(std::memory_order_relaxed), 0.4f, 1.0f);   // settings hud_opacity
    unsigned anchored = 0;
    // The split picture: the scene's aspect, centred in the window (the presenter's placement when it fills).
    float aspect = gdl::scene_render::split::g_picture_aspect.load(std::memory_order_relaxed);
    if (!(aspect > 0.5f)) aspect = size.x / size.y;
    const float pw = std::min(size.x, size.y * aspect), ph = std::min(size.y, size.x / aspect);
    const ImVec2 pic(pos.x + (size.x - pw) * 0.5f, pos.y + (size.y - ph) * 0.5f);
    // Change feedback (the arcade's pickup cards are not shown): gold counts up, a number that changed swells and
    // flashes, health gained or lost shows as a figure rising off HEALTH. A strip with nothing new for a while dims.
    std::array<Player, 4> view{};   // what each strip shows: the player, or what it last showed while it fades away
    for (int p = 0; p < 4; ++p) {
        detail::Track& t = detail::g_track[size_t(p)];
        const Player& pl = s.players[size_t(p)];
        // state 7: the game hides the player while a level opens or closes (its title paper, the level-end message)
        const bool here = pl.present && pl.state != 7;
        if (here) t.last = pl;
        if (resumed) { t.vis = here ? 1.0f : 0.0f; t.placed = false; }
        else t.vis = std::clamp(t.vis + (here ? dt / 0.30f : -dt / 0.22f), 0.0f, 1.0f);
        view[size_t(p)] = here ? pl : t.last;
        if (!pl.present || pl.state != 1) { t.init = false; t.active = now; continue; }   // prompts and captions stay bright
        if (!t.init || resumed) {
            { detail::Track fresh; fresh.vis = t.vis; fresh.x_shown = t.x_shown; fresh.placed = t.placed; fresh.last = t.last; t = fresh; }
            t.init = true; t.gold = pl.gold; t.keys = pl.keys; t.potions = pl.potions; t.runes = pl.runes; t.quest = pl.quest;
            t.full = pl.rage >= 99.99f; t.health_ref = float(pl.health); t.gold_shown = float(pl.gold); t.active = now;
            continue;
        }
        // health: the reference follows the slow drain of play (about a point a second), so only hits and food count
        const int gain = pl.health - int(t.health_ref + 0.5f);   // against the undecayed reference: any rise is food
        t.health_ref = std::max(float(pl.health), t.health_ref - 2.5f * dt);
        const int dh = gain > 0 ? gain : pl.health - int(t.health_ref + 0.5f);
        if (dh > 0 || dh <= -5) {
            if (now - t.t_health > 1100 || (dh > 0) != (t.delta > 0)) t.delta = 0;
            t.delta += dh; t.t_health = now; t.active = now; t.health_ref = float(pl.health);
        }
        if (pl.gold != t.gold) { t.gold = pl.gold; t.t_gold = now; t.active = now; }
        t.gold_shown += (float(pl.gold) - t.gold_shown) * std::min(1.0f, dt * 7.0f);
        if (std::fabs(float(pl.gold) - t.gold_shown) < 1.0f) t.gold_shown = float(pl.gold);
        if (pl.keys != t.keys) { t.keys = pl.keys; t.t_keys = now; t.active = now; }
        if (pl.potions != t.potions) { t.potions = pl.potions; t.t_potions = now; t.active = now; }
        if (pl.runes != t.runes) { t.runes = pl.runes; t.t_runes = now; t.active = now; }
        const bool full = pl.rage >= 99.99f;
        if (pl.quest != t.quest || (full && !t.full)) t.active = now;
        t.quest = pl.quest; t.full = full;
        if (pl.health < 200) t.active = now;   // low health never dims
    }
    // panes as split_view.h lays them out (scene_render/split_layout.h: the same rectangles and dividers)
    int order[4]; int n = 0;
    const uint32_t shown = s.split ? s.mask : s.in_game;
    // split panes: the players the game splits for; one shared row: every strip still showing (a leaver's fades out)
    for (int k = 0; k < 4; ++k) if (s.split ? (shown >> k & 1u) != 0 : detail::g_track[size_t(k)].vis > 0.01f) order[n++] = k;
    if (n < (s.split ? 2 : 1)) return 0;
    struct Rect { float x0, y0, x1, y1; int player; } panes[4];
    if (s.shared) {   // one view (a shared stretch of split screen, or the Minimal HUD): the whole picture
        for (int k = 0; k < n; ++k) panes[k] = Rect{pic.x, pic.y, pic.x + pw, pic.y + ph, order[k]};
    } else {
        gdl::scene_render::split::Rect<float> r[4];
        gdl::scene_render::split::rects<float>(n, pw, ph, pw / ph, r);
        for (int k = 0; k < n; ++k) panes[k] = Rect{pic.x + r[k].x, pic.y + r[k].y, pic.x + r[k].x + r[k].w, pic.y + r[k].y + r[k].h, order[k]};
    }

    if (!menu_theme::gothic_font()) menu_theme::ensure_loaded(std::string());
    ImFont* name_font = menu_theme::gothic_font();
    ImFont* label_font = ui::font(ui::Font::Semibold);   // Cinzel small capitals
    ImFont* value_font = ui::font(ui::Font::Regular);    // Alegreya (status text)
    ImFont* number_font = label_font;                    // Cinzel: lining figures (Alegreya's old-style 0 reads as o)
    if (!name_font) name_font = value_font;
    // One size for every layout (picture height, not pane height): labels never below ~14 px, readable from a couch.
    const float u = std::max(0.92f, ph / 1080.0f) * scene_render::split::g_hud_scale.load(std::memory_order_relaxed);
    const float pad = 10.0f * u, gap = 18.0f * u, label_px = 15.0f * u, value_px = 28.0f * u, name_px = 28.0f * u, number_px = 25.0f * u;
    const ImU32 underlay = IM_COL32(9, 8, 12, 215), white = IM_COL32(242, 238, 228, 255), dim = IM_COL32(214, 206, 188, 255);
    const auto text_w = [](ImFont* f, float px, const char* t) { return f->CalcTextSizeA(px, FLT_MAX, 0.0f, t).x; };
    const auto shadowed = [&](ImFont* f, float px, ImVec2 at, ImU32 c, const char* t) {
        list->AddText(f, px, ImVec2(at.x + 1.5f * u, at.y + 1.5f * u), IM_COL32(0, 0, 0, (c >> IM_COL32_A_SHIFT) & 0xFF), t);
        list->AddText(f, px, at, c, t);
    };

    const auto pulse = [&](uint64_t since, uint64_t ms) { return since && now - since < ms ? 1.0f - float(now - since) / float(ms) : 0.0f; };
    const auto idle = [&](int p) {
        const uint64_t quiet = now - detail::g_track[size_t(p)].active;
        if (s.minimal || quiet <= detail::kIdleAfter) return 1.0f;   // the Minimal HUD never dims
        return 1.0f - (1.0f - detail::kIdleAlpha) * std::min(1.0f, float(quiet - detail::kIdleAfter) / float(detail::kIdleFade));
    };

    // Measure, possibly shrink, then draw. Only the sizes change between these passes.
    // Keep formatted values and pulse colours local to this frame.
    struct Item { const char* label; std::string value; ImU32 colour; float pulse = 0.0f; int icon = 0; };
    struct StripContent {
        Item items[6];
        int count = 0;
        char status[96] = {};
        const char* name;
        char level[16];
    } content[4];
    for (int i = 0; i < n; ++i) {
        const int p = order[i];
        const Player& pl = view[size_t(p)];
        const detail::Track& tr = detail::g_track[size_t(p)];
        auto& [items, ni, status, cls, lvl] = content[p];
        cls = hero_roster::class_info(pl.cls).name;
        if(const auto* form=bestiary::active_form(p))cls=form->name;
        std::snprintf(lvl, sizeof lvl, "Lv %d", std::max(1, pl.level));
        if (pl.state == 1) {
            const bool low = pl.health < 200;
            const float beat = low ? 0.82f + 0.18f * std::sin(float(now % 100000) * 0.008f) : 1.0f;   // the rim beats; the figure stays readable
            const float hp = pulse(tr.t_health, 500);
            const ImU32 hc = low ? detail::alpha(IM_COL32(255, 122, 100, 255), beat) : white;
            items[ni++] = {"HEALTH", detail::thousands(pl.health), detail::mix(hc, tr.delta > 0 ? IM_COL32(120, 235, 110, 255) : IM_COL32(255, 70, 56, 255), hp), hp * 0.6f, detail::IconHeart};
            const float gp = pulse(tr.t_gold, 400);
            items[ni++] = {"GOLD", detail::thousands(int(std::clamp(tr.gold_shown + 0.5f, -2147483520.0f, 2147483520.0f))), detail::mix(IM_COL32(255, 214, 90, 255), IM_COL32(255, 250, 215, 255), gp), gp, detail::IconGold};
            if (pl.keys > 0) { const float k = pulse(tr.t_keys, 450); items[ni++] = {"KEYS", std::to_string(pl.keys), detail::mix(white, IM_COL32(255, 226, 120, 255), k), k, 1}; }
            if (pl.potions > 0) { const float k = pulse(tr.t_potions, 450); items[ni++] = {"POTIONS", std::to_string(pl.potions), detail::mix(IM_COL32(150, 196, 255, 255), IM_COL32(255, 255, 255, 255), k), k, 2}; }
            if (pl.runes > 0) { const float k = pulse(tr.t_runes, 600); items[ni++] = {"RUNES", std::to_string(pl.runes), detail::mix(IM_COL32(200, 170, 255, 255), IM_COL32(255, 255, 255, 255), k), k, 3}; }
            if (pl.quest) items[ni++] = {"QUEST", "", IM_COL32(255, 214, 90, 255), 0.0f, detail::IconQuest};
        } else {
            // the record's state (player_main.c): 2/3 passport entry, 4 continue count-down, 5 character select,
            // 6 waiting at the exit, 7 hidden, 10 dying, 11 the continue offer
            char secs[16] = {};
            if (pl.continue_seconds > 0) std::snprintf(secs, sizeof secs, "  (%d)", pl.continue_seconds);
            switch (pl.state) {
            case 2: std::snprintf(status, sizeof status, "Entering initials"); break;
            case 3: std::snprintf(status, sizeof status, "Entering code"); break;
            case 4: case 11:
                if (pl.played || pl.state == 11) std::snprintf(status, sizeof status, "Defeated  -  press Start to continue%s", secs);
                else std::snprintf(status, sizeof status, "Joining  -  press Start");
                break;
            case 5: std::snprintf(status, sizeof status, "Choosing a hero"); break;
            case 6: std::snprintf(status, sizeof status, "Waiting at the exit"); break;
            case 10: std::snprintf(status, sizeof status, "Defeated"); break;
            case 7: std::snprintf(status, sizeof status, "Waiting"); break;
            default: std::snprintf(status, sizeof status, "Press Start to join"); break;   // 0: out of the game (game over)
            }
        }
    }

    // One player's strip with its left edge at x0 in the rectangle (top..bottom), at most maxw wide; measure only
    // (draw = false) returns the width it would take.
    // fit < 1 shrinks the whole strip (text, spacing) so a full strip still fits a narrow pane or a crowded row.
    const float u_full = u, pad_full = pad, gap_full = gap, label_full = label_px, value_full = value_px, name_full = name_px, number_full = number_px;
    const auto strip = [&](int p, float x0, float top, float bottom, float maxw, bool draw, float fit, float show) -> float {
        (void)top;
        const float u = u_full * fit, pad = pad_full * fit, gap = gap_full * fit, label_px = label_full * fit, value_px = value_full * fit,
                    name_px = name_full * fit, number_px = number_full * fit;
        const auto shadowed = [&](ImFont* f, float px, ImVec2 at, ImU32 c, const char* t) {
            list->AddText(f, px, ImVec2(at.x + 1.5f * u, at.y + 1.5f * u), IM_COL32(0, 0, 0, (c >> IM_COL32_A_SHIFT) & 0xFF), t);
            list->AddText(f, px, at, c, t);
        };
        const Player& pl = view[size_t(p)];
        const ImU32 hero = detail::kHero[p];
        const float strip_h = value_px + label_px * 0.2f + pad * 1.4f;
        const float slide = (1.0f - vis * show) * strip_h * 0.5f;   // rises into place as it fades in, sinks as it goes
        const float y1 = bottom - pad + slide, y0 = y1 - strip_h;
        const detail::Track& tr = detail::g_track[size_t(p)];
        const auto& [items, ni, status, cls, lvl] = content[p];
        // measure
        const float name_w = text_w(name_font, name_px, cls), lvl_w = text_w(value_font, label_px * 1.2f, lvl);   // Alegreya: Cinzel's 1 reads as I
        const bool it = pl.state == 1 && pl.it;
        const float it_w = it ? text_w(label_font, label_px, "IT") + 10.0f * u : 0.0f;
        float w = 6.0f * u + pad + name_w + 8.0f * u + lvl_w + (it ? 8.0f * u + it_w : 0.0f);
        float item_w[6];
        const float icon_h = number_px * 1.10f, icon_w = icon_h * (80.0f / 104.0f), icon_gap = 5.0f * u;
        for (int k = 0; k < ni; ++k) {
            item_w[k] = items[k].icon ? icon_w + (items[k].value.empty() ? 0.0f : icon_gap + text_w(number_font, number_px, items[k].value.c_str()))
                                      : std::max(text_w(label_font, label_px, items[k].label), text_w(number_font, number_px, items[k].value.c_str()));
            w += gap + item_w[k];
        }
        if (status[0]) w += gap + text_w(value_font, value_px * 0.8f, status);
        w += pad;
        w = std::max(0.0f, std::min(w, maxw));   // a pane too narrow for even its margins draws nothing, never a negative width
        if (!draw) return w;
        const float x1 = x0 + w;
        const int v0 = list->VtxBuffer.Size;
        float health_x = -1.0f;
        const float rr = 7.0f * u, line = std::max(1.0f, u);
        list->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), underlay, rr);
        // the hero's colour washes in from the left edge and dies away under the name
        const float wash = std::min(w - 2.0f * rr, 170.0f * u);
        if (wash > 0.0f) {
            const ImU32 h1 = detail::alpha(hero, 0.24f), h0 = detail::alpha(hero, 0.0f);
            list->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + rr, y1), h1, rr, ImDrawFlags_RoundCornersLeft);
            list->AddRectFilledMultiColor(ImVec2(x0 + rr, y0), ImVec2(x0 + rr + wash, y1), h1, h0, h0, h1);
        }
        list->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + 4.0f * u, y1), hero, rr, ImDrawFlags_RoundCornersLeft);
        list->AddLine(ImVec2(x0 + rr, y0 + line), ImVec2(x1 - rr, y0 + line), IM_COL32(255, 255, 255, 20), line);   // a sheen along the top
        {   // the rim: faint, the hero's colour; red and beating at low health
            const bool danger = pl.state == 1 && pl.health < 200;
            const float beat = 0.45f + 0.55f * (0.5f + 0.5f * std::sin(float(now % 100000) * 0.008f));
            list->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), danger ? detail::alpha(IM_COL32(255, 70, 56, 255), beat) : detail::alpha(hero, 0.30f), rr, danger ? 2.0f * line : line);
        }
        float tag_w = 0.0f;   // the TURBO tag on the top edge (the power-up chips keep left of it)
        // turbo gauge along the bottom edge
        if (pl.state == 1 && pl.rage > 0.5f) {
            const bool full = pl.rage >= 99.99f;
            // the arcade gauge's colours: green below 30, yellow below 60, red below full, then the pulsing glow
            const ImU32 c = full ? detail::alpha(IM_COL32(255, 236, 150, 255), 0.65f + 0.35f * std::sin(float(now % 100000) * 0.012f))
                          : pl.rage < 30.0f ? IM_COL32(70, 200, 80, 235) : pl.rage < 60.0f ? IM_COL32(240, 210, 50, 235) : IM_COL32(230, 60, 40, 235);
            const float g0 = x0 + rr, g1 = std::max(g0, x1 - rr);   // a slim track inside the rounded corners
            list->AddRectFilled(ImVec2(g0, y1 - 5.5f * u), ImVec2(g1, y1 - 2.5f * u), IM_COL32(255, 255, 255, 24), 1.5f * u);
            list->AddRectFilled(ImVec2(g0, y1 - 5.5f * u), ImVec2(g0 + (g1 - g0) * pl.rage / 100.0f, y1 - 2.5f * u), c, 1.5f * u);
            if (full) {   // TURBO ready: a tag on the strip's top edge
                const float tw = text_w(label_font, label_px * 0.9f, "TURBO");
                const ImVec2 t0(x1 - tw - 12.0f * u, y0 - label_px * 0.9f - 2.0f * u);
                tag_w = tw + 12.0f * u;
                list->AddRectFilled(t0, ImVec2(x1, y0), c, 3.0f * u, ImDrawFlags_RoundCornersTop);
                list->AddText(label_font, label_px * 0.9f, ImVec2(t0.x + 6.0f * u, t0.y + 1.0f * u), IM_COL32(40, 20, 0, 255), "TURBO");
            }
        }
        list->PushClipRect(ImVec2(x0, y0), ImVec2(x1, y1), true);
        float x = x0 + 6.0f * u + pad;
        const float mid = (y0 + y1) * 0.5f;
        shadowed(name_font, name_px, ImVec2(x, mid - name_px * 0.55f), hero, cls);
        x += name_w + 8.0f * u;
        shadowed(value_font, label_px * 1.2f, ImVec2(x, mid - label_px * 0.25f), dim, lvl);
        x += lvl_w;
        if (it) {   // the enemies' target: a red tag, as the arcade's "IT" over the plate
            x += 8.0f * u;
            const float th = label_px + 4.0f * u;
            list->AddRectFilled(ImVec2(x, mid - th * 0.5f), ImVec2(x + it_w, mid + th * 0.5f), IM_COL32(200, 40, 32, 230), 3.0f * u);
            list->AddText(label_font, label_px, ImVec2(x + 5.0f * u, mid - label_px * 0.55f), white, "IT");
            x += it_w;
        }
        for (int k = 0; k < ni; ++k) {
            x += gap;
            list->AddLine(ImVec2(x - gap * 0.5f, y0 + 9.0f * u), ImVec2(x - gap * 0.5f, y1 - 10.0f * u), IM_COL32(255, 255, 255, 26), line);
            const float npx = number_px * (1.0f + 0.28f * items[k].pulse);   // a value that just changed swells from its baseline
            if (items[k].icon) {   // the icon and its count, centred on the strip
                const float ih = icon_h * (1.0f + 0.18f * items[k].pulse), iw = icon_w * (1.0f + 0.18f * items[k].pulse);
                detail::icon(list, items[k].icon, ImVec2(x + (icon_w - iw) * 0.5f, mid - ih * 0.5f - 1.0f * u), iw, ih, items[k].colour);
                shadowed(number_font, npx, ImVec2(x + icon_w + icon_gap, mid - npx * 0.52f), items[k].colour, items[k].value.c_str());
            } else {
                shadowed(label_font, label_px, ImVec2(x, y0 + 2.0f * u), dim, items[k].label);
                shadowed(number_font, npx, ImVec2(x, y1 - npx - 3.0f * u), items[k].colour, items[k].value.c_str());
            }
            if (k == 0 && pl.state == 1) health_x = x;
            if (k == 0 && pl.state == 1 && s.minimal && health_anchor && x + item_w[k] <= x1) {   // HEALTH, not clipped
                (*health_anchor)[size_t(p)] = ImVec2(x + item_w[k] * 0.5f, y0);
                anchored |= 1u << p;
            }
            x += item_w[k];
        }
        if (status[0]) shadowed(value_font, value_px * 0.8f, ImVec2(x + gap, mid - value_px * 0.42f), white, status);
        list->PopClipRect();
        // active power-ups: painted icons in a countdown ring over the strip's right end, clear of HEALTH (its Buy
        // prompt) and the TURBO tag; the last three seconds blink, a hammer / super shot shows its charges
        if (pl.state == 1 && pl.npowers > 0) {
            const float right = x1 - rr * 0.5f - (tag_w > 0.0f ? tag_w + 6.0f * u : 0.0f);
            const float left = health_x >= 0.0f ? health_x + item_w[0] + 4.0f * u : x0 + rr;
            const float room = std::max(0.0f, right - left), full = icon_h * 1.45f, sp = 4.0f * u;
            // as large as the room allows for all of them in one row (down to 75 %); the rest wrap to rows above
            const float cs = std::clamp((room + sp) / float(pl.npowers) - sp, full * 0.75f, full);
            const float step = cs + sp, rad = cs * 0.5f, th = std::max(1.5f, cs * 0.075f);
            const int per_row = std::max(1, int((room + sp) / step));
            for (int k = 0; k < pl.npowers; ++k) {
                const Player::Power& pw = pl.powers[size_t(k)];
                const ImVec2 c(right - rad - float(k % per_row) * step, y0 - rad - 3.0f * u - float(k / per_row) * step);
                const bool ending = pw.left > 0.0f && pw.left < 3.0f;
                const float blink = ending ? 0.45f + 0.55f * std::fabs(std::cos(float(now % 100000) * 0.006f)) : 1.0f;
                list->AddCircleFilled(ImVec2(c.x + 1.5f * u, c.y + 1.5f * u), rad, IM_COL32(0, 0, 0, 90), 32);
                list->AddCircleFilled(c, rad, IM_COL32(14, 12, 20, 215), 32);
                list->AddCircle(c, rad - th * 0.5f, IM_COL32(255, 255, 255, 30), 32, th);
                const ImU32 ring = ending ? IM_COL32(255, 96, 70, 255) : pw.left < 0.0f ? IM_COL32(200, 190, 170, 210) : IM_COL32(255, 214, 120, 255);
                if (pw.fraction > 0.001f) {
                    constexpr float kTop = -1.5707963f;
                    list->PathArcTo(c, rad - th * 0.5f, kTop, kTop + 6.2831853f * pw.fraction, 40);
                    list->PathStroke(detail::alpha(ring, blink), th);
                }
                // power-up cells are packed to a circle of the cell's width (hd_minimal_hud_icons.py STRIP_ICONS)
                const float iw = (cs - 2.0f * th) * 0.98f, ih = iw * (104.0f / 80.0f);
                detail::icon(list, pw.icon, ImVec2(c.x - iw * 0.5f, c.y - ih * 0.5f), iw, ih, detail::alpha(white, blink));
                if (pw.charges >= 0) {   // charges on a small badge at the lower right
                    char ch[8]; std::snprintf(ch, sizeof ch, "%d", pw.charges);
                    const float bpx = std::max(12.0f, cs * 0.56f), bw = std::max(bpx * 0.95f, text_w(number_font, bpx, ch) + bpx * 0.45f);
                    const ImVec2 b0(c.x + rad * 1.15f - bw, c.y + rad * 1.05f - bpx * 0.95f);
                    list->AddRectFilled(b0, ImVec2(b0.x + bw, b0.y + bpx * 0.95f), IM_COL32(20, 16, 24, 235), bpx * 0.45f);
                    list->AddRect(b0, ImVec2(b0.x + bw, b0.y + bpx * 0.95f), detail::alpha(ring, 0.8f), bpx * 0.45f, std::max(1.0f, u));
                    list->AddText(number_font, bpx, ImVec2(b0.x + (bw - text_w(number_font, bpx, ch)) * 0.5f, b0.y - bpx * 0.04f), white, ch);
                }
            }
        }
        // health gained or lost: the figure rises off HEALTH and fades
        if (health_x >= 0.0f && health_x < x1 && tr.delta != 0 && tr.t_health && now - tr.t_health < 1100) {
            const float k = float(now - tr.t_health) / 1100.0f;
            char d[16]; std::snprintf(d, sizeof d, "%+d", tr.delta);
            const float dpx = label_px * 1.35f;
            shadowed(number_font, dpx, ImVec2(health_x, y0 - dpx - 3.0f * u - k * 16.0f * u),
                     detail::alpha(tr.delta > 0 ? IM_COL32(120, 235, 110, 255) : IM_COL32(255, 86, 70, 255), 1.0f - k * k), d);
        }
        detail::fade(list, v0, vis * opacity * idle(p) * show);
        return w;
    };
    if (s.shared) {
        // one row along the bottom, centred: one player in the middle, more spread out evenly to both sides
        const float room = pw - 2.0f * pad;
        float ws[4], ev[4], total = 0.0f, fit = 1.0f;
        const auto measure = [&] {
            total = 0.0f; float seen = 0.0f;
            for (int k = 0; k < n; ++k) {
                const float v = detail::g_track[size_t(order[k])].vis;
                ev[k] = v * v * (3.0f - 2.0f * v);   // a strip coming or going takes its place (and gives it up) smoothly
                ws[k] = strip(order[k], 0.0f, pic.y, pic.y + ph, FLT_MAX, false, fit, 1.0f);
                total += ws[k] * ev[k]; seen += ev[k];
            }
            total += gap * fit * std::max(0.0f, seen - 1.0f);
        };
        measure();
        // too wide (crowded strips, a 4:3 picture): shrink every strip alike, at most to 60 %, then clip to equal shares
        if (total > room) { fit = std::max(0.6f, room / total * 0.98f); measure(); }
        if (total > room) {
            const float share = (room - gap * fit * float(n - 1)) / float(n);
            total = gap * fit * float(n - 1);
            for (int k = 0; k < n; ++k) { ws[k] = std::min(ws[k], share); total += ws[k]; }
        }
        float x = pic.x + (pw - total) * 0.5f;
        for (int k = 0; k < n; ++k) {
            detail::Track& t = detail::g_track[size_t(order[k])];
            // the left edge eases to its place: the row re-centres without a jump when a strip grows or a player joins
            if (!t.placed || t.vis < 0.08f) { t.x_shown = x; t.placed = true; }
            else t.x_shown += (x - t.x_shown) * std::min(1.0f, dt * 14.0f);
            strip(order[k], t.x_shown, pic.y, pic.y + ph, ws[k], true, fit, ev[k]);
            x += (ws[k] + gap * fit) * ev[k];
        }
    } else {
        for (int i = 0; i < n; ++i) {
            const Rect& pr = panes[i];
            const float room = pr.x1 - pr.x0 - 2.0f * pad;
            const float want = strip(pr.player, 0.0f, pr.y0, pr.y1, FLT_MAX, false, 1.0f, 1.0f);
            const float v = detail::g_track[size_t(pr.player)].vis;
            const float fit = want > room ? std::max(0.6f, room / want * 0.98f) : 1.0f;   // a narrow pane: shrink, not cut
            if (v > 0.01f) strip(pr.player, pr.x0 + pad, pr.y0, pr.y1, room, true, fit, v * v * (3.0f - 2.0f * v));
        }
    }

    // one small box: level, free play, the join prompt for empty slots (bottom right of the last pane);
    // never in the minimal HUD (user, 2026-12-11)
    if (!s.minimal) {
        const Rect& pr = panes[n - 1];
        std::string info = s.level;
        if (s.free_play) info += info.empty() ? "Free Play" : "   Free Play";
        std::string join;
        for (int p = 0; p < 4; ++p) if (!(shown >> p & 1u) && !(s.in_game >> p & 1u)) { join += join.empty() ? "P" : " P"; join += char('1' + p); }
        if (!join.empty()) info += (info.empty() ? "" : "   ") + join + ": press Start to join";
        if (!info.empty()) {
            const int v0 = list->VtxBuffer.Size;
            const float px = 15.0f * u;
            const float tw = text_w(label_font, px, info.c_str());
            // shared: above the strips (the columns are narrow), else the last pane's bottom right
            const float lift = s.shared ? value_px + label_px * 0.2f + pad * 2.4f : 0.0f;
            const float bx1 = pr.x1 - pad, by1 = pr.y1 - pad - lift, bx0 = bx1 - tw - 2.0f * pad, by0 = by1 - px - pad;
            list->AddRectFilled(ImVec2(bx0, by0), ImVec2(bx1, by1), IM_COL32(0, 0, 0, 120), 5.0f * u);
            shadowed(label_font, px, ImVec2(bx0 + pad, by0 + pad * 0.5f), dim, info.c_str());
            const uint64_t age = now - detail::g_on_since;   // bright while the HUD is new, then it stands back
            detail::fade(list, v0, vis * opacity * (s.minimal || age < 7000 ? 1.0f : 1.0f - 0.45f * std::min(1.0f, float(age - 7000) / 700.0f)));
        }
    }
    return on ? anchored : 0;
}

}  // namespace gdl::split_hud
