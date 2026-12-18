#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace gdl::scene_render::weather {

// Highest solid surface above each patch of the playfield. Particles and
// surfaces share this data at c256 of the frame CB (scene_shelter_shader.inl).
struct Shelter {
    static constexpr int side = 120;
    static constexpr float scale = 1.6f;  // samples per world unit
    static constexpr unsigned offset = 4096;
    float x0 = 0, z0 = 0, density = scale, valid = 0;
    std::array<float, side * side> top{};

    void begin(float x, float z) {
        x0 = (std::floor(x * scale) - side / 2) / scale;
        z0 = (std::floor(z * scale) - side / 2) / scale;
        valid = 0;
        top.fill(-1.e8f);
    }
    bool exposed(float x, float y, float z) const {
        const float u = (x - x0) * scale, v = (z - z0) * scale;
        return valid && u >= 0 && v >= 0 && u < side && v < side &&
               y + 0.06f >= top[int(v) * side + int(u)];
    }

    // Conservative triangle versus square test. Expand each edge by the
    // cell's projected half-width so even a thin beam between samples blocks
    // drops. Use the upper bound of the plane over the cell on sloped roofs.
    void triangle(const float* a, const float* b, const float* c) {
        const float ax = (a[0] - x0) * scale, az = (a[2] - z0) * scale;
        const float bx = (b[0] - x0) * scale, bz = (b[2] - z0) * scale;
        const float cx = (c[0] - x0) * scale, cz = (c[2] - z0) * scale;
        const float sx = bx - ax, sz = bz - az, tx = cx - ax, tz = cz - az;
        const float det = sx * tz - sz * tx;
        if (std::abs(det) < 1.e-6f || !std::isfinite(det + a[1] + b[1] + c[1])) return;
        const float xmin = std::min({ax,bx,cx}), xmax = std::max({ax,bx,cx});
        const float zmin = std::min({az,bz,cz}), zmax = std::max({az,bz,cz});
        if (xmax < 0 || zmax < 0 || xmin >= side || zmin >= side) return;
        const int x1 = int(std::min(xmax, float(side-1))), z1 = int(std::min(zmax, float(side-1)));
        const float ux = tz / det, uz = -tx / det, vx = -sz / det, vz = sx / det;
        const float du = 0.5f * (std::abs(ux) + std::abs(uz));
        const float dv = 0.5f * (std::abs(vx) + std::abs(vz));
        const float dw = 0.5f * (std::abs(ux + vx) + std::abs(uz + vz));
        const float sy = b[1] - a[1], ty = c[1] - a[1];
        const float dy = 0.5f * (std::abs(ux * sy + vx * ty) + std::abs(uz * sy + vz * ty));
        const float ymax = std::max({a[1], b[1], c[1]});
        for (int z = int(std::max(0.f,zmin)); z <= z1; ++z) {
            for (int x = int(std::max(0.f,xmin)); x <= x1; ++x) {
                const float u = ux * (x + 0.5f - ax) + uz * (z + 0.5f - az);
                const float v = vx * (x + 0.5f - ax) + vz * (z + 0.5f - az);
                if (u < -du || v < -dv || u + v > 1.f + dw) continue;
                float& h = top[z * side + x];
                h = std::max(h, std::min(ymax, a[1] + u*sy + v*ty + dy));
                valid = 1;
            }
        }
    }
};
static_assert(Shelter::offset + sizeof(Shelter) <= 65536);
} // namespace gdl::scene_render::weather
