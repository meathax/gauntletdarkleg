#pragma once

#include "scene_capture.h"
#include "scene_geometry.h"

#include <cstdint>
#include <string_view>

namespace gdl::scene_render {

enum class MaterialClass : uint32_t {
    kUnknown = 0,
    kLightmappedWorld = 1,
    kLitSurface = 2,
    kPrelitSurface = 3,
    kEmissiveEffect = 4,
    kTransparentSurface = 5,
    kSmoke = 6,
    kReflectiveMetal = 7,
    kWater = 8,
    kGlass = 9,
};

enum class MaterialConfidence : uint32_t {
    kFallback = 0,
    kMeasured = 1,
    kAuthored = 2,
};

struct MaterialProfile {
    MaterialClass cls = MaterialClass::kUnknown;
    float roughness = 1.0f;
    float metallic = 0.0f;
    float emission = 0.0f;
    float authored_lighting = 1.0f;
    MaterialConfidence confidence = MaterialConfidence::kFallback;
    bool conservative = true;
};

struct SurfaceMaterial {
    MaterialClass cls = MaterialClass::kUnknown;
    float roughness = 1.0f;
    float metallic = 0.0f;
    float emission = 0.0f;
    float authored_lighting = 1.0f;
    MaterialConfidence confidence = MaterialConfidence::kFallback;
    bool conservative = true;
};

// Vapour: rain, mist layers, haze and light rays. Translucent and grey, so the colour rule would call them glass.
enum class TextureFinish { Painted, Stone, Foliage, Timber, Metal, Fabric, Skin, Liquid, Vapour };
TextureFinish texture_finish(std::string_view name);

struct SurfaceDraw {
    uint8_t blend_src = 1;
    uint8_t blend_dst = 5;
    bool zwrite = true;
    float alpha = 1.0f;
    unsigned shade = 0;
    float average_colour[3] = {0.5f, 0.5f, 0.5f};
};

SurfaceMaterial classify_surface(const gdl::scene::SceneObject& object,
                                const gdl::scene::Mesh& mesh,
                                const SurfaceDraw& state,
                                bool lightmapped,
                                bool enhanced_pbr = false);
MaterialProfile material_profile_for(MaterialClass cls, bool enhanced_pbr = false);
SurfaceMaterial material_profile_for(const SurfaceMaterial& material, bool enhanced_pbr);
bool valid_surface_material(const SurfaceMaterial& material);
const char* material_class_name(MaterialClass cls);

} // namespace gdl::scene_render
