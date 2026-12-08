// =============================================================================
//  Aurea / platform / windows / FfmpegMedia.cpp
//
//  Decoder de vídeo e áudio pelo FFmpeg, só no PC, usado quando o Media
//  Foundation não abre (ou abre e não decodifica) o arquivo. Os quadros saem
//  sempre em NV12 (8 bits) ou P010 (10 bits), como os do Media Foundation.
// =============================================================================
#include "FfmpegMedia.hpp"
#include "aurea/core/Log.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/media/MediaDuration.hpp"

#pragma warning(push, 0)
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}
#pragma warning(pop)

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <thread>

namespace aurea::windows {
namespace {
constexpr AVRational kMicros{1, 1'000'000};
// Só contêineres de mídia: listas (HLS, concat) e imagens ficam de fora.
constexpr const char* kVideoFormats =
    "mov,matroska,webm,avi,mpegts,mpeg,flv,asf,mxf,ogg,dv,rm,ivf,h264,hevc,m4v,mpegvideo,nut,wtv";
constexpr const char* kAudioFormats =
    "mov,matroska,webm,avi,mpegts,mpeg,flv,asf,mxf,ogg,dv,rm,nut,wtv,wav,w64,mp3,aac,flac,aiff,caf,amr,ac3,eac3,dts,ape,wv,tta,au";

/// Arquivo aberto com um único fluxo ligado. Cada operação tem um prazo.
struct Input {
    AVFormatContext* file = nullptr;
    AVStream* stream = nullptr;
    AVPacket* packet = nullptr;
    int index = -1;
    u64 deadline = 0;

    ~Input() {
        av_packet_free(&packet);
        avformat_close_input(&file);
    }
    void arm() noexcept { deadline = monotonic_ns() + 10'000'000'000ull; }
    bool expired() const noexcept { return monotonic_ns() >= deadline; }
    static int interrupt(void* self) noexcept { return static_cast<Input*>(self)->expired(); }

    bool open(const char* path, AVMediaType type, const char* formats) noexcept {
        if (!path || !*path || std::strstr(path, "://")) return false;
        file = avformat_alloc_context();
        packet = av_packet_alloc();
        if (!file || !packet) return false;
        file->interrupt_callback = {&Input::interrupt, this};
        AVDictionary* options = nullptr;
        av_dict_set(&options, "protocol_whitelist", "file", 0);
        av_dict_set(&options, "format_whitelist", formats, 0);
        arm();
        const int opened = avformat_open_input(&file, path, nullptr, &options);
        av_dict_free(&options);
        if (opened < 0 || avformat_find_stream_info(file, nullptr) < 0) return false;
        index = av_find_best_stream(file, type, -1, -1, nullptr, 0);
        if (index < 0) return false;
        stream = file->streams[index];
        // Capa de música (MP3/M4A) não é vídeo.
        if (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) return false;
        for (unsigned i = 0; i < file->nb_streams; ++i)
            if (static_cast<int>(i) != index) file->streams[i]->discard = AVDISCARD_ALL;
        return true;
    }
    i64 duration_us() const noexcept {
        if (stream->duration > 0) {
            const i64 start = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
            return std::max<i64>(0, av_rescale_q(av_sat_add64(start, stream->duration), stream->time_base, kMicros));
        }
        return std::max<i64>(0, file->duration);
    }
    bool seek(i64 us) noexcept {
        arm();
        const i64 start = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
        const i64 ts = std::max(start, av_rescale_q_rnd(std::max<i64>(0, us), kMicros, stream->time_base, AV_ROUND_DOWN));
        av_packet_unref(packet);
        return av_seek_frame(file, index, ts, AVSEEK_FLAG_BACKWARD) >= 0;
    }
    /// Próximo quadro do codec. Pacote estragado é pulado.
    bool decode(AVCodecContext* codec, AVFrame* out, bool& draining, bool& eos) noexcept {
        u32 bad = 0;
        while (!expired()) {
            const int got = avcodec_receive_frame(codec, out);
            if (got >= 0) return true;
            if (got == AVERROR_EOF) { eos = true; return true; }
            if (got == AVERROR_INVALIDDATA) { if (++bad > 64) return false; continue; }
            if (got != AVERROR(EAGAIN) || draining) return false;
            const int read = av_read_frame(file, packet);
            if (read < 0) {
                if (read != AVERROR_EOF && expired()) return false;
                draining = true;   // fim, ou arquivo cortado: o que há no codec ainda sai
                if (avcodec_send_packet(codec, nullptr) < 0) return false;
                continue;
            }
            const int sent = packet->stream_index == index ? avcodec_send_packet(codec, packet) : 0;
            av_packet_unref(packet);
            if (sent < 0 && (sent != AVERROR_INVALIDDATA || ++bad > 64)) return false;
        }
        return false;
    }
};

i64 to_us(i64 ts, AVRational base) noexcept {
    return av_rescale_q_rnd(ts, base, kMicros, static_cast<AVRounding>(AV_ROUND_NEAR_INF | AV_ROUND_PASS_MINMAX));
}

/// Um dispositivo D3D11 para todos os decoders; nulo = PC sem decode na placa.
AVBufferRef* hardware_device() noexcept {
    static AVBufferRef* device = [] {
        AVBufferRef* d = nullptr;
        if (av_hwdevice_ctx_create(&d, AV_HWDEVICE_TYPE_D3D11VA, nullptr, nullptr, 0) < 0) return static_cast<AVBufferRef*>(nullptr);
        return d;
    }();
    return device;
}
AVPixelFormat pick_hardware(AVCodecContext* codec, const AVPixelFormat* list) noexcept {
    for (const AVPixelFormat* p = list; *p != AV_PIX_FMT_NONE; ++p) if (*p == AV_PIX_FMT_D3D11) return *p;
    return avcodec_default_get_format(codec, list);
}

struct PlaneFrame final : DecodedFrame {
    AVFrame* storage = nullptr;
    ~PlaneFrame() override { av_frame_free(&storage); }
    bool owns_cpu_backing() const noexcept override { return true; }
};

class Video final : public VideoDecoderBackend {
public:
    ~Video() override {
        av_frame_free(&frame_);
        av_frame_free(&ahead_);
        avcodec_free_context(&codec_);
        sws_freeContext(scale_);
    }

    bool open(const char* path, bool hardware, bool thumbnail) noexcept {
        if (!in_.open(path, AVMEDIA_TYPE_VIDEO, kVideoFormats)) return false;
        const AVCodecParameters& p = *in_.stream->codecpar;
        if (p.width <= 0 || p.height <= 0 || p.width > 16384 || p.height > 16384) return false;
        frame_ = av_frame_alloc();
        ahead_ = av_frame_alloc();
        if (!frame_ || !ahead_) return false;
        if (!(hardware && start_codec(true, thumbnail)) && !start_codec(false, thumbnail)) return false;

        info_.codedWidth = static_cast<u32>(frame_->width);
        info_.codedHeight = static_cast<u32>(frame_->height);
        info_.cropRight = info_.codedWidth - 1;
        info_.cropBottom = info_.codedHeight - 1;
        info_.color = color_of(*frame_, depth_of(*frame_), false);
        const auto* side = av_packet_side_data_get(p.coded_side_data, p.nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
        if (side && side->size >= 9 * sizeof(int32_t)) {
            const double angle = -av_display_rotation_get(reinterpret_cast<const int32_t*>(side->data));
            if (std::isfinite(angle)) info_.rotation = static_cast<u32>((std::lround(angle / 90.0) * 90 % 360 + 360) % 360);
        }
        const double fps = av_q2d(av_guess_frame_rate(in_.file, in_.stream, nullptr));
        if (std::isfinite(fps) && fps > 0) info_.fps = fps;
        info_.durationUs = in_.duration_us();
        info_.preciseFrameTiming = true;
        const char* mime = p.codec_id == AV_CODEC_ID_HEVC ? "video/hevc" : p.codec_id == AV_CODEC_ID_H264 ? "video/avc"
            : p.codec_id == AV_CODEC_ID_VP9 ? "video/x-vnd.on2.vp9" : p.codec_id == AV_CODEC_ID_AV1 ? "video/av01" : nullptr;
        if (mime) std::snprintf(info_.codec, sizeof(info_.codec), "%s", mime);
        else std::snprintf(info_.codec, sizeof(info_.codec), "video/%s", avcodec_get_name(p.codec_id));
        std::snprintf(info_.decoderName, sizeof(info_.decoderName), "FFmpeg %s%s", codec_->codec->name, info_.hardwareDecoder ? " (D3D11VA)" : "");
        haveFrame_ = true;
        return true;
    }

    const VideoStreamInfo& info() const noexcept override { return info_; }
    u32 max_live_frames() const noexcept override { return 13; }   // cópias próprias, como no Media Foundation
    u32 deep_cache_frames() const noexcept override { return 128; }

    Status seek_to_keyframe(i64 us) noexcept override {
        // O índice do arquivo anda pelo DTS: o quadro-chave achado pode ser
        // MOSTRADO depois do alvo (GOP aberto do HEVC/H.264), e os quadros antes
        // dele não decodificam sozinhos. Volta até um que comece no alvo ou antes.
        const i64 target = std::max<i64>(0, us);
        for (i64 back = 0;; back = back ? back * 2 : 250'000) {
            const i64 at = std::max<i64>(0, target - back);
            if (!in_.seek(at)) return {Errc::DecodeFailed, "FFmpeg: seek do video"};
            reset();
            if (!in_.decode(codec_, frame_, draining_, end_)) return {Errc::DecodeFailed, "FFmpeg: quadro de video"};
            haveFrame_ = !end_;
            if (at == 0 || (haveFrame_ && pts_of(*frame_) <= target)) return OkStatus;
        }
    }

    Status next_frame(i64 from, FrameRef& out, i64& pts, bool& eos) noexcept override {
        in_.arm();
        out.reset();
        eos = false;
        if (!haveFrame_) {
            if (!end_ && !in_.decode(codec_, frame_, draining_, end_)) return {Errc::DecodeFailed, "FFmpeg: quadro de video"};
            if (end_) { pts = lastPts_; eos = true; return OkStatus; }
            haveFrame_ = true;
        }
        pts = pts_of(*frame_);
        // O quadro seguinte dá a duração real (fps variável de celular e gravador de tela).
        for (u32 skipped = 0; !haveAhead_ && !end_ && skipped < 64; ++skipped) {
            if (!in_.decode(codec_, ahead_, draining_, end_)) return {Errc::DecodeFailed, "FFmpeg: quadro de video"};
            if (end_) break;
            if (pts_of(*ahead_) > pts) haveAhead_ = true; else av_frame_unref(ahead_);
        }
        const i64 next = haveAhead_ ? pts_of(*ahead_) : end_ ? info_.durationUs : -1;
        const i64 nominal = frame_->duration > 0 ? to_us(frame_->duration, in_.stream->time_base)
                                                 : static_cast<i64>(std::llround(1e6 / std::max(1.0, info_.fps)));
        const i64 duration = media::presentation_duration_us(pts, next, nominal);
        if (pts >= from || av_sat_add64(pts, duration) > from) {
            if (const Status s = publish(pts, duration, out); !s.ok()) return s;
        }
        lastPts_ = pts;
        av_frame_unref(frame_);
        std::swap(frame_, ahead_);
        haveFrame_ = haveAhead_;
        haveAhead_ = false;
        return OkStatus;
    }

private:
    static int depth_of(const AVFrame& f) noexcept {
        auto format = static_cast<AVPixelFormat>(f.format);
        if (format == AV_PIX_FMT_D3D11 && f.hw_frames_ctx)
            format = reinterpret_cast<const AVHWFramesContext*>(f.hw_frames_ctx->data)->sw_format;
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(format);
        return d && d->comp[0].depth > 8 ? 10 : 8;
    }
    static bool is_rgb(AVPixelFormat format) noexcept {
        const AVPixFmtDescriptor* d = av_pix_fmt_desc_get(format);
        return d && (d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)) != 0;
    }
    static VideoColorInfo color_of(const AVFrame& f, int depth, bool rgb) noexcept {
        auto c = VideoColorInfo::guess(static_cast<u32>(f.width), static_cast<u32>(f.height), static_cast<u8>(depth));
        switch (f.colorspace) {
            case AVCOL_SPC_BT709: c.matrix = YCbCrMatrix::BT709; break;
            case AVCOL_SPC_BT2020_NCL:
            case AVCOL_SPC_BT2020_CL: c.matrix = YCbCrMatrix::BT2020; break;
            case AVCOL_SPC_SMPTE170M:
            case AVCOL_SPC_SMPTE240M:
            case AVCOL_SPC_BT470BG: c.matrix = YCbCrMatrix::BT601; break;
            default: break;
        }
        switch (f.color_primaries) {
            case AVCOL_PRI_BT709: c.primaries = ColorPrimaries::BT709; break;
            case AVCOL_PRI_BT2020: c.primaries = ColorPrimaries::BT2020; break;
            case AVCOL_PRI_SMPTE431:
            case AVCOL_PRI_SMPTE432: c.primaries = ColorPrimaries::P3; break;
            case AVCOL_PRI_SMPTE170M:
            case AVCOL_PRI_SMPTE240M:
            case AVCOL_PRI_BT470BG: c.primaries = ColorPrimaries::BT601; break;
            default: break;
        }
        switch (f.color_trc) {
            case AVCOL_TRC_LINEAR: c.transfer = TransferFunction::Linear; break;
            case AVCOL_TRC_SMPTE2084: c.transfer = TransferFunction::PQ; break;
            case AVCOL_TRC_ARIB_STD_B67: c.transfer = TransferFunction::HLG; break;
            default: break;
        }
        c.fullRange = f.color_range == AVCOL_RANGE_JPEG || f.format == AV_PIX_FMT_YUVJ420P
            || f.format == AV_PIX_FMT_YUVJ422P || f.format == AV_PIX_FMT_YUVJ444P;
        c.fromStream = f.colorspace != AVCOL_SPC_UNSPECIFIED || f.color_range != AVCOL_RANGE_UNSPECIFIED;
        if (rgb) { c.matrix = YCbCrMatrix::BT709; c.fullRange = false; }   // a conversão abaixo usa 709 limitado
        return c;
    }

    /// Abre o codec e prova que ele entrega o primeiro quadro (fica em frame_).
    bool start_codec(bool hardware, bool thumbnail) noexcept {
        avcodec_free_context(&codec_);
        reset();
        const AVCodecParameters& p = *in_.stream->codecpar;
        const AVCodec* decoder = avcodec_find_decoder(p.codec_id);
        if (hardware) {
            // O decoder do próprio FFmpeg é o que conhece o D3D11VA (no AV1, o padrão é o dav1d).
            void* it = nullptr;
            const AVCodec* found = nullptr;
            while (const AVCodec* c = av_codec_iterate(&it)) {
                if (c->id != p.codec_id || !av_codec_is_decoder(c)) continue;
                for (int i = 0; !found; ++i) {
                    const AVCodecHWConfig* h = avcodec_get_hw_config(c, i);
                    if (!h) break;
                    if (h->device_type == AV_HWDEVICE_TYPE_D3D11VA && h->pix_fmt == AV_PIX_FMT_D3D11
                        && (h->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) found = c;
                }
                if (found) break;
            }
            if (!found || !hardware_device()) return false;
            decoder = found;
        }
        codec_ = decoder ? avcodec_alloc_context3(decoder) : nullptr;
        if (!codec_ || avcodec_parameters_to_context(codec_, &p) < 0) return false;
        codec_->pkt_timebase = in_.stream->time_base;
        codec_->max_pixels = 16384LL * 16384LL;
        if (hardware) {
            codec_->hw_device_ctx = av_buffer_ref(hardware_device());
            codec_->get_format = &pick_hardware;
            codec_->extra_hw_frames = 4;
            codec_->thread_count = 1;
        } else {
            const int cores = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
            codec_->thread_count = std::min(cores, thumbnail ? 2 : 8);
            codec_->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
        }
        if (avcodec_open2(codec_, decoder, nullptr) < 0) return false;
        // A 2ª tentativa começa do início outra vez.
        if (started_ && !in_.seek(0)) return false;
        started_ = true;
        in_.arm();
        bool eos = false;
        if (!in_.decode(codec_, frame_, draining_, eos) || eos) return false;
        info_.hardwareDecoder = frame_->format == AV_PIX_FMT_D3D11;
        if (hardware) {
            if (!info_.hardwareDecoder) return false;
            // A leitura da textura também precisa funcionar.
            AVFrame* test = av_frame_alloc();
            const bool ok = test && av_hwframe_transfer_data(test, frame_, 0) >= 0;
            av_frame_free(&test);
            return ok;
        }
        return true;
    }
    void reset() noexcept {
        if (codec_) avcodec_flush_buffers(codec_);
        av_frame_unref(frame_);
        av_frame_unref(ahead_);
        draining_ = haveFrame_ = haveAhead_ = end_ = false;
        lastPts_ = 0;
    }
    i64 pts_of(const AVFrame& f) const noexcept {
        if (f.best_effort_timestamp != AV_NOPTS_VALUE) return to_us(f.best_effort_timestamp, in_.stream->time_base);
        return lastPts_ + static_cast<i64>(std::llround(1e6 / std::max(1.0, info_.fps)));
    }

    Status publish(i64 pts, i64 duration, FrameRef& out) noexcept {
        auto f = std::unique_ptr<PlaneFrame>(new (std::nothrow) PlaneFrame);
        AVFrame* planes = av_frame_alloc();
        if (!f || !planes) { av_frame_free(&planes); return {Errc::OutOfMemory, "FFmpeg: quadro"}; }
        f->storage = planes;
        const int depth = depth_of(*frame_);
        // YUVJ* é o nome antigo do mesmo arranjo com faixa completa (já lida em color_of).
        const AVPixelFormat want = depth > 8 ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;
        AVFrame* source = frame_;
        AVFrame* read = nullptr;
        if (frame_->format == AV_PIX_FMT_D3D11) {
            read = av_frame_alloc();
            if (!read || av_hwframe_transfer_data(read, frame_, 0) < 0) {
                av_frame_free(&read);
                return {Errc::DecodeFailed, "FFmpeg: leitura da textura do quadro"};
            }
            av_frame_copy_props(read, frame_);
            read->width = frame_->width;
            read->height = frame_->height;
            source = read;
        }
        const auto format = static_cast<AVPixelFormat>(source->format);
        const bool rgb = is_rgb(format);
        const VideoColorInfo color = color_of(*source, depth, rgb);
        bool ok = true;
        if (format == want) {
            av_frame_move_ref(planes, source);
        } else {
            planes->format = want;
            planes->width = source->width;
            planes->height = source->height;
            const AVPixelFormat layout = format == AV_PIX_FMT_YUVJ420P ? AV_PIX_FMT_YUV420P : format == AV_PIX_FMT_YUVJ422P ? AV_PIX_FMT_YUV422P
                : format == AV_PIX_FMT_YUVJ444P ? AV_PIX_FMT_YUV444P : format;
            scale_ = sws_getCachedContext(scale_, source->width, source->height, layout, source->width, source->height, want,
                                          SWS_BILINEAR | SWS_ACCURATE_RND, nullptr, nullptr, nullptr);
            ok = scale_ && av_frame_get_buffer(planes, 64) >= 0;
            if (ok) {
                // Mesma matriz e faixa dos dois lados: só muda o arranjo dos planos.
                const int* table = sws_getCoefficients(SWS_CS_ITU709);
                const int range = color.fullRange ? 1 : 0;
                sws_setColorspaceDetails(scale_, table, rgb ? 1 : range, table, range, 0, 1 << 16, 1 << 16);
                ok = sws_scale(scale_, source->data, source->linesize, 0, source->height, planes->data, planes->linesize) == source->height;
            }
        }
        av_frame_free(&read);
        if (!ok || planes->linesize[0] <= 0 || planes->linesize[1] <= 0) return {Errc::UnsupportedFormat, "FFmpeg: formato de pixel"};
        f->format = depth > 8 ? PixelFormat::P010 : PixelFormat::NV12;
        f->planeCount = 2;
        for (u32 i = 0; i < 2; ++i) { f->planes[i] = planes->data[i]; f->strides[i] = static_cast<u32>(planes->linesize[i]); }
        f->width = f->visibleWidth = static_cast<u32>(planes->width);
        f->height = f->visibleHeight = static_cast<u32>(planes->height);
        f->ptsUs = pts;
        f->durationUs = duration;
        f->rotation = info_.rotation;
        f->color = info_.color = color;
        out = FrameRef::adopt(f.release());
        return OkStatus;
    }

    Input in_;
    AVCodecContext* codec_ = nullptr;
    AVFrame* frame_ = nullptr;
    AVFrame* ahead_ = nullptr;
    SwsContext* scale_ = nullptr;
    VideoStreamInfo info_{};
    i64 lastPts_ = 0;
    bool started_ = false, draining_ = false, haveFrame_ = false, haveAhead_ = false, end_ = false;
};

class Audio final : public audio::AudioDecoderBackend {
public:
    ~Audio() override {
        av_frame_free(&frame_);
        avcodec_free_context(&codec_);
        swr_free(&convert_);
    }
    bool open(const char* path) noexcept {
        if (!in_.open(path, AVMEDIA_TYPE_AUDIO, kAudioFormats)) return false;
        const AVCodecParameters& p = *in_.stream->codecpar;
        const AVCodec* decoder = avcodec_find_decoder(p.codec_id);
        codec_ = decoder ? avcodec_alloc_context3(decoder) : nullptr;
        frame_ = av_frame_alloc();
        if (!codec_ || !frame_ || avcodec_parameters_to_context(codec_, &p) < 0) return false;
        codec_->pkt_timebase = in_.stream->time_base;
        if (avcodec_open2(codec_, decoder, nullptr) < 0) return false;
        // O primeiro trecho diz a taxa e os canais de verdade (HE-AAC dobra a taxa).
        in_.arm();
        bool eos = false;
        if (!in_.decode(codec_, frame_, draining_, eos) || eos) return false;
        if (frame_->sample_rate <= 0 || frame_->ch_layout.nb_channels <= 0 || frame_->ch_layout.nb_channels > 16) return false;
        info_.sampleRate = static_cast<u32>(frame_->sample_rate);
        info_.channels = static_cast<u32>(frame_->ch_layout.nb_channels);
        info_.durationUs = in_.duration_us();
        have_ = true;
        return true;
    }
    const audio::AudioStreamInfo& info() const noexcept override { return info_; }
    Status seek(i64 us) noexcept override {
        if (!in_.seek(us)) return {Errc::DecodeFailed, "FFmpeg: seek do audio"};
        avcodec_flush_buffers(codec_);
        av_frame_unref(frame_);
        have_ = draining_ = end_ = false;
        nextPts_ = std::max<i64>(0, us);
        return OkStatus;
    }
    Status read(std::vector<f32>& out, i64& pts, bool& eos) noexcept override {
        out.clear();
        in_.arm();
        if (!have_ && !end_ && !in_.decode(codec_, frame_, draining_, end_)) return {Errc::DecodeFailed, "FFmpeg: decode do audio"};
        if (end_) { eos = true; pts = nextPts_; return OkStatus; }
        have_ = false;
        eos = false;
        pts = frame_->best_effort_timestamp != AV_NOPTS_VALUE ? to_us(frame_->best_effort_timestamp, in_.stream->time_base) : nextPts_;
        // Taxa e canais ficam os do início mesmo que o arquivo troque no meio.
        AVChannelLayout layout{};
        av_channel_layout_default(&layout, static_cast<int>(info_.channels));
        const AVChannelLayout* target = frame_->ch_layout.nb_channels == static_cast<int>(info_.channels) ? &frame_->ch_layout : &layout;
        if (!convert_ || frame_->format != format_ || frame_->sample_rate != rate_ || frame_->ch_layout.nb_channels != channels_) {
            swr_free(&convert_);
            if (swr_alloc_set_opts2(&convert_, target, AV_SAMPLE_FMT_FLT, static_cast<int>(info_.sampleRate), &frame_->ch_layout,
                                    static_cast<AVSampleFormat>(frame_->format), frame_->sample_rate, 0, nullptr) < 0
                || swr_init(convert_) < 0) return {Errc::DecodeFailed, "FFmpeg: formato do audio"};
            format_ = frame_->format; rate_ = frame_->sample_rate; channels_ = frame_->ch_layout.nb_channels;
        }
        const int room = std::max(0, swr_get_out_samples(convert_, frame_->nb_samples));
        out.resize(static_cast<size_t>(room) * info_.channels);
        u8* dst = reinterpret_cast<u8*>(out.data());
        const int got = room ? swr_convert(convert_, &dst, room, const_cast<const u8**>(frame_->extended_data), frame_->nb_samples) : 0;
        av_frame_unref(frame_);
        if (got < 0) { out.clear(); return {Errc::DecodeFailed, "FFmpeg: conversao do audio"}; }
        out.resize(static_cast<size_t>(got) * info_.channels);
        nextPts_ = pts + av_rescale(got, 1'000'000, info_.sampleRate);
        return OkStatus;
    }

private:
    Input in_;
    AVCodecContext* codec_ = nullptr;
    AVFrame* frame_ = nullptr;
    SwrContext* convert_ = nullptr;
    audio::AudioStreamInfo info_{};
    int format_ = -1, rate_ = 0, channels_ = 0;
    i64 nextPts_ = 0;
    bool have_ = false, draining_ = false, end_ = false;
};
} // namespace

std::unique_ptr<VideoDecoderBackend> open_ffmpeg_video(const char* path, bool hardware, bool thumbnail) noexcept {
    auto v = std::unique_ptr<Video>(new (std::nothrow) Video);
    if (!v || !v->open(path, hardware, thumbnail)) return nullptr;
    AUREA_LOG_INFO("video: %s, %ux%u", v->info().decoderName, v->info().codedWidth, v->info().codedHeight);
    return v;
}
std::unique_ptr<audio::AudioDecoderBackend> open_ffmpeg_audio(const char* path) noexcept {
    auto a = std::unique_ptr<Audio>(new (std::nothrow) Audio);
    if (!a || !a->open(path)) return nullptr;
    return a;
}
bool container_first_pts(const char* path, bool video, i64& us) noexcept {
    Input in;
    if (!in.open(path, video ? AVMEDIA_TYPE_VIDEO : AVMEDIA_TYPE_AUDIO, kVideoFormats)) return false;
    // Só MP4/MOV tem lista de edição; nos outros o relógio é o mesmo do MF.
    if (!in.file->iformat || !std::strstr(in.file->iformat->name, "mp4")) return false;
    while (!in.expired() && av_read_frame(in.file, in.packet) >= 0) {
        const bool ours = in.packet->stream_index == in.index && in.packet->pts != AV_NOPTS_VALUE;
        if (ours) us = to_us(in.packet->pts, in.stream->time_base);
        av_packet_unref(in.packet);
        if (ours) return true;
    }
    return false;
}
} // namespace aurea::windows
