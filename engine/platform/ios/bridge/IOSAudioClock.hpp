#pragma once

#include "aurea/core/Types.hpp"

#include <atomic>

namespace aurea::ios {

/// Maps a Core Audio host timestamp to the cumulative 48 kHz mixer stream.
/// Only the render callback publishes frames. The control thread invalidates
/// the timestamp on graph or route changes without resetting the frame count.
class AudioSourceClock {
    static_assert(std::atomic<u64>::is_always_lock_free && std::atomic<i64>::is_always_lock_free);

public:
    struct Stamp {
        u64 hostTime;
        i64 firstFrame;
        i64 delivered;
    };

    [[nodiscard]] u64 generation() const noexcept { return generation_.load(std::memory_order_acquire); }
    void invalidate() noexcept { generation_.fetch_add(1, std::memory_order_acq_rel); }

    void rendered(u64 generation, u64 hostTime, u32 frames) noexcept {
        sequence_.fetch_add(1, std::memory_order_acq_rel);
        const i64 first = delivered_.load(std::memory_order_relaxed);
        delivered_.store(first + frames, std::memory_order_relaxed);
        if (hostTime != 0) {
            firstFrame_.store(first, std::memory_order_relaxed);
            hostTime_.store(hostTime, std::memory_order_relaxed);
            stampGeneration_.store(generation, std::memory_order_relaxed);
        }
        sequence_.fetch_add(1, std::memory_order_release);
    }

    [[nodiscard]] bool read(Stamp& stamp) const noexcept {
        for (u32 tries = 0; tries < 4; ++tries) {
            const u64 sequence = sequence_.load(std::memory_order_acquire);
            if (sequence & 1u) continue;
            const Stamp result{hostTime_.load(std::memory_order_relaxed), firstFrame_.load(std::memory_order_relaxed),
                               delivered_.load(std::memory_order_relaxed)};
            const u64 stampGeneration = stampGeneration_.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (sequence_.load(std::memory_order_relaxed) != sequence) continue;
            if (result.hostTime == 0 || stampGeneration != generation()) return false;
            stamp = result;
            return true;
        }
        return false;
    }

private:
    std::atomic<u64> generation_{0};
    std::atomic<u64> sequence_{0};
    std::atomic<u64> stampGeneration_{0};
    std::atomic<u64> hostTime_{0};
    std::atomic<i64> firstFrame_{0};
    std::atomic<i64> delivered_{0};
};

} // namespace aurea::ios
