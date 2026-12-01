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

// The arcade HUD's four player plates along the bottom of the 4:3 picture (fractions of its width / height),
// measured on the HUD (P1 yellow, P2 blue, credits in the middle, P3 red, P4 green): left, right, top edge.
constexpr float kPlateL[4] = {0.003f, 0.222f, 0.566f, 0.784f};
constexpr float kPlateR[4] = {0.219f, 0.436f, 0.781f, 0.998f};
constexpr float kPlateTop = 0.812f;
// The HEALTH number's centre in each plate (fraction of the HUD width).
constexpr float kHealthX[4] = {0.172f, 0.391f, 0.734f, 0.953f};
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

// A heart: two lobes and a point, with a soft highlight.
void heart(ImDrawList *l, ImVec2 c, float r, ImU32 col, float a) {
    const float lobe = r * 0.52f;
    l->AddCircleFilled(c + ImVec2(-r * 0.46f, -r * 0.18f), lobe, alpha(col, a), 16);
    l->AddCircleFilled(c + ImVec2(r * 0.46f, -r * 0.18f), lobe, alpha(col, a), 16);
    l->AddTriangleFilled(c + ImVec2(-r * 0.95f, -r * 0.02f), c + ImVec2(r * 0.95f, -r * 0.02f), c + ImVec2(0, r * 0.92f), alpha(col, a));
    l->AddCircleFilled(c + ImVec2(-r * 0.52f, -r * 0.34f), lobe * 0.36f, IM_COL32(255, 255, 255, int(110 * a)), 10);
}
// A gold coin with a rim and a stamped centre.
void coin(ImDrawList *l, ImVec2 c, float r, float a) {
    l->AddCircleFilled(c, r, IM_COL32(150, 98, 24, int(255 * a)), 20);
    l->AddCircleFilled(c - ImVec2(0, r * 0.08f), r * 0.86f, IM_COL32(246, 196, 78, int(255 * a)), 20);
    l->AddCircle(c - ImVec2(0, r * 0.08f), r * 0.56f, IM_COL32(184, 124, 34, int(230 * a)), 16, std::max(1.0f, r * 0.14f));
    l->AddCircleFilled(c + ImVec2(-r * 0.32f, -r * 0.42f), r * 0.16f, IM_COL32(255, 248, 210, int(200 * a)), 8);
}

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
    const float u = pic_h / 1080.0f * std::clamp(ui_scale, 0.75f, 1.5f);
    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.1f);
    ImFont *font = ::ui::font(::ui::Font::Semibold);
    // Fixed colours: the shared palette is only set while a menu draws.
    constexpr ImU32 kGold = IM_COL32(242, 192, 84, 255), kIvory = IM_COL32(240, 229, 207, 255);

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

        const bool can_buy = mode != Mode::Off && price >= 0 && seat.in_level && seat.device != Device::None && seat.gold >= price;
        // Low with hysteresis: a hint that is up stays until the health is clearly back (food, a top-up).
        const bool low = seat.health < (st.since ? kKeep : kLow);
        const bool critical = seat.health < kCritical;
        if (seat.health >= kRearm || !seat.in_level) st.armed = true;
        const bool recent_buy = st.bought && now - st.bought < 1400;
        // Refused for want of gold: shown for a moment whatever the health (the player asked).
        const bool refusing = st.refused && now - st.refused < 1900 && mode != Mode::Off && price > 0 && seat.in_level && seat.device != Device::None;
        if (st.refused && !refusing && now - st.refused >= 1900) st.refused = 0;
        const bool want = ((can_buy && (mode == Mode::Always || low)) || refusing) && !recent_buy;
        if (want && !st.since) { st.since = now; st.beat = st.armed && low; if (low) st.armed = false; }
        if (!want) st.since = 0;
        st.shown = std::clamp(st.shown + (want ? dt / 0.28f : -dt / 0.35f), 0.0f, 1.0f);

        // Geometry: the pill sits above the plate, centred over the HEALTH number but kept inside the plate.
        const float plate_l = pic.x + kPlateL[p] * pic_w, plate_r = pic.x + kPlateR[p] * pic_w, top = pic.y + kPlateTop * pic_h;
        const float h = std::round(46 * u), pad = std::round(14 * u), gap = std::round(9 * u);
        const float glyph_h = std::round(31 * u);
        // Refused: the coin and how much gold is missing ("136 more") in place of the price, in red.
        const bool label = !refusing && !g_labelled[p] && mode != Mode::Off;
        const char *label_text = "Buy health";
        const std::string price_text = refusing ? std::to_string(st.missing) + " more" : price > 0 ? std::to_string(price) : std::string("Free");
        const float text_px = std::round(25 * u), label_px = std::round(22 * u);
        float glyph_w = 0;
        const bool keyboard = seat.device == Device::KeyboardP1 || seat.device == Device::KeyboardP2;
        const char *key = seat.device == Device::KeyboardP2 ? "Num 4" : "H";
        const theme::Pad pad_style = seat.device == Device::PlayStation ? theme::Pad::PlayStation : seat.device == Device::Nintendo ? theme::Pad::Nintendo : theme::Pad::Xbox;
        glyph_w = keyboard ? theme::keycap(nullptr, ImVec2(), glyph_h, key) : theme::pad_glyph(nullptr, ImVec2(), glyph_h, theme::Prompt::Extra, pad_style);
        const ImVec2 pe = font->CalcTextSizeA(text_px, FLT_MAX, 0, price_text.c_str());
        const ImVec2 le = font->CalcTextSizeA(label_px, FLT_MAX, 0, label_text);
        const float heart_r = std::round(12 * u), coin_r = price > 0 ? std::round(10 * u) : 0.0f;
        float w = pad + glyph_w + gap + (label ? le.x + gap : 0.0f) + heart_r * 2 + gap + (coin_r > 0 ? coin_r * 2 + std::round(4 * u) : 0.0f) + pe.x + pad;
        const float cx = std::clamp(pic.x + kHealthX[p] * pic_w, plate_l + w * 0.5f + 2 * u, plate_r - w * 0.5f - 2 * u);
        if (st.shown > 0) st.pos_x = cx;

        // ---- The purchase: a gold ring opening, embers and "+N" rising in the hero's colour.
        if (st.bought && now - st.bought < 1400) {
            const float t = float(now - st.bought) / 1400.0f;
            const ImVec2 c(st.pos_x, top - h * 0.5f - std::round(10 * u));
            const float ring = ease_out(std::min(1.0f, t * 2.2f));
            list->AddCircle(c, h * (0.6f + 1.4f * ring), IM_COL32(255, 214, 120, int(200 * (1.0f - ring))), 40, std::max(1.0f, 2.5f * u * (1.0f - ring) + 1));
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
        if (want && label && !refusing && st.shown >= 1.0f && st.since && now - st.since > 2500) g_labelled[p] = true;   // seen: next time no words

        // ---- Visibility, rise, beats and dimming.
        const float age = st.since ? float(now - st.since) / 1000.0f : 10.0f;
        const float vis = ease_out(st.shown);
        float dim = (mode == Mode::Always && !low) ? 0.55f : age > 6.0f ? std::max(0.62f, 1.0f - (age - 6.0f) / 1.5f * 0.38f) : 1.0f;
        if (critical || refusing) dim = std::max(dim, 0.9f);
        float beat = 0;
        if (st.beat && age < 2.0f) {   // two heartbeats ("lub-dub") then still
            auto bump = [&](float t0) { const float x = (age - t0) / 0.16f; return x > 0 && x < 1 ? std::sin(x * 3.14159f) : 0.0f; };
            beat = bump(0.30f) + 0.6f * bump(0.48f) + bump(1.10f) + 0.6f * bump(1.28f);
        }
        // Critical health: the heart alone keeps a slow, quiet beat (the pill itself stays still).
        float heart_beat = beat;
        if (critical && age >= 2.0f) {
            const float ph = std::fmod(float(now % 100000u) / 1000.0f, 1.25f) / 0.16f;
            heart_beat = ph < 1.0f ? std::sin(ph * 3.14159f) * 0.8f : 0.0f;
        }
        // Refused: one quick shake.
        float shake = 0;
        if (refusing) {
            const float rt = float(now - st.refused) / 1000.0f;
            if (rt < 0.45f) shake = std::sin(rt * 48.0f) * (1.0f - rt / 0.45f) * 6.0f * u;
        }
        // Bought: a short bright pop as it goes.
        const float flash = st.bought && now - st.bought < 260 ? 1.0f - float(now - st.bought) / 260.0f : 0.0f;
        const float a = vis * dim;
        const float scale = 1.0f + 0.07f * beat + 0.08f * flash;
        const float rise = std::round((1.0f - vis) * 8 * u);
        const float bw = w * scale, bh = h * scale;
        const ImVec2 b0(std::round(cx - bw * 0.5f + shake), std::round(top - std::round(12 * u) - bh + rise)), b1(b0.x + bw, b0.y + bh);
        const ImVec2 mid((b0.x + b1.x) * 0.5f, (b0.y + b1.y) * 0.5f);

        // Glow in the hero's colour behind it while it beats, a shadow below.
        if (beat > 0) for (int i = 3; i >= 1; --i) list->AddRectFilled(b0 - ImVec2(i * 4 * u, i * 4 * u), b1 + ImVec2(i * 4 * u, i * 4 * u), alpha(kHero[p], 0.07f * beat * a), bh * 0.5f + i * 4 * u);
        list->AddRectFilled(b0 + ImVec2(0, 3 * u), b1 + ImVec2(0, 3 * u), IM_COL32(0, 0, 0, int(120 * a)), bh * 0.5f);
        // Obsidian body, warm at the top, a gold rim, the hero's colour as a thin underline.
        {
            const int first = list->VtxBuffer.Size;
            list->AddRectFilled(b0, b1, IM_COL32(255, 255, 255, 255), bh * 0.5f);
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(list, first, list->VtxBuffer.Size, b0, ImVec2(b0.x, b1.y), IM_COL32(44, 32, 28, 255), IM_COL32(14, 10, 11, 255));
            for (int i = first; i < list->VtxBuffer.Size; ++i) {
                ImU32 &col = list->VtxBuffer[i].col;
                col = (col & ~IM_COL32_A_MASK) | (ImU32(232 * a) << IM_COL32_A_SHIFT);
            }
        }
        const ImU32 rim = refusing ? IM_COL32(214, 70, 52, 255) : mix(IM_COL32(150, 110, 54, 255), kGold, 0.4f + 0.6f * beat);
        list->AddRect(b0, b1, alpha(rim, a), bh * 0.5f, std::max(1.0f, 1.4f * u));
        if (flash > 0) list->AddRectFilled(b0, b1, IM_COL32(255, 236, 180, int(150 * flash)), bh * 0.5f);
        list->AddLine(ImVec2(b0.x + bh * 0.6f, b1.y - std::max(1.0f, u)), ImVec2(b1.x - bh * 0.6f, b1.y - std::max(1.0f, u)), alpha(kHero[p], 0.85f * a), std::max(1.0f, 1.6f * u));
        // A small caret pointing down at the HEALTH number.
        const float cr = std::round(5 * u);
        const float caret_x = std::clamp(pic.x + kHealthX[p] * pic_w, b0.x + bh * 0.6f, b1.x - bh * 0.6f);
        list->AddTriangleFilled(ImVec2(caret_x - cr, b1.y - 1), ImVec2(caret_x + cr, b1.y - 1), ImVec2(caret_x, b1.y + cr), alpha(refusing ? IM_COL32(214, 70, 52, 255) : mix(IM_COL32(150, 110, 54, 255), kGold, 0.5f), a));

        // Contents, left to right: the button, "Buy health" (first time), the heart, the coin and price.
        float x = b0.x + pad * scale;
        const float gy = mid.y - glyph_h * 0.5f;
        {
            ImDrawList *gl = list;
            const int first = gl->VtxBuffer.Size;
            if (keyboard) theme::keycap(gl, ImVec2(x, gy), glyph_h, key);
            else theme::pad_glyph(gl, ImVec2(x, gy), glyph_h, theme::Prompt::Extra, pad_style);
            for (int i = first; i < gl->VtxBuffer.Size; ++i) {
                ImU32 &col = gl->VtxBuffer[i].col;
                col = (col & ~IM_COL32_A_MASK) | (ImU32(float((col >> IM_COL32_A_SHIFT) & 0xFF) * a) << IM_COL32_A_SHIFT);
            }
            x += glyph_w + gap;
        }
        if (label) {
            list->AddText(font, label_px, ImVec2(std::round(x), std::round(mid.y - le.y * 0.5f)), alpha(refusing ? IM_COL32(240, 120, 100, 255) : kIvory, a), label_text);
            x += le.x + gap;
        }
        heart(list, ImVec2(x + heart_r, mid.y + heart_r * 0.08f), heart_r * (1.0f + 0.18f * heart_beat), refusing ? mix(kHero[p], IM_COL32(90, 84, 80, 255), 0.6f) : kHero[p], a);
        x += heart_r * 2 + gap;
        if (coin_r > 0) { coin(list, ImVec2(x + coin_r, mid.y), coin_r, a); x += coin_r * 2 + std::round(4 * u); }
        const ImVec2 tp(std::round(x), std::round(mid.y - pe.y * 0.5f));
        list->AddText(font, text_px, tp + ImVec2(u, u), IM_COL32(0, 0, 0, int(160 * a)), price_text.c_str());
        list->AddText(font, text_px, tp, alpha(refusing ? IM_COL32(240, 104, 84, 255) : IM_COL32(255, 222, 140, 255), a), price_text.c_str());
    }
}

}  // namespace gdl::health_hint
