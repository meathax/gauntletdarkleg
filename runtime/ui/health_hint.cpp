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
// measured on the HUD (P1 yellow, P2 blue, credits in the middle, P3 red, P4 green): left, right, the HEALTH
// column centre (87.5 / 512 into each plate), and the vertical centre of the footer row matching Kills.
constexpr float kPlateL[4] = {0.003f, 0.222f, 0.566f, 0.784f};
constexpr float kPlateR[4] = {0.219f, 0.436f, 0.781f, 0.998f};
constexpr float kHealthOffset = 87.5f / 512.0f;
constexpr float kFooterMidY = 0.9725f;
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
          const std::array<Seat, 4> &seats, uint64_t now) {
    if (!list || size.x <= 0 || size.y <= 0) return;
    // The 4:3 picture the HUD is drawn in.
    const float pic_w = side_bands ? std::min(size.x, size.y * 4.0f / 3.0f) : size.x;
    const float pic_h = side_bands ? std::min(size.y, size.x * 3.0f / 4.0f) : size.y;
    const ImVec2 pic(pos.x + (size.x - pic_w) * 0.5f, pos.y + (size.y - pic_h) * 0.5f);
    // Scale with the 4:3 HUD picture (not menu ui_scale) so the badge stays fitted inside the plate footer.
    (void)ui_scale;
    const float u = pic_h / 1080.0f;
    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
    if (!theme::hud_font_atlas().valid) theme::ensure_loaded(std::string());
    const theme::Image hud_atlas = theme::hud_font_atlas();
    ImFont *font = theme::gothic_font();   // fallback when the HD HUD pack is disabled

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

    for (int p = 0; p < 4; ++p) {
        State &st = g_state[size_t(p)];
        const Seat &seat = seats[size_t(p)];
        // A purchase: gold down by the price and health up in the same poll.
        if (seat.in_level && st.last_gold >= 0 && price > 0 && st.last_gold - seat.gold >= price && seat.health > st.last_health) {
            st.bought = now; st.gain = seat.health - st.last_health;
        } else if (seat.in_level && price == 0 && st.last_health >= 0 && seat.health - st.last_health >= 200 && st.shown > 0.5f) {
            st.bought = now; st.gain = seat.health - st.last_health;   // free health: a jump while the pill was up
        }
        st.last_health = seat.in_level ? seat.health : -1;
        st.last_gold = seat.in_level ? seat.gold : -1;

        const bool can_buy = mode != Mode::Off && price >= 0 && seat.in_level && seat.device != Device::None && seat.gold >= price && seat.health < 9999;
        // Low with hysteresis: a hint that is up stays until the health is clearly back (food, a top-up).
        const bool low = seat.health < (st.since ? kKeep : kLow);
        const bool critical = seat.health < kCritical;
        if (seat.health >= kRearm || !seat.in_level) st.armed = true;
        const bool recent_buy = st.bought && now - st.bought < 1400;
        // Only show "Buy <cost>" when the player can actually afford and buy health.
        st.refused = 0;
        const bool want = can_buy && (mode == Mode::Always || low) && !recent_buy;
        if (want && !st.since) { st.since = now; st.beat = st.armed && low; if (low) st.armed = false; }
        if (!want) st.since = 0;
        st.shown = std::clamp(st.shown + (want ? dt / 0.28f : -dt / 0.35f), 0.0f, 1.0f);

        // Geometry: clean "Buy <cost>" text directly centred under the HEALTH number, matching Kills size & style.
        const float plate_l = pic.x + kPlateL[p] * pic_w, plate_r = pic.x + kPlateR[p] * pic_w;
        const float footer_y = pic.y + kFooterMidY * pic_h;
        const float label_px = std::round(36 * u), num_px = std::round(40 * u), gap = std::round(7 * u);
        const char *label_text = "Buy";
        const std::string price_text = price > 0 ? std::to_string(price) : std::string("Free");
        const ImVec2 le = label_text[0] ? font->CalcTextSizeA(label_px, FLT_MAX, 0, label_text) : ImVec2(0, 0);
        const ImVec2 pe = font->CalcTextSizeA(num_px, FLT_MAX, 0, price_text.c_str());
        const float w = (label_text[0] ? le.x + gap : 0.0f) + pe.x;
        const float health_cx = plate_l + kHealthOffset * pic_w;
        const float cx = std::clamp(health_cx, plate_l + w * 0.5f + 8 * u, plate_r - w * 0.5f - 10 * u);
        if (st.shown > 0) st.pos_x = cx;

        // ---- The purchase: a gold ring opening, embers and "+N" rising in the hero's colour.
        if (st.bought && now - st.bought < 1400) {
            const float t = float(now - st.bought) / 1400.0f;
            const ImVec2 c(st.pos_x, footer_y);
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
            ImFont *lettering = theme::title_font();
            const float ppx = std::round(40 * u);
            const ImVec2 ge = lettering->CalcTextSizeA(ppx, FLT_MAX, 0, plus.c_str());
            const ImVec2 at(std::round(c.x - ge.x * 0.5f), std::round(c.y - ge.y * 0.5f - 46 * u * ease_out(t)));
            const float a = t < 0.75f ? 1.0f : (1.0f - t) / 0.25f;
            list->AddText(lettering, ppx, at + ImVec2(2 * u, 2 * u), IM_COL32(0, 0, 0, int(200 * a)), plus.c_str());
            list->AddText(lettering, ppx, at, alpha(mix(kHero[p], IM_COL32(255, 255, 255, 255), 0.25f), a), plus.c_str());
            g_busy_until = std::max(g_busy_until, now + 50);
        }
        if (st.shown <= 0.001f) continue;
        g_busy_until = std::max(g_busy_until, now + 400);
        g_labelled[p] = true;

        // ---- Visibility, gentle rise, continuous quiet heartbeat and dimming.
        const float age = st.since ? float(now - st.since) / 1000.0f : 10.0f;
        const float vis = ease_out(st.shown);
        float dim = (mode == Mode::Always && !low) ? 0.65f : age > 6.0f ? std::max(0.75f, 1.0f - (age - 6.0f) / 1.5f * 0.25f) : 1.0f;
        if (critical) dim = std::max(dim, 0.95f);
        // Heartbeat: two strong lub-dubs when it first appears, then a gentle ongoing pulse while low.
        float heart_beat = 0;
        if (st.beat && age < 2.0f) {
            auto bump = [&](float t0) { const float x = (age - t0) / 0.16f; return x > 0 && x < 1 ? std::sin(x * 3.14159f) : 0.0f; };
            heart_beat = bump(0.30f) + 0.6f * bump(0.48f) + bump(1.10f) + 0.6f * bump(1.28f);
        } else if (low || critical) {
            const float period = critical ? 1.05f : 1.55f;
            const float ph = std::fmod(float(now % 100000u) / 1000.0f, period);
            auto bump = [&](float t0) { const float x = (ph - t0) / 0.15f; return x > 0 && x < 1 ? std::sin(x * 3.14159f) : 0.0f; };
            heart_beat = (bump(0.0f) + 0.55f * bump(0.18f)) * (critical ? 0.95f : 0.65f);
        }
        const float a = vis * dim;
        const float rise = std::round((1.0f - vis) * 4 * u);
        const float mid_y = std::round(footer_y + rise);

        // Contents: "Buy <cost>" rendered with the exact same HD HUD atlas, size, colours & baseline as Kills.
        const ImU32 label_col = alpha(mix(IM_COL32(0xD8, 0xB2, 0x5A, 255), IM_COL32(255, 232, 160, 255), 0.35f * heart_beat), a);
        const ImU32 num_col = alpha(mix(IM_COL32(0xFF, 0xED, 0xC6, 255), IM_COL32(255, 255, 240, 255), 0.35f * heart_beat), a);
        if (hud_atlas.valid) {
            // Exact same 512 x 384 metrics as Kills in scene_renderer.cpp:
            // label_h = 11.2, number_h = 13.8, gap = 2.5, top = 17.0, shadow dx=0.7 dy=-0.7 alpha=160/255.
            constexpr float label_h = 11.2f, number_h = 13.8f, gap512 = 2.5f, top512 = 17.0f;
            const float w512 = atlas_text_width(label_text, label_h) + gap512 + atlas_text_width(price_text.c_str(), number_h);
            const float plate_l512 = kPlateL[p] * 512.0f, plate_r512 = kPlateR[p] * 512.0f;
            const float health_cx512 = plate_l512 + 87.5f;
            const float x_base = std::clamp(health_cx512 - w512 * 0.5f, plate_l512 + 6.0f, plate_r512 - w512 - 5.0f);
            const float top_anim = top512 - rise * (384.0f / pic_h);
            for (int pass = 0; pass < 2; ++pass) {
                const float dx = pass ? 0.0f : 0.7f, dy = pass ? 0.0f : -0.7f;
                const ImU32 lc = pass ? label_col : IM_COL32(0, 0, 0, int(160 * a));
                const ImU32 nc = pass ? num_col : IM_COL32(0, 0, 0, int(160 * a));
                float px = x_base + dx;
                px = draw_atlas_text(label_text, px, top_anim - (number_h - label_h) * 0.45f + dy, label_h, lc) + gap512;
                draw_atlas_text(price_text.c_str(), px, top_anim + dy, number_h, nc);
            }
        } else {
            float x = std::round(cx - w * 0.5f);
            const float o = std::max(1.0f, 1.8f * u);
            const ImU32 sc = IM_COL32(0, 0, 0, int(190 * a));
            auto draw_shadowed = [&](float px, ImVec2 pos_at, ImU32 col, const char *txt) {
                list->AddText(font, px, pos_at + ImVec2(o, o * 1.15f), sc, txt);
                list->AddText(font, px, pos_at, col, txt);
            };
            if (label_text[0]) {
                const ImVec2 lp(x, std::round(mid_y - le.y * 0.5f + (num_px - label_px) * 0.14f));
                draw_shadowed(label_px, lp, label_col, label_text);
                x += le.x + gap;
            }
            const ImVec2 tp(std::round(x), std::round(mid_y - pe.y * 0.5f));
            draw_shadowed(num_px, tp, num_col, price_text.c_str());
        }
    }
}

}  // namespace gdl::health_hint
