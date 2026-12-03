#pragma once

#include "aurea/core/Result.hpp"

#include <algorithm>
#include <span>

namespace aurea::android_video {

// MediaCodecInfo.CodecCapabilities, valores públicos do Android SDK.
inline constexpr i32 kColorSurface = 0x7F000789;
inline constexpr i32 kColorFlexible = 0x7F420888;
inline constexpr i32 kColorPlanar = 0x13;
inline constexpr i32 kColorPackedPlanar = 0x14;
inline constexpr i32 kColorSemiPlanar = 0x15;
inline constexpr i32 kColorPackedSemiPlanar = 0x27;

struct InputFormatAttempt {
    Status status;
    bool retryFormat = false;
};

// Um formato anunciado pode recusar a configuração ou não revelar o layout.
// Tenta os formatos conhecidos do mesmo codec antes de cair para outro encoder.
template <class Open>
Status open_buffer_formats(std::span<const i32> advertised, Open open) noexcept {
    Status failure{Errc::UnsupportedFormat, "encoder sem formato YUV 4:2:0 de 8 bits"};
    for (const i32 format : {kColorSemiPlanar, kColorFlexible, kColorPlanar, kColorPackedSemiPlanar, kColorPackedPlanar}) {
        if (std::find(advertised.begin(), advertised.end(), format) == advertised.end()) continue;
        const InputFormatAttempt attempt = open(format);
        if (attempt.status.ok() || !attempt.retryFormat) return attempt.status;
        failure = attempt.status;
    }
    return failure;
}

} // namespace aurea::android_video
