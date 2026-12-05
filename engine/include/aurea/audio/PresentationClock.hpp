#pragma once

#include "aurea/audio/Audio.hpp"

#include <algorithm>

namespace aurea::audio {

/// Convert a hardware presentation timestamp to the running mixer frame counter.
/// A wireless device can schedule an anchor in the future; subtract that wait.
inline bool presented_at(u64 nowNs, u64 anchorNs, i64 anchorFrame, i64 delivered, i64& frame) noexcept {
    if (!anchorNs || anchorFrame < 0 || anchorFrame > delivered) return false;
    const bool future = anchorNs > nowNs;
    const u64 distance = future ? anchorNs - nowNs : nowNs - anchorNs;
    // Drop stale clocks after a route change. This also bounds the multiply below.
    if (distance > 3'000'000'000ull) return false;
    const i64 advance = static_cast<i64>(distance * kMixRate / 1'000'000'000ull);
    frame = future ? std::max<i64>(0, anchorFrame - advance)
                   : anchorFrame + std::min(advance, delivered - anchorFrame);
    return true;
}

} // namespace aurea::audio
