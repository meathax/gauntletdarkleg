#include "health_hint.h"
#include "menu_theme.h"
#include "ui.h"
#include "ui_gdl.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <string>

namespace gdl::health_hint {
namespace theme = menu_theme;
namespace {

// Pixel advances in the HD HUD shop/kills atlas (a31e5e1ec700002b, 64-px cells, printable ASCII).
// Matches gdl::scene_render::shop_advance in runtime/scene_render/shop_typography.h.
constexpr unsigned char kShopAdvance[] = {
    12, 17, 20, 41, 24, 37, 27, 12, 20, 21, 21, 25, 14, 23, 14, 24,
    31, 25, 28, 26, 31, 25, 29, 29, 29, 29, 14, 14, 23, 23, 23, 23,
    30, 28, 25, 25, 25, 25, 27, 25, 28, 18, 19, 29, 24, 39, 29, 24,
    25, 27, 28, 24, 30, 29, 28, 36, 28, 26, 24, 17, 24, 15, 23, 23,
    14, 26, 25, 25, 27, 24, 24, 24, 28, 17, 17, 28, 17, 38, 28, 24,
    26, 26, 24, 24, 18, 28, 25, 36, 28, 25, 24, 19, 12, 19, 24,
};

// The arcade HUD's four player plates along the bottom of the 4:3 picture (fractions of its width / height),
// measured on the HUD (P1 yellow, P2 blue, credits in the middle, P3 red, P4 green): left and right (the HEALTH
// column centre is 87.5 / 512 into each plate).
constexpr float kPlateL[4] = {0.003f, 0.222f, 0.566f, 0.784f};
constexpr float kPlateR[4] = {0.219f, 0.436f, 0.781f, 0.998f};
// The arcade's player colours: yellow, blue, red, green.
constexpr ImU32 kHero[4] = {IM_COL32(246, 206, 70, 255), IM_COL32(92, 140, 236, 255), IM_COL32(228, 72, 58, 255), IM_COL32(86, 190, 100, 255)};

struct State {
    float shown = 0;             // 0..1 eased visibility
    uint64_t since = 0;          // when the current spell began (ms), 0: not showing
    bool armed = true;           // the next low spell beats
    bool beat = false;           // this spell beats (it was armed when it began)
    int last_health = -1, last_gold = -1;
    uint64_t bought = 0;         // when a purchase was seen (ms), 0: none
    int gain = 0;                // health it gave
    float pos_x = 0;             // last pill centre (for the purchase flash after it is hidden)
    uint64_t refused = 0;        // when a purchase was refused (ms), 0: none
    int missing = 0;             // gold it lacked
};
std::array<State, 4> g_state;
bool g_labelled[4] = {};         // "Buy health" has been shown to this player this session
uint64_t g_busy_until = 0;

ImU32 alpha(ImU32 c, float a) {
    const float k = std::clamp(a, 0.0f, 1.0f);
    return (c & ~IM_COL32_A_MASK) | (ImU32(float((c >> IM_COL32_A_SHIFT) & 0xFF) * k + 0.5f) << IM_COL32_A_SHIFT);
}
ImU32 mix(ImU32 a, ImU32 b, float t) {
    auto ch = [&](int s) { return int(float((a >> s) & 0xFF) + (float((b >> s) & 0xFF) - float((a >> s) & 0xFF)) * t); };
    return IM_COL32(ch(0), ch(8), ch(16), ch(24));
}
float ease_out(float t) { t = std::clamp(t, 0.0f, 1.0f); const float u = 1.0f - t; return 1.0f - u * u * u; }

}  // namespace

Mode mode_of(const char *setting) {
    if (setting && !std::strcmp(setting, "off")) return Mode::Off;
    if (setting && !std::strcmp(setting, "always")) return Mode::Always;
    return Mode::Smart;
}

void reset() {
    g_state = {};
    for (bool &b : g_labelled) b = false;
}

void refused(int player, int price, int gold, uint64_t now_ms) {
    if (player < 0 || player > 3) return;
    g_state[size_t(player)].refused = now_ms ? now_ms : 1;
    g_state[size_t(player)].missing = std::max(1, price - gold);
    g_busy_until = std::max(g_busy_until, now_ms + 2200);
}

void mark_seen() { for (bool &b : g_labelled) b = true; }

bool wanted(uint64_t now_ms) { return now_ms < g_busy_until; }

void draw(ImDrawList *list, ImVec2 pos, ImVec2 size, float ui_scale, bool side_bands, Mode mode, int price,
          const std::array<Seat, 4> &seats, uint64_t now, const std::array<ImVec2, 4> *anchors, unsigned anchor_mask) {
    if (!list || size.x <= 0 || size.y <= 0) return;
    // The 4:3 picture the HUD is drawn in.
    const float pic_w = side_bands ? std::min(size.x, size.y * 4.0f / 3.0f) : size.x;
    const float pic_h = side_bands ? std::min(size.y, size.x * 3.0f / 4.0f) : size.y;
    const ImVec2 pic(pos.x + (size.x - pic_w) * 0.5f, pos.y + (size.y - pic_h) * 0.5f);
    // Scale with the 4:3 HUD picture (not menu ui_scale) so the badge stays fitted inside the plate footer.
    (void)ui_scale;
    const float u = pic_h / 1080.0f;
    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
    static uint64_t last_theme_try = 0;
    if (!theme::hud_font_atlas().valid && (!last_theme_try || now - last_theme_try >= 2000)) {
        last_theme_try = now ? now : 1;
        theme::ensure_loaded(std::string());
    }
    const theme::Image hud_atlas = theme::hud_font_atlas();
    ImFont *font = theme::gothic_font();   // fallback when the HD HUD pack is disabled
    if (!font) font = ui::font(ui::Font::Regular);   // the gothic face failed to load: never dereference null

    auto atlas_text_width = [](const char *text, float height) {
        float w = 0.0f;
        for (const char *c = text; *c; ++c)
            if (*c >= ' ' && *c <= '~') w += kShopAdvance[*c - 32];
        return w * height / 64.0f;
    };
    auto draw_atlas_text = [&](const char *text, float x512, float top384, float height384, ImU32 col) {
        const float sx = pic_w / 512.0f, sy = pic_h / 384.0f;
        const float scale = height384 / 64.0f;
        const float du = hud_atlas.uv1.x - hud_atlas.uv0.x, dv = hud_atlas.uv1.y - hud_atlas.uv0.y;
        for (const char *c = text; *c; ++c) {
            const int ch = static_cast<unsigned char>(*c);
            if (ch < ' ' || ch > '~') continue;
            const float adv = kShopAdvance[ch - 32];
            if (ch != ' ') {
                const float x0 = pic.x + x512 * sx;
                const float x1 = pic.x + (x512 + adv * scale) * sx;
                const float y0 = pic.y + (384.0f - top384) * sy;
                const float y1 = pic.y + (384.0f - (top384 - height384)) * sy;
                const float u0 = hud_atlas.uv0.x + (float(ch % 16) / 16.0f) * du;
                const float u1 = hud_atlas.uv0.x + (float(ch % 16) / 16.0f + adv / 1024.0f) * du;
                const float v0 = hud_atlas.uv0.y + (float(ch / 16) / 8.0f) * dv;
                const float v1 = hud_atlas.uv0.y + (float(ch / 16 + 1) / 8.0f) * dv;
                list->AddImage(hud_atlas.texture, ImVec2(x0, y0), ImVec2(x1, y1), ImVec2(u0, v0), ImVec2(u1, v1), col);
            }
            x512 += adv * scale;
        }
        return x512;
    };

    // The button / key that buys health for a seat: width at `height` px, drawn at `at` when `draw`.
    auto prompt_glyph = [&](const Seat &seat, ImVec2 at, float height, bool draw) -> float {
        ImDrawList *dl = draw ? list : nullptr;
        const std::string &b = seat.binding;
        const bool pad = seat.device == Device::Xbox || seat.device == Device::PlayStation || seat.device == Device::Nintendo;
        if (pad) {
            const theme::Pad style = seat.device == Device::PlayStation ? theme::Pad::PlayStation
                                   : seat.device == Device::Nintendo ? theme::Pad::Nintendo : theme::Pad::Xbox;
            static constexpr struct { const char *token; theme::Prompt prompt; } kPrompts[] = {
                {"south", theme::Prompt::Confirm}, {"east", theme::Prompt::Back}, {"west", theme::Prompt::Alternate},
                {"north", theme::Prompt::Extra}, {"left_shoulder", theme::Prompt::PagePrev}, {"right_shoulder", theme::Prompt::PageNext},
                {"left_trigger", theme::Prompt::Before}, {"right_trigger", theme::Prompt::After}, {"start", theme::Prompt::Start},
                {"back", theme::Prompt::Select}};
            for (const auto &k : kPrompts)
                if (b == k.token) return theme::pad_glyph(dl, at, height, k.prompt, style);
            // the rest of the controller (d-pad, stick clicks, paddles, extra buttons): a labelled cap
            static constexpr struct { const char *token, *label; } kCaps[] = {
                {"dpad_up", "D-Up"}, {"dpad_down", "D-Down"}, {"dpad_left", "D-Left"}, {"dpad_right", "D-Right"},
                {"left_stick", "L3"}, {"right_stick", "R3"}, {"left_paddle1", "P3"}, {"left_paddle2", "P4"},
                {"right_paddle1", "P1"}, {"right_paddle2", "P2"}, {"touchpad", "Pad"}, {"misc1", "M1"}, {"misc2", "M2"},
                {"misc3", "M3"}, {"misc4", "M4"}, {"misc5", "M5"}, {"misc6", "M6"}};
            const char *label = "?";
            for (const auto &k : kCaps) if (b == k.token) label = k.label;
            return theme::keycap(dl, at, height, label);
        }
        // a key: SDL's name, shortened to fit the plate
        std::string key = b;
        auto swap_prefix = [&](const char *from, const char *to) {
            const size_t n = std::strlen(from);
            if (key.compare(0, n, from) == 0) key = to + key.substr(n);
        };
        swap_prefix("Keypad ", "Num ");
        swap_prefix("Left ", "L");
        swap_prefix("Right ", "R");
        if (key == "Return") key = "Enter";
        if (key == "Backspace") key = "Bksp";
        return theme::keycap(dl, at, height, key.c_str());
    };
    // ImGui shapes are opaque: fade what was drawn since vertex `v0`.
    auto fade_since = [&](int v0, float a) {
        if (a >= 0.999f) return;
        for (int i = v0; i < list->VtxBuffer.Size; ++i) list->VtxBuffer[i].col = alpha(list->VtxBuffer[i].col, a);
    };

    for (int p = 0; p < 4; ++p) {
        State &st = g_state[size_t(p)];
        const Seat &seat = seats[size_t(p)];
        // A purchase: gold down by the price and health up in the same poll.
        if (seat.in_level && st.last_gold >= 0 && price > 0 && st.last_gold - seat.gold >= price && seat.health > st.last_health) {
            st.bought = now; st.gain = seat.health - st.last_health;
        } else if (seat.in_level && price == 0 && st.last_health >= 0 && seat.health - st.last_health >= 200 && st.shown > 0.5f) {
            st.bought = now; st.gain = seat.health - st.last_health;   // free health: a jump while the prompt was up
        }
        st.last_health = seat.in_level ? seat.health : -1;
        st.last_gold = seat.in_level ? seat.gold : -1;

        const bool placed = !anchors || (anchor_mask >> p & 1u);   // the Minimal HUD shows this player's HEALTH
        // Only while this player can afford a top-up (and has a button for it).
        const bool can_buy = placed && mode != Mode::Off && price >= 0 && seat.in_level && seat.device != Device::None &&
                             !seat.binding.empty() && seat.gold >= price && seat.health < 9999;
        const bool low = seat.health < kLow;
        const bool critical = seat.health < kCritical;
        const bool recent_buy = st.bought && now - st.bought < 1400;
        const bool recent_refusal = st.refused && now - st.refused < 1600;
        if (st.refused && !recent_refusal) st.refused = 0;
        const bool want = can_buy && !recent_buy && !recent_refusal && !seat.card;
        if (want && !st.since) st.since = now;
        if (!want) st.since = 0;
        // A pick-up card rising over the plate: out of its way at once.
        st.shown = std::clamp(st.shown + (want ? dt / 0.22f : -dt / (seat.card ? 0.06f : 0.30f)), 0.0f, 1.0f);

        // Geometry (arcade HUD, 512 x 384 units, y above the bottom): centred on the HEALTH number (85.9 into the plate,
        // measured on the HD panel), and halfway between its digits' ink (bottom at 19.7) and the plate's bottom silver
        // line (at -0.5, the bottom of the picture).
        const float sx = pic_w / 512.0f, sy = pic_h / 384.0f;
        const float plate_l512 = kPlateL[p] * 512.0f, plate_r512 = kPlateR[p] * 512.0f;
        constexpr float kRowMid = 10.6f, kGlyphH = 8.8f, kTextH = 12.0f, kGap = 1.8f, kHealthX = 85.9f;
        const float row_mid512 = kRowMid;
        const float glyph_px = std::round(kGlyphH * sy);
        const bool atlas_text = hud_atlas.valid && !anchors;
        const char *label_text = "Buy";
        const float text_px = std::round(36 * u);
        const float glyph_w512 = prompt_glyph(seat, ImVec2(0, 0), glyph_px, false) / sx;
        const float text_w512 = atlas_text ? atlas_text_width(label_text, kTextH) : font->CalcTextSizeA(text_px, FLT_MAX, 0, label_text).x / sx;
        const float w512 = glyph_w512 + kGap + text_w512;
        // Not std::clamp: a wide keycap ("Num Enter") makes the upper bound smaller than the lower one, which std::clamp
        // may not be given (hardened standard libraries abort). Same result as before for every width.
        const float x_want = plate_l512 + kHealthX - w512 * 0.5f, x_lo = plate_l512 + 52.0f, x_hi = plate_r512 - w512 - 3.0f;
        float x512 = x_want < x_lo ? x_lo : x_hi < x_want ? x_hi : x_want;
        float mid_y = pic.y + (384.0f - row_mid512) * sy;
        if (anchors) {   // Minimal HUD: just above the strip, on its HEALTH column
            x512 = ((*anchors)[size_t(p)].x - pic.x) / sx - w512 * 0.5f;
            mid_y = (*anchors)[size_t(p)].y - std::round(10 * u) - glyph_px * 0.5f;
        }
        const float cx = pic.x + (x512 + w512 * 0.5f) * sx;
        if (st.shown > 0) st.pos_x = cx;

        // ---- The purchase: a gold ring opening, embers and "+N" rising in the hero's colour.
        if (st.bought && now - st.bought < 1400 && placed && !seat.card) {
            const float t = float(now - st.bought) / 1400.0f;
            const ImVec2 c(st.pos_x, mid_y);
            const float ring = ease_out(std::min(1.0f, t * 2.2f));
            list->AddCircle(c, 30 * u * (0.6f + 1.4f * ring), IM_COL32(255, 214, 120, int(200 * (1.0f - ring))), 40, std::max(1.0f, 2.5f * u * (1.0f - ring) + 1));
            for (int i = 0; i < 10; ++i) {
                const float ang = -1.57f + (float(i) - 4.5f) * 0.28f, sp = (0.8f + 0.25f * float((i * 7) % 5)) * 90 * u;
                const ImVec2 e(c.x + std::cos(ang) * sp * t * 1.4f, c.y + std::sin(ang) * sp * t * 1.4f - 30 * u * t);
                const float a = (1.0f - t) * (1.0f - t);
                list->AddCircleFilled(e, (1.6f + float(i % 3)) * u * 2.2f, IM_COL32(255, 150, 40, int(60 * a)), 10);
                list->AddCircleFilled(e, (1.0f + float(i % 3) * 0.5f) * u, IM_COL32(255, 230, 150, int(230 * a)), 8);
            }
            const std::string plus = "+" + std::to_string(std::max(0, st.gain));
            ImFont *lettering = theme::title_font() ? theme::title_font() : font;
            const float ppx = std::round(40 * u);
            const ImVec2 ge = lettering->CalcTextSizeA(ppx, FLT_MAX, 0, plus.c_str());
            const ImVec2 at(std::round(c.x - ge.x * 0.5f), std::round(c.y - ge.y * 0.5f - 46 * u * ease_out(t)));
            const float a = t < 0.75f ? 1.0f : (1.0f - t) / 0.25f;
            list->AddText(lettering, ppx, at + ImVec2(2 * u, 2 * u), IM_COL32(0, 0, 0, int(200 * a)), plus.c_str());
            list->AddText(lettering, ppx, at, alpha(mix(kHero[p], IM_COL32(255, 255, 255, 255), 0.25f), a), plus.c_str());
            g_busy_until = std::max(g_busy_until, now + 50);
        }
        // ---- Refused purchase (not enough gold): brief amber-red callout over the player's health slot.
        if (recent_refusal && placed && !seat.card && seat.in_level) {
            const float t = float(now - st.refused) / 1600.0f;
            const float a = t < 0.72f ? 1.0f : (1.0f - t) / 0.28f;
            const std::string msg = "Need " + std::to_string(std::max(1, st.missing)) + " gold";
            ImFont *lettering = theme::title_font() ? theme::title_font() : font;
            const float rpx = std::round(30 * u);
            const ImVec2 ge = lettering->CalcTextSizeA(rpx, FLT_MAX, 0, msg.c_str());
            const ImVec2 at(std::round(cx - ge.x * 0.5f), std::round(mid_y - ge.y * 0.5f - 28 * u * ease_out(t)));
            list->AddText(lettering, rpx, at + ImVec2(2 * u, 2 * u), IM_COL32(0, 0, 0, int(210 * a)), msg.c_str());
            list->AddText(lettering, rpx, at, IM_COL32(255, 130, 96, int(255 * a)), msg.c_str());
            g_busy_until = std::max(g_busy_until, now + 50);
        }
        if (st.shown <= 0.001f) continue;
        g_busy_until = std::max(g_busy_until, now + 400);
        g_labelled[p] = true;

        // ---- Visibility, a small rise in, and a slow heartbeat on "Buy" while the health is low.
        const float vis = ease_out(st.shown);
        float heart_beat = 0;
        if (low) {
            const float period = critical ? 1.05f : 1.55f;
            const float ph = std::fmod(float(now % 100000u) / 1000.0f, period);
            auto bump = [&](float t0) { const float x = (ph - t0) / 0.15f; return x > 0 && x < 1 ? std::sin(x * 3.14159f) : 0.0f; };
            heart_beat = (bump(0.0f) + 0.55f * bump(0.18f)) * (critical ? 0.95f : 0.65f);
            g_busy_until = std::max(g_busy_until, now + 400);
        }
        const float a = vis;
        const float rise = std::round((1.0f - vis) * 4 * u);
        mid_y = std::round(mid_y + rise);
        float x = std::round(pic.x + x512 * sx);

        if (anchors) {   // the strip's own underlay, so the prompt reads over any scene
            list->AddRectFilled(ImVec2(x - 8 * u, mid_y - glyph_px * 0.5f - 4 * u), ImVec2(x + w512 * sx + 8 * u, mid_y + glyph_px * 0.5f + 4 * u),
                                IM_COL32(0, 0, 0, int(150 * a)), 6 * u);
        }
        // The button / key.
        const int v0 = list->VtxBuffer.Size;
        const float gw = prompt_glyph(seat, ImVec2(x, std::round(mid_y - glyph_px * 0.5f)), glyph_px, true);
        fade_since(v0, a);
        x += gw + kGap * sx;

        // "Buy" in the HD HUD lettering (the Kills tally's atlas, its cream number colour and soft shadow).
        const ImU32 text_col = alpha(mix(IM_COL32(0xFF, 0xED, 0xC6, 255), IM_COL32(255, 214, 120, 255), 0.6f * heart_beat), a);
        if (atlas_text) {
            const float x_text512 = (x - pic.x) / sx;
            const float top512 = row_mid512 + kTextH * 0.5f + 0.8f - rise / sy;   // the atlas ink sits low in its cell
            for (int pass = 0; pass < 2; ++pass) {
                const float dx = pass ? 0.0f : 0.7f, dy = pass ? 0.0f : -0.7f;
                draw_atlas_text(label_text, x_text512 + dx, top512 + dy, kTextH, pass ? text_col : IM_COL32(0, 0, 0, int(160 * a)));
            }
        } else {
            const ImVec2 te = font->CalcTextSizeA(text_px, FLT_MAX, 0, label_text);
            const ImVec2 tp(std::round(x), std::round(mid_y - te.y * 0.5f));
            const float o = std::max(1.0f, 1.8f * u);
            list->AddText(font, text_px, tp + ImVec2(o, o * 1.15f), IM_COL32(0, 0, 0, int(190 * a)), label_text);
            list->AddText(font, text_px, tp, text_col, label_text);
        }
    }
}

}  // namespace gdl::health_hint
