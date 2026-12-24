// Production native FFmpeg encoders/muxer, followed by a fresh software decode.
// The source frame number is encoded into pixels: a valid MP4 and the right
// packet count cannot conceal reordered, repeated or missing pictures.
#include "TestFramework.hpp"
#include "aurea/export/FFmpegExportSink.hpp"
#include "aurea/export/PortableVideoSource.hpp"
#include "NativeExportVerifier.hpp"

#if defined(AUREA_HAS_FFMPEG)
#if defined(__APPLE__)
#include "aurea/export/AndroidVideoEncoder.hpp"
#endif

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <fcntl.h>
#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

using namespace aurea;
namespace {
constexpr u32 kWidth = 192, kHeight = 96, kStride = 256, kRate = 48000;

std::string output(const char* name) {
    std::error_code ec;
    std::filesystem::create_directories("build/reference/astra-native", ec);
    return std::string("build/reference/astra-native/") + name + ".mp4";
}
bool good(Status status) {
    if (!status.ok()) std::printf("\n    native FFmpeg: %d %.*s\n", status.raw(),
        static_cast<int>(status.detail().size()), status.detail().data());
    AUREA_CHECK(status.ok());
    return status.ok();
}
VideoStreamConfig configuration(double fps = 30) {
    VideoStreamConfig video;
    video.width = kWidth; video.height = kHeight; video.fps = fps;
    video.codec = ExportCodec::H264; video.bitrateBps = 2'000'000;
    video.preferSoftware = true;
    return video;
}
struct Picture {
    std::vector<u8> y = std::vector<u8>(kStride * kHeight, 0xA5);
    std::vector<u8> uv = std::vector<u8>(kStride * kHeight / 2, 0xA5);
    void numbered(u32 frame) {
        for (u32 row = 0; row < kHeight; ++row)
            std::fill_n(y.data() + row * kStride, kWidth, u8(96));
        for (u32 row = 0; row < kHeight / 2; ++row)
            std::fill_n(uv.data() + row * kStride, kWidth, u8(128));
        for (u32 bit = 0; bit < 16; ++bit)
            for (u32 row = 8; row < 40; ++row)
                std::fill_n(y.data() + row * kStride + bit * 12 + 2, 8,
                    u8(frame & (1u << bit) ? 224 : 32));
        // Motion marker, independently of the binary identifier.
        for (u32 row = 56; row < 88; ++row)
            std::fill_n(y.data() + row * kStride + frame % (kWidth - 8), 8, u8(220));
    }
};

struct DecodeResult {
    bool opened = false, cleanEof = false, pixelsOrdered = true, exactClock = true;
    u32 videoFrames = 0, width = 0, height = 0, audioChannels = 0, sampleRate = 0;
    u64 audioSamples = 0;
    double audioSquare = 0, stereoDifferenceSquare = 0, leftSquare = 0;
    i64 firstAudioPtsUs = -1, lastVideoPtsUs = -1;
};

// This does not call the sink's validator and never requests a hardware decoder.
DecodeResult decode(const std::string& path, double fps) {
    DecodeResult result;
    AVFormatContext* format = nullptr;
    AVCodecContext* video = nullptr; AVCodecContext* audio = nullptr;
    AVFrame* frame = av_frame_alloc(); AVPacket* packet = av_packet_alloc();
    SwsContext* scale = nullptr;
    if (avformat_open_input(&format, path.c_str(), nullptr, nullptr) < 0 ||
        avformat_find_stream_info(format, nullptr) < 0 || !frame || !packet) {
        avformat_close_input(&format); av_frame_free(&frame); av_packet_free(&packet);
        return result;
    }
    const int vi = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    const int ai = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    auto openDecoder = [&](int index) -> AVCodecContext* {
        if (index < 0) return nullptr;
        const auto* params = format->streams[index]->codecpar;
        const AVCodec* codec = avcodec_find_decoder(params->codec_id);
        AVCodecContext* context = codec ? avcodec_alloc_context3(codec) : nullptr;
        if (!context) return nullptr;
        if (avcodec_parameters_to_context(context, params) < 0 || avcodec_open2(context, codec, nullptr) < 0) {
            avcodec_free_context(&context); return nullptr;
        }
        return context;
    };
    video = openDecoder(vi); audio = openDecoder(ai);
    if (!video || (ai >= 0 && !audio)) goto cleanup;
    result.opened = true;
    {
        std::vector<u8> gray;
        bool decoderFailure = false;
        auto receive = [&](AVCodecContext* context, int index) {
            int status;
            while ((status = avcodec_receive_frame(context, frame)) >= 0) {
                const i64 pts = frame->best_effort_timestamp;
                const i64 ptsUs = pts == AV_NOPTS_VALUE ? -1 :
                    av_rescale_q(pts, format->streams[index]->time_base, AVRational{1, 1'000'000});
                if (index == vi) {
                    result.width = frame->width; result.height = frame->height;
                    result.lastVideoPtsUs = ptsUs;
                    const i64 expected = std::llround(result.videoFrames * 1'000'000.0 / fps);
                    if (ptsUs < 0 || std::llabs(ptsUs - expected) > 2) result.exactClock = false;
                    scale = sws_getCachedContext(scale, frame->width, frame->height,
                        static_cast<AVPixelFormat>(frame->format), frame->width, frame->height,
                        AV_PIX_FMT_GRAY8, SWS_POINT, nullptr, nullptr, nullptr);
                    gray.resize(static_cast<size_t>(frame->width) * frame->height);
                    uint8_t* dest[]{gray.data(), nullptr, nullptr, nullptr};
                    const int strides[]{frame->width, 0, 0, 0};
                    if (!scale || sws_scale(scale, frame->data, frame->linesize, 0, frame->height, dest, strides) != frame->height)
                        decoderFailure = true;
                    else if (frame->width != kWidth || frame->height != kHeight) result.pixelsOrdered = false;
                    else {
                        u32 identity = 0;
                        for (u32 bit = 0; bit < 16; ++bit) {
                            const u8 value = gray[24u * kWidth + bit * 12 + 6];
                            if (value >= 160) identity |= 1u << bit;
                            else if (value > 80) result.pixelsOrdered = false;
                        }
                        if (identity != result.videoFrames) {
                            std::printf("\n    picture %u contains identity %u\n", result.videoFrames, identity);
                            result.pixelsOrdered = false;
                        }
                    }
                    ++result.videoFrames;
                } else {
                    result.audioChannels = frame->ch_layout.nb_channels;
                    result.sampleRate = frame->sample_rate;
                    if (result.firstAudioPtsUs < 0) result.firstAudioPtsUs = ptsUs;
                    // Native AAC decoder is planar float. A changed output
                    // format must make this assertion fail, never bypass audio.
                    if (frame->format != AV_SAMPLE_FMT_FLTP || frame->ch_layout.nb_channels < 1 || frame->ch_layout.nb_channels > 2) decoderFailure = true;
                    else {
                        const float* left = reinterpret_cast<const float*>(frame->extended_data[0]);
                        const float* right = frame->ch_layout.nb_channels == 2 ? reinterpret_cast<const float*>(frame->extended_data[1]) : nullptr;
                        for (int n = 0; n < frame->nb_samples; ++n) {
                            result.audioSquare += left[n] * left[n];
                            result.leftSquare += left[n] * left[n];
                            if (right) {
                                result.audioSquare += right[n] * right[n];
                                const double difference = left[n] - right[n];
                                result.stereoDifferenceSquare += difference * difference;
                            }
                        }
                        result.audioSamples += frame->nb_samples;
                    }
                }
                av_frame_unref(frame);
            }
            if (status != AVERROR(EAGAIN) && status != AVERROR_EOF) decoderFailure = true;
        };
        int read;
        while ((read = av_read_frame(format, packet)) >= 0) {
            AVCodecContext* context = packet->stream_index == vi ? video : packet->stream_index == ai ? audio : nullptr;
            if (context) {
                if (avcodec_send_packet(context, packet) < 0) decoderFailure = true;
                receive(context, packet->stream_index);
            }
            av_packet_unref(packet);
        }
        if (avcodec_send_packet(video, nullptr) < 0) decoderFailure = true;
        receive(video, vi);
        if (audio) { if (avcodec_send_packet(audio, nullptr) < 0) decoderFailure = true; receive(audio, ai); }
        result.cleanEof = read == AVERROR_EOF && !decoderFailure;
    }
cleanup:
    sws_freeContext(scale); avcodec_free_context(&video); avcodec_free_context(&audio);
    av_packet_free(&packet); av_frame_free(&frame); avformat_close_input(&format);
    return result;
}

bool exportNumbered(ExportSink& sink, const std::string& path, u32 frames, double fps, bool withAudio,
                    ExportCodec codec = ExportCodec::H264, bool portable = false) {
    auto video = configuration(fps); video.codec = codec; AudioStreamConfig audio;
    video.portableFrames = video.limitedMemory = portable;
    if (!good(sink.open(path.c_str(), video, withAudio ? &audio : nullptr))) return false;
    AUREA_CHECK(sink.encoder_info().acceleration == ExportSink::Acceleration::Software);
    Picture picture;
    std::vector<i16> pcm(4096 * 2);
    u64 samples = 0;
    for (u32 n = 0; n < frames; ++n) {
        picture.numbered(n);
        if (!good(sink.write_video(picture.y.data(), kStride, picture.uv.data(), kStride,
            std::llround(n * 1'000'000.0 / fps)))) return false;
        if (withAudio) {
            const u64 target = static_cast<u64>(std::llround((n + 1) * kRate / fps));
            while (samples < target) {
                const u32 count = static_cast<u32>(std::min<u64>(4096, target - samples));
                for (u32 s = 0; s < count; ++s) {
                    const double t = double(samples + s) / kRate;
                    pcm[s * 2] = static_cast<i16>(12000 * std::sin(t * 440 * 6.283185307179586));
                    pcm[s * 2 + 1] = static_cast<i16>(12000 * std::sin(t * 880 * 6.283185307179586));
                }
                if (!good(sink.write_audio(pcm.data(), count, std::llround(samples * 1'000'000.0 / kRate)))) return false;
                samples += count;
            }
        }
    }
    if (!good(sink.finish())) return false;
    ExportOutputValidation expected{kWidth, kHeight, frames, fps, withAudio};
    if (!good(sink.validate_output(expected))) return false;
    const auto decoded = decode(path, fps);
    AUREA_CHECK(decoded.opened && decoded.cleanEof);
    AUREA_CHECK(decoded.pixelsOrdered && decoded.exactClock);
    AUREA_CHECK_EQ(decoded.videoFrames, frames);
    AUREA_CHECK_EQ(decoded.width, kWidth); AUREA_CHECK_EQ(decoded.height, kHeight);
    if (withAudio) {
        const i64 expectedSamples = std::llround(frames * kRate / fps);
        AUREA_CHECK_EQ(decoded.audioChannels, 2u); AUREA_CHECK_EQ(decoded.sampleRate, kRate);
        AUREA_CHECK(std::llabs(static_cast<i64>(decoded.audioSamples) - expectedSamples) <= 2048);
        AUREA_CHECK(decoded.firstAudioPtsUs >= -22'000 && decoded.firstAudioPtsUs <= 22'000);
        AUREA_CHECK(decoded.audioSamples > 0 && decoded.audioSquare / (decoded.audioSamples * 2) > .01);
        AUREA_CHECK(decoded.audioSamples > 0 && decoded.stereoDifferenceSquare / decoded.audioSamples > .01);
    } else AUREA_CHECK_EQ(decoded.audioSamples, 0ull);
    std::printf("\n    verified %s: %u decoded numbered pictures, %.9g fps, %llu PCM samples\n",
        path.c_str(), decoded.videoFrames, fps, static_cast<unsigned long long>(decoded.audioSamples));
    return true;
}
}

AUREA_TEST(FFmpegExport, NativeSoftwareCfrAllPicturesAndStereoAudio) {
    AUREA_CHECK(ffmpeg_export_available());
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    (void)exportNumbered(*sink, output("cfr-stereo"), 90, 30, true);
}

#if defined(__APPLE__)
AUREA_TEST(FFmpegExport, VideoToolboxSubmitsEachPacketBeforeReusingInput) {
    android_video::Request request;
    request.input = android_video::Input::Buffer;
    request.width = kWidth;
    request.height = kHeight;
    request.bitrateBps = 2'000'000;
    android_video::Encoder encoder;
    const Status opened = encoder.open(request, {});
    if (opened.code() == Errc::EncoderUnavailable) {
        std::printf("(VideoToolbox encoder unavailable on this host) ");
        return;
    }
    if (!good(opened)) return;
    Picture picture;
    android_video::Packet packet;
    bool got = false, eos = false;
    for (u32 frame = 0; frame < 12; ++frame) {
        picture.numbered(frame);
        const i64 ptsUs = std::llround(frame * 1e6 / request.fps);
        if (!good(encoder.send(picture.y.data(), kStride, picture.uv.data(), kStride, ptsUs))) return;
        if (!good(encoder.receive(packet, got, eos, 0))) return;
        AUREA_CHECK(got && !eos && !packet.data.empty());
        AUREA_CHECK_EQ(packet.ptsUs, ptsUs);
    }
    AUREA_CHECK(!encoder.codec_config().empty());
    if (!good(encoder.end_of_stream())) return;
    if (!good(encoder.receive(packet, got, eos, 0))) return;
    AUREA_CHECK(!got && eos);
}
#endif

AUREA_TEST(FFmpegExport, PortableCompositionSourceDecodesExactFramesAndSeeks) {
    constexpr u32 frames = 78;
    const auto path = output("portable-composition-source");
    auto sink = make_ffmpeg_export_sink(nullptr);
    if (!sink || !exportNumbered(*sink, path, frames, 30, true, ExportCodec::H264, true)) return;
    auto source = open_portable_video_source(path.c_str());
    AUREA_CHECK(source); if (!source) return;
    FrameRef frame, retained;
    i64 pts = -1;
    bool eos = false;
    u32 count = 0;
    while (count <= frames && good(source->next_frame(0, frame, pts, eos)) && !eos) {
        AUREA_CHECK(frame && frame->owns_cpu_backing()); if (!frame) return;
        AUREA_CHECK(std::llabs(pts - std::llround(count * 1'000'000. / 30.)) <= 2);
        const i64 nextPts = std::llround((count + 1) * 1'000'000. / 30.);
        AUREA_CHECK_EQ(pts + frame->durationUs, nextPts);
        AUREA_CHECK_EQ(frame->rotation, 0u);
        AUREA_CHECK(frame->color.matrix == YCbCrMatrix::BT709 && !frame->color.fullRange);
        if (count == 1) retained = frame;
        ++count;
    }
    AUREA_CHECK(eos);
    AUREA_CHECK_EQ(count, frames);
    AUREA_CHECK(retained && retained->planes[0][24 * retained->strides[0] + 6] > 180);
    if (!good(source->seek_to_keyframe(2'033'333))) return;
    for (u32 i = 0; i < frames; ++i) {
        if (!good(source->next_frame(2'033'333, frame, pts, eos)) || eos || frame) break;
    }
    AUREA_CHECK(frame && !eos);
    AUREA_CHECK(std::llabs(pts - 2'033'333) <= 2);
    // At 30 fps these two rounded presentation times differ by 33,334 us.
    // A 33,333 us nominal duration would skip the correct picture here.
    constexpr i64 between = 66'666;
    if (!good(source->seek_to_keyframe(between))) return;
    for (u32 i = 0; i < frames; ++i) {
        if (!good(source->next_frame(between, frame, pts, eos)) || eos || frame) break;
    }
    AUREA_CHECK(frame && !eos && frame->covers(between));
    AUREA_CHECK_EQ(pts, 33'333);
    AUREA_CHECK(!open_portable_video_source("content://video/provider"));
}

// One unreadable packet in the person's file (a copy interrupted once, a bad
// card) used to end the whole export. The picture before it covers the gap.
AUREA_TEST(FFmpegExport, PortableSourceSkipsADamagedPacketAndCoversItsTime) {
    constexpr u32 frames = 60, damaged = 37;
    const auto path = output("portable-damaged-packet");
    auto sink = make_ffmpeg_export_sink(nullptr);
    if (!sink || !exportNumbered(*sink, path, frames, 30, false, ExportCodec::H264, true)) return;
    i64 at = -1, lost = -1;
    {
        AVFormatContext* format = nullptr;
        AUREA_CHECK(avformat_open_input(&format, path.c_str(), nullptr, nullptr) >= 0);
        if (!format) return;
        AVPacket* packet = av_packet_alloc();
        for (u32 n = 0; packet && av_read_frame(format, packet) >= 0; ++n) {
            if (n == damaged) {
                at = packet->pos;
                lost = av_rescale_q(packet->pts, format->streams[packet->stream_index]->time_base, AVRational{1, 1'000'000});
            }
            av_packet_unref(packet);
            if (at >= 0) break;
        }
        av_packet_free(&packet);
        avformat_close_input(&format);
    }
    AUREA_CHECK(at > 0 && lost > 0);
    if (at <= 0) return;
    {
        // The NAL length no longer fits its packet.
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(at);
        file.write("\x7f\xff\xff\xff", 4);
        AUREA_CHECK(file.good());
    }
    auto source = open_portable_video_source(path.c_str());
    AUREA_CHECK(source); if (!source) return;
    FrameRef frame;
    i64 pts = -1, end = 0;
    bool eos = false;
    u32 count = 0;
    while (count <= frames && good(source->next_frame(0, frame, pts, eos)) && !eos) {
        AUREA_CHECK(frame); if (!frame) return;
        AUREA_CHECK_EQ(pts, end);   // no hole in the timeline
        end = pts + frame->durationUs;
        ++count;
    }
    AUREA_CHECK(eos);
    AUREA_CHECK_EQ(count, frames - 1);
    AUREA_CHECK_EQ(end, 2'000'000);
    if (!good(source->seek_to_keyframe(lost))) return;
    frame.reset();
    for (u32 i = 0; i < frames && !frame; ++i)
        if (!good(source->next_frame(lost, frame, pts, eos)) || eos) break;
    AUREA_CHECK(frame && frame->covers(lost) && pts < lost);
}

// Cut in the middle of the pictures (an interrupted copy): everything before the
// cut is exported and the source ends normally.
AUREA_TEST(FFmpegExport, PortableSourceDeliversACutFileUpToItsLastWholePicture) {
    constexpr u32 frames = 60;
    const auto path = output("portable-cut-file");
    auto sink = make_ffmpeg_export_sink(nullptr);
    if (!sink || !exportNumbered(*sink, path, frames, 30, false, ExportCodec::H264, true)) return;
    i64 cut = -1;
    const auto packets = [&](int& last) {
        AVFormatContext* format = nullptr;
        if (avformat_open_input(&format, path.c_str(), nullptr, nullptr) < 0) return 0u;
        AVPacket* packet = av_packet_alloc();
        u32 n = 0;
        while ((last = av_read_frame(format, packet)) >= 0) {
            if (cut < 0 && n == 40) cut = packet->pos + packet->size / 2;
            ++n;
            av_packet_unref(packet);
        }
        av_packet_free(&packet);
        avformat_close_input(&format);
        return n;
    };
    int last = 0;
    AUREA_CHECK_EQ(packets(last), frames);
    AUREA_CHECK(cut > 0); if (cut <= 0) return;
    std::filesystem::resize_file(path, static_cast<std::uintmax_t>(cut));
    const u32 left = packets(last);
    char name[AV_ERROR_MAX_STRING_SIZE]{};
    std::printf("(%u packets, then %s) ", left, av_make_error_string(name, sizeof(name), last));
    AUREA_CHECK(left >= 40 && left < frames);
    AUREA_CHECK(last == AVERROR_EOF || last == AVERROR_INVALIDDATA);

    for (const bool stream : {false, true}) {
        auto source = stream ? open_portable_video_stream(std::fopen(path.c_str(), "rb"), 0, cut)
                             : open_portable_video_source(path.c_str());
        AUREA_CHECK(source); if (!source) return;
        FrameRef frame;
        i64 pts = -1, end = 0;
        bool eos = false;
        u32 count = 0;
        while (count <= frames && good(source->next_frame(0, frame, pts, eos)) && !eos) {
            AUREA_CHECK(frame); if (!frame) return;
            AUREA_CHECK_EQ(pts, end);
            end = pts + frame->durationUs;
            ++count;
        }
        AUREA_CHECK(eos);
        AUREA_CHECK(count >= 40 && count <= left);
    }
}

// The storage goes away during the export: that is an error, never a shorter or
// frozen video reported as finished.
AUREA_TEST(FFmpegExport, PortableSourceFailsWhenTheStorageStopsReading) {
    constexpr u32 frames = 240;
    const auto path = output("portable-read-error");
    auto sink = make_ffmpeg_export_sink(nullptr);
    // With sound the file is far larger than what opening it buffers.
    if (!sink || !exportNumbered(*sink, path, frames, 30, true, ExportCodec::H264, true)) return;
    const auto length = static_cast<i64>(std::filesystem::file_size(path));
    std::FILE* input = std::fopen(path.c_str(), "rb");
    AUREA_CHECK(input); if (!input) return;
    auto source = open_portable_video_stream(input, 0, length);
    AUREA_CHECK(source); if (!source) return;
    // The same descriptor, now without read access: seeks work, reads fail.
#if defined(_WIN32)
    const int blocked = ::_open(path.c_str(), _O_WRONLY | _O_BINARY);
    AUREA_CHECK(blocked >= 0 && ::_dup2(blocked, ::_fileno(input)) == 0);
    if (blocked >= 0) ::_close(blocked);
#else
    const int blocked = ::open(path.c_str(), O_WRONLY);
    AUREA_CHECK(blocked >= 0 && ::dup2(blocked, ::fileno(input)) >= 0);
    if (blocked >= 0) ::close(blocked);
#endif
    FrameRef frame;
    i64 pts = -1;
    bool eos = false;
    u32 count = 0;
    Status status = OkStatus;
    while (count <= frames && (status = source->next_frame(0, frame, pts, eos)).ok() && !eos) ++count;
    std::printf("(%lld KB, %u pictures before the error) ", static_cast<long long>(length >> 10), count);
    AUREA_CHECK(!eos && count < frames);
    AUREA_CHECK_EQ(status.code(), Errc::DecodeFailed);
}

AUREA_TEST(FFmpegExport, GalleryDescriptorRangeDecodesAndSeeksWithoutOpeningItsPath) {
    constexpr u32 frames = 36;
    const auto movie = output("gallery-descriptor-original");
    auto sink = make_ffmpeg_export_sink(nullptr);
    if (!sink || !exportNumbered(*sink, movie, frames, 30, false, ExportCodec::H264, true)) return;
    const auto wrapped = output("gallery-descriptor-range");
    const auto length = static_cast<i64>(std::filesystem::file_size(movie));
    constexpr i64 offset = 128;
    {
        std::ifstream source(movie, std::ios::binary);
        std::ofstream target(wrapped, std::ios::binary);
        target << std::string(offset, 'x') << source.rdbuf() << "outside media range";
        AUREA_CHECK(target.good());
    }

    auto source = open_portable_video_stream(std::fopen(wrapped.c_str(), "rb"), offset, length);
    AUREA_CHECK(source != nullptr);
    if (!source) return;
    AUREA_CHECK_EQ(source->info().codedWidth, kWidth);
    AUREA_CHECK_EQ(source->info().codedHeight, kHeight);
    FrameRef frame;
    i64 pts = -1;
    bool eos = false;
    u32 count = 0;
    while (count <= frames && good(source->next_frame(0, frame, pts, eos)) && !eos) {
        AUREA_CHECK(frame && frame->owns_cpu_backing());
        AUREA_CHECK_EQ(pts, std::llround(count * 1'000'000. / 30.));
        ++count;
    }
    AUREA_CHECK(eos);
    AUREA_CHECK_EQ(count, frames);
    constexpr i64 requested = 233'333;
    if (!good(source->seek_to_keyframe(requested))) return;
    for (u32 i = 0; i < frames; ++i) {
        if (!good(source->next_frame(requested, frame, pts, eos)) || eos || frame) break;
    }
    AUREA_CHECK(frame && !eos && frame->covers(requested));
    AUREA_CHECK_EQ(pts, requested);
    if (frame) AUREA_CHECK(frame->planes[0][24 * frame->strides[0] + 6] > 180);

    AUREA_CHECK(!open_portable_video_stream(std::fopen(wrapped.c_str(), "rb"), offset, 24));
}

AUREA_TEST(FFmpegExport, NativeSoftwareHevcPreservesAllPicturesAndAudio) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    if (!avcodec_find_encoder_by_name("libkvazaar") && !avcodec_find_encoder_by_name("libx265")) {
        auto video = configuration(); video.codec = ExportCodec::HEVC;
        const auto path = output("hevc-unavailable");
        const auto status = sink->open(path.c_str(), video, nullptr);
        if (!status.ok()) {
            AUREA_CHECK_EQ(status.code(), Errc::EncoderUnavailable);
            AUREA_CHECK(!std::filesystem::exists(path));
            std::printf("\n    HEVC software unavailable explicitly reported; no output published\n");
            return;
        }
        // Android may supply a classified native software encoder via FFmpeg.
        AUREA_CHECK(sink->encoder_info().acceleration == ExportSink::Acceleration::Software);
        sink->abort();
    }
    (void)exportNumbered(*sink, output("hevc-stereo"), 90, 30, true, ExportCodec::HEVC);
}
AUREA_TEST(FFmpegExport, NativeSoftwareHevcPreservesNonEightPictureDimensions) {
    if (!avcodec_find_encoder_by_name("libkvazaar") && !avcodec_find_encoder_by_name("libx265")) {
        std::printf("(software HEVC absent; explicit unavailability covered separately) ");
        return;
    }
    constexpr u32 width = 854, height = 482, stride = 864, frames = 15;
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    auto video = configuration(); video.width = width; video.height = height; video.codec = ExportCodec::HEVC;
    const auto path = output("hevc-non8");
    if (!good(sink->open(path.c_str(), video, nullptr))) return;
    std::vector<u8> y(stride * height, 0xA5), uv(stride * height / 2, 0xA5);
    for (u32 row = 0; row < height / 2; ++row) std::fill_n(uv.data() + row * stride, width, u8{128});
    for (u32 frame = 0; frame < frames; ++frame) {
        for (u32 row = 0; row < height; ++row) {
            std::fill_n(y.data() + row * stride, width, u8{32});
            std::fill_n(y.data() + row * stride + 20 + frame * 12, 16, u8{220});
        }
        if (!good(sink->write_video(y.data(), stride, uv.data(), stride, std::llround(frame * 1'000'000.0 / 30)))) return;
    }
    if (!good(sink->finish())) return;
    if (!good(sink->validate_output(ExportOutputValidation{width, height, frames, 30, false}))) return;
    const auto decoded = aurea::test::verify_native_export(path, frames, width, height, 30, false);
    AUREA_CHECK(decoded.ok); AUREA_CHECK_EQ(decoded.pictures, frames);
    AUREA_CHECK_EQ(decoded.contrastingFrames, frames); AUREA_CHECK_EQ(decoded.distinctFrameHashes, frames);
    if (!decoded.ok) std::printf("\n    HEVC non-eight independent decode: %s\n", decoded.error.c_str());
}
AUREA_TEST(FFmpegExport, FractionalClockSurvivesAllFramesAndReopen) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    if (!exportNumbered(*sink, output("fractional-2997"), 300, 30000.0 / 1001, true)) return;
    (void)exportNumbered(*sink, output("reopened-5994"), 120, 60000.0 / 1001, false);
}
AUREA_TEST(FFmpegExport, LongNativeEncodePreservesEveryPictureWithFixedInputBuffers) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    // Two minutes / 3600 frames. The input buffers remain 36 KiB throughout.
    (void)exportNumbered(*sink, output("long-120s"), 3600, 30, true);
}
AUREA_TEST(FFmpegExport, SubOneFpsPreservesAbsolutePictureClockAndFinalDuration) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    (void)exportNumbered(*sink, output("half-fps"), 3, .5, false);
}
AUREA_TEST(FFmpegExport, MonoSampleRateConversionFlushesPartialAacTail) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    constexpr u32 inputRate = 44117, sourceSamples = 1025;
    const double fps = double(inputRate) / sourceSamples;
    const auto video = configuration(fps); AudioStreamConfig audio; audio.channels = 1; audio.sampleRate = inputRate;
    const auto path = output("mono-resampled-tail"); Picture picture; picture.numbered(0);
    if (!good(sink->open(path.c_str(), video, &audio))) return;
    if (!good(sink->write_video(picture.y.data(), kStride, picture.uv.data(), kStride, 0))) return;
    std::vector<i16> pcm(sourceSamples);
    for (u32 sample = 0; sample < sourceSamples; ++sample)
        pcm[sample] = static_cast<i16>(12000 * std::sin(double(sample) * 440 * 6.283185307179586 / inputRate));
    // Two deliberately uneven chunks exercise the absolute sample clock.
    if (!good(sink->write_audio(pcm.data(), 513, 0))) return;
    if (!good(sink->write_audio(pcm.data() + 513, 512, std::llround(513 * 1'000'000.0 / inputRate)))) return;
    if (!good(sink->finish())) return;
    if (!good(sink->validate_output(ExportOutputValidation{kWidth, kHeight, 1, fps, true}))) return;
    const auto decoded = decode(path, fps);
    AUREA_CHECK(decoded.opened && decoded.cleanEof && decoded.pixelsOrdered && decoded.exactClock);
    AUREA_CHECK_EQ(decoded.videoFrames, 1u); AUREA_CHECK_EQ(decoded.audioChannels, 1u); AUREA_CHECK_EQ(decoded.sampleRate, 44100u);
    const i64 expected = std::llround(double(sourceSamples) * 44100 / inputRate);
    AUREA_CHECK(std::llabs(static_cast<i64>(decoded.audioSamples) - expected) <= 1024);
    AUREA_CHECK(decoded.audioSamples >= static_cast<u64>(expected));
    AUREA_CHECK(decoded.audioSamples > 0 && decoded.audioSquare / decoded.audioSamples > .001);
}
AUREA_TEST(FFmpegExport, IndependentValidationRejectsTruncatedFinalizedMp4) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    const auto path = output("truncated-finalized");
    if (!exportNumbered(*sink, path, 30, 30, false)) return;
    std::error_code error;
    const auto originalBytes = std::filesystem::file_size(path, error); AUREA_CHECK(!error);
    if (error) return;
    std::filesystem::resize_file(path, originalBytes / 2, error); AUREA_CHECK(!error);
    if (error) return;
    AUREA_CHECK(!sink->validate_output(ExportOutputValidation{kWidth, kHeight, 30, 30, false}).ok());
}
AUREA_TEST(FFmpegExport, CleanEncodePassesContentCheckAndWrongPictureFailsItInBothModes) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    const auto path = output("content-check");
    if (!exportNumbered(*sink, path, 60, 30, false)) return;
    ExportOutputValidation expected{kWidth, kHeight, 60, 30, false};
    AUREA_CHECK(sink->validate_output(expected).ok());
    expected.simulateContentMismatchFrame = 30;
    AUREA_CHECK(!sink->validate_output(expected).ok());
    expected.strict = false;
    AUREA_CHECK(!sink->validate_output(expected).ok());
}
AUREA_TEST(FFmpegExport, MissingHalfOfAudioCannotPublishAValidVideoTrack) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    const auto path = output("incomplete-audio");
    std::error_code ec; std::filesystem::remove(path, ec);
    const auto video = configuration(); AudioStreamConfig audio; Picture picture; picture.numbered(0);
    if (!good(sink->open(path.c_str(), video, &audio))) return;
    if (!good(sink->write_video(picture.y.data(), kStride, picture.uv.data(), kStride, 0))) return;
    std::vector<i16> pcm(800 * 2, 1000);
    if (!good(sink->write_audio(pcm.data(), 800, 0))) return;
    AUREA_CHECK(sink->finish().code() == Errc::EncodeFailed);
    AUREA_CHECK(!std::filesystem::exists(path));
    sink->abort();
}
AUREA_TEST(FFmpegExport, CorruptStagingPreservesExistingTargetUntilIndependentValidation) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    const auto path = output("atomic-existing-target");
    const std::string original = "owned-existing-output-must-survive-a-failed-export";
    { std::ofstream stream(path, std::ios::binary | std::ios::trunc); stream << original; }
    auto existing = [&] { std::ifstream stream(path, std::ios::binary); return std::string(std::istreambuf_iterator<char>(stream), {}); };
    auto video = configuration(); video.validateBeforePublish = true; Picture picture;
    auto writeThree = [&]() {
        if (!good(sink->open(path.c_str(), video, nullptr))) return false;
        for (u32 i = 0; i < 3; ++i) {
            picture.numbered(i);
            if (!good(sink->write_video(picture.y.data(), kStride, picture.uv.data(), kStride, std::llround(i * 1'000'000.0 / 30)))) return false;
        }
        return good(sink->finish());
    };
    if (!writeThree()) return;
    AUREA_CHECK(existing() == original);
    const auto target = std::filesystem::path(path);
    std::filesystem::path staged; u32 stages = 0;
    for (const auto& entry : std::filesystem::directory_iterator(target.parent_path())) {
        if (entry.path().filename().string().rfind(target.filename().string() + ".aurea-ffmpeg-", 0) == 0) {
            staged = entry.path(); ++stages;
        }
    }
    AUREA_CHECK_EQ(stages, 1u); if (stages != 1) return;
    std::error_code ec; const auto bytes = std::filesystem::file_size(staged, ec); AUREA_CHECK(!ec); if (ec) return;
    std::filesystem::resize_file(staged, bytes / 2, ec); AUREA_CHECK(!ec); if (ec) return;
    AUREA_CHECK(!sink->validate_output(ExportOutputValidation{kWidth, kHeight, 3, 30, false}).ok());
    AUREA_CHECK(existing() == original);
    sink->abort(); AUREA_CHECK(!std::filesystem::exists(staged)); AUREA_CHECK(existing() == original);
    if (!writeThree()) return;
    AUREA_CHECK(existing() == original);
    if (!good(sink->validate_output(ExportOutputValidation{kWidth, kHeight, 3, 30, false}))) return;
    const auto decoded = decode(path, 30);
    AUREA_CHECK(decoded.opened && decoded.cleanEof && decoded.pixelsOrdered && decoded.exactClock);
    AUREA_CHECK_EQ(decoded.videoFrames, 3u);
}
AUREA_TEST(FFmpegExport, RejectsDiscontinuousVideoAudioAndWrongValidationCount) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    Picture picture; picture.numbered(0); const auto video = configuration();
    if (!good(sink->open(output("bad-clock").c_str(), video, nullptr))) return;
    AUREA_CHECK(!sink->write_video(picture.y.data(), kStride, picture.uv.data(), kStride, 33333).ok());
    sink->abort();
    if (!good(sink->open(output("duplicate-clock").c_str(), video, nullptr))) return;
    if (!good(sink->write_video(picture.y.data(), kStride, picture.uv.data(), kStride, 0))) return;
    AUREA_CHECK(!sink->write_video(picture.y.data(), kStride, picture.uv.data(), kStride, 0).ok());
    sink->abort();
    AudioStreamConfig audio; const i16 pcm[3200]{};
    if (!good(sink->open(output("bad-audio-clock").c_str(), video, &audio))) return;
    AUREA_CHECK(!sink->write_audio(pcm, 1600, 1'000'000).ok()); sink->abort();
    const auto path = output("wrong-count");
    if (!good(sink->open(path.c_str(), video, nullptr))) return;
    if (!good(sink->write_video(picture.y.data(), kStride, picture.uv.data(), kStride, 0))) return;
    if (!good(sink->finish())) return;
    AUREA_CHECK(!sink->validate_output(ExportOutputValidation{kWidth, kHeight, 2, 30, false}).ok());
}
/// Escada com som: o 1o degrau só reprova o 1o pacote no quadro 3, quando o
/// som dos quadros 0..3 já entrou no contêiner (o caso do hardware por Surface,
/// cujo 1o pacote sai alguns quadros depois). O som guardado no período de
/// teste volta junto dos quadros: o arquivo sai inteiro no 2o degrau, com todos
/// os quadros na ordem, relógio exato e som contínuo.
AUREA_TEST(FFmpegExport, LadderFallbackAfterAudioKeepsEveryFrameAndContinuousSound) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    if (!avcodec_find_encoder_by_name("prores_ks") || !avcodec_find_encoder_by_name("prores_aw")) {
        std::printf("\n    sem dois encoders ProRes neste FFmpeg: escada de um degrau so\n");
        return;
    }
    set_export_ladder_test_fault(3);
    const bool exported = exportNumbered(*sink, output("ladder-audio-fallback"), 15, 30, true, ExportCodec::ProRes);
    set_export_ladder_test_fault(0);
    AUREA_CHECK(exported);
    // O 2o degrau ficou: o 1o foi reprovado e trocado, sem erro.
    AUREA_CHECK(std::strcmp(sink->encoder_info().name, "prores_aw") == 0);
}
AUREA_TEST(FFmpegExport, CancellationAbortsPartialFileAndAllowsNewSession) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    std::atomic<bool> cancel{false}; sink->set_cancel_flag(&cancel);
    const auto path = output("cancelled"); const auto video = configuration(); Picture picture;
    if (!good(sink->open(path.c_str(), video, nullptr))) return;
    cancel = true;
    const auto began = std::chrono::steady_clock::now();
    AUREA_CHECK(sink->write_video(picture.y.data(), kStride, picture.uv.data(), kStride, 0).code() == Errc::Cancelled);
    sink->abort();
    AUREA_CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(1));
    AUREA_CHECK(!std::filesystem::exists(path));
    cancel = false;
    (void)exportNumbered(*sink, output("after-cancel"), 15, 30, false);
}

namespace {
// Som dos exports abaixo, em 48 kHz estéreo a 30 qps.
enum class Tone { None, Stereo, RightOnly, Silent };

// Export de quadros numerados sem as conferências extras de exportNumbered:
// finish() já roda a validação interna estrita (decode inteiro) e publica.
Status exportTone(ExportSink& sink, const std::string& path, u32 frames, Tone tone) {
    std::error_code ec; std::filesystem::remove(path, ec);
    const auto video = configuration(30); AudioStreamConfig audio;
    if (const Status s = sink.open(path.c_str(), video, tone == Tone::None ? nullptr : &audio); !s.ok()) return s;
    Picture picture; std::vector<i16> pcm(4096 * 2); u64 samples = 0;
    for (u32 n = 0; n < frames; ++n) {
        picture.numbered(n);
        if (const Status s = sink.write_video(picture.y.data(), kStride, picture.uv.data(), kStride,
                                              std::llround(n * 1'000'000.0 / 30)); !s.ok()) return s;
        if (tone == Tone::None) continue;
        const u64 target = static_cast<u64>(std::llround((n + 1) * kRate / 30.0));
        while (samples < target) {
            const u32 count = static_cast<u32>(std::min<u64>(4096, target - samples));
            for (u32 s = 0; s < count; ++s) {
                const double t = double(samples + s) / kRate;
                pcm[s * 2] = tone == Tone::Stereo ? static_cast<i16>(12000 * std::sin(t * 440 * 6.283185307179586)) : i16{0};
                pcm[s * 2 + 1] = tone == Tone::Silent ? i16{0} : static_cast<i16>(12000 * std::sin(t * 880 * 6.283185307179586));
            }
            if (const Status s = sink.write_audio(pcm.data(), count, std::llround(samples * 1'000'000.0 / kRate)); !s.ok()) return s;
            samples += count;
        }
    }
    return sink.finish();
}
std::string detailOf(const Status& status) { return std::string(status.detail().data(), status.detail().size()); }
std::string warningsOf(const ExportSink& sink) { const char* w = sink.validation_warnings(); return w ? w : ""; }

struct PacketSpan { i64 pos = -1; int size = 0; bool key = false; };
// Pacotes de vídeo do arquivo, na ordem do contêiner (posição e tamanho no arquivo).
std::vector<PacketSpan> videoPackets(const std::string& path) {
    std::vector<PacketSpan> spans;
    AVFormatContext* format = nullptr; AVPacket* packet = av_packet_alloc();
    if (packet && avformat_open_input(&format, path.c_str(), nullptr, nullptr) >= 0 &&
        avformat_find_stream_info(format, nullptr) >= 0) {
        const int vi = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        while (vi >= 0 && av_read_frame(format, packet) >= 0) {
            if (packet->stream_index == vi)
                spans.push_back(PacketSpan{packet->pos, packet->size, (packet->flags & AV_PKT_FLAG_KEY) != 0});
            av_packet_unref(packet);
        }
    }
    av_packet_free(&packet); avformat_close_input(&format);
    return spans;
}
// Zera o conteúdo do slice (depois do prefixo de 4 bytes e do cabeçalho NAL):
// o pacote continua com tamanho, posição e PTS certos — só o bitstream estraga.
bool corruptPayload(const std::string& path, const PacketSpan& span) {
    if (span.pos < 0 || span.size <= 6) return false;
    std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
    if (!file) return false;
    file.seekp(span.pos + 5);
    const std::vector<char> zeros(static_cast<size_t>(span.size - 5), 0);
    file.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
    return static_cast<bool>(file);
}
// Acima dos 900 quadros do decode inteiro do sink (kFullValidationFrames). GOP
// de 2 s = 60 quadros → 50 GOPs; orçamento 20·√3000 ≈ 1095 quadros → blocos de
// 3 GOPs, um decodificado por bloco: o GOP 0 (1o bloco) é decodificado e o GOP 1
// nunca (FFmpegExportSink.cpp, plan_bounded_validation).
constexpr u32 kBoundedFrames = 3000;
} // namespace

/// E3: o nível do som decodificado é medido em todos os canais. Uma mixagem
/// só no canal direito (esquerdo mudo) era reprovada como "saiu sem som"
/// porque só o canal 0 contava; o finish() abaixo já roda a validação estrita.
AUREA_TEST(FFmpegExport, RightOnlyMixPassesAudioLossCheckInBothModes) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    const auto path = output("right-only-audio");
    if (!good(exportTone(*sink, path, 30, Tone::RightOnly))) return;
    ExportOutputValidation expected{kWidth, kHeight, 30, 30, true};
    if (!good(sink->validate_output(expected))) return;
    expected.strict = false;
    if (!good(sink->validate_output(expected))) return;
    // Pré-condição do caso: o arquivo tem som e o canal esquerdo está mudo
    // (abaixo de 1 % da energia; o AAC só deixa vazar ruído de quantização).
    const auto decoded = decode(path, 30);
    AUREA_CHECK(decoded.opened && decoded.cleanEof);
    AUREA_CHECK_EQ(decoded.audioChannels, 2u);
    AUREA_CHECK(decoded.audioSamples > 0 && decoded.audioSquare / (decoded.audioSamples * 2) > .01);
    AUREA_CHECK(decoded.leftSquare < decoded.audioSquare * .01);
}

/// E3: arquivo realmente mudo com fonte audível continua reprovado nos dois
/// modos. O MP4 publicado do export audível é trocado pelo de um export mudo
/// com os mesmos quadros e relógio: só o som diverge do que o encoder recebeu.
AUREA_TEST(FFmpegExport, SilentOutputWithAudibleSourceFailsAudioLossCheckInBothModes) {
    auto silent = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(silent != nullptr); if (!silent) return;
    const auto silentPath = output("audio-lost-silent");
    if (!good(exportTone(*silent, silentPath, 30, Tone::Silent))) return;   // fonte muda: passa
    const Tone audible[] = {Tone::RightOnly, Tone::Stereo};
    for (const bool strict : {false, true}) {
        auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
        const auto path = output(strict ? "audio-lost-strict" : "audio-lost-tolerant");
        if (!good(exportTone(*sink, path, 30, audible[strict ? 1 : 0]))) return;
        std::error_code ec;
        std::filesystem::copy_file(silentPath, path, std::filesystem::copy_options::overwrite_existing, ec);
        AUREA_CHECK(!ec); if (ec) return;
        ExportOutputValidation expected{kWidth, kHeight, 30, 30, true};
        expected.strict = strict;
        const Status lost = sink->validate_output(expected);
        AUREA_CHECK(!lost.ok());
        AUREA_CHECK_MSG(detailOf(lost).find("sem som") != std::string::npos, detailOf(lost).c_str());
    }
}

/// E6: export longo no modo tolerante usa a validação limitada (pacotes de
/// todo o arquivo, decode de parte dos GOPs, áudio inteiro): passa sem aviso, e
/// o progresso "validando N/M" termina em M. O estrito (decode inteiro) também.
AUREA_TEST(FFmpegExport, BoundedValidationPassesLongExportAndProgressEndsAtEveryFrame) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    const auto path = output("bounded-long");
    if (!good(exportTone(*sink, path, kBoundedFrames, Tone::Stereo))) return;
    const auto packets = videoPackets(path);
    AUREA_CHECK_EQ(packets.size(), size_t{kBoundedFrames});
    const auto keys = std::count_if(packets.begin(), packets.end(), [](const PacketSpan& p) { return p.key; });
    AUREA_CHECK(keys >= 20);   // GOPs bastantes para o plano limitado valer
    std::atomic<u64> progress{0};
    ExportOutputValidation expected{kWidth, kHeight, kBoundedFrames, 30, true};
    expected.validatedFrames = &progress; expected.strict = false;
    auto began = std::chrono::steady_clock::now();
    if (!good(sink->validate_output(expected))) return;
    const double limitedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    AUREA_CHECK_EQ(progress.load(), u64{kBoundedFrames});
    AUREA_CHECK_MSG(warningsOf(*sink).empty(), warningsOf(*sink).c_str());
    progress = 0; expected.strict = true;
    began = std::chrono::steady_clock::now();
    if (!good(sink->validate_output(expected))) return;
    const double fullMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    AUREA_CHECK_EQ(progress.load(), u64{kBoundedFrames});
    std::printf("\n    %u quadros, %lld GOPs: limitada %.0f ms, inteira %.0f ms\n",
        kBoundedFrames, static_cast<long long>(keys), limitedMs, fullMs);
}

/// E6: arquivo cortado no fim. A leitura de TODOS os pacotes continua na
/// validação limitada, então o corte é visto como no decode inteiro: o estrito
/// reprova; o tolerante segue a política existente ("arquivo truncado no fim
/// ainda serve se tem quadros") e publica COM aviso de leitura/quadros ausentes.
/// O teste exige que o corte seja notado (reprovado ou avisado), nunca silencioso.
AUREA_TEST(FFmpegExport, BoundedValidationStillSeesTruncatedFileAndStrictRejectsIt) {
    auto sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return;
    const auto path = output("bounded-truncated");
    if (!good(exportTone(*sink, path, kBoundedFrames, Tone::None))) return;
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(path, ec); AUREA_CHECK(!ec); if (ec) return;
    std::filesystem::resize_file(path, bytes - bytes / 8, ec); AUREA_CHECK(!ec); if (ec) return;
    std::atomic<u64> progress{0};
    ExportOutputValidation expected{kWidth, kHeight, kBoundedFrames, 30, false};
    expected.validatedFrames = &progress; expected.strict = false;
    const Status tolerant = sink->validate_output(expected);
    const std::string warned = warningsOf(*sink);
    std::printf("\n    tolerante: %s%s [%s], progresso %llu/%u\n", tolerant.ok() ? "publicado" : "reprovado: ",
        tolerant.ok() ? "" : detailOf(tolerant).c_str(), warned.c_str(),
        static_cast<unsigned long long>(progress.load()), kBoundedFrames);
    AUREA_CHECK(!tolerant.ok() || warned.find("frames ausentes") != std::string::npos);
    AUREA_CHECK(progress.load() < kBoundedFrames);   // pacotes cortados não contam como conferidos
    if (!tolerant.ok()) return;   // reprovado: a sessão fica em Failed, o estrito não roda de novo
    expected.strict = true;
    AUREA_CHECK(!sink->validate_output(expected).ok());
}

/// E6, limite honesto da validação limitada: o bitstream estragado de um pacote
/// num GOP que ela NÃO decodifica passa sem aviso — tamanho, posição, PTS,
/// contagem e relógio do pacote seguem certos, e só o decoder veria o defeito.
/// (No tolerante o decode inteiro também só AVISARIA disso, a menos que a
/// imagem mudasse o bastante para a amostra de conteúdo reprovar.) O mesmo
/// estrago num GOP decodificado (o GOP 0, sempre decodificado) é notado, e o
/// estrito (decode inteiro) reprova o arquivo.
AUREA_TEST(FFmpegExport, BoundedValidationSkipsPayloadOfUndecodedGopButSeesDecodedOnes) {
    const auto exportCorrupt = [](const char* name, bool firstGop, std::unique_ptr<ExportSink>& sink,
                                  std::string& path) {
        sink = make_ffmpeg_export_sink(nullptr); AUREA_CHECK(sink != nullptr); if (!sink) return false;
        path = output(name);
        if (!good(exportTone(*sink, path, kBoundedFrames, Tone::None))) return false;
        const auto packets = videoPackets(path);
        std::vector<size_t> keys;
        for (size_t i = 0; i < packets.size(); ++i) if (packets[i].key) keys.push_back(i);
        AUREA_CHECK(keys.size() >= 4 && keys[0] == 0); if (keys.size() < 4 || keys[0] != 0) return false;
        // Pacote do meio do GOP 0 (quadros 0..k1) ou do GOP 1 (k1..k2), nunca o keyframe.
        const size_t target = firstGop ? keys[1] / 2 : (keys[1] + keys[2]) / 2;
        AUREA_CHECK(!packets[target].key);
        const bool corrupted = corruptPayload(path, packets[target]);
        AUREA_CHECK(corrupted);
        return corrupted;
    };
    ExportOutputValidation expected{kWidth, kHeight, kBoundedFrames, 30, false};
    std::unique_ptr<ExportSink> sink; std::string path;
    // GOP 1 (fora do plano): limitado passa sem aviso; o estrito reprova.
    if (!exportCorrupt("bounded-undecoded-gop", false, sink, path)) return;
    expected.strict = false;
    const Status skipped = sink->validate_output(expected);
    AUREA_CHECK(skipped.ok());
    AUREA_CHECK_MSG(warningsOf(*sink).empty(), warningsOf(*sink).c_str());
    expected.strict = true;
    AUREA_CHECK(!sink->validate_output(expected).ok());
    // GOP 0 (sempre decodificado): o limitado nota (aviso ou reprovação).
    if (!exportCorrupt("bounded-decoded-gop", true, sink, path)) return;
    expected.strict = false;
    const Status seen = sink->validate_output(expected);
    const std::string warned = warningsOf(*sink);
    std::printf("\n    GOP 0 estragado, limitado: %s [%s]\n", seen.ok() ? "publicado com aviso" : detailOf(seen).c_str(),
        warned.c_str());
    AUREA_CHECK(!seen.ok() || !warned.empty());
}

// 0.5.3 (P0-5): encoder que rearredonda o tempo ou descarta quadros.
#include "Export053Sink.inl"
#endif
