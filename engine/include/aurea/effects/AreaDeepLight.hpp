#pragma once

#include "aurea/core/Types.hpp"

namespace aurea {

/// Stored in the effect parameters and passed by the editor's analysis request.
/// New modes are appended so older scene lighting keeps its original render.
enum class AreaLightOutput : u32 {
    Classic = 0,
    Relight = 1,
    Alpha = 2,
    Depth = 3,
    Normals = 4,
    BaseColor = 5,
    Roughness = 6,
    Specular = 7,
    Metallic = 8,
    VfxMaps = 9,
};

namespace area_light_param {
inline constexpr u32 kOutput = 12;
inline constexpr u32 kRoughness = 13;
inline constexpr u32 kSpecular = 14;
inline constexpr u32 kMetallic = 15;
inline constexpr u32 kLightType = 16;
inline constexpr u32 kLightDistance = 17;
inline constexpr u32 kDelight = 18;
inline constexpr u32 kVfxBaseColor = 19;
inline constexpr u32 kVfxNormals = 20;
inline constexpr u32 kVfxRoughness = 21;
inline constexpr u32 kVfxSpecular = 22;
inline constexpr u32 kVfxDepth = 23;
inline constexpr u32 kVfxAlpha = 24;
inline constexpr u32 kVfxMetallic = 25;
inline constexpr u32 kVfxInvertDepth = 26;
inline constexpr u32 kIntrinsic = 27;
inline constexpr u32 kRimIntensity = 28;
inline constexpr u32 kRimAzimuth = 29;
inline constexpr u32 kRimElevation = 30;
inline constexpr u32 kRimSoftness = 31;
inline constexpr u32 kRimColor = 32;
inline constexpr u32 kSideIntensity = 33;
inline constexpr u32 kSideAzimuth = 34;
inline constexpr u32 kSideElevation = 35;
inline constexpr u32 kSideSoftness = 36;
inline constexpr u32 kSideColor = 37;
} // namespace area_light_param

} // namespace aurea
