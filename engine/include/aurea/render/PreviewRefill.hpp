#pragma once
#include "aurea/core/Types.hpp"

namespace aurea {
// A seek may temporarily have no decoded frame. Hold the complete picture,
// but let a missing/broken asset time out instead of freezing all other edits.
class PreviewRefill {
    u64 since_ = 0;
    u64 request_ = 0;
public:
    static constexpr u64 kDecodeTransitionNs = 750'000'000ull;

    bool hold(bool missing, bool canHold, u64 nowNs, u64 limitNs = 250'000'000ull,
              u64 navigationRequest = 0) noexcept {
        if (!missing || !canHold) { since_ = 0; return false; }
        // A new seek or scrub target may require a different decoder. Give
        // it its own short wait without extending retries for the same target.
        if (!since_ || request_ != navigationRequest) since_ = nowNs;
        request_ = navigationRequest;
        return nowNs - since_ < limitNs;
    }
};
}
