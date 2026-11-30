#pragma once

#include "CutTransitionOptical.hpp"

#include "aurea/effects/Effect.hpp"
#include "aurea/tracking/MotionGeometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace aurea::cut_transition {

[[nodiscard]] inline bool build_camera_flight_cut(EffectBuildContext& ctx, const LayerImage& plate, FGTexture target,
                                                  const OpticalValues& firstFlip, const OpticalValues& tile,
                                                  const OpticalValues& blur, const OpticalValues& pin,
                                                  const OpticalValues& lastFlip) noexcept {
    std::array<Vec2, 4> corners;
    for (u32 i = 0; i < corners.size(); ++i)
        corners[i] = {pin[2 * i] / 100.0f, pin[2 * i + 1] / 100.0f};

    tracking::Homography forward, inverse;
    if (!tracking::quad_map(corners, forward) || !forward.inverse(inverse)) return false;

    const f32 flipX = lastFlip[4] < 0.0f ? -1.0f : 1.0f;
    const f32 flipY = lastFlip[5] < 0.0f ? -1.0f : 1.0f;
    const auto inverseRow = [&](u32 row, f32 selector) {
        const auto* m = inverse.m.data() + row * 3;
        return Vec4{static_cast<f32>(m[0] * flipX), static_cast<f32>(m[1] * flipY),
                    static_cast<f32>(m[2] + (flipX < 0 ? m[0] : 0.0) + (flipY < 0 ? m[1] : 0.0)), selector};
    };
    const f32 radians = blur[1] * kDeg2Rad;
    const f32 radius = std::clamp(blur[0], 0.0f, 1.0f);
    const f32 aspectInverse = plate.region.h / std::max(1.0f, plate.region.w);
    const f32 radiusPixels = radius * static_cast<f32>(plate.height);
    const f32 samples = 1.0f + 2.0f * std::min(12.0f, std::ceil(radiusPixels * 0.5f));

    // Invert the projected camera before sampling blur in the ground plane.
    // A periodic lookup evaluates the mirrored plate without allocating an
    // oversized render target when the camera travels outside the frame.
    const Vec4 uniforms[] = {
        {},
        {radius * aspectInverse * std::cos(radians), radius * std::sin(radians), samples, 0.0f},
        inverseRow(0, 2.0f), inverseRow(1, 0.0f), inverseRow(2, 1.0f),
        {tile[0], tile[1], std::max(0.01f, tile[2] / 100.0f), std::max(0.01f, tile[3] / 100.0f)},
        {tile[6], firstFlip[4] < 0.0f ? -1.0f : 1.0f, firstFlip[5] < 0.0f ? -1.0f : 1.0f, 0.0f},
    };
    return ctx.fullscreen_pass("cut-camera-flight", PassStage::Composite, target, ShaderId::effects_corner_pin_frag,
                                {PassTexture{plate.texture, {}, CommonSampler::LinearClamp}},
                                uniforms, sizeof(uniforms)) != kInvalidIndex;
}

} // namespace aurea::cut_transition
