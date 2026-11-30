#pragma once
// =============================================================================
//  Aurea / animation / MotionSculpt.hpp
//
//  1.1.1: MOTION SCULPT. The user drags a finger over the stage while the
//  preview plays an interval; the gesture becomes a few POSITION keyframes
//  with curved-path handles (SpatialPath.hpp), not one key per frame:
//
//    gesture samples (seconds, x, y) -> one position per frame
//    -> smoothing (gaussian, ends pinned) -> speed (as recorded / constant /
//    eased) -> intensity (scales the travel from the start point)
//    -> optional blend into the existing position at the end (partial
//    re-record) -> keyframes: start and end, then the frame that strays the
//    most from the gesture, until every frame is within the tolerance.
//
//  The error is measured with the engine's own path evaluation (cubic with
//  arc-length speed, linear time between keys), so what the user sees after
//  applying is the shape they drew. Pure functions: no engine state.
// =============================================================================
#include "aurea/core/Types.hpp"
#include "aurea/core/Math.hpp"

#include <vector>

namespace aurea::sculpt {

/// One finger sample: seconds since the recording began, position in the
/// layer's parent space (the space position keyframes use).
struct Sample {
    f64 t = 0.0;
    f64 x = 0.0, y = 0.0;
};

enum class Speed : u32 { Recorded = 0, Constant = 1, Eased = 2 };

struct Options {
    f64 fps = 30.0;
    i64 frames = 30;          ///< interval length in frames (the recording may end earlier)
    f32 smoothing = 0.5f;     ///< 0..1: 0 keeps every tremor, 1 a wide average
    f32 intensity = 1.0f;     ///< 0..1: how much of the travel is applied
    Speed speed = Speed::Recorded;
    f32 detail = 0.5f;        ///< 0..1: more detail = more keys (lower tolerance)
    f32 scale = 1.0f;         ///< composition size / 1080: the tolerance follows the frame size
    Vec2 base{};              ///< layer position at the first frame (the path starts here)
    bool blendEnd = false;    ///< partial re-record: arrive at `endTarget` on the last frame
    Vec2 endTarget{};
};

struct Key {
    i64 frame = 0;            ///< relative to the first frame of the interval
    Vec2 pos{};
    Vec2 in{}, out{};         ///< spatial handles, relative to `pos`
};

struct Result {
    std::vector<Vec2> path;   ///< the target position for every frame (after all options)
    std::vector<Key> keys;    ///< what gets written
    f32 maxError = 0.0f;      ///< px between `path` and the keys as the engine plays them
};

/// Tolerance in px for `detail` (0..1) at `scale`.
[[nodiscard]] f32 tolerance(f32 detail, f32 scale) noexcept;

/// The per-frame target path. Empty when the samples are unusable.
[[nodiscard]] std::vector<Vec2> target_path(const std::vector<Sample>& samples, const Options& options);

/// Handles for `keys` (Catmull-Rom directions, lengths a third of each side's
/// chord; the first and last keys point straight at their neighbour).
void smooth_handles(std::vector<Key>& keys) noexcept;

/// The position the engine plays at `frame` (relative) for these keys.
[[nodiscard]] Vec2 evaluate(const std::vector<Key>& keys, f64 frame) noexcept;

/// Keys for a target path (at most `maxKeys`).
[[nodiscard]] std::vector<Key> fit(const std::vector<Vec2>& path, f32 tolerancePx, u32 maxKeys = 96);

/// Everything at once.
[[nodiscard]] Result build(const std::vector<Sample>& samples, const Options& options);

/// FOLLOW THE PATH, soft: the turn (degrees) one value per frame of `path`,
/// relative to where the layer heads at the start. The heading comes from a
/// short window around each frame (never the exact tangent), is held while the
/// layer stands still (no spin on a pause), unwrapped (no 359° → 0° flip) and
/// smoothed over time (`smoothing` 0..1: 0.1 s to 0.45 s). `scale` = the
/// composition size / 1920.
[[nodiscard]] std::vector<f32> follow_turn(const std::vector<Vec2>& path, f64 fps, f32 smoothing, f32 scale);

/// Few keys for a smooth 1D curve: the frames (first and last always) where a
/// line through them stays within `tolerance` of `values`.
[[nodiscard]] std::vector<i64> fit_curve(const std::vector<f32>& values, f32 tolerance, u32 maxKeys = 240);

} // namespace aurea::sculpt
