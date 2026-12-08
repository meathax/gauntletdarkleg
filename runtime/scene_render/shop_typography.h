// Pixel advances in the shop atlas (64-pixel cells, printable ASCII).
#pragma once
#include "scene/scene_capture.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>
namespace gdl::scene_render {
inline constexpr unsigned char shop_advance[] = {
    12, 17, 20, 41, 24, 37, 27, 12, 20, 21, 21, 25, 14, 23, 14, 24,
    31, 25, 28, 26, 31, 25, 29, 29, 29, 29, 14, 14, 23, 23, 23, 23,
    30, 28, 25, 25, 25, 25, 27, 25, 28, 18, 19, 29, 24, 39, 29, 24,
    25, 27, 28, 24, 30, 29, 28, 36, 28, 26, 24, 17, 24, 15, 23, 23,
    14, 26, 25, 25, 27, 24, 24, 24, 28, 17, 17, 28, 17, 38, 28, 24,
    26, 26, 24, 24, 18, 28, 25, 36, 28, 25, 24, 19, 12, 19, 24,
};

inline int shop_label_art(uint64_t key) {
    switch (key) {
    case 0x01017709733bcdd7ull: return 44;
    case 0x09283acada9a1095ull: return 45;
    case 0x0b495cd6088991c2ull: return 46;
    case 0x1747d7b511e3f482ull: return 47;
    case 0x242b7b9a17193cf1ull: return 48;
    case 0x55e95550971e0752ull: return 49;
    case 0x56054a6d5d946a35ull: return 50;
    case 0x5be2cd517dcd5150ull: return 51;
    case 0x5e70e0d69b9f4e51ull: return 52;
    case 0x6899004c51df7b03ull: return 53;
    case 0x6a6d3edf12867566ull: return 54;
    case 0x8397677a699b010cull: return 55;
    case 0x874d195854441eb3ull: return 56;
    case 0xc7e78ace8e14fe6aull: return 57;
    case 0xd2b59c9c1d49d8d9ull: return 58;
    case 0xfa42484678b75cebull: return 59;
    case 0x75a4e4126a07785full: return 60;
    case 0xc336981e26c7a48aull: return 61;
    case 0xe0a19aa06afe5595ull: return 62;
    case 0xefa8184e8d0dc63eull: return 63;
    case 0x44d9214bf08861f1ull: return 64;
    default: return -1;
    }
}

struct ShopGlyph {
    char ch = 0;
    float left = 0, top = 0, width = 0, height = 0;
    uint32_t colour = 0;
};

// Read only visible queue entries, keeping each glyph attached to its original blit.
// Localized or partially captured strings keep the arcade layout.
inline std::vector<ShopGlyph> shop_glyphs(const scene::GuestRam& ram, const scene::SceneFrame& frame) {
    struct Run {
        std::vector<size_t> indices;
        std::string text;
        int left = 512, right = 0, y = 0;
        float centre() const { return (left + right) * 0.5f; }
    };
    std::array<Run, 300> runs;
    std::vector<ShopGlyph> layout(frame.blits.size());
    for (size_t i = 0; i < frame.blits.size(); ++i) {
        const auto& b = frame.blits[i];
        if (b.cls != scene::kBlitText || b.owner >= runs.size()) continue;
        const int y = std::abs(b.y);
        if ((y < 18 || y > 88) && (y < 310 || y > 383)) continue;
        auto& run = runs[b.owner];
        run.indices.push_back(i);
        run.y = y;
        run.left = std::min(run.left, b.x);
        run.right = std::max(run.right, b.x + b.w);
    }
    if (!frame.text_runs.empty()) {
        for (const auto& tr : frame.text_runs) {
            if (tr.owner >= runs.size() || !tr.exact_ascii) continue;
            auto& run = runs[tr.owner];
            if (run.indices.empty()) continue;
            size_t count = 0;
            for (char ch : tr.text) if (ch != ' ') ++count;
            if (count == run.indices.size()) run.text = tr.text;
        }
    } else {
        for (size_t owner = 0; owner < runs.size(); ++owner) {
            auto& run = runs[owner];
            if (run.indices.empty()) continue;
            const uint32_t entry = 0x802053c8u + uint32_t(owner) * 0x2cu;
            const uint32_t str = ram.u32(entry + 12);
            const int font = ram.i32(entry + 0x20);
            if (font < 0 || font >= 20) continue;
            const uint32_t face = ram.u32(0x80204330u + uint32_t(font) * 4);
            if (!ram.ok(face, 12)) continue;
            const uint32_t glyphs = ram.u32(face + 4);
            size_t count = 0;
            bool complete = false;
            for (unsigned i = 0; i < 64 && ram.ok(str + i, 1); ++i) {
                const char ch = char(ram.u8(str + i));
                if (!ch) { complete = count == run.indices.size(); break; }
                if (ch < ' ' || ch > '~') break;
                if (ch != ' ') {
                    if (count >= run.indices.size() ||
                        frame.blits[run.indices[count]].address != glyphs + uint32_t(ch) * 0x28u) break;
                    ++count;
                }
                run.text += ch;
            }
            if (!complete) run.text.clear();
        }
    }
    for (const auto& run : runs) {
        if (run.text.empty()) continue;
        std::string text = run.text;
        const bool tally = run.y == 54 || run.y == 68 || run.y == 83;
        const bool number = text.find_first_not_of("0123456789") == std::string::npos;
        const bool label = text == "GOLD" || text == "KILLS" || text == "EXP";
        if (run.y < 310 && !label && !number && text.compare(0, 6, "LEVEL ") != 0) continue;
        const bool centre_panel = std::abs(run.centre() - 256) < 27;
        const bool right_align = number && !centre_panel;
        const float centre = run.centre();
        float height = tally ? (number ? 18.f : 16.f) : run.y < 310 ? 15.f : 13.f;
        float top = run.y - (tally ? 2.f : 1.f);
        if (number && !centre_panel) {
            // The atlas digits sit lower in their 64-px cell (~y 20..52) than the arcade font 0xD
            // (stat rows 0x146..0x164) and font 4 (health row 0x16D); align them to their labels.
            if (run.y == 0x146 || run.y == 0x150 || run.y == 0x15a || run.y == 0x164) top = run.y - 4.25f;
            else if (run.y == 0x16d) top = run.y - 1.7f;
        }
        if (number && centre_panel && run.y == 344) height = 22.f;
        float max_width = centre_panel ? 56.f : 98.f;
        if (number && tally) max_width = 58.f;
        float attach = 0.f;
        // The purchase message is queued as three independent, centered lines.
        // Attach Buy to the price line only when both are present for this player.
        const bool price = text.size() > 7 && text.substr(text.size()-7) == " HEALTH" &&
                           text.find_first_not_of("0123456789") == text.size()-7;
        if (run.y >= 310 && (price || text == "BUY")) {
            for (const auto& other : runs) {
                if (std::abs(other.centre()-centre) > 4 || std::abs(run.y-other.y) > 16) continue;
                if (price && other.text == "BUY" && other.y < run.y) {
                    attach = 1; break;
                }
                if (text == "BUY" && other.y > run.y && other.text.size() > 7 &&
                    other.text.substr(other.text.size()-7) == " HEALTH" &&
                    other.text.find_first_not_of("0123456789") == other.text.size()-7) {
                    // Centre both parts on the price line using the same font metrics.
                    std::string rest = other.text;
                    rest.replace(rest.size()-6, 6, "Health");
                    for (char ch : rest) attach -= shop_advance[ch-' '];
                    top = other.y - 3.f; break;
                }
            }
            if (attach != 0) { height = 14.f; if (price) top = run.y - 3.f; }
        }
        if (text != "EXP") {
            bool initial = true;
            for (char& ch : text) {
                if (!initial && ch >= 'A' && ch <= 'Z') ch += 'a'-'A';
                initial = ch == ' ';
            }
            if (text == "Per Credit") text[0] = 'p';
        }
        int advance = 0;
        for (char ch : text) advance += shop_advance[ch-' '];
        const float buy_width = shop_advance['B'-32]+shop_advance['u'-32]+shop_advance['y'-32];
        const float extra = attach > 0 ? buy_width + shop_advance[0] : attach < 0 ? -attach + shop_advance[0] : 0;
        const float scale = std::min(height/64.f, max_width/(advance+extra));
        const float width = advance * scale;
        float x = centre - width/2;
        if (label && tally) x = run.left + 1;
        else if (right_align) x = run.right - width - 1;
        if (right_align && !tally) {
            for (unsigned player = 0; player < 4; ++player) {
                const int edge = ram.i32(0x80155d28u + 4 * player);
                if (edge >= 0 && edge <= 512 && run.right >= edge - 16 && run.right <= edge + 5) {
                    x = edge - width - 1;
                    break;
                }
            }
        }
        if (attach) x += (attach > 0 ? extra : -extra) * scale/2;
        size_t next = 0;
        for (char ch : text) {
            const float w = shop_advance[ch-' '] * scale;
            if (ch != ' ' && next < run.indices.size()) {
                const size_t i = run.indices[next++];
                uint32_t colour = frame.blits[i].colour;
                if ((colour & 0xffffffu) == 0xffffffu) colour = number ? 0xffd578 : 0xffedc6;
                layout[i] = {ch, x, top, w, height, colour};
            }
            x += w;
        }
    }
    return layout;
}
}
