#pragma once

#include "aurea/core/Types.hpp"
#include <algorithm>
#include <cmath>

namespace aurea {

[[nodiscard]] inline u32 export_eta_seconds(u64 remaining, f64 framesPerSecond) noexcept {
    if (!remaining || !(framesPerSecond > 0.0) || !std::isfinite(framesPerSecond)) return 0;
    const f64 seconds = static_cast<f64>(remaining) / framesPerSecond;
    constexpr f64 maxPredictableSeconds = 7.0 * 24 * 60 * 60;
    // An unbounded extrapolation is not a useful estimate to publish.
    return seconds <= maxPredictableSeconds ? static_cast<u32>(std::ceil(seconds)) : 0;
}

// Measure delivered frames after startup (or checkpoint restore). All users
// serialize observe/estimate using the export progress mutex.
class ExportRate {
public:
    void observe(u32 done, u64 now) noexcept {
        if (!lastNs_ || done < lastFrame_ || now < lastNs_) {
            windowFrame_ = lastFrame_ = done;
            windowNs_ = lastNs_ = now;
            fps_ = 0.0;
            return;
        }
        if (done == lastFrame_) return;
        lastFrame_ = done;
        lastNs_ = now;
        const u64 elapsed = now - windowNs_;
        const u32 arrived = done - windowFrame_;
        if (arrived < 3 || elapsed < 750'000'000) return;
        const f64 current = static_cast<f64>(arrived) * 1e9 / elapsed;
        fps_ = fps_ > 0.0 ? (fps_ + current) * .5 : current;
        windowFrame_ = done;
        windowNs_ = now;
    }

    [[nodiscard]] u32 estimate(u32 total, u64 now) const noexcept {
        if (!(fps_ > 0.0) || total <= lastFrame_ || now < lastNs_) return 0;
        const f64 staleAfter = std::clamp(4.0 / fps_, 10.0, 60.0);
        if ((now - lastNs_) * 1e-9 > staleAfter) return 0;
        return export_eta_seconds(total - lastFrame_, fps_);
    }

private:
    u32 windowFrame_ = 0, lastFrame_ = 0;
    u64 windowNs_ = 0, lastNs_ = 0;
    f64 fps_ = 0.0;
};

} // namespace aurea
