// SPDX-License-Identifier: BSD-3-Clause
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace gdl::gpu {

struct SceneRenderSize {
    uint32_t width = 0;
    uint32_t height = 0;
};

// Resolve the native scene target before presentation. The setting accepts an
// integer 1..8 scale, "0"/"match", or a custom WIDTHxHEIGHT matching the view
// aspect. Invalid values deliberately fall back to the display-sized region.
inline SceneRenderSize scene_render_size(std::string_view setting,
                                         uint32_t region_width,
                                         uint32_t region_height,
                                         float aspect) {
    SceneRenderSize out{region_width, region_height};
    if (!region_width || !region_height || !(aspect > 0.0f)) return out;

    while (!setting.empty() &&
           (setting.front() == ' ' || setting.front() == '\t')) setting.remove_prefix(1);
    while (!setting.empty() &&
           (setting.back() == ' ' || setting.back() == '\t')) setting.remove_suffix(1);

    if (setting.empty() || setting == "0" || setting == "match" || setting == "display")
        return out;

    const std::string text(setting);
    uint32_t width = 0, height = 0;
    char tail = 0;
    if (std::sscanf(text.c_str(), "%ux%u%c", &width, &height, &tail) == 2 &&
        width && height) {
        const float wanted = static_cast<float>(width) / static_cast<float>(height);
        if (std::fabs(wanted - aspect) <= std::max(0.005f, aspect * 0.01f))
            return {width, height};
        return out;
    }

    unsigned scale = 0;
    if (std::sscanf(text.c_str(), "%u%c", &scale, &tail) == 1 &&
        scale >= 1 && scale <= 8) {
        height = 384u * scale;
        width = static_cast<uint32_t>(
            std::max(1.0, std::round(static_cast<double>(height) * aspect)));
        return {width, height};
    }
    return out;
}

} // namespace gdl::gpu
