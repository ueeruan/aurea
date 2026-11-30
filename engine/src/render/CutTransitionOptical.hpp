#pragma once

#include "aurea/core/Math.hpp"

#include <array>
#include <span>
#include <utility>

namespace aurea {
class EffectBuildContext;
class EffectRegistry;
struct FGTexture;
struct LayerImage;
}

namespace aurea::cut_transition {

enum class OpticalEffect : u8 {
    Transform, Lens, RadialBlur, MotionTile, CornerPin, DirectionalBlur, Twirl, Bulge, RingRefraction, Chromatic, Count,
};

using OpticalValues = std::array<f32, 12>;

struct OpticalKey {
    f32 distance; // 0 at the cut, 1 at the outer edge of this side
    // Transform: anchor xy, position xy, scale xy (%), rotation, opacity (%),
    // skew, skew axis, shutter angle and phase (degrees).
    // Lens: center xy, FOV (degrees), reverse, radius axis (0 horizontal, 1 vertical, 2 diagonal),
    // optimal pixels, resize.
    // RadialBlur: amount, center xy, type (0 spin, 1 zoom), antialiasing (0 low, 1 high), seed.
    // MotionTile: center xy, tile dimensions (%), output dimensions (%), mirror, phase, horizontal phase.
    // CornerPin: TL, TR, BR, BL (%), crop.
    // DirectionalBlur: radius (fraction of height), angle, repeat edge pixels.
    // Twirl: center xy, reference radius (%), angle (degrees).
    // Bulge: center xy, radii xy relative to frame dimensions, height, taper (fraction of diagonal), pin edges.
    // RingRefraction: center xy, radius/width/blur relative to frame height, wave height, IOR, surface smoothing.
    // Chromatic: relief (fraction of height), direction, contrast (%), tile shift xy,
    // tint mix (%), black RGB and white RGB.
    // Centers and positions are fractions of the source width and height.
    OpticalValues values;
};

struct OpticalTrack {
    OpticalEffect effect;
    std::span<const OpticalKey> keys;
    // Transform only. Zero inherits the profile default. One disables extension.
    Vec2 tileExtent{};
    bool wrapsTiles{false};
};

struct OpticalProfile {
    u32 id;
    u32 outgoingFrames;
    u32 incomingFrames;
    std::span<const OpticalTrack> outgoing;
    std::span<const OpticalTrack> incoming;
    Vec2 mirroredTransformExtent{1.0f, 1.0f};
};

// Shared std140 layout for cut_transition.frag. The measured Transform uses
// two rows per tap, leaving the legacy motion parameters and IDs unchanged.
struct alignas(16) CutUniforms {
    Vec4 motion[13];
    Vec4 geometry, glitch, controls;
};
static_assert(sizeof(CutUniforms) == 256);

[[nodiscard]] const OpticalProfile* optical_profile(u32 id) noexcept;
[[nodiscard]] std::pair<u32, u32> optical_cut_lengths(u32 id, u32 longerSide) noexcept;

/// Applies an observed stack in effect order. A dry side copies the unwarped composition.
[[nodiscard]] bool build_optical_cut(EffectBuildContext& context, const EffectRegistry& registry,
                                     const OpticalProfile& profile, bool incoming, f32 distance, f32 sideFrames,
                                     const LayerImage& composition, FGTexture target) noexcept;

} // namespace aurea::cut_transition
