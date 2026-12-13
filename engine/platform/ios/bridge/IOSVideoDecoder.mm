// =============================================================================
//  Aurea / platform / ios / bridge / IOSVideoDecoder.mm
//
//  A mídia do iOS: VideoToolbox. Um arquivo, quatro responsabilidades, todas do
//  mesmo assunto (o que SÓ a plataforma sabe sobre mídia):
//
//   1. VideoToolboxFactory   → `aurea::VideoSourceFactory` (a interface que o
//                              núcleo já tem — ver media/MediaManager.hpp):
//                              `probe`, `open_video`, `open_audio`.
//   2. AVFoundationVideoDecoder → `aurea::VideoDecoderBackend`: AVAssetReader
//                              decodifica em ordem de apresentacao, para CVPixelBuffer com
//                              MetalCompatibility + IOSurface vazio, que é o que
//                              faz o buffer virar textura Metal SEM cópia.
//   3. AudioToolboxDecoder   → `aurea::audio::AudioDecoderBackend` (audio/Audio.
//                              hpp): PCM float intercalado no formato do arquivo.
//   4. fill_platform_info / ios_load_image / ios_default_font_path: os fatos do
//      aparelho e a decodificação de imagem que o motor não pode fazer sozinho.
//
//  No caminho BGRA/Metal o CVPixelBuffer com IOSurface é importado sem cópia
//  pela CPU. AVFoundation faz a conversão de cor. Miniaturas e o caminho P010
//  usam os planos; o fallback BGRA de miniaturas converte para RGBA na CPU.
// =============================================================================
#include "AureaBridge.h"
#if DEBUG
#import "AureaEngine.h"
#if defined(AUREA_GPU_METAL)
#include "MetalInternal.hpp"
#endif
#endif

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <ImageIO/ImageIO.h>
#import <VideoToolbox/VideoToolbox.h>
#include "aurea/text/Text.hpp"

#include "aurea/core/Log.hpp"
#include "aurea/media/MediaDuration.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/media/MediaManager.hpp"

#include <sys/sysctl.h>
#include <unistd.h>
#include <os/proc.h>
#include <TargetConditionals.h>
#if TARGET_OS_SIMULATOR
#include <mach/mach.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <vector>

using namespace aurea;

// Os acessores síncronos de AVAsset (`tracks`, `duration`) estão marcados como
// obsoletos desde o iOS 16 em favor dos `loadValuesAsynchronously…`. A sonda do
// motor é SÍNCRONA de propósito (é chamada fora do lock do modelo, na
// importação), então aqui se usa o caminho síncrono — e o aviso é silenciado
// neste arquivo, não no projeto inteiro.
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace aurea::ios {

u64 process_memory_headroom() noexcept {
    const u64 available = static_cast<u64>(os_proc_available_memory());
#if TARGET_OS_SIMULATOR
    // macOS-hosted simulator processes may have no iOS allocation limit. Only
    // there, a zero API result uses measured RAM/residency instead of disabling
    // all imports. This is a conservative simulated budget, not a jetsam limit.
    if (available == 0) {
        u64 total = 0;
        size_t length = sizeof(total);
        mach_task_basic_info_data_t usage{};
        mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
        if (sysctlbyname("hw.memsize", &total, &length, nullptr, 0) != 0
            || task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                         reinterpret_cast<task_info_t>(&usage), &count) != KERN_SUCCESS) return 0;
        const u64 budget = std::min<u64>(total / 8, 1ull << 30);
        return budget > usage.resident_size ? budget - usage.resident_size : 0;
    }
#endif
    return available;
}

namespace {

// =============================================================================
// Conversões de tempo
// =============================================================================
inline CMTime cm_time_us(i64 us) {
    return CMTimeMake(us, 1'000'000);
}

inline i64 us_of(CMTime t) {
    if (!CMTIME_IS_VALID(t)) return 0;
    return (i64)llround(CMTimeGetSeconds(t) * 1'000'000.0);
}

// Duração do VÍDEO: o fim da trilha de imagem, não o do arquivo. No iPhone o
// áudio costuma passar uns quadros do último quadro de imagem; com a duração
// do arquivo o clipe importado ficava mais longo que o vídeo e o último quadro
// segurava o intervalo extra inteiro — o quadro "preso" logo antes do corte,
// no preview e no export. É a mesma conta do Android (KEY_DURATION da trilha).
inline i64 video_track_end_us(AVAsset* asset, AVAssetTrack* track) {
    if (track) {
        const CMTimeRange range = track.timeRange;
        if (CMTIMERANGE_IS_VALID(range) && !CMTIMERANGE_IS_EMPTY(range)) {
            const CMTime end = CMTimeRangeGetEnd(range);
            if (CMTIME_IS_NUMERIC(end) && us_of(end) > 0) return us_of(end);
        }
    }
    return asset ? us_of(asset.duration) : 0;
}

// =============================================================================
// Cor: os metadados do arquivo → o vocabulário do motor (VideoTypes.hpp).
//
// Mesma regra do Android: a cor vem do ARQUIVO. Assumir BT.709 limitado desloca
// a cor de metade dos vídeos, e ninguém sabe dizer por quê.
// =============================================================================
VideoColorInfo color_from_format(CMFormatDescriptionRef fmt) {
    VideoColorInfo color;
    if (!fmt) return color;
    CFDictionaryRef ext = CMFormatDescriptionGetExtensions(fmt);
    if (!ext) return color;

    if (CFStringRef matrix = (CFStringRef)CFDictionaryGetValue(ext, kCMFormatDescriptionExtension_YCbCrMatrix)) {
        if (CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_601_4)) color.matrix = YCbCrMatrix::BT601;
        else if (CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2)) color.matrix = YCbCrMatrix::BT709;
        else if (CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_2020)) color.matrix = YCbCrMatrix::BT2020;
        color.fromStream = true;
    }
    if (CFStringRef prim = (CFStringRef)CFDictionaryGetValue(ext, kCMFormatDescriptionExtension_ColorPrimaries)) {
        if (CFEqual(prim, kCVImageBufferColorPrimaries_ITU_R_709_2)) color.primaries = ColorPrimaries::BT709;
        else if (CFEqual(prim, kCVImageBufferColorPrimaries_ITU_R_2020)) color.primaries = ColorPrimaries::BT2020;
        else if (CFEqual(prim, kCVImageBufferColorPrimaries_P3_D65)) color.primaries = ColorPrimaries::P3;
        else if (CFEqual(prim, kCVImageBufferColorPrimaries_SMPTE_C)) color.primaries = ColorPrimaries::BT601;
        color.fromStream = true;
    }
    if (CFStringRef tf = (CFStringRef)CFDictionaryGetValue(ext, kCMFormatDescriptionExtension_TransferFunction)) {
        if (CFEqual(tf, kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ)) color.transfer = TransferFunction::PQ;
        else if (CFEqual(tf, kCVImageBufferTransferFunction_ITU_R_2100_HLG)) color.transfer = TransferFunction::HLG;
        else if (CFEqual(tf, kCVImageBufferTransferFunction_sRGB)) color.transfer = TransferFunction::SRGB;
        else if (CFEqual(tf, kCVImageBufferTransferFunction_Linear)) color.transfer = TransferFunction::Linear;
        color.fromStream = true;
    }
    if (CFBooleanRef full = (CFBooleanRef)CFDictionaryGetValue(ext, kCMFormatDescriptionExtension_FullRangeVideo)) {
        color.fullRange = CFBooleanGetValue(full);
        color.fromStream = true;
    }
    // A PROFUNDIDADE nao sai daqui: o subtipo de midia (hvc1 pode ser 8 ou 10
    // bits) nao e conclusivo. Quem decide e o CVPixelBuffer decodificado, no
    // `next_frame` — o mesmo cuidado do Android, onde o formato real do buffer
    // e quem manda.
    return color;
}

/// Formatos de pixel que o decodificador pede ao VideoToolbox. Sempre com
/// IOSurface e compatível com Metal (é o que faz o buffer virar textura sem
/// cópia).
///
/// POR QUE **BGRA** E NÃO NV12 NO CONTEÚDO DE 8 BITS: o backend Metal amostra
/// `MTLPixelFormat420YpCbCr8BiPlanar*`, mas a conversão embutida no formato usa
/// SEMPRE a matriz BT.601 — um vídeo BT.709 (o padrão de celular) sairia com a
/// cor deslocada, e o motor trata metadado de cor como obrigatório
/// (VideoTypes.hpp). Pedindo BGRA, quem converte é o VideoToolbox, com a matriz
/// DO ARQUIVO, e o backend importa BGRA direto (`MetalResources.mm`): continua
/// zero-copy e a cor fica exata. O 10 bits continua em YCbCr biplanar — ali o
/// que importa é não JOGAR FORA a profundidade (o P010 que o motor espera).
NSDictionary* pixel_attributes(u32 width, u32 height, bool tenBit, bool fullRange) {
    OSType type = tenBit ? (fullRange ? kCVPixelFormatType_420YpCbCr10BiPlanarFullRange
                                     : kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange)
                         : kCVPixelFormatType_32BGRA;
    NSDictionary* attributes = @{
        (id)kCVPixelBufferPixelFormatTypeKey: @(type),
        (id)kCVPixelBufferWidthKey: @(width),
        (id)kCVPixelBufferHeightKey: @(height),
        // ESTAS DUAS LINHAS SÃO O ZERO-COPY: IOSurface (sem propriedades, o
        // layout que a GPU amostra) e compatibilidade com Metal. Sem elas o
        // VideoToolbox entrega memória que só a CPU lê, e o frame teria que ser
        // copiado plano a plano.
        (id)kCVPixelBufferMetalCompatibilityKey: @YES,
        (id)kCVPixelBufferIOSurfacePropertiesKey: @{},
    };
    return attributes;
}

/// `DecodedFrame` com um CVPixelBuffer dentro. A contagem de referências do
/// motor (FrameRef) é quem decide quando o buffer volta para o pool.
class IOSDecodedFrame final : public DecodedFrame {
public:
    ~IOSDecodedFrame() override {
        if (pixel && cpuLocked) CVPixelBufferUnlockBaseAddress(pixel, kCVPixelBufferLock_ReadOnly);
        if (pixel) CFRelease(pixel);
    }
    // Preserve the primary IOSurface path. Materialize CPU pixels only when
    // requested by a CPU decoder or when this buffer cannot be imported by
    // Metal. The frame owns both the lock and converted bytes until its last
    // FrameRef/GPU reference is released.
    [[nodiscard]] bool prepare_cpu_planes() noexcept override {
        std::lock_guard<std::mutex> lock(cpuMutex);
        if (planeCount && planes[0]) return true;
        if (!pixel || !width || !height) return false;
        const OSType type = CVPixelBufferGetPixelFormatType(pixel);
        const bool rgb = type == kCVPixelFormatType_32BGRA || type == kCVPixelFormatType_32RGBA;
        const bool tenBit = type == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
                         || type == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
        const bool nv12 = type == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
                       || type == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
        if (!rgb && !tenBit && !nv12) return false;
        if (CVPixelBufferLockBaseAddress(pixel, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return false;
        cpuLocked = true;
        auto reject = [&] {
            CVPixelBufferUnlockBaseAddress(pixel, kCVPixelBufferLock_ReadOnly);
            cpuLocked = false;
            return false;
        };
        const size_t count = CVPixelBufferGetPlaneCount(pixel);
        const u8* source[2]{};
        u32 pitch[2]{};
        if (rgb) {
            const size_t stride = CVPixelBufferGetBytesPerRow(pixel);
            source[0] = static_cast<const u8*>(CVPixelBufferGetBaseAddress(pixel));
            if (count || !source[0] || static_cast<u64>(width) * 4 > stride
                || stride > std::numeric_limits<u32>::max()) return reject();
            pitch[0] = static_cast<u32>(stride);
            if (type == kCVPixelFormatType_32BGRA) {
                const u64 row = static_cast<u64>(width) * 4;
                if (row > std::numeric_limits<u32>::max()
                    || row > std::numeric_limits<size_t>::max() / height) return reject();
                try { rgba.resize(static_cast<size_t>(row) * height); }
                catch (const std::bad_alloc&) { return reject(); }
                for (u32 y = 0; y < height; ++y) {
                    const u8* src = source[0] + static_cast<size_t>(y) * pitch[0];
                    u8* dst = rgba.data() + static_cast<size_t>(y) * row;
                    for (u32 x = 0; x < width; ++x) {
                        dst[x*4] = src[x*4+2]; dst[x*4+1] = src[x*4+1];
                        dst[x*4+2] = src[x*4]; dst[x*4+3] = src[x*4+3];
                    }
                }
                source[0] = rgba.data(); pitch[0] = static_cast<u32>(row);
            }
        } else {
            if (count != 2) return reject();
            for (u32 p = 0; p < 2; ++p) {
                const size_t planeWidth = CVPixelBufferGetWidthOfPlane(pixel, p);
                const size_t planeHeight = CVPixelBufferGetHeightOfPlane(pixel, p);
                const size_t stride = CVPixelBufferGetBytesPerRowOfPlane(pixel, p);
                const u64 neededWidth = p ? (static_cast<u64>(width) + 1) / 2 : width;
                const u64 neededHeight = p ? (static_cast<u64>(height) + 1) / 2 : height;
                const u64 row = neededWidth * (p ? 2u : 1u) * (tenBit ? 2u : 1u);
                source[p] = static_cast<const u8*>(CVPixelBufferGetBaseAddressOfPlane(pixel, p));
                if (!source[p] || planeWidth < neededWidth || planeHeight < neededHeight
                    || stride < row || stride > std::numeric_limits<u32>::max()) return reject();
                pitch[p] = static_cast<u32>(stride);
            }
        }
        // Publish a complete layout atomically with respect to other fallback
        // requests. Never let a partial conversion appear as a ready frame.
        planes[0] = source[0]; strides[0] = pitch[0];
        planes[1] = source[1]; strides[1] = pitch[1];
        planeCount = rgb ? 1u : 2u;
        return true;
    }
    CVPixelBufferRef pixel = nullptr;
    bool cpuLocked = false;
    std::vector<u8> rgba;
    std::mutex cpuMutex;
};

/// Identidade do CVPixelBuffer retido pelo frame e pela textura importada.
/// O cache Metal usa esse mesmo objeto; sua retenção impede reuso prematuro.
u64 buffer_identity(CVPixelBufferRef pixel) {
    return static_cast<u64>(reinterpret_cast<uintptr_t>(pixel));
}

/// 0.5.4 ("coloquei 3 vídeos e alguns não apareciam", iPhone): o motivo REAL da
/// recusa no log — domínio e código do AVFoundation e o erro de baixo (o
/// OSStatus do VideoToolbox). Com 3+ vídeos 4K abrindo junto com o proxy e a
/// miniatura, o reader falha com "decoder ocupado" (AVErrorDecoderTemporarily-
/// Unavailable, -11839; VT -12913) ou "serviços de mídia reiniciados" (-11819).
/// Os dois são passageiros: o motor tenta de novo (VideoSource) e troca o
/// decoder que não volta (MediaManager::set_persistent_retry).
void log_reader_error(const char* what, NSError* error) {
    if (!error) {
        AUREA_LOG_ERROR("videotoolbox: %s (sem NSError)", what);
        return;
    }
    NSError* under = [error.userInfo[NSUnderlyingErrorKey] isKindOfClass:[NSError class]]
        ? (NSError*)error.userInfo[NSUnderlyingErrorKey] : nil;
    AUREA_LOG_ERROR("videotoolbox: %s (%s %ld; por baixo %s %ld): %s", what,
                    error.domain.UTF8String ? error.domain.UTF8String : "?", static_cast<long>(error.code),
                    under && under.domain.UTF8String ? under.domain.UTF8String : "-",
                    under ? static_cast<long>(under.code) : 0L,
                    error.localizedDescription.UTF8String ? error.localizedDescription.UTF8String : "");
}

/// Erro passageiro do decoder do sistema (ocupado, sessões tomadas, serviços
/// de mídia reiniciados, memória): vale tentar de novo com um reader novo.
bool reader_error_transient(NSError* error) {
    if (!error) return true;
    if ([error.domain isEqualToString:AVFoundationErrorDomain]) {
        switch (error.code) {
            case AVErrorDecoderTemporarilyUnavailable:
            case AVErrorMediaServicesWereReset:
            case AVErrorOperationInterrupted:
            case AVErrorOutOfMemory:
                return true;
            default: break;
        }
    }
    NSError* under = [error.userInfo[NSUnderlyingErrorKey] isKindOfClass:[NSError class]]
        ? (NSError*)error.userInfo[NSUnderlyingErrorKey] : nil;
    // kVTVideoDecoderNotAvailableNowErr (-12913) e kVTVideoDecoderMalfunctionErr
    // (-12911): sessão de hardware recusada ou derrubada.
    return under && (under.code == -12913 || under.code == -12911);
}

} // namespace

// =============================================================================
// 2. O decodificador de vídeo.
// =============================================================================
class AVFoundationVideoDecoder final : public VideoDecoderBackend {
public:
    AVFoundationVideoDecoder(AVAsset* asset, AVAssetTrack* track, bool zeroCopy, bool cpuYuv = false) noexcept;
    ~AVFoundationVideoDecoder() override;

    [[nodiscard]] const VideoStreamInfo& info() const noexcept override { return info_; }
    [[nodiscard]] Status seek_to_keyframe(i64 targetUs) noexcept override;
    [[nodiscard]] Status next_frame(i64 deliverFromUs, FrameRef& out, i64& outPtsUs,
                                    bool& endOfStream) noexcept override;
    // Retained CVPixelBuffers are independent of the reader's next output.
    // Match the Android cache window; the shared byte budget bounds memory.
    [[nodiscard]] u32 max_live_frames() const noexcept override { return 12; }
    [[nodiscard]] i64 keyframe_interval_us() const noexcept override { return keyframeUs_; }
    void suspend() noexcept override;
    [[nodiscard]] Status resume() noexcept override;

private:
    bool start_reader(i64 fromUs) noexcept;
    bool build_timing_index() noexcept;
    void teardown() noexcept;
    [[nodiscard]] Status wrap_sample(CMSampleBufferRef sample, i64 nextPresentationUs,
                                    i64 deliverFromUs, FrameRef& out, i64& outPtsUs) noexcept;

    __strong AVAsset* asset_ = nil;
    __strong AVAssetTrack* track_ = nil;
    __strong AVAssetReader* reader_ = nil;
    __strong AVAssetReaderTrackOutput* output_ = nil;
    CMSampleBufferRef pendingSample_ = nullptr; // Owned lookahead when no timing index is available.

    VideoStreamInfo info_{};
    i64 keyframeUs_ = 2'000'000;
    i64 positionUs_ = 0;         ///< onde o decoder parou (para o resume)
    i64 seekTargetUs_ = -1;      ///< alvo do último seek (retoma aqui)
    bool zeroCopy_ = true;
    bool cpuYuv_ = false;
    bool suspended_ = false;
    bool tenBit_ = false;
    bool fullRange_ = false;
    struct PresentationTime { i64 us; CMTime exact; };
    std::vector<PresentationTime> presentationTimes_;
    bool timingIndexed_ = false;
    bool timingIndexLimited_ = false;
    /// 1.0.6: o índice passou do prazo uma vez; este decoder segue sem ele (o seek
    /// usa o recuo de 1 s do start_reader) em vez de reler o arquivo a cada seek.
    bool timingIndexGaveUp_ = false;
};

AVFoundationVideoDecoder::AVFoundationVideoDecoder(AVAsset* asset, AVAssetTrack* track,
                                                  bool zeroCopy, bool cpuYuv) noexcept
    : asset_(asset), track_(track), zeroCopy_(zeroCopy), cpuYuv_(cpuYuv) {
    @autoreleasepool {
        const CGSize size = track_.naturalSize;
        info_.codedWidth = (u32)llround(size.width);
        info_.codedHeight = (u32)llround(size.height);
        info_.fps = track_.nominalFrameRate > 0.0f ? (f64)track_.nominalFrameRate : 30.0;
        info_.durationUs = video_track_end_us(asset_, track_);
        // Rotação: o container diz (o vídeo de celular é gravado deitado).
        const CGAffineTransform t = track_.preferredTransform;
        if (t.a == 0.0 && t.b == 1.0) info_.rotation = 90;
        else if (t.a == -1.0 && t.b == 0.0) info_.rotation = 180;
        else if (t.a == 0.0 && t.b == -1.0) info_.rotation = 270;
        // O track de vídeo de um HEVC Main10 tem 10 bits; o subtipo do formato
        // confirma. A profundidade real ainda é corrigida pelo CVPixelBuffer.
        NSArray* formats = track_.formatDescriptions;
        if (formats.count > 0) {
            CMFormatDescriptionRef fmt = (__bridge CMFormatDescriptionRef)formats.firstObject;
            info_.color = color_from_format(fmt);
            const FourCharCode sub = CMFormatDescriptionGetMediaSubType(fmt);
            const bool hevc = (sub == 'hvc1' || sub == 'hev1');
            std::snprintf(info_.codec, sizeof(info_.codec), "%s", hevc ? "video/hevc" : "video/avc");
            const CFDictionaryRef ext = CMFormatDescriptionGetExtensions(fmt);
            if (ext) {
                const CFBooleanRef full = (CFBooleanRef)CFDictionaryGetValue(
                    ext, kCMFormatDescriptionExtension_FullRangeVideo);
                fullRange_ = full ? CFBooleanGetValue(full) : false;
            }
            // 10 bits: o que vale é a CURVA. PQ e HLG (o HDR do celular) são
            // 10 bits na prática, e são o caso em que pedir BGRA jogaria fora a
            // profundidade. Um SDR de 10 bits cai em BGRA — perde precisão e
            // não perde cor, e é o compromisso documentado aqui.
            tenBit_ = info_.color.transfer == TransferFunction::PQ
                   || info_.color.transfer == TransferFunction::HLG;
        }
        std::snprintf(info_.decoderName, sizeof(info_.decoderName), "%s",
                      zeroCopy ? "AVFoundation (IOSurface)" : "AVFoundation (planos)");
        // AVAssetReader selects the platform decoder; it does not expose whether
        // that instance uses hardware. Do not claim hardware merely from the API.
        info_.hardwareDecoder = false;
        info_.preciseFrameTiming = true;
    }
}

AVFoundationVideoDecoder::~AVFoundationVideoDecoder() { teardown(); }

void AVFoundationVideoDecoder::teardown() noexcept {
    if (pendingSample_) {
        CFRelease(pendingSample_);
        pendingSample_ = nullptr;
    }
    if (reader_.status == AVAssetReaderStatusReading) [reader_ cancelReading];
    output_ = nil;
    reader_ = nil;
}

bool AVFoundationVideoDecoder::build_timing_index() noexcept {
    if (timingIndexed_) return true;
    if (timingIndexGaveUp_) return false;
    timingIndexLimited_ = false;
    // A complete VFR/B-frame index must not grow outside every memory budget.
    // Limit each decoder to 16 MiB and at most 1/16 of current process headroom.
    const size_t available = static_cast<size_t>(process_memory_headroom());
    const size_t indexBytes = std::min<size_t>(16u << 20, available / 16);
    const size_t capacityLimit = indexBytes / sizeof(PresentationTime);
    if (!capacityLimit) { timingIndexLimited_ = true; return false; }
    // Sample references read container timing without copying/decoding video.
    // Build lazily on the decode worker: initial playback at zero needs no index.
    AVAssetReader* indexReader = [[AVAssetReader alloc] initWithAsset:asset_ error:nullptr];
    AVAssetReaderSampleReferenceOutput* references = [[AVAssetReaderSampleReferenceOutput alloc] initWithTrack:track_];
    if (!indexReader || ![indexReader canAddOutput:references]) return false;
    [indexReader addOutput:references];
    if (![indexReader startReading]) return false;
    std::vector<PresentationTime> times;
    // 1.0.6: prazo de 400 ms. Num vídeo longo ler todas as referências levava
    // segundos de CPU, sem como parar: o VideoSource::stop() (e com ele o
    // MediaManager::close_all() do abrir projeto, na main) esperava o fim —
    // HANG de 3–7 s e morte pelo watchdog (sinal 9) no MetricKit de 2223/2224.
    const auto indexStarted = std::chrono::steady_clock::now();
    size_t scanned = 0;
    while (CMSampleBufferRef sample = [references copyNextSampleBuffer]) {
        const CMTime time = CMSampleBufferGetPresentationTimeStamp(sample);
        if (CMTIME_IS_NUMERIC(time)) {
            if (times.size() >= capacityLimit) {
                CFRelease(sample);
                [indexReader cancelReading];
                timingIndexLimited_ = true;
                AUREA_LOG_WARN("videotoolbox: indice de tempo excede o limite de %zu bytes", indexBytes);
                return false;
            }
            try {
                if (times.size() == times.capacity()) {
                    const size_t next = std::min(capacityLimit, std::max<size_t>(4096, times.capacity() * 2));
                    times.reserve(next);
                }
                times.push_back({us_of(time), time});
            } catch (const std::bad_alloc&) {
                CFRelease(sample);
                [indexReader cancelReading];
                timingIndexLimited_ = true;
                AUREA_LOG_WARN("videotoolbox: sem memoria para o indice de tempo");
                return false;
            }
        }
        CFRelease(sample);
        if ((++scanned & 255u) == 0u &&
            std::chrono::steady_clock::now() - indexStarted > std::chrono::milliseconds(400)) {
            [indexReader cancelReading];
            timingIndexGaveUp_ = true;
            AUREA_LOG_WARN("videotoolbox: indice de tempo passou de 400 ms (%zu amostras); seek com recuo de 1 s", scanned);
            return false;
        }
    }
    if (indexReader.status != AVAssetReaderStatusCompleted || times.empty()) return false;
    std::sort(times.begin(), times.end(), [](const auto& a, const auto& b) { return CMTimeCompare(a.exact, b.exact) < 0; });
    times.erase(std::unique(times.begin(), times.end(), [](const auto& a, const auto& b) { return CMTimeCompare(a.exact, b.exact) == 0; }), times.end());
    presentationTimes_ = std::move(times);
    timingIndexed_ = true;
    return true;
}

bool AVFoundationVideoDecoder::start_reader(i64 fromUs) noexcept {
    @autoreleasepool {
        teardown();
        const i64 start = fromUs > 0 ? fromUs : 0;
        NSError* error = nil;
        AVAssetReader* reader = [[AVAssetReader alloc] initWithAsset:asset_ error:&error];
        if (!reader) {
            log_reader_error("reader recusado", error);
            return false;
        }
        // Non-nil settings ask AVFoundation to decode and reorder B-frames.
        // The previous compressed path returned decode-order PTS and overwrote
        // delayed VideoToolbox callbacks in a single slot.
        NSDictionary* outputSettings = pixel_attributes(info_.codedWidth, info_.codedHeight, tenBit_, fullRange_);
        if (cpuYuv_ && !tenBit_) {
            NSMutableDictionary* yuv = [outputSettings mutableCopy];
            yuv[(id)kCVPixelBufferPixelFormatTypeKey] = @(fullRange_ ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
            outputSettings = yuv;
        }
        AVAssetReaderTrackOutput* output =
            [[AVAssetReaderTrackOutput alloc] initWithTrack:track_ outputSettings:outputSettings];
        if (!output) return false;
        output.alwaysCopiesSampleData = NO;
        if (![reader canAddOutput:output]) {
            AUREA_LOG_ERROR("videotoolbox: reader nao aceitou a trilha de video");
            return false;
        }
        [reader addOutput:output];
        // Seek to the sample that actually covers the requested time. Subtracting
        // one nominal frame misses long VFR samples that began much earlier.
        i64 begin = 0;
        CMTime exactBegin = kCMTimeZero;
        if (start > 0 && build_timing_index()) {
            const auto after = std::upper_bound(presentationTimes_.begin(), presentationTimes_.end(), start,
                [](i64 us, const PresentationTime& sample) { return us < sample.us; });
            if (after != presentationTimes_.begin()) {
                begin = (after - 1)->us;
                exactBegin = (after - 1)->exact;
            }
        } else if (start > 0) {
            // 0.5.4: sem o índice de tempo (folga de memória do processo curta
            // com 3+ vídeos 4K abertos, ou o leitor do índice recusado), o seek
            // falhava e a camada ficava sem quadro em qualquer instante depois
            // do 0. Agora o reader começa 1 s antes do alvo: cobre a amostra
            // longa de um VFR e os quadros antes do alvo saem descartados
            // (wrap_sample com deliverFromUs) — mais decode, nunca camada vazia.
            begin = std::max<i64>(0, start - 1'000'000);
            exactBegin = cm_time_us(begin);
            AUREA_LOG_WARN("videotoolbox: sem indice de tempo; reader a partir de %lld us (alvo %lld us)",
                           static_cast<long long>(begin), static_cast<long long>(start));
        }
        // Rounding a rational PTS to microseconds can move the range start
        // beyond the requested sample (e.g. 2/3s -> 666667us), excluding it.
        reader.timeRange = CMTimeRangeMake(exactBegin, kCMTimePositiveInfinity);
        if (![reader startReading]) {
            log_reader_error(reader_error_transient(reader.error) ? "reader nao comecou (decoder ocupado; tenta de novo)"
                                                                  : "reader nao comecou", reader.error);
            return false;
        }
        reader_ = reader;
        output_ = output;
        positionUs_ = begin;
        return true;
    }
}

Status AVFoundationVideoDecoder::seek_to_keyframe(i64 targetUs) noexcept {
    @autoreleasepool {
        seekTargetUs_ = targetUs;
        // A new reader invalidates decoder history and pending output atomically.
        // Frames already retained by Metal keep their CVPixelBuffer ownership.
        if (!start_reader(targetUs)) return timingIndexLimited_
            ? Status{Errc::OutOfMemory, "indice de tempo do video excede o limite de memoria"}
            : Status{Errc::DecodeFailed, "nao foi possivel posicionar"};
        suspended_ = false;
        return OkStatus;
    }
}

Status AVFoundationVideoDecoder::wrap_sample(CMSampleBufferRef sample, i64 nextPresentationUs,
                                            i64 deliverFromUs, FrameRef& out, i64& outPtsUs) noexcept {
    const CMTime pts = CMSampleBufferGetPresentationTimeStamp(sample);
    if (!CMTIME_IS_NUMERIC(pts)) return Status{Errc::DecodeFailed, "timestamp de video invalido"};
    outPtsUs = us_of(pts);
    const CMTime sampleDuration = CMSampleBufferGetDuration(sample);
    i64 durationUs = CMTIME_IS_NUMERIC(sampleDuration) && us_of(sampleDuration) > 0
        ? us_of(sampleDuration) : static_cast<i64>(std::llround(1e6 / info_.fps));
    if (timingIndexed_) {
        const auto next = std::upper_bound(presentationTimes_.begin(), presentationTimes_.end(), outPtsUs,
            [](i64 us, const PresentationTime& sample) { return us < sample.us; });
        nextPresentationUs = next != presentationTimes_.end() ? next->us : info_.durationUs;
    }
    // Use the two presentation endpoints in the same rounded timebase. On
    // phone recordings, sample duration can be nominal or round differently,
    // leaving a hole precisely where the export requests an exact frame.
    durationUs = media::presentation_duration_us(outPtsUs, nextPresentationUs, durationUs);
    if (outPtsUs < deliverFromUs && deliverFromUs - outPtsUs >= durationUs) return OkStatus;
    CVPixelBufferRef pixel = CMSampleBufferGetImageBuffer(sample);
    if (!pixel) return Status{Errc::DecodeFailed, "amostra decodificada sem imagem"};

    auto* frame = new (std::nothrow) IOSDecodedFrame();
    if (!frame) {
        return Status{Errc::OutOfMemory, "sem memoria para o quadro"};
    }
    frame->pixel = (CVPixelBufferRef)CFRetain(pixel); // outlives the sample and reader
    frame->ptsUs = outPtsUs;
    frame->durationUs = durationUs;
    frame->width = (u32)CVPixelBufferGetWidth(pixel);
    frame->height = (u32)CVPixelBufferGetHeight(pixel);
    frame->cropLeft = 0;
    frame->cropTop = 0;
    frame->visibleWidth = frame->width;
    frame->visibleHeight = frame->height;
    frame->rotation = info_.rotation;
    // O formato REAL do buffer manda (o VideoToolbox pode entregar diferente do
    // pedido quando o stream é de outro perfil).
    const OSType type = CVPixelBufferGetPixelFormatType(pixel);
    const bool tenBit = (type == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
                         || type == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange);
    switch (type) {
        case kCVPixelFormatType_32BGRA:                  frame->format = PixelFormat::RGBA8; break;
        case kCVPixelFormatType_32RGBA:                  frame->format = PixelFormat::RGBA8; break;
        case kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange:
        case kCVPixelFormatType_420YpCbCr10BiPlanarFullRange:
            frame->format = PixelFormat::P010; break;
        case kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange:
        case kCVPixelFormatType_420YpCbCr8BiPlanarFullRange:
            frame->format = PixelFormat::NV12; break;
        default:
            AUREA_LOG_WARN("videotoolbox: formato de pixels inesperado 0x%08x", static_cast<unsigned>(type));
            delete frame;
            return Status{Errc::UnsupportedFormat, "formato de pixels decodificado nao suportado"};
    }
    frame->color = info_.color;
    // Faixa: o metadado do ARQUIVO vale para YCbCr; um buffer RGB já é de faixa
    // completa por definição.
    const bool rgbBuffer = (type == kCVPixelFormatType_32BGRA || type == kCVPixelFormatType_32RGBA);
    frame->color.fullRange = rgbBuffer
        || type == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange
        || type == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
    frame->color.bitDepth = tenBit ? 10 : 8;
    // ZERO-COPY: o ponteiro do buffer vai para o backend importar como textura.
    // Quando o backend não importa CVPixelBuffer, o frame sai sem ele e o
    // renderer cai no caminho de planos (a CPU lê os planos do mesmo buffer).
    frame->hardwareBuffer = zeroCopy_ && rgbBuffer ? (void*)frame->pixel : nullptr;
    if (!frame->hardwareBuffer && !frame->prepare_cpu_planes()) {
        delete frame;
        return Status{Errc::DecodeFailed, "planos de pixels decodificados invalidos"};
    }
    frame->bufferId = buffer_identity(pixel);
    // `adopt` TOMA a referencia inicial do frame recem-criado (refs_ = 1):
    // somar outra aqui vazaria o quadro.
    out = FrameRef::adopt(frame);
    return OkStatus;
}

Status AVFoundationVideoDecoder::next_frame(i64 deliverFromUs, FrameRef& out, i64& outPtsUs,
                                       bool& endOfStream) noexcept {
    @autoreleasepool {
        endOfStream = false;
        out.reset();
        outPtsUs = positionUs_;
        if (suspended_) return Status{Errc::InvalidState, "decoder suspenso"};
        if (!reader_ && !start_reader(seekTargetUs_ > 0 ? seekTargetUs_ : 0)) {
            return Status{Errc::DecodeFailed, "nao foi possivel abrir o decode"};
        }
        // O reader pode estar "failed" (arquivo truncado no meio): a fonte
        // recebe o fim e mostra o último quadro bom.
        // 0.5.4: também falha quando o sistema recusa ou derruba o decoder (3+
        // vídeos 4K abrindo junto com o proxy e a miniatura). Sai o reader: a
        // próxima tentativa (VideoSource, com espera) monta outro do zero.
        if (reader_.status == AVAssetReaderStatusFailed) {
            const bool transient = reader_error_transient(reader_.error);
            log_reader_error(transient ? "reader falhou (decoder ocupado/derrubado; tenta de novo)" : "reader falhou",
                             reader_.error);
            teardown();
            endOfStream = true;
            return Status{transient ? Errc::Busy : Errc::DecodeFailed, transient ? "decoder de video ocupado" : "leitura do arquivo falhou"};
        }
        CMSampleBufferRef sample = pendingSample_;
        pendingSample_ = nullptr;
        if (!sample) sample = [output_ copyNextSampleBuffer];
        if (!sample) {
            if (reader_.status == AVAssetReaderStatusCompleted) {
                endOfStream = true;
                return OkStatus;
            }
            if (reader_.status == AVAssetReaderStatusCancelled || reader_.status == AVAssetReaderStatusFailed) {
                const bool transient = reader_.status == AVAssetReaderStatusFailed && reader_error_transient(reader_.error);
                if (reader_.status == AVAssetReaderStatusFailed)
                    log_reader_error(transient ? "reader parou (decoder ocupado/derrubado; tenta de novo)" : "reader parou",
                                     reader_.error);
                teardown();
                endOfStream = true;
                return Status{transient ? Errc::Busy : Errc::DecodeFailed, transient ? "decoder de video ocupado" : "leitura do arquivo terminou mal"};
            }
            return Status{Errc::DecodeFailed, "reader sem amostra antes do fim"};
        }
        i64 nextPresentationUs = std::numeric_limits<i64>::min();
        const CMTime currentPts = CMSampleBufferGetPresentationTimeStamp(sample);
        if (!timingIndexed_ && CMTIME_IS_NUMERIC(currentPts)) {
            // Long or fragmented assets can exceed the timing-index deadline.
            // AVAssetReader's decoded output is in presentation order. Keep
            // just the next sample so this path still has exact VFR intervals.
            const i64 currentUs = us_of(currentPts);
            for (u32 skipped = 0; ; ++skipped) {
                pendingSample_ = [output_ copyNextSampleBuffer];
                if (!pendingSample_) {
                    if (reader_.status == AVAssetReaderStatusCompleted) nextPresentationUs = info_.durationUs;
                    break;
                }
                const CMTime nextPts = CMSampleBufferGetPresentationTimeStamp(pendingSample_);
                const i64 nextUs = CMTIME_IS_NUMERIC(nextPts) ? us_of(nextPts) : std::numeric_limits<i64>::min();
                if (nextUs > currentUs) {
                    nextPresentationUs = nextUs;
                    break;
                }
                CFRelease(pendingSample_);
                pendingSample_ = nullptr;
                if (skipped == 64) {
                    CFRelease(sample);
                    return Status{Errc::DecodeFailed, "PTS de video fora de ordem"};
                }
            }
        }
        const Status s = wrap_sample(sample, nextPresentationUs, deliverFromUs, out, outPtsUs);
        CFRelease(sample);
        positionUs_ = outPtsUs;
        return s;
    }
}

void AVFoundationVideoDecoder::suspend() noexcept {
    @autoreleasepool {
        // Segundo plano: devolver o decoder de hardware é obrigatório — o
        // sistema dá poucos (regra do VideoSource, §13 do spec da Fase 8).
        suspended_ = true;
        teardown();
        std::vector<PresentationTime>().swap(presentationTimes_);
        timingIndexed_ = false;
        timingIndexLimited_ = false;
    }
}

Status AVFoundationVideoDecoder::resume() noexcept {
    if (!suspended_) return OkStatus;
    suspended_ = false;
    const i64 target = positionUs_ > 0 ? positionUs_ : (seekTargetUs_ > 0 ? seekTargetUs_ : 0);
    return seek_to_keyframe(target);
}

// =============================================================================
// 3. O decodificador de áudio (PCM float no formato do arquivo).
// =============================================================================
class AVFoundationAudioDecoder final : public audio::AudioDecoderBackend {
public:
    explicit AVFoundationAudioDecoder(AVAsset* asset, AVAssetTrack* track) noexcept;
    ~AVFoundationAudioDecoder() override;

    [[nodiscard]] const audio::AudioStreamInfo& info() const noexcept override { return info_; }
    [[nodiscard]] Status seek(i64 us) noexcept override;
    [[nodiscard]] Status read(std::vector<f32>& out, i64& ptsUs, bool& eos) noexcept override;

private:
    bool start_reader(i64 fromUs) noexcept;

    __strong AVAsset* asset_ = nil;
    __strong AVAssetTrack* track_ = nil;
    __strong AVAssetReader* reader_ = nil;
    __strong AVAssetReaderTrackOutput* output_ = nil;
    audio::AudioStreamInfo info_{};
};

AVFoundationAudioDecoder::AVFoundationAudioDecoder(AVAsset* asset, AVAssetTrack* track) noexcept
    : asset_(asset), track_(track) {
    @autoreleasepool {
        NSArray* formats = track_.formatDescriptions;
        if (formats.count > 0) {
            const AudioStreamBasicDescription* asbd =
                CMAudioFormatDescriptionGetStreamBasicDescription(
                    (__bridge CMAudioFormatDescriptionRef)formats.firstObject);
            if (asbd) {
                info_.sampleRate = (u32)llround(asbd->mSampleRate);
                info_.channels = asbd->mChannelsPerFrame;
            }
        }
        if (info_.sampleRate == 0) info_.sampleRate = 48000;
        if (info_.channels == 0) info_.channels = 2;
        // 0.2.4 (C6): a duração da TRILHA de áudio; a do asset é a da trilha
        // mais longa (o vídeo) e superestimava o clipe de áudio.
        const i64 trackUs = CMTIME_IS_NUMERIC(track_.timeRange.duration) ? us_of(track_.timeRange.duration) : 0;
        info_.durationUs = trackUs > 0 ? trackUs : us_of(asset_.duration);
    }
}

AVFoundationAudioDecoder::~AVFoundationAudioDecoder() {
    output_ = nil;
    reader_ = nil;
}

bool AVFoundationAudioDecoder::start_reader(i64 fromUs) noexcept {
    @autoreleasepool {
        output_ = nil;
        reader_ = nil;
        NSError* error = nil;
        AVAssetReader* reader = [[AVAssetReader alloc] initWithAsset:asset_ error:&error];
        if (!reader) return false;
        // PCM float INTERCALADO nos canais do arquivo: é o contrato do
        // AudioDecoderBackend (audio/Audio.hpp) — a conversão para 48 kHz
        // estéreo é do núcleo, não da plataforma.
        NSDictionary* settings = @{
            AVFormatIDKey: @(kAudioFormatLinearPCM),
            AVLinearPCMBitDepthKey: @32,
            AVLinearPCMIsFloatKey: @YES,
            AVLinearPCMIsBigEndianKey: @NO,
            AVLinearPCMIsNonInterleaved: @NO,
            AVSampleRateKey: @(info_.sampleRate),
            AVNumberOfChannelsKey: @(info_.channels),
        };
        AVAssetReaderTrackOutput* output =
            [[AVAssetReaderTrackOutput alloc] initWithTrack:track_ outputSettings:settings];
        if (!output || ![reader canAddOutput:output]) return false;
        [reader addOutput:output];
        if (fromUs > 0) reader.timeRange = CMTimeRangeMake(cm_time_us(fromUs), kCMTimePositiveInfinity);
        if (![reader startReading]) return false;
        reader_ = reader;
        output_ = output;
        return true;
    }
}

Status AVFoundationAudioDecoder::seek(i64 us) noexcept {
    output_ = nil;
    reader_ = nil;
    return start_reader(us) ? OkStatus : Status{Errc::DecodeFailed, "nao foi possivel posicionar o audio"};
}

Status AVFoundationAudioDecoder::read(std::vector<f32>& out, i64& ptsUs, bool& eos) noexcept {
    @autoreleasepool {
        out.clear();
        ptsUs = 0;
        eos = false;
        if (!reader_ && !start_reader(0)) return Status{Errc::DecodeFailed, "audio nao abriu"};
        CMSampleBufferRef sample = [output_ copyNextSampleBuffer];
        if (!sample) {
            eos = true;
            return reader_.status == AVAssetReaderStatusFailed
                       ? Status{Errc::DecodeFailed, "leitura do audio falhou"}
                       : OkStatus;
        }
        ptsUs = us_of(CMSampleBufferGetPresentationTimeStamp(sample));
        CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
        const auto description = CMSampleBufferGetFormatDescription(sample);
        const auto* format = description ? CMAudioFormatDescriptionGetStreamBasicDescription(description) : nullptr;
        const CMItemCount frames = CMSampleBufferGetNumSamples(sample);
        if (!block || !format || frames < 0 || frames > 16 * 1024 * 1024
            || format->mFormatID != kAudioFormatLinearPCM || format->mBitsPerChannel != 32
            || !(format->mFormatFlags & kAudioFormatFlagIsFloat)
            || (format->mFormatFlags & (kAudioFormatFlagIsNonInterleaved | kAudioFormatFlagIsBigEndian))
            || format->mChannelsPerFrame != info_.channels) {
            CFRelease(sample);
            return Status{Errc::DecodeFailed, "formato PCM de audio inesperado"};
        }
        const usize samples = static_cast<usize>(frames) * info_.channels;
        const usize bytes = samples * sizeof(f32);
        if (samples > 16 * 1024 * 1024 || CMBlockBufferGetDataLength(block) < bytes) {
            CFRelease(sample);
            return Status{Errc::DecodeFailed, "tamanho PCM de audio invalido"};
        }
        out.resize(samples);
        // A CMBlockBuffer may consist of several non-contiguous memory blocks.
        // GetDataPointer's total length does not make the first block contiguous.
        if (CMBlockBufferCopyDataBytes(block, 0, bytes, out.data()) != kCMBlockBufferNoErr) {
            out.clear();
            CFRelease(sample);
            return Status{Errc::DecodeFailed, "bloco PCM de audio incompleto"};
        }
        CFRelease(sample);
        return OkStatus;
    }
}

// =============================================================================
// 1. A fábrica: probe + abertura.
// =============================================================================
class VideoToolboxFactory final : public VideoSourceFactory, public MediaFactoryControl {
public:
    VideoToolboxFactory() = default;

    void set_zero_copy(bool enabled) noexcept override { zeroCopy_.store(enabled); }
    [[nodiscard]] bool zero_copy() const noexcept { return zeroCopy_.load(); }

    [[nodiscard]] bool probe(const char* sourcePath, MediaProbe& out) override {
        @autoreleasepool {
            if (!sourcePath || !*sourcePath) return false;
            NSString* path = [NSString stringWithUTF8String:sourcePath];   // UTF-8 inválido: nil (fileURLWithPath:nil lança)
            if (!path) return {};
            NSURL* url = [NSURL fileURLWithPath:path];
            if (!url) return false;
            AVURLAsset* asset = [AVURLAsset URLAssetWithURL:url options:nil];
            if (!asset) return false;
            NSArray<AVAssetTrack*>* video = [asset tracksWithMediaType:AVMediaTypeVideo];
            NSArray<AVAssetTrack*>* audio = [asset tracksWithMediaType:AVMediaTypeAudio];
            if (video.count == 0 && audio.count == 0) return false;
            // Bitrate médio do arquivo para a política do proxy de edição.
            id bytes = nil;
            if ([url getResourceValue:&bytes forKey:NSURLFileSizeKey error:nil] && [bytes isKindOfClass:[NSNumber class]])
                out.fileBytes = [(NSNumber*)bytes unsignedLongLongValue];

            if (video.count > 0) {
                AVAssetTrack* track = video.firstObject;
                const CGSize size = track.naturalSize;
                out.video.codedWidth = (u32)llround(size.width);
                out.video.codedHeight = (u32)llround(size.height);
                out.video.fps = track.nominalFrameRate > 0.0f ? (f64)track.nominalFrameRate : 30.0;
                out.video.durationUs = video_track_end_us(asset, track);
                const CGAffineTransform t = track.preferredTransform;
                if (t.a == 0.0 && t.b == 1.0) out.video.rotation = 90;
                else if (t.a == -1.0 && t.b == 0.0) out.video.rotation = 180;
                else if (t.a == 0.0 && t.b == -1.0) out.video.rotation = 270;
                NSArray* formats = track.formatDescriptions;
                if (formats.count > 0) {
                    CMFormatDescriptionRef fmt = (__bridge CMFormatDescriptionRef)formats.firstObject;
                    out.video.color = color_from_format(fmt);
                    const FourCharCode sub = CMFormatDescriptionGetMediaSubType(fmt);
                    std::snprintf(out.video.codec, sizeof(out.video.codec), "%s",
                                  (sub == 'hvc1' || sub == 'hev1') ? "video/hevc" : "video/avc");
                } else {
                    std::snprintf(out.video.codec, sizeof(out.video.codec), "%s", "video/avc");
                }
                std::snprintf(out.video.decoderName, sizeof(out.video.decoderName), "%s", "VideoToolbox");
                out.video.hardwareDecoder = true;
                out.hasVideo = true;
            }
            if (audio.count > 0) {
                AVAssetTrack* track = audio.firstObject;
                NSArray* formats = track.formatDescriptions;
                if (formats.count > 0) {
                    const AudioStreamBasicDescription* asbd =
                        CMAudioFormatDescriptionGetStreamBasicDescription(
                            (__bridge CMAudioFormatDescriptionRef)formats.firstObject);
                    if (asbd) {
                        out.audioSampleRate = (u32)llround(asbd->mSampleRate);
                        out.audioChannels = asbd->mChannelsPerFrame;
                    }
                }
                const i64 trackUs = CMTIME_IS_NUMERIC(track.timeRange.duration) ? us_of(track.timeRange.duration) : 0;
                out.audioDurationUs = trackUs > 0 ? trackUs : us_of(asset.duration);   // 0.2.4 (C6)
                out.hasAudio = out.audioSampleRate > 0;
            }
            return out.hasVideo || out.hasAudio;
        }
    }

    [[nodiscard]] std::unique_ptr<VideoDecoderBackend> open_video(const Asset& asset,
                                                                 MediaPriority priority) override {
        @autoreleasepool {
            if (asset.sourcePath.empty()) return nullptr;
            // Caminho com UTF-8 inválido: nil, e fileURLWithPath:nil lança (na
            // thread do open, o app fechava). Mesma guarda do ios_load_image.
            NSString* path = [NSString stringWithUTF8String:asset.sourcePath.c_str()];
            if (!path) return nullptr;
            NSURL* url = [NSURL fileURLWithPath:path];
            if (!url) return nullptr;
            AVURLAsset* av = [AVURLAsset URLAssetWithURL:url options:nil];
            NSArray<AVAssetTrack*>* tracks = [av tracksWithMediaType:AVMediaTypeVideo];
            if (tracks.count == 0) return nullptr;
            return std::unique_ptr<VideoDecoderBackend>(
                new (std::nothrow) AVFoundationVideoDecoder(av, tracks.firstObject,
                    // Export compatível (o decoder travou antes): planos na CPU, sem IOSurface.
                    priority != MediaPriority::Thumbnail && priority != MediaPriority::ExportSoftwareDecode && zeroCopy_.load(),
                    priority == MediaPriority::Thumbnail));
        }
    }

    [[nodiscard]] std::unique_ptr<audio::AudioDecoderBackend> open_audio(const char* sourcePath) override {
        @autoreleasepool {
            if (!sourcePath || !*sourcePath) return nullptr;
            NSString* path = [NSString stringWithUTF8String:sourcePath];   // UTF-8 inválido: nil (fileURLWithPath:nil lança)
            if (!path) return {};
            NSURL* url = [NSURL fileURLWithPath:path];
            if (!url) return nullptr;
            AVURLAsset* av = [AVURLAsset URLAssetWithURL:url options:nil];
            NSArray<AVAssetTrack*>* tracks = [av tracksWithMediaType:AVMediaTypeAudio];
            if (tracks.count == 0) return nullptr;
            return std::unique_ptr<audio::AudioDecoderBackend>(
                new (std::nothrow) AVFoundationAudioDecoder(av, tracks.firstObject));
        }
    }

private:
    std::atomic<bool> zeroCopy_{true};
};

// =============================================================================
// Decoder verification keeps platform media reads independent of export.
// =============================================================================
} // namespace aurea::ios

#if DEBUG
#if defined(AUREA_GPU_METAL)
// Actual CAMetalLayer acquisitions and Metal command buffers, independent of
// the engine's frame-graph mocks. This is a native layer/fence/pixel contract;
// simulator execution does not assert physical-iPhone display performance.
static NSString* VerifyMetalPresentationLease(aurea::mtl::Backend& gpu, aurea::u32& checks,
                                            aurea::u32& leaseChecks, aurea::u32& pixelChecks) {
    using namespace aurea;
    CAMetalLayer* layer = [CAMetalLayer layer];
    layer.bounds = CGRectMake(0, 0, 64, 32);
    layer.contentsScale = 1;
    SurfaceDesc surface;
    surface.nativeWindow = (__bridge void*)layer;
    surface.width = 64; surface.height = 32;
    if (!gpu.can_lease_presentable_frame() || !gpu.attach_surface(surface).ok())
        return @"Metal presentation lease could not attach its native test layer";
    struct Cleanup {
        mtl::Backend& gpu;
        BufferHandle pixels{};
        ~Cleanup() {
            gpu.end_presentable_frame_lease();
            if (gpu.impl().current) (void)gpu.discard_frame();
            if (pixels.valid()) gpu.destroy_buffer(pixels);
            gpu.wait_idle();
            gpu.detach_surface();
        }
    } cleanup{gpu};
    BufferDesc readback;
    readback.bytes = 64 * 32 * 4;
    readback.usage = BufferUsage::TransferDst;
    readback.access = MemoryAccess::Readback;
    auto pixels = gpu.create_buffer(readback);
    if (!pixels.ok()) return @"Metal presentation lease readback allocation failed";
    cleanup.pixels = *pixels;
    auto check = [&] { ++checks; ++leaseChecks; };
    auto pixelsMatch = [&](u8 blue, u8 green, u8 red) {
        void* mapped = nullptr;
        if (!gpu.map_buffer(*pixels, mapped).ok() || !mapped) return false;
        const u8* bytes = static_cast<const u8*>(mapped);
        bool matches = true;
        for (usize offset = 0; offset < readback.bytes; offset += 4)
            matches &= bytes[offset] == blue && bytes[offset + 1] == green
                && bytes[offset + 2] == red && bytes[offset + 3] == 255;
        gpu.unmap_buffer(*pixels);
        if (matches) { check(); ++pixelChecks; }
        return matches;
    };
    auto clearAndRead = [&](FrameBegin& frame) {
        RenderPassBegin pass;
        pass.color = frame.backbuffer;
        pass.clear[0] = 1; pass.clear[1] = 0; pass.clear[2] = 0; pass.clear[3] = 1;
        frame.commands->begin_render_pass(pass);
        frame.commands->end_render_pass();
        frame.commands->barrier(frame.backbuffer, ResourceState::TransferSrc);
        frame.commands->copy_texture_to_buffer(frame.backbuffer, *pixels);
    };
    // Success, cancellation before/inside the final frame, resize before/inside
    // final recording, and detach. Every attempt acquires exactly one drawable;
    // only a complete, uncancelled, same-generation frame may present it.
    enum class Case { Complete, CancelPending, CancelFinal, ResizePending, ResizeFinal, DetachPending };
    for (Case scenario : {Case::Complete, Case::CancelPending, Case::CancelFinal,
                          Case::ResizePending, Case::ResizeFinal, Case::DetachPending}) {
        if (!gpu.resize_surface(64, 32).ok()) return @"Metal lease test layer resize failed";
        const u64 acquisitions = gpu.impl().drawableAcquisitions;
        const u64 presentations = gpu.impl().drawablePresentations;
        FrameBegin initial;
        if (!gpu.begin_frame(initial).ok() || !initial.commands || !initial.backbuffer.valid()
            || initial.backbufferWidth != 64 || initial.backbufferHeight != 32)
            return @"Metal lease did not acquire the real native drawable";
        if (!gpu.begin_presentable_frame_lease().ok()
            || gpu.begin_presentable_frame_lease().code() != Errc::Busy)
            return @"Metal lease did not reject a nested reservation";
        FrameBegin blocked;
        if (gpu.begin_frame(blocked).code() != Errc::Busy)
            return @"Metal lease allowed a second native drawable acquisition";
        check();
        RenderPassBegin initialPass;
        initialPass.color = initial.backbuffer;
        initialPass.clear[0] = 0; initialPass.clear[1] = 0; initialPass.clear[2] = 1; initialPass.clear[3] = 1;
        initial.commands->begin_render_pass(initialPass);
        initial.commands->end_render_pass();
        if (!gpu.discard_frame().ok()) return @"Metal leased initial submission did not discard";
        u64 last = initial.frameNumber;
        for (u32 segment = 0; segment < 5; ++segment) {
            FrameBegin intermediate;
            if (!gpu.begin_offscreen_frame(intermediate).ok() || !intermediate.commands
                || intermediate.backbuffer.valid() || !gpu.end_frame().ok())
                return @"Metal lease could not submit an offscreen continuation";
            last = intermediate.frameNumber;
            if (!gpu.impl().presentableLease.drawable
                || gpu.texture_desc(initial.backbuffer).width != initial.backbufferWidth
                || gpu.impl().drawableAcquisitions != acquisitions + 1
                || gpu.impl().drawablePresentations != presentations)
                return @"Metal lease changed or presented its target during an intermediate segment";
            check();
        }
        if (scenario == Case::CancelPending) {
            gpu.end_presentable_frame_lease();
            if (gpu.begin_leased_frame(blocked).code() != Errc::InvalidState)
                return @"Metal cancelled lease reopened a final frame";
            if (!gpu.wait_frame(last, 5'000'000'000ull).ok())
                return @"Metal cancelled lease did not retire its last submitted fence";
            check();
        } else if (scenario == Case::ResizePending || scenario == Case::DetachPending) {
            if (scenario == Case::ResizePending) {
                if (!gpu.resize_surface(65, 32).ok()) return @"Metal lease resize failed";
            } else gpu.detach_surface();
            if (gpu.begin_leased_frame(blocked).code() != Errc::SurfaceLost)
                return @"Metal lease did not reject a replaced target generation";
            gpu.end_presentable_frame_lease();
            if (!gpu.wait_frame(last, 5'000'000'000ull).ok())
                return @"Metal invalidated lease did not retire its last submitted fence";
            check();
        } else {
            FrameBegin final;
            if (!gpu.begin_leased_frame(final).ok() || !final.commands
                || final.backbuffer != initial.backbuffer
                || final.backbufferWidth != initial.backbufferWidth
                || final.backbufferHeight != initial.backbufferHeight
                || final.backbufferFormat != initial.backbufferFormat || final.rotation != initial.rotation)
                return @"Metal final frame did not reuse the leased target and metadata";
            // Loading after ring-slot recycling proves that the first discarded
            // submission's native drawable and exact pixels survived all turns.
            RenderPassBegin preserved;
            preserved.color = final.backbuffer; preserved.load = LoadOp::Load;
            final.commands->begin_render_pass(preserved);
            final.commands->end_render_pass();
            final.commands->barrier(final.backbuffer, ResourceState::TransferSrc);
            final.commands->copy_texture_to_buffer(final.backbuffer, *pixels);
            if (scenario == Case::CancelFinal) gpu.end_presentable_frame_lease();
            if (scenario == Case::ResizeFinal && !gpu.resize_surface(65, 32).ok())
                return @"Metal final lease resize failed";
            const Status ended = gpu.end_frame();
            const Errc expected = scenario == Case::CancelFinal ? Errc::Cancelled
                : scenario == Case::ResizeFinal ? Errc::SurfaceLost : Errc::Ok;
            if (ended.code() != expected || !gpu.wait_frame(final.frameNumber, 5'000'000'000ull).ok())
                return @"Metal final lease submission/cancellation did not retire correctly";
            if (!pixelsMatch(255, 0, 0)) return @"Metal leased final GPU pixels differ exactly";
            if (scenario == Case::Complete && gpu.begin_leased_frame(blocked).code() != Errc::Busy)
                return @"Metal lease allowed a second presentation of the same drawable";
            gpu.end_presentable_frame_lease();
            check();
        }
        if (gpu.impl().presentableLease.active || gpu.impl().drawableAcquisitions != acquisitions + 1
            || gpu.impl().drawablePresentations != presentations + (scenario == Case::Complete ? 1u : 0u))
            return @"Metal lease leaked its reservation or acquired/presented an extra drawable";
        check();
    }
    // Detach was the last case: a new target must recover normal playback.
    if (!gpu.attach_surface(surface).ok()) return @"Metal lease could not reattach after cancellation";
    const u64 acquisitions = gpu.impl().drawableAcquisitions;
    const u64 presentations = gpu.impl().drawablePresentations;
    FrameBegin recovery;
    if (!gpu.begin_frame(recovery).ok() || !recovery.commands || !recovery.backbuffer.valid())
        return @"Metal normal display did not recover after the lease";
    clearAndRead(recovery);
    if (!gpu.end_frame().ok() || !gpu.wait_frame(recovery.frameNumber, 5'000'000'000ull).ok()
        || gpu.impl().drawableAcquisitions != acquisitions + 1
        || gpu.impl().drawablePresentations != presentations + 1 || !pixelsMatch(0, 0, 255))
        return @"Metal normal display lost exact pixels or presentation after lease cleanup";
    for (const auto& frame : gpu.impl().frames)
        if (frame.leasedDrawable || frame.unpresentedDrawable)
            return @"Metal lease retained its drawable after the terminal GPU fence";
    check();
    return nil;
}
#endif
// Compare production CPU/IOSurface outputs against an independent presentation-
// order reader. No renderer substitution: this is a decoder contract regression.
NSDictionary<NSString*, id>* AureaVerifyVideoDecoder(NSString* path, NSUInteger expectedFrames) {
    @autoreleasepool {
        auto failure = [](NSString* message) -> NSDictionary<NSString*, id>* {
            return @{ @"passed": @NO, @"error": message };
        };
        struct Expected { i64 pts; u64 hash; };
        std::vector<Expected> expected;
        auto hashPixels = [](const u8* bytes, u32 width, u32 height, u32 stride, bool bgra) {
            u64 hash = 14695981039346656037ULL;
            for (u32 y = 0; y < height; ++y) for (u32 x = 0; x < width; ++x) {
                const u8* p = bytes + static_cast<usize>(y) * stride + x * 4;
                for (u32 c : {bgra ? 2u : 0u, 1u, bgra ? 0u : 2u, 3u}) {
                    hash ^= p[c]; hash *= 1099511628211ULL;
                }
            }
            return hash;
        };
        auto hashBuffer = [&](CVPixelBufferRef pixel, u64& hash) {
            if (!pixel || CVPixelBufferGetPixelFormatType(pixel) != kCVPixelFormatType_32BGRA ||
                CVPixelBufferLockBaseAddress(pixel, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return false;
            hash = hashPixels(static_cast<const u8*>(CVPixelBufferGetBaseAddress(pixel)),
                static_cast<u32>(CVPixelBufferGetWidth(pixel)), static_cast<u32>(CVPixelBufferGetHeight(pixel)),
                static_cast<u32>(CVPixelBufferGetBytesPerRow(pixel)), true);
            CVPixelBufferUnlockBaseAddress(pixel, kCVPixelBufferLock_ReadOnly);
            return true;
        };
        AVURLAsset* movie = [AVURLAsset URLAssetWithURL:[NSURL fileURLWithPath:path] options:nil];
        AVAssetTrack* track = [movie tracksWithMediaType:AVMediaTypeVideo].firstObject;
        if (!track) return failure(@"Reference video track missing");
        AVAssetReader* reader = [[AVAssetReader alloc] initWithAsset:movie error:nullptr];
        AVAssetReaderTrackOutput* output = [[AVAssetReaderTrackOutput alloc] initWithTrack:track
            outputSettings:@{(id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA)}];
        if (![reader canAddOutput:output]) return failure(@"Reference output rejected");
        [reader addOutput:output];
        if (![reader startReading]) return failure(@"Reference reader failed");
        while (CMSampleBufferRef sample = [output copyNextSampleBuffer]) {
            const CMTime time = CMSampleBufferGetPresentationTimeStamp(sample);
            u64 hash = 0;
            const bool valid = CMTIME_IS_NUMERIC(time) && hashBuffer(CMSampleBufferGetImageBuffer(sample), hash);
            if (valid) expected.push_back({static_cast<i64>(llround(CMTimeGetSeconds(time) * 1e6)), hash});
            CFRelease(sample);
            if (!valid) return failure(@"Invalid reference pixels/timestamp");
        }
        if (reader.status != AVAssetReaderStatusCompleted || expected.size() != expectedFrames || expected.empty())
            return failure(@"Reference frame count or EOS differs");
        for (usize i = 1; i < expected.size(); ++i)
            if (expected[i].pts <= expected[i-1].pts) return failure(@"Reference PTS are not increasing");
        aurea::ios::MediaFactoryControl* control = nullptr;
        auto factory = aurea::ios::make_video_factory(&control);
        Asset asset; asset.kind = AssetKind::Video; asset.sourcePath = path.UTF8String;
        u32 checks = 0;
        u32 metalPixelChecks = 0;
        u32 metalExternalScopeChecks = 0;
        u32 metalPresentableLeaseChecks = 0;
        u64 metalDrawableAcquisitions = 0, metalDrawablePresentations = 0;
        for (bool zeroCopy : {false, true}) {
            control->set_zero_copy(zeroCopy);
            auto decoder = factory->open_video(asset, MediaPriority::Preview);
            if (!decoder || !decoder->seek_to_keyframe(0).ok()) return failure(@"Production decoder failed to open");
            auto matches = [&](const FrameRef& frame, const Expected& reference) {
                if (!frame || frame->ptsUs != reference.pts || frame->format != PixelFormat::RGBA8) return false;
                u64 hash = 0;
                if (zeroCopy) {
                    if (!hashBuffer(static_cast<CVPixelBufferRef>(frame->hardwareBuffer), hash)) return false;
                } else {
                    if (frame->hardwareBuffer || !frame->planes[0]) return false;
                    hash = hashPixels(frame->planes[0], frame->width, frame->height, frame->strides[0], false);
                }
                ++checks;
                return hash == reference.hash;
            };
            FrameRef retained;
            for (usize index = 0; index < expected.size(); ++index) {
                const auto& reference = expected[index];
                FrameRef frame; i64 pts = -1; bool eos = false;
                if (!decoder->next_frame(0, frame, pts, eos).ok() || eos || pts != reference.pts || !matches(frame, reference))
                    return failure(@"Sequential decode pixels/PTS differ");
                // Starting at zero has no timing index. Check the production
                // fallback on VFR and B-frame fixtures as well as pixel order.
                if (index + 1 < expected.size()) {
                    const i64 next = expected[index + 1].pts;
                    if (!frame->covers(next - 1) || frame->covers(next))
                        return failure(@"Sequential decode leaves gaps or overlaps between presentation timestamps");
                }
                if (!retained) retained = frame;
            }
            FrameRef frame; i64 pts = -1; bool eos = false;
            if (!decoder->next_frame(0, frame, pts, eos).ok() || !eos || frame)
                return failure(@"Decoder did not drain to EOS");
#if defined(AUREA_GPU_METAL)
            if (zeroCopy) {
                bool discardedRetired = false;
                mtl::Backend gpu;
                BackendConfig config;
                config.enableValidation = false;
                if (!gpu.initialize(config).ok()) return failure(@"Metal memory regression failed to initialize");
                const auto baseline = gpu.memory_stats();
                TextureDesc desc;
                desc.width = 64; desc.height = 32; desc.mipLevels = 7; desc.renderTarget = true;
                auto owned = gpu.create_texture(desc);
                if (!owned.ok()) return failure(@"Metal mip texture allocation failed");
                const auto allocated = gpu.memory_stats();
                if (allocated.usedBytes != baseline.usedBytes + desc.estimated_bytes())
                    return failure(@"Metal mip texture memory is undercounted");
                ExternalImageDesc image;
                image.nativeHandle = retained->hardwareBuffer;
                image.width = retained->width; image.height = retained->height;
                auto imported = gpu.import_external_image(image);
                if (!imported.ok()) return failure(@"Metal IOSurface import failed");
                std::vector<u8> importedPixels(static_cast<usize>(retained->width) * retained->height * 4);
                if (!gpu.read_texture(imported->texture, importedPixels.data(), retained->width * 4).ok()
                    || hashPixels(importedPixels.data(), retained->width, retained->height, retained->width * 4, true)
                        != expected.front().hash)
                    return failure(@"Metal IOSurface GPU pixels differ from independent decoder");
                ++checks; ++metalPixelChecks;

                // Real Metal commands/fences: discard must submit the recorded
                // clear and retire its owners, then permit a normal next frame.
                // The presentation decision is checked separately on CI without
                // submitting an invalid render pass to the physical GPU.
                if (!gpu.can_discard_frame()) return failure(@"Metal cannot preserve the visible frame");
                FrameBegin incomplete;
                if (!gpu.begin_offscreen_frame(incomplete).ok() || !incomplete.commands)
                    return failure(@"Metal discard regression could not begin a frame");
                RenderPassBegin pass;
                pass.color = *owned; pass.clear[0] = 0.2f; pass.clear[1] = 0.4f;
                pass.clear[2] = 0.6f; pass.clear[3] = 1.0f;
                incomplete.commands->begin_render_pass(pass);
                incomplete.commands->end_render_pass();
                gpu.defer_until_gpu_done([](void* value) { *static_cast<bool*>(value) = true; }, &discardedRetired);
                if (!gpu.discard_frame().ok() || !gpu.wait_frame(incomplete.frameNumber, 5'000'000'000ull).ok()
                    || !discardedRetired)
                    return failure(@"Metal discarded work did not complete and retire through its fence");
                std::vector<u8> cleared(static_cast<usize>(desc.width) * desc.height * 4);
                auto clearMatches = [&](u8 red, u8 green, u8 blue) {
                    if (!gpu.read_texture(*owned, cleared.data(), desc.width * 4).ok()) return false;
                    for (usize pixel = 0; pixel < cleared.size(); pixel += 4) {
                        if (std::abs(int(cleared[pixel]) - red) > 1
                            || std::abs(int(cleared[pixel + 1]) - green) > 1
                            || std::abs(int(cleared[pixel + 2]) - blue) > 1 || cleared[pixel + 3] != 255) return false;
                    }
                    ++checks; ++metalPixelChecks;
                    return true;
                };
                if (!clearMatches(51, 102, 153)) return failure(@"Metal dropped frame lost its recorded GPU work");
                FrameBegin retry;
                if (!gpu.begin_offscreen_frame(retry).ok() || !retry.commands)
                    return failure(@"Metal could not begin a frame after discard");
                pass.clear[0] = 0.8f; pass.clear[1] = 0.1f; pass.clear[2] = 0.4f;
                retry.commands->begin_render_pass(pass); retry.commands->end_render_pass();
                if (!gpu.end_frame().ok() || !gpu.wait_frame(retry.frameNumber, 5'000'000'000ull).ok()
                    || !clearMatches(204, 26, 102))
                    return failure(@"Metal normal frame did not recover after discard");

                // The same graph may hold this handle until a late segment.
                // Its CVPixelBuffer owner alone cannot prevent cache eviction.
                struct ExternalScope {
                    GPUBackend& backend;
                    bool active = true;
                    explicit ExternalScope(GPUBackend& value) : backend(value) { backend.begin_external_image_scope(); }
                    void close() { if (active) { backend.end_external_image_scope(); active = false; } }
                    ~ExternalScope() { close(); }
                } externalScope(gpu), nestedScope(gpu);
                BufferDesc readbackDesc;
                readbackDesc.bytes = importedPixels.size();
                readbackDesc.usage = BufferUsage::TransferDst;
                readbackDesc.access = MemoryAccess::Readback;
                auto lateReadback = gpu.create_buffer(readbackDesc);
                if (!lateReadback.ok()) return failure(@"Metal late imported consumer readback failed to allocate");
                u64 lateConsumerFrame = 0;
                for (u32 segment = 0; segment < 6; ++segment) {
                    if (segment == 2) nestedScope.close(); // the outer scope must still protect the handle
                    FrameBegin late;
                    if (!gpu.begin_offscreen_frame(late).ok() || !late.commands)
                        return failure(@"Metal imported scope could not begin a segment");
                    if (gpu.texture_desc(imported->texture).width != retained->width)
                        return failure(@"Metal retired an imported handle before its late consumer");
                    ++checks; ++metalExternalScopeChecks;
                    if (segment == 5) {
                        late.commands->barrier(imported->texture, ResourceState::TransferSrc);
                        late.commands->copy_texture_to_buffer(imported->texture, *lateReadback);
                    }
                    if (!gpu.end_frame().ok()) return failure(@"Metal imported scope segment did not submit");
                    lateConsumerFrame = late.frameNumber;
                }
                // Recycle real submitted frame slots above so automatic cache
                // eviction is exercised, then await the actual late read fence.
                if (!gpu.wait_frame(lateConsumerFrame, 5'000'000'000ull).ok())
                    return failure(@"Metal imported scope late consumer fence did not complete");
                void* latePixels = nullptr;
                if (!gpu.map_buffer(*lateReadback, latePixels).ok() || !latePixels)
                    return failure(@"Metal late imported consumer could not map pixels");
                const bool lateMatches = hashPixels(static_cast<const u8*>(latePixels), retained->width,
                    retained->height, retained->width * 4, true) == expected.front().hash;
                gpu.unmap_buffer(*lateReadback);
                if (!lateMatches) return failure(@"Metal late imported consumer pixels differ from independent decoder");
                ++checks; ++metalPixelChecks; ++metalExternalScopeChecks;
                gpu.destroy_buffer(*lateReadback);
                externalScope.close();
                gpu.wait_idle();
                // Serialized export waits on each frame before it can reuse the
                // slot. Eviction still needs to run after that wait retires it.
                for (u32 cleanup = 0; cleanup <= gpu.frames_in_flight(); ++cleanup) {
                    FrameBegin evict;
                    if (!gpu.begin_offscreen_frame(evict).ok()) return failure(@"Metal import cleanup frame did not begin");
                    if (!gpu.end_frame().ok() || !gpu.wait_frame(evict.frameNumber, 5'000'000'000ull).ok())
                        return failure(@"Metal import cleanup frame did not complete");
                }
                if (gpu.texture_desc(imported->texture).width != 0)
                    return failure(@"Metal serialized export kept a stale imported IOSurface after the scope");
                ++checks; ++metalExternalScopeChecks;
                auto reimported = gpu.import_external_image(image);
                if (!reimported.ok()) return failure(@"Metal could not reimport after scope cleanup");
                if (!gpu.read_texture(reimported->texture, importedPixels.data(), retained->width * 4).ok()
                    || hashPixels(importedPixels.data(), retained->width, retained->height, retained->width * 4, true)
                        != expected.front().hash)
                    return failure(@"Metal stale import eviction changed the pixels of a revisited frame");
                ++checks; ++metalPixelChecks;
                ExternalScope explicitReleaseScope(gpu);
                gpu.release_external_image(reimported->texture);
                if (gpu.texture_desc(reimported->texture).width != 0)
                    return failure(@"Metal external scope blocked explicit retirement");
                explicitReleaseScope.close();
                ++checks; ++metalExternalScopeChecks;
                gpu.wait_idle();
                const auto released = gpu.memory_stats();
                if (released.usedBytes != allocated.usedBytes || released.textureCount != allocated.textureCount)
                    return failure(@"Metal IOSurface release changed owned texture accounting");
                gpu.destroy_texture(*owned);
                gpu.wait_idle();
                if (gpu.memory_stats().usedBytes != baseline.usedBytes)
                    return failure(@"Metal texture bytes remain after release");
                if (NSString* error = VerifyMetalPresentationLease(gpu, checks, metalPresentableLeaseChecks, metalPixelChecks))
                    return failure(error);
                metalDrawableAcquisitions += gpu.impl().drawableAcquisitions;
                metalDrawablePresentations += gpu.impl().drawablePresentations;
                if (gpu.memory_stats().usedBytes != baseline.usedBytes
                    || gpu.memory_stats().textureCount != baseline.textureCount)
                    return failure(@"Metal presentation lease changed owned texture accounting after detach");
                checks += 3;
            }
#endif
            for (usize index : {expected.size()-1, usize{0}, expected.size()/2}) {
                const i64 end = index + 1 < expected.size() ? expected[index + 1].pts : decoder->info().durationUs;
                const i64 target = expected[index].pts + std::max<i64>(0, end - expected[index].pts) / 2;
                if (!decoder->seek_to_keyframe(target).ok()) return failure(@"Seek failed");
                // The reader may include preroll, which must be discardable without losing PTS.
                bool found = false;
                for (usize step = 0; step <= expected.size(); ++step) {
                    if (!decoder->next_frame(target, frame, pts, eos).ok() || eos) break;
                    if (frame) { found = matches(frame, expected[index]); break; }
                }
                if (!found) return failure([NSString stringWithFormat:
                    @"Seek returned wrong pixels/PTS (zeroCopy=%d index=%zu target=%lld expected=%lld actual=%lld duration=%lld eos=%d)",
                    zeroCopy, index, (long long)target, (long long)expected[index].pts,
                    (long long)pts, (long long)(frame ? frame->durationUs : -1), eos]);
            }
            decoder->suspend();
            if (!matches(retained, expected.front())) return failure(@"Retained frame changed after suspend");
            if (zeroCopy) {
                // Exercise the exact lazy path used after a rejected Metal
                // import, including a retained buffer whose reader is gone.
                if (retained->planeCount || !retained->prepare_cpu_planes()
                    || retained->planeCount != 1 || !retained->planes[0]
                    || hashPixels(retained->planes[0], retained->width, retained->height,
                        retained->strides[0], false) != expected.front().hash)
                    return failure(@"IOSurface CPU fallback pixels differ after suspend");
                const u8* fallbackPixels = retained->planes[0];
                if (!retained->prepare_cpu_planes() || retained->planes[0] != fallbackPixels)
                    return failure(@"IOSurface CPU fallback does not reuse its owned pixels");
                checks += 2;
            }
            if (!decoder->resume().ok()) return failure(@"Resume failed");
            bool found = false;
            const auto& middle = expected[expected.size()/2];
            for (usize step = 0; step <= expected.size(); ++step) {
                if (!decoder->next_frame(middle.pts, frame, pts, eos).ok() || eos) break;
                if (frame) { found = matches(frame, middle); break; }
            }
            if (!found) return failure(@"Resume returned wrong pixels/PTS");
        }
        return @{ @"passed": @YES, @"frames": @(expected.size()), @"pixelChecks": @(checks), @"metalPixelChecks": @(metalPixelChecks),
                  @"metalExternalScopeChecks": @(metalExternalScopeChecks),
                  @"metalPresentableLeaseChecks": @(metalPresentableLeaseChecks),
                  @"metalDrawableAcquisitions": @(metalDrawableAcquisitions), @"metalDrawablePresentations": @(metalDrawablePresentations),
                  @"metalPresentationProbeScope": @"native CAMetalLayer; physical iPhone performance not asserted",
                  @"cpuAndIOSurface": @YES, @"lazyCpuFallback": @YES, @"seekAndResume": @YES };
    }
}
#endif

namespace aurea::ios {

// =============================================================================
// Fábricas expostas ao resto da ponte (AureaBridge.h).
// =============================================================================
std::unique_ptr<VideoSourceFactory> make_video_factory(MediaFactoryControl** control) {
    auto factory = std::unique_ptr<VideoToolboxFactory>(new (std::nothrow) VideoToolboxFactory());
    if (control) *control = factory.get();
    return factory;
}

// =============================================================================
// A sonda do aparelho.
//
// O que SÓ a plataforma sabe. O resto (classe do aparelho, orçamentos, teto de
// export, quanto de preview) é decisão do núcleo — não se decide nada aqui.
// =============================================================================
void fill_platform_info(PlatformInfo& out) {
    @autoreleasepool {
        // Núcleos: hw.ncpu dá o total; os níveis de desempenho separam grandes
        // de pequenos (A11 em diante). Onde não existem, ficam 0 e o motor usa
        // o total.
        int ncpu = 0;
        size_t len = sizeof(ncpu);
        if (sysctlbyname("hw.ncpu", &ncpu, &len, nullptr, 0) == 0 && ncpu > 0) {
            out.totalCores = (u32)ncpu;
        }
        int perf = 0;
        len = sizeof(perf);
        if (sysctlbyname("hw.perflevel0.physicalcpu", &perf, &len, nullptr, 0) == 0 && perf > 0) {
            out.performanceCores = (u32)perf;
        }
        int eff = 0;
        len = sizeof(eff);
        if (sysctlbyname("hw.perflevel1.physicalcpu", &eff, &len, nullptr, 0) == 0 && eff > 0) {
            out.efficiencyCores = (u32)eff;
        }
        // Frequência máxima: NÃO existe consulta pública no iOS. Fica 0 =
        // "não medida" — nunca um número inventado para a tela ficar bonita.
        out.maxFrequencyKhz = 0;

        u64 memsize = 0;
        len = sizeof(memsize);
        if (sysctlbyname("hw.memsize", &memsize, &len, nullptr, 0) == 0) out.totalMemoryBytes = memsize;
        // `os_proc_available_memory` é o que o app pode usar AGORA (o limite do
        // processo, não a RAM livre do aparelho) — é o número certo para o
        // orçamento. Android mede RAM/heap por APIs distintas. No simulador
        // sem limite de app, a ponte usa seu orçamento conservador medido.
        const size_t available = static_cast<size_t>(process_memory_headroom());
        out.availableMemoryBytes = available > 0 ? (u64)available : 0;

        // RefreshRate: quem sabe é a UIScreen, e a ponte ObjC passa esse valor
        // pelo `initWithRefreshRate:` do motor. Aqui fica o padrão conservador.
        if (out.displayRefreshRate == 0) out.displayRefreshRate = 60;

        // --- Codecs ---
        // DECODERS: `VTIsHardwareDecodeSupported` responde pelo chip. H.264 e
        // HEVC são os formatos que o iOS decodifica por hardware desde o A7;
        // AV1/VP9 ficam FORA da tabela de propósito (num aparelho recente eles
        // existem, em outros não, e anunciar o que não existe é pior do que não
        // anunciar).
        auto add_decoder = [&out](u32 tag, const char* name, u8 bitDepth, bool supported) {
            if (out.decoderCount >= 16) return;
            CodecCapability cap;
            cap.supported = supported;
            cap.hardwareAccelerated = supported;
            // 4096×2304 é o teto documentado do decodificador de hardware do
            // iOS para H.264 e HEVC. Não é um "até onde eu acho que vai": é o
            // limite que a Apple publica.
            cap.maxWidth = supported ? 4096u : 0u;
            cap.maxHeight = supported ? 2304u : 0u;
            cap.maxBitDepth = bitDepth;
            // Instâncias simultâneas: o VideoToolbox não publica o número. 0 =
            // desconhecido, e o motor fica no conservador (um decode paralelo).
            cap.concurrentInstances = 0;
            cap.name = name;
            const u32 index = out.decoderCount;
            out.decoders[index] = cap;
            out.set_decoder_tag(tag, index);
            ++out.decoderCount;
        };
        const bool h264 = VTIsHardwareDecodeSupported(kCMVideoCodecType_H264);
        const bool hevc = VTIsHardwareDecodeSupported(kCMVideoCodecType_HEVC);
        add_decoder(0x61766331u, h264 ? "VideoToolbox (hardware)" : "VideoToolbox (software)", 8, h264);
        add_decoder(0x68766331u, hevc ? "VideoToolbox (hardware)" : "VideoToolbox (software)", 10, hevc);

        // ENCODERS: `VTCopyVideoEncoderList` é a lista do sistema, com o flag de
        // hardware por encoder. (Obsoleto desde o iOS 17 em favor de
        // VTCopySupportedPropertyDictionaryForEncoder — que existe justamente
        // para PERGUNTAR por uma configuração, não para enumerar; a lista
        // continua sendo a resposta para "o que este aparelho tem".)
        CFArrayRef list = nullptr;
        if (VTCopyVideoEncoderList(nullptr, &list) == noErr && list) {
            const CFIndex count = CFArrayGetCount(list);
            for (CFIndex i = 0; i < count && out.encoderCount < 8; ++i) {
                CFDictionaryRef entry = (CFDictionaryRef)CFArrayGetValueAtIndex(list, i);
                if (!entry) continue;
                CFNumberRef codecNumber =
                    (CFNumberRef)CFDictionaryGetValue(entry, kVTVideoEncoderList_CodecType);
                int codec = 0;
                if (!codecNumber || !CFNumberGetValue(codecNumber, kCFNumberIntType, &codec)) continue;
                const u32 tag = codec == (int)kCMVideoCodecType_H264 ? 0x61766331u
                              : codec == (int)kCMVideoCodecType_HEVC ? 0x68766331u
                                                                     : 0u;
                if (tag == 0) continue;
                CFBooleanRef hw = (CFBooleanRef)CFDictionaryGetValue(
                    entry, kVTVideoEncoderList_IsHardwareAccelerated);
                const bool hardware = hw ? CFBooleanGetValue(hw) : false;
                if (out.encoderIndexForTag[PlatformInfo::tag_slot_of(tag)] != kInvalidIndex) {
                    continue;   // já achamos o encoder deste codec
                }
                CodecCapability cap;
                cap.supported = true;
                cap.hardwareAccelerated = hardware;
                cap.maxWidth = 3840u;
                cap.maxHeight = 2160u;
                cap.maxBitDepth = tag == 0x68766331u ? 10 : 8;
                cap.concurrentInstances = 0;
                cap.name = hardware ? "VideoToolbox (hardware)" : "VideoToolbox (software)";
                const u32 index = out.encoderCount;
                out.encoders[index] = cap;
                out.set_encoder_tag(tag, index);
                ++out.encoderCount;
            }
            CFRelease(list);
        }
    }
}

// =============================================================================
// A imagem do projeto (ImageIO). Mesmo contrato do `decodeImage` do Android:
// RGBA8 sRGB com alfa RETO.
// =============================================================================
bool ios_load_image(const char* sourcePath, ImagePixels& out, void* ctx) {
    (void)ctx;
    @autoreleasepool {
        if (!sourcePath || !*sourcePath) return false;
        // 0.5.3: caminho com UTF-8 inválido dá nil, e fileURLWithPath:nil lança
        // NSInvalidArgumentException (o app fechava ao reabrir o projeto).
        NSString* path = [NSString stringWithUTF8String:sourcePath];
        if (!path) return false;
        NSURL* url = [NSURL fileURLWithPath:path];
        if (!url) return false;
        CGImageSourceRef src = CGImageSourceCreateWithURL((__bridge CFURLRef)url,
            (__bridge CFDictionaryRef)@{(id)kCGImageSourceShouldCache: @NO});
        if (!src) return false;
        NSDictionary* props = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(src, 0, nullptr));
        const double sourceW = [props[(id)kCGImagePropertyPixelWidth] doubleValue];
        const double sourceH = [props[(id)kCGImagePropertyPixelHeight] doubleValue];
        // Orientação EXIF 1..8: os pixels saem CRUS (a miniatura abaixo é sem
        // kCGImageSourceCreateThumbnailWithTransform) e quem gira é o motor
        // (ImageResample.hpp), igual ao Android. Antes o retrato entrava deitado.
        const int exifOrientation = [props[(id)kCGImagePropertyOrientation] intValue];
        out.orientation = exifOrientation >= 1 && exifOrientation <= 8 ? (u8)exifOrientation : (u8)1;
        if (!std::isfinite(sourceW) || !std::isfinite(sourceH) || sourceW < 1 || sourceH < 1
            || sourceW > UINT32_MAX || sourceH > UINT32_MAX) { CFRelease(src); return false; }
        // Match Android's canonical power-of-two sampling and 4096-pixel cap.
        // Headroom can reject this decode, but must never change its dimensions:
        // the renderer uses them for layer geometry when the project reopens.
        const size_t available = static_cast<size_t>(process_memory_headroom());
        constexpr uint64_t reserve = 16ull << 20;
        // In an app, zero can mean the process has already exceeded its limit.
        if (available <= reserve) { CFRelease(src); return false; }
        const uint64_t pixelBudget = std::min<uint64_t>(4096ull * 4096, (available - reserve) / 12);
        uint64_t sample = 1;
        while (std::ceil(sourceW / sample) > 4096 || std::ceil(sourceH / sample) > 4096) {
            if (sample > (1ull << 32)) { CFRelease(src); return false; }
            sample *= 2;
        }
        if (std::ceil(sourceW / sample) * std::ceil(sourceH / sample) > pixelBudget) {
            CFRelease(src); return false;
        }
        const size_t edge = static_cast<size_t>(std::max(1.0, std::ceil(std::max(sourceW, sourceH) / sample)));
        CGImageRef image = CGImageSourceCreateThumbnailAtIndex(src, 0, (__bridge CFDictionaryRef)@{
            (id)kCGImageSourceCreateThumbnailFromImageAlways: @YES,
            (id)kCGImageSourceThumbnailMaxPixelSize: @(edge),
            (id)kCGImageSourceShouldCacheImmediately: @YES
        });
        CFRelease(src);
        if (!image) return false;

        const size_t width = CGImageGetWidth(image);
        const size_t height = CGImageGetHeight(image);
        if (width == 0 || height == 0 || width > 4096 || height > 4096
            || uint64_t(width) * height > pixelBudget) {
            CGImageRelease(image);
            return false;
        }
        // Desenha num contexto RGBA8 PREMULTIPLICADO e desmultiplica: o motor
        // quer alfa RETO, e o CoreGraphics só entrega premultiplicado quando a
        // imagem tem alfa. Sem desmultiplicar, uma sombra semitransparente
        // chegaria escura.
        std::vector<u8> premul;
        try {
            premul.resize(width * height * 4);
        } catch (const std::bad_alloc&) {
            CGImageRelease(image);
            return false;
        }
        CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
        CGContextRef context = CGBitmapContextCreate(
            premul.data(), width, height, 8, width * 4, space,
            kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        CGColorSpaceRelease(space);
        if (!context) {
            CGImageRelease(image);
            return false;
        }
        CGContextSetBlendMode(context, kCGBlendModeCopy);
        CGContextDrawImage(context, CGRectMake(0, 0, (CGFloat)width, (CGFloat)height), image);
        CGContextRelease(context);
        CGImageRelease(image);

        out.width = (u32)width;
        out.height = (u32)height;
        for (size_t i = 0; i < width * height; ++i) {
            const u8 a = premul[i * 4 + 3];
            if (a != 0 && a != 255) {
                // Desmultiplica com arredondamento: (v * 255 + a/2) / a.
                for (int c = 0; c < 3; ++c) {
                    const u32 v = premul[i * 4 + c];
                    premul[i * 4 + c] = (u8)std::min<u32>(255u, (v * 255u + a / 2u) / a);
                }
            }
        }
        out.rgba = std::move(premul); // No second full-resolution CPU pixel buffer.
        return true;
    }
}

const char* ios_default_font_path() {
    // Identical Roboto file to the Android reference emulator (Apache-2.0).
    // Keep the storage alive: the core receives a const char* during startup.
    static const std::string sharedFont = [] {
        NSString* path = [[NSBundle mainBundle] pathForResource:@"Roboto-Regular" ofType:@"ttf" inDirectory:@"Fonts"];
        return path ? std::string(path.UTF8String) : std::string();
    }();
    if (!sharedFont.empty() && access(sharedFont.c_str(), R_OK) == 0) return sharedFont.c_str();
    // A fonte do sistema do iOS mora em /System/Library/Fonts. O FontManager do
    // núcleo já varre essa pasta; passar o caminho explícito quando ele existe
    // evita a varredura inteira na primeira abertura.
    static const char* kCandidates[] = {
        "/System/Library/Fonts/Core/SFUI.ttf",
        "/System/Library/Fonts/SFUI.ttf",
        "/System/Library/Fonts/CoreUI/SFUI.ttf",
    };
    for (const char* path : kCandidates) {
        if (access(path, R_OK) == 0) return path;
    }
    return "";   // o motor procura sozinho (FontManager varre /System/Library/Fonts)
}

void ios_install_text_fallback() {
    // The shared engine discovers bundled Noto Japanese and Arabic beside
    // Roboto, exactly as Android does. Use its existing API instead of a
    // platform provider that is not implemented by the shared text engine.
    text::set_default_font_path(ios_default_font_path());
}

} // namespace aurea::ios
