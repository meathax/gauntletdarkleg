#include "scene_material.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace gdl::scene_render {
namespace {

constexpr std::array<MaterialProfile, 10> kConservativeProfiles{{
    {MaterialClass::kUnknown, 1.0f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kFallback, true},
    {MaterialClass::kLightmappedWorld, 1.0f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kAuthored, true},
    {MaterialClass::kLitSurface, 1.0f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kMeasured, true},
    {MaterialClass::kPrelitSurface, 1.0f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kAuthored, true},
    {MaterialClass::kEmissiveEffect, 1.0f, 0.0f, 1.0f, 0.0f, MaterialConfidence::kAuthored, true},
    {MaterialClass::kTransparentSurface, 1.0f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kMeasured, true},
    {MaterialClass::kSmoke, 1.0f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kMeasured, true},
    {MaterialClass::kReflectiveMetal, 1.0f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kMeasured, true},
    {MaterialClass::kWater, 1.0f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kMeasured, true},
    {MaterialClass::kGlass, 1.0f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kMeasured, true},
}};

constexpr std::array<MaterialProfile, 10> kEnhancedProfiles{{
    {MaterialClass::kUnknown, 1.0f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kFallback, true},
    {MaterialClass::kLightmappedWorld, 0.86f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kAuthored, false},
    {MaterialClass::kLitSurface, 0.74f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kMeasured, false},
    {MaterialClass::kPrelitSurface, 0.82f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kAuthored, false},
    {MaterialClass::kEmissiveEffect, 0.72f, 0.0f, 1.0f, 0.0f, MaterialConfidence::kAuthored, false},
    {MaterialClass::kTransparentSurface, 0.32f, 0.0f, 0.0f, 0.75f, MaterialConfidence::kMeasured, false},
    {MaterialClass::kSmoke, 1.0f, 0.0f, 0.0f, 0.5f, MaterialConfidence::kMeasured, false},
    {MaterialClass::kReflectiveMetal, 0.30f, 0.86f, 0.0f, 1.0f, MaterialConfidence::kMeasured, false},
    {MaterialClass::kWater, 0.12f, 0.0f, 0.0f, 1.0f, MaterialConfidence::kMeasured, false},
    {MaterialClass::kGlass, 0.10f, 0.0f, 0.0f, 0.25f, MaterialConfidence::kMeasured, false},
}};

bool is_water(const SurfaceDraw& state) {
    return state.average_colour[2] > state.average_colour[0] * 1.24f &&
           state.average_colour[2] > state.average_colour[1] * 1.05f &&
           state.average_colour[2] > 0.24f;
}

bool is_glass(const SurfaceDraw& state) {
    const float channel_min = std::min({state.average_colour[0], state.average_colour[1],
                                        state.average_colour[2]});
    const float channel_max = std::max({state.average_colour[0], state.average_colour[1],
                                        state.average_colour[2]});
    // mid-tone neutral panes only: bright neutral translucent art is mist, rain or a light ray, not glass
    return !state.zwrite && channel_max - channel_min <= 0.10f && channel_max <= 0.62f;
}

void apply_profile(SurfaceMaterial& material, bool enhanced_pbr) {
    const MaterialProfile profile = material_profile_for(material.cls, enhanced_pbr);
    material.roughness = profile.roughness;
    material.metallic = profile.metallic;
    material.emission = profile.emission;
    material.authored_lighting = profile.authored_lighting;
    material.confidence = profile.confidence;
    material.conservative = profile.conservative;
}

} // namespace

SurfaceMaterial classify_surface(const gdl::scene::SceneObject& object,
                                const gdl::scene::Mesh& mesh,
                                const SurfaceDraw& state,
                                bool lightmapped,
                                bool enhanced_pbr) {
    SurfaceMaterial material;
    const bool additive = (state.blend_src == 4 && state.blend_dst == 1) ||
                          (state.blend_src == 1 && state.blend_dst == 4) ||
                          (mesh.path == gdl::scene::kPathC && (object.flags & 0x800000u));
    const bool multiply = state.blend_src == 2 && state.blend_dst == 0;
    const bool translucent = !state.zwrite || state.blend_dst != 5 || state.alpha < 0.999f;
    const unsigned shade = state.shade;

    if (multiply) {
        material.cls = MaterialClass::kSmoke;
    } else if (additive) {
        material.cls = MaterialClass::kEmissiveEffect;
    } else if (state.blend_dst == 5 && !state.zwrite && is_water(state)) {
        material.cls = MaterialClass::kWater;
    } else if (translucent && is_glass(state)) {
        material.cls = MaterialClass::kGlass;
    } else if (translucent) {
        material.cls = MaterialClass::kTransparentSurface;
    } else if (lightmapped) {
        // Type 7 is the light-mapped world (docs/render_pipeline_2.md); 0x0E / 0x0F are only the texture-override
        // variants of other types. Neither says "metal": classifying them so turned whole floors into mirrors.
        // Metal comes from texture names (TextureFinish::Metal) in the renderer instead.
        material.cls = MaterialClass::kLightmappedWorld;
    } else if (shade == 1 || shade == 3) {
        material.cls = MaterialClass::kLitSurface;
    } else if (shade == 2 || shade == 4) {
        material.cls = MaterialClass::kPrelitSurface;
    }

    apply_profile(material, enhanced_pbr);
    if (material.cls == MaterialClass::kEmissiveEffect) {
        material.emission =
            std::clamp(static_cast<float>(object.bright) / 255.0f + 0.5f, 0.5f, 2.0f);
    }
    return material;
}

MaterialProfile material_profile_for(MaterialClass cls, bool enhanced_pbr) {
    const auto index = static_cast<std::size_t>(cls);
    if (index >= kConservativeProfiles.size()) return kConservativeProfiles.front();
    return enhanced_pbr ? kEnhancedProfiles[index] : kConservativeProfiles[index];
}

SurfaceMaterial material_profile_for(const SurfaceMaterial& material, bool enhanced_pbr) {
    SurfaceMaterial result = material;
    const float emission = material.emission;
    apply_profile(result, enhanced_pbr);
    result.emission = emission;
    return result;
}

TextureFinish texture_finish(std::string_view name) {
    using F = TextureFinish;
    static constexpr struct { std::string_view word; F finish; } rules[] = {
        {"RAIN", F::Vapour}, {"MIST", F::Vapour}, {"MYST", F::Vapour}, {"HAZE", F::Vapour}, {"HAZY", F::Vapour},
        {"FOG", F::Vapour}, {"CLOUD", F::Vapour}, {"STEAM", F::Vapour}, {"SMOKE", F::Vapour}, {"LIGHTRAY", F::Vapour},
        {"DRIP", F::Vapour},
        {"GRASS", F::Foliage}, {"LEAF", F::Foliage}, {"LEAVES", F::Foliage}, {"MOSS", F::Foliage},
        {"VINE", F::Foliage}, {"OVERGRO", F::Foliage}, {"BUSH", F::Foliage}, {"FERN", F::Foliage},
        {"IVY", F::Foliage}, {"SHRUB", F::Foliage}, {"HEDGE", F::Foliage},
        {"BARK", F::Timber}, {"WOOD", F::Timber}, {"PLANK", F::Timber}, {"TIMBER", F::Timber},
        {"TREE", F::Timber}, {"LOG", F::Timber}, {"CRATE", F::Timber}, {"BARREL", F::Timber},
        {"DECK", F::Timber}, {"BEAM", F::Timber},
        {"STONE", F::Stone}, {"ROCK", F::Stone}, {"BRICK", F::Stone}, {"COBBLE", F::Stone},
        {"MARBLE", F::Stone}, {"GRAVEL", F::Stone}, {"CLIFF", F::Stone}, {"TILE", F::Stone},
        {"CHECKER", F::Stone}, {"BUTTRESS", F::Stone}, {"CREVASSE", F::Stone}, {"PILLAR", F::Stone},
        {"SLAB", F::Stone}, {"GRANITE", F::Stone}, {"SLATE", F::Stone}, {"WALL", F::Stone},
        {"IRON", F::Metal}, {"CHAIN", F::Metal}, {"METAL", F::Metal}, {"STEEL", F::Metal},
        {"ARMOR", F::Metal}, {"CHAINMAIL", F::Metal}, {"GOLD", F::Metal}, {"SILVER", F::Metal},
        {"CHROME", F::Metal}, {"BRASS", F::Metal},
        {"BRONZE", F::Metal}, {"COPPER", F::Metal}, {"SWORD", F::Metal}, {"SHIELD", F::Metal},
        {"BLADE", F::Metal}, {"GRATE", F::Metal},
        {"CLOTH", F::Fabric}, {"LEATHER", F::Fabric}, {"FUR", F::Fabric}, {"FLAG", F::Fabric},
        {"BANNER", F::Fabric}, {"TENT", F::Fabric}, {"SAIL", F::Fabric}, {"AWNING", F::Fabric},
        {"ROPE", F::Fabric}, {"CARPET", F::Fabric}, {"RUG", F::Fabric}, {"TAPESTRY", F::Fabric},
        {"FLESH", F::Skin}, {"SKIN", F::Skin},
        {"BLOOD", F::Liquid}, {"WATER", F::Liquid}, {"RIVER", F::Liquid}, {"MARSH", F::Liquid},
        {"SEA", F::Liquid}, {"MURKY", F::Liquid}, {"POOL", F::Liquid}, {"POND", F::Liquid},
        {"STREAM", F::Liquid}, {"FOUNTAIN", F::Liquid}
    };
    for (const auto& rule : rules)
        if (name.find(rule.word) != std::string_view::npos) return rule.finish;
    // The Valley's waterfall (WAT, animation frames WAT00..) and its plunge pool (LAKE, LAKE00) are not called WATER: as "painted"
    // they were de-lit and re-shaded as rough stone under ray tracing (a white fall turned into black-blotched "zebra" rock and
    // the half-transparent sheet showed the chasm through it). WAT only as the whole name or with a frame number (not WATCH...).
    if (name.find("LAKE") != std::string_view::npos) return F::Liquid;
    if (name.substr(0, 3) == "WAT" &&
        name.find_first_not_of("0123456789", 3) == std::string_view::npos) return F::Liquid;
    return F::Painted;
}

bool valid_surface_material(const SurfaceMaterial& material) {
    return static_cast<std::size_t>(material.cls) < kConservativeProfiles.size() &&
           static_cast<uint32_t>(material.confidence) <=
               static_cast<uint32_t>(MaterialConfidence::kAuthored) &&
           std::isfinite(material.roughness) && material.roughness >= 0.0f && material.roughness <= 1.0f &&
           std::isfinite(material.metallic) && material.metallic >= 0.0f && material.metallic <= 1.0f &&
           std::isfinite(material.emission) && material.emission >= 0.0f && material.emission <= 16.0f &&
           std::isfinite(material.authored_lighting) && material.authored_lighting >= 0.0f &&
           material.authored_lighting <= 1.0f;
}

const char* material_class_name(MaterialClass cls) {
    switch (cls) {
        case MaterialClass::kLightmappedWorld: return "lightmapped_world";
        case MaterialClass::kLitSurface: return "lit_surface";
        case MaterialClass::kPrelitSurface: return "prelit_surface";
        case MaterialClass::kEmissiveEffect: return "emissive_effect";
        case MaterialClass::kTransparentSurface: return "transparent_surface";
        case MaterialClass::kSmoke: return "smoke";
        case MaterialClass::kReflectiveMetal: return "reflective_metal";
        case MaterialClass::kWater: return "water";
        case MaterialClass::kGlass: return "glass";
        case MaterialClass::kUnknown: break;
    }
    return "unknown";
}

} // namespace gdl::scene_render
