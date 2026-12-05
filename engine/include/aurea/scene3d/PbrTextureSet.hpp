#pragma once

#include "aurea/core/Result.hpp"
#include "aurea/scene3d/SceneAsset.hpp"

#include <atomic>

namespace aurea::scene3d {

enum class PbrTextureChannel : u8 { Red, Green, Blue, Alpha, Luminance };

struct PbrTextureMapView {
    const Image* image = nullptr;
    PbrTextureChannel channel = PbrTextureChannel::Red;
    // Same order as the renderer: UV repeat, clockwise rotation (radians), offset.
    Vec2 scale{1.0f, 1.0f};
    Vec2 offset{};
    f32 rotation = 0.0f;
    Wrap wrapS = Wrap::Repeat;
    Wrap wrapT = Wrap::Repeat;
};

struct PbrTextureSetView {
    PbrTextureMapView baseColor; ///< sRGB color, linear alpha
    PbrTextureMapView normal;    ///< Tangent-space RGB, +Y by default
    PbrTextureMapView orm;       ///< Linear R = AO, G = roughness, B = metalness
    PbrTextureMapView occlusion, roughness, metallic; ///< Separate maps override ORM channels
    PbrTextureMapView emissive;  ///< sRGB color
    PbrTextureMapView height;    ///< Linear relief, also used by height masks
    Vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    Vec3 emissiveFactor{1.0f, 1.0f, 1.0f};
    Vec3 emissiveColor{};        ///< Linear fallback when there is no emissive map
    f32 roughnessFactor = 1.0f;
    f32 metallicFactor = 1.0f;
    f32 metallicFallback = 0.0f;
    f32 occlusionStrength = 1.0f;
    f32 normalStrength = 1.0f;
    bool invertNormalY = false;
};

/// Curvature selects valleys in the height map for a one-texel neighborhood.
enum class PbrTextureMaskMode : u8 { Uniform, Image, Noise, Height, Curvature };

struct PbrTextureBlendSettings {
    PbrTextureMaskMode mode = PbrTextureMaskMode::Uniform;
    f32 strength = 1.0f;
    PbrTextureMapView mask;
    f32 threshold = 0.5f;
    f32 softness = 1.0f;
    f32 noiseScale = 8.0f; ///< Coarse cells across a UV tile
    u32 seed = 0;
    bool invertMask = false;
};

struct PbrTextureBakeLimits {
    u32 maxSide = 1024;
    u64 maxBytes = 16ull << 20;
    const std::atomic<bool>* cancel = nullptr;
};

struct PbrBakedTextureSet {
    Image baseColor, normal, orm, emissive;
};

/// Bake once in UV space on edit/import. Base color and ORM are always emitted.
/// Empty normal/emissive images mean those slots are unused. Leaves out unchanged
/// on failure. Input images must stay alive until the call returns.
[[nodiscard]] Status bake_pbr_texture_set(const PbrTextureSetView& base, const PbrTextureSetView* overlay,
    const PbrTextureBlendSettings& settings, const PbrTextureBakeLimits& limits, PbrBakedTextureSet& out) noexcept;

} // namespace aurea::scene3d
