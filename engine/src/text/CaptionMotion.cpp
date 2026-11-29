#include "aurea/text/Captions.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace aurea::text {
namespace {
enum class Exit { Cut, Fade, Sink, Shrink, Drift };

struct MotionProfile {
    CaptionMotionSpec spec;
    Vec2 initialScale{1, 1};
    Vec2 initialOffset{};
    f32 initialOpacity = 1;
    f32 rebound = 0;
    Exit exit = Exit::Cut;
};

constexpr MotionProfile profiles[] = {
    {{"none",    "none",   "none",          0,   0}},
    {{"pop",     "shrink", "pulse",       150,  85}, {0.74f, 0.74f}, {},             0.60f, 0.09f, Exit::Shrink},
    {{"rise",    "sink",   "color",       200, 110}, {0.96f, 0.96f}, {0, 0.35f},     0.25f, 0,     Exit::Sink},
    {{"drift",   "fade",   "color",       260, 135}, {1.00f, 1.00f}, {-0.43f, 0},    0.30f, 0,     Exit::Fade},
    {{"flick",   "cut",    "pulse",       100,   0}, {0.86f, 1.02f}, {0.20f, 0},     0.70f, 0.04f, Exit::Cut},
    {{"focus",   "fade",   "color",       220, 140}, {0.97f, 0.97f}, {},             0.40f, 0,     Exit::Fade},
    {{"elastic", "shrink", "pulse",       280, 110}, {0.69f, 0.69f}, {0, 0.19f},     0.35f, 0.14f, Exit::Shrink},
    {{"reveal",  "cut",    "progressive", 135,   0}, {1.00f, 1.00f}, {0, 0.10f},     0.65f, 0,     Exit::Cut},
    {{"stamp",   "shrink", "pulse",       135, 100}, {1.12f, 1.12f}, {0, -0.14f},    0.70f, 0,     Exit::Shrink},
    {{"none",    "fade",   "karaoke",       0,  90}, {1.00f, 1.00f}, {},             1.00f, 0,     Exit::Fade},
    {{"sweep",   "drift",  "color",       220, 120}, {0.83f, 0.98f}, {-0.52f, 0},    0.35f, 0,     Exit::Drift},
    {{"type",    "cut",    "progressive", 180,   0}, {1.00f, 1.00f}, {},             0.70f, 0,     Exit::Cut},
    {{"drop",    "fade",   "progressive", 185, 125}, {0.93f, 0.93f}, {0, -0.43f},    0.35f, 0,     Exit::Fade},
};
static_assert(std::size(profiles) == static_cast<usize>(kLastCaptionMotion) + 1);

const MotionProfile& profile(CaptionMotion motion) noexcept {
    const auto index = static_cast<usize>(motion);
    return profiles[index < std::size(profiles) ? index : 0];
}

f32 phase(f64 elapsed, f64 span, f64 fps, u32 milliseconds, f64 maxFraction) noexcept {
    if (milliseconds == 0) return 1.0f;
    const f64 duration = std::max(1.0, std::min(span * maxFraction, 0.001 * milliseconds * fps));
    return static_cast<f32>(std::clamp(elapsed / duration, 0.0, 1.0));
}
} // namespace

const CaptionMotionSpec& caption_motion_spec(CaptionMotion motion) noexcept {
    return profile(motion).spec;
}

CaptionMotionState evaluate_caption_motion(CaptionMotion motion, i64 start, i64 end, f64 frame, f64 fps) noexcept {
    if (motion == CaptionMotion::None || end <= start || !std::isfinite(frame)) return {};
    const f64 span = static_cast<f64>(end) - static_cast<f64>(start);
    if (span < 4.0) return {};
    if (!std::isfinite(fps) || fps <= 0.0) fps = 30.0;
    const MotionProfile& p = profile(motion);
    // Keep the two ramps within the block so short, word-by-word captions still hold legibly.
    const f32 in = phase(frame - start, span, fps, p.spec.enterMs, 0.4);
    const f32 out = phase(end - 1 - frame, span, fps, p.spec.exitMs, 0.25);
    CaptionMotionState sample;
    if (in < 1.0f) {
        const f32 tail = 1.0f - in;
        const f32 ease = 1.0f - tail * tail * tail;
        const f32 rebound = p.rebound * ease * tail * std::sin(in * 6.2831853f) * 3.0f;
        sample.offsetEm = p.initialOffset * (1.0f - ease);
        sample.scale = p.initialScale * (1.0f - ease) + Vec2{ease + rebound, ease + rebound};
        sample.opacity = p.initialOpacity + (1.0f - p.initialOpacity) * ease;
    }
    if (out < 1.0f) {
        const f32 tail = 1.0f - out;
        const f32 loss = tail * tail;
        sample.opacity *= 1.0f - loss;
        if (p.exit == Exit::Sink) sample.offsetEm.y += 0.25f * loss;
        if (p.exit == Exit::Drift) sample.offsetEm.x += 0.36f * loss;
        if (p.exit == Exit::Shrink) sample.scale = sample.scale * (1.0f - 0.16f * loss);
    }
    return sample;
}

} // namespace aurea::text
