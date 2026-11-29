#pragma once

#include "aurea/core/Types.hpp"
#include <array>

namespace aurea {
class Composition;
struct Layer;
}

namespace aurea::cut_transition {

// IDs 0–5 belong to the original per-layer transition inspector. These
// presets operate on the complete image on each side of an editorial cut.
inline constexpr u16 kFirstPreset = 16;

enum class Style : u8 { Motion, Parallax, Lens, Shake, Bands, Blocks, Signals, Pixels,
                        Cross, Turbulent, Satellite };

struct Preset {
    u16 id;
    Style style;
    f32 shiftX, shiftY;       // normalized image dimensions at the cut
    f32 radians, zoom;
    f32 perspective, shutter, curve;
    f32 distortion, chromatic, divisions;
    std::array<f32, 9> motionCurve{}; // optional samples from outer edge to cut
};

struct Sample {
    const Preset* preset = nullptr; // immutable built-in catalog
    f32 framesFromCut = 0;
    f32 sideFrames = 0;
    bool incoming = false;
};

[[nodiscard]] const Preset* find(u32 id) noexcept;
[[nodiscard]] bool adjacent_visuals(const Layer& outgoing, const Layer& incoming) noexcept;
[[nodiscard]] Sample sample_for_clip(const Composition& comp, const Layer& clip, f64 time,
                                     bool onlySolo, bool includeGuides) noexcept;
[[nodiscard]] Sample sample_for_adjustment(const Composition& comp, const Layer& layer, u32 orderIndex,
                                           f64 time, bool onlySolo, bool includeGuides) noexcept;

} // namespace aurea::cut_transition
