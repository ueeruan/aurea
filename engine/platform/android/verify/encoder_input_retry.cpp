#include "AndroidEncoderInput.hpp"

#include <array>
#include <cstdio>
#include <vector>

int main() {
    using namespace aurea;
    using namespace aurea::android_video;

    const std::array reported{kColorPlanar, kColorFlexible, kColorSemiPlanar, kColorSurface, 0x1234};
    std::vector<i32> attempts;
    const Status recovered = open_buffer_formats(reported, [&](i32 format) -> InputFormatAttempt {
        attempts.push_back(format);
        if (format == kColorSemiPlanar) return {Status{Errc::EncoderUnavailable}, true};
        if (format == kColorFlexible) return {Status{Errc::UnsupportedFormat}, true};
        return {OkStatus};
    });
    if (!recovered.ok() || attempts != std::vector{i32{kColorSemiPlanar}, i32{kColorFlexible}, i32{kColorPlanar}}) return 1;

    attempts.clear();
    const Status unavailable = open_buffer_formats(reported, [&](i32 format) -> InputFormatAttempt {
        attempts.push_back(format);
        return {Status{Errc::Timeout}, false};
    });
    if (unavailable.code() != Errc::Timeout || attempts != std::vector{i32{kColorSemiPlanar}}) return 2;

    const std::array unknown{kColorSurface, 0x1234};
    attempts.clear();
    const Status unsupported = open_buffer_formats(unknown, [&](i32 format) -> InputFormatAttempt {
        attempts.push_back(format);
        return {OkStatus};
    });
    if (unsupported.code() != Errc::UnsupportedFormat || !attempts.empty()) return 3;
    std::puts("Android encoder input retry checks passed");
}
