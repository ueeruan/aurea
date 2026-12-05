#pragma once

#include "aurea/core/Math.hpp"

#include <array>

namespace aurea::scene3d {

// Pattern order is shared with the PBR shader. The shader uniform reserves 0
// for materials without a profile, so it receives one plus this value.
enum class MetalPattern : u32 { Smooth, Brushed, Hammered, Oxidized };

struct MetalFinish {
    f32 anisotropy = 0.0f;
    f32 direction = 0.0f;   // radians in the tangent frame
    f32 amount = 0.0f;
    MetalPattern pattern = MetalPattern::Smooth;
};

struct MetalPreset {
    Vec3 reflectance;       // linear RGB Fresnel reflectance at normal incidence
    f32 roughness;          // perceptual roughness
    MetalFinish finish;
};

inline constexpr u32 kFirstMetalModelPreset = 8;

// Profile IDs are one-based and stored in projects. Append new materials.
// Reference reflectance: Filament's "baseColor for common metals" table
// (converted from sRGB), and Sébastien Lagarde's measured-index derivation
// for chromium. Stainless steel approximates an iron alloy. Darkened steel
// uses a darker base to represent its surface treatment.
inline constexpr std::array<MetalPreset, 10> kMetalPresets{{
    {{0.8073f, 0.8276f, 0.8276f}, 0.10f, {}},                                      // Polished aluminum
    {{0.8073f, 0.8276f, 0.8276f}, 0.25f, {0.74f, 0.0f, 0.65f, MetalPattern::Brushed}}, // Brushed aluminum
    {{0.5496f, 0.5561f, 0.5543f}, 0.045f, {}},                                     // Polished chrome
    {{0.5542f, 0.5705f, 0.5705f}, 0.32f, {0.82f, 0.0f, 0.72f, MetalPattern::Brushed}}, // Brushed stainless steel
    {{0.9331f, 0.5071f, 0.3424f}, 0.12f, {}},                                      // Polished copper
    {{0.9331f, 0.5071f, 0.3424f}, 0.27f, {0.00f, 0.0f, 0.85f, MetalPattern::Hammered}}, // Hammered copper
    {{0.9551f, 0.7874f, 0.3070f}, 0.37f, {0.22f, 0.0f, 0.27f, MetalPattern::Brushed}}, // Satin brass
    {{1.0000f, 0.6921f, 0.2846f}, 0.23f, {0.69f, 0.0f, 0.62f, MetalPattern::Brushed}}, // Brushed gold
    {{0.5382f, 0.4919f, 0.4339f}, 0.35f, {0.30f, 0.0f, 0.24f, MetalPattern::Brushed}}, // Titanium
    {{0.2350f, 0.2670f, 0.3000f}, 0.44f, {0.00f, 0.0f, 0.78f, MetalPattern::Oxidized}}, // Darkened steel
}};

[[nodiscard]] constexpr bool has_metal_finish(u32 profile) noexcept {
    return profile > 0 && profile <= kMetalPresets.size();
}

[[nodiscard]] constexpr MetalFinish metal_finish(u32 profile) noexcept {
    return has_metal_finish(profile) ? kMetalPresets[profile - 1].finish : MetalFinish{};
}

} // namespace aurea::scene3d
