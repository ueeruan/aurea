#pragma once

#include "aurea/media/VideoSource.hpp"
#include <cstdio>

namespace aurea {

/// Software decoder for local, seekable video. Returns null for media that
/// must be opened by the platform (provider URIs or unsupported pixel formats).
[[nodiscard]] std::unique_ptr<VideoDecoderBackend> open_portable_video_source(const char* path) noexcept;

/// Software decoder from a seekable byte range, e.g. an Android gallery descriptor.
/// Takes ownership of the stream even when it cannot open the media.
[[nodiscard]] std::unique_ptr<VideoDecoderBackend> open_portable_video_stream(
    std::FILE* stream, i64 offset, i64 length) noexcept;

} // namespace aurea
