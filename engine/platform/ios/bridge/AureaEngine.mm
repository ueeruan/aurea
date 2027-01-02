// =============================================================================
//  Aurea / platform / ios / bridge / AureaEngine.mm
//
//  A implementação da superfície ObjC. É o espelho do `AureaEngine.kt` +
//  `aurea_jni.cpp` do Android: traduz tipos e chama o motor. NENHUMA regra de
//  edição mora aqui — se uma regra aparecesse neste arquivo, o iOS e o Android
//  divergiriam no mesmo projeto, que é exatamente o que a arquitetura evita.
//
//  DUAS ROTAS PARA O MOTOR, e quando usar cada uma:
//
//   1. BLOCO DE COMANDOS (`beginBatch`/`flush`): tudo que a UI mexe em alta
//      frequência durante um gesto — transform, propriedades de camada,
//      keyframes, parâmetros de efeito, texto, composição, playback. Uma
//      travessia de fronteira por frame, com desfazer correto e sem estado
//      meio-aplicado (é o desenho do command/Command.hpp).
//
//   2. CHAMADA DIRETA: importação e consultas (que são síncronas e caras por
//      natureza) e o que não tem comando — máscaras, rótulo/solo/guia/ajuste,
//      animadores de texto, presets, export. É a mesma divisão do JNI.
//
//  Threads: chamado só da MAIN. O motor tem as threads dele (render, decode,
//  áudio, export) e trata o próprio locking — a ponte não guarda estado que
//  precise de lock além do bloco de comandos, que é da UI.
// =============================================================================
#import "AureaEngine.h"

#import "AureaBridge.h"
#include "aurea/scene3d/PbrArchive.hpp"
#import <VideoToolbox/VideoToolbox.h>
#import <Vision/Vision.h>
#import <CoreVideo/CoreVideo.h>
#import <ImageIO/ImageIO.h>
#include "aurea/animation/TemporalEase.hpp"
#include "aurea/animation/FreeEase.hpp"
#include "aurea/text/TextAnimator.hpp"
#include "aurea/text/TextMotion.hpp"
#include "aurea/ai/BackgroundRemoval.hpp"
#include "aurea/ai/IllustratedPose.hpp"
#include "aurea/timeline/ShapeGeometry.hpp"
#include "aurea/DefaultNames.hpp"

#include "aurea/core/Log.hpp"
#include "aurea/core/SafeAlloc.hpp"
#include "aurea/core/GestureMath.hpp"
// Omega aparência: ímã dos gestos e código de cor (contas puras).
#include "aurea/core/ColorCode.hpp"
#include "aurea/core/SnapMath.hpp"
#include "aurea/core/Trackball.hpp"
#include "aurea/rig/Mocap.hpp"
#include "aurea/timeline/CanvasFit.hpp"
#include "aurea/export/BitratePolicy.hpp"
#include "aurea/export/ExportAttempts.hpp"
#include "aurea/export/ExportWatchdog.hpp"
#include "aurea/export/FFmpegExportSink.hpp"
#include "aurea/project/EffectCategories.hpp"
#include "aurea/project/ProjectTrash.hpp"
#include "aurea/media/MediaCut.hpp"
#include "aurea/vector/Vector.hpp"
#include "aurea/ui/BuiltinPropertySchema.hpp"
#include "aurea/tracking/CameraTrackData.hpp"
#include "aurea/hyper/Hyper.hpp"
#include "aurea/hyper/HyperNeural.hpp"
#include "aurea/assistant/Assistant.hpp"
#if defined(AUREA_GPU_METAL)
#include "MetalBackend.hpp"
#endif
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include <mach/mach.h>
#include <os/proc.h>

// The Settings test never uses the live editor engine or its caches. No UI,
// AVAudioEngine, projects, media library, or installed plugins are opened here.
NSDictionary<NSString*, id>* AureaRunDiagnosticProbe(NSString* probe, BOOL intense, NSString* scratch,
    BOOL (^isCancelled)(void), void (^checkpoint)(NSString*, NSDictionary<NSString*, id>*)) {
    using namespace aurea;
    NSMutableDictionary<NSString*, id>* metrics = [NSMutableDictionary dictionary];
    NSMutableDictionary<NSString*, id>* report = [@{@"backend": @"metal", @"metrics": metrics} mutableCopy];
    const auto finish = [&](Status status, NSString* origin) -> NSDictionary<NSString*, id>* {
        report[@"raw_status"] = @(status.raw());
        report[@"origin"] = origin;
        report[@"status"] = status.ok() ? @"passed" : status.code() == Errc::Cancelled ? @"cancelled" : @"failed";
        metrics[@"process_headroom_after_bytes"] = @(aurea::ios::process_memory_headroom());
        return report;
    };
    const auto stage = [&](NSString* name) { checkpoint(name, @{}); };
    const auto stopRequested = [&] {
        if (NSProcessInfo.processInfo.thermalState == NSProcessInfoThermalStateCritical) {
            report[@"stop_reason"] = @"thermal_critical";
            return true;
        }
        return isCancelled();
    };
#if !defined(AUREA_GPU_METAL)
    return finish(Errc::NotSupported, @"metal_unavailable");
#else
    if (stopRequested()) return finish(Errc::Cancelled, @"admission");
    const bool scene3D = [probe isEqualToString:@"render_3d"];
    const bool motionBlur = [probe isEqualToString:@"render_motion_blur"];
    const bool exportVideo = [probe isEqualToString:@"export_video"];
    const bool memoryPressure = [probe isEqualToString:@"memory_pressure"];
    if (!scene3D && !motionBlur && !exportVideo && !memoryPressure && ![probe isEqualToString:@"render_2d"])
        return finish(Errc::InvalidArgument, @"probe_id");

    const u64 headroom = aurea::ios::process_memory_headroom();
    metrics[@"process_headroom_before_bytes"] = @(headroom);
    constexpr u64 mib = 1024ull << 10;
    if (headroom < 120 * mib) return finish(Errc::BudgetExceeded, @"process_headroom");
    const bool high = intense && headroom >= 720 * mib;
    const u32 width = high ? 1920 : headroom >= 340 * mib ? 1280 : 640;
    const u32 height = width * 9 / 16;
    const u32 samples = high ? 12 : 6;
    const u32 frames = motionBlur ? (high ? 8 : 5) : (high ? 24 : 12);
    const u32 layers = scene3D || motionBlur ? (high ? 9 : 5) : (high ? 48 : 20);
    metrics[@"width"] = @(width);
    metrics[@"height"] = @(height);
    metrics[@"fps"] = @30;
    metrics[@"layers"] = @(layers);
    metrics[@"reduced_for_headroom"] = @(intense && !high);
    if (motionBlur) metrics[@"requested_temporal_samples"] = @(samples);

    checkpoint(@"engine_init", metrics);
    if (stopRequested()) return finish(Errc::Cancelled, @"engine_init");
    auto media = exportVideo ? aurea::ios::make_video_factory(nullptr) : nullptr;
    Engine engine;
    EngineConfig config;
    config.backend = aurea::mtl::create_backend(nullptr);
    if (!config.backend) return finish(Errc::NotSupported, @"metal_device");
    config.backendConfig.enableValidation = false;
    config.backendConfig.enableGpuTimers = !exportVideo;
    config.disableAutosave = true;
    config.workerCount = 2;
    config.enableTelemetry = true;
    config.cacheDirectory = scratch.UTF8String;
    config.documentsDirectory = scratch.UTF8String;
    config.mediaFactory = media.get();
    config.exportSinkFactory = &make_ffmpeg_export_sink;
    config.usePortableCompositionExport = true;
    config.enableTrackedGpuAdmission = true;
    config.strictExportVerification = true;
    config.exportWorkerHangMs = 15'000;
    config.exportProducerHangMs = 30'000;
    aurea::ios::fill_platform_info(config.platformInfo);
    config.hasPlatformInfo = true;
    if (const Status initialized = engine.initialize(config); !initialized.ok())
        return finish(initialized, @"engine_init");
    GPUBackend* gpu = engine.gpu();
    if (!gpu) return finish(Errc::NotSupported, @"metal_backend");
    bridge::PerfPOD perf{};
    engine.fill_perf(perf);
    report[@"device_summary"] = [NSString stringWithUTF8String:perf.gpuName] ?: @"Metal";
    metrics[@"gpu_timestamps_supported"] = @(gpu->capabilities().timestampQueries);

    stage(@"synthetic_scene");
    if (stopRequested()) return finish(Errc::Cancelled, @"synthetic_scene");
    if (const Status created = engine.new_project(width, height, 30.0, "Diagnostic"); !created.ok())
        return finish(created, @"new_project");
    auto& timeline = engine.project()->timeline();
    auto* comp = timeline.composition(timeline.current());
    if (!comp) return finish(Errc::InvalidState, @"composition");
    comp->set_duration(FrameIndex{frames});
    if (scene3D || motionBlur) {
        const auto camera = engine.add_camera();
        if (!camera.ok()) return finish(camera.status(), @"add_camera");
    }
    for (u32 i = 0; i < layers; ++i) {
        if (stopRequested()) return finish(Errc::Cancelled, @"synthetic_scene");
        const auto id = scene3D || motionBlur ? engine.add_shape3d(i % 3) : engine.add_shape(i % 4);
        if (!id.ok()) return finish(id.status(), @"add_shape");
        Layer* layer = comp->layer(LayerId::unpack(*id));
        if (!layer) return finish(Errc::InvalidState, @"shape_lookup");
        const f32 x = static_cast<f32>(width) * (.20f + .15f * (i % 5));
        const f32 y = static_cast<f32>(height) * (.26f + .17f * ((i / 5) % 3));
        layer->transform.position.x = x;
        layer->transform.position.y = y;
        layer->end = FrameIndex{frames};
        auto& track = layer->tracks.get_or_create(TrackProperty::PositionX);
        (void)track.set(FrameIndex{0}, x - (motionBlur ? width * .16f : 15.0f));
        (void)track.set(FrameIndex{frames - 1}, x + (motionBlur ? width * .16f : 15.0f));
        if (motionBlur && !engine.set_motion_blur(*id, true)) return finish(Errc::InvalidState, @"enable_layer_motion_blur");
    }
    if (motionBlur && !engine.set_motion_blur_settings(true, 270.0f, -135.0f, samples, samples))
        return finish(Errc::InvalidState, @"enable_motion_blur");

    if (exportVideo) {
        using Clock = std::chrono::steady_clock;
        NSMutableArray* attempts = [NSMutableArray array];
        metrics[@"attempts"] = attempts;
        const auto exportClip = [&](NSString* name, NSString* origin) -> Status {
            stage(origin);
            if (stopRequested()) return Errc::Cancelled;
            ExportSettings settings;
            settings.width = width;
            settings.height = height;
            settings.fps = 30;
            settings.trimToContent = true;
            const auto began = Clock::now();
            const auto deadline = began + std::chrono::seconds(40);
            std::atomic<bool> done{false};
            std::atomic<bool> watchdogTriggered{false};
            // The encoder can wait while start_export opens it. Forward a
            // UI cancellation during startup, not only during progress polling.
            std::thread watchdog([&] {
                @autoreleasepool {
                    while (!done.load(std::memory_order_acquire)) {
                        const bool timedOut = Clock::now() >= deadline;
                        if (timedOut) watchdogTriggered.store(true, std::memory_order_release);
                        if (timedOut || isCancelled()) (void)engine.cancel_export();
                        std::this_thread::sleep_for(std::chrono::milliseconds(20));
                    }
                }
            });
            Status status = engine.start_export(settings, [scratch stringByAppendingPathComponent:name].UTF8String);
            if (status.ok()) {
                while (!engine.export_progress().finished) {
                    const bool timedOut = Clock::now() >= deadline;
                    if (stopRequested() || timedOut) {
                        (void)engine.cancel_export();
                        status = timedOut ? Errc::Timeout : Errc::Cancelled;
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
                if (status.ok()) status = engine.export_progress().result;
            }
            done.store(true, std::memory_order_release);
            watchdog.join();
            if (watchdogTriggered.load(std::memory_order_acquire) && !status.ok()) status = Errc::Timeout;
            const auto progress = engine.export_progress();
            if (status.ok() && (progress.framesDone != frames || progress.framesTotal != frames))
                status = Status{Errc::EncodeFailed, "diagnostic_frame_count"};
            NSMutableDictionary* attempt = [@{
                @"stage": origin, @"raw_status": @(status.raw()), @"frames": @(progress.framesDone),
                @"expected_frames": @(progress.framesTotal), @"failure_code": @(progress.failure), @"flags": @(progress.flags),
                @"pipeline_depth": @(progress.pipelineDepth), @"decode_wait_ms": @(progress.decodeWaitMs),
                @"render_ms": @(progress.renderMs), @"readback_ms": @(progress.readbackMs), @"encode_ms": @(progress.encodeMs),
                @"elapsed_ms": @(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began).count())
            } mutableCopy];
            // export_diagnostics is the path-free, structured session evidence.
            const std::string evidence = engine.export_diagnostics();
            if (!evidence.empty()) {
                NSData* data = [NSData dataWithBytes:evidence.data() length:evidence.size()];
                id diagnostics = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
                if (diagnostics) attempt[@"diagnostics"] = diagnostics;
            }
            [attempts addObject:attempt];
            return status;
        };
        if (const Status source = exportClip(@"source.mp4", @"encode_synthetic_source"); !source.ok())
            return finish(source, @"encode_synthetic_source");
        stage(@"import_synthetic_source");
        if (stopRequested()) return finish(Errc::Cancelled, @"import_synthetic_source");
        if (const Status reset = engine.new_project(width, height, 30.0, "Diagnostic video"); !reset.ok())
            return finish(reset, @"new_video_project");
        VideoImport request;
        request.sourcePath = [scratch stringByAppendingPathComponent:@"source.mp4"].UTF8String;
        request.displayName = "Diagnostic video";
        const auto imported = engine.import_video(request);
        if (!imported.ok()) return finish(imported.status(), @"import_synthetic_source");
        auto& videoTimeline = engine.project()->timeline();
        auto* videoComp = videoTimeline.composition(videoTimeline.current());
        if (!videoComp) return finish(Errc::InvalidState, @"video_composition");
        videoComp->set_duration(FrameIndex{frames});
        return finish(exportClip(@"roundtrip.mp4", @"export_video_roundtrip"), @"export_video_roundtrip");
    }

    TextureDesc targetDesc;
    targetDesc.width = width;
    targetDesc.height = height;
    targetDesc.format = SurfaceFormat::RGBA8;
    targetDesc.renderTarget = true;
    targetDesc.transferSrc = true;
    targetDesc.debugName = "device-diagnostic-target";
    stage(@"target_alloc");
    if (stopRequested()) return finish(Errc::Cancelled, @"target_alloc");
    const auto target = gpu->create_texture(targetDesc);
    if (!target.ok()) return finish(target.status(), @"target_alloc");
    struct Resources {
        GPUBackend& gpu;
        TextureHandle target;
        std::array<BufferHandle, 12> pressure{};
        void releasePressure() {
            for (auto& buffer : pressure) if (buffer.valid()) {
                gpu.destroy_buffer(buffer);
                buffer = {};
            }
        }
        ~Resources() {
            releasePressure();
            gpu.destroy_texture(target);
        }
    } resources{*gpu, *target};
    if (memoryPressure) {
        stage(@"bounded_memory_load");
        const u64 liveHeadroom = aurea::ios::process_memory_headroom();
        const u64 wanted = std::min<u64>(liveHeadroom / 10, (high ? 96ull : 32ull) * mib);
        u64 committed = 0;
        for (auto& buffer : resources.pressure) {
            if (wanted - committed < 8 * mib) break;
            if (stopRequested()) return finish(Errc::Cancelled, @"bounded_memory_load");
            if (aurea::ios::process_memory_headroom() < 96 * mib) break;
            BufferDesc desc;
            desc.bytes = 8 * mib;
            desc.usage = BufferUsage::TransferSrc;
            desc.access = MemoryAccess::Upload;
            desc.debugName = "device-diagnostic-load";
            const auto allocated = gpu->create_buffer(desc);
            if (!allocated.ok()) return finish(allocated.status(), @"pressure_alloc");
            buffer = *allocated;
            void* data = nullptr;
            const Status mapped = gpu->map_buffer(buffer, data);
            if (!mapped.ok() || !data) return finish(mapped.ok() ? Status{Errc::InvalidState} : mapped, @"pressure_map");
            std::memset(data, 0xa5, desc.bytes);
            gpu->unmap_buffer(buffer);
            committed += desc.bytes;
            metrics[@"pressure_committed_bytes"] = @(committed);
        }
        if (!committed) return finish(Errc::BudgetExceeded, @"pressure_headroom");
    }

    stage(@"offscreen_render");
    engine.set_offscreen_timers(true);
    NSMutableArray* measurements = [NSMutableArray array];
    metrics[@"frames"] = measurements;
    u64 peakGpu = 0;
    for (u32 frame = 0; frame < frames; ++frame) {
        if (stopRequested()) return finish(Errc::Cancelled, @"offscreen_render");
        Command seek;
        seek.type = CommandType::PlaybackSeek;
        seek.seek.time = tick_at(FrameIndex{frame}, 30.0);
        if (const Status moved = engine.apply_command(seek); !moved.ok()) return finish(moved, @"seek");
        if (const Status rendered = engine.render_offscreen(*target, width, height); !rendered.ok())
            return finish(rendered, @"offscreen_render");
        const auto m = engine.last_offscreen_measure();
        peakGpu = std::max(peakGpu, m.gpuUsedBytes);
        NSMutableDictionary* row = [@{
            @"frame": @(frame), @"prepare_ms": @(m.prepareMs), @"record_ms": @(m.recordMs),
            @"submit_ms": @(m.submitMs), @"gpu_wait_ms": @(m.gpuWaitMs), @"gpu_measured": @(m.gpuMeasured),
            @"media_wait_ms": @(m.mediaWaitMs), @"media_attempts": @(m.mediaAttempts),
            @"passes_executed": @(m.passesExecuted), @"passes_culled": @(m.passesCulled),
            @"layers": @(m.layersRendered), @"draw_calls": @(m.drawCalls), @"draws_3d": @(m.draws3D),
            @"triangles_3d": @(m.triangles3D), @"gpu_bytes": @(m.gpuUsedBytes), @"transient_bytes": @(m.transientBytes)
        } mutableCopy];
        if (m.gpuMeasured) {
            row[@"gpu_ms"] = @(m.gpuMs);
            std::array<GpuTiming, 32> passes{};
            const u32 passCount = engine.last_offscreen_gpu_passes(passes.data(), passes.size());
            NSMutableArray* timings = [NSMutableArray arrayWithCapacity:passCount];
            for (u32 i = 0; i < passCount; ++i) {
                NSString* label = passes[i].label ? [NSString stringWithUTF8String:passes[i].label] : nil;
                [timings addObject:@{@"name": label ?: @"", @"gpu_ms": @(passes[i].ms)}];
            }
            row[@"gpu_passes"] = timings;
        }
        [measurements addObject:row];
        if (!m.passesExecuted || ((scene3D || motionBlur) && !m.draws3D))
            return finish(Errc::InvalidState, @"empty_render");
        if (frame % 4 == 0) checkpoint(@"frame_completed", row);
    }
    metrics[@"peak_gpu_bytes"] = @(peakGpu);
    if (memoryPressure) {
        stage(@"render_after_memory_release");
        if (stopRequested()) return finish(Errc::Cancelled, @"render_after_memory_release");
        resources.releasePressure();
        metrics[@"gpu_bytes_after_release"] = @(gpu->memory_stats().usedBytes);
        engine.set_offscreen_timers(false);
        if (const Status recovery = engine.render_offscreen(*target, width, height); !recovery.ok())
            return finish(recovery, @"render_after_memory_release");
    }
    stage(@"verify_render_pixels");
    if (stopRequested()) return finish(Errc::Cancelled, @"verify_render_pixels");
    std::vector<u8> pixels;
    if (!try_resize_bytes(pixels, static_cast<usize>(width) * height * 4))
        return finish(Errc::OutOfMemory, @"verify_render_pixels");
    if (const Status readback = gpu->read_texture(*target, pixels.data(), width * 4); !readback.ok())
        return finish(readback, @"verify_render_pixels");
    u32 visible = 0;
    for (usize offset = 0; offset < pixels.size(); offset += 4)
        visible += pixels[offset] > 8 || pixels[offset + 1] > 8 || pixels[offset + 2] > 8;
    metrics[@"nonblack_pixels"] = @(visible);
    if (!visible) return finish(Errc::InvalidState, @"black_render");
    return finish(OkStatus, @"offscreen_render");
#endif
}

using aurea::Command;
using aurea::CommandType;
using aurea::LayerId;
// Os tipos curtos do núcleo (core/Types.hpp): usá-los aqui deixa claro que a
// ponte não inventa largura nenhuma — é a mesma régua do motor.
using aurea::f32;
using aurea::f64;
using aurea::i64;
using aurea::u8;
using aurea::u32;
using aurea::u64;
using aurea::usize;

// =============================================================================
// Chaves dos dicionários. Os nomes são os do BridgePods / do DeviceReport.kt:
// a mesma informação tem o mesmo nome nas duas plataformas.
// =============================================================================
NSString* const AureaPerfPreviewFps     = @"previewFps";
NSString* const AureaPerfCpuMs          = @"cpuMs";
NSString* const AureaPerfGpuMs          = @"gpuMs";
NSString* const AureaPerfDecodeMs       = @"decodeMs";
NSString* const AureaPerfDrawCalls      = @"drawCalls";
NSString* const AureaPerfTriangles      = @"triangles";
NSString* const AureaPerfParticles      = @"particles";
NSString* const AureaPerfPipelines      = @"pipelines";
NSString* const AureaPerfShaders        = @"shaders";
NSString* const AureaPerfPassesExecuted = @"passesExecuted";
NSString* const AureaPerfPassesCulled   = @"passesCulled";
NSString* const AureaPerfDroppedFrames  = @"droppedFrames";
NSString* const AureaPerfGpuMemoryBytes = @"gpuMemoryBytes";
NSString* const AureaPerfCpuMemoryBytes = @"cpuMemoryBytes";
NSString* const AureaPerfDecoder        = @"decoder";
NSString* const AureaPerfGpuName        = @"gpuName";

NSString* const AureaLayerId            = @"id";
NSString* const AureaLayerKind          = @"kind";
NSString* const AureaLayerName          = @"name";
NSString* const AureaLayerStartFrame    = @"startFrame";
NSString* const AureaLayerEndFrame      = @"endFrame";
NSString* const AureaLayerOffsetFrames  = @"offsetFrames";
NSString* const AureaLayerOpacity       = @"opacity";
NSString* const AureaLayerFlags         = @"flags";
NSString* const AureaLayerEffectCount   = @"effectCount";
NSString* const AureaLayerMaskCount     = @"maskCount";
NSString* const AureaLayerKeyframeCount = @"keyframeCount";
NSString* const AureaLayerBlendMode     = @"blendMode";
NSString* const AureaLayerSelected      = @"selected";
NSString* const AureaLayerVisible       = @"visible";
NSString* const AureaLayerLocked        = @"locked";
NSString* const AureaLayerSolo          = @"solo";
NSString* const AureaLayerAnimated      = @"animated";
NSString* const AureaLayerThreeD        = @"threeD";
NSString* const AureaLayerLabel         = @"label";
NSString* const AureaLayerTrackId       = @"trackId";
NSString* const AureaLayerInlineEditable = @"inlineEditable";

NSString* const AureaKeyframeProperty      = @"property";
NSString* const AureaKeyframeEffectIndex   = @"effectIndex";
NSString* const AureaKeyframeTime          = @"time";
NSString* const AureaKeyframeValue         = @"value";
NSString* const AureaKeyframeInterpolation = @"interpolation";

NSString* const AureaDetailKind             = @"kind";
NSString* const AureaDetailStartFrame       = @"startFrame";
NSString* const AureaDetailEndFrame         = @"endFrame";
NSString* const AureaDetailPosition         = @"position";
NSString* const AureaDetailScale            = @"scale";
NSString* const AureaDetailRotation         = @"rotation";
NSString* const AureaDetailAnchor           = @"anchor";
NSString* const AureaDetailOpacity          = @"opacity";
NSString* const AureaDetailSkew             = @"skew";
NSString* const AureaDetailAnimatedMask     = @"animatedMask";
NSString* const AureaDetailKeyAtPlayhead    = @"keyAtPlayhead";
NSString* const AureaDetailSourceSize       = @"sourceSize";
NSString* const AureaDetailSourceFps        = @"sourceFps";
NSString* const AureaDetailEffectCount      = @"effectCount";
NSString* const AureaDetailMaskCount        = @"maskCount";
NSString* const AureaDetailLocalPlayhead    = @"localPlayhead";
NSString* const AureaDetailParentId         = @"parentId";
NSString* const AureaDetailAudioGain        = @"audioGain";
NSString* const AureaDetailAudioVolume      = @"audioVolume";
NSString* const AureaDetailAudioPan         = @"audioPan";
NSString* const AureaDetailAudioFlags       = @"audioFlags";
NSString* const AureaDetailSpeed            = @"speed";
NSString* const AureaDetailTimeFlags        = @"timeFlags";
NSString* const AureaDetailShape            = @"shape";
NSString* const AureaDetailCorners          = @"corners";
NSString* const AureaDetailParentAffine     = @"parentAffine";
NSString* const AureaDetailGeomFlags        = @"geomFlags";

NSString* const AureaCompositionId         = @"id";
NSString* const AureaCompositionName       = @"name";
NSString* const AureaCompositionWidth      = @"width";
NSString* const AureaCompositionHeight     = @"height";
NSString* const AureaCompositionFps        = @"fps";
NSString* const AureaCompositionDuration   = @"duration";
NSString* const AureaCompositionBackground = @"background";
NSString* const AureaCompositionSizeCap    = @"sizeCap";
NSString* const AureaCompositionDepth      = @"depth";

NSString* const AureaEffectId         = @"effectId";
NSString* const AureaEffectTypeId     = @"typeId";
NSString* const AureaEffectName       = @"name";
NSString* const AureaEffectCategory   = @"category";
NSString* const AureaEffectEnabled    = @"enabled";
NSString* const AureaEffectParamCount = @"paramCount";
NSString* const AureaEffectKnown      = @"known";
NSString* const AureaEffectRole       = @"role";   // Omega aparência: decoração de Borda e sombra (≠ 0)

NSString* const AureaParamIndex      = @"index";
NSString* const AureaParamType       = @"type";
NSString* const AureaParamLabel      = @"label";
NSString* const AureaParamUnit       = @"unit";
NSString* const AureaParamId         = @"id";
NSString* const AureaParamValue      = @"value";
NSString* const AureaParamDefault    = @"defaultValue";
NSString* const AureaParamMin        = @"min";
NSString* const AureaParamMax        = @"max";
NSString* const AureaParamHardMin    = @"hardMin";
NSString* const AureaParamHardMax    = @"hardMax";
NSString* const AureaParamAnimated   = @"animated";
NSString* const AureaParamEnumLabels = @"enumLabels";
NSString* const AureaParamSection       = @"section";
NSString* const AureaParamSectionId     = @"sectionId";
NSString* const AureaParamSectionLabel  = @"sectionLabel";
NSString* const AureaParamSectionToggle = @"sectionToggle";
NSString* const AureaParamSectionOpen   = @"sectionOpen";
NSString* const AureaParamTip           = @"tip";
// Omega efeitos (área 07, P0-1): apresentação da linha.
NSString* const AureaParamControl       = @"control";
NSString* const AureaParamStep          = @"step";
NSString* const AureaParamOrigin        = @"origin";
NSString* const AureaParamEnumStyle     = @"enumStyle";
NSString* const AureaParamRowFlags      = @"rowFlags";

NSString* const AureaExportRunning     = @"running";
NSString* const AureaExportFinished    = @"finished";
NSString* const AureaExportResult      = @"result";
NSString* const AureaExportFramesTotal = @"framesTotal";
NSString* const AureaExportFramesDone  = @"framesDone";
NSString* const AureaExportFps         = @"fps";
NSString* const AureaExportEtaSeconds  = @"etaSeconds";
NSString* const AureaExportFlags       = @"flags";
NSString* const AureaExportFailure     = @"failure";
NSString* const AureaExportMessage     = @"message";

// =============================================================================
// Helpers
// =============================================================================
namespace {

std::string to_std(NSString* _Nullable s) {
    return s ? std::string(s.UTF8String ? s.UTF8String : "") : std::string{};
}

NSString* to_ns(const std::string& s) {
    // Uma string do motor pode ter bytes inválidos (nome de arquivo vindo de
    // fora); o NSString devolve nil e um "crash de UI" viraria um motivo bobo.
    NSString* out = [NSString stringWithUTF8String:s.c_str()];
    if (out) return out;
    // 0.3.1: decodifica com perda (cada sequência quebrada vira U+FFFD) em vez
    // de devolver vazio — o relatório inteiro do After Effects sumia por um
    // byte. Texto válido segue pelo caminho de cima, igual a antes.
    const char* p = s.c_str();
    const size_t zero = s.find('\0');   // como o stringWithUTF8String: até o primeiro zero
    const size_t n = zero == std::string::npos ? s.size() : zero;
    std::string fixed;
    fixed.reserve(n + 8);
    size_t i = 0;
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(p[i]);
        if (c < 0x80) { fixed.push_back(static_cast<char>(c)); ++i; continue; }
        const size_t len = (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
        bool ok = len > 0 && i + len <= n;
        for (size_t k = 1; ok && k < len; ++k) ok = (static_cast<unsigned char>(p[i + k]) & 0xC0) == 0x80;
        if (ok) {
            // Sem formas longas, substitutos (D800–DFFF) nem acima de U+10FFFF.
            const unsigned char c1 = static_cast<unsigned char>(p[i + 1]);
            if (len == 2) ok = c >= 0xC2;
            else if (len == 3) ok = !(c == 0xE0 && c1 < 0xA0) && !(c == 0xED && c1 >= 0xA0);
            else ok = c <= 0xF4 && !(c == 0xF0 && c1 < 0x90) && !(c == 0xF4 && c1 >= 0x90);
        }
        if (ok) { fixed.append(p + i, len); i += len; }
        else { fixed += "\xEF\xBF\xBD"; ++i; }
    }
    out = [NSString stringWithUTF8String:fixed.c_str()];
    return out ? out : @"";
}

NSString* to_ns(const char* s) {
    if (!s) return @"";
    NSString* out = [NSString stringWithUTF8String:s];
    return out ? out : @"";
}

/// Handle empacotado da UI → LayerId do payload.
LayerId layer_of(long long packed) {
    return LayerId::unpack(static_cast<aurea::u64>(packed));
}

NSArray<NSNumber*>* floats_to_array(const float* v, NSUInteger n) {
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:n];
    for (NSUInteger i = 0; i < n; ++i) [out addObject:@(v[i])];
    return out;
}

/// Recorte de `u32` e `f32` num NSDictionary de uma linha de camada.
NSDictionary<NSString*, id>* layer_row_dict(const aurea::bridge::LayerRow& r, NSString* name) {
    using namespace aurea::bridge;
    const u32 flags = r.flags;
    return @{
        AureaLayerId:            @(r.id),
        AureaLayerKind:          @(r.kind),
        AureaLayerName:          name,
        AureaLayerStartFrame:    @(r.startFrame),
        AureaLayerEndFrame:      @(r.endFrame),
        AureaLayerOffsetFrames:  @(r.offsetFrames),
        AureaLayerOpacity:       @(r.opacity),
        AureaLayerFlags:         @(flags),
        AureaLayerEffectCount:   @(r.effectCount),
        AureaLayerMaskCount:     @(r.maskCount),
        AureaLayerKeyframeCount: @(r.keyframeCount),
        AureaLayerBlendMode:     @(r.blendMode),
        AureaLayerSelected:      @((flags & kLayerRowFlagSelected) != 0),
        AureaLayerVisible:       @((flags & kLayerRowFlagVisible) != 0),
        AureaLayerLocked:        @((flags & kLayerRowFlagLocked) != 0),
        AureaLayerSolo:          @((flags & kLayerRowFlagSolo) != 0),
        AureaLayerAnimated:      @((flags & kLayerRowFlagAnimated) != 0),
        AureaLayerThreeD:        @((flags & kLayerRowFlagThreeD) != 0),
        AureaLayerLabel:         @((flags & kLayerRowLabelMask) >> kLayerRowLabelShift),
        AureaLayerTrackId:       @(r.trackId),
    };
}

// Otimização geral: o dicionário de `-layerDetail:` (o mesmo para `-layerDetails:count:`,
// que lê várias camadas num lock só).
NSDictionary<NSString*, id>* layer_detail_dict(const aurea::bridge::LayerDetailPOD& d) {
    return @{
        AureaDetailKind:           @(d.kind),
        @"force2D":               @((d.flags & aurea::bridge::kLayerRowFlagForce2D) != 0),
        AureaDetailStartFrame:     @(d.startFrame),
        AureaDetailEndFrame:       @(d.endFrame),
        @"offsetFrames":          @(d.offsetFrames),
        @"sourceFrames":          @(d.sourceFrames),
        @"audioFadeIn":           @(d.audioFadeIn),
        @"audioFadeOut":          @(d.audioFadeOut),
        @"transitions":           @(d.reserved0),
        AureaDetailPosition:       floats_to_array(d.position, 3),
        AureaDetailScale:          floats_to_array(d.scale, 3),
        AureaDetailRotation:       floats_to_array(d.rotation, 3),
        AureaDetailAnchor:         floats_to_array(d.anchor, 3),
        AureaDetailOpacity:        @(d.opacity),
        AureaDetailSkew:           floats_to_array(d.skew, 2),
        AureaDetailAnimatedMask:   @(d.animatedMask),
        AureaDetailKeyAtPlayhead:  @(d.keyAtPlayheadMask),
        AureaDetailSourceSize:     @[@(d.sourceWidth), @(d.sourceHeight)],
        AureaDetailSourceFps:      @(d.sourceFps),
        AureaDetailEffectCount:    @(d.effectCount),
        AureaDetailMaskCount:      @(d.maskCount),
        AureaDetailLocalPlayhead:  @(d.localPlayhead),
        AureaDetailParentId:       @(d.parentId),
        AureaDetailAudioGain:      @(d.audioGain),
        AureaDetailAudioVolume:    @(d.audioVolume),
        AureaDetailAudioPan:       @(d.audioPan),
        AureaDetailAudioFlags:     @(d.audioFlags),
        AureaDetailSpeed:          @(d.speed),
        AureaDetailTimeFlags:      @(d.timeFlags),
        @"shapeTypePoints":        @(d.shapeTypePoints),
        AureaDetailShape:          @[@(d.shapeTypePoints), @(d.shapeFill), @(d.shapeStroke),
                                     @(d.shapeStrokeWidth), @(d.shapeCorner), @(d.shapeInner)],
        AureaDetailCorners:        floats_to_array(d.corners, 8),
        AureaDetailParentAffine:   floats_to_array(d.parentAffine, 6),
        AureaDetailGeomFlags:      @(d.geomFlags),
        // Transições da camada (+252): tipo de entrada bits 0..3, de saída 4..7,
        // quadros de entrada 8..19, de saída 20..31.
    };
}

// Otimização geral: o Swift lê estas linhas em bytes crus (LayerRowSnapshot e
// KeyframeSnapshot, AureaModel.swift). Os deslocamentos abaixo são os que ele usa.
static_assert(sizeof(aurea::bridge::LayerRow) == 72);
static_assert(offsetof(aurea::bridge::LayerRow, id) == 0);
static_assert(offsetof(aurea::bridge::LayerRow, kind) == 8);
static_assert(offsetof(aurea::bridge::LayerRow, startFrame) == 16);
static_assert(offsetof(aurea::bridge::LayerRow, endFrame) == 20);
static_assert(offsetof(aurea::bridge::LayerRow, opacity) == 24);
static_assert(offsetof(aurea::bridge::LayerRow, flags) == 28);
static_assert(offsetof(aurea::bridge::LayerRow, effectCount) == 32);
static_assert(offsetof(aurea::bridge::LayerRow, maskCount) == 36);
static_assert(offsetof(aurea::bridge::LayerRow, keyframeCount) == 40);
static_assert(offsetof(aurea::bridge::LayerRow, nameOffset) == 44);
static_assert(offsetof(aurea::bridge::LayerRow, nameLength) == 48);
static_assert(offsetof(aurea::bridge::LayerRow, blendMode) == 52);
static_assert(offsetof(aurea::bridge::LayerRow, offsetFrames) == 60);
static_assert(offsetof(aurea::bridge::LayerRow, trackId) == 64);
static_assert(offsetof(aurea::bridge::LayerRow, reserved0) == 68);
static_assert(aurea::bridge::kLayerRowNameBufferFull == 2u);
// Os bits de `flags` que `LayerRowSnapshot.decode` lê (os mesmos de `layer_row_dict`).
static_assert(aurea::bridge::kLayerRowFlagVisible == 1u << 0);
static_assert(aurea::bridge::kLayerRowFlagLocked == 1u << 1);
static_assert(aurea::bridge::kLayerRowFlagSolo == 1u << 2);
static_assert(aurea::bridge::kLayerRowFlagAnimated == 1u << 3);
static_assert(aurea::bridge::kLayerRowFlagSelected == 1u << 4);
static_assert(aurea::bridge::kLayerRowFlagThreeD == 1u << 5);
static_assert(aurea::bridge::kLayerRowLabelShift == 8 && aurea::bridge::kLayerRowLabelMask == 0xFu << 8);
static_assert(sizeof(aurea::bridge::KeyframeIndexRow) == 16);
static_assert(offsetof(aurea::bridge::KeyframeIndexRow, layerId) == 0);
static_assert(offsetof(aurea::bridge::KeyframeIndexRow, count) == 8);
static_assert(sizeof(aurea::bridge::KeyframeRow) == 28);
static_assert(offsetof(aurea::bridge::KeyframeRow, property) == 0);
static_assert(offsetof(aurea::bridge::KeyframeRow, effectIndex) == 4);
static_assert(offsetof(aurea::bridge::KeyframeRow, time) == 8);
static_assert(offsetof(aurea::bridge::KeyframeRow, value) == 12);
static_assert(offsetof(aurea::bridge::KeyframeRow, interpolation) == 16);
static_assert(offsetof(aurea::bridge::KeyframeRow, paramIndex) == 20);
static_assert(offsetof(aurea::bridge::KeyframeRow, timelineFlags) == 24);
static_assert(aurea::bridge::kKeyframeTimelineHidden == 1u);

NSDictionary<NSString*, id>* keyframe_row_dict(const aurea::bridge::KeyframeRow& k) {
    return @{
        AureaKeyframeProperty:      @(k.property),
        AureaKeyframeEffectIndex:   @(k.effectIndex),
        @"paramIndex":             @(k.paramIndex),
        AureaKeyframeTime:          @(k.time),
        AureaKeyframeValue:         @(k.value),
        AureaKeyframeInterpolation: @(k.interpolation),
        @"timelineVisible": @((k.timelineFlags & aurea::bridge::kKeyframeTimelineHidden) == 0),
    };
}

NSDictionary<NSString*, id>* effect_row_dict(const aurea::bridge::LayerEffectRow& e, NSString* name) {
    return @{
        AureaEffectId:         @(e.effectId),
        AureaEffectTypeId:     @(e.typeId),
        AureaEffectName:       name,
        AureaEffectEnabled:    @(e.enabled != 0),
        AureaEffectParamCount: @(e.paramCount),
        AureaEffectKnown:      @(e.known != 0),
        AureaEffectRole:       @(e.role),
    };
}

/// O blob de strings de uma consulta é uma concatenação; `offset`/`length`
/// recortam o pedaço de cada linha (o mesmo esquema do JNI).
NSString* slice(const std::vector<char>& blob, u32 offset, u32 length) {
    if (length == 0 || offset >= blob.size()) return @"";
    const usize len = std::min<usize>(length, blob.size() - offset);
    return [[NSString alloc] initWithBytes:blob.data() + offset length:len encoding:NSUTF8StringEncoding] ?: @"";
}

template <typename Query>
u32 read_layer_rows(std::vector<aurea::bridge::LayerRow>& rows, std::vector<char>& names, const Query& query) {
    constexpr usize kMaxNameBytes = 8 * 1024 * 1024;
    for (;;) {
        const u32 written = query(rows.data(), static_cast<u32>(rows.size()), names.data(), static_cast<u32>(names.size()));
        const bool growRows = written == rows.size() && rows.size() < 65536;
        const bool growNames = names.size() < kMaxNameBytes && std::any_of(rows.begin(), rows.begin() + written, [](const auto& row) {
            return (row.reserved0 & aurea::bridge::kLayerRowNameBufferFull) != 0;
        });
        if (!growRows && !growNames) return written;
        if (growRows) rows.resize(rows.size() * 2);
        if (growNames) names.resize(names.size() * 2);
    }
}

NSDictionary<NSString*, id>* param_row_dict(const aurea::bridge::EffectParamRow& p, const std::vector<char>& blob) {
    NSMutableArray<NSString*>* enums = [NSMutableArray array];
    if (p.enumLength > 0) {
        NSString* joined = slice(blob, p.enumOffset, p.enumLength);
        for (NSString* part in [joined componentsSeparatedByString:@"|"]) [enums addObject:part];
    }
    float value[4]{p.value[0], p.value[1], p.value[2], p.value[3]};
    float def[4]{p.defaultValue[0], p.defaultValue[1], p.defaultValue[2], p.defaultValue[3]};
    return @{
        @"flags":             @(p.flags),
        AureaParamIndex:      @(p.index),
        AureaParamType:       @(p.type),
        AureaParamLabel:      slice(blob, p.labelOffset, p.labelLength),
        AureaParamUnit:       slice(blob, p.unitOffset, p.unitLength),
        AureaParamId:         slice(blob, p.idOffset, p.idLength),
        AureaParamValue:      floats_to_array(value, 4),
        AureaParamDefault:    floats_to_array(def, 4),
        AureaParamMin:        @(p.minValue),
        AureaParamMax:        @(p.maxValue),
        AureaParamHardMin:    @(p.hardMin),
        AureaParamHardMax:    @(p.hardMax),
        AureaParamAnimated:   @(p.animated != 0),
        AureaParamEnumLabels: enums,
        AureaParamSection:       @(p.section),
        AureaParamSectionId:     slice(blob, p.sectionIdOffset, p.sectionIdLength),
        AureaParamSectionLabel:  slice(blob, p.sectionLabelOffset, p.sectionLabelLength),
        AureaParamSectionToggle: @(p.sectionToggle),
        AureaParamSectionOpen:   @((p.sectionFlags & aurea::bridge::kEffectSectionOpen) != 0),
        AureaParamTip:           slice(blob, p.tipOffset, p.tipLength),
        // Omega efeitos (P0-1): apresentação resolvida pelo motor.
        AureaParamControl:       @(p.control),
        AureaParamStep:          @(std::isfinite(p.step) && p.step > 0.0f ? p.step : 0.0f),
        AureaParamOrigin:        @(std::isfinite(p.origin) ? p.origin : 0.0f),
        AureaParamEnumStyle:     @(p.enumStyle),
        AureaParamRowFlags:      @(p.rowFlags),
    };
}

// Armazenamento (0.5.2): listas de caminhos entre Swift e o motor.
std::vector<std::string> aurea_storage_list(NSArray<NSString*>* _Nullable items) {
    std::vector<std::string> out;
    for (NSString* item in items ?: @[]) out.push_back(to_std(item));
    return out;
}
NSArray<NSString*>* aurea_storage_strings(const std::vector<std::string>& items) {
    NSMutableArray<NSString*>* out = [NSMutableArray arrayWithCapacity:items.size()];
    for (const auto& item : items) [out addObject:to_ns(item)];
    return out;
}
} // namespace

// =============================================================================
// =============================================================================
// AureaHyper (0.3.2) — aurea/hyper/Hyper.hpp. A receita: NSArray de 13 números
// na ordem do Android (HyperRecipe.pack(); aurea_jni.cpp hyper_recipe_from).
// =============================================================================
namespace {
bool hyper_recipe_from(NSArray<NSNumber*>* packed, aurea::hyper::Recipe& r) {
    if (![packed isKindOfClass:NSArray.class] || packed.count < 13) return false;
    double v[13]{};
    for (NSUInteger i = 0; i < 13; ++i) {
        id n = packed[i];
        const double x = [n isKindOfClass:NSNumber.class] ? [(NSNumber*)n doubleValue] : 0.0;
        v[i] = std::isfinite(x) ? x : 0.0;
    }
    auto on = [](double x) { return x >= 0.5; };
    r = aurea::hyper::Recipe{};
    r.upscale = static_cast<uint32_t>(std::clamp(v[0], 0.0, 8.0));
    r.upscaleMode = static_cast<aurea::hyper::UpscaleMode>(std::lround(std::clamp(v[1], 0.0, 2.0)));
    r.denoise = static_cast<float>(std::clamp(v[2], 0.0, 1.0));
    r.deblock = on(v[3]);
    r.deinterlace = static_cast<uint8_t>(std::clamp(v[4], 0.0, 2.0));
    r.face = on(v[5]);
    r.faceStrength = static_cast<float>(std::clamp(v[6], 0.0, 1.0));
    r.targetFps = std::clamp(v[7], 0.0, 240.0);
    r.slowMotion = static_cast<uint32_t>(std::clamp(v[8], 1.0, 8.0));
    r.stabilize = on(v[9]);
    r.stabilizeStrength = static_cast<float>(std::clamp(v[10], 0.0, 1.0));
    r.stabilizeToKeyframes = on(v[11]);
    r.path = static_cast<aurea::hyper::Path>(std::clamp(static_cast<int>(v[12]), 0, 3));
    r = aurea::hyper::sanitize(r);   // a faixa válida é do motor
    return true;
}

typedef NSArray<NSNumber*>* _Nullable (^AureaHyperFaceBlock)(NSData* rgb, uint32_t width, uint32_t height,
                                                              uint32_t stride, uint32_t maxBoxes);
std::mutex g_hyperFaceMutex;
AureaHyperFaceBlock g_hyperFaceBlock = nil;

/// A etapa Face chama na thread do grafo; o bloco (Vision, HyperPlatform.swift)
/// devolve 17 números por rosto. Nada de exceção atravessando o noexcept.
uint32_t ios_hyper_face_detector(void*, const uint8_t* rgb, uint32_t width, uint32_t height, uint32_t stride,
                                 aurea::hyper::FaceBox* boxes, uint32_t maxBoxes) noexcept {
    if (!rgb || !boxes || maxBoxes == 0 || width < 16 || height < 16 || stride < width * 3) return 0;
    AureaHyperFaceBlock block = nil;
    {
        std::lock_guard<std::mutex> lock(g_hyperFaceMutex);
        block = g_hyperFaceBlock;
    }
    if (!block) return 0;
    uint32_t found = 0;
    // Sem @try: o alvo compila com -fno-exceptions (ver AureaJSON.mm). O bloco
    // valida tudo o que lê; nada aqui lança.
    @autoreleasepool {
        NSData* data = [NSData dataWithBytesNoCopy:const_cast<uint8_t*>(rgb) length:static_cast<NSUInteger>(stride) * height
                                      freeWhenDone:NO];
        NSArray<NSNumber*>* values = block(data, width, height, stride, maxBoxes);
        const NSUInteger n = [values isKindOfClass:NSArray.class] ? values.count / 17 : 0;
        for (NSUInteger i = 0; i < n && found < maxBoxes; ++i) {
            float f[17];
            bool ok = true;
            for (NSUInteger k = 0; k < 17; ++k) {
                id x = values[i * 17 + k];
                f[k] = [x isKindOfClass:NSNumber.class] ? [(NSNumber*)x floatValue] : NAN;
                if (!std::isfinite(f[k])) ok = false;
            }
            if (!ok || f[2] <= 0.0f || f[3] <= 0.0f) continue;
            aurea::hyper::FaceBox& b = boxes[found++];
            b = aurea::hyper::FaceBox{};
            b.x = f[0]; b.y = f[1]; b.width = f[2]; b.height = f[3];
            b.confidence = std::clamp(f[4], 0.0f, 1.0f);
            b.yawDegrees = f[5];
            b.hasLandmarks = f[6] >= 0.5f;
            for (int k = 0; k < 10; ++k) b.landmarks[k] = f[7 + k];
        }
    }
    return found;
}

std::atomic<bool> g_hyperNpuAvailable{false};
} // namespace

/// AureaBridge.mm lê ao montar o EngineConfig (hyperNpuAvailable).
bool aurea_ios_hyper_npu_available() noexcept { return g_hyperNpuAvailable.load(std::memory_order_acquire); }


// 0.3.4 plugins: o fetch dos scripts NÃO segue redirecionamento (o domínio
// conferido pelo motor é o domínio contatado). Um 3xx volta ao script como está.
@interface AureaPluginNoRedirect : NSObject <NSURLSessionTaskDelegate>
@end
@implementation AureaPluginNoRedirect
- (void)URLSession:(NSURLSession*)session task:(NSURLSessionTask*)task willPerformHTTPRedirection:(NSHTTPURLResponse*)response
        newRequest:(NSURLRequest*)request completionHandler:(void (^)(NSURLRequest* _Nullable))completionHandler {
    completionHandler(nil);
}
@end

// =============================================================================
//  Remover fundo, modelo "Pessoa" (0.4.5): o segmentador NATIVO que o motor
//  chama no worker dele (ai::bg_set_native_segmenter). Vision
//  VNGeneratePersonSegmentationRequest (iOS 15+, qualidade "accurate": a análise
//  é em segundo plano). A máscara sai na grade do motor (outSize², o quadro
//  inteiro), por amostragem bilinear. Falha = o motor usa o modelo embutido.
// =============================================================================
namespace {
bool aurea_vision_person_segment(void*, uint32_t model, const uint8_t* rgb, uint32_t width, uint32_t height,
                                 uint32_t outSize, float* out) {
    if (model != aurea::ai::kBgModelPerson || !rgb || !width || !height || !outSize || !out) return false;
    @autoreleasepool {
        CVPixelBufferRef frame = nullptr;
        NSDictionary* attributes = @{ (id)kCVPixelBufferIOSurfacePropertiesKey: @{} };
        if (CVPixelBufferCreate(kCFAllocatorDefault, width, height, kCVPixelFormatType_32BGRA,
                                (__bridge CFDictionaryRef)attributes, &frame) != kCVReturnSuccess || !frame) return false;
        CVPixelBufferLockBaseAddress(frame, 0);
        uint8_t* base = static_cast<uint8_t*>(CVPixelBufferGetBaseAddress(frame));
        const size_t stride = CVPixelBufferGetBytesPerRow(frame);
        if (base) {
            for (uint32_t y = 0; y < height; ++y) {
                const uint8_t* s = rgb + static_cast<size_t>(y) * width * 3;
                uint8_t* d = base + static_cast<size_t>(y) * stride;
                for (uint32_t x = 0; x < width; ++x) {
                    d[x * 4] = s[x * 3 + 2]; d[x * 4 + 1] = s[x * 3 + 1]; d[x * 4 + 2] = s[x * 3]; d[x * 4 + 3] = 255;
                }
            }
        }
        CVPixelBufferUnlockBaseAddress(frame, 0);
        if (!base) { CVPixelBufferRelease(frame); return false; }
        VNGeneratePersonSegmentationRequest* request = [[VNGeneratePersonSegmentationRequest alloc] init];
        request.qualityLevel = VNGeneratePersonSegmentationRequestQualityLevelAccurate;
        request.outputPixelFormat = kCVPixelFormatType_OneComponent8;
        VNImageRequestHandler* handler = [[VNImageRequestHandler alloc] initWithCVPixelBuffer:frame options:@{}];
        NSError* error = nil;
        const BOOL performed = [handler performRequests:@[request] error:&error];
        CVPixelBufferRelease(frame);
        if (!performed) return false;
        VNPixelBufferObservation* observation = request.results.firstObject;
        CVPixelBufferRef mask = observation ? observation.pixelBuffer : nullptr;
        if (!mask || CVPixelBufferGetPixelFormatType(mask) != kCVPixelFormatType_OneComponent8) return false;
        CVPixelBufferLockBaseAddress(mask, kCVPixelBufferLock_ReadOnly);
        const uint8_t* m = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(mask));
        const size_t mw = CVPixelBufferGetWidth(mask), mh = CVPixelBufferGetHeight(mask);
        const size_t ms = CVPixelBufferGetBytesPerRow(mask);
        const bool ok = m && mw && mh;
        if (ok) {
            auto at = [&](size_t x, size_t y) { return m[std::min(y, mh - 1) * ms + std::min(x, mw - 1)] * (1.0f / 255.0f); };
            for (uint32_t gy = 0; gy < outSize; ++gy) {
                const float fy = std::max(0.0f, (gy + 0.5f) * static_cast<float>(mh) / outSize - 0.5f);
                const size_t y0 = static_cast<size_t>(fy);
                const float ty = fy - static_cast<float>(y0);
                for (uint32_t gx = 0; gx < outSize; ++gx) {
                    const float fx = std::max(0.0f, (gx + 0.5f) * static_cast<float>(mw) / outSize - 0.5f);
                    const size_t x0 = static_cast<size_t>(fx);
                    const float tx = fx - static_cast<float>(x0);
                    const float top = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * tx;
                    const float bottom = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * tx;
                    out[static_cast<size_t>(gy) * outSize + gx] = top + (bottom - top) * ty;
                }
            }
        }
        CVPixelBufferUnlockBaseAddress(mask, kCVPixelBufferLock_ReadOnly);
        return ok;
    }
}
} // namespace

@implementation AureaEngine {
    CAMetalLayer* _surfaceLayer;
    std::unique_ptr<aurea::ios::Host> _host;
    aurea::ios::Batch _batch;
    NSString* _cacheDirectory;
    NSString* _documentsDirectory;
    NSString* _lastImportError;
    aurea::scene3d::ImportProgress _importProgress;   ///< o import 3D em curso (um por vez)
#if DEBUG
    NSDictionary<NSString*, id>* _lastCaptureDiagnostics;
#endif
}

- (float)clampPinchFactor:(float)factor scaleX:(float)x scaleY:(float)y scaleZ:(float)z threeD:(BOOL)threeD {
    return aurea::clamp_pinch_factor(factor, x, y, z, threeD);
}

- (float)clampPinchFactor3D:(float)factor kind:(int)kind scaleX:(float)x scaleY:(float)y scaleZ:(float)z {
    return aurea::clamp_pinch_factor_3d(factor, aurea::Vec3{x, y, z}, aurea::scale_z_follows_x(static_cast<aurea::LayerKind>(kind)));
}

- (NSArray<NSNumber*>*)gestureScale3D:(int)kind scaleX:(float)x scaleY:(float)y scaleZ:(float)z axis:(int)axis factor:(float)factor {
    const aurea::Vec3 s = aurea::gesture_scale_3d(aurea::Vec3{x, y, z}, axis, factor,
                                                  aurea::scale_z_follows_x(static_cast<aurea::LayerKind>(kind)));
    return @[@(s.x), @(s.y), @(s.z)];
}

- (instancetype)initWithCacheDirectory:(NSString*)cacheDirectory
                    documentsDirectory:(NSString*)documentsDirectory {
    self = [super init];
    if (self) {
        _cacheDirectory = [cacheDirectory copy] ?: @"";
        _documentsDirectory = [documentsDirectory copy] ?: @"";
        _lastImportError = @"";
        // Remover fundo: o modelo "Pessoa" usa o Vision (registrado uma vez).
        static dispatch_once_t visionOnce;
        dispatch_once(&visionOnce, ^{ aurea::ai::bg_set_native_segmenter(&aurea_vision_person_segment, nullptr); });
    }
    return self;
}

- (void)dealloc {
    // Sem `stop` explícito o motor morre aqui — e morrer aqui é seguro: o Host
    // derruba o Engine antes do backend (a ordem que importa).
    if (_host) _host->shutdown();
}

- (aurea::Engine*)engine {
    return _host ? _host->engine() : nullptr;
}

- (int32_t)startPreRender:(int32_t)direction {
    auto* e = self.engine;
    return e ? e->start_prerender(direction < 0 ? -1 : 1).raw()
             : static_cast<int32_t>(aurea::Errc::InvalidState);
}

- (void)cancelPreRender {
    if (auto* e = self.engine) e->cancel_prerender();
}

- (int32_t)startGroupPreRender:(int64_t)layer direction:(int32_t)direction {
    auto* e = self.engine;
    return e ? e->start_prerender(direction < 0 ? -1 : 1, static_cast<aurea::u64>(layer)).raw()
             : static_cast<int32_t>(aurea::Errc::InvalidState);
}

- (NSArray<NSNumber*>*)preRenderProgress {
    auto* e = self.engine;
    if (!e) return @[];
    const auto p = e->query_prerender_progress();
    return @[@(p.running), @(p.complete), @(p.framesDone), @(p.framesTotal),
             @(p.width), @(p.height), @(p.direction), @(p.error), @(p.diskBytes), @(p.residentBytes),
             @(p.firstFrame), @(p.endFrame), @(p.divisor), @(p.dirtySegments)];
}

// --- Pre Render & Pre Export (1.0.2) -------------------------------------------
- (BOOL)preRenderRangeAction:(int32_t)action {
    auto* e = self.engine;
    return e && action >= 0 && e->prerender_range_action(static_cast<aurea::u32>(action)) ? YES : NO;
}

- (NSArray<NSNumber*>*)preRenderRange {
    auto* e = self.engine;
    if (!e) return @[];
    const auto r = e->query_prerender_range();
    return @[@(r.in), @(r.out), @(r.effectiveIn), @(r.effectiveOut), @(r.loop), @(r.divisor), @(r.fps)];
}

- (void)setPreRenderLoop:(BOOL)on {
    if (auto* e = self.engine) e->set_prerender_loop(on == YES);
}

- (void)setPreRenderQuality:(int32_t)divisor {
    if (auto* e = self.engine) e->set_prerender_quality(divisor > 0 ? static_cast<aurea::u32>(divisor) : 0u);
}

- (NSArray<NSNumber*>*)preRenderFit:(int32_t)divisor mode:(int32_t)mode {
    auto* e = self.engine;
    if (!e) return @[];
    const auto f = e->query_prerender_fit(divisor > 0 ? static_cast<aurea::u32>(divisor) : 0u, mode > 0 ? 1u : 0u);
    return @[@(f.width), @(f.height), @(f.divisor), @(f.mode), @(f.fps), @(f.fitsSeconds), @(f.rangeSeconds),
             @(f.bytesPerSecond), @(f.availableBytes), @(f.rangeBytes), @(f.fits)];
}

- (int32_t)startPreRenderRange:(int32_t)divisor {
    auto* e = self.engine;
    return e ? e->start_prerender_range(divisor > 0 ? static_cast<aurea::u32>(divisor) : 0u).raw()
             : static_cast<int32_t>(aurea::Errc::InvalidState);
}

- (int32_t)startPreExport:(int32_t)divisor {
    auto* e = self.engine;
    return e ? e->start_preexport(divisor > 0 ? static_cast<aurea::u32>(divisor) : 0u).raw()
             : static_cast<int32_t>(aurea::Errc::InvalidState);
}

- (void)cancelPreExport {
    if (auto* e = self.engine) e->cancel_preexport();
}

- (NSArray<NSNumber*>*)preExportStatus {
    auto* e = self.engine;
    if (!e) return @[];
    const auto s = e->query_preexport();
    return @[@(s.running), @(s.complete), @(s.stale), @(s.framesDone), @(s.framesTotal), @(s.in), @(s.out),
             @(s.width), @(s.height), @(s.divisor), @(s.dirtySegments), @(s.fps), @(s.bytes), @(s.error)];
}

- (NSString*)preExportPath {
    auto* e = self.engine;
    if (!e) return @"";
    const auto s = e->query_preexport();
    return s.complete ? ([NSString stringWithUTF8String:s.path] ?: @"") : @"";
}

- (NSArray<NSNumber*>*)preRenderDirty:(int32_t)mode {
    auto* e = self.engine;
    if (!e) return @[];
    aurea::i64 pairs[64 * 2]{};
    const aurea::u32 n = std::min<aurea::u32>(64, e->query_prerender_dirty(mode > 0 ? 1u : 0u, pairs, 64));
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:n * 2];
    for (aurea::u32 i = 0; i < n * 2; ++i) [out addObject:@(pairs[i])];
    return out;
}

- (int64_t)preExportDiskBytes {
    auto* e = self.engine;
    return e ? static_cast<int64_t>(e->preexport_disk_bytes()) : 0;
}

// =============================================================================
// Ciclo de vida
// =============================================================================
- (BOOL)running {
    return _host && _host->initialized();
}

- (BOOL)startWithDevice:(id<MTLDevice>)device
            refreshRate:(double)refreshRate
                  debug:(BOOL)debug
                  error:(NSString* _Nullable* _Nullable)error {
    if (_host && _host->initialized()) return YES;

    _host = std::make_unique<aurea::ios::Host>();
    if (!_host) {
        if (error) *error = @"sem memoria para a ponte";
        return NO;
    }
    const aurea::Status s = _host->initialize(to_std(_cacheDirectory), to_std(_documentsDirectory),
                                              (__bridge void*)device,
                                              static_cast<float>(refreshRate), debug != NO);
    if (!s.ok()) {
        if (error) *error = to_ns(std::string(_host->last_error()));
        _host.reset();
        return NO;
    }
    // Plugins de efeito: Documents/Plugins. O motor lê e registra o que houver.
    if (auto* e = self.engine) {
        NSString* plugins = [_documentsDirectory stringByAppendingPathComponent:@"Plugins"];
        e->set_plugin_directory(to_std(plugins).c_str());
    }
    return YES;
}

- (void)stop {
    if (!_host) return;
    _batch.clear();
    _host->shutdown();
    _host.reset();
}

- (void)suspend {
    if (auto* e = self.engine) (void)e->suspend();
}

- (void)resume {
    if (auto* e = self.engine) (void)e->resume();
}

- (void)invalidate {
    if (_host) _host->invalidate();
}

- (int64_t)trimMemory:(int32_t)level {
    auto* e = self.engine;
    return e ? static_cast<int64_t>(e->trim_memory(level).total) : 0;
}

- (void)reportMemoryHeadroom:(uint64_t)available critical:(uint64_t)critical lowMemory:(BOOL)lowMemory {
    if (auto* e = self.engine) e->report_memory_headroom(available, critical, lowMemory != NO);
}

- (uint64_t)availableMemoryBytes {
    return aurea::ios::process_memory_headroom();
}

- (void)setThermalLevel:(uint32_t)level throttling:(BOOL)throttling {
    if (auto* e = self.engine) e->set_thermal(level, throttling != NO);
}

// 0.5.3: o degrau do orçamento de memória do export (o app o guarda entre
// execuções; ver AureaModel.ExportMemoryStep). Só repassa ao motor.
- (void)setExportMemoryStep:(uint32_t)step {
    if (auto* e = self.engine) e->set_export_memory_step(step);
}

- (NSString*)deviceSummary {
    auto* e = self.engine;
    if (!e) return @"";
    const aurea::DeviceCapabilities& caps = e->caps();
    std::string s = caps.gpu().deviceName;
    if (!caps.gpu().driverVersion.empty()) s += " · " + caps.gpu().driverVersion;
    if (s.empty()) s = "GPU nao identificada";
    return to_ns(s);
}

// =============================================================================
// Superfície
// =============================================================================
- (BOOL)attachMetalLayer:(CAMetalLayer*)layer width:(int)width height:(int)height {
    if (!_host) return NO;
    // `SurfaceDesc::nativeWindow` é o CAMetalLayer* no iOS. O layer é da VIEW:
    // o motor só o usa enquanto a view existir, e o `detachSurface` espera a
    // GPU largá-lo antes de a view morrer.
    if (!_host->attach_surface((__bridge void*)layer, static_cast<aurea::u32>(width),
                              static_cast<aurea::u32>(height))) return NO;
    _surfaceLayer = layer;
    return YES;
}

- (void)detachSurface {
    if (_host) _host->detach_surface();
    _surfaceLayer = nil;
}

// SwiftUI may mount the replacement preview before dismantling the old one.
// A stale view must never detach or resize the replacement's surface.
- (void)detachMetalLayer:(CAMetalLayer*)layer {
    if (_surfaceLayer == layer) [self detachSurface];
}
- (void)resizeMetalLayer:(CAMetalLayer*)layer width:(int)width height:(int)height {
    if (_surfaceLayer == layer) [self resizeSurfaceWidth:width height:height];
}

- (void)resizeSurfaceWidth:(int)width height:(int)height {
    if (_host) _host->resize_surface(static_cast<aurea::u32>(width), static_cast<aurea::u32>(height));
}

- (BOOL)hasSurface {
    return _host && _host->has_surface();
}

- (void)requestRender {
    if (_host) _host->request_render();
}

- (void)wakeRender {
    if (_host) _host->wake_render();
}

// =============================================================================
// Estado
// =============================================================================
// Real camera session: no edit/playback logic belongs to this transport.
- (BOOL)realCameraStart:(long long)layer {
    auto* e = self.engine;
    return e && e->real_camera_start(static_cast<aurea::u64>(layer)).ok();
}

- (BOOL)realCameraRecord:(BOOL)recording {
    auto* e = self.engine;
    const bool accepted = e && e->real_camera_record(recording).ok();
    if (accepted) [self wakeRender];
    return accepted;
}

- (BOOL)realCameraSample:(simd_float4x4)pose timestampNs:(uint64_t)timestampNs
             positional:(BOOL)positional sensitivity:(float)sensitivity inverted:(BOOL)inverted {
    auto* e = self.engine;
    if (!e) return NO;
    static_assert(sizeof(simd_float4x4) == sizeof(float) * 16);
    float values[16];
    std::memcpy(values, &pose, sizeof(values));
    return e->real_camera_sample(values, timestampNs, positional, sensitivity, inverted).ok();
}

- (BOOL)realCameraHold {
    auto* e = self.engine;
    const bool accepted = e && e->real_camera_hold().ok();
    if (accepted) [self wakeRender];
    return accepted;
}

- (BOOL)realCameraWalk:(float)speed depth:(float)depth {
    auto* e = self.engine;
    return e && e->real_camera_walk(speed, depth).ok();
}

- (BOOL)realCameraRecenter {
    auto* e = self.engine;
    const bool accepted = e && e->real_camera_recenter().ok();
    if (accepted) [self wakeRender];
    return accepted;
}

- (void)realCameraStop {
    if (auto* e = self.engine) e->real_camera_stop();
    [self wakeRender];
}

- (NSArray<NSNumber*>*)realCameraStatus {
    auto* e = self.engine;
    if (!e) return @[@NO, @NO, @(-1), @NO];
    const auto status = e->real_camera_status();
    return @[@(status.active), @(status.recording), @(status.lastFrame), @(status.positional)];
}

- (BOOL)readStatus:(AureaStatus*)out {
    auto* e = self.engine;
    if (!e || !out) return NO;
    aurea::bridge::EngineStatusPOD pod;
    e->fill_status(pod);
    out->state               = pod.state;
    out->lastError           = pod.lastError;
    out->modelRevision       = pod.modelRevision;
    out->thumbnailGeneration = pod.thumbnailGeneration;
    out->compFps             = pod.compFps;
    out->compWidth           = pod.compWidth;
    out->compHeight          = pod.compHeight;
    out->currentFps          = pod.currentFps;
    out->averageFrameMs      = pod.averageFrameMs;
    out->gpuMs               = pod.gpuMs;
    out->cpuMs               = pod.cpuMs;
    out->decodeMs            = pod.decodeMs;
    out->previewWidth        = pod.previewWidth;
    out->previewHeight       = pod.previewHeight;
    out->previewNumerator    = pod.previewNumerator;
    out->previewDenominator  = pod.previewDenominator;
    out->previewAuto         = pod.previewAuto;
    out->previewBufferStatus = pod.previewBufferStatus;
    out->playhead            = pod.playhead;
    out->duration            = pod.duration;
    out->playing             = pod.playing;
    out->layerCount          = pod.layerCount;
    out->selectedCount       = pod.selectedCount;
    out->canUndo             = pod.canUndo;
    out->canRedo             = pod.canRedo;
    out->dirty               = pod.dirty;
    out->recoveryAvailable   = pod.recoveryAvailable;
    out->droppedFrames       = pod.droppedFrames;
    out->gpuMemoryBytes      = pod.gpuMemoryBytes;
    out->cpuMemoryBytes      = pod.cpuMemoryBytes;
    return YES;
}

- (uint32_t)localAiStatus { auto* e = self.engine; return e ? e->local_ai_status() : 0; }

- (NSArray<NSNumber*>*)previewBufferRanges {
    auto* e = self.engine;
    if (!e) return @[];
    // Up to kPreviewCacheMaxFrames disjoint ranges (300 frames, 10 s at 30 fps).
    aurea::i64 pairs[aurea::kPreviewCacheMaxFrames * 2]{};
    const aurea::u32 count = std::min<aurea::u32>(aurea::kPreviewCacheMaxFrames,
        e->copy_preview_buffer_ranges(pairs, aurea::kPreviewCacheMaxFrames));
    NSMutableArray<NSNumber*>* result = [NSMutableArray arrayWithCapacity:count * 2];
    for (aurea::u32 i = 0; i < count * 2; ++i) [result addObject:@(pairs[i])];
    return result;
}

- (NSDictionary<NSString*, id>*)perf {
    auto* e = self.engine;
    if (!e) return @{};
    aurea::bridge::PerfPOD p;
    e->fill_perf(p);
    aurea::bridge::TelemetryPOD t;
    e->fill_telemetry(t);
    task_vm_info_data_t vm{};
    mach_msg_type_number_t vmCount = TASK_VM_INFO_COUNT;
    const bool haveFootprint = task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&vm), &vmCount) == KERN_SUCCESS;
    return @{
        @"processFootprintAvailable": @(haveFootprint),
        @"processFootprintBytes": @(haveFootprint ? vm.phys_footprint : 0),
        @"decoder": to_ns(std::string(p.decoder)), @"gpuName": to_ns(std::string(p.gpuName)),
        @"gpuAllocations": @(p.gpuAllocations),
        @"gpuReservedBytes": @(p.gpuReservedBytes),
        @"scene3dBytes": @(p.scene3dBytes),
        @"memoryBudgetMB": @(p.memoryBudgetMB),
        @"heavyScale": @(p.heavyScale),
        @"audioOutputOpen": @(p.audioOutputOpen),
        @"audioMissingBlocks": @(p.audioMissingBlocks),
        @"audioUnderruns": @(p.audioUnderruns),
        @"audioOutputMs": @(p.audioOutputMs),
        @"audioQueuedMs": @(p.audioQueuedMs),
        @"maskCacheMisses": @(p.maskCacheMisses),
        @"maskCacheHits": @(p.maskCacheHits),
        @"flowCacheMisses": @(p.flowCacheMisses),
        @"flowCacheHits": @(p.flowCacheHits),
        @"activeEffects": @(p.activeEffects),
        @"particles": @(p.particles),
        @"culled3D": @(p.culled3D),
        @"triangles3D": @(p.triangles3D),
        @"draws3D": @(p.draws3D),
        @"drawCalls": @(p.drawCalls),
        @"cpuRecordMs": @(p.cpuRecordMs),
        @"cpuPrepareMs": @(p.cpuPrepareMs),
        @"pacingSamples": @(p.pacingSamples),
        @"pacingStdMs": @(p.pacingStdMs),
        @"pacingP99Ms": @(p.pacingP99Ms),
        @"pacingP95Ms": @(p.pacingP95Ms),
        @"pacingP50Ms": @(p.pacingP50Ms),
        @"thermal": @(p.thermal),
        @"layersRendered": @(p.layersRendered),
        @"staleFrames": @(p.staleFrames),
        @"coalesced": @(p.coalesced),
        @"seeks": @(p.seeks),
        @"gpuTimers": @(p.gpuTimers),
        @"hardwareDecoder": @(p.hardwareDecoder),
        @"zeroCopy": @(p.zeroCopy),
        @"pipelinesTotal": @(p.pipelinesTotal),
        @"pipelineCompilesLive": @(p.pipelineCompilesLive),
        @"aliasedTextures": @(p.aliasedTextures),
        @"physicalTextures": @(p.physicalTextures),
        @"transientTextures": @(p.transientTextures),
        @"texturesCreated": @(p.texturesCreated),
        @"passesCulled": @(p.passesCulled),
        @"passesExecuted": @(p.passesExecuted),
        @"transientBytes": @(p.transientBytes),
        @"gpuMemoryBytes": @(p.gpuMemoryBytes),
        @"ramBytes": @(p.ramBytes),
        @"decodedCacheBytes": @(p.decodedCacheBytes),
        @"decodedCacheFrames": @(p.decodedCacheFrames),
        @"previewHeight": @(p.previewHeight),
        @"previewWidth": @(p.previewWidth),
        @"renderAuto": @(p.renderAuto),
        @"renderScaleDen": @(p.renderScaleDen),
        @"renderScaleNum": @(p.renderScaleNum),
        @"droppedRecent": @(p.droppedRecent),
        @"droppedFrames": @(p.droppedFrames),
        @"frameBudgetMs": @(p.frameBudgetMs),
        @"lastSeekMs": @(p.lastSeekMs),
        @"acquireMs": @(p.acquireMs),
        @"presentMs": @(p.presentMs),
        @"outputMs": @(p.outputMs),
        @"compositeMs": @(p.compositeMs),
        @"glowMs": @(p.glowMs),
        @"blurMs": @(p.blurMs),
        @"effectsMs": @(p.effectsMs),
        @"colorConvMs": @(p.colorConvMs),
        @"decodeMs": @(p.decodeMs),
        @"gpuFrameMs": @(p.gpuFrameMs),
        @"cpuFrameMs": @(p.cpuFrameMs),
        @"previewFps": @(p.previewFps),
        AureaPerfPreviewFps:     @(p.previewFps),
        AureaPerfCpuMs:          @(p.cpuFrameMs),
        AureaPerfGpuMs:          @(p.gpuFrameMs),
        AureaPerfDecodeMs:       @(p.decodeMs),
        AureaPerfDrawCalls:      @(p.drawCalls),
        AureaPerfTriangles:      @(p.triangles3D),
        AureaPerfParticles:      @(p.particles),
        AureaPerfPipelines:      @(p.pipelinesTotal),
        AureaPerfShaders:        @(t.shaderCount),
        AureaPerfPassesExecuted: @(p.passesExecuted),
        AureaPerfPassesCulled:   @(p.passesCulled),
        AureaPerfDroppedFrames:  @(p.droppedFrames),
        AureaPerfGpuMemoryBytes: @(p.gpuMemoryBytes),
        AureaPerfCpuMemoryBytes: @(p.ramBytes),
        AureaPerfDecoder:        to_ns(p.decoder),
        AureaPerfGpuName:        to_ns(p.gpuName),
    };
}

#if DEBUG
- (NSDictionary<NSString*, id>*)renderDiagnostics {
    auto* e = self.engine;
    if (!e) return @{ @"engineRunning": @NO, @"capture": _lastCaptureDiagnostics ?: @{} };
    const aurea::EngineStatus status = e->read_status();
    const aurea::EngineTelemetry telemetry = e->read_telemetry();
    return @{
        @"engineRunning": @(self.running), @"hasSurface": @(self.hasSurface),
        @"state": @(static_cast<int32_t>(status.state)),
        @"lastError": @(static_cast<int32_t>(status.lastError)),
        @"lastErrorName": to_ns(std::string(aurea::to_string(status.lastError))),
        @"lastErrorDetail": to_ns(status.lastErrorDetail),
        @"frameIndex": @(telemetry.frame.frameIndex),
        @"shaderCount": @(telemetry.shaderCount),
        @"pipelineCount": @(telemetry.pipelineCount),
        @"shaderFailures": @(telemetry.shaderFailures),
        @"passesExecuted": @(telemetry.frame.passesExecuted),
        @"drawCalls": @(telemetry.frame.drawCalls),
        @"layersRendered": @(telemetry.frame.layersRendered),
        @"capture": _lastCaptureDiagnostics ?: @{}, @"perf": [self perf]
    };
}
#endif

- (NSDictionary<NSString*, NSNumber*>*)deviceReport {
    auto* e = self.engine;
    if (!e) return @{};
    i64 report[aurea::kDeviceReportSlots];
    aurea::write_device_report(e->caps(), report);
    // Os mesmos nomes do DeviceReport.kt: o mesmo número tem o mesmo nome nos
    // dois sistemas.
    return @{
        @"totalCores":         @(report[0]),
        @"performanceCores":   @(report[1]),
        @"efficiencyCores":    @(report[2]),
        @"totalMemoryMb":      @(report[3]),
        @"availableMemoryMb":  @(report[4]),
        @"budgetMb":           @(report[5]),
        @"maxTexture":         @(report[6]),
        @"maxPreviewWidth":    @(report[7]),
        @"maxPreviewHeight":   @(report[8]),
        @"maxExportWidth":     @(report[9]),
        @"maxExportHeight":    @(report[10]),
        @"decodeParallelism":  @(report[11]),
        @"workers":            @(report[12]),
        @"initialScale":       @(report[13]),
        @"tier":               @(report[14]),
        @"limit":              @(report[15]),
        @"bits":               @(report[20]),
        @"exportLimit":        @(report[21]),
        @"hevcEncodeMaxLong":  @(report[22]),
        @"hevcEncodeMaxShort": @(report[23]),
        @"heavyPercent":       @(report[24]),
        @"previewStartDenominator": @(report[25]),
        @"effectPreviewSide":  @(report[26]),
        @"decodeCachePercent": @(report[27]),
        @"thermalTier":        @(report[28]),
        @"shadowSize":         @(report[29]),
        @"proxyShortSide":     @(report[30]),
        @"maxFrequencyMhz":    @(report[31]),
    };
}

// =============================================================================
// Proxy de edição ("Otimizar vídeos pesados", 0.2.5)
// =============================================================================
- (void)setProxyMode:(uint32_t)mode {
    if (auto* e = self.engine) e->set_proxy_mode(mode);
}
- (void)setQuickRefine:(BOOL)on {
    if (auto* e = self.engine) e->set_quick_refine(on == YES);
}
- (void)setSplitToTop:(BOOL)on {
    if (auto* e = self.engine) e->set_split_to_top(on == YES);
}
- (void)setNewLayerSeconds:(float)seconds {
    if (auto* e = self.engine) e->set_new_layer_seconds(seconds);
}

- (uint32_t)proxyMode {
    auto* e = self.engine;
    return e ? e->proxy_mode() : 0;
}

- (NSDictionary<NSString*, NSNumber*>*)proxySummary {
    auto* e = self.engine;
    if (!e) return @{};
    const aurea::ProxySummary s = e->proxy_summary();
    return @{@"queued": @(s.queued), @"generating": @(s.generating), @"ready": @(s.ready),
             @"failed": @(s.failed), @"progress": @(s.progress)};
}

- (NSDictionary<NSString*, NSNumber*>*)proxyStatus:(long long)layer {
    auto* e = self.engine;
    if (!e) return @{@"state": @0, @"progress": @0};
    const aurea::ProxyStatus s = e->proxy_status(static_cast<u64>(layer));
    return @{@"state": @(static_cast<uint32_t>(s.state)), @"progress": @(s.progress)};
}

- (BOOL)regenerateProxy:(long long)layer {
    auto* e = self.engine;
    return e && e->regenerate_proxy(static_cast<u64>(layer)) ? YES : NO;
}

- (BOOL)cancelProxy:(long long)layer {
    auto* e = self.engine;
    return e && e->cancel_proxy(static_cast<u64>(layer)) ? YES : NO;
}

- (uint64_t)proxyCacheBytes {
    auto* e = self.engine;
    return e ? e->proxy_cache_bytes() : 0;
}

- (uint64_t)clearProxyCache {
    auto* e = self.engine;
    return e ? e->clear_proxy_cache() : 0;
}

- (NSDictionary<NSString*, id>*)exportProgress {
    auto* e = self.engine;
    if (!e) return @{};
    const aurea::Engine::ExportProgress p = e->export_progress();
    return @{
        AureaExportRunning:     @(p.running),
        AureaExportFinished:    @(p.finished),
        AureaExportResult:      @(static_cast<int32_t>(p.result)),
        AureaExportFramesTotal: @(p.framesTotal),
        AureaExportFramesDone:  @(p.framesDone),
        AureaExportFps:         @(p.fps),
        AureaExportEtaSeconds:  @(p.etaSeconds),
        AureaExportFlags:       @(p.flags),
        AureaExportFailure:     @(p.failure),
        AureaExportMessage:     to_ns(std::string(p.message)),
        @"decodeWaitMs":        @(p.decodeWaitMs),
        @"renderMs":            @(p.renderMs),
        @"readbackMs":          @(p.readbackMs),
        @"encodeMs":            @(p.encodeMs),
        @"audioMs":             @(p.audioMs),
        @"pipelineDepth":       @(p.pipelineDepth),
    };
}

// =============================================================================
// Projeto
// =============================================================================
- (BOOL)newProjectWidth:(uint32_t)width height:(uint32_t)height fps:(double)fps title:(NSString*)title {
    auto* e = self.engine;
    if (!e) return NO;
    const std::string t = to_std(title);
    return e->new_project(width, height, fps, t.empty() ? nullptr : t.c_str()).ok() ? YES : NO;
}

- (BOOL)newProjectWidth:(uint32_t)width height:(uint32_t)height fps:(double)fps title:(NSString*)title
            backgroundR:(float)r g:(float)g b:(float)b a:(float)a {
    auto* e = self.engine;
    if (!e) return NO;
    const std::string t = to_std(title);
    const float background[4] = {r, g, b, a};
    return e->new_project(width, height, fps, t.empty() ? nullptr : t.c_str(), background).ok() ? YES : NO;
}

- (BOOL)loadProject:(NSString*)path {
    return [self loadProject:path error:nullptr errorCode:nullptr];
}

- (BOOL)loadProject:(NSString*)path error:(NSString**)error errorCode:(int32_t*)errorCode {
    if (error) *error = nil;
    if (errorCode) *errorCode = 0;
    auto* e = self.engine;
    const aurea::Status status = e ? e->load_project(to_std(path).c_str())
                                  : aurea::Status{aurea::Errc::InvalidState, "motor indisponivel"};
    if (!status.ok()) {
        if (errorCode) *errorCode = status.raw();
        if (error) *error = to_ns(std::string(status.detail()));
    }
    return status.ok() ? YES : NO;
}

- (BOOL)saveProject:(NSString*)path {
    [self flush];
    auto* e = self.engine;
    return e && e->save_project(to_std(path).c_str()).ok() ? YES : NO;
}

- (BOOL)autosaveProject {
    auto* e = self.engine;
    return e && e->autosave_project().ok() ? YES : NO;
}

- (NSInteger)saveProjectIfDirty {
    [self flush];
    auto* e = self.engine;
    if (!e) return static_cast<NSInteger>(aurea::Errc::InvalidState);
    bool saved = false;
    const aurea::Status s = e->save_project_if_dirty(&saved);
    if (s.ok() && !saved) return -1;
    return static_cast<NSInteger>(s.raw());
}

- (BOOL)recoverSession {
    auto* e = self.engine;
    return e && e->recover_session().ok() ? YES : NO;
}

- (void)discardRecovery {
    if (auto* e = self.engine) e->discard_recovery();
}

- (NSString*)compositionName {
    auto* e = self.engine;
    return e ? to_ns(e->current_composition_name()) : @"";
}

- (uint32_t)precompDepth {
    auto* e = self.engine;
    return e ? e->precomp_depth() : 0;
}

- (uint32_t)undoSteps {
    auto* e = self.engine;
    return e ? e->undo_steps() : 0;
}

- (BOOL)openPrecomp:(long long)layerId {
    auto* e = self.engine;
    return e && e->open_precomp(static_cast<aurea::u64>(layerId)) ? YES : NO;
}

- (BOOL)closePrecomp {
    auto* e = self.engine;
    return e && e->close_precomp() ? YES : NO;
}

- (uint32_t)lastLoadNotice {
    auto* e = self.engine;
    return e ? e->last_load_notice() : 0;
}

- (uint32_t)lastLoadMissingAssets {
    auto* e = self.engine;
    return e ? e->last_load_missing_assets() : 0;
}

// =============================================================================
// Comandos (bloco)
// =============================================================================
- (void)beginBatch {
    // Pendente NÃO se perde: entra no motor antes de abrir o bloco. `clear()`
    // descartava em silêncio tudo o que a UI mandou sem `flush` — os controles
    // de texto (tamanho, cor, alinhamento, cor e largura do contorno) iam para
    // o lixo no próximo `beginBatch` de um `mutate`/gesto e a tela ficava
    // "sem resposta" (relato do beta). `submit` já esvazia o bloco.
    [self flush];
}

- (NSInteger)flush {
    auto* e = self.engine;
    if (!e || _batch.empty()) return 0;
    return static_cast<NSInteger>(_batch.submit(*e));
}

- (void)undo {
    if (auto c = _batch.add(CommandType::Undo)) { (void)c; }
    [self flush];
}

- (void)redo {
    if (auto c = _batch.add(CommandType::Redo)) { (void)c; }
    [self flush];
}

- (void)beginUndoGroup {
    if (auto c = _batch.add(CommandType::UndoBeginGroup)) { (void)c; }
}

- (void)endUndoGroup {
    if (auto c = _batch.add(CommandType::UndoEndGroup)) { (void)c; }
}

// =============================================================================
// Reprodução
// =============================================================================
- (void)play {
    if (auto c = _batch.add(CommandType::PlaybackPlay)) { (void)c; }
    [self flush];
}

- (void)pause {
    if (auto c = _batch.add(CommandType::PlaybackPause)) { (void)c; }
    [self flush];
}

- (void)togglePlayback {
    if (auto c = _batch.add(CommandType::PlaybackToggle)) { (void)c; }
    [self flush];
}

- (void)seekToFrame:(int64_t)frame {
    auto* e = self.engine;
    u64 id = 0;
    u32 width = 0, height = 0;
    f64 fps = 0;
    i64 duration = 0;
    f32 background[4]{};
    if (!e || !e->query_composition(id, width, height, fps, duration, background)) return;
    if (auto c = _batch.add(CommandType::PlaybackSeek)) {
        // The command contract uses nanoseconds; the native UI exposes frames.
        c->seek.time = aurea::tick_at(aurea::FrameIndex{frame}, fps);
    }
    [self flush];
}

- (void)stepFrames:(int32_t)frames {
    if (auto c = _batch.add(CommandType::PlaybackStep)) {
        c->step.frames = frames;
    }
    [self flush];
}

- (void)scrubBegin {
    if (auto c = _batch.add(CommandType::PlaybackScrubBegin)) { (void)c; }
    [self flush];
}

- (void)scrubToFrame:(int64_t)frame {
    auto* e = self.engine;
    u64 id = 0;
    u32 width = 0, height = 0;
    f64 fps = 0;
    i64 duration = 0;
    f32 background[4]{};
    if (!e || !e->query_composition(id, width, height, fps, duration, background)) return;
    if (auto c = _batch.add(CommandType::PlaybackScrub)) {
        c->seek.time = aurea::tick_at(aurea::FrameIndex{frame}, fps);
    }
    [self flush];
}

- (void)scrubEnd {
    if (auto c = _batch.add(CommandType::PlaybackScrubEnd)) { (void)c; }
    [self flush];
}

- (void)setLoop:(BOOL)loop {
    if (auto c = _batch.add(CommandType::PlaybackSetLoop)) {
        c->loop.loop = loop != NO;
    }
    [self flush];
}

- (void)setPlaybackSpeed:(float)speed {
    if (auto c = _batch.add(CommandType::PlaybackSetSpeed)) {
        c->speed.speed = speed;
    }
    [self flush];
}

- (void)setPreviewScaleNumerator:(uint32_t)numerator denominator:(uint32_t)denominator automatic:(BOOL)automatic {
    if (auto c = _batch.add(CommandType::ViewportSetPreviewScale)) {
        c->preview_scale.scaleNumerator = numerator;
        c->preview_scale.scaleDenominator = denominator;
        c->preview_scale.automatic = automatic != NO;
    }
    [self flush];
}

- (void)setViewportZoom:(float)zoom panX:(float)panX panY:(float)panY {
    if (auto c = _batch.add(CommandType::ViewportSetZoom)) {
        c->viewport_zoom.zoom = zoom;
    }
    if (auto c = _batch.add(CommandType::ViewportSetPan)) {
        c->viewport_pan.x = panX;
        c->viewport_pan.y = panY;
    }
    [self flush];
}

- (void)setPreviewGuideFlags:(uint32_t)flags gridSpacing:(float)spacing gridRGB:(uint32_t)rgb blendMode:(uint32_t)mode {
    if (auto* e = self.engine) e->set_preview_guides(flags, spacing, rgb, mode);
}

// =============================================================================
// Camadas
// =============================================================================
- (void)setLayer:(long long)layerId name:(NSString*)name {
    if (auto c = _batch.add(CommandType::LayerSetName)) {
        c->layer_ref.layer = layer_of(layerId);
        const aurea::ios::StringRef s = _batch.add_string(name.UTF8String);
        c->stringOffset = s.offset;
        c->stringLength = s.length;
    }
    [self flush];
}

- (void)setLayer:(long long)layerId visible:(BOOL)visible {
    if (auto c = _batch.add(CommandType::LayerSetVisible)) {
        c->layer_visible.layer = layer_of(layerId);
        c->layer_visible.visible = visible != NO;
    }
    [self flush];
}

- (void)setLayer:(long long)layerId locked:(BOOL)locked {
    if (auto c = _batch.add(CommandType::LayerSetLocked)) {
        c->layer_locked.layer = layer_of(layerId);
        c->layer_locked.locked = locked != NO;
    }
    [self flush];
}

- (void)setLayer:(long long)layerId solo:(BOOL)solo {
    // Sem comando para solo/rótulo/guia/ajuste: são chamadas diretas ao motor,
    // como no JNI do Android.
    if (auto* e = self.engine) (void)e->set_layer_solo(static_cast<aurea::u64>(layerId), solo != NO);
}

- (void)setLayer:(long long)layerId label:(uint32_t)label {
    if (auto* e = self.engine) (void)e->set_layer_label(static_cast<aurea::u64>(layerId), label);
}

- (BOOL)setLayer:(long long)layerId clipToBelow:(BOOL)on {
    auto* e = self.engine;
    return e && e->set_layer_clip_to_below(static_cast<aurea::u64>(layerId), on != NO);
}

// AE compositing: preservar transparência, tímida e "ocultar tímidas".
- (BOOL)setLayer:(long long)layerId preserveTransparency:(BOOL)on {
    auto* e = self.engine;
    return e && e->set_layer_preserve_transparency(static_cast<aurea::u64>(layerId), on != NO);
}

- (BOOL)setLayer:(long long)layerId shy:(BOOL)on {
    auto* e = self.engine;
    return e && e->set_layer_shy(static_cast<aurea::u64>(layerId), on != NO);
}

- (BOOL)setHideShy:(BOOL)on {
    auto* e = self.engine;
    return e && e->set_hide_shy(on != NO);
}

- (BOOL)hideShy {
    auto* e = self.engine;
    return e && e->hide_shy();
}

// AE animation: texto-fonte, auto-orientar e câmera de dois nós.
- (long long)addTextSourceKey:(long long)layerId {
    auto* e = self.engine;
    return e ? static_cast<long long>(e->add_text_source_key(static_cast<aurea::u64>(layerId))) : -1;
}

- (BOOL)setTextSourceKey:(long long)layerId frame:(long long)frame content:(NSString*)content {
    auto* e = self.engine;
    if (!e || !content) return NO;
    return e->set_text_source_key(static_cast<aurea::u64>(layerId), static_cast<aurea::i64>(frame),
                                  std::string(content.UTF8String ?: "")) ? YES : NO;
}

- (BOOL)deleteTextSourceKey:(long long)layerId frame:(long long)frame {
    auto* e = self.engine;
    return e && e->delete_text_source_key(static_cast<aurea::u64>(layerId), static_cast<aurea::i64>(frame));
}

- (NSArray<NSNumber*>*)textSourceKeys:(long long)layerId {
    auto* e = self.engine;
    NSMutableArray<NSNumber*>* out = [NSMutableArray array];
    if (!e) return out;
    std::vector<aurea::i64> frames(256);
    const aurea::u32 n = std::min<aurea::u32>(e->query_text_source_keys(static_cast<aurea::u64>(layerId), frames.data(), 256), 256u);
    for (aurea::u32 i = 0; i < n; ++i) [out addObject:@(static_cast<long long>(frames[i]))];
    return out;
}

- (BOOL)setLayerAutoOrient:(long long)layerId mode:(int32_t)mode {
    auto* e = self.engine;
    return e && mode >= 0 && e->set_layer_auto_orient(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(mode));
}

- (int32_t)layerAutoOrient:(long long)layerId {
    auto* e = self.engine;
    return e ? e->query_layer_auto_orient(static_cast<aurea::u64>(layerId)) : -1;
}

- (BOOL)setCameraTwoNode:(long long)layerId on:(BOOL)on {
    auto* e = self.engine;
    return e && e->set_camera_two_node(static_cast<aurea::u64>(layerId), on != NO);
}

- (BOOL)setCameraPoi:(long long)layerId x:(float)x y:(float)y z:(float)z undo:(BOOL)undo {
    auto* e = self.engine;
    return e && e->set_camera_poi(static_cast<aurea::u64>(layerId), x, y, z, undo != NO);
}

- (NSArray<NSNumber*>* _Nullable)cameraPoi:(long long)layerId {
    auto* e = self.engine;
    aurea::f32 v[4]{};
    if (!e || !e->query_camera_poi(static_cast<aurea::u64>(layerId), v)) return nil;
    return @[@(v[0]), @(v[1]), @(v[2]), @(v[3])];
}

- (void)setLayer:(long long)layerId adjustment:(BOOL)on {
    if (auto* e = self.engine) (void)e->set_layer_adjustment(static_cast<aurea::u64>(layerId), on != NO);
}

- (void)setLayer:(long long)layerId guide:(BOOL)on {
    if (auto* e = self.engine) (void)e->set_layer_guide(static_cast<aurea::u64>(layerId), on != NO);
}

- (void)setLayer:(long long)layerId blendMode:(uint32_t)blendMode {
    if (auto c = _batch.add(CommandType::LayerSetBlendMode)) {
        c->layer_blend.layer = layer_of(layerId);
        c->layer_blend.mode = static_cast<aurea::BlendMode>(blendMode);
    }
    [self flush];
}

- (void)setLayer:(long long)layerId parent:(long long)parentId {
    if (auto c = _batch.add(CommandType::LayerSetParent)) {
        c->layer_parent.layer = layer_of(layerId);
        c->layer_parent.parent = layer_of(parentId);
    }
    [self flush];
}

- (void)setLayer:(long long)layerId startFrame:(int32_t)start endFrame:(int32_t)end offsetFrames:(int32_t)offset setOffset:(BOOL)setOffset {
    if (auto c = _batch.add(CommandType::LayerSetTimeRange)) {
        c->layer_range.layer = layer_of(layerId);
        c->layer_range.start = aurea::FrameIndex{start};
        c->layer_range.end = aurea::FrameIndex{end};
        c->layer_range.offset = aurea::FrameIndex{offset};
        c->layer_range.setOffset = setOffset != NO ? 1u : 0u;
    }
    [self flush];
}

- (void)setLayerOrder:(long long)layerId newIndex:(uint32_t)newIndex {
    if (auto c = _batch.add(CommandType::LayerReorder)) {
        c->layer_reorder.layer = layer_of(layerId);
        c->layer_reorder.newIndex = newIndex;
    }
    [self flush];
}

- (void)splitLayer:(long long)layerId atFrame:(int32_t)frame {
    if (auto c = _batch.add(CommandType::LayerSplit)) {
        c->layer_split.layer = layer_of(layerId);
        c->layer_split.at = aurea::FrameIndex{frame};
    }
    [self flush];
}

+ (int64_t)editAtPlayhead { return aurea::kEditAtPlayhead; }

- (void)splitLayerAtPlayhead:(long long)layerId {
    // 0.3.6 (keys): o quadro em que a prévia está quando o motor aplica o corte
    // (depois do pausar do mesmo lote), não o cabeçote lido pela interface.
    if (auto c = _batch.add(CommandType::LayerSplit)) {
        c->layer_split.layer = layer_of(layerId);
        c->layer_split.at = aurea::FrameIndex{aurea::kEditAtPlayhead};
    }
    [self flush];
}

- (void)deleteLayers:(NSArray<NSNumber*>*)layerIds {
    for (NSNumber* n in layerIds) {
        if (auto c = _batch.add(CommandType::LayerDelete)) {
            c->layer_ref.layer = layer_of(n.longLongValue);
        }
    }
    [self flush];
}

- (void)duplicateLayers:(NSArray<NSNumber*>*)layerIds {
    for (NSNumber* n in layerIds) {
        if (auto c = _batch.add(CommandType::LayerDuplicate)) {
            c->layer_ref.layer = layer_of(n.longLongValue);
        }
    }
    [self flush];
}

- (void)rippleDeleteLayers:(NSArray<NSNumber*>*)layerIds {
    auto* e = self.engine;
    if (!e) return;
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    (void)e->ripple_delete(ids.data(), static_cast<aurea::u32>(ids.size()));
}

- (void)setEditMode:(BOOL)on {
    if (auto* e = self.engine) e->set_edit_mode(on != NO);
}

- (BOOL)timelineEditMode {
    auto* e = self.engine;
    return e && e->edit_mode();
}

- (BOOL)setProjectUiMode:(uint32_t)mode {
    auto* e = self.engine;
    return e && e->set_project_ui_mode(mode);
}

- (uint32_t)projectUiMode {
    auto* e = self.engine;
    return e ? e->project_ui_mode() : 0;
}

- (int64_t)mergeUndo:(int64_t)mark {
    auto* e = self.engine;
    return e ? static_cast<int64_t>(e->merge_undo(mark)) : 0;
}

- (void)setCutFollow:(BOOL)on {
    if (auto* e = self.engine) e->set_cut_follow(on != NO);
}

- (BOOL)cutPrepare {
    auto* e = self.engine;
    return e && e->cut_prepare();
}

- (BOOL)cutInsertMain:(NSArray<NSNumber*>*)layerIds frame:(int64_t)frame {
    auto* e = self.engine;
    std::vector<aurea::u64> ids;
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    return e && e->cut_insert_main(ids.data(), static_cast<aurea::u32>(ids.size()), static_cast<aurea::i64>(frame));
}

- (BOOL)cutToOverlay:(long long)layerId atFrame:(int64_t)frame {
    auto* e = self.engine;
    return e && e->cut_to_overlay(static_cast<aurea::u64>(layerId), static_cast<aurea::i64>(frame));
}

- (BOOL)cutPlace:(long long)layerId start:(int64_t)start length:(int64_t)length laneOf:(long long)lane restack:(BOOL)restack {
    auto* e = self.engine;
    return e && e->cut_place(static_cast<aurea::u64>(layerId), static_cast<aurea::i64>(start), static_cast<aurea::i64>(length),
                             static_cast<aurea::u64>(lane), restack != NO);
}

- (long long)cutBackdrop:(long long)layerId {
    auto* e = self.engine;
    return e ? static_cast<long long>(e->cut_backdrop(static_cast<aurea::u64>(layerId))) : 0;
}

- (long long)cutDuplicate:(long long)layerId {
    auto* e = self.engine;
    return e ? static_cast<long long>(e->cut_duplicate(static_cast<aurea::u64>(layerId))) : 0;
}

- (BOOL)moveClipToOverlay:(long long)layerId atFrame:(int64_t)frame {
    auto* e = self.engine;
    return e && e->move_clip_to_overlay(static_cast<aurea::u64>(layerId), static_cast<aurea::i64>(frame));
}

- (BOOL)setCutTransitionFrom:(long long)outgoing to:(long long)incoming type:(uint32_t)type frames:(uint32_t)frames {
    auto* e = self.engine;
    return e && e->set_cut_transition(static_cast<aurea::u64>(outgoing), static_cast<aurea::u64>(incoming), type, frames);
}

- (uint32_t)cutTransitionInto:(long long)incoming {
    auto* e = self.engine;
    return e ? e->cut_transition(static_cast<aurea::u64>(incoming)) : 0;
}

- (long long)setCatalogCutTransitionFrom:(long long)outgoing to:(long long)incoming type:(uint32_t)type
                                  frames:(uint32_t)frames name:(NSString*)name {
    auto* e = self.engine;
    if (!e || !e->set_cut_transition(static_cast<aurea::u64>(outgoing), static_cast<aurea::u64>(incoming),
                                     type, frames, name.UTF8String)) return 0;
    return static_cast<long long>(e->cut_transition_layer(static_cast<aurea::u64>(incoming)));
}

- (long long)cutTransitionLayerInto:(long long)incoming {
    auto* e = self.engine;
    return e ? static_cast<long long>(e->cut_transition_layer(static_cast<aurea::u64>(incoming))) : 0;
}

- (NSArray<NSNumber*>*)cutTransitionLayerInfo:(long long)layer {
    auto* e = self.engine;
    aurea::u64 outgoing = 0, incoming = 0;
    aurea::u32 preset = 0, frames = 0;
    if (!e || !e->cut_transition_layer_info(static_cast<aurea::u64>(layer), outgoing, incoming, preset, frames)) return @[];
    return @[@(outgoing), @(incoming), @(preset), @(frames)];
}

- (BOOL)moveClipToMainTrack:(long long)layerId {
    auto* e = self.engine;
    return e && e->move_clip_to_main_track(static_cast<aurea::u64>(layerId));
}

- (BOOL)setLayer:(long long)layerId magneticTrack:(BOOL)on {
    auto* e = self.engine;
    return e && e->set_layer_magnetic_track(static_cast<aurea::u64>(layerId), on != NO);
}

- (BOOL)layerMagneticTrack:(long long)layerId {
    auto* e = self.engine;
    return e && e->layer_magnetic_track(static_cast<aurea::u64>(layerId));
}

- (BOOL)reorderClip:(long long)layerId toFrame:(int64_t)targetFrame {
    [self flush];
    auto* e = self.engine;
    return e && e->reorder_clip(static_cast<aurea::u64>(layerId), static_cast<aurea::i64>(targetFrame));
}

- (BOOL)moveLayer:(long long)layerId toRowOf:(long long)anchorId mode:(int)mode {
    auto* e = self.engine;
    return e && e->move_layer_to_row(static_cast<aurea::u64>(layerId), static_cast<aurea::u64>(anchorId), static_cast<aurea::i32>(mode));
}

// =============================================================================
// Transform
// =============================================================================
- (void)setTransformForLayer:(long long)layerId
                  position:(simd_float3)position
                     scale:(simd_float3)scale
                  rotation:(simd_float3)rotation
                    anchor:(simd_float3)anchor
                   opacity:(float)opacity {
    if (auto c = _batch.add(CommandType::LayerSetTransform)) {
        c->transform.layer = layer_of(layerId);
        c->transform.x = position.x; c->transform.y = position.y; c->transform.z = position.z;
        c->transform.sx = scale.x; c->transform.sy = scale.y; c->transform.sz = scale.z;
        c->transform.rx = rotation.x; c->transform.ry = rotation.y; c->transform.rz = rotation.z;
        c->transform.ax = anchor.x; c->transform.ay = anchor.y; c->transform.az = anchor.z;
        c->transform.opacity = opacity;
    }
    [self flush];
}

- (NSArray<NSNumber*>*)fitCanvas:(NSArray<NSNumber*>*)values fill:(BOOL)fill {
    if(values.count!=11)return @[];
    std::array<float,11> a{};for(NSUInteger i=0;i<11;++i)a[i]=values[i].floatValue;
    const auto fit=aurea::canvas_fit(a,fill);
    return @[@(fit[0]),@(fit[1]),@(fit[2]),@(fit[3]),@(fit[4])];
}

- (void)setPositionForLayer:(long long)layerId x:(float)x y:(float)y z:(float)z {
    if (auto c = _batch.add(CommandType::LayerSetPosition)) {
        c->position.layer = layer_of(layerId);
        c->position.x = x; c->position.y = y; c->position.z = z;
    }
}

- (void)setScaleForLayer:(long long)layerId x:(float)x y:(float)y z:(float)z {
    if (auto c = _batch.add(CommandType::LayerSetScale)) {
        c->scale.layer = layer_of(layerId);
        c->scale.sx = x; c->scale.sy = y; c->scale.sz = z;
    }
}

- (void)setRotationForLayer:(long long)layerId x:(float)x y:(float)y z:(float)z {
    if (auto c = _batch.add(CommandType::LayerSetRotation)) {
        c->rotation.layer = layer_of(layerId);
        c->rotation.rx = x; c->rotation.ry = y; c->rotation.rz = z;
    }
}

- (void)setAnchorForLayer:(long long)layerId x:(float)x y:(float)y z:(float)z {
    if (auto c = _batch.add(CommandType::LayerSetAnchor)) {
        c->anchor.layer = layer_of(layerId);
        c->anchor.ax = x; c->anchor.ay = y; c->anchor.az = z;
    }
}

- (void)setOpacityForLayer:(long long)layerId value:(float)value {
    if (auto c = _batch.add(CommandType::LayerSetOpacity)) {
        c->opacity.layer = layer_of(layerId);
        c->opacity.opacity = value;
    }
}

- (void)setSkewForLayer:(long long)layerId x:(float)x y:(float)y {
    if (auto c = _batch.add(CommandType::LayerSetSkew)) {
        c->skew.layer = layer_of(layerId);
        c->skew.skewX = x; c->skew.skewY = y;
    }
}

// =============================================================================
// Keyframes
// =============================================================================
- (void)insertKeyframeForLayer:(long long)layerId property:(uint32_t)property time:(int32_t)time value:(float)value {
    if (auto c = _batch.add(CommandType::KeyframeInsert)) {
        c->keyframe.track.layer = layer_of(layerId);
        c->keyframe.track.property = static_cast<aurea::TrackProperty>(property);
        c->keyframe.track.effectIndex = aurea::kInvalidIndex;
        c->keyframe.track.effectParamIndex = 0;
        c->keyframe.time = aurea::FrameIndex{time};
        c->keyframe.value = value;
    }
    [self flush];
}

- (void)autoKeyframeForLayer:(long long)layerId property:(uint32_t)property time:(int32_t)time value:(float)value {
    if (auto c = _batch.add(CommandType::KeyframeInsert)) {
        c->keyframe.track.layer = layer_of(layerId);
        c->keyframe.track.property = static_cast<aurea::TrackProperty>(property);
        c->keyframe.track.effectIndex = aurea::kInvalidIndex;
        c->keyframe.track.effectParamIndex = 0;
        c->keyframe.time = aurea::FrameIndex{time};
        c->keyframe.value = value;
        c->keyframe.onlyIfChanged = 1;
    }
    [self flush];
}

- (void)gestureKeyframeForLayer:(long long)layerId property:(uint32_t)property value:(float)value wholeGroup:(BOOL)wholeGroup {
    if (auto c = _batch.add(CommandType::KeyframeInsert)) {
        c->keyframe.track.layer = layer_of(layerId);
        c->keyframe.track.property = static_cast<aurea::TrackProperty>(property);
        c->keyframe.track.effectIndex = aurea::kInvalidIndex;
        c->keyframe.track.effectParamIndex = 0;
        c->keyframe.time = aurea::FrameIndex{0};   // o motor usa o quadro da prévia
        c->keyframe.value = value;
        c->keyframe.onlyIfChanged = aurea::kAutoKeyOnlyIfChanged | aurea::kAutoKeyAtPlayhead
                                  | (wholeGroup ? 0u : aurea::kAutoKeyStaticWhenUnanimated);
    }
    [self flush];
}

- (void)insertKeyframeForLayer:(long long)layerId effectIndex:(uint32_t)effectIndex
                     paramIndex:(uint32_t)paramIndex time:(int32_t)time value:(float)value {
    if (auto c = _batch.add(CommandType::KeyframeInsert)) {
        c->keyframe.track.layer = layer_of(layerId);
        c->keyframe.track.property = aurea::TrackProperty::EffectParam;
        c->keyframe.track.effectIndex = effectIndex;
        c->keyframe.track.effectParamIndex = paramIndex;
        c->keyframe.time = aurea::FrameIndex{time};
        c->keyframe.value = value;
    }
    [self flush];
}

- (void)deleteKeyframeForLayer:(long long)layerId property:(uint32_t)property time:(int32_t)time {
    if (auto c = _batch.add(CommandType::KeyframeDelete)) {
        c->keyframe.track.layer = layer_of(layerId);
        c->keyframe.track.property = static_cast<aurea::TrackProperty>(property);
        c->keyframe.track.effectIndex = aurea::kInvalidIndex;
        c->keyframe.track.effectParamIndex = 0;
        c->keyframe.time = aurea::FrameIndex{time};
    }
    [self flush];
}

- (void)moveKeyframeForLayer:(long long)layerId property:(uint32_t)property from:(int32_t)from to:(int32_t)to {
    if (auto c = _batch.add(CommandType::KeyframeMove)) {
        c->keyframe_move.track.layer = layer_of(layerId);
        c->keyframe_move.track.property = static_cast<aurea::TrackProperty>(property);
        c->keyframe_move.track.effectIndex = aurea::kInvalidIndex;
        c->keyframe_move.track.effectParamIndex = 0;
        c->keyframe_move.fromTime = aurea::FrameIndex{from};
        c->keyframe_move.toTime = aurea::FrameIndex{to};
    }
    [self flush];
}

- (void)moveKeyframeForLayer:(long long)layerId property:(uint32_t)property effectIndex:(uint32_t)effectIndex paramIndex:(uint32_t)paramIndex from:(int32_t)from to:(int32_t)to {
    if (auto c = _batch.add(CommandType::KeyframeMove)) {
        c->keyframe_move.track.layer = layer_of(layerId);
        c->keyframe_move.track.property = static_cast<aurea::TrackProperty>(property);
        c->keyframe_move.track.effectIndex = effectIndex;
        c->keyframe_move.track.effectParamIndex = paramIndex;
        c->keyframe_move.fromTime = aurea::FrameIndex{from};
        c->keyframe_move.toTime = aurea::FrameIndex{to};
    }
    [self flush];
}

- (void)deleteKeyframeForLayer:(long long)layerId property:(uint32_t)property effectIndex:(uint32_t)effectIndex paramIndex:(uint32_t)paramIndex time:(int32_t)time {
    if (auto c = _batch.add(CommandType::KeyframeDelete)) {
        c->keyframe.track.layer = layer_of(layerId);
        c->keyframe.track.property = static_cast<aurea::TrackProperty>(property);
        c->keyframe.track.effectIndex = effectIndex;
        c->keyframe.track.effectParamIndex = paramIndex;
        c->keyframe.time = aurea::FrameIndex{time};
    }
    [self flush];
}

- (void)setKeyframeValueForLayer:(long long)layerId property:(uint32_t)property time:(int32_t)time value:(float)value {
    if (auto c = _batch.add(CommandType::KeyframeSetValue)) {
        c->keyframe.track.layer = layer_of(layerId);
        c->keyframe.track.property = static_cast<aurea::TrackProperty>(property);
        c->keyframe.track.effectIndex = aurea::kInvalidIndex;
        c->keyframe.track.effectParamIndex = 0;
        c->keyframe.time = aurea::FrameIndex{time};
        c->keyframe.value = value;
    }
    [self flush];
}

- (void)setKeyframeValueForLayer:(long long)layerId effectIndex:(uint32_t)effectIndex
                      paramIndex:(uint32_t)paramIndex time:(int32_t)time value:(float)value {
    if (auto c = _batch.add(CommandType::KeyframeSetValue)) {
        c->keyframe.track.layer = layer_of(layerId);
        c->keyframe.track.property = aurea::TrackProperty::EffectParam;
        c->keyframe.track.effectIndex = effectIndex;
        c->keyframe.track.effectParamIndex = paramIndex;
        c->keyframe.time = aurea::FrameIndex{time};
        c->keyframe.value = value;
    }
    [self flush];
}

- (void)setKeyframeInterpolationForLayer:(long long)layerId property:(uint32_t)property time:(int32_t)time
                            interpolation:(uint32_t)interpolation
                                      bx1:(float)bx1 by1:(float)by1 bx2:(float)bx2 by2:(float)by2 {
    if (auto c = _batch.add(CommandType::KeyframeSetInterpolation)) {
        c->keyframe_interp.track.layer = layer_of(layerId);
        c->keyframe_interp.track.property = static_cast<aurea::TrackProperty>(property);
        c->keyframe_interp.track.effectIndex = aurea::kInvalidIndex;
        c->keyframe_interp.track.effectParamIndex = 0;
        c->keyframe_interp.time = aurea::FrameIndex{time};
        c->keyframe_interp.interp = static_cast<aurea::Interpolation>(interpolation);
        c->keyframe_interp.bx1 = bx1; c->keyframe_interp.by1 = by1;
        c->keyframe_interp.bx2 = bx2; c->keyframe_interp.by2 = by2;
    }
    [self flush];
}

// =============================================================================
// Efeitos
// =============================================================================
- (void)addEffect:(uint32_t)effectTypeId toLayer:(long long)layerId atIndex:(uint32_t)index {
    if (auto c = _batch.add(CommandType::EffectAdd)) {
        c->effect_add.layer = layer_of(layerId);
        c->effect_add.effectType = effectTypeId;
        c->effect_add.index = index;
    }
    [self flush];
}

- (void)removeEffect:(uint32_t)effectId fromLayer:(long long)layerId {
    if (auto c = _batch.add(CommandType::EffectRemove)) {
        c->effect_ref.layer = layer_of(layerId);
        // O id que atravessa esta fronteira é o do payload: `LayerEffectRow::
        // effectId` é o identificador do efeito DENTRO da camada (é a chave dos
        // keyframes dele), e é esse que a UI devolve.
        c->effect_ref.effect = aurea::EffectId{effectId, 0};
    }
    [self flush];
}

- (void)setEffect:(uint32_t)effectId forLayer:(long long)layerId enabled:(BOOL)enabled {
    if (auto c = _batch.add(CommandType::EffectSetEnabled)) {
        c->effect_enabled.layer = layer_of(layerId);
        c->effect_enabled.effect = aurea::EffectId{effectId, 0};
        c->effect_enabled.enabled = enabled != NO;
    }
    [self flush];
}

- (void)setEffect:(uint32_t)effectId forLayer:(long long)layerId paramIndex:(uint32_t)paramIndex value:(float)value {
    if (auto c = _batch.add(CommandType::EffectSetParam)) {
        c->effect_param.layer = layer_of(layerId);
        c->effect_param.effect = aurea::EffectId{effectId, 0};
        c->effect_param.paramIndex = paramIndex;
        c->effect_param.value = value;
    }
}

- (void)setEffectColor:(uint32_t)effectId forLayer:(long long)layerId paramIndex:(uint32_t)paramIndex
                     r:(float)r g:(float)g b:(float)b a:(float)a {
    if (auto c = _batch.add(CommandType::EffectSetColorParam)) {
        c->effect_color.layer = layer_of(layerId);
        c->effect_color.effect = aurea::EffectId{effectId, 0};
        c->effect_color.paramIndex = paramIndex;
        c->effect_color.r = r; c->effect_color.g = g; c->effect_color.b = b; c->effect_color.a = a;
    }
}

- (void)moveEffect:(uint32_t)effectId inLayer:(long long)layerId toIndex:(uint32_t)newIndex {
    if (auto c = _batch.add(CommandType::EffectReorder)) {
        c->effect_reorder.layer = layer_of(layerId);
        c->effect_reorder.effect = aurea::EffectId{effectId, 0};
        c->effect_reorder.newIndex = newIndex;
    }
    [self flush];
}

- (void)copyEffects:(long long)layerId {
    if (auto* e = self.engine) (void)e->copy_effects(static_cast<aurea::u64>(layerId));
}
- (void)copyEffect:(unsigned int)effectId fromLayer:(long long)layerId {
    if (auto* e = self.engine) (void)e->copy_effects(static_cast<aurea::u64>(layerId),effectId);
}

- (void)pasteEffects:(NSArray<NSNumber*>*)layerIds {
    auto* e = self.engine;
    if (!e) return;
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    (void)e->paste_effects(ids.data(), static_cast<aurea::u32>(ids.size()));
}

// Omega efeitos (área 07, P0-1): duplicar e colar configurações do efeito.
- (int64_t)duplicateEffect:(uint32_t)effectId inLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e) return -1;
    [self flush];
    const aurea::u32 id = e->duplicate_effect(static_cast<aurea::u64>(layerId), effectId);
    return id == aurea::kInvalidIndex ? -1 : static_cast<int64_t>(id);
}
- (BOOL)pasteEffectSettings:(uint32_t)effectId inLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e) return NO;
    [self flush];
    return e->paste_effect_settings(static_cast<aurea::u64>(layerId), effectId) ? YES : NO;
}
- (uint32_t)clipboardEffectType {
    auto* e = self.engine;
    return e ? e->clipboard_effect_type() : 0;
}

- (void)copyStyle:(long long)layerId {
    if (auto* e = self.engine) (void)e->copy_style(static_cast<aurea::u64>(layerId));
}

- (void)pasteStyle:(NSArray<NSNumber*>*)layerIds {
    auto* e = self.engine;
    if (!e) return;
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    (void)e->paste_style(ids.data(), static_cast<aurea::u32>(ids.size()));
}

- (void)copyKeyframes:(long long)layerId atFrame:(int32_t)frame {
    if (auto* e = self.engine) (void)e->copy_keyframes(static_cast<aurea::u64>(layerId), frame);
}

- (BOOL)copyTransform:(long long)layerId {
    auto* e = self.engine;
    return e && e->copy_transform(static_cast<aurea::u64>(layerId));
}

- (uint32_t)pasteTransform:(NSArray<NSNumber*>*)layerIds {
    auto* e = self.engine;
    if (!e) return 0;
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* value in layerIds) ids.push_back(static_cast<aurea::u64>(value.longLongValue));
    return e->paste_transform(ids.data(), static_cast<aurea::u32>(ids.size()));
}

- (uint32_t)keyframeSelection:(long long)layerId references:(NSArray<NSNumber*>*)references action:(uint32_t)action delta:(int32_t)delta {
    auto* e = self.engine;
    if (!e || references.count == 0 || references.count % 4 != 0 || references.count > 16384 * 4 || action > 2) return 0;
    std::vector<aurea::i64> refs;
    refs.reserve(references.count);
    for (NSNumber* value in references) refs.push_back(value.longLongValue);
    return action == 0 ? e->copy_keyframe_selection(static_cast<aurea::u64>(layerId), refs.data(), static_cast<aurea::u32>(refs.size() / 4))
        : e->edit_keyframe_selection(static_cast<aurea::u64>(layerId), refs.data(), static_cast<aurea::u32>(refs.size() / 4), delta, action == 2);
}

- (void)pasteKeyframes:(NSArray<NSNumber*>*)layerIds atFrame:(int32_t)frame {
    auto* e = self.engine;
    if (!e) return;
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    (void)e->paste_keyframes(ids.data(), static_cast<aurea::u32>(ids.size()), frame);
}

- (uint32_t)copyAnimation:(long long)layerId {
    auto* e = self.engine;
    return e ? e->copy_animation(static_cast<aurea::u64>(layerId)) : 0;
}

- (uint32_t)optimizeKeyframes:(long long)layerId property:(int32_t)property tolerance:(float)tolerance {
    auto* e = self.engine;
    return e ? e->optimize_keyframes(static_cast<aurea::u64>(layerId), property, tolerance) : 0;
}

- (void)copyLayers:(NSArray<NSNumber*>*)layerIds {
    auto* e = self.engine;
    if (!e) return;
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    (void)e->copy_layers(ids.data(), static_cast<aurea::u32>(ids.size()));
}

- (void)pasteLayers:(int64_t)frame {
    if (auto* e = self.engine) (void)e->paste_layers(frame);
}

- (uint32_t)clipboardState {
    auto* e = self.engine;
    return e ? e->clipboard_state() : 0;
}

// =============================================================================
// Texto / forma / 3D
// =============================================================================
namespace {
NSDictionary<NSString*, id>* font_dictionary(const aurea::text::FontEntry& font) {
    // Omega conteúdo (área 06): importada, categoria e escritas (bits) para o navegador de fontes.
    return @{ @"family": [NSString stringWithUTF8String:font.family.c_str()] ?: @"",
              @"style": [NSString stringWithUTF8String:font.style.c_str()] ?: @"",
              @"weight": @(font.weight), @"italic": @(font.italic),
              @"path": [NSString stringWithUTF8String:font.path.c_str()] ?: @"",
              @"imported": @(font.imported), @"category": @(static_cast<unsigned>(font.category)), @"scripts": @(font.scripts) };
}
}

- (NSArray<NSDictionary<NSString*, id>*>*)availableFonts {
    NSMutableArray* result = [NSMutableArray array];
    if (auto* e = self.engine) for (const auto& font : e->list_fonts()) [result addObject:font_dictionary(font)];
    return result;
}

- (NSDictionary<NSString*, id>*)importFontAtPath:(NSString*)path {
    auto* e = self.engine;
    if (!e) return nil;
    auto result = e->import_font(path.UTF8String);
    return result.ok() ? font_dictionary(*result) : nil;
}

- (int)importColorLut:(long long)layer effect:(uint32_t)effect path:(NSString*)path {
    return self.engine ? self.engine->import_color_lut(layer, effect, path.UTF8String).raw() : -1;
}
- (NSString*)colorLutName:(long long)layer effect:(uint32_t)effect {
    return self.engine ? ([NSString stringWithUTF8String:self.engine->color_lut_name(layer, effect).c_str()] ?: @"") : @"";
}

- (NSDictionary<NSString*, id>*)text3DForLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e) return nil;
    aurea::scene3d::Text3DSpec spec;
    if (!e->query_text3d(static_cast<aurea::u64>(layerId), spec)) return nil;
    return @{ @"content": [NSString stringWithUTF8String:spec.content.c_str()] ?: @"",
              @"fontPath": [NSString stringWithUTF8String:spec.fontPath.c_str()] ?: @"",
              @"texturePath": [NSString stringWithUTF8String:spec.texturePath.c_str()] ?: @"",
              @"surfaceFinish": @(spec.surfaceFinish), @"separateGlyphs": @(spec.separateGlyphs),
              @"depth": @(spec.depth), @"animation": @(spec.animation),
              @"animationDuration": @(spec.animationDuration), @"animationStagger": @(spec.animationStagger),
              @"animationAmount": @(spec.animationAmount), @"metallic": @(spec.metallic),
              @"roughness": @(spec.roughness), @"alignment": @(spec.alignment), @"bevel": @(spec.bevel), @"bevelWidth": @(spec.bevelWidth), @"bevelDepth": @(spec.bevelDepth), @"bevelSegments": @(spec.bevelSegments), @"bevelRoundness": @(spec.bevelRoundness), @"regionMaterials": @(spec.regionMaterials), @"specular": @(spec.specular), @"emissiveStrength": @(spec.emissiveStrength), @"sideMetallic": @(spec.side.metallic), @"sideRoughness": @(spec.side.roughness), @"bevelMetallic": @(spec.bevelMat.metallic), @"bevelRoughness": @(spec.bevelMat.roughness), @"color": @[@(spec.color.x), @(spec.color.y), @(spec.color.z), @(spec.color.w)], @"sideColor": @[@(spec.side.color.x), @(spec.side.color.y), @(spec.side.color.z), @(spec.side.color.w)], @"bevelColor": @[@(spec.bevelMat.color.x), @(spec.bevelMat.color.y), @(spec.bevelMat.color.z), @(spec.bevelMat.color.w)], @"emissive": @[@(spec.emissive.x), @(spec.emissive.y), @(spec.emissive.z), @1],
              // 0.5.4 Cartoon (Text3DSpec::style 1): lateral, brilho e contorno.
              @"style": @(spec.style), @"toonSideAuto": @(spec.toonSideAuto), @"toonHighlight": @(spec.toonHighlight),
              @"outlineWidth": @(spec.outlineWidth),
              @"toonSideColor": @[@(spec.toonSideColor.x), @(spec.toonSideColor.y), @(spec.toonSideColor.z), @1],
              @"outlineColor": @[@(spec.outlineColor.x), @(spec.outlineColor.y), @(spec.outlineColor.z), @1],
              // 2.0.0 Brilho (Text3DSpec::style 2): halo e lateral comprida.
              @"glowSize": @(spec.glowSize), @"glowStrength": @(spec.glowStrength),
              @"dropLength": @(spec.dropLength), @"dropAngle": @(spec.dropAngle),
              @"glowColor": @[@(spec.glowColor.x), @(spec.glowColor.y), @(spec.glowColor.z), @1],
              @"glowEdgeColor": @[@(spec.glowEdgeColor.x), @(spec.glowEdgeColor.y), @(spec.glowEdgeColor.z), @1],
              @"helix": @(spec.helix), @"helixRadius": @(spec.helixRadius), @"helixTurns": @(spec.helixTurns),
              @"helixPitch": @(spec.helixPitch), @"helixPhase": @(spec.helixPhase),
              @"tubular": @(spec.tubular), @"tubeRadius": @(spec.tubeRadius) };
}

- (BOOL)setText3DForLayer:(long long)layerId property:(NSString*)property stringValue:(NSString*)stringValue numberValue:(float)numberValue {
    auto* e = self.engine;
    if (!e) return NO;
    aurea::scene3d::Text3DSpec spec;
    if (!e->query_text3d(static_cast<aurea::u64>(layerId), spec)) return NO;
    if ([property isEqualToString:@"texturePath"])
        return e->set_text3d_texture(static_cast<aurea::u64>(layerId), stringValue.UTF8String ?: "").ok();
    if ([property isEqualToString:@"content"]) spec.content = stringValue.UTF8String ?: "";
    else if ([property isEqualToString:@"fontPath"]) spec.fontPath = stringValue.UTF8String ?: "";
    else if ([property isEqualToString:@"surfaceFinish"]) spec.surfaceFinish = static_cast<aurea::u32>(std::clamp(numberValue, 0.f, 4.f));
    else if ([property isEqualToString:@"depth"]) spec.depth = numberValue;
    else if ([property isEqualToString:@"animation"]) spec.animation = static_cast<aurea::u32>(numberValue);
    else if ([property isEqualToString:@"animationDuration"]) spec.animationDuration = numberValue;
    else if ([property isEqualToString:@"animationStagger"]) spec.animationStagger = numberValue;
    else if ([property isEqualToString:@"animationAmount"]) spec.animationAmount = numberValue;
    else if ([property isEqualToString:@"metallic"]) spec.metallic = numberValue;
    else if ([property isEqualToString:@"roughness"]) spec.roughness = numberValue;
    else if ([property isEqualToString:@"alignment"]) spec.alignment = static_cast<aurea::u32>(std::max(0.f, numberValue));
    else if ([property isEqualToString:@"bevel"]) spec.bevel = numberValue > 0.5f;
    else if ([property isEqualToString:@"bevelWidth"]) spec.bevelWidth = numberValue;
    else if ([property isEqualToString:@"bevelDepth"]) spec.bevelDepth = numberValue;
    else if ([property isEqualToString:@"bevelSegments"]) spec.bevelSegments = static_cast<aurea::u32>(std::max(0.f, numberValue));
    else if ([property isEqualToString:@"bevelRoundness"]) spec.bevelRoundness = numberValue;
    else if ([property isEqualToString:@"regionMaterials"]) spec.regionMaterials = numberValue > 0.5f;
    else if ([property isEqualToString:@"specular"]) spec.specular = numberValue;
    else if ([property isEqualToString:@"emissiveStrength"]) spec.emissiveStrength = numberValue;
    else if ([property isEqualToString:@"sideMetallic"]) spec.side.metallic = numberValue;
    else if ([property isEqualToString:@"sideRoughness"]) spec.side.roughness = numberValue;
    else if ([property isEqualToString:@"bevelMetallic"]) spec.bevelMat.metallic = numberValue;
    else if ([property isEqualToString:@"bevelRoughness"]) spec.bevelMat.roughness = numberValue;
    else if ([property isEqualToString:@"style"]) spec.style = static_cast<aurea::u32>(std::clamp(numberValue + .5f, 0.f, 2.f));
    else if ([property isEqualToString:@"glowSize"]) spec.glowSize = numberValue;
    else if ([property isEqualToString:@"glowStrength"]) spec.glowStrength = numberValue;
    else if ([property isEqualToString:@"dropLength"]) spec.dropLength = numberValue;
    else if ([property isEqualToString:@"dropAngle"]) spec.dropAngle = numberValue;
    else if ([property isEqualToString:@"toonSideAuto"]) spec.toonSideAuto = numberValue > 0.5f;
    else if ([property isEqualToString:@"toonHighlight"]) spec.toonHighlight = numberValue;
    else if ([property isEqualToString:@"outlineWidth"]) spec.outlineWidth = numberValue;
    else if ([property isEqualToString:@"helix"]) spec.helix = numberValue > .5f;
    else if ([property isEqualToString:@"helixRadius"]) spec.helixRadius = numberValue;
    else if ([property isEqualToString:@"helixTurns"]) spec.helixTurns = numberValue;
    else if ([property isEqualToString:@"helixPitch"]) spec.helixPitch = numberValue;
    else if ([property isEqualToString:@"helixPhase"]) spec.helixPhase = numberValue;
    else if ([property isEqualToString:@"tubular"]) spec.tubular = numberValue > .5f;
    else if ([property isEqualToString:@"tubeRadius"]) spec.tubeRadius = numberValue;
    else return NO;
    return e->set_text3d(static_cast<aurea::u64>(layerId), spec).ok();
}

- (int32_t)lastText3DStatus {
    auto* e = self.engine;
    return e ? e->last_text3d_status() : 0;
}

- (BOOL)setText3DColor:(long long)layerId region:(uint32_t)region values:(NSArray<NSNumber*>*)values {
    auto* e = self.engine; aurea::scene3d::Text3DSpec spec;
    if (!e || values.count != 4 || !e->query_text3d(layerId, spec)) return NO;
    aurea::Vec4 color{values[0].floatValue, values[1].floatValue, values[2].floatValue, values[3].floatValue};
    if (region == 0) spec.color = color;
    else if (region == 1) spec.side.color = color;
    else if (region == 2) spec.bevelMat.color = color;
    else if (region == 3) spec.emissive = {color.x, color.y, color.z};
    else if (region == 4) spec.toonSideColor = aurea::Vec4{color.x, color.y, color.z, 1.0f};   // 0.5.4 Cartoon: lateral
    else if (region == 5) spec.outlineColor = aurea::Vec4{color.x, color.y, color.z, 1.0f};    // 0.5.4 Cartoon: contorno
    else if (region == 6) spec.glowColor = aurea::Vec4{color.x, color.y, color.z, 1.0f};       // 2.0.0 Halo: no meio
    else if (region == 7) spec.glowEdgeColor = aurea::Vec4{color.x, color.y, color.z, 1.0f};   // 2.0.0 Halo: nas pontas
    else return NO;
    return e->set_text3d(layerId, spec).ok();
}
- (BOOL)applyText3DPreset:(long long)layerId preset:(uint32_t)preset {
    auto* e = self.engine;
    return e && e->apply_text3d_preset(static_cast<aurea::u64>(layerId), preset);
}
- (NSArray<NSNumber*>*)text3DOutline:(long long)layerId {
    auto* e = self.engine;
    float v[aurea::Engine::kText3DOutlineFloats]{};
    if (!e || !e->query_text3d_outline(static_cast<aurea::u64>(layerId), v)) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:aurea::Engine::kText3DOutlineFloats];
    for (aurea::u32 i = 0; i < aurea::Engine::kText3DOutlineFloats; ++i) [out addObject:@(v[i])];
    return out;
}
- (BOOL)setText3DOutline:(long long)layerId param:(uint32_t)param value:(float)value {
    auto* e = self.engine;
    return e && e->set_text3d_outline(static_cast<aurea::u64>(layerId), param, value);
}
- (BOOL)toggleText3DOutlineKey:(long long)layerId group:(uint32_t)group {
    auto* e = self.engine;
    return e && e->toggle_text3d_outline_key(static_cast<aurea::u64>(layerId), group);
}
- (NSArray<NSNumber*>*)text3DMaterialKeys:(long long)layerId {
    auto* e = self.engine;
    float v[aurea::Engine::kText3DMaterialKeyFloats]{};
    if (!e || !e->query_text3d_material_keys(static_cast<aurea::u64>(layerId), v)) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:aurea::Engine::kText3DMaterialKeyFloats];
    for (aurea::u32 i = 0; i < aurea::Engine::kText3DMaterialKeyFloats; ++i) [out addObject:@(v[i])];
    return out;
}
- (BOOL)toggleText3DMaterialKey:(long long)layerId row:(uint32_t)row {
    auto* e = self.engine;
    return e && e->toggle_text3d_material_key(static_cast<aurea::u64>(layerId), row);
}
- (NSArray<NSNumber*>*)objectLight:(long long)layerId {
    auto* e = self.engine;
    float v[aurea::Engine::kObjectLightFloats]{};
    if (!e || !e->query_object_light(static_cast<aurea::u64>(layerId), v)) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:aurea::Engine::kObjectLightFloats];
    for (aurea::u32 i = 0; i < aurea::Engine::kObjectLightFloats; ++i) [out addObject:@(v[i])];
    return out;
}
- (BOOL)setObjectLight:(long long)layerId param:(uint32_t)param value:(float)value {
    auto* e = self.engine;
    return e && e->set_object_light_param(static_cast<aurea::u64>(layerId), param, value);
}
- (BOOL)toggleObjectLightKey:(long long)layerId param:(uint32_t)param {
    auto* e = self.engine;
    return e && e->toggle_object_light_key(static_cast<aurea::u64>(layerId), param);
}
- (NSArray<NSNumber*>*)text3DAnim:(long long)layerId {
    auto* e = self.engine;
    constexpr aurea::u32 k = 3 * aurea::Engine::kText3DAnimFloats;
    float v[k]{};
    if (!e || !e->query_text3d_anim(static_cast<aurea::u64>(layerId), v)) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:k];
    for (aurea::u32 i = 0; i < k; ++i) [out addObject:@(v[i])];
    return out;
}
- (BOOL)applyText3DAnim:(long long)layerId preset:(int32_t)preset mode:(uint32_t)mode unit:(uint32_t)unit
               duration:(float)duration stagger:(float)stagger {
    auto* e = self.engine;
    return e && e->apply_text3d_anim(static_cast<aurea::u64>(layerId), preset, mode, unit, duration, stagger);
}
- (BOOL)modelUnlitColors:(long long)layerId {
    auto* engine = self.engine;
    return engine && engine->model_unlit_colors(layerId);
}
- (BOOL)setModelUnlitColors:(long long)layerId enabled:(BOOL)enabled {
    auto* engine = self.engine;
    return engine && engine->set_model_unlit_colors(layerId, enabled);
}
- (NSArray<NSNumber*>*)modelShadows:(long long)layerId {
    auto* e = self.engine; float v[2]{}; if (!e || !e->query_model_shadows(layerId, v)) return @[]; return @[@(v[0]), @(v[1])];
}
- (BOOL)setModelShadows:(long long)layerId cast:(BOOL)cast receive:(BOOL)receive {
    auto* e = self.engine; return e && e->set_model_shadows(layerId, cast, receive);
}
- (int32_t)modelInterior:(long long)layerId {
    auto* e = self.engine; return e ? e->query_model_interior(static_cast<u64>(layerId)) : -1;
}
- (BOOL)setModelInterior:(long long)layerId on:(BOOL)on {
    auto* e = self.engine; return e && e->set_model_interior(static_cast<u64>(layerId), on);
}
- (NSData*)materialPreview:(long long)layerId material:(uint32_t)material size:(uint32_t)size {
    auto* e = self.engine;
    std::vector<u8> rgba;
    if (!e || !e->material_preview(static_cast<u64>(layerId), material, size, rgba) || rgba.empty()) return nil;
    return [NSData dataWithBytes:rgba.data() length:rgba.size()];
}
- (NSData*)text3DPresetPreview:(uint32_t)preset size:(uint32_t)size {
    auto* e = self.engine;
    std::vector<u8> rgba;
    if (!e || !e->text3d_preset_preview(preset, size, rgba) || rgba.empty()) return nil;
    return [NSData dataWithBytes:rgba.data() length:rgba.size()];
}
- (NSData*)sceneCardPreview:(uint32_t)kind index:(uint32_t)index width:(uint32_t)width height:(uint32_t)height {
    auto* e = self.engine;
    std::vector<u8> rgba;
    if (!e || !e->scene_card_preview(kind, index, width, height, rgba) || rgba.empty()) return nil;
    return [NSData dataWithBytes:rgba.data() length:rgba.size()];
}
// --- Painel do modelo 3D (EngineModelPanel.cpp, EngineAeLayers.cpp) ---------------
- (NSArray<NSString*>*)modelAnimationClips:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    const auto names = e->model_animation_clips(static_cast<u64>(layerId));
    NSMutableArray<NSString*>* out = [NSMutableArray arrayWithCapacity:names.size()];
    for (const auto& n : names) [out addObject:[NSString stringWithUTF8String:n.c_str()] ?: @""];
    return out;
}
- (int32_t)modelAnimationClip:(long long)layerId {
    auto* e = self.engine; return e ? e->model_animation_clip(static_cast<u64>(layerId)) : -1;
}
- (BOOL)setModelAnimationClip:(long long)layerId clip:(int32_t)clip {
    auto* e = self.engine; return e && e->set_model_animation_clip(static_cast<u64>(layerId), clip);
}
- (BOOL)setModelAnimationParam:(long long)layerId param:(uint32_t)param value:(float)value {
    auto* e = self.engine; return e && e->set_model_animation_param(static_cast<u64>(layerId), param, value);
}
- (BOOL)toggleModelAnimationKey:(long long)layerId {
    auto* e = self.engine; return e && e->toggle_model_animation_key(static_cast<u64>(layerId));
}
- (BOOL)toggleModelAnimationParamKey:(long long)layerId param:(uint32_t)param {
    auto* e = self.engine; return e && e->toggle_model_animation_param_key(static_cast<u64>(layerId), param);
}
- (NSArray<NSNumber*>*)modelAnimation:(long long)layerId {
    auto* e = self.engine;
    // v76: os 14 valores (Começar em, De trás para frente, Ida e volta, Velocidade com ◆).
    f32 values[aurea::Engine::kModelAnimationValuesV76]{};
    if (!e || !e->query_model_animation(static_cast<u64>(layerId), values, aurea::Engine::kModelAnimationValuesV76)) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:aurea::Engine::kModelAnimationValuesV76];
    for (u32 i = 0; i < aurea::Engine::kModelAnimationValuesV76; ++i) [out addObject:@(values[i])];
    return out;
}
- (BOOL)placeModelLayer:(long long)layerId mode:(uint32_t)mode {
    auto* e = self.engine; return e && e->place_model_layer(static_cast<u64>(layerId), mode);
}
- (BOOL)resetLayerPosition:(long long)layerId {
    auto* e = self.engine; return e && e->reset_layer_position(static_cast<u64>(layerId));
}
- (NSArray<NSNumber*>*)materialEmission:(long long)layerId material:(uint32_t)material {
    auto* e = self.engine;
    f32 values[4]{};
    if (!e || !e->query_material_emission(static_cast<u64>(layerId), material, values, 4)) return @[];
    return @[@(values[0]), @(values[1]), @(values[2]), @(values[3])];
}
- (BOOL)applyModelMaterialPreset:(long long)layerId preset:(uint32_t)preset {
    auto* e = self.engine; return e && e->apply_model_material_preset(static_cast<u64>(layerId), preset);
}
- (int32_t)modelMaterialPreset:(long long)layerId {
    auto* e = self.engine; return e ? e->model_material_preset(static_cast<u64>(layerId)) : -1;
}
- (BOOL)applyModelMaterialPreset:(long long)layerId preset:(uint32_t)preset material:(uint32_t)material {
    auto* e = self.engine; return e && e->apply_model_material_preset(static_cast<u64>(layerId), preset, material);
}
- (int32_t)modelMaterialPreset:(long long)layerId material:(uint32_t)material {
    auto* e = self.engine; return e ? e->model_material_preset(static_cast<u64>(layerId), material) : -1;
}
- (NSArray<NSNumber*>*)materialLobes:(long long)layerId material:(uint32_t)material {
    auto* e = self.engine;
    f32 values[aurea::Engine::kMaterialLobeValues]{};
    if (!e || !e->query_material_lobes(static_cast<u64>(layerId), material, values, aurea::Engine::kMaterialLobeValues)) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:aurea::Engine::kMaterialLobeValues];
    for (f32 value : values) [out addObject:@(value)];
    return out;
}
- (NSData*)modelMaterialPresetPreview:(long long)layerId preset:(uint32_t)preset size:(uint32_t)size {
    auto* e = self.engine;
    std::vector<u8> rgba;
    if (!e || !e->model_material_preset_preview(static_cast<u64>(layerId), preset, size, rgba) || rgba.empty()) return nil;
    return [NSData dataWithBytes:rgba.data() length:rgba.size()];
}
- (BOOL)toggleMaterialKeys:(long long)layerId material:(uint32_t)material paramMask:(uint32_t)paramMask {
    auto* e = self.engine; return e && e->toggle_material_keys(static_cast<u64>(layerId), material, paramMask);
}
- (BOOL)setMaterialTextureImage:(long long)layerId material:(uint32_t)material path:(NSString*)path {
    auto* e = self.engine;
    return e && path && e->set_material_texture_image(static_cast<aurea::u64>(layerId), material, path.UTF8String).ok();
}
- (BOOL)setMaterialTextureLayer:(long long)layerId material:(uint32_t)material source:(long long)source {
    auto* e = self.engine;
    return e && e->set_material_texture_layer(static_cast<aurea::u64>(layerId), material, static_cast<aurea::u64>(source)).ok();
}
- (BOOL)clearMaterialTexture:(long long)layerId material:(uint32_t)material {
    auto* e = self.engine;
    return e && e->clear_material_texture(static_cast<aurea::u64>(layerId), material).ok();
}
- (NSDictionary<NSString*, id>*)materialTexture:(long long)layerId material:(uint32_t)material {
    auto* e = self.engine;
    aurea::u64 ref = 0;
    std::string name;
    const aurea::u32 kind = e ? e->query_material_texture(static_cast<aurea::u64>(layerId), material, &ref, &name) : 0;
    return @{@"kind": @(kind), @"ref": @(static_cast<long long>(ref)), @"name": [NSString stringWithUTF8String:name.c_str()] ?: @""};
}
- (NSArray<NSNumber*>*)materialTextureLayers:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    const std::vector<aurea::u64> ids = e->material_texture_layers(static_cast<aurea::u64>(layerId));
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:ids.size()];
    for (aurea::u64 id : ids) [out addObject:@(static_cast<long long>(id))];
    return out;
}
- (int64_t)removeGaps { auto* e = self.engine; return e ? e->remove_gaps() : 0; }
- (BOOL)editClipTime:(long long)layerId operation:(uint32_t)operation amount:(int64_t)amount previous:(long long)previous next:(long long)next {
    // Preserve the order of pending text/effect edits and the timeline edit.
    [self flush];
    auto* e = self.engine; return e && e->edit_clip_time(layerId, operation, amount, previous, next);
}
- (uint32_t)queryClipTimeActions:(long long)layerId frame:(int64_t)frame {
    auto* e = self.engine; return e ? e->query_clip_time_actions(layerId, frame) : 0;
}
// Omega timeline (área 03, P1-8): alça de velocidade.
- (BOOL)stretchLayerSpan:(long long)layerId start:(int64_t)start end:(int64_t)end {
    auto* e = self.engine; return e && e->stretch_layer_span(static_cast<aurea::u64>(layerId), start, end);
}
// Omega painel: (área 04) painel da camada — EngineOmegaLayer.cpp.
- (uint32_t)queryLayerPanel:(long long)layerId frame:(int64_t)frame {
    auto* e = self.engine; return e ? e->query_layer_panel(static_cast<aurea::u64>(layerId), frame) : 0;
}
- (BOOL)moveLayerToPlayhead:(long long)layerId frame:(int64_t)frame alignEnd:(BOOL)alignEnd {
    auto* e = self.engine; return e && e->move_layer_to_playhead(static_cast<aurea::u64>(layerId), frame, alignEnd == YES);
}
- (BOOL)retimeLayerToPlayhead:(long long)layerId edge:(uint32_t)edge frame:(int64_t)frame {
    auto* e = self.engine; return e && e->retime_layer_to_playhead(static_cast<aurea::u64>(layerId), edge, frame);
}
- (BOOL)setLayerSpeedBaked:(long long)layerId speed:(float)speed {
    auto* e = self.engine; return e && e->set_layer_speed_baked(static_cast<aurea::u64>(layerId), speed);
}
- (BOOL)trimComposition:(int64_t)frame { auto* e = self.engine; return e && e->trim_composition(frame); }

- (long long)duckAudio:(long long)music voice:(long long)voice amountDb:(float)amount sensitivity:(float)sensitivity
                 down:(float)down up:(float)up {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const auto result = e->duck_audio(static_cast<aurea::u64>(music), static_cast<aurea::u64>(voice), amount, sensitivity, down, up);
    return result.ok() ? static_cast<long long>(*result) : -static_cast<long long>(result.status().code());
}

- (int)cleanLayerAudio:(long long)layerId denoise:(float)denoise voice:(float)voice folder:(NSString*)folder {
    auto* e = self.engine;
    if (!e || !folder) return static_cast<int>(aurea::Errc::InvalidState);
    return static_cast<int>(e->clean_layer_audio(static_cast<aurea::u64>(layerId), denoise, voice, folder.UTF8String).code());
}

- (int)splitLayerVoice:(long long)layerId folder:(NSString*)folder voiceName:(NSString*)voiceName musicName:(NSString*)musicName {
    auto* e = self.engine;
    if (!e || folder.length == 0 || !voiceName || !musicName) return static_cast<int>(aurea::Errc::InvalidState);
    return static_cast<int>(e->split_layer_voice(static_cast<aurea::u64>(layerId), folder.UTF8String, voiceName.UTF8String, musicName.UTF8String, nullptr).code());
}

- (float)audioCleanProgress:(BOOL)cancel {
    auto* e = self.engine;
    if (!e) return -1.0f;
    if (cancel) e->cancel_audio_clean();
    return e->audio_clean_progress();
}

- (NSArray<NSNumber*>*)audioCleanState:(long long)layerId {
    auto* e = self.engine;
    aurea::Engine::AudioCleanState state;
    if (!e || !e->audio_clean_state(static_cast<aurea::u64>(layerId), state)) return @[];
    return @[@(state.denoise), @(state.voice), @(state.stale ? 1.0f : 0.0f)];
}

- (int)exportAudioFile:(NSString*)path {
    auto* e = self.engine;
    if (!e || path.length == 0) return static_cast<int>(aurea::Errc::InvalidState);
    return static_cast<int>(e->export_audio_file(path.UTF8String).code());
}

- (long long)detectBeatsForLayer:(long long)layerId bpm:(double*)bpm {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const auto result = e->detect_beats(static_cast<aurea::u64>(layerId), bpm);
    return result.ok() ? static_cast<long long>(*result) : -static_cast<long long>(result.status().code());
}

- (NSArray<NSNumber*>*)motionBlurSettings {
    auto* e = self.engine;
    aurea::MotionBlurSettings settings;
    if (!e || !e->query_motion_blur_settings(settings)) return @[];
    return @[@(settings.enabled), @(settings.shutterAngle), @(settings.shutterPhase),
             @(settings.samples), @(settings.adaptiveLimit), @(settings.previewSamples), @(settings.vectorBlur)];
}
- (BOOL)setMotionBlurVector:(BOOL)on {
    auto* e = self.engine;
    return e && e->set_motion_blur_vector(on);
}
- (void)setMotionBlurSettings:(BOOL)enabled shutter:(float)shutter {
    auto* e = self.engine;
    aurea::MotionBlurSettings settings;
    if (e && e->query_motion_blur_settings(settings))
        (void)e->set_motion_blur_settings(enabled, shutter, settings.shutterPhase, settings.samples, settings.adaptiveLimit);
}
- (BOOL)setMotionBlurSettings:(BOOL)enabled shutter:(float)shutter phase:(float)phase
                      samples:(uint32_t)samples adaptiveLimit:(uint32_t)adaptiveLimit {
    auto* e = self.engine;
    return e && e->set_motion_blur_settings(enabled, shutter, phase, samples, adaptiveLimit);
}

- (NSDictionary<NSString*, id>*)textForLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e) return nil;
    aurea::TextData t;
    if (!e->query_text(static_cast<aurea::u64>(layerId), t)) return nil;
    return @{
        @"content": [NSString stringWithUTF8String:t.content.c_str()] ?: @"",
        @"size": @(t.size),
        @"fontFamily": [NSString stringWithUTF8String:t.fontFamily.c_str()] ?: @"",
        @"fontWeight": @(t.fontWeight),
        @"fontItalic": @(t.fontItalic),
        @"alignment": @(t.alignment),
        @"strokeWidth": @(t.strokeWidth),
        @"color": @[@(t.color.x), @(t.color.y), @(t.color.z), @(t.color.w)],
        @"strokeColor": @[@(t.strokeColor.x), @(t.strokeColor.y), @(t.strokeColor.z), @(t.strokeColor.w)],
    };
}

- (BOOL)setTextFontForLayer:(long long)layerId family:(NSString*)family weight:(uint32_t)weight italic:(BOOL)italic path:(NSString*)path {
    auto* e = self.engine;
    return e && e->set_text_font(static_cast<aurea::u64>(layerId),
                                 family.UTF8String ?: "", weight, italic != NO, path.UTF8String ?: "");
}

- (void)setText:(long long)layerId content:(NSString*)content {
    if (auto c = _batch.add(CommandType::TextSetContent)) {
        c->layer_ref.layer = layer_of(layerId);
        const aurea::ios::StringRef s = _batch.add_string(content.UTF8String);
        c->stringOffset = s.offset;
        c->stringLength = s.length;
    }
    [self flush];
}

- (void)setText:(long long)layerId size:(float)size {
    if (auto c = _batch.add(CommandType::TextSetSize)) {
        c->text_size.layer = layer_of(layerId);
        c->text_size.size = size;
    }
    [self flush];
}

- (void)setText:(long long)layerId colorR:(float)r g:(float)g b:(float)b a:(float)a {
    if (auto c = _batch.add(CommandType::TextSetColor)) {
        c->text_color.layer = layer_of(layerId);
        c->text_color.r = r; c->text_color.g = g; c->text_color.b = b; c->text_color.a = a;
    }
    [self flush];
}

- (void)setText:(long long)layerId alignment:(uint32_t)alignment {
    if (auto c = _batch.add(CommandType::TextSetAlignment)) {
        c->text_align.layer = layer_of(layerId);
        c->text_align.alignment = alignment;
    }
    [self flush];
}

- (void)setText:(long long)layerId strokeWidth:(float)width {
    if (auto c = _batch.add(CommandType::TextSetStrokeWidth)) {
        c->text_stroke_width.layer = layer_of(layerId);
        c->text_stroke_width.width = width;
    }
    [self flush];
}

- (NSInteger)addTextAnimator:(long long)layerId props:(uint32_t)props {
    if (auto* e = self.engine) return e->add_text_animator(static_cast<aurea::u64>(layerId), props);
    return -1;
}

- (void)removeTextAnimator:(long long)layerId index:(uint32_t)index {
    if (auto* e = self.engine) (void)e->remove_text_animator(static_cast<aurea::u64>(layerId), index);
}

- (NSInteger)duplicateTextAnimator:(long long)layerId index:(uint32_t)index {
    if (auto* e = self.engine) return e->duplicate_text_animator(static_cast<aurea::u64>(layerId), index);
    return -1;
}

- (BOOL)moveTextAnimator:(long long)layerId from:(uint32_t)from to:(uint32_t)to {
    if (auto* e = self.engine) return e->move_text_animator(static_cast<aurea::u64>(layerId), from, to);
    return NO;
}

- (void)setTextAnimParam:(long long)layerId index:(uint32_t)index param:(uint32_t)param value:(float)value {
    if (auto* e = self.engine) {
        (void)e->set_text_anim_param(static_cast<aurea::u64>(layerId), index, param, value);
    }
}

+ (NSArray<NSNumber*>*)textMotionCatalog {
    NSMutableArray<NSNumber*>* out = [NSMutableArray array];
    for (aurea::u32 id = 1; id <= aurea::text::motion_count(); ++id) {
        const aurea::text::MotionSpec* s = aurea::text::motion_spec(id);
        [out addObjectsFromArray:@[@(static_cast<int>(s->category)), @(s->basedOn), @(s->random ? 1 : 0), @(s->out ? 1 : 0), @0]];
        for (const aurea::text::MotionParam& p : s->params)
            [out addObjectsFromArray:@[@(static_cast<int>(p.label)), @(p.min), @(p.max), @(p.value)]];
    }
    return out;
}
+ (NSArray<NSNumber*>*)textMotionSample:(uint32_t)motion progress:(float)progress {
    constexpr aurea::u32 n = aurea::text::kMotionSampleLetters * aurea::text::kMotionSampleFloats;
    aurea::f32 v[n];
    if (aurea::text::motion_sample(motion, progress, v, n) == 0) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:n];
    for (aurea::f32 x : v) [out addObject:@(x)];
    return out;
}
- (NSInteger)applyTextMotion:(long long)layerId motion:(uint32_t)motion replace:(NSInteger)replace {
    auto* e = self.engine;
    return e ? e->apply_text_motion(static_cast<aurea::u64>(layerId), motion, static_cast<aurea::i32>(replace)) : -1;
}
- (BOOL)resetTextMotion:(long long)layerId index:(uint32_t)index {
    auto* e = self.engine;
    return e && e->reset_text_motion(static_cast<aurea::u64>(layerId), index);
}
- (NSInteger)copyTextMotions:(long long)layerId index:(NSInteger)index {
    auto* e = self.engine;
    return e ? e->copy_text_motions(static_cast<aurea::u64>(layerId), static_cast<aurea::i32>(index)) : 0;
}
- (NSInteger)pasteTextMotions:(long long)layerId {
    auto* e = self.engine;
    return e ? e->paste_text_motions(static_cast<aurea::u64>(layerId)) : 0;
}
- (BOOL)hasTextMotionClipboard {
    auto* e = self.engine;
    return e && e->has_text_motion_clipboard();
}
- (NSArray<NSNumber*>*)textAnimatorFields:(long long)layerId index:(uint32_t)index {
    auto* e = self.engine;
    if (!e) return @[];
    std::vector<aurea::f32> values(aurea::text::kTextAnimatorFieldCount);
    if (e->query_text_animator_fields(static_cast<aurea::u64>(layerId), index, values.data(), static_cast<aurea::u32>(values.size())) == 0) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:values.size()];
    for (aurea::f32 v : values) [out addObject:@(v)];
    return out;
}
- (BOOL)setTextAnimatorField:(long long)layerId index:(uint32_t)index field:(uint32_t)field value:(float)value {
    auto* e = self.engine;
    return e && e->set_text_animator_field(static_cast<aurea::u64>(layerId), index, field, value);
}
- (NSArray<NSNumber*>*)textAnimValues:(long long)layerId index:(uint32_t)index keys:(NSArray<NSNumber*>*)keys {
    auto* e = self.engine;
    if (!e || keys.count == 0) return @[];
    std::vector<aurea::u32> list;
    list.reserve(keys.count);
    for (NSNumber* n in keys) list.push_back(n.unsignedIntValue);
    std::vector<aurea::f32> values(list.size() * 2);
    (void)e->query_text_anim_values(static_cast<aurea::u64>(layerId), index, list.data(), static_cast<aurea::u32>(list.size()), values.data());
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:values.size()];
    for (aurea::f32 v : values) [out addObject:@(v)];
    return out;
}
- (NSInteger)addTextSelector:(long long)layerId index:(uint32_t)index type:(uint32_t)type {
    auto* e = self.engine;
    return e ? e->add_text_selector(static_cast<aurea::u64>(layerId), index, type) : -1;
}
- (BOOL)removeTextSelector:(long long)layerId index:(uint32_t)index selector:(uint32_t)selector {
    auto* e = self.engine;
    return e && e->remove_text_selector(static_cast<aurea::u64>(layerId), index, selector);
}
- (void)toggleTextAnimKey:(long long)layerId index:(uint32_t)index param:(uint32_t)param {
    if (auto* e = self.engine) {
        (void)e->toggle_text_anim_key(static_cast<aurea::u64>(layerId), index, param);
    }
}

- (BOOL)applyMotionTextPreset:(long long)layerId preset:(uint32_t)preset {
    if (auto* e = self.engine) return e->apply_motion_text_preset(static_cast<aurea::u64>(layerId), preset);
    return NO;
}

- (BOOL)applyTextPreset:(long long)layerId preset:(uint32_t)preset {
    if (auto* e = self.engine) return e->apply_text_preset(static_cast<aurea::u64>(layerId), preset);
    return NO;
}

- (int32_t)explodeText:(long long)layerId mode:(uint32_t)mode keepOriginal:(BOOL)keepOriginal {
    auto* e = self.engine;
    if (!e) return -1;
    auto r = e->explode_text(static_cast<aurea::u64>(layerId), mode, keepOriginal);
    return r ? static_cast<int32_t>(*r) : -1;
}

- (void)setShape:(long long)layerId param:(uint32_t)param value:(float)value {
    if (auto c = _batch.add(CommandType::ShapeSetParam)) {
        c->shape_param.layer = layer_of(layerId);
        c->shape_param.param = param;
        c->shape_param.value = value;
    }
}

- (void)setShape:(long long)layerId fillR:(float)r g:(float)g b:(float)b a:(float)a {
    if (auto c = _batch.add(CommandType::ShapeSetFill)) {
        c->text_color.layer = layer_of(layerId);
        c->text_color.r = r; c->text_color.g = g; c->text_color.b = b; c->text_color.a = a;
    }
}

- (void)setShape:(long long)layerId strokeR:(float)r g:(float)g b:(float)b a:(float)a {
    if (auto c = _batch.add(CommandType::ShapeSetStroke)) {
        c->text_color.layer = layer_of(layerId);
        c->text_color.r = r; c->text_color.g = g; c->text_color.b = b; c->text_color.a = a;
    }
}

- (int)addPartEffect:(uint32_t)type part:(uint32_t)part forLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e) return -1;
    const auto id = e->add_part_effect(static_cast<aurea::u64>(layerId), type, part);
    return id.ok() ? static_cast<int>(*id) : -1;
}

- (BOOL)setEffectImage:(NSString *)path effect:(uint32_t)effect forLayer:(long long)layerId {
    auto* e = self.engine;
    return e && path && e->set_effect_image(static_cast<aurea::u64>(layerId), effect, path.UTF8String).ok();
}

- (NSString *)effectImageName:(uint32_t)effect forLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @"";
    return [NSString stringWithUTF8String:e->effect_image_name(static_cast<aurea::u64>(layerId), effect).c_str()] ?: @"";
}

- (NSArray<NSString *> *)modelPartNames:(long long)layerId {
    return [self modelPartNames:layerId includeJoints:NO];
}
- (NSArray<NSString *> *)modelPartNames:(long long)layerId includeJoints:(BOOL)includeJoints {
    auto* e = self.engine;
    NSMutableArray<NSString *>* out = [NSMutableArray array];
    if (!e) return out;
    for (const auto& name : e->model_part_names(static_cast<aurea::u64>(layerId), includeJoints))
        [out addObject:[NSString stringWithUTF8String:name.c_str()] ?: @""];
    return out;
}

- (BOOL)setCameraTrack:(uint32_t)mode forLayer:(long long)layerId {
    auto* e = self.engine;
    return e && e->start_camera_track(static_cast<aurea::u64>(layerId), mode);
}

- (void)setModelTransformInScene:(uint64_t)scene modelIndex:(uint32_t)modelIndex
                              x:(float)x y:(float)y z:(float)z
                             sx:(float)sx sy:(float)sy sz:(float)sz
                             rx:(float)rx ry:(float)ry rz:(float)rz {
    if (auto c = _batch.add(CommandType::SceneSetModelTransform)) {
        c->scene_model_transform.scene = aurea::Scene3DId::unpack(scene);
        c->scene_model_transform.modelIndex = modelIndex;
        c->scene_model_transform.x = x; c->scene_model_transform.y = y; c->scene_model_transform.z = z;
        c->scene_model_transform.sx = sx; c->scene_model_transform.sy = sy; c->scene_model_transform.sz = sz;
        c->scene_model_transform.rx = rx; c->scene_model_transform.ry = ry; c->scene_model_transform.rz = rz;
    }
    [self flush];
}

- (void)setMaterialInScene:(uint64_t)scene modelIndex:(uint32_t)modelIndex
             materialIndex:(uint32_t)materialIndex param:(uint32_t)param value:(float)value {
    if (auto c = _batch.add(CommandType::SceneSetMaterialParam)) {
        c->scene_material.scene = aurea::Scene3DId::unpack(scene);
        c->scene_material.modelIndex = modelIndex;
        c->scene_material.materialIndex = materialIndex;
        c->scene_material.param = param;
        c->scene_material.value = value;
    }
    [self flush];
}

- (NSArray<NSNumber*>*)sceneSettings {
    auto* e = self.engine; if (!e) return @[];
    float post[6]{}, floor[8]{}, fog[6]{};
    e->query_scene3d_post(post); e->query_scene_floor(floor); e->query_scene3d_fog(fog);
    float ao[3]{}; e->query_scene3d_ao(ao);   // [15..17] (0.5.1): oclusão ambiente
    float wet[2]{0.f, 260.f}; e->query_scene_floor_wetness(wet);   // [18..19] (0.5.2): chão molhado
    float rt[2]{0.f, 1.f}; e->query_scene3d_raytracing(rt);
    // [8] (0.4.1): 1 = o chão é o "Reflective Floor". [9..14] (0.4.6): névoa
    // (ligada, densidade, raios, cor RGB). Par do Android (nativeSceneSettings).
    return @[@(e->studio_environment()), @(floor[0]), @(post[0]), @(post[1]), @(post[2]), @(post[3]), @(post[4]), @(post[5]),
             @(aurea::Engine::is_reflective_floor(floor) ? 1.f : 0.f),
             @(fog[0]), @(fog[1]), @(fog[2]), @(fog[3]), @(fog[4]), @(fog[5]), @(ao[0]), @(ao[1]), @(ao[2]), @(wet[0]), @(wet[1]),
             // [20..26] (1.2.0, relatório #22): o chão {r, g, b, rugosidade, refletividade, contato, fade}.
             @(floor[1]), @(floor[2]), @(floor[3]), @(floor[4]), @(floor[5]), @(floor[6]), @(floor[7]),
             // [27..28] (1.2.0 F2): traçado de raios {modo 0/1/2, força do GI 0..2}. Par do Android.
             @(rt[0]), @(rt[1]),
             // [29..30]: ambiente pronto que a cena segue (-1 = nenhum) e tipo de chão (0..4). Par do Android.
             @(e->scene3d_mood()), @(e->scene_floor_look())];
}
- (BOOL)setSceneSetting:(uint32_t)parameter value:(float)value {
    if (!self.engine || !std::isfinite(value)) return NO;
    auto& e = *self.engine;
    // Painel Ambiente 3D: ambiente pronto (30) e tipo de chão (31). Par do Android.
    if (parameter == 30) return value >= 0 && e.apply_scene3d_mood(static_cast<aurea::u32>(value)) ? YES : NO;
    if (parameter == 31) return value >= 0 && e.set_scene_floor_look(static_cast<aurea::u32>(value)) ? YES : NO;
    float post[6]{}, floor[8]{}, fog[6]{};
    e.query_scene3d_post(post); e.query_scene_floor(floor); e.query_scene3d_fog(fog);
    switch (parameter) {
    case 0: {
        // Fonte de luz (0.3.1): só a luz. Antes este caso regravava o chão com
        // um cinza fixo (.18, rugosidade .2) e o 0 apagava o chão — a cor, o
        // reflexo, a sombra e o "Só sombra" do usuário se perdiam a cada toque.
        // Agora o chão não é tocado: ele tem os próprios chips (caso 1), e
        // acendê-lo aqui seria uma 2ª mutação = um 2º passo de desfazer (a ponte
        // não abre grupo; o grupo do gesto só vale pela fila de comandos).
        // Estúdio > 0: o motor já tira o HDRI importado. Neutro (0): o HDRI sai
        // aqui (o HDRI vence o estúdio no render). Mutação sem efeito fica fora.
        const auto preset = static_cast<aurea::u32>(std::max(0.f, value));
        if (preset > 0) return e.set_studio_environment(preset).ok();
        float environment[3]{};
        const bool hdri = e.query_environment(environment) && environment[0] > .5f;
        bool ok = true;
        if (e.studio_environment() != 0) ok = e.set_studio_environment(0).ok();
        if (hdri) ok = e.clear_hdri() && ok;
        return ok;
    }
    // Chão: 0 sem chão, 1 chão visível, 2 só sombra (shadow catcher). Saindo do
    // "Reflective Floor" o motor volta ao chão padrão (Engine::set_scene_floor_mode). Par do Android.
    case 1: return e.set_scene_floor_mode(value >= 1.5f ? 2u : value > 0 ? 1u : 0u);
    case 2: return e.set_scene3d_quality(static_cast<aurea::u32>(value));
    case 3: return e.set_scene3d_tonemap(static_cast<aurea::u32>(value), post[2]);
    case 4: return e.set_scene3d_tonemap(static_cast<aurea::u32>(post[1]), value);
    case 5: return e.set_scene3d_bloom(value > 0, post[4], post[5]);
    case 6: return e.set_scene3d_bloom(post[3] > 0, value, post[5]);
    // Limiar do bloom (mantém ligado/força atuais).
    case 7: return e.set_scene3d_bloom(post[3] > 0, post[4], value);
    // 0.4.1: o "Reflective Floor" num toque (Engine::apply_reflective_floor).
    case 8: return e.apply_reflective_floor();
    // 0.4.6: névoa volumétrica — ligar (9; sem densidade nasce leve), densidade
    // (10), raios (11); reflexos de tela (12) e oclusão ambiente (13). Par do Android.
    case 9: return e.set_scene3d_fog(value > 0, value > 0 && fog[1] <= 0 ? 0.0006f : fog[1], fog[2], fog[3], fog[4], fog[5]);
    case 10: return e.set_scene3d_fog(fog[0] > 0, value, fog[2], fog[3], fog[4], fog[5]);
    case 11: return e.set_scene3d_fog(fog[0] > 0, fog[1], value, fog[3], fog[4], fog[5]);
    case 12: e.renderer().scene_renderer().set_screen_reflections(value > 0); return YES;
    case 13: case 14: case 15: {
        float ao[3]{}; e.query_scene3d_ao(ao);
        return e.set_scene3d_ao(parameter == 13 ? value > 0 : ao[0] > 0, parameter == 14 ? value : ao[1], parameter == 15 ? value : ao[2]) ? YES : NO;
    }
    // 0.5.2: chão molhado — molhado 0..1 (16) e tamanho das poças em px (17). Par do Android.
    case 16: case 17: {
        float wet[2]{0.f, 260.f}; e.query_scene_floor_wetness(wet);
        return e.set_scene_floor_wetness(parameter == 16 ? value : wet[0], parameter == 17 ? value : wet[1]) ? YES : NO;
    }
    // 1.2.0 (relatório #22): chão e neblina componente a componente (Engine::set_scene_environment_component).
    case 18: case 19: case 20: case 21: case 22: case 23: case 24: case 25: case 26: case 27:
        return e.set_scene_environment_component(parameter - 18, value) ? YES : NO;
    // 1.2.0 F2: traçado de raios — modo (28: 0 desligado, 1 Médio, 2 Alto) e força do GI (29). Par do Android.
    case 28: case 29: {
        float rt[2]{0.f, 1.f}; e.query_scene3d_raytracing(rt);
        const auto mode = static_cast<aurea::u32>(std::clamp(parameter == 28 ? value : rt[0], 0.f, 2.f) + 0.5f);
        return e.set_scene3d_raytracing(mode, parameter == 29 ? value : rt[1]) ? YES : NO;
    }
    default: return false;
    }
}
- (NSArray<NSNumber*>*)sceneVfxSettings {
    auto* e = self.engine;
    float values[4]{};
    if (!e || !e->query_scene3d_vfx(values)) return @[];
    return @[@(values[0]), @(values[1]), @(values[2]), @(values[3])];
}
- (BOOL)setSceneVfxSetting:(uint32_t)parameter value:(float)value {
    auto* e = self.engine;
    return e && e->set_scene3d_vfx_setting(parameter, value) ? YES : NO;
}
- (BOOL)setEnvironmentBackground:(BOOL)visible {
    auto* e = self.engine;
    return e && e->set_environment_background(visible) ? YES : NO;
}
- (BOOL)setEnvironmentIntensity:(float)intensity rotation:(float)rotation {
    auto* e = self.engine;
    return e && e->set_environment_params(intensity, rotation) ? YES : NO;
}
- (BOOL)setEnvironmentBackgroundRangeStart:(long long)start end:(long long)end {
    auto* e = self.engine;
    return e && e->set_environment_background_range(start, end) ? YES : NO;
}

- (NSArray<NSNumber*>*)environment {
    auto* e = self.engine;
    if (!e) return @[];
    f32 v[3]{};
    if (!e->query_environment(v)) return @[];
    return @[@(v[0]), @(v[1]), @(v[2]), @(e->environment_background()),
             @(e->environment_background_start()), @(e->environment_background_end())];
}

- (BOOL)setObjectEnvironmentForLayer:(long long)layerId source:(uint32_t)source hdri:(long long)hdri
                           intensity:(float)intensity rotation:(float)rotation exposure:(float)exposure {
    auto* e = self.engine;
    if (!e) return NO;
    return e->set_object_environment(static_cast<aurea::u64>(layerId), source,
                                     static_cast<aurea::u64>(hdri), intensity, rotation, exposure)
               ? YES : NO;
}

- (NSArray<NSNumber*>*)objectEnvironmentForLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    f32 v[5]{};
    u64 asset = 0;
    if (!e->query_object_environment(static_cast<aurea::u64>(layerId), v, &asset)) return @[];
    return @[@(v[0]), @(asset), @(v[2]), @(v[3]), @(v[4])];
}

- (NSArray<NSNumber*>*)materialsForLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    const u32 count = std::min<u32>(4096, e->query_materials(static_cast<u64>(layerId), nullptr, 0));
    std::vector<f32> values(static_cast<usize>(count) * 8);
    const u32 written = count ? std::min(count, e->query_materials(static_cast<u64>(layerId), values.data(), count)) : 0;
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:written * 8];
    for (u32 i = 0; i < written * 8; ++i) [out addObject:@(values[i])];
    return out;
}

- (BOOL)setMaterialForLayer:(long long)layerId index:(uint32_t)index param:(uint32_t)param value:(float)value {
    auto* e = self.engine;
    return e && e->set_material_param(static_cast<u64>(layerId), index, param, value).ok() ? YES : NO;
}

// =============================================================================
// Composição
// =============================================================================
- (void)setComposition:(uint64_t)composition width:(uint32_t)width height:(uint32_t)height {
    if (auto c = _batch.add(CommandType::CompositionSetSize)) {
        c->comp_size.comp = aurea::CompositionId::unpack(composition);
        c->comp_size.width = width;
        c->comp_size.height = height;
    }
    [self flush];
}

- (void)setComposition:(uint64_t)composition fps:(double)fps {
    if (auto c = _batch.add(CommandType::CompositionSetFps)) {
        c->comp_fps.comp = aurea::CompositionId::unpack(composition);
        c->comp_fps.fps = fps;
    }
    [self flush];
}

- (void)setComposition:(uint64_t)composition duration:(int64_t)frames {
    if (auto c = _batch.add(CommandType::CompositionSetDuration)) {
        c->comp_duration.comp = aurea::CompositionId::unpack(composition);
        c->comp_duration.duration = aurea::FrameIndex{frames};
    }
    [self flush];
}

- (void)setComposition:(uint64_t)composition backgroundR:(float)r g:(float)g b:(float)b a:(float)a {
    if (auto c = _batch.add(CommandType::CompositionSetBackground)) {
        c->comp_background.comp = aurea::CompositionId::unpack(composition);
        c->comp_background.r = r; c->comp_background.g = g; c->comp_background.b = b; c->comp_background.a = a;
    }
    [self flush];
}

// =============================================================================
// Importação
// =============================================================================
- (long long)importVideo:(NSString*)path name:(NSString*)name {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    aurea::VideoImport request;
    request.sourcePath = to_std(path);
    request.displayName = to_std(name);
    const aurea::Result<aurea::u64> r = e->import_video(request);
    if (!r.ok()) {
        _lastImportError = to_ns(std::string(r.status().message()));
        return -static_cast<long long>(r.status().code());
    }
    _lastImportError = @"";
    return static_cast<long long>(*r);
}

- (long long)importVideo:(NSString*)path name:(NSString*)name windowStartUs:(int64_t)windowStartUs
               originRef:(NSString*)originRef {
    if (windowStartUs <= 0 && originRef.length == 0) return [self importVideo:path name:name];
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    aurea::VideoImport request;
    request.sourcePath = to_std(path);
    request.displayName = to_std(name);
    request.windowStartUs = std::max<int64_t>(0, windowStartUs);
    request.originRef = to_std(originRef);
    const aurea::Result<aurea::u64> r = e->import_video(request);
    if (!r.ok()) {
        _lastImportError = to_ns(std::string(r.status().message()));
        return -static_cast<long long>(r.status().code());
    }
    _lastImportError = @"";
    return static_cast<long long>(*r);
}

+ (NSDictionary<NSString*, id>*)importTrimmedMedia:(NSString*)source directory:(NSString*)directory
                                          originRef:(NSString*)originRef fileExtension:(NSString*)fileExtension
                                               inUs:(int64_t)inUs outUs:(int64_t)outUs {
    aurea::TrimmedImportRequest request;
    request.source = to_std(source);
    request.directory = to_std(directory);
    request.originRef = to_std(originRef);
    request.extension = to_std(fileExtension);
    request.inUs = inUs;
    request.outUs = outUs;
    aurea::TrimmedImportResult result;
    const aurea::Status s = aurea::import_trimmed_media(request, result);
    if (!s.ok()) {
        AUREA_LOG_INFO("trecho nao cortado (%d): %.*s", s.raw(), static_cast<int>(s.detail().size()), s.detail().data());
        return nil;
    }
    return @{ @"path": to_ns(result.path), @"windowStartUs": @(result.windowStartUs), @"windowEndUs": @(result.windowEndUs),
              @"bytes": @(result.bytes), @"sourceBytes": @(result.sourceBytes), @"reused": @(result.reused) };
}

- (NSDictionary<NSString*, id>*)probeImageSequence:(NSArray<NSString*>*)paths {
    auto* e = self.engine;
    if (!e) return @{ @"ok": @NO, @"error": @(static_cast<int>(aurea::Errc::InvalidState)), @"detail": @"" };
    std::vector<std::string> list;
    for (NSString* p in paths) list.push_back(to_std(p));
    const aurea::Result<aurea::ImageSequenceProbe> r = e->probe_image_sequence(list);
    if (!r.ok()) {
        return @{ @"ok": @NO, @"error": @(static_cast<int>(r.status().code())),
                  @"detail": to_ns(std::string(r.status().detail())) };
    }
    const aurea::ImageSequenceProbe& p = *r;
    NSMutableArray<NSNumber*>* missing = [NSMutableArray arrayWithCapacity:p.missing.size()];
    for (const aurea::i64 n : p.missing) [missing addObject:@(n)];
    return @{ @"ok": @YES, @"directory": to_ns(p.directory), @"prefix": to_ns(p.prefix), @"suffix": to_ns(p.suffix),
              @"pattern": to_ns(p.pattern), @"firstFile": to_ns(p.firstFile), @"format": to_ns(p.format),
              @"padding": @(p.padding), @"first": @(p.first), @"last": @(p.last), @"frameCount": @(p.frameCount),
              @"presentCount": @(p.presentCount), @"missingCount": @(p.missingCount), @"missing": missing,
              @"width": @(p.width), @"height": @(p.height), @"channels": @(p.channels), @"bitDepth": @(p.bitDepth),
              @"hasAlpha": @(p.hasAlpha), @"linear": @(p.linear), @"suggestedFps": @(p.suggestedFps),
              @"suggestedAlphaMode": @(static_cast<int>(p.suggestedAlpha)),
              @"suggestedColorMode": @(static_cast<int>(p.suggestedColor)), @"candidates": @(p.candidates),
              @"fromArchive": @(p.fromArchive), @"totalBytes": @(p.totalBytes) };
}

- (long long)importImageSequence:(NSArray<NSString*>*)paths fps:(double)fps alphaMode:(int)alphaMode colorMode:(int)colorMode {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    aurea::ImageSequenceImport request;
    for (NSString* p in paths) request.paths.push_back(to_std(p));
    request.fps = fps;
    request.alpha = alphaMode >= 0 && alphaMode <= 3 ? static_cast<aurea::SequenceAlphaMode>(alphaMode)
                                                     : aurea::SequenceAlphaMode::Auto;
    request.color = colorMode >= 0 && colorMode <= 2 ? static_cast<aurea::SequenceColorMode>(colorMode)
                                                     : aurea::SequenceColorMode::Auto;
    const aurea::Result<aurea::u64> r = e->import_image_sequence(request);
    if (!r.ok()) {
        _lastImportError = to_ns(std::string(r.status().message()));
        return -static_cast<long long>(r.status().code());
    }
    _lastImportError = @"";
    return static_cast<long long>(*r);
}

- (long long)importAudio:(NSString*)path name:(NSString*)name {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    aurea::VideoImport request;
    request.sourcePath = to_std(path);
    request.displayName = to_std(name);
    const aurea::Result<aurea::u64> r = e->import_audio(request);
    if (!r.ok()) {
        _lastImportError = to_ns(std::string(r.status().message()));
        return -static_cast<long long>(r.status().code());
    }
    _lastImportError = @"";
    return static_cast<long long>(*r);
}

- (long long)extractAudioFromLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const aurea::Result<aurea::u64> r = e->extract_audio(static_cast<aurea::u64>(layerId));
    if (!r.ok()) {
        _lastImportError = to_ns(std::string(r.status().message()));
        return -static_cast<long long>(r.status().code());
    }
    return static_cast<long long>(*r);
}

- (void)setImportTrimTransparent:(BOOL)on {
    if (auto* e = self.engine) e->set_import_trim_transparent(on == YES);
}

- (int)importsTrimmed {
    auto* e = self.engine;
    return e ? static_cast<int>(e->imports_trimmed()) : 0;
}

- (long long)importImageFile:(NSString*)path name:(NSString*)name {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    // A decodificação usa o MESMO carregador que o motor usa ao reabrir o
    // projeto (`ios_load_image`, ImageIO) — um caminho só, sem uma segunda
    // decodificação que pudesse dar resultado diferente.
    aurea::ImagePixels pixels;
    const std::string source = to_std(path);
    if (!aurea::ios::ios_load_image(source.c_str(), pixels, nullptr)) {
        _lastImportError = @"imagem ilegivel";
        return -static_cast<long long>(aurea::Errc::UnsupportedFormat);
    }
    const std::string display = to_std(name);
    const aurea::Result<aurea::u64> r = e->import_image(pixels.rgba.data(), pixels.width, pixels.height,
                                                        display.empty() ? source.c_str() : display.c_str(),
                                                        source.c_str(), pixels.orientation);
    if (!r.ok()) {
        _lastImportError = to_ns(std::string(r.status().message()));
        return -static_cast<long long>(r.status().code());
    }
    _lastImportError = @"";
    return static_cast<long long>(*r);
}

/// Memória do aparelho AGORA: total (physicalMemory) e o que o processo ainda
/// pode usar antes do jetsam (os_proc_available_memory). iOS não tem
/// "isLowRamDevice": até 2 GB conta como aparelho de pouca memória.
static aurea::scene3d::DeviceMemoryHint ios_memory_hint() {
    aurea::scene3d::DeviceMemoryHint h;
    h.totalBytes = static_cast<aurea::u64>(NSProcessInfo.processInfo.physicalMemory);
    const size_t available = static_cast<size_t>(aurea::ios::process_memory_headroom());
    h.availableBytes = available > 0 ? static_cast<aurea::u64>(available) : 0;
    h.lowRam = h.totalBytes > 0 && h.totalBytes <= (2ull << 30) + (256ull << 20);
    return h;
}

- (long long)importModel:(NSString*)path name:(NSString*)name {
    return [self importModel:path name:name quality:0];
}

- (long long)importModel:(NSString*)path name:(NSString*)name quality:(int)quality {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    aurea::ModelImport request;
    request.path = to_std(path);
    request.displayName = to_std(name);
    request.quality = static_cast<aurea::scene3d::ModelQuality>(std::clamp(quality, 0, 2));
    request.memory = ios_memory_hint();
    _importProgress.cancel.store(false);
    _importProgress.phase.store(aurea::scene3d::ImportPhase::Queued);
    _importProgress.fraction.store(0.0f);
    std::string detail;
    const aurea::Result<aurea::u64> r = e->import_model(request, &_importProgress, &detail);
    if (!r.ok()) {
        _lastImportError = to_ns(detail.empty() ? std::string(r.status().message()) : detail);
        return -static_cast<long long>(r.status().code());
    }
    _lastImportError = @"";
    return static_cast<long long>(*r);
}

- (NSArray<NSNumber*>*)inspectModel:(NSString*)path {
    auto* e = self.engine;
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:22];
    for (int i = 0; i < 22; ++i) [out addObject:@0];
    if (!e) return out;
    const aurea::scene3d::ModelPlan plan = e->inspect_model(to_std(path), ios_memory_hint());
    out[0] = @(plan.cost.valid ? 1 : 0);
    out[1] = @(plan.cost.exact ? 1 : 0);
    out[2] = @(plan.heavy ? 1 : 0);
    out[3] = @(plan.tooHeavy ? 1 : 0);
    out[4] = @(static_cast<int>(plan.recommended));
    out[5] = @(static_cast<long long>(plan.cost.triangles));
    out[6] = @(static_cast<long long>(plan.cost.vertices));
    out[7] = @(plan.cost.textures);
    out[8] = @(plan.cost.largestTextureSide);
    out[9] = @(static_cast<long long>(plan.budget[0].memoryBytes));
    for (aurea::u32 q = 0; q < aurea::scene3d::kModelQualityCount; ++q) {
        out[10 + q] = @(plan.fits[q] ? 1 : 0);
        out[13 + q] = @(static_cast<long long>(plan.peakBytes[q]));
        out[16 + q] = @(static_cast<long long>(plan.keptTriangles[q]));
        out[19 + q] = @(plan.budget[q].maxTextureSize);
    }
    return out;
}

+ (NSArray<NSString*>*)importPbrArchive:(NSString*)archive to:(NSString*)directory {
    std::vector<aurea::scene3d::PbrMaterialFiles> mats;
    const aurea::Status s = aurea::scene3d::import_pbr_archive(to_std(archive), to_std(directory), mats);
    NSMutableArray<NSString*>* out = [NSMutableArray array];
    [out addObject:[NSString stringWithFormat:@"%d", static_cast<int>(s.code())]];
    [out addObject:[NSString stringWithFormat:@"%zu", mats.size()]];
    for (const auto& m : mats) {
        [out addObject:to_ns(m.name)];
        [out addObject:m.normalDirectX ? @"1" : @"0"];
        for (const auto& path : m.maps) [out addObject:to_ns(path)];
        [out addObject:[NSString stringWithFormat:@"%zu", m.unknown.size()]];
        for (const auto& u : m.unknown) [out addObject:to_ns(u)];
    }
    return out;
}
+ (NSArray<NSString*>*)extractModelArchive:(NSString*)archive to:(NSString*)directory {
    std::vector<std::string> files;
    if (!aurea::package::extract_model_archive(to_std(archive), to_std(directory), files).ok()) return nil;
    NSMutableArray<NSString*>* out = [NSMutableArray arrayWithCapacity:files.size()];
    for (const auto& file : files) [out addObject:to_ns(file)];
    return out;
}

- (int)importModelProgress {
    const auto phase = static_cast<int>(_importProgress.phase.load());
    const float f = std::clamp(_importProgress.fraction.load(), 0.0f, 0.999f);
    return phase * 1000 + static_cast<int>(f * 1000.0f);
}

- (void)cancelModelImport {
    _importProgress.cancel.store(true);
}

- (NSArray<NSNumber*>*)lastModelImport {
    auto* e = self.engine;
    if (!e) return @[@0, @0, @0, @0, @0];
    const aurea::ModelImportReport r = e->last_model_import();
    return @[@(r.sourceTriangles), @(r.triangles), @(r.texturesReduced), @(r.texturesSkipped), @(static_cast<int>(r.quality))];
}

- (NSArray<NSString*>*)modelMissingTextures:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    NSMutableArray<NSString*>* out = [NSMutableArray array];
    for (const std::string& name : e->model_missing_textures(static_cast<aurea::u64>(layerId))) [out addObject:to_ns(name)];
    return out;
}

- (NSString*)modelFolder:(long long)layerId {
    auto* e = self.engine;
    return e ? to_ns(e->model_folder(static_cast<aurea::u64>(layerId))) : @"";
}

- (int)reloadModelTextures:(long long)layerId {
    auto* e = self.engine;
    if (!e) return -static_cast<int>(aurea::Errc::InvalidState);
    std::string detail;
    const aurea::Result<aurea::u32> r = e->reload_model_textures(static_cast<aurea::u64>(layerId), &detail);
    if (!r.ok()) {
        _lastImportError = to_ns(detail.empty() ? std::string(r.status().message()) : detail);
        return -static_cast<int>(r.status().code());
    }
    _lastImportError = @"";
    return static_cast<int>(*r);
}

- (long long)importObjectHDRI:(NSString*)path layer:(long long)layer {
    auto* e = self.engine; if (!e) return -1;
    const auto result = e->import_hdri(path.UTF8String, layer);
    // −código do motor (como importHdri): a UI diz o motivo (formato, arquivo cortado, grande demais).
    if (!result.ok()) { _lastImportError = to_ns(std::string(result.status().message())); return -static_cast<long long>(result.status().code()); }
    _lastImportError = @""; return static_cast<long long>(*result);
}
- (long long)importHdri:(NSString*)path {
    return [self importHdri:path showAsBackground:NO];
}

- (long long)importHdri:(NSString*)path showAsBackground:(BOOL)visible {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const std::string p = to_std(path);
    const aurea::Result<aurea::u64> r = e->import_hdri(p.c_str(), 0, visible);
    if (!r.ok()) {
        _lastImportError = to_ns(std::string(r.status().message()));
        return -static_cast<long long>(r.status().code());
    }
    return static_cast<long long>(*r);
}

- (void)clearHdri {
    if (auto* e = self.engine) (void)e->clear_hdri();
}

- (long long)addShape:(uint32_t)preset {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const aurea::Result<aurea::u64> r = e->add_shape(preset);
    return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code());
}

- (long long)addText:(NSString*)content {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const std::string s = to_std(content);
    const aurea::Result<aurea::u64> r = e->add_text(s.empty() ? nullptr : s.c_str());
    return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code());
}

- (NSString*)playbackReport {
    auto* e = self.engine; return e ? [NSString stringWithUTF8String:e->playback_report().c_str()] : @"";
}
- (NSString*)exportDiagnostics {
    auto* e = self.engine;
    return e ? to_ns(e->export_diagnostics()) : @"{}";
}
- (NSString*)effectCategories:(NSString*)request {
    auto* e = self.engine;
    if (!e) return @"{\"ok\":false,\"error\":\"storage\",\"categories\":[]}";
    return to_ns(aurea::effect_categories::handle(e->documents_directory(), to_std(request)));
}
- (int64_t)audioPositionNs {
    auto* e = self.engine; return e ? e->audio().position_ns() : 0;
}
- (BOOL)setRawPlayback:(BOOL)enabled {
    auto* e = self.engine; return e && e->set_raw_playback(enabled != NO);
}
- (void)setSceneEditor:(BOOL)enabled yaw:(float)yaw pitch:(float)pitch distance:(float)distance {
    if (auto* e = self.engine) e->set_scene_editor(enabled != NO, yaw, pitch, distance);
}
- (void)panSceneViewDx:(float)dx dy:(float)dy {
    if (auto* e = self.engine) e->pan_scene_view(dx, dy);
}
- (void)setDefaultNames:(NSArray<NSString*>*)names {
    std::vector<std::string> list;
    list.reserve(names.count);
    for (NSString* name in names) list.emplace_back(name.UTF8String ?: "");
    aurea::set_default_names(list);
}
- (double)playheadPrecise {
    auto* e = self.engine; return e ? e->playhead_precise() : 0.0;
}
- (void)resetScenePan {
    if (auto* e = self.engine) e->reset_scene_pan();
}
// 0.4.6: assistente de IA (assistant/Assistant.hpp): ferramentas, instruções e execução.
- (NSString*)assistantTools { return to_ns(aurea::assistant::tools_json()); }
- (NSString*)assistantSystemPrompt:(NSString*)language version:(NSString*)version {
    return to_ns(aurea::assistant::system_prompt(to_std(language), to_std(version)));
}
- (NSString*)assistantCall:(NSString*)name args:(NSString*)args {
    auto* e = self.engine; if (!e) return @"{\"ok\":false,\"error\":\"engine unavailable\"}";
    return to_ns(e->assistant_call(to_std(name), to_std(args)));
}
// 0.4.6: vistas do palco como no After Effects (Engine::set_view_mode).
- (BOOL)setViewMode:(int)mode { auto* e = self.engine; return e && mode >= 0 && e->set_view_mode(static_cast<uint32_t>(mode)); }
- (BOOL)setViewOrbitYaw:(float)yaw pitch:(float)pitch distance:(float)distance { auto* e = self.engine; return e && e->set_view_orbit(yaw, pitch, distance); }
- (NSArray<NSNumber*>*)queryView {
    auto* e = self.engine; if (!e) return @[@0, @0, @0, @1, @0];
    float v[5]{};
    e->query_view(v);
    return @[@(v[0]), @(v[1]), @(v[2]), @(v[3]), @(v[4])];
}
- (long long)scenePickX:(float)x y:(float)y radius:(float)radius {
    auto* e = self.engine;
    return e ? static_cast<long long>(e->scene_pick(x, y, radius)) : 0;
}
- (NSArray<NSNumber*>*)sceneGuides {
    float lines[256 * 5]{};
    auto* e = self.engine;
    const auto count = e ? e->query_scene_guides(lines, 256) : 0;
    return floats_to_array(lines, count * 5);
}
- (void)layoutTransform:(long long)layer property:(uint32_t)property value:(float)value {
    if (auto c = _batch.add(CommandType::LayerLayoutTransform))
        c->shape_param = aurea::ShapeParamPayload{LayerId::unpack(static_cast<aurea::u64>(layer)), property, value};
}
- (long long)addLight:(uint32_t)kind {
    if (!self.engine) return -1;
    const auto id = self.engine->add_light(kind); return id.ok() ? static_cast<long long>(*id) : -1;
}
- (NSArray<NSNumber*>*)lightInfo:(long long)layer {
    float values[11]{};
    if (!self.engine || !self.engine->query_light(static_cast<aurea::u64>(layer), values, 11)) return @[];
    return floats_to_array(values, 11);
}
- (void)setLightParam:(long long)layer param:(uint32_t)param value:(float)value {
    if (auto c = _batch.add(CommandType::LayerSetLightParam))
        c->shape_param = aurea::ShapeParamPayload{LayerId::unpack(static_cast<aurea::u64>(layer)), param, value};
}
// --- Lente da câmera 3D (ver Engine::query_camera_lens) ----------------------
- (NSArray<NSNumber*>*)cameraLens:(long long)layer {
    // 0.4.6: 11 valores — o [10] é a câmera paralela.
    float values[11]{};
    if (!self.engine || !self.engine->query_camera_lens(static_cast<aurea::u64>(layer), values, 11)) return @[];
    return floats_to_array(values, 11);
}
- (float)pickFocusDistance:(long long)layer x:(float)x y:(float)y {
    if (!self.engine) return -1.f;
    return self.engine->pick_focus_distance(static_cast<aurea::u64>(layer), x, y);
}
- (void)setCameraParam:(long long)layer param:(uint32_t)param value:(float)value {
    if (auto c = _batch.add(CommandType::LayerSetCameraParam))
        c->shape_param = aurea::ShapeParamPayload{LayerId::unpack(static_cast<aurea::u64>(layer)), param, value};
}
- (long long)addCamera {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const auto result = e->add_camera();
    return result.ok() ? static_cast<long long>(*result) : -static_cast<long long>(result.status().code());
}

- (BOOL)setCameraTarget:(long long)cameraLayer target:(long long)targetLayer {
    auto* e = self.engine;
    return e && e->set_camera_target(static_cast<u64>(cameraLayer), static_cast<u64>(targetLayer));
}

- (long long)cameraTarget:(long long)cameraLayer {
    auto* e = self.engine;
    return e ? static_cast<long long>(e->camera_target(static_cast<u64>(cameraLayer))) : 0;
}

- (long long)addNull:(BOOL)threeD {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const aurea::Result<aurea::u64> r = e->add_null(threeD != NO);
    return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code());
}

- (long long)parentToNewNull:(NSArray<NSNumber*>*)layerIds {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    if (ids.empty()) return -static_cast<long long>(aurea::Errc::InvalidArgument);
    const aurea::Result<aurea::u64> r = e->parent_to_new_null(ids.data(), static_cast<aurea::u32>(ids.size()));
    return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code());
}

- (int)parentLayers:(NSArray<NSNumber*>*)layerIds toParent:(long long)parent {
    auto* e = self.engine;
    if (!e) return -static_cast<int>(aurea::Errc::InvalidState);
    // Comandos ainda no lote da ponte (arrastos, keys) entram antes: a compensação mede o estado final.
    [self flush];
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    if (ids.empty()) return -static_cast<int>(aurea::Errc::InvalidArgument);
    const aurea::Result<aurea::u32> r = e->set_parent_many(ids.data(), static_cast<aurea::u32>(ids.size()),
                                                           static_cast<aurea::u64>(parent));
    return r.ok() ? static_cast<int>(*r) : -static_cast<int>(r.status().code());
}

- (int)staggerLayers:(NSArray<NSNumber*>*)layerIds stepFrames:(int)stepFrames keysOnly:(BOOL)keysOnly {
    auto* e = self.engine;
    if (!e) return -static_cast<int>(aurea::Errc::InvalidState);
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    const aurea::Result<aurea::u32> r = e->stagger_layers(ids.data(), static_cast<aurea::u32>(ids.size()),
                                                          static_cast<aurea::i64>(stepFrames), keysOnly == YES);
    return r.ok() ? static_cast<int>(*r) : -static_cast<int>(r.status().code());
}

- (int)arrangeLayerTimes:(NSArray<NSNumber*>*)layerIds mode:(uint32_t)mode playhead:(int64_t)playhead {
    auto* e = self.engine;
    if (!e) return -static_cast<int>(aurea::Errc::InvalidState);
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    const auto result = e->arrange_layer_times(ids.data(), static_cast<aurea::u32>(ids.size()),
        static_cast<aurea::LayerTimeArrangement>(mode), static_cast<aurea::i64>(playhead));
    return result.ok() ? static_cast<int>(*result) : -static_cast<int>(result.status().code());
}

- (long long)addText3D:(NSString*)content depth:(float)depth alignment:(uint32_t)alignment
                     r:(float)r g:(float)g b:(float)b {
    return [self addText3D:content depth:depth alignment:alignment r:r g:g b:b helical:NO];
}

- (long long)addText3D:(NSString*)content depth:(float)depth alignment:(uint32_t)alignment
                     r:(float)r g:(float)g b:(float)b helical:(BOOL)helical {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    aurea::scene3d::Text3DSpec spec;
    spec.content = to_std(content);
    spec.depth = depth;
    spec.alignment = alignment;
    spec.color = aurea::Vec4{r, g, b, 1.0f};
    spec.helix = helical;
    spec.tubular = helical;
    if (helical) spec.tubeRadius = .027f;
    const aurea::Result<aurea::u64> res = e->add_text3d(spec);
    return res.ok() ? static_cast<long long>(*res) : -static_cast<long long>(res.status().code());
}

- (BOOL)pluginsSafeMode { auto* e = self.engine; return e && e->plugins_safe_mode(); }
- (BOOL)pluginsSafeModeAutomatic { auto* e = self.engine; return e && e->plugins_safe_mode_automatic(); }
- (void)setPluginsSafeMode:(BOOL)on { if (auto* e = self.engine) e->set_plugins_safe_mode(on); }
- (void)markPluginsHealthy { if (auto* e = self.engine) e->mark_plugins_healthy(); }

- (long long)addImage3D:(NSString*)path name:(NSString*)name {
    auto* e = self.engine;
    if (!e || !path) return -static_cast<long long>(aurea::Errc::InvalidState);
    aurea::scene3d::Image3DSpec spec;
    spec.imagePath = to_std(path);
    const aurea::Result<aurea::u64> res = e->add_image3d(spec, to_std(name));
    return res.ok() ? static_cast<long long>(*res) : -static_cast<long long>(res.status().code());
}

- (NSArray<NSNumber*>*)image3DForLayer:(long long)layerId {
    auto* e = self.engine;
    aurea::scene3d::Image3DSpec spec;
    if (!e || !e->query_image3d(static_cast<aurea::u64>(layerId), spec)) return nil;
    aurea::f32 v[aurea::scene3d::kImage3DFields]{};
    aurea::scene3d::image3d_to_fields(spec, v);
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:aurea::scene3d::kImage3DFields];
    for (aurea::u32 i = 0; i < aurea::scene3d::kImage3DFields; ++i) [out addObject:@(v[i])];
    return out;
}

- (BOOL)setImage3D:(long long)layerId values:(NSArray<NSNumber*>*)values {
    auto* e = self.engine;
    aurea::scene3d::Image3DSpec spec;
    if (!e || values.count != aurea::scene3d::kImage3DFields || !e->query_image3d(static_cast<aurea::u64>(layerId), spec)) return NO;
    aurea::f32 v[aurea::scene3d::kImage3DFields]{};
    for (aurea::u32 i = 0; i < aurea::scene3d::kImage3DFields; ++i) v[i] = values[i].floatValue;
    aurea::scene3d::image3d_from_fields(v, spec);
    return e->set_image3d(static_cast<aurea::u64>(layerId), spec).ok();
}

- (BOOL)applyImage3DPreset:(long long)layerId preset:(uint32_t)preset {
    auto* e = self.engine;
    return e && e->apply_image3d_preset(static_cast<aurea::u64>(layerId), preset);
}

// --- 1.1.5 Terreno 3D --------------------------------------------------------------
- (long long)addTerrain:(uint32_t)preset name:(NSString*)name {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const std::string label = to_std(name);
    const aurea::Result<aurea::u64> res = e->add_terrain(preset, label.c_str());
    return res.ok() ? static_cast<long long>(*res) : -static_cast<long long>(res.status().code());
}

- (NSArray<NSNumber*>*)terrainForLayer:(long long)layerId {
    auto* e = self.engine;
    aurea::scene3d::TerrainSpec spec;
    if (!e || !e->query_terrain(static_cast<aurea::u64>(layerId), spec)) return nil;
    aurea::f32 v[aurea::scene3d::kTerrainFields]{};
    aurea::scene3d::terrain_to_fields(spec, v);
    v[aurea::scene3d::terrain_field::MaxResolution] = static_cast<aurea::f32>(e->terrain_max_resolution());
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:aurea::scene3d::kTerrainFields];
    for (aurea::u32 i = 0; i < aurea::scene3d::kTerrainFields; ++i) [out addObject:@(v[i])];
    return out;
}

- (int32_t)setTerrain:(long long)layerId values:(NSArray<NSNumber*>*)values continuing:(BOOL)continuing {
    auto* e = self.engine;
    aurea::scene3d::TerrainSpec spec;
    if (!e || values.count < aurea::scene3d::kTerrainFields || !e->query_terrain(static_cast<aurea::u64>(layerId), spec))
        return static_cast<int32_t>(aurea::Errc::InvalidArgument);
    aurea::f32 v[aurea::scene3d::kTerrainFields]{};
    for (aurea::u32 i = 0; i < aurea::scene3d::kTerrainFields; ++i) v[i] = values[i].floatValue;
    aurea::scene3d::terrain_from_fields(v, spec);
    return static_cast<int32_t>(e->set_terrain(static_cast<aurea::u64>(layerId), spec, continuing).code());
}

- (int32_t)applyTerrainPreset:(long long)layerId preset:(uint32_t)preset {
    auto* e = self.engine;
    if (!e) return static_cast<int32_t>(aurea::Errc::InvalidState);
    return static_cast<int32_t>(e->apply_terrain_preset(static_cast<aurea::u64>(layerId), preset).code());
}

- (int32_t)terrainSculpt:(long long)layerId op:(uint32_t)op points:(NSArray<NSNumber*>*)points radius:(float)radius strength:(float)strength phase:(uint32_t)phase {
    auto* e = self.engine;
    if (!e) return static_cast<int32_t>(aurea::Errc::InvalidState);
    std::vector<aurea::f32> uv;
    const NSUInteger n = points.count / 2 * 2;
    uv.reserve(n);
    for (NSUInteger i = 0; i < n; ++i) uv.push_back(points[i].floatValue);
    return static_cast<int32_t>(e->terrain_sculpt(static_cast<aurea::u64>(layerId), op, uv.empty() ? nullptr : uv.data(),
                                                  static_cast<aurea::u32>(uv.size() / 2), radius, strength, phase).code());
}

- (int32_t)terrainPaint:(long long)layerId slot:(uint32_t)slot erase:(BOOL)erase points:(NSArray<NSNumber*>*)points radius:(float)radius strength:(float)strength softness:(float)softness phase:(uint32_t)phase {
    auto* e = self.engine;
    if (!e) return static_cast<int32_t>(aurea::Errc::InvalidState);
    std::vector<aurea::f32> uv;
    const NSUInteger n = points.count / 2 * 2;
    uv.reserve(n);
    for (NSUInteger i = 0; i < n; ++i) uv.push_back(points[i].floatValue);
    return static_cast<int32_t>(e->terrain_paint(static_cast<aurea::u64>(layerId), slot, erase, uv.empty() ? nullptr : uv.data(),
                                                 static_cast<aurea::u32>(uv.size() / 2), radius, strength, softness, phase).code());
}

- (int32_t)setTerrainHeightmap:(long long)layerId path:(NSString*)path {
    auto* e = self.engine;
    if (!e) return static_cast<int32_t>(aurea::Errc::InvalidState);
    const std::string p = to_std(path);
    return static_cast<int32_t>(e->set_terrain_heightmap(static_cast<aurea::u64>(layerId), p.c_str()).code());
}

- (int32_t)exportTerrainHeightmap:(long long)layerId path:(NSString*)path format:(uint32_t)format {
    auto* e = self.engine;
    if (!e || !path) return static_cast<int32_t>(aurea::Errc::InvalidState);
    const std::string p = to_std(path);
    return static_cast<int32_t>(e->export_terrain_heightmap(static_cast<aurea::u64>(layerId), p.c_str(), format).code());
}

- (int32_t)setTerrainMaterialMap:(long long)layerId slot:(uint32_t)slot map:(uint32_t)map path:(NSString*)path {
    auto* e = self.engine;
    if (!e) return static_cast<int32_t>(aurea::Errc::InvalidState);
    const std::string p = to_std(path);
    return static_cast<int32_t>(e->set_terrain_material_map(static_cast<aurea::u64>(layerId), slot, map, p.c_str()).code());
}

- (int32_t)resetTerrain:(long long)layerId what:(uint32_t)what {
    auto* e = self.engine;
    if (!e) return static_cast<int32_t>(aurea::Errc::InvalidState);
    return static_cast<int32_t>(e->reset_terrain(static_cast<aurea::u64>(layerId), what).code());
}

- (NSData*)terrainPreview:(long long)layerId size:(uint32_t)size {
    auto* e = self.engine;
    if (!e) return nil;
    const std::vector<aurea::u8> px = e->terrain_preview(static_cast<aurea::u64>(layerId), size);
    if (px.empty()) return nil;
    return [NSData dataWithBytes:px.data() length:px.size()];
}

- (long long)addReflectiveFloor {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const aurea::Result<aurea::u64> r = e->add_reflective_floor();
    return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code());
}

- (long long)addAurora {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const aurea::Result<aurea::u64> r = e->add_aurora();
    return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code());
}

- (long long)addParticles:(uint32_t)preset {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const aurea::Result<aurea::u64> r = e->add_particles(preset);
    return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code());
}

- (long long)freezeFrameForLayer:(long long)layerId frame:(int32_t)frame hold:(int32_t)holdFrames {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const aurea::Result<aurea::u64> r = e->freeze_frame(static_cast<aurea::u64>(layerId), frame, holdFrames);
    return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code());
}

- (NSString*)lastImportError {
    return _lastImportError ?: @"";
}

// =============================================================================
// Consultas
// =============================================================================
- (NSArray<NSDictionary<NSString*, id>*>*)layers {
    auto* e = self.engine;
    if (!e) return @[];
    // O status já diz quantas camadas há: dimensiona os buffers de uma vez, sem
    // laço de crescimento (é o motivo de `EngineStatus::layerCount` existir).
    aurea::bridge::EngineStatusPOD status;
    e->fill_status(status);
    u32 capacity = status.layerCount + 4;
    if (capacity < 16) capacity = 16;
    const u32 blobCapacity = 64 * 1024;

    std::vector<aurea::bridge::LayerRow> rows(capacity);
    std::vector<char> blob(blobCapacity);
    const u32 written = read_layer_rows(rows, blob, [e](auto* rows, u32 capacity, char* names, u32 nameBytes) {
        return e->query_layers(rows, capacity, names, nameBytes);
    });
    NSMutableArray<NSDictionary<NSString*, id>*>* out = [NSMutableArray arrayWithCapacity:written];
    for (u32 i = 0; i < written; ++i) {
        [out addObject:layer_row_dict(rows[i], slice(blob, rows[i].nameOffset, rows[i].nameLength))];
    }
    return out;
}

// 0.5.3: o grupo aberto NA timeline (EngineGroupInline.cpp) — sem entrar nele.
- (NSArray<NSDictionary<NSString*, id>*>*)groupLayers:(long long)groupId {
    auto* e = self.engine;
    if (!e || groupId == 0) return @[];
    u32 capacity = 64;
    const u32 blobCapacity = 32 * 1024;
    std::vector<aurea::bridge::LayerRow> rows(capacity);
    std::vector<char> blob(blobCapacity);
    const u32 written = read_layer_rows(rows, blob, [e, groupId](auto* rows, u32 capacity, char* names, u32 nameBytes) {
        return e->query_group_layers(static_cast<aurea::u64>(groupId), rows, capacity, names, nameBytes);
    });
    NSMutableArray<NSDictionary<NSString*, id>*>* out = [NSMutableArray arrayWithCapacity:written];
    for (u32 i = 0; i < written; ++i) {
        NSMutableDictionary<NSString*, id>* row = [layer_row_dict(rows[i], slice(blob, rows[i].nameOffset, rows[i].nameLength)) mutableCopy];
        row[AureaLayerInlineEditable] = @((rows[i].reserved0 & aurea::Engine::kGroupRowEditable) != 0);
        [out addObject:row];
    }
    return out;
}

- (BOOL)setGroupLayerRanges:(long long)groupId layers:(NSArray<NSNumber*>*)layerIds
                     starts:(NSArray<NSNumber*>*)starts ends:(NSArray<NSNumber*>*)ends {
    auto* e = self.engine;
    const NSUInteger n = layerIds.count;
    if (!e || n == 0 || n > 4096 || starts.count != n || ends.count != n) return NO;
    std::vector<aurea::u64> ids(n);
    std::vector<aurea::i64> s0(n), s1(n);
    for (NSUInteger i = 0; i < n; ++i) {
        ids[i] = static_cast<aurea::u64>(layerIds[i].longLongValue);
        s0[i] = starts[i].longLongValue;
        s1[i] = ends[i].longLongValue;
    }
    return e->set_group_layer_ranges(static_cast<aurea::u64>(groupId), ids.data(), s0.data(), s1.data(), static_cast<u32>(n)).ok();
}

- (BOOL)setInlineEditTarget:(long long)groupId layer:(long long)layerId {
    [self flush];
    auto* e = self.engine;
    return e && e->set_inline_edit_target(static_cast<aurea::u64>(groupId), static_cast<aurea::u64>(layerId));
}

- (BOOL)editGroupClipTime:(long long)groupId layer:(long long)layerId operation:(uint32_t)operation frame:(int64_t)frame {
    auto* e = self.engine;
    return e && e->edit_group_clip_time(static_cast<aurea::u64>(groupId), static_cast<aurea::u64>(layerId), operation, frame);
}

- (NSData*)thumbnailForGroup:(long long)groupId layer:(long long)layerId frame:(int32_t)frame
                      height:(uint32_t)height outWidth:(uint32_t*)outWidth {
    auto* e = self.engine;
    if (!e || groupId == 0 || height == 0 || height > 512) return nil;
    // Como a de fora: a tira segue a largura da mídia, até 64 MB e sem lançar.
    const usize capacity = static_cast<usize>(height) * 4096u * 4u;
    std::vector<u8> pixels;
    if (!aurea::try_resize_bytes(pixels, capacity)) return nil;
    u32 width = 0;
    const u32 bytes = e->query_group_thumbnail(static_cast<aurea::u64>(groupId), static_cast<aurea::u64>(layerId), frame, height,
                                               pixels.data(), static_cast<u32>(capacity), &width);
    if (bytes == 0) return nil;
    if (outWidth) *outWidth = width;
    return [NSData dataWithBytes:pixels.data() length:bytes];
}

- (NSData*)waveformForGroup:(long long)groupId layer:(long long)layerId startFrame:(double)startFrame
            framesPerBucket:(double)framesPerBucket count:(uint32_t)count {
    auto* e = self.engine;
    if (!e || groupId == 0 || count == 0 || count > 1u << 20) return nil;
    NSMutableData* data = [NSMutableData dataWithLength:count];
    if (!data) return nil;
    const u32 n = e->query_group_waveform(static_cast<aurea::u64>(groupId), static_cast<aurea::u64>(layerId), startFrame,
                                          framesPerBucket, count, static_cast<u8*>(data.mutableBytes));
    if (n == 0) return nil;
    data.length = n;
    return data;
}

- (NSArray<NSDictionary<NSString*, id>*>*)keyframesForLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    std::vector<aurea::bridge::KeyframeRow> rows(256);
    u32 written = e->query_keyframes(static_cast<aurea::u64>(layerId), rows.data(), 256);
    if (written == 256) {
        rows.assign(written * 4, {});
        written = e->query_keyframes(static_cast<aurea::u64>(layerId), rows.data(), static_cast<u32>(rows.size()));
    }
    NSMutableArray<NSDictionary<NSString*, id>*>* out = [NSMutableArray arrayWithCapacity:written];
    for (u32 i = 0; i < written; ++i) [out addObject:keyframe_row_dict(rows[i])];
    return out;
}

- (NSArray<NSDictionary<NSString*, id>*>*)allKeyframes {
    auto* e = self.engine;
    if (!e) return @[];
    std::vector<aurea::bridge::KeyframeIndexRow> index(16);
    std::vector<aurea::bridge::KeyframeRow> rows(256);
    u32 layers = 0;
    // A consulta não escreve NADA quando não cabe (é o contrato dela): o
    // primeiro passo só descobre o tamanho.
    u32 total = e->query_all_keyframes(index.data(), static_cast<u32>(index.size()),
                                       rows.data(), static_cast<u32>(rows.size()), &layers);
    if (total > static_cast<u32>(rows.size()) || layers > static_cast<u32>(index.size())) {
        index.assign(layers + 4, {});
        rows.assign(total + 4, {});
        total = e->query_all_keyframes(index.data(), static_cast<u32>(index.size()),
                                       rows.data(), static_cast<u32>(rows.size()), &layers);
    }
    NSMutableArray<NSDictionary<NSString*, id>*>* out = [NSMutableArray arrayWithCapacity:layers];
    u32 cursor = 0;
    for (u32 i = 0; i < layers; ++i) {
        NSMutableArray<NSDictionary<NSString*, id>*>* keys =
            [NSMutableArray arrayWithCapacity:index[i].count];
        for (u32 k = 0; k < index[i].count && cursor < total; ++k, ++cursor) {
            [keys addObject:keyframe_row_dict(rows[cursor])];
        }
        [out addObject:@{ @"layerId": @(index[i].layerId), @"keys": keys }];
    }
    return out;
}

- (uint32_t)queryLayerRows:(void*)rows capacity:(uint32_t)capacity names:(void*)names nameBytes:(uint32_t)nameBytes {
    auto* e = self.engine;
    if (!e || !rows || !names || capacity == 0) return 0;
    return e->query_layers(static_cast<aurea::bridge::LayerRow*>(rows), capacity, static_cast<char*>(names), nameBytes);
}

- (uint64_t)queryAllKeyframesIndex:(void*)index layerCapacity:(uint32_t)layerCapacity rows:(void*)rows capacity:(uint32_t)capacity {
    auto* e = self.engine;
    if (!e || !index || !rows) return 0;
    u32 layers = 0;
    const u32 total = e->query_all_keyframes(static_cast<aurea::bridge::KeyframeIndexRow*>(index), layerCapacity,
                                             static_cast<aurea::bridge::KeyframeRow*>(rows), capacity, &layers);
    return (static_cast<uint64_t>(layers) << 32) | static_cast<uint64_t>(total);
}

- (BOOL)queryKeyframesSince:(uint64_t)since index:(void*)index layerCapacity:(uint32_t)layerCapacity
                       rows:(void*)rows capacity:(uint32_t)capacity total:(uint32_t*)total
                     layers:(uint32_t*)layers revision:(uint64_t*)revision {
    auto* e = self.engine;
    if (total) *total = 0;
    if (layers) *layers = 0;
    if (revision) *revision = 0;
    if (!e || !index || !rows || !total || !layers || !revision) return NO;
    u32 outLayers = 0;
    u64 outRevision = 0;
    *total = e->query_keyframes_since(since, static_cast<aurea::bridge::KeyframeIndexRow*>(index), layerCapacity,
                                      static_cast<aurea::bridge::KeyframeRow*>(rows), capacity, &outLayers, &outRevision);
    *layers = outLayers;
    *revision = outRevision;
    return YES;
}

- (uint64_t)keyframesRevision {
    auto* e = self.engine;
    return e ? e->keyframes_revision() : 0;
}

- (uint64_t)contentRevision {
    auto* e = self.engine;
    return e ? e->content_revision() : 0;
}

- (BOOL)hitTestLayersAtX:(float)x y:(float)y slack:(float)slack fallbackSlack:(float)fallbackSlack
                   frame:(int32_t)frame flags:(uint32_t)flags
                    only:(const long long*)only onlyCount:(uint32_t)onlyCount result:(long long*)result {
    auto* e = self.engine;
    if (result) *result = 0;
    if (!e || !result) return NO;
    static_assert(sizeof(long long) == sizeof(aurea::u64));
    const auto* ids = only ? reinterpret_cast<const aurea::u64*>(only) : nullptr;
    const aurea::u64 hit = e->hit_test_layers(x, y, slack, fallbackSlack, frame, flags, ids, only ? onlyCount : 0);
    *result = static_cast<long long>(hit);
    return YES;
}

- (NSDictionary<NSNumber*, NSDictionary<NSString*, id>*>*)layerDetails:(const long long*)ids count:(uint32_t)count {
    auto* e = self.engine;
    if (!e) return nil;
    if (!ids || count == 0) return @{};
    std::vector<aurea::bridge::LayerDetailPOD> out(count);
    e->query_layer_details(reinterpret_cast<const aurea::u64*>(ids), count, out.data());
    NSMutableDictionary<NSNumber*, NSDictionary<NSString*, id>*>* result = [NSMutableDictionary dictionaryWithCapacity:count];
    for (u32 i = 0; i < count; ++i) {
        // `query_layer_details` zera (id 0) a que não existe: igual ao nil de `-layerDetail:`.
        if (out[i].id == 0) continue;
        result[@(ids[i])] = layer_detail_dict(out[i]);
    }
    return result;
}

- (NSDictionary<NSString*, id>*)layerDetail:(long long)layerId {
    auto* e = self.engine;
    if (!e) return nil;
    aurea::bridge::LayerDetailPOD d;
    if (!e->query_layer_detail(static_cast<aurea::u64>(layerId), d)) return nil;
    return layer_detail_dict(d);
}

- (NSDictionary<NSString*, id>*)composition {
    auto* e = self.engine;
    if (!e) return nil;
    u64 id = 0;
    u32 w = 0, h = 0;
    f64 fps = 0.0;
    i64 duration = 0;
    f32 bg[4]{};
    if (!e->query_composition(id, w, h, fps, duration, bg)) return nil;
    u32 capLong = 0, capShort = 0;
    e->composition_size_cap(capLong, capShort);
    return @{
        AureaCompositionId:         @(id),
        AureaCompositionName:       [self compositionName],
        AureaCompositionWidth:      @(w),
        AureaCompositionHeight:     @(h),
        AureaCompositionFps:        @(fps),
        AureaCompositionDuration:   @(duration),
        AureaCompositionBackground: floats_to_array(bg, 4),
        AureaCompositionSizeCap:    @[@(capLong), @(capShort)],
        AureaCompositionDepth:      @(self.precompDepth),
    };
}

- (NSArray<NSDictionary<NSString*, id>*>*)effectCatalog {
    auto* e = self.engine;
    if (!e) return @[];
    // 1.1.5: o motor diz o tamanho (linhas e texto). O teto antigo (512 linhas,
    // 64 KiB) cortava os ÚLTIMOS do registro — os plugins: "instalado" sem
    // aparecer na busca e "Efeito indisponível" nos atalhos das categorias.
    std::vector<aurea::bridge::EffectCatalogRow> rows;
    std::vector<char> blob;
    u32 written = 0;
    for (u32 extra = 16;; extra *= 4) {
        u32 needRows = 0, needBytes = 0;
        e->effect_catalog_size(needRows, needBytes);
        const u32 capacity = needRows + extra;
        rows.assign(capacity, {});
        blob.assign(static_cast<size_t>(needBytes) + extra * 256u, 0);
        written = e->query_effect_catalog(rows.data(), capacity, blob.data(), static_cast<u32>(blob.size()));
        // Linha a mais que a folga: um plugin entrou no meio; relê.
        if (written < capacity || extra >= 4096) break;
    }
    NSMutableArray<NSDictionary<NSString*, id>*>* out = [NSMutableArray arrayWithCapacity:written];
    for (u32 i = 0; i < written; ++i) {
        [out addObject:@{
            @"effectClass":        @(rows[i].effectClass),
            @"flags":              @(rows[i].reserved),
            AureaEffectTypeId:     @(rows[i].typeId),
            AureaEffectName:       slice(blob, rows[i].nameOffset, rows[i].nameLength),
            AureaEffectCategory:   slice(blob, rows[i].categoryOffset, rows[i].categoryLength),
            AureaEffectParamCount: @(rows[i].paramCount),
        }];
    }
    return out;
}

- (NSArray<NSDictionary<NSString*, id>*>*)effectsForLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    std::vector<aurea::bridge::LayerEffectRow> rows(64);
    std::vector<char> blob(32 * 1024);
    u32 written = e->query_layer_effects(static_cast<aurea::u64>(layerId), rows.data(),
                                         static_cast<u32>(rows.size()), blob.data(),
                                         static_cast<u32>(blob.size()));
    if (written == static_cast<u32>(rows.size())) {
        rows.assign(written * 2, {});
        written = e->query_layer_effects(static_cast<aurea::u64>(layerId), rows.data(),
                                         static_cast<u32>(rows.size()), blob.data(),
                                         static_cast<u32>(blob.size()));
    }
    NSMutableArray<NSDictionary<NSString*, id>*>* out = [NSMutableArray arrayWithCapacity:written];
    for (u32 i = 0; i < written; ++i) {
        [out addObject:effect_row_dict(rows[i], slice(blob, rows[i].nameOffset, rows[i].nameLength))];
    }
    return out;
}

- (uint32_t)missingEffectSource:(long long)layerId effectId:(uint32_t)effectId {
    auto* e = self.engine;
    return e ? e->missing_effect_source(static_cast<aurea::u64>(layerId), effectId) : 0;
}

- (NSArray<NSDictionary<NSString*, id>*>*)effectParamsForLayer:(long long)layerId effectId:(uint32_t)effectId {
    auto* e = self.engine;
    if (!e) return @[];
    std::vector<aurea::bridge::EffectParamRow> rows(256);
    std::vector<char> blob(64 * 1024);
    u32 written = e->query_effect_params(static_cast<aurea::u64>(layerId), effectId, rows.data(),
                                         static_cast<u32>(rows.size()), blob.data(),
                                         static_cast<u32>(blob.size()));
    while (written == static_cast<u32>(rows.size()) && rows.size() < 1024) {
        rows.assign(written * 2, {});
        written = e->query_effect_params(static_cast<aurea::u64>(layerId), effectId, rows.data(),
                                         static_cast<u32>(rows.size()), blob.data(),
                                         static_cast<u32>(blob.size()));
    }
    const auto textTruncated = [&] {
        for (u32 i = 0; i < written; ++i) {
            const auto& row = rows[i];
            if (!row.idLength) return true;
            if (row.enumCount) {
                u32 options = row.enumLength ? 1u : 0u;
                for (u32 k = 0; k < row.enumLength; ++k) if (blob[row.enumOffset + k] == '|') ++options;
                if (options < row.enumCount) return true;
            }
        }
        return false;
    };
    while (blob.size() < (4u << 20) && textTruncated()) {
        blob.resize(blob.size() * 2);
        written = e->query_effect_params(static_cast<aurea::u64>(layerId), effectId, rows.data(),
            static_cast<u32>(rows.size()), blob.data(), static_cast<u32>(blob.size()));
    }
    NSMutableArray<NSDictionary<NSString*, id>*>* out = [NSMutableArray arrayWithCapacity:written];
    for (u32 i = 0; i < written; ++i) [out addObject:param_row_dict(rows[i], blob)];
    return out;
}

- (NSString*)builtinPropertySchemaJSON {
    const auto schema = aurea::ui::builtin_property_schema_json();
    return [[NSString alloc] initWithBytes:schema.data() length:schema.size() encoding:NSUTF8StringEncoding] ?: @"";
}

// =============================================================================
// Plugins de efeito (a regra mora no motor: plugins/PluginManager.hpp)
// =============================================================================
- (NSString*)installPlugin:(NSString*)path {
    auto* e = self.engine;
    if (!e) return @"error:motor indisponivel";
    const aurea::Result<std::string> installed = e->install_plugin(to_std(path).c_str());
    if (installed.ok()) return to_ns("ok:" + *installed);
    const aurea::Status st = installed.status();
    const std::string why = st.detail().empty() ? std::string(st.message()) : std::string(st.detail());
    return to_ns("error:" + why);
}

- (NSString*)pluginsJSON {
    auto* e = self.engine;
    return e ? to_ns(e->plugins_json()) : @"[]";
}

- (BOOL)removePlugin:(NSString*)pluginId {
    auto* e = self.engine;
    return e && e->remove_plugin(to_std(pluginId).c_str()) ? YES : NO;
}

- (NSString*)pluginDirectory {
    auto* e = self.engine;
    return e ? to_ns(e->plugin_directory()) : @"";
}

// =============================================================================
// 0.3.4 plugins: painéis, scripts e APIs (a regra mora no motor:
// EnginePluginsV2.cpp). Aqui só a E/S do anfitrião, chamada NA THREAD DO
// SCRIPT depois que o motor conferiu permissão e domínio.
// =============================================================================
- (BOOL)installPluginHost {
    auto* e = self.engine;
    if (!e) return NO;
    __weak AureaEngine* weakSelf = self;
    aurea::plugins::HostIO io;
    io.fetch = [](const aurea::plugins::HttpRequest& req) {
        aurea::plugins::HttpResponse r;
        @autoreleasepool {
            NSURL* url = [NSURL URLWithString:to_ns(req.url)];
            if (!url) { r.error = "endereco invalido"; return r; }
            NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:url];
            request.HTTPMethod = to_ns(req.method);
            request.timeoutInterval = req.timeoutMs / 1000.0;
            request.cachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
            for (const auto& [k, v] : req.headers) [request setValue:to_ns(v) forHTTPHeaderField:to_ns(k)];
            if (!req.body.empty() && req.method != "GET" && req.method != "HEAD")
                request.HTTPBody = [NSData dataWithBytes:req.body.data() length:req.body.size()];
            NSURLSessionConfiguration* config = [NSURLSessionConfiguration ephemeralSessionConfiguration];
            config.timeoutIntervalForRequest = req.timeoutMs / 1000.0;
            config.timeoutIntervalForResource = req.timeoutMs / 1000.0;
            NSURLSession* session = [NSURLSession sessionWithConfiguration:config delegate:[AureaPluginNoRedirect new] delegateQueue:nil];
            dispatch_semaphore_t done = dispatch_semaphore_create(0);
            __block NSData* body = nil;
            __block NSHTTPURLResponse* http = nil;
            __block NSError* failure = nil;
            NSURLSessionDataTask* task = [session dataTaskWithRequest:request completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
                body = data;
                http = [response isKindOfClass:NSHTTPURLResponse.class] ? (NSHTTPURLResponse*)response : nil;
                failure = error;
                dispatch_semaphore_signal(done);
            }];
            [task resume];
            dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(req.timeoutMs + 2000) * NSEC_PER_MSEC));
            [session finishTasksAndInvalidate];
            if (!http) {
                r.error = failure ? to_std(failure.localizedDescription) : std::string("sem resposta");
                return r;
            }
            if (body.length > req.maxBytes) { r.error = "resposta maior que o limite"; return r; }
            r.ok = true;
            r.status = static_cast<int32_t>(http.statusCode);
            r.url = to_std(http.URL.absoluteString);
            NSDictionary* fields = http.allHeaderFields;
            for (id key in fields) r.headers.emplace_back(to_std([key description]), to_std([fields[key] description]));
            if (body.length) r.body.assign(static_cast<const char*>(body.bytes), body.length);
        }
        return r;
    };
    io.clipboardRead = [](std::string& text) {
        __block NSString* s = nil;
        dispatch_block_t read = ^{ s = UIPasteboard.generalPasteboard.string; };
        if (NSThread.isMainThread) read(); else dispatch_sync(dispatch_get_main_queue(), read);
        if (!s) return false;
        text = to_std(s);
        return true;
    };
    io.clipboardWrite = [](const std::string& text) {
        NSString* s = to_ns(text);
        dispatch_block_t write = ^{ UIPasteboard.generalPasteboard.string = s; };
        if (NSThread.isMainThread) write(); else dispatch_sync(dispatch_get_main_queue(), write);
        return true;
    };
    io.pickFile = [weakSelf](const std::string& pluginId, const std::vector<std::string>& types) {
        aurea::plugins::PickedFile f;
        AureaEngine* strong = weakSelf;
        NSArray<NSString*>* _Nullable (^pick)(NSString*, NSArray<NSString*>*) = strong.pluginPickFile;
        if (!pick) { f.error = "seletor indisponivel"; return f; }
        NSMutableArray<NSString*>* list = [NSMutableArray array];
        for (const auto& t : types) [list addObject:to_ns(t)];
        NSArray<NSString*>* out = pick(to_ns(pluginId), list);
        if (out.count >= 3) {
            f.name = to_std(out[0]);
            f.path = to_std(out[1]);
            f.size = static_cast<aurea::u64>(out[2].longLongValue);
            f.ok = !f.path.empty();
        }
        return f;
    };
    e->set_plugin_host_io(std::move(io));
    return YES;
}

- (NSString*)inspectPlugin:(NSString*)path {
    auto* e = self.engine;
    return e ? to_ns(e->inspect_plugin(to_std(path).c_str())) : @"{\"ok\":false}";
}

- (NSString*)pluginCreatorInfo {
    auto* e = self.engine;
    return e ? to_ns(e->plugin_creator_info()) : @"{\"templates\":[],\"icons\":[],\"stackable\":[]}";
}

- (NSDictionary<NSString*, id>*)previewPluginDraft:(NSString*)folder width:(uint32_t)width height:(uint32_t)height {
    auto* e = self.engine;
    if (!e) return @{@"report": @"{\"ok\":false,\"code\":\"engine\",\"message\":\"motor\",\"errors\":[]}"};
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    const std::string report = e->preview_plugin_draft(to_std(folder).c_str(), width, height, rgba, w, h);
    NSMutableDictionary<NSString*, id>* out = [NSMutableDictionary dictionaryWithObject:to_ns(report) forKey:@"report"];
    if (!rgba.empty() && w > 0 && h > 0 && rgba.size() == static_cast<size_t>(w) * h * 4) {
        out[@"rgba"] = [NSData dataWithBytes:rgba.data() length:rgba.size()];
        out[@"width"] = @(w);
        out[@"height"] = @(h);
    }
    return out;
}

- (NSString*)packPluginDraft:(NSString*)folder to:(NSString*)outPath {
    auto* e = self.engine;
    return e ? to_ns(e->pack_plugin_draft(to_std(folder).c_str(), to_std(outPath).c_str()))
             : @"{\"ok\":false,\"code\":\"engine\",\"message\":\"motor\",\"errors\":[]}";
}

- (BOOL)setPluginEnabled:(NSString*)pluginId on:(BOOL)on {
    auto* e = self.engine;
    return e && e->set_plugin_enabled(to_std(pluginId).c_str(), on) ? YES : NO;
}

- (BOOL)setPluginPermissions:(NSString*)pluginId mask:(uint32_t)mask {
    auto* e = self.engine;
    return e && e->set_plugin_permissions(to_std(pluginId).c_str(), mask) ? YES : NO;
}

static NSString* const kPluginEngineGone = @"{\"ok\":false,\"value\":null,\"error\":{\"name\":\"Error\",\"message\":\"motor\",\"text\":\"motor\"}}";

- (NSString*)pluginCall:(NSString*)pluginId function:(NSString*)function args:(NSString*)argsJSON locale:(NSString*)locale {
    auto* e = self.engine;
    if (!e) return kPluginEngineGone;
    return to_ns(e->plugin_call(to_std(pluginId).c_str(), to_std(function).c_str(), to_std(argsJSON).c_str(), to_std(locale).c_str()));
}

- (NSString*)pluginEvent:(NSString*)pluginId control:(NSString*)control kind:(NSString*)kind value:(NSString*)valueJSON locale:(NSString*)locale {
    auto* e = self.engine;
    if (!e) return kPluginEngineGone;
    return to_ns(e->plugin_event(to_std(pluginId).c_str(), to_std(control).c_str(), to_std(kind).c_str(), to_std(valueJSON).c_str(),
                                 to_std(locale).c_str()));
}

- (NSString*)pluginOpenPanel:(NSString*)pluginId panel:(NSString*)panel locale:(NSString*)locale {
    auto* e = self.engine;
    if (!e) return kPluginEngineGone;
    return to_ns(e->plugin_open_panel(to_std(pluginId).c_str(), to_std(panel).c_str(), to_std(locale).c_str()));
}

- (NSString*)pluginState:(NSString*)pluginId {
    auto* e = self.engine;
    return e ? to_ns(e->plugin_state(to_std(pluginId).c_str())) : @"{}";
}

- (NSString*)pluginConsole:(NSString*)pluginId {
    auto* e = self.engine;
    return e ? to_ns(e->plugin_console(to_std(pluginId).c_str())) : @"[]";
}

- (void)pluginClearConsole:(NSString*)pluginId {
    if (auto* e = self.engine) e->plugin_clear_console(to_std(pluginId).c_str());
}

- (void)pluginCancel:(NSString*)pluginId {
    if (auto* e = self.engine) e->plugin_cancel(to_std(pluginId).c_str());
}

- (void)pluginReload:(NSString*)pluginId {
    if (auto* e = self.engine) e->plugin_reload(to_std(pluginId).c_str());
}

- (NSArray<NSNumber*>*)effectCurve:(long long)layerId effect:(uint32_t)effect param:(uint32_t)param channel:(uint32_t)channel samples:(BOOL)samples {
    auto* e = self.engine; if (!e) return @[];
    float values[256]{};
    const u32 n = e->query_effect_curve(layerId, effect, param, channel, samples, values, samples ? 256 : 128);
    NSMutableArray<NSNumber*>* result = [NSMutableArray arrayWithCapacity:n];
    for (u32 i = 0; i < n; ++i) [result addObject:@(values[i])];
    return result;
}
- (int32_t)editEffectCurve:(long long)layerId effect:(uint32_t)effect param:(uint32_t)param channel:(uint32_t)channel action:(uint32_t)action point:(uint32_t)point x:(float)x y:(float)y {
    auto* e = self.engine;
    return e ? e->edit_effect_curve(layerId, effect, param, channel, action, point, x, y) : -1;
}

- (NSArray<NSNumber*>*)effectGradient:(long long)layerId effect:(uint32_t)effect param:(uint32_t)param {
    auto* e = self.engine; if (!e) return @[];
    float values[80]{};
    const u32 n = e->query_effect_gradient(layerId, effect, param, values, 80);
    NSMutableArray<NSNumber*>* result = [NSMutableArray arrayWithCapacity:n];
    for (u32 i = 0; i < n; ++i) [result addObject:@(values[i])];
    return result;
}
- (BOOL)setEffectGradient:(long long)layerId effect:(uint32_t)effect param:(uint32_t)param stops:(NSArray<NSNumber*>*)stops {
    auto* e = self.engine; if (!e || stops.count > 80) return NO;
    float values[80]{};
    for (NSUInteger i = 0; i < stops.count; ++i) values[i] = stops[i].floatValue;
    return e->set_effect_gradient(layerId, effect, param, values, static_cast<u32>(stops.count));
}

- (BOOL)setEffectSection:(long long)layerId effect:(uint32_t)effect section:(uint32_t)section open:(BOOL)open {
    auto* e = self.engine;
    return e && section > 0 && e->set_effect_section_open(static_cast<aurea::u64>(layerId), effect, section, open == YES);
}

- (NSArray<NSDictionary<NSString*, id>*>*)effectSpecs:(uint32_t)typeId {
    auto* e = self.engine;
    if (!e) return @[];
    std::vector<aurea::bridge::EffectParamRow> rows(256);
    std::vector<char> blob(64 * 1024);
    u32 written = e->query_effect_specs(typeId, rows.data(), static_cast<u32>(rows.size()),
                                        blob.data(), static_cast<u32>(blob.size()));
    if (written == static_cast<u32>(rows.size())) {
        rows.assign(written * 2, {});
        written = e->query_effect_specs(typeId, rows.data(), static_cast<u32>(rows.size()),
                                        blob.data(), static_cast<u32>(blob.size()));
    }
    NSMutableArray<NSDictionary<NSString*, id>*>* out = [NSMutableArray arrayWithCapacity:written];
    for (u32 i = 0; i < written; ++i) [out addObject:param_row_dict(rows[i], blob)];
    return out;
}

- (NSArray<NSNumber*>*)curveForLayer:(long long)layerId property:(uint32_t)property
                                from:(int32_t)from to:(int32_t)to count:(uint32_t)count {
    auto* e = self.engine;
    if (!e || count == 0) return @[];
    std::vector<f32> values(count);
    const u32 written = e->query_curve(static_cast<aurea::u64>(layerId), property, from, to,
                                       values.data(), count);
    return floats_to_array(values.data(), written);
}

- (NSData*)waveformForLayer:(long long)layerId startFrame:(double)startFrame
            framesPerBucket:(double)framesPerBucket count:(uint32_t)count {
    auto* e = self.engine;
    if (!e || count == 0) return nil;
    std::vector<u8> buckets(count);
    const u32 written = e->query_waveform(static_cast<aurea::u64>(layerId), startFrame, framesPerBucket,
                                          count, buckets.data());
    if (written == 0) return nil;
    return [NSData dataWithBytes:buckets.data() length:written];
}

- (void)selectLayers:(NSArray<NSNumber*>*)layerIds {
    auto* e = self.engine;
    if (!e) return;
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    if (ids.empty()) {
        e->clear_selection();
        return;
    }
    e->set_selection(ids.data(), static_cast<aurea::u32>(ids.size()));
    e->request_render();
}

- (void)clearSelection {
    if (auto* e = self.engine) e->clear_selection();
}

- (NSArray<NSNumber*>*)selection {
    auto* e = self.engine;
    if (!e) return @[];
    const u32 n = e->selection_count();
    std::vector<aurea::u64> ids(n > 0 ? n : 1);
    const u32 written = e->get_selection(ids.data(), n > 0 ? n : 1);
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:written];
    for (u32 i = 0; i < written; ++i) [out addObject:@(ids[i])];
    return out;
}

- (NSArray<NSNumber*>*)searchLayers:(NSString*)query {
    auto* e = self.engine;
    if (!e) return @[];
    const std::vector<aurea::u64> ids = e->search_layers(to_std(query));
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:ids.size()];
    for (aurea::u64 id : ids) [out addObject:@(id)];
    return out;
}

// =============================================================================
// Áudio da camada
// =============================================================================
- (void)setLayer:(long long)layerId audioGain:(float)gain {
    if (auto c = _batch.add(CommandType::AudioSetGain)) {
        c->audio_gain.layer = layer_of(layerId);
        c->audio_gain.gain = gain;
    }
    [self flush];
}

- (void)setLayer:(long long)layerId audioVolume:(float)volume {
    // Volume PARADO (o animado são keyframes de AudioVolume).
    if (auto c = _batch.add(CommandType::AudioSetVolume)) {
        c->audio_gain.layer = layer_of(layerId);
        c->audio_gain.gain = volume;
    }
}

- (void)setLayer:(long long)layerId audioPan:(float)pan {
    if (auto c = _batch.add(CommandType::AudioSetPan)) {
        c->audio_gain.layer = layer_of(layerId);
        c->audio_gain.gain = pan;
    }
}

- (void)setLayer:(long long)layerId audioMuted:(BOOL)muted {
    if (auto c = _batch.add(CommandType::AudioSetMuted)) {
        c->audio_flag.layer = layer_of(layerId);
        c->audio_flag.flag = muted != NO;
    }
    [self flush];
}
- (void)setText:(long long)layerId strokeR:(float)r g:(float)g b:(float)b a:(float)a {
    if (auto c = _batch.add(CommandType::TextSetStrokeColor)) {
        c->text_color.layer = layer_of(layerId);
        c->text_color.r = r; c->text_color.g = g; c->text_color.b = b; c->text_color.a = a;
    }
    [self flush];
}

- (void)setLayer:(long long)layerId audioSolo:(BOOL)solo {
    if (auto c = _batch.add(CommandType::AudioSetSolo)) {
        c->audio_flag.layer = layer_of(layerId);
        c->audio_flag.flag = solo != NO;
    }
    [self flush];
}

- (NSArray<NSNumber*>*)shapeParams:(long long)layerId {
    auto* e = self.engine;
    float values[aurea::Engine::kShapeParamFloats]{};
    if (!e || !e->query_shape_params(layerId, values, aurea::Engine::kShapeParamFloats)) return @[];
    return floats_to_array(values, aurea::Engine::kShapeParamFloats);
}
// --- Omega aparência (área 05) -----------------------------------------------------
- (int)decorationAdd:(long long)layerId role:(int)role {
    auto* e = self.engine;
    if (!e || role < 0) return -1;
    const aurea::u32 id = e->decoration_add(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(role));
    return id == aurea::kInvalidIndex ? -1 : static_cast<int>(id);
}
- (BOOL)decorationMove:(long long)layerId effect:(uint32_t)effectId slot:(uint32_t)slot {
    auto* e = self.engine; return e && e->decoration_move(static_cast<aurea::u64>(layerId), effectId, slot);
}
- (BOOL)decorationSetShadowOffset:(long long)layerId effect:(uint32_t)effectId dx:(float)dx dy:(float)dy {
    auto* e = self.engine; return e && e->decoration_set_shadow_offset(static_cast<aurea::u64>(layerId), effectId, dx, dy);
}
- (NSArray<NSNumber*>*)decorationShadowOffset:(long long)layerId effect:(uint32_t)effectId {
    auto* e = self.engine;
    float dx = 0.0f, dy = 0.0f;
    if (!e || !e->decoration_shadow_offset(static_cast<aurea::u64>(layerId), effectId, dx, dy)) return @[];
    return @[@(dx), @(dy)];
}
- (NSArray<NSNumber*>*)shapeFill:(long long)layerId {
    auto* e = self.engine;
    float values[aurea::Engine::kShapeFillFloats]{};
    if (!e || !e->query_shape_fill(static_cast<aurea::u64>(layerId), values, aurea::Engine::kShapeFillFloats)) return @[];
    return floats_to_array(values, aurea::Engine::kShapeFillFloats);
}
- (BOOL)setShapeFillMode:(long long)layerId mode:(int)mode {
    auto* e = self.engine; return e && mode >= 0 && e->set_shape_fill_mode(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(mode));
}
- (BOOL)setShapeGradientType:(long long)layerId type:(int)type {
    auto* e = self.engine; return e && type >= 0 && e->set_shape_gradient_type(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(type));
}
- (BOOL)setShapeFillValue:(long long)layerId group:(int)group values:(NSArray<NSNumber*>*)values {
    auto* e = self.engine;
    if (!e || group < 0 || values.count > 4) return NO;
    float v[4]{};
    for (NSUInteger i = 0; i < values.count; ++i) v[i] = values[i].floatValue;
    return e->set_shape_fill_value(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(group), v, static_cast<aurea::u32>(values.count));
}
- (BOOL)toggleShapeFillKey:(long long)layerId group:(int)group {
    auto* e = self.engine; return e && group >= 0 && e->toggle_shape_fill_key(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(group));
}
- (NSArray<NSNumber*>*)snapTargets:(long long)layerId axis:(int)axis {
    auto* e = self.engine;
    if (!e || axis < 0) return @[];
    constexpr aurea::u32 kCap = 512;
    std::vector<float> values(kCap), guides(kCap);
    const aurea::u32 n = e->query_snap_targets(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(axis), values.data(), guides.data(), kCap);
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:n * 2];
    for (aurea::u32 i = 0; i < n; ++i) { [out addObject:@(values[i])]; [out addObject:@(guides[i])]; }
    return out;
}
- (NSArray<NSNumber*>*)snapValueFromFinger:(NSArray<NSNumber*>*)targets plateau:(float)plateau finger:(float)finger {
    std::vector<float> t(targets.count);
    for (NSUInteger i = 0; i < targets.count; ++i) t[i] = targets[i].floatValue;
    aurea::i32 active = -1;
    const float v = aurea::snap::value_from_finger(t.data(), static_cast<aurea::u32>(t.size()), plateau, finger, &active);
    return @[@(v), @(active)];
}
- (float)snapFingerFromValue:(NSArray<NSNumber*>*)targets plateau:(float)plateau value:(float)value {
    std::vector<float> t(targets.count);
    for (NSUInteger i = 0; i < targets.count; ++i) t[i] = targets[i].floatValue;
    return aurea::snap::finger_from_value(t.data(), static_cast<aurea::u32>(t.size()), plateau, value);
}
- (NSArray<NSNumber*>*)dialSnap:(float)accumDeg {
    bool snapped = false;
    const float v = aurea::snap::dial_snap(accumDeg, &snapped);
    return @[@(v), @(snapped ? 1.0f : 0.0f)];
}
- (NSArray<NSNumber*>*)hueSnap:(float)hueDeg {
    bool snapped = false;
    const float v = aurea::snap::hue_snap(hueDeg, &snapped);
    return @[@(v), @(snapped ? 1.0f : 0.0f)];
}
- (float)hueTouchStart:(float)currentDeg touch:(float)touchDeg { return aurea::snap::hue_touch_start(currentDeg, touchDeg); }
- (float)padAcceleration:(float)smoothedSpeed { return aurea::snap::pad_acceleration(smoothedSpeed); }
- (int)nudgeSide:(float)x y:(float)y width:(float)width height:(float)height {
    return static_cast<int>(aurea::snap::nudge_side(x, y, width, height));
}
- (NSArray<NSNumber*>*)parseColorCode:(NSString*)text {
    const char* chars = text.UTF8String;
    float rgba[4]{};
    if (!chars || !aurea::color_code::parse(std::string_view(chars), rgba)) return @[];
    return @[@(rgba[0]), @(rgba[1]), @(rgba[2]), @(rgba[3])];
}
- (NSString*)formatColorCode:(float)r g:(float)g b:(float)b a:(float)a withAlpha:(BOOL)withAlpha {
    const float rgba[4] = {r, g, b, a};
    char text[16]{};
    (void)aurea::color_code::format(rgba, withAlpha == YES, text, sizeof(text));
    return [NSString stringWithUTF8String:text] ?: @"";
}
- (BOOL)colorWantsDarkText:(float)r g:(float)g b:(float)b a:(float)a {
    const float rgba[4] = {r, g, b, a};
    return aurea::color_code::wants_dark_text(rgba);
}
- (NSArray<NSNumber*>*)particleParams:(long long)layerId {
    auto* e = self.engine;
    constexpr auto count = static_cast<aurea::u32>(aurea::ParticleParam::Count);
    float v[count]{};
    if (!e || !e->query_particles(layerId, v)) return @[];
    return floats_to_array(v, count);
}
- (BOOL)setParticle:(long long)layerId param:(uint32_t)param value:(float)value {
    auto* e = self.engine; return e && e->set_particle_param(layerId, param, value);
}
- (BOOL)applyParticlePreset:(long long)layerId preset:(uint32_t)preset {
    auto* e = self.engine; return e && e->apply_particle_preset(layerId, preset);
}
- (NSArray<NSNumber*>*)particleLinks:(long long)layerId {
    auto* e = self.engine; aurea::u64 v[4]{};
    if (!e || !e->query_particle_links(layerId, v)) return @[];
    return @[@(v[0]), @(v[1]), @(v[2]), @(v[3])];
}
- (BOOL)setParticleLink:(long long)layerId kind:(uint32_t)kind target:(long long)target {
    auto* e = self.engine;
    if (!e) return NO;
    if (kind == 0) return e->set_particle_source(layerId, target);
    if (kind == 1) return e->set_particle_texture(layerId, target);
    if (kind == 2) return e->set_particle_mesh(layerId, target);
    return NO;
}
- (NSArray<NSNumber*>*)particleCurve:(long long)layerId kind:(uint32_t)kind {
    auto* e = self.engine; float v[32]{};
    if (!e || kind > 2) return @[];
    const auto count = e->query_particle_curve(layerId, kind, v, 32);
    return floats_to_array(v, std::min<aurea::u32>(count, 8) * (kind == 0 ? 4 : 2));
}
- (BOOL)setParticleCurve:(long long)layerId kind:(uint32_t)kind values:(NSArray<NSNumber*>*)values {
    auto* e = self.engine; float v[32]{};
    const auto stride = kind == 0 ? 4 : 2;
    if (!e || kind > 2 || values.count > 32 || values.count % stride != 0) return NO;
    for (NSUInteger n = 0; n < values.count; ++n) v[n] = values[n].floatValue;
    return e->set_particle_life_curves(layerId, kind, v, static_cast<aurea::u32>(values.count / stride));
}
- (void)keyParameter:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param time:(int32_t)time value:(float)value {
    if (auto c = _batch.add(CommandType::KeyframeInsert)) {
        c->keyframe.track.layer = layer_of(layerId);
        c->keyframe.track.property = static_cast<aurea::TrackProperty>(property);
        c->keyframe.track.effectIndex = effect; c->keyframe.track.effectParamIndex = param;
        c->keyframe.time = aurea::FrameIndex{time}; c->keyframe.value = value;
    }
    [self flush];
}
- (NSString*)savePreset:(long long)layerId kind:(uint32_t)kind name:(NSString*)name {
    auto* e = self.engine;
    if (!e || kind > 2) return @"";
    const auto json = e->save_preset(layerId, static_cast<aurea::presets::PresetKind>(kind), to_std(name));
    return [NSString stringWithUTF8String:json.c_str()] ?: @"";
}
- (NSString*)savePreset:(long long)layerId kind:(uint32_t)kind name:(NSString*)name parts:(uint32_t)parts {
    auto* e = self.engine; if (!e || kind > 2) return @"";
    const auto json = e->save_preset(layerId, static_cast<aurea::presets::PresetKind>(kind), to_std(name), parts);
    return to_ns(json);
}
- (NSString*)saveEffectPreset:(long long)layerId effect:(uint32_t)effectId name:(NSString*)name {
    auto* e = self.engine; if (!e) return @"";
    return to_ns(e->save_effect_preset(layerId, effectId, to_std(name)));
}
- (NSString*)importAlightMotion:(NSData*)data {
    aurea::presets::AlightImportReport report;
    std::string json;
    auto* e = self.engine;
    if (e && data) json = e->import_alight_motion(std::string(static_cast<const char*>(data.bytes), data.length), report);
    else report.error = e ? "arquivo vazio" : "motor indisponivel";
    return to_ns(aurea::presets::alight_import_envelope(json, report));
}
- (NSString*)importAeFile:(NSString*)path layer:(uint64_t)layer {
    auto* e = self.engine;
    aurea::ae::ImportReport report;
    if (e) report = e->import_ae_file(to_std(path).c_str(), layer);
    else report.message = "motor indisponivel";
    return to_ns(aurea::ae::report_json(report));
}
- (NSString*)importAeData:(NSData*)data fileName:(NSString*)fileName layer:(uint64_t)layer {
    return [self importAeData:data fileName:fileName layer:layer textAnimatorPro:NO];
}
- (NSString*)importAeData:(NSData*)data fileName:(NSString*)fileName layer:(uint64_t)layer textAnimatorPro:(BOOL)pro {
    auto* e = self.engine;
    aurea::ae::ImportReport report;
    if (e && data) report = e->import_ae_data(std::string(static_cast<const char*>(data.bytes), data.length), to_std(fileName), layer, pro);
    else report.message = e ? "arquivo vazio" : "motor indisponivel";
    return to_ns(aurea::ae::report_json(report));
}
+ (NSString*)importAeProjectFile:(NSString*)inputPath outputPath:(NSString*)outputPath title:(NSString*)title {
    const auto report = aurea::Engine::import_ae_project_file(to_std(inputPath).c_str(),
                                                             to_std(outputPath).c_str(), to_std(title).c_str());
    return to_ns(aurea::ae::report_json(report));
}
- (NSString*)applyPreset:(long long)layerId json:(NSString*)json duration:(int64_t)duration {
    auto* e = self.engine;
    if (!e) return @"Motor indisponível";
    std::string error;
    if (e->apply_preset(layerId, to_std(json), duration, &error)) return @"";
    return [NSString stringWithUTF8String:error.c_str()] ?: @"Preset inválido";
}
- (NSArray<NSNumber*>*)parseCaptionPreset:(NSString*)json {
    aurea::presets::Preset p;
    if (!aurea::presets::parse(to_std(json), p) || p.kind != aurea::presets::PresetKind::Caption) return @[];
    const auto& o = p.caption;
    return @[@(o.mode), @(o.maxWords), @(o.maxChars), @(o.maxLines), @(o.style), @(o.highlight), @(o.uppercase), @(o.breakOnPause), @(p.removeFillers), @(o.pauseSec), @(o.posY), @(o.sizeFrac), @(o.highlightColor.x), @(o.highlightColor.y), @(o.highlightColor.z)];
}
- (NSString*)makeCaptionPreset:(NSString*)name options:(NSDictionary<NSString*, NSNumber*>*)options {
    aurea::text::CaptionOptions o;
    auto number = [&](NSString* key, float fallback) { NSNumber* n = options[key]; return n && std::isfinite(n.floatValue) ? n.floatValue : fallback; };
    o.mode = static_cast<uint32_t>(std::clamp(number(@"mode", 0), 0.f, 1.f));
    o.maxWords = static_cast<uint32_t>(std::clamp(number(@"maxWords", 4), 1.f, 20.f));
    o.maxChars = static_cast<uint32_t>(std::clamp(number(@"maxChars", 18), 4.f, 80.f));
    o.maxLines = static_cast<uint32_t>(std::clamp(number(@"maxLines", 2), 1.f, 5.f));
    o.style = static_cast<uint32_t>(std::clamp(number(@"style", 2), 0.f, static_cast<float>(aurea::text::kCaptionStyleCount - 1)));
    o.highlight = number(@"highlight", 1) != 0; o.uppercase = number(@"uppercase", 0) != 0;
    o.breakOnPause = number(@"breakOnPause", 1) != 0;
    o.pauseSec = std::clamp(number(@"pauseSec", 0.6f), 0.05f, 5.f);
    o.posY = std::clamp(number(@"posY", 0.78f), 0.1f, 0.9f);
    o.sizeFrac = std::clamp(number(@"sizeFrac", 0.065f), 0.01f, 0.3f);
    o.highlightColor = {std::clamp(number(@"highlightR", 1), 0.f, 1.f), std::clamp(number(@"highlightG", 0.83f), 0.f, 1.f), std::clamp(number(@"highlightB", 0), 0.f, 1.f), 1.f};
    return to_ns(aurea::presets::make_caption_preset(to_std(name), o, number(@"removeFillers", 1) != 0));
}
- (NSArray<NSNumber*>*)parseCurvePreset:(NSString*)json {
    aurea::presets::Preset p;
    if (!aurea::presets::parse(to_std(json), p) || p.kind != aurea::presets::PresetKind::Curve) return @[];
    return @[@(static_cast<uint32_t>(p.curveInterp)), @(p.x1), @(p.y1), @(p.x2), @(p.y2), @(static_cast<uint32_t>(p.curvePower))];
}
- (NSString*)makeCurvePreset:(NSString*)name interpolation:(uint32_t)interpolation handles:(NSArray<NSNumber*>*)handles {
    // 4 alças (x1, y1, x2, y2) e, opcional, a força da bézier (1..3).
    if (handles.count != 4 && handles.count != 5) return @"";
    for (NSNumber* n in handles) if (!std::isfinite(n.floatValue)) return @"";
    const auto interp = static_cast<aurea::Interpolation>(std::min<uint32_t>(interpolation, static_cast<uint32_t>(aurea::kLastInterpolation)));
    const uint32_t power = handles.count == 5 ? static_cast<uint32_t>(std::clamp(handles[4].floatValue, 1.f, 3.f) + 0.5f) : 1u;
    // Curva com parâmetros: o marcador em y2 atravessa (Math.hpp, kEaseParamMarker).
    const float y2 = aurea::ease_has_params(interp) && handles[3].floatValue == aurea::kEaseParamMarker
        ? aurea::kEaseParamMarker : std::clamp(handles[3].floatValue, -2.f, 3.f);
    return to_ns(aurea::presets::make_curve_preset(to_std(name), interp, std::clamp(handles[0].floatValue, 0.f, 1.f), std::clamp(handles[1].floatValue, -2.f, 3.f), std::clamp(handles[2].floatValue, 0.f, 1.f), y2, power));
}
- (NSArray<NSNumber*>*)speedGraphTangent:(NSArray<NSNumber*>*)handles incoming:(BOOL)incoming
    power:(uint32_t)power base:(float)base fraction:(float)fraction velocity:(float)velocity editing:(BOOL)editing {
    if (handles.count < 4) return @[];
    float values[4] = {handles[0].floatValue, handles[1].floatValue, handles[2].floatValue, handles[3].floatValue};
    if (!aurea::speed_graph_tangent(values, incoming, power, base, fraction, velocity, editing)) return @[];
    const float position[] = {fraction, velocity};
    return editing ? floats_to_array(values, 4) : floats_to_array(position, 2);
}
- (NSArray<NSNumber*>*)temporalEase:(BOOL)toHandles values:(NSArray<NSNumber*>*)values seconds:(float)seconds delta:(float)delta {
    if (values.count < 4) return @[];
    const float a = values[0].floatValue, b = values[1].floatValue, c = values[2].floatValue, d = values[3].floatValue;
    float out[4]{};
    aurea::TemporalEase e;
    if (toHandles) {
        e.speedOut = a; e.influenceOut = b; e.speedIn = c; e.influenceIn = d;
        if (!aurea::temporal_ease_to_handles(e, seconds, delta, out)) return @[];
    } else {
        if (!aurea::temporal_ease_from_handles(a, b, c, d, seconds, delta, e)) return @[];
        out[0] = e.speedOut; out[1] = e.influenceOut; out[2] = e.speedIn; out[3] = e.influenceIn;
    }
    return floats_to_array(out, 4);
}
- (NSArray<NSNumber*>*)sampleEase:(uint32_t)interpolation handles:(NSArray<NSNumber*>*)handles count:(uint32_t)count {
    // O trecho amostrado pelo MOTOR (`sample_keyframe_ease`): o gráfico desenha estes números.
    if (interpolation > static_cast<uint32_t>(aurea::kLastInterpolation) || handles.count < 4 || count < 2 || count > 1025) return @[];
    aurea::Keyframe k;
    k.interp = static_cast<aurea::Interpolation>(interpolation);
    k.bx1 = handles[0].floatValue; k.by1 = handles[1].floatValue; k.bx2 = handles[2].floatValue; k.by2 = handles[3].floatValue;
    k.easePower = aurea::clamp_ease_power(handles.count >= 5 ? static_cast<aurea::u32>(std::max(0, handles[4].intValue)) : 1u);
    float values[1025];
    const auto n = aurea::sample_keyframe_ease(k, values, count);
    return floats_to_array(values, n);
}
// --- Curva LIVRE (animation/FreeEase.hpp): o mesmo que os nativeFreeEase* do Android.
static bool free_points_from(NSArray<NSNumber*>* points, std::vector<aurea::FreeEasePoint>& out) {
    const NSUInteger count = points.count / aurea::kFreeEaseFloats;
    if (count < 2 || count > aurea::kFreeEaseMaxPoints) return false;
    std::vector<float> v(count * aurea::kFreeEaseFloats);
    for (NSUInteger i = 0; i < v.size(); ++i) v[i] = points[i].floatValue;
    aurea::free_ease_from_floats(v.data(), static_cast<aurea::u32>(count), out);
    aurea::free_ease_sanitize(out);
    return true;
}
static NSArray<NSNumber*>* free_points_to(const std::vector<aurea::FreeEasePoint>& p) {
    std::vector<float> v(p.size() * aurea::kFreeEaseFloats);
    const auto n = aurea::free_ease_to_floats(p, v.data(), static_cast<aurea::u32>(p.size()));
    return floats_to_array(v.data(), n * aurea::kFreeEaseFloats);
}
- (NSArray<NSNumber*>*)freeEaseFromCurve:(uint32_t)interpolation handles:(NSArray<NSNumber*>*)handles {
    if (interpolation > static_cast<uint32_t>(aurea::kLastInterpolation) || handles.count < 4) return @[];
    const float x1 = handles[0].floatValue, y1 = handles[1].floatValue, x2 = handles[2].floatValue, y2 = handles[3].floatValue;
    if (!std::isfinite(x1) || !std::isfinite(y1) || !std::isfinite(x2) || !std::isfinite(y2)) return @[];
    const auto power = aurea::clamp_ease_power(handles.count >= 5 ? static_cast<aurea::u32>(std::max(0, handles[4].intValue)) : 1u);
    std::vector<aurea::FreeEasePoint> p;
    aurea::free_ease_from_curve(static_cast<aurea::Interpolation>(interpolation), x1, y1, x2, y2, power, p);
    return free_points_to(p);
}
- (NSArray<NSNumber*>*)sampleFreeEase:(NSArray<NSNumber*>*)points count:(uint32_t)count {
    std::vector<aurea::FreeEasePoint> p;
    if (count < 2 || count > 1025 || !free_points_from(points, p)) return @[];
    float values[1025];
    for (uint32_t i = 0; i < count; ++i) values[i] = aurea::free_ease_eval(p, static_cast<float>(i) / static_cast<float>(count - 1));
    return floats_to_array(values, count);
}
- (NSArray<NSNumber*>*)freeEaseInsert:(NSArray<NSNumber*>*)points x:(float)x {
    std::vector<aurea::FreeEasePoint> p;
    if (!free_points_from(points, p) || !aurea::free_ease_insert(p, x)) return @[];
    return free_points_to(p);
}
- (NSArray<NSNumber*>*)freeEaseRemove:(NSArray<NSNumber*>*)points index:(uint32_t)index {
    std::vector<aurea::FreeEasePoint> p;
    if (!free_points_from(points, p) || !aurea::free_ease_remove(p, index)) return @[];
    return free_points_to(p);
}
- (NSArray<NSNumber*>*)freeEaseWithCycles:(NSArray<NSNumber*>*)points cycles:(float)cycles {
    std::vector<aurea::FreeEasePoint> p;
    if (!free_points_from(points, p)) return @[];
    return free_points_to(aurea::free_ease_with_cycles(p, cycles));
}
- (uint32_t)freeEaseCycles:(NSArray<NSNumber*>*)points {
    std::vector<aurea::FreeEasePoint> p;
    return free_points_from(points, p) ? aurea::free_ease_cycles(p) : 0;
}
- (NSString*)trackPoint:(long long)layerId x:(float)x y:(float)y stabilize:(BOOL)stabilize {
    auto* e = self.engine; if (!e) return @"Motor indisponível";
    auto result = e->track_point(layerId, x, y, stabilize);
    return result.ok() ? @"" : @"Não foi possível rastrear esse ponto. Escolha um detalhe visível no vídeo.";
}
- (BOOL)startMotionTrack:(long long)layer tool:(uint32_t)tool model:(uint32_t)model backward:(BOOL)backward points:(NSArray<NSNumber*>*)points feature:(float)feature search:(float)search confidence:(float)confidence validateBack:(BOOL)validateBack {
    auto* e=self.engine;if(!e||points.count>8||points.count%2)return NO;
    float xy[8]{};for(NSUInteger i=0;i<points.count;++i)xy[i]=points[i].floatValue;
    return e->start_motion_track(layer,tool,model,backward,xy,static_cast<aurea::u32>(points.count/2),feature,search,confidence,validateBack);
}
- (void)cancelMotionTrack { if(auto* e=self.engine)e->cancel_motion_track(); }
- (void)pauseMotionTrack:(BOOL)paused { if (auto* e = self.engine) (void)e->pause_motion_track(paused); }
- (BOOL)startMotionRepair:(long long)layer tool:(uint32_t)tool first:(long long)first last:(long long)last points:(NSArray<NSNumber*>*)points {
    auto* e = self.engine;
    if (!e || points.count != 8) return NO;
    float xy[8]{};
    for (u32 i = 0; i < 8; ++i) xy[i] = points[i].floatValue;
    return e->start_motion_track(layer, tool, 0, false, xy, 4, 12, 48, .65f, false, first, last);
}
- (BOOL)finishMotionRepair:(BOOL)accept {
    auto* e = self.engine;
    return e && e->finish_motion_repair(accept);
}
- (NSArray<NSNumber*>*)motionTrackReview:(long long)source {
    auto* e = self.engine;
    if (!e) return @[];
    const auto data = e->motion_track_review(source, 160);
    return floats_to_array(data.data(), data.size());
}
- (NSArray<NSNumber*>*)motionTrackTrail:(long long)source frame:(long long)frame {
    auto* e = self.engine;
    if (!e) return @[];
    const auto data = e->motion_track_trail(source, frame);
    return floats_to_array(data.data(), data.size());
}
- (NSString*)motionTrackCsv:(long long)source {
    auto* e = self.engine;
    if (!e) return nil;
    const auto data = e->motion_track_csv(source);
    return data.empty() ? nil : [NSString stringWithUTF8String:data.c_str()];
}
- (uint32_t)applyLandmarkTracks:(long long)source samples:(NSData*)samples face:(BOOL)face {
    auto* e = self.engine;
    constexpr NSUInteger stride = (2 + 33 * 4) * sizeof(float);
    if (!e || samples.length % stride || samples.length > 9000 * stride) return 0;
    std::vector<float> values(samples.length / sizeof(float));
    [samples getBytes:values.data() length:samples.length];
    return e->apply_landmark_tracks(source, values.data(), static_cast<aurea::u32>(samples.length / stride), face);
}
- (BOOL)restoreMotionTrack:(long long)layer { auto* e=self.engine;return e&&e->restore_motion_track(layer); }
- (long long)motionTrackSource { auto* e=self.engine;return e?static_cast<long long>(e->motion_track_source()):0; }
- (NSArray<NSNumber*>*)motionTrackFeatures:(long long)frame {
    auto* e = self.engine;
    if (!e) return @[];
    float features[12]{};
    const auto count = e->motion_track_features(frame, features, 4);
    return floats_to_array(features, count * 3);
}
- (NSDictionary<NSString*, id>*)motionTrackStatus {
    auto* e=self.engine;if(!e)return @{};const auto s=e->motion_track_status();
    return @{ @"state":@(s.state), @"progress":@(s.progress), @"tool":@(s.tool), @"frames":@(s.frames), @"validFrames":@(s.validFrames), @"lost":@(s.lost), @"reacquired":@(s.reacquired), @"confidence":@(s.confidence), @"error":@(s.errorPx), @"crop":@(s.cropPercent), @"memoryMB":@(s.memoryBytes/1048576.0), @"paused":@(s.paused), @"message":[NSString stringWithUTF8String:s.message.c_str()]?:@"" };
}
- (NSString*)applyMotionTrack:(long long)target apply:(uint32_t)apply lock:(BOOL)lock smooth:(float)smooth maxScale:(float)maxScale crop:(uint32_t)crop {
    auto* e=self.engine;if(!e)return @"Motor indisponível";
    auto r=e->apply_motion_track(target,apply,lock,smooth,maxScale,crop);
    return r.ok()?@"":[NSString stringWithUTF8String:std::string(r.status().detail()).c_str()]?:@"Não foi possível aplicar o rastreio";
}
- (NSDictionary<NSString*, id>*)cameraTrackingStatus {
    auto* e = self.engine; if (!e) return @{};
    const auto s = e->camera_track_status();
    return @{@"state": @(s.state), @"progress": @(s.progress), @"frames": @(s.frames), @"solved": @(s.framesSolved),
             @"confidence": @(s.confidence), @"error": @(s.rmsError), @"rotationOnly": @(s.rotationOnly),
             @"cached": @(s.cached), @"fovDeg": @(s.fovDeg),
             @"shotType": @(s.shotType), @"method": @(s.method), @"fovStartDeg": @(s.fovStartDeg), @"fovEndDeg": @(s.fovEndDeg),
             @"fovMinDeg": @(s.fovMinDeg), @"fovMaxDeg": @(s.fovMaxDeg), @"k1": @(s.k1), @"k2": @(s.k2),
             @"lensSolved": @(s.lensSolved), @"k2Solved": @(s.k2Solved), @"averageErrorPx": @(s.averageErrorPx),
             @"message": [NSString stringWithUTF8String:s.message.c_str()] ?: @""};
}
- (NSArray<NSNumber*>*)gizmo:(long long)layerId length:(float)length {
    float points[8]{}; auto* e = self.engine;
    return e && e->query_gizmo(layerId, length, points) ? floats_to_array(points, 8) : @[];
}
- (NSArray<NSNumber*>*)pivotDragBasis:(long long)layer {
    f32 values[aurea::Engine::kPivotDragFloats]{};
    if (!self.engine || !self.engine->query_pivot_drag_basis(static_cast<u64>(layer), values)) return @[];
    return floats_to_array(values, aurea::Engine::kPivotDragFloats);
}

- (NSArray<NSNumber*>*)previewGestureBasis:(long long)layer {
    float values[13]{};
    if (!self.engine || !self.engine->query_preview_gesture_basis(static_cast<u64>(layer), values)) return @[];
    return floats_to_array(values, 13);
}
- (NSArray<NSNumber*>*)previewGestureValue:(NSArray<NSNumber*>*)basis dx:(float)dx dy:(float)dy rotate:(BOOL)rotate {
    if (basis.count != 13) return @[];
    float values[13]{};
    for (NSUInteger i=0; i<13; ++i) values[i] = basis[i].floatValue;
    const auto v = aurea::preview_gesture_value(values, dx, dy, rotate);
    return @[@(v.x), @(v.y), @(v.z)];
}
- (NSArray<NSNumber*>*)gizmoMoveLocal:(long long)layerId axis:(uint32_t)axis amount:(float)amount {
    float xyz[3]{}; auto* e = self.engine;
    return e && e->gizmo_move_local(layerId, axis, amount, xyz) ? floats_to_array(xyz, 3) : @[];
}
- (NSArray<NSNumber*>*)gizmo:(long long)layerId length:(float)length localSpace:(BOOL)localSpace {
    float points[8]{}; auto* e = self.engine;
    return e && e->query_gizmo(layerId, length, points, localSpace) ? floats_to_array(points, 8) : @[];
}
- (NSArray<NSNumber*>*)trackball:(long long)layerId {
    float values[aurea::trackball::kQueryFloats]{}; auto* e = self.engine;
    return e && e->query_trackball(layerId, values) ? floats_to_array(values, aurea::trackball::kQueryFloats) : @[];
}
- (NSArray<NSNumber*>*)trackballDrag:(NSArray<NSNumber*>*)args {
    if (args.count != aurea::trackball::kDragArgs) return @[];
    float in[aurea::trackball::kDragArgs]{}, out[aurea::trackball::kDragOut]{};
    for (NSUInteger i = 0; i < aurea::trackball::kDragArgs; ++i) in[i] = args[i].floatValue;
    return aurea::trackball::drag(in, out) ? floats_to_array(out, aurea::trackball::kDragOut) : @[];
}
- (int)trackballHit:(NSArray<NSNumber*>*)axes x:(float)x y:(float)y radius:(float)radius tolerance:(float)tolerance {
    if (axes.count < 9) return aurea::trackball::kNone;
    float a[9]{};
    for (NSUInteger i = 0; i < 9; ++i) a[i] = axes[i].floatValue;
    return aurea::trackball::hit_test(a, x, y, radius, tolerance);
}
- (void)cancelCameraTracking { if (auto* e = self.engine) e->cancel_camera_track(); }
- (BOOL)refineCameraTrack:(BOOL)remove motion:(uint32_t)motion fov:(float)fov { auto* e=self.engine;return e&&e->refine_camera_track(remove,motion,fov); }
- (BOOL)startCameraTrack:(long long)layerId mode:(uint32_t)mode motion:(uint32_t)motion fov:(float)fov
                shotType:(uint32_t)shotType lens:(uint32_t)lens {
    auto* e = self.engine;
    return e && e->start_camera_track(static_cast<aurea::u64>(layerId), mode, motion, fov, shotType, lens);
}
- (BOOL)refineCameraTrack:(BOOL)remove motion:(uint32_t)motion fov:(float)fov shotType:(uint32_t)shotType lens:(uint32_t)lens {
    auto* e = self.engine;
    return e && e->refine_camera_track(remove, motion, fov, shotType, lens);
}
- (NSArray<NSNumber*>*)cameraTrackFrameInfo {
    auto* e = self.engine; if (!e) return @[];
    std::vector<float> values(static_cast<size_t>(aurea::tracking::kMaxCameraTrackFrames) * 2);
    const auto n = e->camera_track_frame_info(values.data(), aurea::tracking::kMaxCameraTrackFrames);
    return floats_to_array(values.data(), n * 2);
}
- (NSString*)addCameraTrackLensEffect:(long long)layerId redistort:(BOOL)redistort {
    auto* e = self.engine; if (!e) return @"Motor indisponível";
    const auto r = e->add_camera_track_lens_effect(static_cast<aurea::u64>(layerId), redistort == YES);
    return r.ok() ? @"" : ([NSString stringWithUTF8String:std::string(r.status().detail()).c_str()] ?: @"Não foi possível adicionar o efeito");
}
- (NSArray<NSNumber*>*)cameraTrackTarget:(long long)frame { auto* e=self.engine;if(!e)return @[];float xy[64]{};const auto n=e->camera_track_target(frame,xy,32);return floats_to_array(xy,n*2); }
- (BOOL)calibrateCameraScene:(uint32_t)operation distance:(float)distance { auto* e=self.engine;return e&&e->calibrate_camera_scene(operation,distance); }
- (BOOL)placeModelOnTrack:(long long)layer { auto* e=self.engine;return e&&e->place_model_on_track(layer); }
- (NSArray<NSNumber*>*)cameraFeaturesAtFrame:(long long)frame {
    auto* e = self.engine; if (!e) return @[];
    std::vector<float> points(4500);
    auto count = e->camera_track_features(frame, points.data(), 1500);
    return floats_to_array(points.data(), count * 3);
}
- (NSString*)applyCameraSelectionAtFrame:(long long)frame x0:(float)x0 y0:(float)y0 x1:(float)x1 y1:(float)y1 {
    auto* e = self.engine; if (!e) return @"Motor indisponível";
    auto result = e->apply_camera_track(frame, aurea::Vec4{x0, y0, x1, y1});
    return result.ok() ? @"" : @"Selecione pontos 3D resolvidos no trecho analisado.";
}
- (NSString*)applyCameraTracking {
    auto* e = self.engine; if (!e) return @"Motor indisponível";
    return e->apply_camera_track().ok() ? @"" : @"A análise ainda não produziu uma câmera válida.";
}
- (BOOL)restoreCameraTrackForLayer:(long long)layerId {
    auto* e = self.engine; return e && e->restore_camera_track(layerId);
}
- (NSArray<NSNumber*>*)cameraTrackDetailsAtFrame:(long long)frame {
    auto* e = self.engine; if (!e) return @[];
    std::vector<float> values(9000);
    const auto count = e->camera_track_features_detail(frame, values.data(), 1500);
    return floats_to_array(values.data(), count * 6);
}
- (NSArray<NSNumber*>*)cameraTrackReconstruction:(long long)source frame:(long long)frame {
    auto* e = self.engine;
    if (!e) return @[];
    const auto values = e->camera_track_reconstruction(source, frame);
    return floats_to_array(values.data(), values.size());
}
- (uint32_t)selectCameraTrackPoints:(NSArray<NSNumber*>*)ids operation:(uint32_t)operation {
    auto* e = self.engine; if (!e || ids.count > 1500) return 0;
    std::vector<aurea::u32> values; for (NSNumber* value in ids) if (value.longLongValue >= 0) values.push_back(value.unsignedIntValue);
    return e->select_camera_track_points(values.data(), static_cast<aurea::u32>(values.size()), operation);
}
- (uint32_t)selectCameraTrackPolygon:(long long)frame points:(NSArray<NSNumber*>*)points
                          operation:(uint32_t)operation onlyGood:(BOOL)onlyGood {
    auto* e = self.engine;
    if (!e) return 0;
    std::array<aurea::f32, aurea::tracking::kMaxCameraTrackLassoVertices * 2> vertices;
    if (points.count % 2 || points.count > vertices.size()) return e->select_camera_track_points(nullptr, 0, 1);
    for (NSUInteger i = 0; i < points.count; ++i) vertices[i] = points[i].floatValue;
    return e->select_camera_track_polygon(frame, vertices.data(), static_cast<aurea::u32>(points.count / 2),
                                           operation, onlyGood == YES);
}
- (NSString*)createCameraTrackObject:(uint32_t)kind {
    auto* e = self.engine; if (!e) return @"Motor indisponível";
    const auto result = e->apply_camera_track(-1, {}, kind);
    return result.ok() ? @"" : @"Não foi possível criar. Selecione pontos resolvidos ou reanalise o trecho após mudar o tempo do vídeo.";
}
- (NSString*)trackMask:(long long)layerId mask:(uint32_t)mask mode:(uint32_t)mode {
    auto* e = self.engine; if (!e) return @"Motor indisponível";
    return e->track_mask(layerId, mask, mode).ok() ? @"" : @"A máscara não encontrou detalhes suficientes para seguir.";
}
- (NSString*)layerMediaPath:(long long)layerId {
    auto* e = self.engine; if (!e) return @"";
    const auto p = e->layer_media_path(layerId); return [NSString stringWithUTF8String:p.c_str()] ?: @"";
}
- (long long)replaceLayer:(long long)layerId withVideo:(NSString*)path name:(NSString*)name {
    return [self replaceLayer:layerId withVideo:path name:name verifyUpgrade:NO];
}
- (long long)replaceLayer:(long long)layerId withVideo:(NSString*)path name:(NSString*)name verifyUpgrade:(BOOL)verifyUpgrade {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    aurea::VideoImport request;
    request.sourcePath = to_std(path);
    request.displayName = to_std(name);
    const aurea::Result<aurea::u64> r = e->replace_layer_video(static_cast<aurea::u64>(layerId), request, verifyUpgrade);
    if (!r.ok()) {
        _lastImportError = to_ns(std::string(r.status().message()));
        return -static_cast<long long>(r.status().code());
    }
    _lastImportError = @"";
    return static_cast<long long>(*r);
}
- (long long)replaceLayer:(long long)layerId withImageFile:(NSString*)path name:(NSString*)name {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    aurea::ImagePixels pixels;
    const std::string source = to_std(path);
    if (!aurea::ios::ios_load_image(source.c_str(), pixels, nullptr)) {
        _lastImportError = @"imagem ilegivel";
        return -static_cast<long long>(aurea::Errc::UnsupportedFormat);
    }
    const std::string display = to_std(name);
    const aurea::Result<aurea::u64> r = e->replace_layer_image_pixels(static_cast<aurea::u64>(layerId),
        std::move(pixels), display.empty() ? source.c_str() : display.c_str(), source.c_str());
    if (!r.ok()) {
        _lastImportError = to_ns(std::string(r.status().message()));
        return -static_cast<long long>(r.status().code());
    }
    _lastImportError = @"";
    return static_cast<long long>(*r);
}
- (NSString*)layerSourcePath:(long long)layerId {
    auto* e = self.engine; if (!e) return @"";
    const auto p = e->layer_source_path(static_cast<aurea::u64>(layerId));
    return [NSString stringWithUTF8String:p.c_str()] ?: @"";
}
- (NSArray<NSString*>*)projectFileMedia:(NSString*)path {
    auto* e = self.engine; if (!e) return nil;
    std::vector<aurea::package::MediaRef> refs;
    if (!e->project_file_media(to_std(path).c_str(), refs).ok()) return nil;
    NSMutableArray<NSString*>* out = [NSMutableArray arrayWithCapacity:refs.size() * 4];
    for (const auto& m : refs) {
        [out addObject:to_ns(m.stored)];
        [out addObject:to_ns(m.resolved)];
        [out addObject:to_ns(m.name)];
        [out addObject:[NSString stringWithFormat:@"%d", static_cast<int>(m.kind)]];
    }
    return out;
}
- (NSDictionary<NSString*, id>*)mediaReleasePlanIn:(NSString*)projectsDirectory deleted:(NSArray<NSString*>*)deleted
    roots:(NSArray<NSString*>*)roots keep:(NSArray<NSString*>*)keep editorOpen:(BOOL)editorOpen {
    auto* e = self.engine; if (!e) return nil;
    aurea::Engine::MediaStorageRequest r;
    r.projectsDirectory = to_std(projectsDirectory);
    r.deleted = aurea_storage_list(deleted);
    r.managedRoots = aurea_storage_list(roots);
    r.keepRoots = aurea_storage_list(keep);
    r.editorOpen = editorOpen;
    aurea::storage::ReleasePlan plan;
    const aurea::Status s = e->media_release_plan(r, plan);
    const bool blocked = plan.blocked || !s.ok();
    return @{@"blocked": @(blocked), @"bytes": @(plan.bytes), @"unreadable": @(plan.unreadable),
             @"paths": blocked ? @[] : aurea_storage_strings(plan.paths)};
}
- (NSDictionary<NSString*, id>*)mediaStorageScanIn:(NSString*)projectsDirectory roots:(NSArray<NSString*>*)roots
    keep:(NSArray<NSString*>*)keep minAgeSeconds:(int64_t)minAgeSeconds anyFile:(BOOL)anyFile {
    auto* e = self.engine; if (!e) return nil;
    aurea::Engine::MediaStorageRequest r;
    r.projectsDirectory = to_std(projectsDirectory);
    r.managedRoots = aurea_storage_list(roots);
    r.keepRoots = aurea_storage_list(keep);
    r.minAgeSeconds = static_cast<aurea::u64>(std::max<int64_t>(0, minAgeSeconds));
    r.anyFile = anyFile;
    aurea::storage::ScanResult scan;
    const aurea::Status s = e->media_storage_scan(r, scan);
    const bool blocked = scan.blocked || !s.ok();
    return @{@"blocked": @(blocked), @"usedBytes": @(scan.referencedBytes), @"usedFiles": @(scan.referencedFiles),
             @"orphanBytes": @(scan.orphanBytes), @"orphanFiles": @(scan.orphanFiles), @"unreadable": @(scan.unreadable),
             @"orphans": blocked ? @[] : aurea_storage_strings(scan.orphans)};
}
- (NSArray<NSNumber*>*)removeManagedMedia:(NSArray<NSString*>*)paths roots:(NSArray<NSString*>*)roots keep:(NSArray<NSString*>*)keep {
    auto* e = self.engine; if (!e) return @[@0, @0, @0];
    const auto r = e->remove_managed_media(aurea_storage_list(paths), aurea_storage_list(roots), aurea_storage_list(keep));
    return @[@(r.bytes), @(r.files), @(r.refused)];
}
- (BOOL)clearPreRenderCache {
    auto* e = self.engine;
    return e && e->clear_prerender_cache() ? YES : NO;
}
static NSDictionary<NSString*, id>* aurea_trash_entry(const aurea::storage::trash::Entry& e) {
    return @{@"id": to_ns(e.id), @"directory": to_ns(e.directory), @"projectFile": to_ns(e.projectFile),
             @"originalPath": to_ns(e.originalPath), @"thumbnail": to_ns(e.thumbnail), @"metaFile": to_ns(e.metaFile),
             @"deletedAt": @(e.deletedAt), @"expiresAt": @(e.expiresAt), @"bytes": @(e.bytes)};
}
+ (NSDictionary<NSString*, id>*)trashMoveProject:(NSString*)project thumbs:(NSString*)thumbs trash:(NSString*)trash
    now:(int64_t)nowSeconds {
    aurea::storage::trash::Entry e;
    if (!aurea::storage::trash::move_to_trash(to_std(project), to_std(thumbs), to_std(trash), nowSeconds, e).ok()) return nil;
    return aurea_trash_entry(e);
}
+ (NSArray<NSDictionary<NSString*, id>*>*)trashList:(NSString*)trash {
    std::vector<aurea::storage::trash::Entry> all;
    (void)aurea::storage::trash::list(to_std(trash), all);
    NSMutableArray* out = [NSMutableArray arrayWithCapacity:all.size()];
    for (const auto& e : all) [out addObject:aurea_trash_entry(e)];
    return out;
}
+ (NSString*)trashRestore:(NSString*)trash entry:(NSString*)entryId thumbs:(NSString*)thumbs {
    std::string restored;
    if (!aurea::storage::trash::restore(to_std(trash), to_std(entryId), to_std(thumbs), restored).ok()) return nil;
    return to_ns(restored);
}
+ (int64_t)trashRemove:(NSString*)trash entry:(NSString*)entryId {
    aurea::u64 freed = 0;
    if (!aurea::storage::trash::remove(to_std(trash), to_std(entryId), &freed).ok()) return -1;
    return static_cast<int64_t>(freed);
}
+ (NSArray<NSNumber*>*)contentKeyOfFile:(NSString*)path {
    aurea::u64 hash = 0, bytes = 0;
    if (!aurea::storage::file_content_key(to_std(path), hash, bytes).ok()) return nil;
    return @[@(static_cast<unsigned long long>(hash)), @(static_cast<unsigned long long>(bytes))];
}
- (NSDictionary<NSString*, id>*)planSequenceFrames:(NSArray<NSString*>*)names hashes:(NSArray<NSNumber*>*)hashes
    sizes:(NSArray<NSNumber*>*)sizes {
    auto* e = self.engine; if (!e) return nil;
    if (names.count != hashes.count || names.count != sizes.count) return @{@"error": @(static_cast<int>(aurea::Errc::InvalidArgument))};
    std::vector<aurea::storage::FrameKey> frames(names.count);
    for (NSUInteger i = 0; i < names.count; ++i)
        frames[i] = {to_std(names[i]), static_cast<aurea::u64>(hashes[i].unsignedLongLongValue),
                     static_cast<aurea::u64>(sizes[i].unsignedLongLongValue)};
    aurea::storage::FrameFolderPlan plan;
    const aurea::Status s = e->plan_sequence_frames(frames, plan);
    return @{@"error": @(s.ok() ? 0 : static_cast<int>(s.code())), @"reuse": @(plan.reuse),
             @"directory": to_ns(plan.directory), @"staging": to_ns(plan.staging)};
}
- (NSDictionary<NSString*, id>*)commitSequenceFrames:(NSString*)staging {
    auto* e = self.engine; if (!e) return nil;
    std::string directory;
    bool reused = false;
    const aurea::Status s = e->commit_sequence_frames(to_std(staging), directory, reused);
    return @{@"error": @(s.ok() ? 0 : static_cast<int>(s.code())), @"reused": @(reused), @"directory": to_ns(directory)};
}
- (BOOL)discardSequenceFrames:(NSString*)staging {
    auto* e = self.engine;
    return e && e->discard_sequence_frames(to_std(staging)) ? YES : NO;
}
- (NSArray<NSString*>*)projectFilePlugins:(NSString*)path {
    auto* e = self.engine; if (!e) return nil;
    std::vector<aurea::package::PluginFile> plugins;
    if (!e->project_file_plugins(to_std(path).c_str(), plugins).ok()) return nil;
    NSMutableArray<NSString*>* out = [NSMutableArray arrayWithCapacity:plugins.size() * 3];
    for (const auto& p : plugins) { [out addObject:to_ns(p.id)]; [out addObject:to_ns(p.version)]; [out addObject:to_ns(p.directory)]; }
    return out;
}
+ (NSArray<NSNumber*>*)exportProjectPackage:(NSString*)projectPath to:(NSString*)outPath title:(NSString*)title
                                  appVersion:(NSString*)appVersion media:(NSArray<NSString*>*)media plugins:(NSArray<NSString*>*)plugins
                                     library:(NSArray<NSString*>*)library {
    aurea::package::LibraryInfo info;   // 1.2.0 (F12)
    for (NSUInteger i = 0; i < library.count; ++i) {
        if (i == 0) info.pinned = [library[i] isEqualToString:@"1"];
        else if (i == 1) info.favorite = [library[i] isEqualToString:@"1"];
        else if (library[i].length > 0) info.tags.push_back(to_std(library[i]));
    }
    std::vector<aurea::package::PluginFile> carried;
    for (NSUInteger i = 0; i + 2 < plugins.count; i += 3) carried.push_back({to_std(plugins[i]), to_std(plugins[i + 1]), to_std(plugins[i + 2])});
    std::vector<aurea::package::MediaFile> files;
    for (NSUInteger i = 0; i + 2 < media.count; i += 3) {
        files.push_back({to_std(media[i]), to_std(media[i + 1]), to_std(media[i + 2])});
    }
    aurea::package::ExportResult r;
    const aurea::Status s = aurea::package::write_package(to_std(projectPath), to_std(outPath), to_std(title),
                                                          to_std(appVersion), files, &r, carried, &info);
    return @[@(static_cast<int>(s.code())), @(r.included), @(r.skipped)];
}
+ (NSArray<NSString*>*)importProjectPackage:(NSString*)packagePath project:(NSString*)projectOut mediaDir:(NSString*)mediaDir {
    aurea::package::ImportResult r;
    const aurea::Status s = aurea::package::read_package(to_std(packagePath), to_std(projectOut), to_std(mediaDir), r);
    NSMutableArray<NSString*>* out = [@[[NSString stringWithFormat:@"%d", static_cast<int>(s.code())], to_ns(r.title), to_ns(r.appVersion),
             [NSString stringWithFormat:@"%u", r.relinked], [NSString stringWithFormat:@"%u", r.missing]] mutableCopy];
    // 1.2.0 (F12): [5..7] = fixado, favorito, tags; os plugins vêm depois.
    std::string tags;
    for (const auto& t : r.library.tags) { if (!tags.empty()) tags += '\n'; tags += t; }
    [out addObject:r.library.pinned ? @"1" : @"0"];
    [out addObject:r.library.favorite ? @"1" : @"0"];
    [out addObject:to_ns(tags)];
    for (const auto& p : r.plugins) { [out addObject:to_ns(p.id)]; [out addObject:to_ns(p.version)]; [out addObject:to_ns(p.directory)]; }
    return out;
}
+ (NSInteger)appendBackupProject:(NSString*)packagePath to:(NSString*)backupPath index:(NSInteger)index count:(NSInteger)count {
    return static_cast<NSInteger>(aurea::package::append_backup_project(to_std(backupPath), to_std(packagePath),
        static_cast<aurea::u32>(index), static_cast<aurea::u32>(count)).code());
}
+ (NSArray<NSString*>*)restoreProjectBackup:(NSString*)backupPath projects:(NSString*)projectsDir media:(NSString*)mediaRoot batch:(NSString*)batch {
    aurea::package::BackupRestoreResult result;
    const auto status = aurea::package::restore_backup(to_std(backupPath), to_std(projectsDir), to_std(mediaRoot), to_std(batch), result);
    auto* out = [@[[NSString stringWithFormat:@"%d", static_cast<int>(status.code())],
                   [NSString stringWithFormat:@"%u", result.projects]] mutableCopy];
    for (const auto& plugin : result.plugins) { [out addObject:to_ns(plugin.id)]; [out addObject:to_ns(plugin.directory)]; }
    return out;
}
- (NSArray<NSDictionary<NSString*, id>*>*)parseSRT:(NSString*)srt {
    NSMutableArray* out = [NSMutableArray array];
    for (const auto& word : aurea::text::parse_srt(to_std(srt))) {
        [out addObject:@{@"word": [NSString stringWithUTF8String:word.text.c_str()] ?: @"", @"start": @(word.start), @"end": @(word.end)}];
    }
    return out;
}
- (BOOL)isFillerWord:(NSString*)word { return aurea::text::is_filler_word(to_std(word)); }
- (NSString*)createCaptions:(long long)layerId words:(NSArray<NSDictionary<NSString*, id>*>*)words options:(NSDictionary<NSString*, NSNumber*>*)options {
    auto* e = self.engine; if (!e) return @"Motor indisponível";
    std::vector<aurea::text::CaptionWord> parsed;
    for (NSDictionary* item in words) {
        NSString* word = item[@"word"];
        const auto start = [item[@"start"] doubleValue], end = [item[@"end"] doubleValue];
        if (![word isKindOfClass:[NSString class]] || !std::isfinite(start) || !std::isfinite(end) || end <= start) continue;
        parsed.push_back({to_std(word), start, end});
    }
    aurea::text::CaptionOptions o;
    o.mode = [options[@"mode"] unsignedIntValue]; o.style = [options[@"style"] unsignedIntValue];
    o.maxWords = options[@"maxWords"] ? [options[@"maxWords"] unsignedIntValue] : 4;
    o.maxChars = options[@"maxChars"] ? [options[@"maxChars"] unsignedIntValue] : 18;
    o.maxLines = options[@"maxLines"] ? [options[@"maxLines"] unsignedIntValue] : 2;
    o.highlight = [options[@"highlight"] boolValue]; o.uppercase = [options[@"uppercase"] boolValue];
    o.breakOnPause = options[@"breakOnPause"] ? [options[@"breakOnPause"] boolValue] : true;
    o.pauseSec = options[@"pauseSec"] ? std::clamp([options[@"pauseSec"] floatValue], 0.05f, 5.f) : 0.6f;
    o.highlightColor = {options[@"highlightR"] ? [options[@"highlightR"] floatValue] : 1.f,
                        options[@"highlightG"] ? [options[@"highlightG"] floatValue] : 0.83f,
                        options[@"highlightB"] ? [options[@"highlightB"] floatValue] : 0.f, 1.f};
    o.posY = options[@"posY"] ? [options[@"posY"] floatValue] : 0.78f;
    o.sizeFrac = options[@"sizeFrac"] ? [options[@"sizeFrac"] floatValue] : 0.065f;
    if ([options[@"removeFillers"] boolValue]) parsed = aurea::text::remove_filler_words(parsed);
    return e->create_captions(layerId, parsed, o).ok() ? @"" : @"Não foi possível gerar legendas. Confira os tempos e o áudio da camada.";
}
- (NSArray<NSDictionary<NSString*, id>*>*)transcribeLocal:(long long)layerId model:(NSString*)model language:(NSString*)language translateEnglish:(BOOL)translateEnglish error:(NSError**)error {
    auto* e = self.engine; if (!e) return nil;
    auto result = e->transcribe_local(layerId, to_std(model), to_std(language), translateEnglish);
    if (!result) {
        if (error) *error = [NSError errorWithDomain:@"AureaWhisper" code:(NSInteger)result.code() userInfo:@{NSLocalizedDescriptionKey: to_ns(std::string(result.status().detail()))}];
        return nil;
    }
    NSMutableArray* output = [NSMutableArray array];
    for (const auto& word : *result) [output addObject:@{@"word":to_ns(word.text), @"start":@(word.start), @"end":@(word.end)}];
    return output;
}
- (NSArray<NSDictionary<NSString*, id>*>*)transcribeLyrics:(long long)layerId model:(NSString*)model language:(NSString*)language hint:(NSString*)hint error:(NSError**)error {
    auto* e = self.engine; if (!e) return nil;
    auto result = e->transcribe_local(layerId, to_std(model), to_std(language), false, true, to_std(hint));
    if (!result) {
        if (error) *error = [NSError errorWithDomain:@"AureaWhisper" code:(NSInteger)result.code() userInfo:@{NSLocalizedDescriptionKey: to_ns(std::string(result.status().detail()))}];
        return nil;
    }
    NSMutableArray* output = [NSMutableArray array];
    for (const auto& word : *result) [output addObject:@{@"word":to_ns(word.text), @"start":@(word.start), @"end":@(word.end)}];
    return output;
}
// 0.4.1: o áudio da camada em trechos WAV para as legendas na nuvem.
- (NSString*)exportSpeechChunks:(long long)layerId dir:(NSString*)dir error:(NSError**)error {
    auto* e = self.engine; if (!e) return nil;
    auto result = e->export_speech_chunks(static_cast<aurea::u64>(layerId), to_std(dir));
    if (!result) {
        if (error) *error = [NSError errorWithDomain:@"AureaWhisper" code:(NSInteger)result.code() userInfo:@{NSLocalizedDescriptionKey: to_ns(std::string(result.status().detail()))}];
        return nil;
    }
    return to_ns(*result);
}
- (int)captionProgress:(BOOL)cancel { auto* e = self.engine; if (!e) return 0; if (cancel) e->captionCancelled.store(true); return e->captionProgress.load(); }
- (NSString*)autoEdit:(long long)layer request:(NSString*)request {
    auto* e = self.engine;
    return e ? to_ns(e->auto_edit(static_cast<aurea::u64>(layer), to_std(request))) : @"{\"ok\":false,\"error\":\"engine\"}";
}
- (int)autoEditProgress:(BOOL)cancel { auto* e = self.engine; if (!e) return 0; if (cancel) e->autoEditCancelled.store(true); return e->autoEditProgress.load(); }
- (NSString*)lyricEdit:(long long)layer request:(NSString*)request {
    auto* e = self.engine;
    return e ? to_ns(e->lyric_edit(static_cast<aurea::u64>(layer), to_std(request))) : @"{\"ok\":false,\"error\":\"engine\"}";
}
- (NSString*)mockup:(NSString*)request {
    auto* e = self.engine;
    return e ? to_ns(e->mockup_command(to_std(request))) : @"{\"ok\":false,\"error\":\"engine\"}";
}
- (NSString*)areaDeepLight:(long long)layer request:(NSString*)request {
    auto* e = self.engine;
    return e ? to_ns(e->area_deep_light(static_cast<aurea::u64>(layer), to_std(request))) : @"{\"ok\":false,\"error\":\"engine\"}";
}
- (int)areaDeepLightProgress:(BOOL)cancel {
    auto* e = self.engine;
    return e ? e->area_deep_light_progress(cancel) : -1;
}
- (NSString*)depthScene:(long long)layer request:(NSString*)request {
    auto* e = self.engine;
    return e ? to_ns(e->depth_scene(static_cast<aurea::u64>(layer), to_std(request))) : @"{\"ok\":false,\"error\":\"engine\"}";
}
- (NSString*)captionTracks { auto* e = self.engine; return e ? to_ns(e->caption_tracks()) : @"[]"; }
- (NSString*)saveCaptionBundle:(long long)layer name:(NSString*)name { auto* e = self.engine; return e ? to_ns(e->save_caption_bundle(layer,to_std(name))) : @""; }
- (BOOL)applyCaptionBundle:(long long)layer data:(NSString*)data { auto* e = self.engine; return e && e->apply_caption_bundle(layer,to_std(data)); }
- (BOOL)editCaptionTrack:(long long)layer command:(NSString*)command { auto* e = self.engine; return e && e->edit_caption_track(layer, to_std(command)); }
- (long long)captionWordFrame:(long long)layer seconds:(double)seconds { auto* e = self.engine; return e ? e->caption_word_frame(layer, seconds) : -1; }
- (NSString*)captionExport:(long long)layer vtt:(BOOL)vtt { auto* e = self.engine; return e ? to_ns(e->caption_export(static_cast<aurea::u64>(layer), vtt)) : @""; }
// 0.4.6: opções da legenda em JSON (presets::caption_options_json), com a aparência própria.
- (NSString*)createCaptions:(long long)layerId words:(NSArray<NSDictionary<NSString*, id>*>*)words optionsJSON:(NSString*)json {
    auto* e = self.engine; if (!e) return @"Motor indisponível";
    aurea::text::CaptionOptions o;
    bool removeFillers = true;
    if (!aurea::presets::parse_caption_options(to_std(json), o, removeFillers)) return @"Opções de legenda inválidas.";
    std::vector<aurea::text::CaptionWord> parsed;
    for (NSDictionary* item in words) {
        NSString* word = item[@"word"];
        const auto start = [item[@"start"] doubleValue], end = [item[@"end"] doubleValue];
        if (![word isKindOfClass:[NSString class]] || !std::isfinite(start) || !std::isfinite(end) || end <= start) continue;
        parsed.push_back({to_std(word), start, end});
    }
    if (removeFillers) parsed = aurea::text::remove_filler_words(parsed);
    return e->create_captions(layerId, parsed, o).ok() ? @"" : @"Não foi possível gerar legendas. Confira os tempos e o áudio da camada.";
}
- (NSString*)captionOptions:(long long)layer { auto* e = self.engine; return e ? to_ns(e->caption_options(layer)) : @""; }
- (BOOL)setCaptionOptions:(long long)layer json:(NSString*)json {
    auto* e = self.engine; if (!e) return NO;
    aurea::text::CaptionOptions o; bool removeFillers = true;
    return aurea::presets::parse_caption_options(to_std(json), o, removeFillers) && e->set_caption_options(layer, o);
}
- (NSString*)captionTemplates { return to_ns(aurea::presets::caption_templates_json()); }
- (NSString*)captionOptions:(NSString*)json withTemplate:(NSString*)templateId {
    return to_ns(aurea::presets::caption_with_template(to_std(json), to_std(templateId)));
}
- (NSString*)captionPreview:(NSString*)json {
    aurea::text::CaptionOptions o; bool removeFillers = true;
    return aurea::presets::parse_caption_options(to_std(json), o, removeFillers) ? to_ns(aurea::presets::caption_preview_json(o)) : @"";
}
- (uint32_t)captionCount:(long long)layerId { auto* e = self.engine; return e ? e->caption_count(layerId) : 0; }
- (void)removeCaptions:(long long)layerId { if (auto* e = self.engine) (void)e->remove_captions(layerId); }
- (NSArray<NSNumber*>*)trackCurve:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param from:(int32_t)from to:(int32_t)to {
    auto* e = self.engine; float v[160]{};
    const auto n = e ? e->query_track_curve(layerId, property, effect, param, from, to, v, 160) : 0;
    return floats_to_array(v, n);
}
- (NSArray<NSNumber*>*)trackEasing:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param time:(int32_t)time {
    // [x1, y1, x2, y2, força 1..3]
    auto* e = self.engine; float v[5]{}; aurea::u8 power = 1;
    if (!e || !e->query_keyframe_easing(layerId, property, effect, param, time, v, &power)) return @[];
    v[4] = static_cast<float>(power);
    return floats_to_array(v, 5);
}
- (NSArray<NSNumber*>*)trackFreeEase:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param time:(int32_t)time {
    auto* e = self.engine;
    if (!e) return @[];
    std::vector<float> v(aurea::kFreeEaseMaxPoints * aurea::kFreeEaseFloats);
    const auto n = e->query_keyframe_free_ease(layerId, property, effect, param, time, v.data(), aurea::kFreeEaseMaxPoints);
    if (n < 2) return @[];
    return floats_to_array(v.data(), n * aurea::kFreeEaseFloats);
}
- (BOOL)setTrackFreeEase:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param time:(int32_t)time points:(NSArray<NSNumber*>*)points linkAxes:(BOOL)linkAxes {
    auto* e = self.engine;
    const NSUInteger count = points.count / aurea::kFreeEaseFloats;
    if (!e || count < 2 || count > aurea::kFreeEaseMaxPoints) return NO;
    // A fila primeiro: o "abrir gesto" enviado antes tem de valer para esta edição.
    [self flush];
    std::vector<float> v(count * aurea::kFreeEaseFloats);
    for (NSUInteger i = 0; i < v.size(); ++i) v[i] = points[i].floatValue;
    return e->set_keyframe_free_ease(layerId, property, effect, param, time, v.data(), static_cast<aurea::u32>(count), linkAxes) ? YES : NO;
}
- (void)editTrackKey:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param time:(int32_t)time action:(uint32_t)action value:(float)value targetTime:(int32_t)targetTime interpolation:(uint32_t)interpolation handles:(NSArray<NSNumber*>*)handles {
    if (property >= static_cast<u32>(aurea::TrackProperty::_Count) || action > 4) return;
    aurea::TrackRef track{}; track.layer = layer_of(layerId); track.property = static_cast<aurea::TrackProperty>(property);
    track.effectIndex = effect; track.effectParamIndex = param;
    // Tudo pela fila de comandos: a ordem com seek/edições anteriores é a do envio.
    const auto type = action == 0 ? CommandType::KeyframeSetValue : action == 1 ? CommandType::KeyframeDelete
        : action == 2 ? CommandType::KeyframeMove : action == 4 ? CommandType::KeyframeInsert : CommandType::KeyframeSetInterpolation;
    if (auto c = _batch.add(type)) {
        if (action < 2 || action == 4) { c->keyframe.track = track; c->keyframe.time = aurea::FrameIndex{time}; c->keyframe.value = value; }
        else if (action == 2) { c->keyframe_move.track = track; c->keyframe_move.fromTime = aurea::FrameIndex{time}; c->keyframe_move.toTime = aurea::FrameIndex{targetTime}; }
        else {
            c->keyframe_interp.track = track; c->keyframe_interp.time = aurea::FrameIndex{time};
            c->keyframe_interp.interp = static_cast<aurea::Interpolation>(interpolation);
            if (handles.count >= 4) { c->keyframe_interp.bx1 = handles[0].floatValue; c->keyframe_interp.by1 = handles[1].floatValue; c->keyframe_interp.bx2 = handles[2].floatValue; c->keyframe_interp.by2 = handles[3].floatValue; }
            // Quinto número = força da bézier (1..3); sem ele a força do keyframe fica.
            if (handles.count >= 5) c->keyframe_interp.power = static_cast<aurea::u8>(std::clamp(handles[4].intValue, 0, 3));
            // Sexto = 1: a curva é da PROPRIEDADE; o motor leva a mesma curva aos
            // eixos irmãos (X/Y/Z) com keyframe no mesmo instante (`linked_axis_refs`).
            if (handles.count >= 6) c->keyframe_interp.linkAxes = handles[5].intValue != 0 ? 1 : 0;
        }
    }
    [self flush];
}
- (NSDictionary<NSString*, id>*)expression:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param {
    auto* e = self.engine; aurea::Engine::ExpressionInfo info;
    if (!e || !e->query_expression(layerId, property, effect, param, info)) return @{};
    return @{@"exists": @(info.exists), @"enabled": @(info.enabled), @"source": to_ns(info.source), @"error": to_ns(info.error.message), @"line": @(info.error.line), @"column": @(info.error.column), @"value": @(info.value),
             @"text": to_ns(info.text)};   // v70: texto-fonte
}
- (NSString*)setExpression:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param source:(NSString*)source {
    auto* e = self.engine; if (!e) return @"Motor indisponível";
    aurea::expr::Diagnostic d; const auto result = e->set_expression(layerId, property, effect, param, source.UTF8String, &d);
    return d.ok ? (result.ok() ? @"" : to_ns(std::string(result.message()))) : [NSString stringWithFormat:@"%u:%u — %@", d.line, d.column, to_ns(d.message)];
}
- (void)enableExpression:(long long)layerId property:(uint32_t)property effect:(uint32_t)effect param:(uint32_t)param enabled:(BOOL)enabled {
    if (auto* e = self.engine) (void)e->set_expression_enabled(layerId, property, effect, param, enabled);
}
- (NSDictionary<NSString*, id>*)setExpressions:(long long)layerId tracks:(NSArray<NSNumber*>*)tracks source:(NSString*)source {
    auto* e = self.engine;
    if (!e || tracks.count == 0 || tracks.count > 48 || tracks.count % 3) return @{@"accepted": @NO, @"ok": @NO, @"message": @"Trilha inválida", @"line": @0, @"column": @0};
    std::vector<aurea::u32> keys; keys.reserve(tracks.count);
    for (NSNumber* n in tracks) keys.push_back(n.unsignedIntValue);
    aurea::expr::Diagnostic diagnostic;
    const auto result = e->set_expressions(layerId, keys.data(), static_cast<aurea::u32>(keys.size() / 3), source.UTF8String, &diagnostic);
    return @{@"accepted": @(result.ok()), @"ok": @(result.ok() && diagnostic.ok), @"message": result.ok() ? to_ns(diagnostic.message) : to_ns(std::string(result.message())), @"line": @(diagnostic.line), @"column": @(diagnostic.column)};
}
- (BOOL)enableExpressions:(long long)layerId tracks:(NSArray<NSNumber*>*)tracks enabled:(BOOL)enabled {
    auto* e = self.engine;
    if (!e || tracks.count == 0 || tracks.count > 48 || tracks.count % 3) return NO;
    std::vector<aurea::u32> keys; keys.reserve(tracks.count);
    for (NSNumber* n in tracks) keys.push_back(n.unsignedIntValue);
    return e->set_expressions_enabled(layerId, keys.data(), static_cast<aurea::u32>(keys.size() / 3), enabled);
}
- (NSDictionary<NSString*, id>*)checkExpressionSyntax:(NSString*)source {
    const auto diagnostic = aurea::expr::check_syntax(to_std(source));
    return @{@"accepted": @YES, @"ok": @(diagnostic.ok), @"message": to_ns(diagnostic.message), @"line": @(diagnostic.line), @"column": @(diagnostic.column)};
}
- (double)timeRemapCurrentSource:(int64_t)layerId {
    auto* e = self.engine;
    return e ? e->query_time_remap_current_source(static_cast<u64>(layerId)) : std::nan("");
}

- (NSArray<NSNumber*>*)timeRemap:(long long)layerId {
    auto* e = self.engine; if (!e) return @[];
    float header[5]{}; if (e->query_time_remap(layerId, header, 5) < 5) return @[];
    const auto capacity = 5 + std::min<u32>(static_cast<u32>(header[0]), 100000) * 7;
    std::vector<float> v(capacity); const auto n = e->query_time_remap(layerId, v.data(), capacity);
    return floats_to_array(v.data(), n);
}
- (BOOL)setTimeRemapValue:(long long)layerId time:(int64_t)time value:(float)value {
    auto* e = self.engine;
    return e && e->set_time_remap_value(layerId, time, value);
}
- (int32_t)editTimeRemap:(long long)layerId index:(int32_t)index time:(int64_t)time value:(float)value interpolation:(int32_t)interpolation {
    auto* e = self.engine; return e ? e->edit_time_remap_key(layerId, index, time, value, interpolation) : -1;
}
- (void)removeTimeRemap:(long long)layerId index:(uint32_t)index { if (auto* e = self.engine) (void)e->remove_time_remap_key(layerId, index); }
- (NSArray<NSNumber*>*)speedCurve:(long long)layerId samples:(uint32_t)samples {
    auto* e = self.engine; if (!e) return @[];
    const u32 n = std::min<u32>(samples, 1024);
    std::vector<float> v(8 + n + 3 * 512);
    const auto w = e->query_speed_curve(layerId, n, v.data(), static_cast<u32>(v.size()));
    return floats_to_array(v.data(), w);
}
- (BOOL)applySpeedCurve:(uint32_t)preset forLayer:(long long)layerId {
    auto* e = self.engine; return e && e->apply_speed_curve(static_cast<aurea::u64>(layerId), preset);
}
- (int32_t)editSpeedKey:(long long)layerId index:(int32_t)index time:(int64_t)time speed:(float)speed interpolation:(int32_t)interpolation {
    auto* e = self.engine; return e ? e->edit_speed_key(layerId, index, time, speed, interpolation) : -1;
}
- (NSArray<NSNumber*>*)modelBones:(long long)layerId {
    auto* e = self.engine; if (!e) return @[];
    const auto need = e->query_model_bones(static_cast<aurea::u64>(layerId), nullptr, 0);
    if (!need) return @[];
    std::vector<float> v(need);
    const auto w = e->query_model_bones(static_cast<aurea::u64>(layerId), v.data(), need);
    return floats_to_array(v.data(), w);
}
- (BOOL)dragBone:(long long)layerId node:(int32_t)node dx:(float)dx dy:(float)dy twist:(float)twist continuing:(BOOL)continuing {
    auto* e = self.engine;
    return e && node >= 0 && e->drag_bone(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(node), dx, dy, twist, continuing);
}
- (int32_t)toggleBoneKey:(long long)layerId node:(int32_t)node {
    auto* e = self.engine; return e ? e->toggle_bone_key(static_cast<aurea::u64>(layerId), node) : -1;
}
- (BOOL)resetBonePose:(long long)layerId node:(int32_t)node {
    auto* e = self.engine; return e && e->reset_bone_pose(static_cast<aurea::u64>(layerId), node);
}
// ---- Esqueleto 3D (0.4.5) — EngineRigSkeleton.cpp -------------------------------------
- (NSArray<NSNumber*>*)boneGizmo:(long long)layerId node:(int32_t)node radius:(float)radius {
    auto* e = self.engine; if (!e) return @[];
    float v[aurea::Engine::kBoneGizmoFloats];
    const auto w = e->query_bone_gizmo(static_cast<aurea::u64>(layerId), node, radius, v, aurea::Engine::kBoneGizmoFloats);
    return w == aurea::Engine::kBoneGizmoFloats ? floats_to_array(v, w) : @[];
}
- (BOOL)dragBoneRing:(long long)layerId node:(int32_t)node axis:(int32_t)axis x0:(float)x0 y0:(float)y0 x1:(float)x1 y1:(float)y1 radius:(float)radius continuing:(BOOL)continuing {
    auto* e = self.engine;
    return e && node >= 0 && axis >= 0
        && e->drag_bone_ring(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(node), static_cast<aurea::u32>(axis), x0, y0, x1, y1, radius, continuing);
}
- (BOOL)setBoneRotations:(long long)layerId values:(NSArray<NSNumber*>*)values continuing:(BOOL)continuing {
    auto* e = self.engine;
    if (!e || values.count < 4) return NO;
    std::vector<float> v(values.count);
    for (NSUInteger i = 0; i < values.count; ++i) v[i] = values[i].floatValue;
    return e->set_bone_rotations(static_cast<aurea::u64>(layerId), v.data(), static_cast<aurea::u32>(v.size() / 4), continuing);
}
- (int32_t)boneMirrorPartner:(long long)layerId node:(int32_t)node {
    auto* e = self.engine; return e ? e->bone_mirror_partner(static_cast<aurea::u64>(layerId), node) : -1;
}
- (BOOL)mirrorBonePose:(long long)layerId node:(int32_t)node {
    auto* e = self.engine; return e && e->mirror_bone_pose(static_cast<aurea::u64>(layerId), node);
}
- (BOOL)dragBoneIk:(long long)layerId node:(int32_t)node dx:(float)dx dy:(float)dy continuing:(BOOL)continuing {
    auto* e = self.engine;
    return e && node >= 0 && e->drag_bone_ik(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(node), dx, dy, continuing);
}
// ---- AutoRig 3D (0.3.6 BETA) --------------------------------------------------------
- (int32_t)humanoidStatus:(long long)layerId {
    auto* e = self.engine; return e ? e->humanoid_status(static_cast<aurea::u64>(layerId)) : -1;
}
- (BOOL)autoRigStart:(long long)layerId {
    auto* e = self.engine; return e && e->autorig_start(static_cast<aurea::u64>(layerId));
}
- (NSArray<NSNumber*>*)autoRigProgress {
    auto* e = self.engine; if (!e) return @[@0, @0, @0];
    const auto p = e->autorig_progress();
    return @[@(p.state), @(p.progress), @(p.error)];
}
- (void)autoRigCancel {
    if (auto* e = self.engine) e->autorig_cancel();
}
- (NSArray<NSNumber*>*)humanoidJoints:(long long)layerId {
    auto* e = self.engine; if (!e) return @[];
    const auto need = e->query_humanoid_joints(static_cast<aurea::u64>(layerId), nullptr, 0);
    if (!need) return @[];
    std::vector<float> v(need);
    const auto w = e->query_humanoid_joints(static_cast<aurea::u64>(layerId), v.data(), need);
    return floats_to_array(v.data(), w);
}
- (BOOL)humanoidMoveJoint:(long long)layerId bone:(int32_t)bone x:(float)x y:(float)y {
    auto* e = self.engine;
    return e && bone >= 0 && e->humanoid_move_joint(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(bone), x, y);
}
- (BOOL)humanoidAssignBone:(long long)layerId bone:(int32_t)bone node:(int32_t)node {
    auto* e = self.engine;
    return e && bone >= 0 && e->humanoid_assign_bone(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(bone), node);
}
- (NSString*)modelNodeName:(long long)layerId node:(int32_t)node {
    auto* e = self.engine; if (!e) return @"";
    const std::string s = e->model_node_name(static_cast<aurea::u64>(layerId), node);
    return [NSString stringWithUTF8String:s.c_str()] ?: @"";
}
- (NSArray<NSNumber*>*)modelAttachBones:(long long)modelId {
    auto* e = self.engine; if (!e) return @[];
    const std::vector<aurea::i32> bones = e->model_attach_bones(static_cast<aurea::u64>(modelId));
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:bones.size()];
    for (aurea::i32 b : bones) [out addObject:@(b)];
    return out;
}
- (BOOL)setLayerParentBone:(long long)layerId model:(long long)modelId node:(int32_t)node {
    auto* e = self.engine;
    return e && e->set_layer_parent_bone(static_cast<aurea::u64>(layerId), static_cast<aurea::u64>(modelId), node).ok();
}
- (int32_t)layerParentBone:(long long)layerId {
    auto* e = self.engine;
    return e ? e->layer_parent_bone(static_cast<aurea::u64>(layerId)) : -1;
}
- (BOOL)dragBoneTranslate:(long long)layerId node:(int32_t)node dx:(float)dx dy:(float)dy continuing:(BOOL)continuing {
    auto* e = self.engine;
    return e && node >= 0 && e->drag_bone_translate(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(node), dx, dy, continuing);
}
- (BOOL)humanoidSetIk:(long long)layerId limb:(int32_t)limb on:(BOOL)on {
    auto* e = self.engine;
    return e && limb >= 0 && e->humanoid_set_ik(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(limb), on);
}
- (NSArray<NSNumber*>*)humanoidIk:(long long)layerId {
    auto* e = self.engine; if (!e) return @[];
    const auto need = e->query_humanoid_ik(static_cast<aurea::u64>(layerId), nullptr, 0);
    if (!need) return @[];
    std::vector<float> v(need);
    const auto w = e->query_humanoid_ik(static_cast<aurea::u64>(layerId), v.data(), need);
    return floats_to_array(v.data(), w);
}
- (BOOL)dragHumanoidIk:(long long)layerId limb:(int32_t)limb pole:(BOOL)pole dx:(float)dx dy:(float)dy continuing:(BOOL)continuing {
    auto* e = self.engine;
    return e && limb >= 0 && e->drag_humanoid_ik(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(limb), pole, dx, dy, continuing);
}
- (int32_t)toggleHumanoidIkKey:(long long)layerId limb:(int32_t)limb {
    auto* e = self.engine;
    return e && limb >= 0 ? e->toggle_humanoid_ik_key(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(limb)) : -1;
}
// ---- Motion Capture (0.3.6 BETA) ----------------------------------------------------
- (int32_t)mocapBegin:(long long)layerId {
    auto* e = self.engine; return e ? e->mocap_begin(static_cast<aurea::u64>(layerId)) : -1;
}
- (BOOL)mocapPushFrames:(NSData*)data frames:(int32_t)frames aspect:(float)aspect {
    auto* e = self.engine;
    if (!e || !data || frames <= 0) return NO;
    const NSUInteger fit = data.length / (sizeof(float) * aurea::rig::kMocapFrameFloats);
    const auto count = static_cast<aurea::u32>(std::min<NSUInteger>(fit, static_cast<NSUInteger>(frames)));
    return count > 0 && e->mocap_push_frames(static_cast<const float*>(data.bytes), count, aspect);
}
- (BOOL)mocapAnalyze:(NSArray<NSNumber*>*)params {
    auto* e = self.engine;
    if (!e) return NO;
    float p[aurea::Engine::kMocapParams]{1.0f, 0.5f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f};
    for (NSUInteger i = 0; i < params.count && i < aurea::Engine::kMocapParams; ++i) p[i] = params[i].floatValue;
    return e->mocap_analyze(p, aurea::Engine::kMocapParams);
}
- (void)mocapCancel { if (auto* e = self.engine) e->mocap_cancel(); }
- (float)mocapProgress { auto* e = self.engine; return e ? e->mocap_progress() : 0.0f; }
- (NSArray<NSNumber*>*)mocapReport {
    float v[aurea::Engine::kMocapReportFloats]{};
    if (auto* e = self.engine) (void)e->mocap_report(v, aurea::Engine::kMocapReportFloats);
    return floats_to_array(v, aurea::Engine::kMocapReportFloats);
}
- (BOOL)mocapPreview:(BOOL)on { auto* e = self.engine; return e && e->mocap_preview(on); }
- (int32_t)mocapApply { auto* e = self.engine; return e ? e->mocap_apply() : -1; }
- (void)mocapEnd { if (auto* e = self.engine) e->mocap_end(); }
- (uint32_t)modelCameraCount:(long long)layerId {
    auto* e = self.engine; return e ? e->model_camera_count(static_cast<aurea::u64>(layerId)) : 0;
}
- (uint32_t)addModelCameras:(long long)layerId {
    auto* e = self.engine; return e ? e->add_model_cameras(static_cast<aurea::u64>(layerId)) : 0;
}
- (BOOL)removeSpeedKey:(long long)layerId index:(uint32_t)index {
    auto* e = self.engine; return e && e->remove_speed_key(layerId, index);
}
- (long long)addVector:(uint32_t)preset {
    auto* e = self.engine; if (!e) return -1; const auto r = e->add_vector_layer(preset); return r.ok() ? static_cast<long long>(*r) : -1;
}
- (NSArray<NSNumber*>*)reportedLayerRoute:(long long)comp layer:(long long)layer {
    auto* e = self.engine;
    if (!e) return @[];
    NSMutableArray* ids = [NSMutableArray array];
    for (u64 id : e->route_to_layer(comp, layer)) [ids addObject:@(static_cast<long long>(id))];
    return ids;
}
- (NSArray<NSDictionary<NSString*, id>*>*)exportSourceIssues {
    auto* e = self.engine;
    if (!e) return @[];
    NSMutableArray* rows = [NSMutableArray array];
    for (const auto& issue : e->export_source_issues()) {
        [rows addObject:@{@"composition": @(static_cast<long long>(issue.composition)), @"layer": @(static_cast<long long>(issue.layer)),
            @"name": to_ns(issue.name), @"missing": @(issue.missing)}];
    }
    return rows;
}
- (NSArray<NSDictionary<NSString*, id>*>*)precompControls:(long long)group {
    auto* e = self.engine;
    if (!e) return @[];
    NSMutableArray* rows = [NSMutableArray array];
    for (const auto& row : e->precomp_controls(group)) {
        const auto& v = row.value;
        [rows addObject:@{@"target": @(static_cast<long long>(v.target.pack())), @"kind": @(static_cast<u32>(v.kind)),
            @"name": to_ns(row.name), @"text": to_ns(v.text), @"rgba": @[@(v.rgba.x), @(v.rgba.y), @(v.rgba.z), @(v.rgba.w)],
            @"exposed": @(row.exposed), @"overridden": @(row.overridden), @"available": @(row.available)}];
    }
    return rows;
}
- (BOOL)editPrecompControl:(long long)group target:(long long)target kind:(uint32_t)kind operation:(uint32_t)operation
    text:(NSString*)text rgba:(NSArray<NSNumber*>*)rgba {
    auto* e = self.engine;
    return e && rgba.count == 4 && e->edit_precomp_control(group, target, kind, operation, to_std(text),
        aurea::Vec4{rgba[0].floatValue, rgba[1].floatValue, rgba[2].floatValue, rgba[3].floatValue});
}
- (NSDictionary<NSString*, id>*)vectorTree:(long long)layerId {
    auto* e = self.engine;
    std::vector<float> rows;
    std::string names;
    if (!e || !e->vector_tree(layerId, rows, names)) return @{};
    return @{@"rows": floats_to_array(rows.data(), static_cast<u32>(rows.size())), @"names": to_ns(names)};
}
- (BOOL)moveVectorTreeItem:(long long)layerId group:(NSArray<NSNumber*>*)path from:(uint32_t)from to:(uint32_t)to {
    auto* e = self.engine;
    if (!e || path.count == 0 || path.count > 32) return NO;
    std::vector<u32> group;
    for (NSNumber* item in path) group.push_back(item.unsignedIntValue);
    return e->vector_tree_edit(layerId, group.data(), static_cast<u32>(group.size()),
                               aurea::Engine::kVectorTreeMove, from, to, 1, nullptr, 0, nullptr, false);
}
- (NSArray<NSDictionary<NSString*, id>*>*)vectorGroups:(long long)layerId {
    auto* e = self.engine; std::vector<float> data; std::string names; aurea::VectorData doc;
    if (!e || !e->vector_document(layerId, data, names) || !aurea::vector::decode_document(data.data(), data.size(), names, doc)) return @[];
    NSMutableArray* groups = [NSMutableArray array];
    auto paint = [](const aurea::VectorPaint& p) -> NSDictionary* {
        NSMutableArray* stops = [NSMutableArray array];
        for (const auto& s : p.stops) [stops addObject:@[@(s.pos), @(s.color.x), @(s.color.y), @(s.color.z), @(s.color.w)]];
        return @{@"type": @(p.type), @"color": @[@(p.color.x), @(p.color.y), @(p.color.z), @(p.color.w)], @"points": @[@(p.start.x), @(p.start.y), @(p.end.x), @(p.end.y)], @"stops": stops};
    };
    for (u32 index = 0; index < doc.groups.size(); ++index) {
        const auto& g = doc.groups[index];
        float params[aurea::Engine::kVectorParamFloats]{};
        (void)e->query_vector_params(layerId, index, params, aurea::Engine::kVectorParamFloats);
        NSMutableArray* paths = [NSMutableArray array];
        NSMutableArray* pathKeyCounts = [NSMutableArray array];
        for (const auto& p : g.paths) [pathKeyCounts addObject:@(p.keys.size())];
        // Omega conteúdo (área 06): contorno FURO (menu de contornos do Editar pontos).
        NSMutableArray* pathExclude = [NSMutableArray array];
        for (const auto& p : g.paths) [pathExclude addObject:@(p.exclude)];
        for (const auto& p : g.paths) [paths addObject:@[@(static_cast<u32>(p.kind)), @(p.reversed), @(p.center.x), @(p.center.y), @(p.size.x), @(p.size.y), @(p.roundness), @(p.points), @(p.outerRadius), @(p.innerRadius), @(p.outerRoundness), @(p.innerRoundness), @(p.rotation)]];
        // Operadores de caminho no cabeçote (Engine::query_vector_modifiers).
        NSMutableArray* modifiers = [NSMutableArray array];
        {
            constexpr u32 k = aurea::Engine::kVectorModifierFloats;
            std::vector<float> rows(std::max<usize>(1, g.modifiers.size()) * k);
            const u32 n = e->query_vector_modifiers(layerId, index, rows.data(), static_cast<u32>(rows.size()));
            for (u32 m = 0; m < n; ++m) [modifiers addObject:floats_to_array(rows.data() + m * k, k)];
        }
        [groups addObject:@{@"id": @(index), @"name": to_ns(g.name), @"visible": @(g.visible), @"merge": @(g.merge), @"params": floats_to_array(params, aurea::Engine::kVectorParamFloats), @"pathKeyCounts": pathKeyCounts, @"pathExclude": pathExclude,
            @"fillEnabled": @(g.fill.enabled), @"fillRule": @(g.fill.rule), @"fill": paint(g.fill.paint),
            @"strokeEnabled": @(g.stroke.enabled), @"stroke": paint(g.stroke.paint), @"cap": @(g.stroke.cap), @"join": @(g.stroke.join), @"miter": @(g.stroke.miterLimit), @"taperStart": @(g.stroke.taperStart), @"taperEnd": @(g.stroke.taperEnd), @"taperEase": @(g.stroke.taperEase), @"dashes": floats_to_array(g.stroke.dashes.data(), static_cast<u32>(g.stroke.dashes.size())),
            @"trimEnabled": @(g.trim.enabled), @"trimMode": @(g.trim.mode), @"repeatEnabled": @(g.repeater.enabled), @"repeatAbove": @(g.repeater.above), @"repeatAnchor": @[@(g.repeater.anchor.x), @(g.repeater.anchor.y)], @"repeatScaleLinked": @(g.repeater.scaleLinked != 0), @"modifiers": modifiers, @"anchor": @[@(g.anchor.x), @(g.anchor.y)], @"paths": paths}];
    }
    return groups;
}
- (BOOL)editVectorGroup:(long long)layerId group:(uint32_t)group field:(uint32_t)field values:(NSArray<NSNumber*>*)values {
    auto* e = self.engine; std::vector<float> data; std::string names; aurea::VectorData doc;
    if (!e || !e->vector_document(layerId, data, names) || !aurea::vector::decode_document(data.data(), data.size(), names, doc) || group >= doc.groups.size()) return NO;
    std::vector<float> v; for (NSNumber* n in values) { if (!std::isfinite(n.floatValue)) return NO; v.push_back(n.floatValue); }
    if (v.empty() && field != 16) return NO;
    auto& g = doc.groups[group];
    auto color = [&]() { return aurea::Vec4{v[0], v[1], v[2], v[3]}; };
    auto stops = [&](aurea::VectorPaint& p) { p.stops.clear(); for (usize n = 0; n + 4 < v.size(); n += 5) p.stops.push_back({v[n], {v[n+1], v[n+2], v[n+3], v[n+4]}}); };
    switch (field) {
        case 0: g.visible = v[0] > .5f; break;
        case 1: g.merge = static_cast<u8>(std::clamp(v[0], 0.f, 4.f)); break;
        case 2: g.fill.enabled = v[0] > .5f; break;
        case 3: g.fill.rule = v[0] > .5f; break;
        case 4: g.fill.paint.type = static_cast<u8>(std::clamp(v[0], 0.f, 2.f)); break;
        case 5: if (v.size() != 4) return NO; g.fill.paint.color = color(); break;
        case 6: if (v.size() != 4) return NO; g.fill.paint.start = {v[0],v[1]}; g.fill.paint.end = {v[2],v[3]}; break;
        case 7: if (v.size() % 5 || v.size() > 40) return NO; stops(g.fill.paint); break;
        case 8: g.stroke.enabled = v[0] > .5f; break;
        case 9: g.stroke.paint.type = static_cast<u8>(std::clamp(v[0], 0.f, 2.f)); break;
        case 10: if (v.size() != 4) return NO; g.stroke.paint.color = color(); break;
        case 11: if (v.size() != 4) return NO; g.stroke.paint.start = {v[0],v[1]}; g.stroke.paint.end = {v[2],v[3]}; break;
        case 12: if (v.size() % 5 || v.size() > 40) return NO; stops(g.stroke.paint); break;
        case 13: g.stroke.cap = static_cast<u8>(std::clamp(v[0], 0.f, 2.f)); break;
        case 14: g.stroke.join = static_cast<u8>(std::clamp(v[0], 0.f, 2.f)); break;
        case 15: g.stroke.miterLimit = std::max(1.f, v[0]); break;
        case 16: g.stroke.dashes = v; break;
        case 17: g.trim.enabled = v[0] > .5f; break;
        case 18: g.trim.mode = v[0] > .5f; break;
        case 19: g.repeater.enabled = v[0] > .5f; break;
        case 20: g.repeater.above = v[0] > .5f; break;
        case 21: if (v.size() != 2) return NO; g.repeater.anchor = {v[0],v[1]}; break;
        case 22: if (v.size() != 2) return NO; g.anchor = {v[0],v[1]}; break;
        case 23: {
            if (v.size() != 14 || v[0] < 0 || v[0] >= g.paths.size()) return NO;
            auto& p = g.paths[static_cast<u32>(v[0])]; p.reversed = v[2] > .5f;
            p.center = {v[3],v[4]}; p.size = {v[5],v[6]}; p.roundness = v[7]; p.points = v[8];
            p.outerRadius = v[9]; p.innerRadius = v[10]; p.outerRoundness = v[11]; p.innerRoundness = v[12]; p.rotation = v[13]; break;
        }
        // Afinar do contorno (%): início, fim, suavidade.
        case 24: g.stroke.taperStart = std::clamp(v[0], 0.f, 100.f); break;
        case 25: g.stroke.taperEnd = std::clamp(v[0], 0.f, 100.f); break;
        case 26: g.stroke.taperEase = std::clamp(v[0], 0.f, 100.f); break;
        // Repetidor: escala X/Y separadas (v6). [ligada, escala Y inicial ao separar]
        case 27:
            g.repeater.scaleLinked = v[0] > .5f ? 1 : 0;
            if (!g.repeater.scaleLinked && v.size() > 1) g.repeater.scaleY = v[1];
            break;
        default: return NO;
    }
    aurea::vector::encode_document(doc, data, names);
    return e->set_vector_document(layerId, data.data(), data.size(), names, false);
}
- (BOOL)renameVectorGroup:(long long)layerId group:(uint32_t)group name:(NSString*)name {
    auto* e = self.engine; std::vector<float> data; std::string names; aurea::VectorData doc;
    if (!e || !e->vector_document(layerId, data, names) || !aurea::vector::decode_document(data.data(), data.size(), names, doc) || group >= doc.groups.size()) return NO;
    doc.groups[group].name = to_std(name); aurea::vector::encode_document(doc, data, names);
    return e->set_vector_document(layerId, data.data(), data.size(), names, false);
}
- (int32_t)addVectorGroup:(long long)layerId kind:(uint32_t)kind { auto* e = self.engine; return e ? e->add_vector_group(layerId, kind) : -1; }
- (BOOL)removeVectorGroup:(long long)layerId group:(uint32_t)group { auto* e = self.engine; return e && e->remove_vector_group(layerId, group); }
- (int32_t)addVectorPath:(long long)layerId group:(uint32_t)group kind:(uint32_t)kind { auto* e = self.engine; return e ? e->add_vector_path(layerId, group, kind, nullptr, 0) : -1; }
- (BOOL)removeVectorPath:(long long)layerId group:(uint32_t)group path:(uint32_t)path { auto* e = self.engine; return e && e->remove_vector_path(layerId, group, path); }
- (NSArray<NSNumber*>*)vectorPath:(long long)layerId group:(uint32_t)group path:(uint32_t)path {
    auto* e = self.engine; std::vector<float> v; if (!e || !e->vector_path_at(layerId, group, path, v)) return @[]; return floats_to_array(v.data(), static_cast<u32>(v.size()));
}
// Pontos do vetor 3D no palco (EngineVector3D.cpp).
- (NSArray<NSNumber*>*)vectorPathStagePoints:(long long)layerId group:(uint32_t)group path:(uint32_t)path {
    auto* e = self.engine; std::vector<float> v; if (!e || !e->vector_path_stage_points(layerId, group, path, v)) return @[];
    return floats_to_array(v.data(), static_cast<u32>(v.size()));
}
- (NSArray<NSNumber*>*)vectorPathUnproject:(long long)layerId group:(uint32_t)group x:(float)x y:(float)y {
    auto* e = self.engine; aurea::Vec2 g; if (!e || !e->vector_path_unproject(layerId, group, x, y, g)) return @[];
    return @[@(g.x), @(g.y)];
}
- (int32_t)dragVectorPathOnStage:(long long)layerId group:(uint32_t)group path:(uint32_t)path kind:(uint32_t)kind
                          points:(NSArray<NSNumber*>*)points fromX:(float)fromX fromY:(float)fromY toX:(float)toX toY:(float)toY
                           locks:(uint32_t)locks continuing:(BOOL)continuing {
    auto* e = self.engine; if (!e || points.count == 0) return -1;
    std::vector<aurea::u32> idx; idx.reserve(points.count);
    for (NSNumber* n in points) idx.push_back(n.unsignedIntValue);
    return e->drag_vector_path_on_stage(static_cast<aurea::u64>(layerId), group, path, kind, idx.data(), static_cast<aurea::u32>(idx.size()),
                                        fromX, fromY, toX, toY, locks, continuing);
}
- (BOOL)setVectorPath:(long long)layerId group:(uint32_t)group path:(uint32_t)path values:(NSArray<NSNumber*>*)values continuing:(BOOL)continuing {
    auto* e = self.engine; std::vector<float> v; for (NSNumber* n in values) v.push_back(n.floatValue);
    return e && e->set_vector_path(layerId, group, path, v.data(), v.size(), continuing);
}
- (BOOL)keyVectorPath:(long long)layerId group:(uint32_t)group path:(uint32_t)path { auto* e = self.engine; return e && e->ensure_vector_path_key(layerId, group, path); }
- (BOOL)makeVectorPathEditable:(long long)layerId group:(uint32_t)group path:(uint32_t)path { auto* e = self.engine; return e && e->make_vector_path_editable(layerId, group, path); }
// Bugs 0.3.4 (bug 11): converter em contorno (EngineOmegaOutline.cpp).
- (BOOL)convertShapeToOutline:(long long)layerId { auto* e = self.engine; return e && e->convert_shape_to_outline(static_cast<aurea::u64>(layerId)); }
- (BOOL)toggleMaskPathPointsKey:(long long)layerId mask:(uint32_t)mask points:(NSArray<NSNumber*>*)points {
    auto* e = self.engine;
    if (!e || points.count == 0) return NO;
    std::vector<aurea::u32> indices;
    indices.reserve(points.count);
    for (NSNumber* n in points) indices.push_back(n.unsignedIntValue);
    return e->toggle_mask_path_points_key(layerId, mask, indices.data(), static_cast<aurea::u32>(indices.size()));
}
- (BOOL)toggleVectorPathPointsKey:(long long)layerId group:(uint32_t)group path:(uint32_t)path points:(NSArray<NSNumber*>*)points {
    auto* e = self.engine;
    if (!e || points.count == 0) return NO;
    std::vector<aurea::u32> indices;
    indices.reserve(points.count);
    for (NSNumber* n in points) indices.push_back(n.unsignedIntValue);
    return e->toggle_vector_path_points_key(layerId, group, path, indices.data(), static_cast<aurea::u32>(indices.size()));
}
- (BOOL)toggleVectorPathKey:(long long)layerId group:(uint32_t)group path:(uint32_t)path { auto* e = self.engine; return e && e->toggle_vector_path_key(layerId, group, path); }
- (BOOL)setVectorParam:(long long)layerId group:(uint32_t)group param:(uint32_t)param value:(float)value { auto* e = self.engine; return e && e->set_vector_param(layerId, group, param, value, false); }
- (BOOL)keyVectorParam:(long long)layerId group:(uint32_t)group param:(uint32_t)param { auto* e = self.engine; return e && e->ensure_vector_param_key(layerId, group, param); }
- (BOOL)toggleVectorParamKey:(long long)layerId group:(uint32_t)group param:(uint32_t)param { auto* e = self.engine; return e && e->toggle_vector_param_key(layerId, group, param); }
- (int32_t)addVectorModifier:(long long)layerId group:(uint32_t)group type:(uint32_t)type { auto* e = self.engine; return e ? e->add_vector_modifier(layerId, group, type) : -1; }
- (BOOL)removeVectorModifier:(long long)layerId group:(uint32_t)group index:(uint32_t)index { auto* e = self.engine; return e && e->remove_vector_modifier(layerId, group, index); }
- (BOOL)moveVectorModifier:(long long)layerId group:(uint32_t)group from:(uint32_t)from to:(uint32_t)to { auto* e = self.engine; return e && e->move_vector_modifier(layerId, group, from, to); }
- (BOOL)setVectorModifierEnabled:(long long)layerId group:(uint32_t)group index:(uint32_t)index enabled:(BOOL)enabled { auto* e = self.engine; return e && e->set_vector_modifier_enabled(layerId, group, index, enabled == YES); }
- (long long)addFreehand:(long long)layerId points:(NSArray<NSNumber*>*)points error:(float)error {
    auto* e = self.engine; if (!e || points.count % 2) return -1; std::vector<float> v; for (NSNumber* n in points) v.push_back(n.floatValue);
    const auto result = e->add_freehand_path(layerId, v.data(), v.size(), error); return result.ok() ? static_cast<long long>(*result) : -1;
}
// Omega conteúdo (área 06).
- (long long)addDrawingLayer {
    auto* e = self.engine; if (!e) return -1;
    const auto r = e->add_drawing_layer(); return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code());
}
- (long long)addDrawingStroke:(long long)layerId tool:(uint32_t)tool color:(NSArray<NSNumber*>*)rgba width:(float)width points:(NSArray<NSNumber*>*)points {
    auto* e = self.engine; if (!e || points.count < 3 || points.count % 3) return -1;
    std::vector<float> v; v.reserve(points.count); for (NSNumber* n in points) v.push_back(n.floatValue);
    std::vector<float> c; for (NSNumber* n in rgba) c.push_back(n.floatValue);
    const auto r = e->add_drawing_stroke(static_cast<u64>(layerId), tool, c.size() >= 4 ? c.data() : nullptr, width, v.data(), v.size());
    return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code());
}
- (uint32_t)vectorLayerFlags:(long long)layerId { auto* e = self.engine; return e ? e->vector_layer_flags(static_cast<u64>(layerId)) : 0; }
- (int32_t)editVectorPath:(long long)layerId group:(uint32_t)group path:(uint32_t)path op:(uint32_t)op args:(NSArray<NSNumber*>*)args continuing:(BOOL)continuing {
    auto* e = self.engine; if (!e) return -1;
    std::vector<float> v; for (NSNumber* n in args) v.push_back(n.floatValue);
    return e->edit_vector_path(static_cast<u64>(layerId), group, path, static_cast<aurea::Engine::PathOp>(op), v.empty() ? nullptr : v.data(),
                               static_cast<aurea::u32>(v.size()), continuing);
}
- (int32_t)editMaskPath:(long long)layerId mask:(uint32_t)mask op:(uint32_t)op args:(NSArray<NSNumber*>*)args continuing:(BOOL)continuing {
    auto* e = self.engine; if (!e) return -1;
    std::vector<float> v; for (NSNumber* n in args) v.push_back(n.floatValue);
    return e->edit_mask_path(static_cast<u64>(layerId), mask, static_cast<aurea::Engine::PathOp>(op), v.empty() ? nullptr : v.data(),
                             static_cast<aurea::u32>(v.size()), continuing);
}
- (BOOL)dragTextBoxWidth:(long long)layerId dx:(float)dx dy:(float)dy continuing:(BOOL)continuing {
    auto* e = self.engine; return e && e->drag_text_box_width(static_cast<u64>(layerId), dx, dy, continuing);
}
- (NSArray<NSNumber*>*)shapeParamHandles:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    constexpr aurea::u32 k = aurea::Engine::kShapeHandleFloats;
    float values[aurea::shape::kMaxParamHandles * k];
    const auto count = e->query_shape_param_handles(static_cast<aurea::u64>(layerId), values, aurea::shape::kMaxParamHandles * k);
    return floats_to_array(values, count * k);
}
- (BOOL)dragShapeParamHandle:(long long)layerId param:(uint32_t)param x:(float)x y:(float)y continuing:(BOOL)continuing {
    auto* e = self.engine; return e && e->drag_shape_param_handle(static_cast<aurea::u64>(layerId), param, x, y, continuing);
}
- (BOOL)resizeShapeHandle:(long long)layerId handle:(uint32_t)handle du:(float)du dv:(float)dv keepRatio:(BOOL)keepRatio fromCenter:(BOOL)fromCenter continuing:(BOOL)continuing {
    auto* e = self.engine; return e && e->resize_shape_handle(static_cast<u64>(layerId), handle, du, dv, keepRatio, fromCenter, continuing);
}
- (BOOL)removeImportedFont:(NSString*)path { auto* e = self.engine; return e && path && e->remove_imported_font(to_std(path)); }
- (BOOL)clearVectorPathKeys:(long long)layerId group:(uint32_t)group path:(uint32_t)path {
    auto* e = self.engine; std::vector<float> at; std::vector<float> data; std::string names; aurea::VectorData doc;
    if (!e || !e->vector_path_at(layerId, group, path, at) || at.size() < 9) return NO;
    if (!e->vector_document(layerId, data, names) || !aurea::vector::decode_document(data.data(), data.size(), names, doc)) return NO;
    if (group >= doc.groups.size() || path >= doc.groups[group].paths.size()) return NO;
    const usize count = at[8] < 0.f ? 0 : static_cast<usize>(at[8]);
    if (at.size() != 9 + count * 6) return NO;
    auto& p = doc.groups[group].paths[path];
    if (p.keys.empty()) return YES;
    // A forma que está na tela agora vira a forma parada.
    p.kind = aurea::VectorPathKind::Free;
    p.path.closed = at[7] > 0.5f;
    p.path.v.clear();
    for (usize i = 0; i < count; ++i) {
        const float* q = &at[9 + i * 6];
        aurea::BezierVertex v; v.p = {q[0], q[1]}; v.in = {q[2], q[3]}; v.out = {q[4], q[5]};
        p.path.v.push_back(v);
    }
    p.keys.clear();
    aurea::vector::encode_document(doc, data, names);
    return e->set_vector_document(layerId, data.data(), data.size(), names, false);
}
- (long long)importSVG:(NSString*)text name:(NSString*)name { auto* e = self.engine; if (!e) return -1; const auto r = e->import_svg(to_std(text), name.UTF8String); return r.ok() ? static_cast<long long>(*r) : -1; }
- (long long)importPSD:(NSString*)path name:(NSString*)name { auto* e = self.engine; if (!e) return -1; const auto r=e->import_psd(to_std(path),name.UTF8String); return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code()); }
- (long long)importGIF:(NSString*)path name:(NSString*)name { auto* e = self.engine; if (!e) return -1; const auto r=e->import_gif(to_std(path),name.UTF8String); return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code()); }
// 1.2.5 WebP animado: o ImageIO decodifica cada quadro (tela inteira, já
// composto) e o motor monta a mesma pré-composição em loop do GIF.
- (long long)importAnimatedImage:(NSString*)path name:(NSString*)name {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    CGImageSourceRef src = CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path], nullptr);
    if (!src) return -static_cast<long long>(aurea::Errc::UnsupportedFormat);
    const size_t count = std::min<size_t>(CGImageSourceGetCount(src), 600);
    if (count < 2) { CFRelease(src); return -static_cast<long long>(aurea::Errc::NotSupported); }
    CGImageRef first = CGImageSourceCreateImageAtIndex(src, 0, nullptr);
    if (!first) { CFRelease(src); return -static_cast<long long>(aurea::Errc::DecodeFailed); }
    const size_t w = CGImageGetWidth(first), h = CGImageGetHeight(first);
    CGImageRelease(first);
    if (w == 0 || h == 0 || w > 8192 || h > 8192 || static_cast<unsigned long long>(w) * h * 4 * count > (512ull << 20)) {
        CFRelease(src);
        return -static_cast<long long>(aurea::Errc::BudgetExceeded);
    }
    std::vector<uint8_t> frames(w * h * 4 * count, 0);
    std::vector<int32_t> durations(count, 100);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    for (size_t i = 0; i < count; ++i) {
        uint8_t* out = frames.data() + w * h * 4 * i;
        CGContextRef ctx = CGBitmapContextCreate(out, w, h, 8, w * 4, space,
                                                 kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        CGImageRef img = CGImageSourceCreateImageAtIndex(src, i, nullptr);
        if (ctx && img) CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), img);
        if (img) CGImageRelease(img);
        if (ctx) CGContextRelease(ctx);
        // O contexto é pré-multiplicado; o motor guarda alfa reto.
        for (size_t p = 0; p < w * h; ++p) {
            uint8_t* px = out + p * 4;
            const uint32_t a = px[3];
            if (a == 0 || a == 255) continue;
            for (int k = 0; k < 3; ++k) px[k] = static_cast<uint8_t>(std::min<uint32_t>(255, (px[k] * 255 + a / 2) / a));
        }
        NSDictionary* props = CFBridgingRelease(CGImageSourceCopyPropertiesAtIndex(src, i, nullptr));
        NSDictionary* webp = props[(__bridge NSString*)kCGImagePropertyWebPDictionary];
        NSDictionary* gif = props[(__bridge NSString*)kCGImagePropertyGIFDictionary];
        NSNumber* delay = webp[(__bridge NSString*)kCGImagePropertyWebPUnclampedDelayTime]
            ?: webp[(__bridge NSString*)kCGImagePropertyWebPDelayTime]
            ?: gif[(__bridge NSString*)kCGImagePropertyGIFUnclampedDelayTime]
            ?: gif[(__bridge NSString*)kCGImagePropertyGIFDelayTime];
        if (delay) durations[i] = static_cast<int32_t>(std::lround(std::clamp(delay.doubleValue, 0.0, 60.0) * 1000.0));
    }
    CGColorSpaceRelease(space);
    CFRelease(src);
    const auto r = e->import_animated_frames(to_std(path), name.UTF8String, static_cast<aurea::u32>(w), static_cast<aurea::u32>(h),
                                             static_cast<aurea::u32>(count), frames.data(), durations.data());
    return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code());
}
- (NSString*)foregroundModelDirectory { auto* e=self.engine;return e?to_ns(e->foreground_model_directory()):@""; }
- (long long)createGrid:(NSArray<NSNumber*>*)layers { auto* e=self.engine;if(!e)return -1;std::vector<aurea::u64> ids;for(NSNumber* v in layers)ids.push_back(v.unsignedLongLongValue);const auto r=e->create_grid(ids.data(),static_cast<aurea::u32>(ids.size()));return r.ok()?static_cast<long long>(*r):-static_cast<long long>(r.status().code()); }
// Omega grid (0.3.5): a grade "controlada por" um nulo.
- (BOOL)isGridController:(long long)layerId { auto* e=self.engine; return e && e->is_grid_controller(static_cast<aurea::u64>(layerId)) ? YES : NO; }
- (long long)gridControlNull:(long long)gridId { auto* e=self.engine; return e ? static_cast<long long>(e->grid_control_null(static_cast<aurea::u64>(gridId))) : 0; }
- (int)setGridControlNull:(long long)gridId nullId:(long long)nullId {
    auto* e=self.engine; if(!e) return 4;
    return static_cast<int>(e->set_grid_control_null(static_cast<aurea::u64>(gridId), static_cast<aurea::u64>(nullId)));
}
- (long long)createGridControlNull:(long long)gridId name:(NSString*)name {
    auto* e=self.engine; if(!e) return -1;
    const std::string n=to_std(name);
    const auto r=e->create_grid_control_null(static_cast<aurea::u64>(gridId), n.c_str());
    return r.ok()?static_cast<long long>(*r):-static_cast<long long>(r.status().code());
}
- (NSArray<NSNumber*>*)textPath:(long long)layerId {
    auto* e = self.engine; u64 target = 0; float offset = 0; bool perpendicular = false, reverse = false;
    if (!e || !e->query_text_path(layerId, target, offset, perpendicular, reverse)) return @[];
    return @[@(target), @(offset), @(perpendicular), @(reverse)];
}
- (BOOL)setTextPath:(long long)layerId target:(long long)target offset:(float)offset perpendicular:(BOOL)perpendicular reversed:(BOOL)reversed { auto* e = self.engine; return e && e->set_text_path(layerId, target, offset, perpendicular, reversed); }
- (NSArray<NSNumber*>*)textPathOptions:(long long)layerId {
    auto* e = self.engine; aurea::Engine::TextPathOptions o;
    if (!e || !e->query_text_path_options(static_cast<u64>(layerId), o)) return @[];
    return @[@(static_cast<long long>(o.pathLayer)), @(o.firstMargin), @(o.perpendicular), @(o.reverse),
             @(o.mask == aurea::kInvalidIndex ? -1 : static_cast<long long>(o.mask)), @(o.lastMargin), @(o.forceAlign)];
}
- (BOOL)setTextPathOptions:(long long)layerId target:(long long)target mask:(int32_t)mask firstMargin:(float)firstMargin
                lastMargin:(float)lastMargin perpendicular:(BOOL)perpendicular reversed:(BOOL)reversed forceAlign:(BOOL)forceAlign {
    auto* e = self.engine; if (!e) return NO;
    aurea::Engine::TextPathOptions o;
    o.pathLayer = static_cast<u64>(target);
    o.mask = mask < 0 ? aurea::kInvalidIndex : static_cast<aurea::u32>(mask);
    o.firstMargin = firstMargin; o.lastMargin = lastMargin;
    o.perpendicular = perpendicular; o.reverse = reversed; o.forceAlign = forceAlign;
    return e->set_text_path_options(static_cast<u64>(layerId), o);
}
- (BOOL)setTextSpan:(long long)layerId start:(uint32_t)start end:(uint32_t)end color:(NSArray<NSNumber*>*)color weight:(uint32_t)weight scale:(float)scale {
    auto* e = self.engine; aurea::Vec4 c{1,1,1,1}; if (color.count == 4) c = {color[0].floatValue, color[1].floatValue, color[2].floatValue, color[3].floatValue};
    return e && e->set_text_span(layerId, start, end, color.count == 4, c, weight, scale);
}
- (BOOL)clearTextSpans:(long long)layerId start:(uint32_t)start end:(uint32_t)end { auto* e = self.engine; return e && e->clear_text_spans(layerId, start, end); }
- (NSArray<NSNumber*>*)keyframeEasing:(long long)layerId property:(uint32_t)property frame:(int32_t)frame {
    auto* e = self.engine; float v[4]{};
    if (!e || !e->query_keyframe_easing(layerId, property, aurea::kInvalidIndex, 0, frame, v)) return @[];
    return floats_to_array(v, 4);
}
- (BOOL)editShape:(long long)layerId param:(uint32_t)param value:(float)value continuing:(BOOL)continuing {
    auto* e = self.engine;
    return e && e->set_shape_param(layerId, param, value, continuing);
}
- (BOOL)keyShape:(long long)layerId param:(uint32_t)param {
    auto* e = self.engine;
    return e && e->toggle_shape_param_key(layerId, param);
}
- (NSArray<NSNumber*>*)trackMatte:(long long)layerId {
    auto* e = self.engine;
    aurea::u64 matte = 0; aurea::u32 mode = 0;
    if (!e || !e->query_track_matte(layerId, matte, mode)) return @[];
    return @[@(matte), @(mode)];
}
- (BOOL)pinLayerMasks:(long long)layerId pinned:(BOOL)pinned {
    auto* e = self.engine; return e && e->pin_layer_masks(layerId, pinned);
}
- (NSArray<NSNumber*>*)maskData:(long long)layerId {
    auto* e = self.engine; if (!e) return @[];
    std::vector<float> values(4096);
    auto size = e->query_masks(layerId, values.data(), static_cast<aurea::u32>(values.size()));
    if (size > values.size()) { values.resize(size); size = e->query_masks(layerId, values.data(), static_cast<aurea::u32>(values.size())); }
    return floats_to_array(values.data(), std::min<size_t>(size, values.size()));
}
- (int32_t)addMaskPreset:(long long)layerId preset:(uint32_t)preset width:(float)width height:(float)height {
    auto* e = self.engine;
    return e ? e->add_mask_preset(layerId, preset, width, height) : -1;
}

- (int32_t)addMask:(long long)layerId points:(NSArray<NSNumber*>*)points closed:(BOOL)closed {
    auto* e = self.engine;
    if (!e || points.count % 6 || points.count > 24576) return -1;
    std::vector<float> v; v.reserve(points.count);
    for (NSNumber* n in points) v.push_back(n.floatValue);
    return e->add_mask(layerId, v.data(), static_cast<aurea::u32>(v.size() / 6), closed);
}
- (BOOL)removeMask:(long long)layerId mask:(uint32_t)mask {
    auto* e = self.engine; return e && e->remove_mask(layerId, mask);
}
- (BOOL)setMaskPath:(long long)layerId mask:(uint32_t)mask points:(NSArray<NSNumber*>*)points closed:(BOOL)closed undo:(BOOL)undo {
    auto* e = self.engine;
    if (!e || points.count % 6 || points.count > 24576) return NO;
    std::vector<float> v; v.reserve(points.count);
    for (NSNumber* n in points) v.push_back(n.floatValue);
    return e->set_mask_path(layerId, mask, v.data(), static_cast<aurea::u32>(v.size() / 6), closed, undo);
}
- (BOOL)setMaskProps:(long long)layerId mask:(uint32_t)mask operation:(uint32_t)operation inverted:(BOOL)inverted feather:(float)feather expansion:(float)expansion opacity:(float)opacity {
    auto* e = self.engine; return e && e->set_mask_props(layerId, mask, operation, inverted, feather, expansion, opacity);
}
- (BOOL)setMaskFalloff:(long long)layerId mask:(uint32_t)mask falloff:(uint32_t)falloff {
    auto* e = self.engine; return e && e->set_mask_falloff(layerId, mask, falloff);
}
- (BOOL)keyMask:(long long)layerId mask:(uint32_t)mask {
    auto* e = self.engine; return e && e->ensure_mask_path_key(layerId, mask);
}
- (BOOL)toggleMaskKey:(long long)layerId mask:(uint32_t)mask {
    auto* e = self.engine; return e && e->toggle_mask_path_key(layerId, mask);
}
- (int)toggleMaskPointCurve:(long long)layerId mask:(uint32_t)mask point:(uint32_t)point {
    auto* e = self.engine; return e ? e->toggle_mask_point_curve(layerId, mask, point) : -1;
}

- (BOOL)setMaskParam:(long long)layerId mask:(uint32_t)mask param:(uint32_t)param value:(float)value {
    auto* e = self.engine;
    return e && e->set_mask_param(static_cast<aurea::u64>(layerId), mask, param, value);
}

- (BOOL)toggleMaskParamKey:(long long)layerId mask:(uint32_t)mask param:(uint32_t)param {
    auto* e = self.engine;
    return e && e->toggle_mask_param_key(static_cast<aurea::u64>(layerId), mask, param);
}
- (NSArray<NSNumber*>*)rigJoints:(long long)layerId bind:(BOOL)bind {
    auto* e = self.engine;
    if (!e) return @[];
    const aurea::u32 need = e->query_rig(layerId, bind, nullptr, 0);
    if (need == 0) return @[];
    std::vector<float> v(need);
    const aurea::u32 got = e->query_rig(layerId, bind, v.data(), need);
    return got == need ? floats_to_array(v.data(), need) : @[];
}
- (int32_t)rigAddJoint:(long long)layerId parent:(int32_t)parent x:(float)x y:(float)y {
    auto* e = self.engine; return e ? e->rig_add_joint(layerId, parent, x, y) : -1;
}
- (BOOL)rigMoveJoint:(long long)layerId joint:(int32_t)joint x:(float)x y:(float)y continuing:(BOOL)continuing {
    auto* e = self.engine; return e && joint >= 0 && e->rig_move_joint(layerId, static_cast<aurea::u32>(joint), x, y, continuing);
}
- (BOOL)rigRemoveJoint:(long long)layerId joint:(int32_t)joint {
    auto* e = self.engine; return e && joint >= 0 && e->rig_remove_joint(layerId, static_cast<aurea::u32>(joint));
}
- (int32_t)rigAutoHumanoid:(long long)layerId {
    auto* e = self.engine; return e ? static_cast<int32_t>(e->rig_auto_humanoid(layerId)) : 0;
}

- (BOOL)rigClear:(long long)layerId {
    auto* e = self.engine; return e && e->rig_clear(layerId);
}
- (BOOL)rigPoseJoint:(long long)layerId joint:(int32_t)joint x:(float)x y:(float)y continuing:(BOOL)continuing {
    auto* e = self.engine; return e && joint >= 0 && e->rig_pose_joint(layerId, static_cast<aurea::u32>(joint), x, y, continuing);
}
- (void)setRigSetupLayer:(long long)layerId {
    auto* e = self.engine; if (e) e->set_rig_setup_layer(layerId);
}
- (NSArray<NSNumber*>*)rigBones:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    const aurea::u32 need = e->query_rig_bones(layerId, nullptr, 0);
    if (need == 0) return @[];
    std::vector<float> v(need);
    const aurea::u32 got = e->query_rig_bones(layerId, v.data(), need);
    return got == need ? floats_to_array(v.data(), need) : @[];
}
- (NSArray<NSString*>*)rigJointNames:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    const auto names = e->rig_joint_names(layerId);
    NSMutableArray<NSString*>* out = [NSMutableArray arrayWithCapacity:names.size()];
    for (const auto& n : names) [out addObject:[NSString stringWithUTF8String:n.c_str()] ?: @""];
    return out;
}
- (BOOL)rigRenameJoint:(long long)layerId joint:(int32_t)joint name:(NSString*)name {
    auto* e = self.engine;
    return e && joint >= 0 && name && e->rig_rename_joint(layerId, static_cast<aurea::u32>(joint), std::string(name.UTF8String ?: ""));
}
- (int32_t)rigBoneEdit:(long long)layerId op:(int32_t)op joint:(int32_t)joint a:(float)a b:(float)b continuing:(BOOL)continuing {
    auto* e = self.engine;
    if (!e) return -1;
    const aurea::u32 j = static_cast<aurea::u32>(joint < 0 ? 0 : joint);
    auto ok = [](bool v) { return v ? 0 : -1; };
    switch (op) {
        case 0: return e->rig_add_joint(layerId, joint, a, b, continuing);
        case 1: return joint >= 0 ? ok(e->rig_move_joint_tree(layerId, j, a, b, continuing)) : -1;
        case 2: return joint >= 0 ? ok(e->rig_set_joint_angle(layerId, j, a, continuing)) : -1;
        case 3: return joint >= 0 ? ok(e->rig_set_root_move(layerId, j, a, b, continuing)) : -1;
        case 4: return joint >= 0 ? ok(e->rig_toggle_joint_key(layerId, j)) : -1;
        case 5: return ok(e->rig_set_influence(layerId, a, continuing));
        default: return -1;
    }
}
- (NSArray<NSNumber*>*)rigAttachedLayers:(long long)layerId joint:(int32_t)joint {
    auto* e = self.engine;
    if (!e) return @[];
    const std::vector<aurea::u64> ids = e->rig_attached_layers(layerId, joint);
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:ids.size()];
    for (aurea::u64 id : ids) [out addObject:@(id)];
    return out;
}
- (NSArray<NSNumber*>*)meshWarp:(long long)layerId effect:(int32_t)effectId {
    auto* e = self.engine;
    if (!e || effectId < 0) return @[];
    const aurea::u32 need = e->query_mesh_warp(layerId, static_cast<aurea::u32>(effectId), nullptr, 0);
    if (need == 0) return @[];
    std::vector<float> v(need);
    const aurea::u32 got = e->query_mesh_warp(layerId, static_cast<aurea::u32>(effectId), v.data(), need);
    return got == need ? floats_to_array(v.data(), need) : @[];
}
- (BOOL)meshWarpDrag:(long long)layerId effect:(int32_t)effectId vertex:(int32_t)vertex grip:(int32_t)grip u:(float)u v:(float)v autoKey:(BOOL)autoKey continuing:(BOOL)continuing {
    auto* e = self.engine;
    return e && effectId >= 0 && vertex >= 0 && grip >= 0
        && e->mesh_warp_drag(layerId, static_cast<aurea::u32>(effectId), static_cast<aurea::u32>(vertex),
                             static_cast<aurea::u32>(grip), u, v, autoKey, continuing);
}
- (BOOL)meshWarpReset:(long long)layerId effect:(int32_t)effectId {
    auto* e = self.engine; return e && effectId >= 0 && e->mesh_warp_reset(layerId, static_cast<aurea::u32>(effectId));
}
- (BOOL)meshWarpToggleKey:(long long)layerId effect:(int32_t)effectId {
    auto* e = self.engine; return e && effectId >= 0 && e->mesh_warp_toggle_key(layerId, static_cast<aurea::u32>(effectId));
}
- (NSArray<NSNumber*>*)puppetPins:(long long)layerId effect:(int32_t)effectId {
    auto* e = self.engine;
    if (!e || effectId < 0) return @[];
    const aurea::u32 need = e->query_puppet(layerId, static_cast<aurea::u32>(effectId), nullptr, 0);
    if (need == 0) return @[];
    std::vector<float> v(need);
    const aurea::u32 got = e->query_puppet(layerId, static_cast<aurea::u32>(effectId), v.data(), need);
    return got == need ? floats_to_array(v.data(), need) : @[];
}
- (NSArray<NSNumber*>*)puppetMesh:(long long)layerId effect:(int32_t)effectId {
    auto* e = self.engine;
    if (!e || effectId < 0) return @[];
    const aurea::u32 need = e->query_puppet_mesh(layerId, static_cast<aurea::u32>(effectId), nullptr, 0);
    if (need == 0) return @[];
    std::vector<float> v(need);
    const aurea::u32 got = e->query_puppet_mesh(layerId, static_cast<aurea::u32>(effectId), v.data(), need);
    return got == need ? floats_to_array(v.data(), need) : @[];
}
- (int32_t)puppetAutoRigImage:(long long)layerId effect:(int32_t)effectId pose:(NSData *)pose parts:(BOOL)parts {
    auto* e = self.engine;
    constexpr aurea::u32 count = 2 + 33 * 4;
    if (!e || effectId < 0 || pose.length != count * sizeof(float)) return -1;
    float data[count];
    [pose getBytes:data length:sizeof(data)];
    if (parts) return e->puppet_auto_rig_parts(layerId, static_cast<aurea::u32>(effectId), data, count);
    return e->puppet_auto_rig_image(layerId, static_cast<aurea::u32>(effectId), data, count);
}

+ (NSData *)detectIllustratedPose:(NSData *)rgba width:(uint32_t)width height:(uint32_t)height
                            stride:(uint32_t)stride modelPrefix:(NSString *)modelPrefix {
    if (rgba.length < static_cast<aurea::u64>(stride) * height) return nil;
    float pose[aurea::ai::kIllustratedPoseFloats];
    if (!aurea::ai::detect_illustrated_pose(static_cast<const aurea::u8*>(rgba.bytes),
                                            width, height, stride, modelPrefix.fileSystemRepresentation, pose)) return nil;
    return [NSData dataWithBytes:pose length:sizeof(pose)];
}

- (int32_t)puppetAddPin:(long long)layerId effect:(int32_t)effectId u:(float)u v:(float)v {
    auto* e = self.engine; return e && effectId >= 0 ? e->puppet_add_pin(layerId, static_cast<aurea::u32>(effectId), u, v) : -1;
}
- (BOOL)puppetMovePin:(long long)layerId effect:(int32_t)effectId pin:(int32_t)pin u:(float)u v:(float)v autoKey:(BOOL)autoKey continuing:(BOOL)continuing {
    auto* e = self.engine;
    return e && effectId >= 0 && pin >= 0
        && e->puppet_move_pin(layerId, static_cast<aurea::u32>(effectId), static_cast<aurea::u32>(pin), u, v, autoKey, continuing);
}
- (BOOL)puppetRemovePin:(long long)layerId effect:(int32_t)effectId pin:(int32_t)pin {
    auto* e = self.engine;
    return e && effectId >= 0 && pin >= 0 && e->puppet_remove_pin(layerId, static_cast<aurea::u32>(effectId), static_cast<aurea::u32>(pin));
}
- (NSArray<NSNumber*>*)puppetRig:(long long)layerId effect:(int32_t)effectId {
    auto* e = self.engine;
    if (!e || effectId < 0) return @[];
    const aurea::u32 need = e->query_puppet_rig(layerId, static_cast<aurea::u32>(effectId), nullptr, 0);
    if (need == 0) return @[];
    std::vector<float> v(need);
    const aurea::u32 got = e->query_puppet_rig(layerId, static_cast<aurea::u32>(effectId), v.data(), need);
    return got == need ? floats_to_array(v.data(), need) : @[];
}
- (int32_t)puppetRigEdit:(long long)layerId effect:(int32_t)effectId op:(int32_t)op a:(int32_t)a b:(int32_t)b values:(NSArray<NSNumber*>*)values autoKey:(BOOL)autoKey continuing:(BOOL)continuing {
    auto* e = self.engine;
    if (!e || effectId < 0 || op < 0) return -1;
    std::vector<float> v;
    v.reserve(values.count);
    for (NSNumber* n in values) v.push_back(n.floatValue);
    return e->puppet_rig_edit(layerId, static_cast<aurea::u32>(effectId), static_cast<aurea::u32>(op), a, b,
                              v.empty() ? nullptr : v.data(), static_cast<aurea::u32>(v.size()), autoKey, continuing);
}
- (NSArray<NSString*>*)puppetRigNames:(long long)layerId effect:(int32_t)effectId {
    auto* e = self.engine;
    if (!e || effectId < 0) return @[];
    const auto names = e->puppet_rig_names(layerId, static_cast<aurea::u32>(effectId));
    NSMutableArray<NSString*>* out = [NSMutableArray arrayWithCapacity:names.size()];
    for (const auto& n : names) [out addObject:[NSString stringWithUTF8String:n.c_str()] ?: @""];
    return out;
}
- (BOOL)puppetRigRename:(long long)layerId effect:(int32_t)effectId param:(int32_t)param name:(NSString *)name {
    auto* e = self.engine;
    return e && effectId >= 0 && param >= 0 && name
        && e->puppet_rig_rename(layerId, static_cast<aurea::u32>(effectId), static_cast<aurea::u32>(param), std::string(name.UTF8String ?: ""));
}
// 1.2.0 (F9) — Deformadores (EngineDeformers.cpp).
- (NSArray<NSNumber*>*)deformers:(long long)layerId effect:(int32_t)effectId {
    auto* e = self.engine;
    if (!e || effectId < 0) return @[];
    const aurea::u32 need = e->query_deformers(layerId, static_cast<aurea::u32>(effectId), nullptr, 0);
    if (need == 0) return @[];
    std::vector<float> v(need);
    const aurea::u32 got = e->query_deformers(layerId, static_cast<aurea::u32>(effectId), v.data(), need);
    return got == need ? floats_to_array(v.data(), need) : @[];
}
- (int32_t)deformerEdit:(long long)layerId effect:(int32_t)effectId op:(int32_t)op a:(int32_t)a b:(int32_t)b values:(NSArray<NSNumber*>*)values autoKey:(BOOL)autoKey continuing:(BOOL)continuing {
    auto* e = self.engine;
    if (!e || effectId < 0 || op < 0) return -1;
    std::vector<float> v;
    v.reserve(values.count);
    for (NSNumber* n in values) v.push_back(n.floatValue);
    return e->deformer_edit(layerId, static_cast<aurea::u32>(effectId), static_cast<aurea::u32>(op), a, b,
                            v.empty() ? nullptr : v.data(), static_cast<aurea::u32>(v.size()), autoKey, continuing);
}
- (NSArray<NSString*>*)deformerNames:(long long)layerId effect:(int32_t)effectId kind:(int32_t)kind {
    auto* e = self.engine;
    if (!e || effectId < 0 || kind < 0) return @[];
    const auto names = e->deformer_names(layerId, static_cast<aurea::u32>(effectId), static_cast<aurea::u32>(kind));
    NSMutableArray<NSString*>* out = [NSMutableArray arrayWithCapacity:names.size()];
    for (const auto& n : names) [out addObject:[NSString stringWithUTF8String:n.c_str()] ?: @""];
    return out;
}
- (BOOL)deformerRename:(long long)layerId effect:(int32_t)effectId kind:(int32_t)kind index:(int32_t)index name:(NSString *)name {
    auto* e = self.engine;
    return e && effectId >= 0 && kind >= 0 && index >= 0 && name
        && e->deformer_rename(layerId, static_cast<aurea::u32>(effectId), static_cast<aurea::u32>(kind),
                              static_cast<aurea::u32>(index), std::string(name.UTF8String ?: ""));
}
- (BOOL)puppetRotatePins:(long long)layerId effect:(int32_t)effectId pivot:(int32_t)pivot mask:(int32_t)mask u0:(float)u0 v0:(float)v0 u1:(float)u1 v1:(float)v1 autoKey:(BOOL)autoKey continuing:(BOOL)continuing {
    auto* e = self.engine;
    return e && effectId >= 0 && pivot >= 0
        && e->puppet_rotate_pins(layerId, static_cast<aurea::u32>(effectId), static_cast<aurea::u32>(pivot),
                                 static_cast<aurea::u32>(mask), u0, v0, u1, v1, autoKey, continuing);
}
- (NSArray<NSNumber*>*)faceRigHandles:(long long)layerId effect:(int32_t)effectId {
    auto* e = self.engine;
    if (!e || effectId < 0) return @[];
    float v[aurea::Engine::kFaceRigQueryFloats];
    const aurea::u32 got = e->query_face_rig(layerId, static_cast<aurea::u32>(effectId), v, aurea::Engine::kFaceRigQueryFloats);
    return got == aurea::Engine::kFaceRigQueryFloats ? floats_to_array(v, got) : @[];
}
- (int32_t)faceRigAutoPlace:(long long)layerId effect:(int32_t)effectId {
    auto* e = self.engine; return e && effectId >= 0 ? e->face_rig_auto_place(layerId, static_cast<aurea::u32>(effectId)) : -1;
}
- (BOOL)faceRigMoveHandle:(long long)layerId effect:(int32_t)effectId handle:(int32_t)handle u:(float)u v:(float)v continuing:(BOOL)continuing {
    auto* e = self.engine;
    return e && effectId >= 0 && handle >= 0
        && e->face_rig_move_handle(layerId, static_cast<aurea::u32>(effectId), static_cast<aurea::u32>(handle), u, v, continuing);
}
- (long long)faceRigSplitParts:(long long)layerId effect:(int32_t)effectId controller:(long long*)controller {
    if (controller) *controller = 0;
    auto* e = self.engine;
    if (!e || effectId < 0) return -static_cast<long long>(aurea::Errc::InvalidArgument);
    aurea::u64 control = 0;
    const auto r = e->face_rig_split_parts(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(effectId), &control);
    if (!r.ok()) return -static_cast<long long>(r.status().code());
    if (controller) *controller = static_cast<long long>(control);
    return static_cast<long long>(*r);
}
- (float)faceRigSplitProgress {
    auto* e = self.engine; return e ? e->face_rig_split_progress() : 1.0f;
}
- (NSArray<NSNumber*>*)character:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    float v[aurea::Engine::kCharacterFloats];
    const aurea::u32 got = e->query_character(static_cast<aurea::u64>(layerId), v, aurea::Engine::kCharacterFloats);
    return got == aurea::Engine::kCharacterFloats ? floats_to_array(v, got) : @[];
}
- (long long)characterCreate:(long long)layerId alive:(BOOL)alive {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidArgument);
    const auto r = e->character_create(static_cast<aurea::u64>(layerId), alive == YES);
    return r.ok() ? static_cast<long long>(*r) : -static_cast<long long>(r.status().code());
}
- (int32_t)characterPartsOpen:(long long)layerId {
    auto* e = self.engine;
    if (!e) return -static_cast<int32_t>(aurea::Errc::InvalidArgument);
    const aurea::Status s = e->character_parts_open(static_cast<aurea::u64>(layerId));
    return s.ok() ? 0 : -static_cast<int32_t>(s.code());
}
- (NSArray<NSNumber*>*)characterPartsInfo {
    auto* e = self.engine;
    aurea::u32 v[aurea::Engine::kPartsInfo];
    if (!e || !e->character_parts_info(v)) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:aurea::Engine::kPartsInfo];
    for (aurea::u32 i = 0; i < aurea::Engine::kPartsInfo; ++i) [out addObject:@(v[i])];
    return out;
}
- (BOOL)characterPartsStrokeFrom:(CGPoint)from to:(CGPoint)to radius:(float)radius role:(int32_t)role snap:(BOOL)snap phase:(int32_t)phase {
    auto* e = self.engine;
    return e && role >= 0 && phase >= 0
        && e->character_parts_stroke(static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(to.x), static_cast<float>(to.y), radius,
                                     static_cast<aurea::u32>(role), snap == YES, static_cast<aurea::u32>(phase));
}
- (BOOL)characterPartsFill:(CGPoint)at role:(int32_t)role {
    auto* e = self.engine;
    return e && role >= 0 && e->character_parts_fill(static_cast<float>(at.x), static_cast<float>(at.y), static_cast<aurea::u32>(role));
}
- (BOOL)characterPartsUndo {
    auto* e = self.engine; return e && e->character_parts_undo();
}
- (int32_t)characterPartsRoleAt:(CGPoint)at {
    auto* e = self.engine;
    return e ? static_cast<int32_t>(e->character_parts_role_at(static_cast<float>(at.x), static_cast<float>(at.y))) : 255;
}
- (nullable NSData*)characterPartsView:(int32_t)role width:(int32_t)width height:(int32_t)height {
    auto* e = self.engine;
    if (!e || role < 0 || width < 1 || height < 1 || width > 8192 || height > 8192) return nil;
    const NSUInteger n = static_cast<NSUInteger>(width) * static_cast<NSUInteger>(height);
    NSMutableData* data = [NSMutableData dataWithLength:n * 4];
    if (!data) return nil;
    auto* p = static_cast<aurea::u8*>(data.mutableBytes);
    if (!e->character_parts_view(static_cast<aurea::u32>(role), static_cast<aurea::u32>(width), static_cast<aurea::u32>(height), p)) return nil;
    for (NSUInteger i = 0; i < n; ++i) {
        aurea::u8* const q = p + i * 4;
        const aurea::u32 a = q[3];
        if (a == 255) continue;
        for (int k = 0; k < 3; ++k) q[k] = static_cast<aurea::u8>((q[k] * a + 127) / 255);
    }
    return data;
}
- (int32_t)characterPartsApply {
    auto* e = self.engine;
    if (!e) return -static_cast<int32_t>(aurea::Errc::InvalidArgument);
    const auto r = e->character_parts_apply();
    return r.ok() ? static_cast<int32_t>(*r) : -static_cast<int32_t>(r.status().code());
}
- (void)characterPartsClose {
    if (auto* e = self.engine) e->character_parts_close();
}
- (BOOL)characterSet:(long long)layerId params:(NSArray<NSNumber*>*)params values:(NSArray<NSNumber*>*)values continuing:(BOOL)continuing {
    auto* e = self.engine;
    const NSUInteger n = params.count;
    if (!e || n < 1 || n > aurea::Engine::kCharacterParams || values.count != n) return NO;
    aurea::u32 p[aurea::Engine::kCharacterParams];
    float v[aurea::Engine::kCharacterParams];
    for (NSUInteger i = 0; i < n; ++i) { p[i] = params[i].unsignedIntValue; v[i] = values[i].floatValue; }
    return e->character_set(static_cast<aurea::u64>(layerId), p, v, static_cast<aurea::u32>(n), continuing, false);
}
- (NSArray<NSNumber*>*)characterPads:(long long)layerId {
    auto* e = self.engine;
    float v[aurea::Engine::kPadFloats];
    const aurea::u32 n = e ? e->query_character_pads(static_cast<aurea::u64>(layerId), v, aurea::Engine::kPadFloats) : 0;
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:n];
    for (aurea::u32 i = 0; i < n; ++i) [out addObject:@(v[i])];
    return out;
}
- (BOOL)characterPadMove:(long long)layerId pad:(int32_t)pad x:(float)x y:(float)y phase:(int32_t)phase {
    auto* e = self.engine;
    return e && pad >= 0 && phase >= 0
        && e->character_pad_move(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(pad), x, y, static_cast<aurea::u32>(phase));
}
- (BOOL)characterExpression:(long long)layerId index:(int32_t)index {
    auto* e = self.engine;
    return e && index >= 0 && e->character_expression(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(index));
}
- (BOOL)characterMotion:(long long)layerId index:(int32_t)index seconds:(float)seconds {
    auto* e = self.engine;
    return e && index >= 0 && e->character_motion(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(index), seconds);
}
- (BOOL)characterBodyPose:(long long)layerId index:(int32_t)index {
    auto* e = self.engine;
    return e && index >= 0 && e->character_body_pose(static_cast<aurea::u64>(layerId), static_cast<aurea::u32>(index));
}
- (int32_t)characterCopyVideo:(long long)layerId video:(long long)videoLayerId path:(NSString*)path options:(NSArray<NSNumber*>*)options {
    auto* e = self.engine;
    if (!e) return -static_cast<int32_t>(aurea::Errc::InvalidArgument);
    float o[8] = {};
    const NSUInteger n = std::min<NSUInteger>(8, options.count);
    for (NSUInteger i = 0; i < n; ++i) o[i] = options[i].floatValue;
    const auto r = e->character_copy_video(static_cast<aurea::u64>(layerId), static_cast<aurea::u64>(videoLayerId), std::string(path.UTF8String ?: ""),
                                           o, static_cast<aurea::u32>(n));
    return r.ok() ? static_cast<int32_t>(*r) : -static_cast<int32_t>(r.status().code());
}
- (BOOL)characterRetune:(long long)layerId options:(NSArray<NSNumber*>*)options continuing:(BOOL)continuing {
    auto* e = self.engine;
    if (!e) return NO;
    float o[8] = {};
    const NSUInteger n = std::min<NSUInteger>(8, options.count);
    for (NSUInteger i = 0; i < n; ++i) o[i] = options[i].floatValue;
    return e->character_retune(static_cast<aurea::u64>(layerId), o, static_cast<aurea::u32>(n), continuing);
}
- (int32_t)characterPoseKey:(long long)layerId {
    auto* e = self.engine; return e ? static_cast<int32_t>(e->character_pose_key(static_cast<aurea::u64>(layerId))) : 0;
}
- (BOOL)characterClearKeys:(long long)layerId {
    auto* e = self.engine; return e && e->character_clear_keys(static_cast<aurea::u64>(layerId));
}
- (float)characterProgress {
    auto* e = self.engine; return e ? e->character_progress() : 1.0f;
}
- (void)characterCancel {
    if (auto* e = self.engine) e->character_cancel();
}
- (long long)layerToImage3D:(long long)layerId path:(NSString*)path name:(NSString*)name {
    auto* e = self.engine;
    if (!e || !path) return -1;
    const aurea::Result<aurea::u64> r = e->layer_to_image3d(static_cast<aurea::u64>(layerId), to_std(path), to_std(name));
    return r.ok() ? static_cast<long long>(*r) : -1;
}
- (long long)layerTo3DObject:(long long)layerId name:(NSString*)name {
    auto* e = self.engine;
    if (!e) return -1;
    const aurea::Result<aurea::u64> r = e->layer_to_3d_object(static_cast<aurea::u64>(layerId), name ? name.UTF8String : nullptr);
    return r.ok() ? static_cast<long long>(*r) : -1;
}
- (long long)addShape3D:(uint32_t)kind name:(NSString*)name {
    auto* e = self.engine;
    if (!e) return -1;
    const aurea::Result<aurea::u64> r = e->add_shape3d(kind, name ? name.UTF8String : nullptr);
    return r.ok() ? static_cast<long long>(*r) : -1;
}
- (NSArray<NSNumber*>*)shape3D:(long long)layerId {
    auto* e = self.engine;
    aurea::scene3d::Shape3DSpec s;
    if (!e || !e->query_shape3d(layerId, s)) return @[];
    std::vector<float> v;
    v.push_back(static_cast<float>(static_cast<aurea::u32>(s.kind)));
    v.push_back(static_cast<float>(s.parts.size()));
    for (const auto& p : s.parts) {
        v.push_back(p.color.x); v.push_back(p.color.y); v.push_back(p.color.z); v.push_back(p.color.w);
        v.push_back(p.image.empty() ? 0.0f : 1.0f);
    }
    return floats_to_array(v.data(), v.size());
}
- (NSArray<NSNumber*>*)shapePbr:(long long)layerId {
    auto* e = self.engine;
    aurea::scene3d::Shape3DSpec spec;
    if (!e || !e->query_shape3d(layerId, spec)) return @[];
    uint32_t mask = 0;
    for (usize i = 0; i < spec.pbr.maps.size(); ++i) if (!spec.pbr.maps[i].empty()) mask |= 1u << i;
    NSMutableArray<NSNumber*>* result = [NSMutableArray arrayWithObject:@(mask)];
    for (const auto value : spec.pbr.options()) [result addObject:@(value)];
    return result;
}
- (int32_t)setShapePbr:(long long)layerId updates:(NSDictionary<NSNumber*, NSString*>*)updates
              options:(NSArray<NSNumber*>*)values {
    auto* e = self.engine;
    constexpr auto mapCount = aurea::scene3d::kShapePbrMapCount;
    constexpr auto optionCount = aurea::scene3d::ShapePbrSpec::optionCount;
    if (!e || values.count != optionCount) return static_cast<int32_t>(aurea::Errc::InvalidArgument);
    std::array<std::string, mapCount> storage;
    std::array<const char*, mapCount> maps{};
    for (NSNumber* slot in updates) {
        const auto index = slot.unsignedIntValue;
        if (index >= mapCount) return static_cast<int32_t>(aurea::Errc::InvalidArgument);
        storage[index] = to_std(updates[slot]);
        maps[index] = storage[index].c_str();
    }
    std::array<float, optionCount> options{};
    for (usize i = 0; i < options.size(); ++i) options[i] = values[i].floatValue;
    return static_cast<int32_t>(e->set_shape3d_pbr(layerId, maps.data(), mapCount, options.data(), optionCount).code());
}
- (BOOL)setShape3DPartStyle:(long long)layerId part:(int32_t)part color:(NSArray<NSNumber*>*)color image:(NSString*)image {
    auto* e = self.engine;
    if (!e) return NO;
    float rgba[4]{};
    const bool hasColor = color && color.count >= 4;
    if (hasColor) for (NSUInteger i = 0; i < 4; ++i) rgba[i] = color[i].floatValue;
    const std::string path = image ? std::string(image.UTF8String ?: "") : std::string();
    return e->set_shape3d_part_style(layerId, part, hasColor ? rgba : nullptr, image ? path.c_str() : nullptr).ok();
}
- (NSArray<NSNumber*>*)shape3DParts:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    const aurea::u32 need = e->query_shape3d_parts(layerId, nullptr, 0);
    if (need == 0) return @[];
    std::vector<float> v(need);
    const aurea::u32 got = e->query_shape3d_parts(layerId, v.data(), need);
    return got == need ? floats_to_array(v.data(), need) : @[];
}
- (BOOL)setShape3DPart:(long long)layerId part:(int32_t)part values:(NSArray<NSNumber*>*)values mask:(uint32_t)mask continuing:(BOOL)continuing {
    auto* e = self.engine;
    if (!e || part < 0 || values.count < 9) return NO;
    float v[9];
    for (NSUInteger i = 0; i < 9; ++i) v[i] = values[i].floatValue;
    return e->set_shape3d_part(layerId, static_cast<aurea::u32>(part), v, mask, continuing);
}
- (int32_t)toggleShape3DPartKey:(long long)layerId part:(int32_t)part {
    auto* e = self.engine; return e && part >= 0 ? e->toggle_shape3d_part_key(layerId, static_cast<aurea::u32>(part)) : -1;
}
- (BOOL)resetShape3DPart:(long long)layerId part:(int32_t)part {
    auto* e = self.engine; return e && e->reset_shape3d_part(layerId, part);
}
- (NSArray<NSNumber*>*)shape3DPartGizmo:(long long)layerId part:(int32_t)part length:(float)length localSpace:(BOOL)localSpace {
    float points[8]{}; auto* e = self.engine;
    return e && part >= 0 && e->query_shape3d_part_gizmo(layerId, static_cast<aurea::u32>(part), length, points, localSpace)
        ? floats_to_array(points, 8) : @[];
}
- (NSArray<NSNumber*>*)shape3DPartMove:(long long)layerId part:(int32_t)part axis:(uint32_t)axis amount:(float)amount {
    float xyz[3]{}; auto* e = self.engine;
    return e && part >= 0 && e->shape3d_part_move(layerId, static_cast<aurea::u32>(part), axis, amount, xyz) ? floats_to_array(xyz, 3) : @[];
}
- (long long)splitShape3D:(long long)layerId axis:(uint32_t)axis count:(uint32_t)count {
    auto* e = self.engine;
    if (!e) return -1;
    const aurea::Result<aurea::u64> r = e->split_shape3d(layerId, axis, count);
    return r.ok() ? static_cast<long long>(*r) : -1;
}
- (NSArray<NSNumber*>*)textAnimators:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    std::vector<float> values(40 * 64);
    // The core returns the animator COUNT, not the number of floats.
    const auto count = e->query_text_animators(layerId, values.data(), static_cast<aurea::u32>(values.size()));
    return floats_to_array(values.data(), std::min<size_t>(count, 64) * 40);
}
- (BOOL)setTextAnimator:(long long)layerId index:(uint32_t)index values:(NSArray<NSNumber*>*)values {
    auto* e = self.engine;
    if (!e || values.count != 40) return NO;
    float raw[40];
    for (NSUInteger i = 0; i < 40; ++i) raw[i] = values[i].floatValue;
    return e->set_text_animator(layerId, index, raw);
}
// --- Animadores de camada, desfoque por camada e escopo de grupo -------------
- (NSArray<NSNumber*>*)layerAnimators:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    constexpr aurea::u32 k = aurea::Engine::kLayerAnimFloats;
    std::vector<float> values(k * 32);
    const auto count = e->query_layer_animators(static_cast<aurea::u64>(layerId), values.data(), static_cast<aurea::u32>(values.size()));
    return floats_to_array(values.data(), std::min<size_t>(count, 32) * k);
}
- (NSInteger)addLayerAnimator:(long long)layerId {
    if (auto* e = self.engine) return e->add_layer_animator(static_cast<aurea::u64>(layerId));
    return -1;
}
- (void)removeLayerAnimator:(long long)layerId index:(uint32_t)index {
    if (auto* e = self.engine) (void)e->remove_layer_animator(static_cast<aurea::u64>(layerId), index);
}
- (BOOL)setLayerAnimator:(long long)layerId index:(uint32_t)index values:(NSArray<NSNumber*>*)values {
    auto* e = self.engine;
    constexpr aurea::u32 k = aurea::Engine::kLayerAnimFloats;
    if (!e || values.count != k) return NO;
    float raw[k];
    for (NSUInteger i = 0; i < k; ++i) raw[i] = values[i].floatValue;
    return e->set_layer_animator(static_cast<aurea::u64>(layerId), index, raw);
}
- (void)setLayerAnimParam:(long long)layerId index:(uint32_t)index param:(uint32_t)param value:(float)value {
    if (auto* e = self.engine) (void)e->set_layer_anim_param(static_cast<aurea::u64>(layerId), index, param, value);
}
- (void)toggleLayerAnimKey:(long long)layerId index:(uint32_t)index param:(uint32_t)param {
    if (auto* e = self.engine) (void)e->toggle_layer_anim_key(static_cast<aurea::u64>(layerId), index, param);
}
- (uint32_t)copyLayerAnimators:(long long)layerId {
    if (auto* e = self.engine) return e->copy_layer_animators(static_cast<aurea::u64>(layerId));
    return 0;
}
- (uint32_t)pasteLayerAnimators:(NSArray<NSNumber*>*)layerIds {
    auto* e = self.engine;
    if (!e) return 0;
    std::vector<aurea::u64> ids;
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    return ids.empty() ? 0 : e->paste_layer_animators(ids.data(), static_cast<aurea::u32>(ids.size()));
}
- (uint32_t)layerAnimatorClipboard {
    if (auto* e = self.engine) return e->layer_animator_clipboard();
    return 0;
}
- (void)setLayerMotionBlurLength:(float)factor forLayer:(long long)layerId {
    if (auto* e = self.engine) (void)e->set_layer_motion_blur_length(static_cast<aurea::u64>(layerId), factor);
}
- (float)layerMotionBlurLength:(long long)layerId {
    if (auto* e = self.engine) return e->query_layer_motion_blur_length(static_cast<aurea::u64>(layerId));
    return 1.0f;
}
- (void)setAdjustmentScope:(uint32_t)scope forLayer:(long long)layerId {
    if (auto* e = self.engine) (void)e->set_adjustment_scope(static_cast<aurea::u64>(layerId), scope);
}
- (uint32_t)adjustmentScope:(long long)layerId {
    if (auto* e = self.engine) return e->query_adjustment_scope(static_cast<aurea::u64>(layerId));
    return 0;
}
- (void)setAdjustmentTarget:(long long)targetId on:(BOOL)on forLayer:(long long)layerId {
    if (auto* e = self.engine) (void)e->set_adjustment_target(static_cast<aurea::u64>(layerId), static_cast<aurea::u64>(targetId), on != NO);
}
- (NSArray<NSNumber*>*)adjustmentTargets:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    std::vector<aurea::u64> ids(e->query_adjustment_targets(static_cast<aurea::u64>(layerId), nullptr, 0));
    if (!ids.empty()) ids.resize(e->query_adjustment_targets(static_cast<aurea::u64>(layerId), ids.data(), static_cast<aurea::u32>(ids.size())));
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:ids.size()];
    for (aurea::u64 v : ids) [out addObject:@(static_cast<long long>(v))];
    return out;
}
- (NSArray<NSString*>*)effectPresets:(uint32_t)typeId {
    auto* e = self.engine;
    if (!e) return @[];
    NSMutableArray<NSString*>* out = [NSMutableArray array];
    for (const auto& [pid, name] : e->effect_presets(typeId)) {
        [out addObject:[NSString stringWithUTF8String:pid.c_str()] ?: @""];
        [out addObject:[NSString stringWithUTF8String:name.c_str()] ?: @""];
    }
    return out;
}
- (BOOL)rotoAddStroke:(NSArray<NSNumber *> *)xy background:(BOOL)background radius:(float)radius refine:(BOOL)refine effect:(uint32_t)effectId forLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e || xy.count < 2) return NO;
    std::vector<float> pts;
    pts.reserve(xy.count);
    for (NSNumber* n in xy) pts.push_back(n.floatValue);
    return e->roto_add_stroke(static_cast<aurea::u64>(layerId), effectId, background == YES, radius, pts.data(),
                              static_cast<aurea::u32>(pts.size() / 2), false, refine == YES) ? YES : NO;
}

- (BOOL)rotoAddClickAtX:(float)x y:(float)y background:(BOOL)background effect:(uint32_t)effectId forLayer:(long long)layerId {
    auto* e = self.engine;
    if (!e) return NO;
    const float xy[2] = {x, y};
    return e->roto_add_stroke(static_cast<aurea::u64>(layerId), effectId, background == YES, 6.0f, xy, 1, true) ? YES : NO;
}

- (BOOL)rotoUndoStrokeForEffect:(uint32_t)effectId layer:(long long)layerId {
    if (auto* e = self.engine) return e->roto_undo_stroke(static_cast<aurea::u64>(layerId), effectId) ? YES : NO;
    return NO;
}

- (BOOL)rotoPropagateEffect:(uint32_t)effectId layer:(long long)layerId freeze:(BOOL)freeze {
    if (auto* e = self.engine) return e->roto_propagate(static_cast<aurea::u64>(layerId), effectId, freeze == YES) ? YES : NO;
    return NO;
}

- (void)rotoCancel {
    if (auto* e = self.engine) e->roto_cancel();
}

- (BOOL)rotoSetView:(uint32_t)mode effect:(uint32_t)effectId layer:(long long)layerId {
    if (auto* e = self.engine) return e->roto_set_view(static_cast<aurea::u64>(layerId), effectId, mode) ? YES : NO;
    return NO;
}

// --- AureaEnchance Image 1.0 (EngineImageEnhance.cpp) ---
+ (BOOL)imageEnhanceAvailable { return aurea::Engine::image_enhance_available() ? YES : NO; }

- (int32_t)imageEnhanceStartForLayer:(long long)layerId scale:(uint32_t)scale {
    if (auto* e = self.engine) return e->image_enhance_start(static_cast<aurea::u64>(layerId), scale).raw();
    return static_cast<int32_t>(aurea::Errc::InvalidState);
}

- (void)imageEnhanceCancel {
    if (auto* e = self.engine) e->image_enhance_cancel();
}

- (NSArray<NSNumber *> *)imageEnhanceStatus {
    aurea::ImageEnhanceStatus s;
    if (auto* e = self.engine) s = e->image_enhance_status();
    return @[@(s.state), @(static_cast<int32_t>(s.error)), @(static_cast<int32_t>(s.progress * 1000.0f)),
             @(static_cast<long long>(s.layer)), @(s.scale), @(s.sourceWidth), @(s.sourceHeight),
             @(s.width), @(s.height), @(s.gpu ? 1 : 0), @(static_cast<long long>(s.milliseconds))];
}

- (NSDictionary<NSString *, id> *)imageEnhancePreview:(BOOL)enhanced maxSide:(uint32_t)maxSide {
    auto* e = self.engine;
    aurea::ImagePixels px;
    if (!e || !e->image_enhance_preview(enhanced == YES, maxSide, px)) return @{};
    return @{@"width": @(px.width), @"height": @(px.height),
             @"rgba": [NSData dataWithBytes:px.rgba.data() length:px.rgba.size()]};
}

- (int32_t)imageEnhanceApply:(float)amount {
    if (auto* e = self.engine) return e->image_enhance_apply(std::isfinite(amount) ? std::clamp(amount, 0.0f, 1.0f) : 1.0f).raw();
    return static_cast<int32_t>(aurea::Errc::InvalidState);
}

- (void)imageEnhanceDiscard {
    if (auto* e = self.engine) e->image_enhance_discard();
}

- (NSArray<NSNumber *> *)rotoStatusForEffect:(uint32_t)effectId layer:(long long)layerId {
    // [propagados, total, propagando, falhou, traços aqui, traços total,
    //  quadro atual pronto, quadros do clipe prontos, quadros do clipe, há traços, válido]
    long long v[11]{};
    if (auto* e = self.engine) {
        aurea::i64 st[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        aurea::u32 info[2]{};
        v[10] = e->roto_status(static_cast<aurea::u64>(layerId), effectId, st, info);
        v[0] = st[0]; v[1] = st[1]; v[2] = st[2]; v[3] = st[3]; v[4] = info[0]; v[5] = info[1];
        v[6] = st[4]; v[7] = st[5]; v[8] = st[6]; v[9] = st[7];
    }
    return @[@(v[0]), @(v[1]), @(v[2]), @(v[3]), @(v[4]), @(v[5]), @(v[6]), @(v[7]), @(v[8]), @(v[9]), @(v[10])];
}

- (int32_t)bgRemoveApplyForLayer:(long long)layerId {
    if (auto* e = self.engine) return e->bg_remove_apply(static_cast<aurea::u64>(layerId));
    return -1;
}

- (BOOL)bgRemoveAnalyzeEffect:(uint32_t)effectId layer:(long long)layerId {
    if (auto* e = self.engine) return e->bg_remove_analyze(static_cast<aurea::u64>(layerId), effectId) ? YES : NO;
    return NO;
}

- (void)bgRemoveCancel {
    if (auto* e = self.engine) e->bg_remove_cancel();
}

- (NSArray<NSNumber *> *)bgRemoveStatusForEffect:(uint32_t)effectId layer:(long long)layerId {
    long long v[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
    if (auto* e = self.engine) {
        aurea::i64 st[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        if (e->bg_remove_status(static_cast<aurea::u64>(layerId), effectId, st)) {
            for (int i = 0; i < 8; ++i) v[i] = st[i];
            v[8] = 1;
        }
    }
    return @[@(v[0]), @(v[1]), @(v[2]), @(v[3]), @(v[4]), @(v[5]), @(v[6]), @(v[7]), @(v[8])];
}

// --- Headbop (0.5.2) ---------------------------------------------------------
- (BOOL)headbopBeginEffect:(uint32_t)effectId layer:(long long)layerId {
    if (auto* e = self.engine) return e->headbop_begin(static_cast<aurea::u64>(layerId), effectId) ? YES : NO;
    return NO;
}
- (BOOL)headbopPushFrames:(NSData *)data frames:(int32_t)frames aspect:(float)aspect {
    auto* e = self.engine;
    if (!e || !data || frames <= 0) return NO;
    const NSUInteger fit = data.length / (sizeof(float) * (2 + 33 * 4));
    const auto count = static_cast<aurea::u32>(std::min<NSUInteger>(fit, static_cast<NSUInteger>(frames)));
    return count > 0 && e->headbop_push_frames(static_cast<const float*>(data.bytes), count, aspect);
}
- (BOOL)headbopAnalyze {
    if (auto* e = self.engine) return e->headbop_analyze() ? YES : NO;
    return NO;
}
- (void)headbopCancel {
    if (auto* e = self.engine) e->headbop_cancel();
}
- (NSArray<NSNumber *> *)headbopStatusForEffect:(uint32_t)effectId layer:(long long)layerId {
    long long v[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
    if (auto* e = self.engine) {
        aurea::i64 st[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        if (e->headbop_status(static_cast<aurea::u64>(layerId), effectId, st)) {
            for (int i = 0; i < 8; ++i) v[i] = st[i];
            v[8] = 1;
        }
    }
    return @[@(v[0]), @(v[1]), @(v[2]), @(v[3]), @(v[4]), @(v[5]), @(v[6]), @(v[7]), @(v[8])];
}
- (BOOL)headbopSetTaps:(NSArray<NSNumber *> *)times effect:(uint32_t)effectId layer:(long long)layerId {
    auto* e = self.engine;
    if (!e || times.count < 2) return NO;
    std::vector<double> t;
    t.reserve(times.count);
    for (NSNumber* n in times) t.push_back(n.doubleValue);
    return e->headbop_set_taps(static_cast<aurea::u64>(layerId), effectId, t.data(), static_cast<aurea::u32>(t.size())) ? YES : NO;
}
- (int32_t)headbopBakeEffect:(uint32_t)effectId layer:(long long)layerId {
    if (auto* e = self.engine) return e->headbop_bake(static_cast<aurea::u64>(layerId), effectId);
    return -1;
}

- (BOOL)bgRemoveNativeAvailable {
    return aurea::Engine::bg_remove_native_available() ? YES : NO;
}

- (BOOL)applyEffectPreset:(uint32_t)preset effect:(uint32_t)effectId forLayer:(long long)layerId {
    if (auto* e = self.engine) return e->apply_effect_preset(static_cast<aurea::u64>(layerId), effectId, preset) ? YES : NO;
    return NO;
}
- (int32_t)ensureColorGradeForLayer:(long long)layerId role:(uint32_t)role {
    auto* e = self.engine;
    if (!e) return -1;
    const aurea::u32 id = e->ensure_color_grade(static_cast<aurea::u64>(layerId), role);
    return id == aurea::kInvalidIndex ? -1 : static_cast<int32_t>(id);
}
- (BOOL)applyColorLook:(int32_t)look effect:(uint32_t)effectId forLayer:(long long)layerId {
    if (auto* e = self.engine) return e->apply_color_look(static_cast<aurea::u64>(layerId), effectId, look) ? YES : NO;
    return NO;
}
- (BOOL)resetColorGradeEffect:(uint32_t)effectId forLayer:(long long)layerId {
    if (auto* e = self.engine) return e->reset_color_grade(static_cast<aurea::u64>(layerId), effectId) ? YES : NO;
    return NO;
}
- (nullable NSDictionary<NSString *, id> *)colorLookThumbnails:(uint32_t)maxDim {
    auto* e = self.engine;
    if (!e) return nil;
    std::vector<aurea::u8> rgba;
    aurea::u32 w = 0, h = 0, n = 0;
    if (!e->render_color_looks(maxDim, rgba, w, h, n).ok() || !w || !h || !n) return nil;
    return @{@"width": @(w), @"height": @(h), @"count": @(n),
             @"data": [NSData dataWithBytes:rgba.data() length:rgba.size()]};
}
- (nullable NSDictionary<NSString *, id> *)colorScopes:(uint32_t)maxDim {
    auto* e = self.engine;
    if (!e) return nil;
    aurea::Engine::Scopes s;
    if (!e->compute_scopes(maxDim, s).ok()) return nil;
    NSMutableArray<NSNumber *>* hist = [NSMutableArray arrayWithCapacity:s.histogram.size()];
    for (aurea::u32 v : s.histogram) [hist addObject:@(v)];
    return @{@"width": @(s.width), @"height": @(s.height), @"columns": @(s.columns), @"histogram": hist,
             @"waveform": [NSData dataWithBytes:s.waveform.data() length:s.waveform.size() * 2],
             @"parade": [NSData dataWithBytes:s.parade.data() length:s.parade.size() * 2],
             @"vectorscope": [NSData dataWithBytes:s.vectorscope.data() length:s.vectorscope.size() * 2]};
}
- (BOOL)setGroupCameraPassThrough:(BOOL)on forLayer:(long long)layerId {
    if (auto* e = self.engine) return e->set_group_camera_pass_through(static_cast<aurea::u64>(layerId), on != NO);
    return NO;
}
- (int32_t)groupCameraPassThrough:(long long)layerId {
    if (auto* e = self.engine) return e->query_group_camera_pass_through(static_cast<aurea::u64>(layerId));
    return -1;
}
- (BOOL)setLayerAcceptsLights:(BOOL)on forLayer:(long long)layerId {
    if (auto* e = self.engine) return e->set_layer_accepts_lights(static_cast<aurea::u64>(layerId), on != NO);
    return NO;
}
- (void)setContentBoundedPlayback:(BOOL)on {
    if (auto* e = self.engine) e->set_content_bounded_playback(on != NO);
}
- (long long)navigationEnd {
    if (auto* e = self.engine) return e->query_navigation_end();
    return 0;
}
- (BOOL)setLayer3D:(BOOL)on forLayer:(long long)layerId {
    if (auto* e = self.engine) return e->set_layer_3d(static_cast<aurea::u64>(layerId), on != NO);
    return NO;
}
- (BOOL)enableLayer3D:(long long)layerId {
    if (auto* e = self.engine) return e->enable_layer_3d(static_cast<aurea::u64>(layerId));
    return NO;
}
- (int32_t)layerAcceptsLights:(long long)layerId {
    if (auto* e = self.engine) return e->query_layer_accepts_lights(static_cast<aurea::u64>(layerId));
    return -1;
}
- (NSString*)addLayers:(NSArray<NSNumber*>*)layerIds toGroup:(long long)groupId {
    auto* e = self.engine;
    if (!e) return @"motor indisponivel";
    std::vector<aurea::u64> ids;
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    std::string why;
    const aurea::Result<aurea::u32> r = e->add_layers_to_group(ids.data(), static_cast<aurea::u32>(ids.size()), static_cast<aurea::u64>(groupId), &why);
    if (r.ok()) return @"";
    return to_ns(why.empty() ? std::string("nao deu para agrupar") : why);
}
- (NSString*)removeLayerFromGroup:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @"motor indisponivel";
    std::string why;
    const aurea::Result<aurea::u64> r = e->remove_layer_from_group(static_cast<aurea::u64>(layerId), &why);
    if (r.ok()) return @"";
    return to_ns(why.empty() ? std::string("nao deu para tirar do grupo") : why);
}
- (NSArray<NSNumber*>*)textStyle:(long long)layerId {
    auto* e = self.engine;
    // 21: ordem preenchimento/contorno (v70); 22: mistura entre caracteres.
    float values[22]{};
    if (!e || !e->query_text_style(layerId, values, 22)) return @[];
    return floats_to_array(values, 22);
}
- (BOOL)setTextStyle:(long long)layerId values:(NSArray<NSNumber*>*)values {
    auto* e = self.engine;
    if (!e || (values.count != 18 && values.count != 20 && values.count != 21 && values.count != 22)) return NO;
    float raw[22]{};
    for (NSUInteger i = 0; i < values.count; ++i) raw[i] = values[i].floatValue;
    return e->set_text_style(layerId, raw, static_cast<u32>(values.count));
}

- (BOOL)setPositionTangents:(long long)layerId time:(long long)time values:(NSArray<NSNumber*>*)values {
    auto* e = self.engine;
    if (!e || values.count < 6) return NO;
    float v[6]{};
    for (NSUInteger i = 0; i < 6; ++i) v[i] = values[i].floatValue;
    return e->set_position_tangents(layerId, time, v);
}
- (NSArray<NSNumber*>*)motionSculpt:(long long)layerId samples:(NSArray<NSNumber*>*)samples options:(NSArray<NSNumber*>*)options {
    auto* e = self.engine;
    if (!e || samples.count < 6 || samples.count % 3 != 0 || options.count < aurea::Engine::kMotionSculptLegacyOptions) return @[];
    std::vector<double> s(samples.count), o(options.count);
    for (NSUInteger i = 0; i < samples.count; ++i) s[i] = samples[i].doubleValue;
    for (NSUInteger i = 0; i < options.count; ++i) o[i] = options[i].doubleValue;
    std::vector<float> buf(2 + 2 * 1200 + 3 * 128);
    const uint32_t n = e->motion_sculpt(layerId, s.data(), static_cast<uint32_t>(samples.count / 3), o.data(),
                                        static_cast<uint32_t>(o.size()), buf.data(), static_cast<uint32_t>(buf.size()));
    if (n <= 2 || n > buf.size()) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:n];
    for (uint32_t i = 0; i < n; ++i) [out addObject:@(buf[i])];
    return out;
}
- (NSArray<NSNumber*>*)motionSculptTake:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    constexpr uint32_t kO = aurea::Engine::kMotionSculptOptions;
    double o[kO]{};
    const uint32_t n = e->motion_sculpt_take(layerId, o, kO, nullptr, 0);
    if (n < 6) return @[];
    std::vector<double> s(n);
    uint32_t parts = 0;
    if (e->motion_sculpt_take(layerId, o, kO, s.data(), n, &parts) != n) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:1 + kO + n];
    [out addObject:@(parts)];
    for (uint32_t i = 0; i < kO; ++i) [out addObject:@(o[i])];
    for (uint32_t i = 0; i < n; ++i) [out addObject:@(s[i])];
    return out;
}
- (NSArray<NSNumber*>*)cameraSculptSample:(long long)layerId first:(long long)first x:(float)x y:(float)y {
    auto* e = self.engine;
    double angles[2]{};
    if (!e || !e->camera_sculpt_sample(layerId, first, x, y, angles)) return @[];
    return @[@(angles[0]), @(angles[1])];
}
- (NSArray<NSNumber*>*)cameraSculptOverlay:(long long)layerId first:(long long)first frames:(long long)frames samples:(NSArray<NSNumber*>*)samples orbitRange:(float)orbitRange intensity:(float)intensity showKeyedPath:(BOOL)showKeyedPath {
    auto* e = self.engine;
    if (!e || samples.count % 3 != 0 || samples.count > 512 * 3) return @[];
    std::vector<double> packed(samples.count);
    for (NSUInteger i = 0; i < samples.count; ++i) packed[i] = samples[i].doubleValue;
    float projected[5 + 512 * 2]{};
    const uint32_t count = e->camera_sculpt_overlay(layerId, first, frames, packed.data(),
        static_cast<uint32_t>(packed.size() / 3), orbitRange, intensity, showKeyedPath, projected, 5 + 512 * 2);
    if (count < 5 || count > 5 + 512 * 2) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:count];
    for (uint32_t i = 0; i < count; ++i) [out addObject:@(projected[i])];
    return out;
}
- (NSArray<NSNumber*>*)positionPath:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @[];
    std::vector<float> buf(2 + 600 * 2 + 256 * 7);
    const uint32_t n = e->query_position_path(layerId, buf.data(), static_cast<uint32_t>(buf.size()));
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:n];
    for (uint32_t i = 0; i < n; ++i) [out addObject:@(buf[i])];
    return out;
}
- (BOOL)setLayerMediaLoop:(long long)layerId on:(BOOL)on {
    auto* e = self.engine;
    return e && e->set_layer_media_loop(layerId, on);
}
- (NSArray<NSNumber*>*)textDynamic:(long long)layerId {
    auto* e = self.engine;
    double v[aurea::kTextDynamicValues]{};
    if (!e || !e->query_text_dynamic(layerId, v)) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:aurea::kTextDynamicValues];
    for (double x : v) [out addObject:@(x)];
    return out;
}
- (BOOL)setTextDynamic:(long long)layerId values:(NSArray<NSNumber*>*)values {
    auto* e = self.engine;
    if (!e || values.count < aurea::kTextDynamicValues) return NO;
    double raw[aurea::kTextDynamicValues]{};
    for (NSUInteger i = 0; i < aurea::kTextDynamicValues; ++i) raw[i] = values[i].doubleValue;
    return e->set_text_dynamic(layerId, raw);
}
- (NSArray<NSNumber*>*)textTexture:(long long)layerId {
    auto* e = self.engine;
    float v[aurea::kTextTextureValues + 1]{};
    if (!e || !e->query_text_texture(layerId, v, aurea::kTextTextureValues + 1)) return @[];
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:aurea::kTextTextureValues + 1];
    for (float x : v) [out addObject:@(x)];
    return out;
}
- (BOOL)setTextTexture:(long long)layerId values:(NSArray<NSNumber*>*)values {
    auto* e = self.engine;
    if (!e || values.count < aurea::kTextTextureValues) return NO;
    float raw[aurea::kTextTextureValues]{};
    for (NSUInteger i = 0; i < aurea::kTextTextureValues; ++i) raw[i] = values[i].floatValue;
    return e->set_text_texture(layerId, raw, aurea::kTextTextureValues);
}
- (BOOL)setTextTextureImage:(long long)layerId path:(NSString*)path {
    auto* e = self.engine;
    return e && path.length && e->set_text_texture_image(layerId, path.UTF8String).ok();
}

- (void)setLayer:(long long)layerId fadeIn:(int32_t)frames {
    if (auto c = _batch.add(CommandType::AudioSetFadeIn)) {
        c->audio_fade.layer = layer_of(layerId);
        c->audio_fade.duration = aurea::FrameIndex{frames};
    }
    [self flush];
}

- (void)setLayer:(long long)layerId fadeOut:(int32_t)frames {
    if (auto c = _batch.add(CommandType::AudioSetFadeOut)) {
        c->audio_fade.layer = layer_of(layerId);
        c->audio_fade.duration = aurea::FrameIndex{frames};
    }
    [self flush];
}

- (void)setLayer:(long long)layerId speed:(float)speed {
    if (auto c = _batch.add(CommandType::LayerSetSpeed)) {
        c->audio_gain.layer = layer_of(layerId);
        c->audio_gain.gain = speed;
    }
    [self flush];
}

- (void)setLayer:(long long)layerId reversed:(BOOL)reversed {
    if (auto c = _batch.add(CommandType::LayerSetReversed)) {
        c->audio_flag.layer = layer_of(layerId);
        c->audio_flag.flag = reversed != NO;
    }
    [self flush];
}

// =============================================================================
// Pré-composição (agrupar / desagrupar)
// =============================================================================
- (long long)precomposeLayers:(NSArray<NSNumber*>*)layerIds name:(NSString*)name {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    if (ids.empty()) return -static_cast<long long>(aurea::Errc::InvalidArgument);
    const std::string label = to_std(name);
    const aurea::Result<aurea::u64> r = e->precompose(ids.data(), static_cast<aurea::u32>(ids.size()),
                                                     label.empty() ? nullptr : label.c_str());
    if (!r.ok()) return -static_cast<long long>(r.status().code());
    return static_cast<long long>(*r);
}

- (long long)groupAndMask:(NSArray<NSNumber*>*)layerIds exclude:(BOOL)exclude name:(NSString*)name {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    const std::string label = to_std(name);
    const auto result = e->group_and_mask(ids.data(), static_cast<aurea::u32>(ids.size()), exclude != NO,
                                         label.empty() ? nullptr : label.c_str());
    return result.ok() ? static_cast<long long>(*result) : -static_cast<long long>(result.status().code());
}

- (BOOL)canGroupAndMask:(NSArray<NSNumber*>*)layerIds {
    auto* e = self.engine;
    if (!e) return NO;
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    return e->can_group_and_mask(ids.data(), static_cast<aurea::u32>(ids.size())) ? YES : NO;
}

- (nullable NSDictionary<NSString*, NSNumber*>*)keyframeNavigation:(long long)layerId property:(uint32_t)property
        effect:(uint32_t)effect param:(uint32_t)param compositionFrame:(long long)compositionFrame {
    auto* e = self.engine;
    aurea::Engine::KeyframeNavigation result{};
    if (!e || !e->query_keyframe_navigation(static_cast<aurea::u64>(layerId), property, effect, param,
                                           static_cast<aurea::i64>(compositionFrame), result)) return nil;
    return @{ @"visibleCount": @(result.visibleCount), @"flags": @(result.flags),
              @"localFrame": @(result.localFrame), @"previousFrame": @(result.previousFrame),
              @"nextFrame": @(result.nextFrame), @"segmentStart": @(result.segmentStart),
              @"segmentEnd": @(result.segmentEnd) };
}

- (nullable NSNumber*)timelineNavigation:(long long)layerId compositionFrame:(long long)compositionFrame
        direction:(int32_t)direction {
    auto* e = self.engine;
    aurea::i64 target = 0;
    if (!e || !e->query_timeline_navigation(static_cast<aurea::u64>(layerId),
            static_cast<aurea::i64>(compositionFrame), direction, target)) return nil;
    return @(target);
}

- (BOOL)seekTimelineEvent:(long long)compositionFrame {
    auto* e = self.engine;
    return e && e->seek_timeline_event(static_cast<aurea::i64>(compositionFrame));
}

- (NSString*)ungroupPrecomp:(long long)layerId {
    auto* e = self.engine;
    if (!e) return @"motor indisponivel";
    std::string why;
    const aurea::Result<aurea::u32> r = e->ungroup_precomp(static_cast<aurea::u64>(layerId), &why);
    if (r.ok()) return @"";
    return to_ns(why.empty() ? std::string("nao deu para desagrupar") : why);
}

// Bug #6: vários grupos num passo de desfazer (par do nativeUngroupPrecomps).
- (NSString*)ungroupPrecomps:(NSArray<NSNumber*>*)layerIds {
    return [self ungroupPrecomps:layerIds effectsToAdjustment:NO];
}

+ (NSString*)ungroupEffectsReason {
    return @(aurea::Engine::kUngroupEffectsReason);
}

- (NSString*)ungroupPrecomps:(NSArray<NSNumber*>*)layerIds effectsToAdjustment:(BOOL)effectsToAdjustment {
    auto* e = self.engine;
    if (!e) return @"motor indisponivel";
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    std::string why;
    const aurea::Result<aurea::u32> r = e->ungroup_precomps(ids.data(), static_cast<aurea::u32>(ids.size()), &why,
                                                            effectsToAdjustment == YES);
    if (r.ok() && why.empty()) return @"";
    return to_ns(why.empty() ? std::string("nao deu para desagrupar") : why);
}

- (void)setTimeRemap:(BOOL)on forLayer:(long long)layerId {
    if (auto* e = self.engine) (void)e->set_time_remap(static_cast<aurea::u64>(layerId), on != NO);
}

- (void)applySpeedRamp:(uint32_t)preset forLayer:(long long)layerId {
    if (auto* e = self.engine) (void)e->apply_speed_ramp(static_cast<aurea::u64>(layerId), preset);
}

- (void)setEchoForLayer:(long long)layerId count:(uint32_t)count delay:(float)delay decay:(float)decay {
    if (auto* e = self.engine) (void)e->set_echo(static_cast<aurea::u64>(layerId), count, delay, decay);
}

- (void)setRgbTimeForLayer:(long long)layerId delay:(float)delay {
    if (auto* e = self.engine) (void)e->set_rgb_time(static_cast<aurea::u64>(layerId), delay);
}

- (void)setMotionBlur:(BOOL)on forLayer:(long long)layerId {
    if (auto* e = self.engine) (void)e->set_motion_blur(static_cast<aurea::u64>(layerId), on != NO);
}

- (void)setTransitionForLayer:(long long)layerId out:(BOOL)out type:(uint32_t)type frames:(uint32_t)frames {
    if (auto* e = self.engine) {
        (void)e->set_transition(static_cast<aurea::u64>(layerId), out != NO, type, frames);
    }
}

- (BOOL)setTrackMatteForLayer:(long long)layerId matte:(long long)matteLayerId mode:(uint32_t)mode {
    auto* e = self.engine;
    return e && e->set_track_matte(static_cast<aurea::u64>(layerId), static_cast<aurea::u64>(matteLayerId), mode);
}

- (void)setFrameBlendForLayer:(long long)layerId mode:(uint32_t)mode {
    if (auto* e = self.engine) (void)e->set_frame_blend(static_cast<aurea::u64>(layerId), mode);
}

- (BOOL)reverseTimeRemapForLayer:(long long)layerId {
    auto* e = self.engine;
    return e && e->reverse_time_remap(static_cast<aurea::u64>(layerId)) ? YES : NO;
}

- (void)setKeepPitchForLayer:(long long)layerId on:(BOOL)on {
    if (auto* e = self.engine) (void)e->set_keep_pitch(static_cast<aurea::u64>(layerId), on != NO);
}

- (void)setVectorBlurForLayer:(long long)layerId amount:(float)amount {
    if (auto* e = self.engine) (void)e->set_vector_blur(static_cast<aurea::u64>(layerId), amount);
}

- (int64_t)markBeatLive {
    auto* e = self.engine;
    return e ? e->mark_beat_live() : -1;
}

- (void)toggleMarker:(int64_t)frame {
    if (auto* e = self.engine) (void)e->toggle_marker(frame);
}

- (NSArray<NSNumber*>*)markers {
    auto* e = self.engine;
    if (!e) return @[];
    std::vector<i64> raw(3 * 32);
    u32 total = e->query_markers(raw.data(), 32);
    if (total > 32) {
        raw.assign(static_cast<usize>(total) * 3, 0);
        total = e->query_markers(raw.data(), total);
    }
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:static_cast<NSUInteger>(total) * 3];
    for (u32 i = 0; i < total * 3; ++i) [out addObject:@(raw[i])];
    return out;
}

- (BOOL)editMarker:(int64_t)from to:(int64_t)to color:(uint32_t)color label:(NSString*)label {
    if (auto* e = self.engine) return e->edit_marker(from, to, color, to_std(label));
    return NO;
}

- (BOOL)deleteMarker:(int64_t)frame {
    if (auto* e = self.engine) return e->delete_marker(frame);
    return NO;
}

- (NSString*)markerLabel:(int64_t)frame {
    if (auto* e = self.engine) return to_ns(e->marker_label(frame));
    return @"";
}

// --- Timeline do AE (EngineAeTimeline.cpp) ------------------------------------
- (BOOL)editMarkerEx:(int64_t)from to:(int64_t)to color:(uint32_t)color label:(NSString*)label
            duration:(int64_t)duration comment:(NSString*)comment {
    if (auto* e = self.engine) return e->edit_marker_ex(from, to, color, to_std(label), duration, to_std(comment));
    return NO;
}

- (NSDictionary<NSString*, id>*)markerDetails:(int64_t)frame {
    auto* e = self.engine;
    i64 duration = 0;
    std::string comment;
    if (!e || !e->marker_details(frame, duration, comment)) return nil;
    return @{@"duration": @(duration), @"comment": to_ns(comment)};
}

- (BOOL)editLayerMarker:(long long)layerId from:(int64_t)from to:(int64_t)to color:(uint32_t)color label:(NSString*)label
               duration:(int64_t)duration comment:(NSString*)comment {
    if (auto* e = self.engine)
        return e->edit_layer_marker(static_cast<u64>(layerId), from, to, color, to_std(label), duration, to_std(comment));
    return NO;
}

- (BOOL)moveLayerMarker:(long long)layerId from:(int64_t)from to:(int64_t)to {
    if (auto* e = self.engine) return e->move_layer_marker(static_cast<u64>(layerId), from, to);
    return NO;
}

- (BOOL)deleteLayerMarker:(long long)layerId frame:(int64_t)frame {
    if (auto* e = self.engine) return e->delete_layer_marker(static_cast<u64>(layerId), frame);
    return NO;
}

- (NSArray<NSNumber*>*)allLayerMarkers {
    auto* e = self.engine;
    if (!e) return @[];
    std::vector<i64> raw(4 * 32);
    u32 total = e->query_all_layer_markers(raw.data(), 32);
    if (total > 32) {
        raw.assign(static_cast<usize>(total) * 4, 0);
        total = e->query_all_layer_markers(raw.data(), total);
    }
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:static_cast<NSUInteger>(total) * 4];
    for (u32 i = 0; i < total * 4 && i < raw.size(); ++i) [out addObject:@(raw[i])];
    return out;
}

- (NSArray<NSString*>*)layerMarkerText:(long long)layerId frame:(int64_t)frame {
    auto* e = self.engine;
    std::string label, comment;
    if (!e || !e->layer_marker_text(static_cast<u64>(layerId), frame, label, comment)) return nil;
    return @[to_ns(label), to_ns(comment)];
}

- (uint32_t)scaleKeyframeSelection:(long long)layerId references:(NSArray<NSNumber*>*)references anchor:(int64_t)anchor
                            factor:(double)factor {
    auto* e = self.engine;
    if (!e || references.count == 0 || references.count % 4 != 0 || references.count > 16384 * 4) return 0;
    std::vector<i64> refs;
    refs.reserve(references.count);
    for (NSNumber* value in references) refs.push_back(value.longLongValue);
    return e->scale_keyframe_selection(static_cast<u64>(layerId), refs.data(), static_cast<u32>(refs.size() / 4), anchor, factor);
}

- (uint32_t)easeKeyframeSelection:(long long)layerId references:(NSArray<NSNumber*>*)references mode:(uint32_t)mode {
    auto* e = self.engine;
    if (!e || references.count == 0 || references.count % 4 != 0 || references.count > 16384 * 4) return 0;
    std::vector<i64> refs;
    refs.reserve(references.count);
    for (NSNumber* value in references) refs.push_back(value.longLongValue);
    return e->ease_keyframe_selection(static_cast<u64>(layerId), refs.data(), static_cast<u32>(refs.size() / 4), mode);
}

- (BOOL)setWorkAreaStart:(int64_t)start end:(int64_t)end {
    if (auto* e = self.engine) return e->set_work_area(start, end);
    return NO;
}

- (NSArray<NSNumber*>*)workArea {
    auto* e = self.engine;
    i64 in = 0, out = 0;
    if (!e || !e->query_work_area(in, out)) return nil;
    return @[@(in), @(out)];
}

- (BOOL)trimToWorkArea {
    if (auto* e = self.engine) return e->trim_composition_to_work_area();
    return NO;
}

- (void)setExportWorkAreaOnly:(BOOL)on {
    if (auto* e = self.engine) e->set_export_work_area_only(on == YES);
}

- (uint32_t)alignLayers:(NSArray<NSNumber*>*)layerIds mode:(uint32_t)mode {
    auto* e = self.engine;
    if (!e || layerIds.count == 0) return 0;
    std::vector<u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<u64>(n.longLongValue));
    return e->align_layers(ids.data(), static_cast<u32>(ids.size()), mode);
}

// =============================================================================
// Imagens (miniatura / captura / prévia de efeito)
// =============================================================================
- (NSData*)thumbnailForLayer:(long long)layerId frame:(int32_t)frame
                      height:(uint32_t)height outWidth:(uint32_t*)outWidth {
    auto* e = self.engine;
    if (!e || height == 0) return nil;
    if (height > 512) return nil;
    aurea::bridge::LayerDetailPOD detail{};
    if (!e->query_layer_detail(layerId, detail) || detail.sourceHeight == 0) return nil;
    // A largura segue a mídia, inclusive vídeos horizontais e panoramas.
    const auto widthHint = std::max<usize>(1, static_cast<usize>(std::ceil(static_cast<double>(height) * detail.sourceWidth / detail.sourceHeight)));
    const usize capacity = widthHint * height * 4;
    if (capacity > 64 * 1024 * 1024) return nil;
    // 0.5.3: sem lançar (este arquivo é -fno-exceptions): sem memória, sem miniatura.
    std::vector<u8> pixels;
    if (!aurea::try_resize_bytes(pixels, capacity)) return nil;
    u32 width = 0;
    const u32 bytes = e->query_thumbnail(static_cast<aurea::u64>(layerId), frame, height,
                                         pixels.data(), static_cast<u32>(capacity), &width);
    if (bytes == 0) return nil;
    if (outWidth) *outWidth = width;
    return [NSData dataWithBytes:pixels.data() length:bytes];
}

- (NSData*)captureFrame:(uint32_t)maxDim outWidth:(uint32_t*)outWidth outHeight:(uint32_t*)outHeight {
    auto* e = self.engine;
#if DEBUG
    _lastCaptureDiagnostics = @{ @"attempted": @YES, @"ok": @NO,
        @"detail": e ? @"dimensao de captura invalida" : @"motor indisponivel" };
#endif
    if (!e || maxDim == 0) return nil;
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    const aurea::Status result = e->capture_frame_rgba(maxDim, rgba, w, h);
#if DEBUG
    _lastCaptureDiagnostics = @{ @"attempted": @YES, @"ok": @(result.ok() && !rgba.empty()),
        @"status": @(static_cast<int32_t>(result.code())),
        @"message": to_ns(std::string(result.message())), @"detail": to_ns(std::string(result.detail())),
        @"width": @(w), @"height": @(h), @"bytes": @(rgba.size()) };
#endif
    if (!result.ok() || rgba.empty()) return nil;
    if (outWidth) *outWidth = w;
    if (outHeight) *outHeight = h;
    return [NSData dataWithBytes:rgba.data() length:rgba.size()];
}

- (NSData*)capturePreviewFrame:(uint32_t)maxDim outWidth:(uint32_t*)outWidth outHeight:(uint32_t*)outHeight {
    auto* e = self.engine;
    if (!e || maxDim == 0) return nil;
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    const aurea::Status result = e->capture_preview_frame_rgba(maxDim, rgba, w, h);
#if DEBUG
    _lastCaptureDiagnostics = @{ @"attempted": @YES, @"previewQuality": @YES,
        @"ok": @(result.ok() && !rgba.empty()), @"status": @(static_cast<int32_t>(result.code())),
        @"message": to_ns(std::string(result.message())), @"detail": to_ns(std::string(result.detail())),
        @"width": @(w), @"height": @(h), @"bytes": @(rgba.size()) };
#endif
    if (!result.ok() || rgba.empty()) return nil;
    if (outWidth) *outWidth = w;
    if (outHeight) *outHeight = h;
    return [NSData dataWithBytes:rgba.data() length:rgba.size()];
}

- (NSData*)captureEyedropperFrame:(uint32_t)maxDim skipLayer:(long long)layerId skipEffect:(int32_t)effectId
                          outWidth:(uint32_t*)outWidth outHeight:(uint32_t*)outHeight {
    auto* e = self.engine;
    if (!e || maxDim == 0) return nil;
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    const u32 effect = effectId < 0 ? aurea::kInvalidIndex : static_cast<u32>(effectId);
    const aurea::Status result = e->capture_eyedropper_frame_rgba(maxDim, static_cast<u64>(layerId), effect, rgba, w, h);
    if (!result.ok() || rgba.empty()) return nil;
    if (outWidth) *outWidth = w;
    if (outHeight) *outHeight = h;
    return [NSData dataWithBytes:rgba.data() length:rgba.size()];
}

- (NSArray<NSNumber*>*)sampleCompositionColorAtX:(float)x y:(float)y skipLayer:(long long)layerId
                                        skipEffect:(int32_t)effectId {
    auto* e = self.engine;
    if (!e) return @[];
    float rgba[4] = {};
    const u32 effect = effectId < 0 ? aurea::kInvalidIndex : static_cast<u32>(effectId);
    if (!e->sample_composition_color(x, y, static_cast<u64>(layerId), effect, rgba).ok()) return @[];
    return @[@(rgba[0]), @(rgba[1]), @(rgba[2]), @(rgba[3])];
}

- (NSData*)effectPreview:(uint32_t)typeId width:(uint32_t)width height:(uint32_t)height outSize:(CGSize*)outSize {
    auto* e = self.engine;
    if (!e || width == 0 || height == 0) return nil;
    std::vector<u8> rgba;
    u32 w = 0, h = 0;
    if (!e->render_effect_preview(typeId, width, height, rgba, w, h).ok() || rgba.empty()) return nil;
    if (outSize) *outSize = CGSizeMake(w, h);
    return [NSData dataWithBytes:rgba.data() length:rgba.size()];
}

- (NSData*)effectPreviewSequence:(uint32_t)typeId width:(uint32_t)width height:(uint32_t)height
                          frames:(uint32_t)frames scene:(uint32_t)scene
                        outWidth:(uint32_t*)outWidth outHeight:(uint32_t*)outHeight
                       outFrames:(uint32_t*)outFrames status:(int32_t*)status {
    auto* e = self.engine;
    if (status) *status = static_cast<int32_t>(aurea::Errc::InvalidState);
    if (!e || width == 0 || height == 0 || frames == 0) return nil;
    std::vector<u8> rgba;
    u32 w = 0, h = 0, n = 0;
    const aurea::Status result = e->render_effect_preview_sequence(typeId, width, height, frames, scene, rgba, w, h, n);
    if (status) *status = static_cast<int32_t>(result.code());
    if (!result.ok() || rgba.empty()) return nil;
    if (outWidth) *outWidth = w;
    if (outHeight) *outHeight = h;
    if (outFrames) *outFrames = n;
    return [NSData dataWithBytes:rgba.data() length:rgba.size()];
}

- (BOOL)setEffectPreviewSource:(NSData*)rgba width:(uint32_t)width height:(uint32_t)height {
    auto* e = self.engine;
    if (!e || rgba.length < static_cast<NSUInteger>(width) * height * 4) return NO;
    return e->set_effect_preview_source(static_cast<const u8*>(rgba.bytes), width, height) ? YES : NO;
}

// =============================================================================
// Export
// =============================================================================
+ (NSString*)lastExportEncoderPath {
    char text[640] = {};
    (void)aurea::last_export_encoder_path(text, sizeof(text));
    NSString* path = [NSString stringWithUTF8String:text];
    return path ? path : @"";
}

+ (void)configureExportRungMemory:(NSString*)path identity:(NSString*)identity {
    aurea::configure_export_rung_memory(path ? path.UTF8String : "", identity ? identity.UTF8String : "");
}

+ (NSString*)exportRungMemory {
    char text[2048] = {};
    (void)aurea::export_rung_memory_text(text, sizeof(text));
    NSString* memory = [NSString stringWithUTF8String:text];
    return memory ? memory : @"";
}

+ (uint32_t)exportNextAttempt:(uint32_t)attempt code:(int32_t)code failure:(uint32_t)failure stalled:(BOOL)stalled
                       tooLong:(BOOL)tooLong shortSide:(uint32_t)shortSide fps:(double)fps hevc:(BOOL)hevc
                       upscale:(BOOL)upscale {
    const aurea::ExportRetryKind kind = aurea::export_retry_kind(code, failure, stalled != NO, tooLong != NO);
    aurea::ExportRequestShape shape;
    shape.shortSide = shortSide;
    shape.fps = fps > 0.0 ? fps : 0.0;
    shape.hevc = hevc != NO;
    shape.upscale = upscale != NO;
    // 0.5.2: com a memória das tentativas deste pedido (ExportAttemptLedger,
    // gravada pelo motor): falha determinística no mesmo ponto para a escada.
    return aurea::ExportAttemptLedger::process().next(std::min(attempt, aurea::kExportAttemptMax), kind, shape);
}

+ (uint32_t)exportAttemptShortSide:(uint32_t)attempt requested:(uint32_t)requested {
    return aurea::export_attempt_short_side(std::min(attempt, aurea::kExportAttemptMax), requested);
}

+ (double)exportAttemptFpsCap:(uint32_t)attempt {
    return aurea::export_attempt_plan(std::min(attempt, aurea::kExportAttemptMax)).fpsCap;
}

- (BOOL)startExportTo:(NSString*)path codec:(AureaExportCodec)codec
               height:(uint32_t)height fps:(double)fps
          bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps {
    return [self startExportTo:path codec:codec height:height fps:fps bitrateMbps:bitrateMbps
             audioBitrateKbps:audioBitrateKbps aiUpscale:0];
}

- (BOOL)startExportTo:(NSString*)path codec:(AureaExportCodec)codec
               height:(uint32_t)height fps:(double)fps
          bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps
            aiUpscale:(uint32_t)aiUpscale {
    return [self startExportTo:path codec:codec height:height fps:fps bitrateMbps:bitrateMbps
             audioBitrateKbps:audioBitrateKbps aiUpscale:aiUpscale trimToContent:NO];
}

- (long long)exportDuration:(BOOL)trimToContent {
    auto* e = self.engine;
    return e ? e->query_export_duration(trimToContent != NO) : 0;
}

- (BOOL)startExportTo:(NSString*)path codec:(AureaExportCodec)codec
               height:(uint32_t)height fps:(double)fps
          bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps
            aiUpscale:(uint32_t)aiUpscale trimToContent:(BOOL)trimToContent {
    return [self startExportTo:path codec:codec height:height fps:fps bitrateMbps:bitrateMbps
             audioBitrateKbps:audioBitrateKbps aiUpscale:aiUpscale trimToContent:trimToContent quality:1];
}

- (uint32_t)exportBitrateBps:(uint32_t)width height:(uint32_t)height fps:(double)fps
                       codec:(AureaExportCodec)codec quality:(uint32_t)quality
                  customMbps:(uint32_t)customMbps {
    // Omega adicionar (área 08, P1-9): `quality` 0..2 = fichas antigas; 20..100 = porcentagem.
    return aurea::export_video_bitrate_bps_code(width, height, fps, static_cast<aurea::ExportCodec>(codec),
                                                std::min<uint32_t>(quality, aurea::kExportQualityPercentMax), customMbps);
}

// --- Omega adicionar (área 08): fps da exportação, lote, grupo vazio, projeto -----
+ (uint32_t)exportFpsOption:(uint32_t)fps100 option:(uint32_t)option {
    return aurea::export_fps_option(fps100, option);
}

- (void)beginImportBatch {
    if (auto* e = self.engine) e->begin_import_batch();
}

- (int)endImportBatch:(NSArray<NSNumber*>*)layerIds placement:(uint32_t)placement {
    auto* e = self.engine;
    if (!e) return -static_cast<int>(aurea::Errc::InvalidState);
    std::vector<aurea::u64> ids;
    ids.reserve(layerIds.count);
    for (NSNumber* n in layerIds) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    const auto result = e->end_import_batch(ids.data(), static_cast<aurea::u32>(ids.size()),
        placement == 1 ? aurea::Engine::MediaBatchPlacement::Sequence : aurea::Engine::MediaBatchPlacement::SameStart);
    return result.ok() ? static_cast<int>(*result) : -static_cast<int>(result.status().code());
}

- (int)applyImportTiming:(long long)layerId durationFrames:(int64_t)durationFrames
              sourceInUs:(int64_t)sourceInUs sourceOutUs:(int64_t)sourceOutUs {
    auto* e = self.engine;
    if (!e) return static_cast<int>(aurea::Errc::InvalidState);
    return static_cast<int>(e->apply_import_timing(static_cast<aurea::u64>(layerId), durationFrames, sourceInUs, sourceOutUs).raw());
}

- (long long)addEmptyGroup:(NSString*)name {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const std::string label = to_std(name);
    const auto result = e->add_empty_group(label.empty() ? nullptr : label.c_str());
    return result.ok() ? static_cast<long long>(*result) : -static_cast<long long>(result.status().code());
}

- (long long)insertProjectAsLayer:(NSString*)path name:(NSString*)name {
    auto* e = self.engine;
    if (!e) return -static_cast<long long>(aurea::Errc::InvalidState);
    const std::string file = to_std(path), label = to_std(name);
    const auto result = e->insert_project_as_layer(file.c_str(), label.empty() ? nullptr : label.c_str());
    if (!result.ok()) {
        _lastImportError = to_ns(std::string(result.status().message()));
        return -static_cast<long long>(result.status().code());
    }
    return static_cast<long long>(*result);
}

- (BOOL)startExportTo:(NSString*)path codec:(AureaExportCodec)codec
               height:(uint32_t)height fps:(double)fps
          bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps
            aiUpscale:(uint32_t)aiUpscale trimToContent:(BOOL)trimToContent
              quality:(uint32_t)quality {
    return [self startExportTo:path codec:codec height:height fps:fps bitrateMbps:bitrateMbps
             audioBitrateKbps:audioBitrateKbps aiUpscale:aiUpscale trimToContent:trimToContent quality:quality
                     safeMode:0];
}

- (BOOL)startExportTo:(NSString*)path codec:(AureaExportCodec)codec
               height:(uint32_t)height fps:(double)fps
          bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps
            aiUpscale:(uint32_t)aiUpscale trimToContent:(BOOL)trimToContent
              quality:(uint32_t)quality safeMode:(uint32_t)safeMode {
    return [self startExportCheckedTo:path codec:codec height:height fps:fps bitrateMbps:bitrateMbps
                   audioBitrateKbps:audioBitrateKbps aiUpscale:aiUpscale trimToContent:trimToContent
                           quality:quality safeMode:safeMode] == 0;
}

/// As configurações do export de vídeo pedidas pela tela: a mesma montagem
/// para começar e para perguntar por um checkpoint (a chave tem de bater).
static aurea::ExportSettings video_export_settings(AureaExportCodec codec, uint32_t height, double fps,
                                                   uint32_t bitrateMbps, uint32_t audioBitrateKbps, uint32_t aiUpscale,
                                                   BOOL trimToContent, uint32_t quality, uint32_t safeMode) {
    aurea::ExportSettings settings;
    // `height` é o LADO MENOR pedido; a largura vem da proporção (o motor
    // calcula, e nunca estica).
    settings.height = height;
    settings.fps = fps;
    settings.videoCodec = static_cast<aurea::ExportCodec>(codec);
    settings.videoBitrateMbps = bitrateMbps;
    settings.audioBitrateKbps = audioBitrateKbps;
    settings.aiUpscale = aiUpscale;
    settings.trimToContent = trimToContent != NO;
    // Omega adicionar (área 08, P1-9): 0..2 = fichas antigas; 20..100 = porcentagem (BitratePolicy.hpp).
    settings.quality = std::min<uint32_t>(quality, aurea::kExportQualityPercentMax);
    // O degrau da escada de tentativas (export/ExportAttempts.hpp); 0..2 = o encoder de antes.
    settings.safeMode = std::min<uint32_t>(safeMode, aurea::kExportAttemptMax);
    settings.container = 0;   // MP4, o mesmo do Android
    return settings;
}

- (int32_t)startExportCheckedTo:(NSString*)path codec:(AureaExportCodec)codec
                        height:(uint32_t)height fps:(double)fps
                   bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps
                     aiUpscale:(uint32_t)aiUpscale trimToContent:(BOOL)trimToContent
                       quality:(uint32_t)quality safeMode:(uint32_t)safeMode {
    auto* e = self.engine;
    if (!e) return static_cast<int32_t>(aurea::Errc::InvalidState);
    const aurea::ExportSettings settings = video_export_settings(codec, height, fps, bitrateMbps, audioBitrateKbps,
                                                                 aiUpscale, trimToContent, quality, safeMode);
    const std::string out = to_std(path);
    return e->start_export(settings, out.c_str()).raw();
}

- (nullable NSDictionary<NSString*, NSNumber*>*)exportResumeCandidateCodec:(AureaExportCodec)codec
                        height:(uint32_t)height fps:(double)fps
                   bitrateMbps:(uint32_t)bitrateMbps audioBitrateKbps:(uint32_t)audioBitrateKbps
                     aiUpscale:(uint32_t)aiUpscale trimToContent:(BOOL)trimToContent
                       quality:(uint32_t)quality {
    auto* e = self.engine;
    if (!e) return nil;
    const aurea::ExportSettings settings = video_export_settings(codec, height, fps, bitrateMbps, audioBitrateKbps,
                                                                 aiUpscale, trimToContent, quality, 0);
    const auto found = e->export_resume_candidate(settings);
    if (!found.valid) return nil;
    return @{@"resumeFrame": @(found.resumeFrame), @"totalFrames": @(found.totalFrames), @"safeMode": @(found.safeMode)};
}

- (void)cancelExport {
    if (auto* e = self.engine) (void)e->cancel_export();
}

- (void)pauseExport {
    if (auto* e = self.engine) (void)e->pause_export();
}

- (int32_t)restartExportRecovery:(NSString*)recoveryPath outputPath:(NSString*)outputPath {
    if (auto* e = self.engine) return e->restart_export(recoveryPath.UTF8String, outputPath.UTF8String).raw();
    return static_cast<int32_t>(aurea::Errc::InvalidState);
}

static aurea::ImageExportSettings AureaImageSettings(uint32_t format, uint32_t shortSide, uint32_t maxWidth, double fps,
                                                     BOOL trimToContent) {
    aurea::ImageExportSettings s;
    s.format = static_cast<aurea::ImageExportFormat>(std::min<uint32_t>(format, 3u));   // 3 = WebP (1.2.5)
    s.shortSide = shortSide;
    s.maxWidth = maxWidth;
    s.fps = fps > 0.0 ? fps : 0.0;
    s.trimToContent = trimToContent != NO;
    return s;
}

- (int32_t)startImageExportTo:(NSString*)path format:(uint32_t)format shortSide:(uint32_t)shortSide
                     maxWidth:(uint32_t)maxWidth fps:(double)fps trimToContent:(BOOL)trimToContent {
    auto* e = self.engine;
    if (!e) return static_cast<int32_t>(aurea::Errc::InvalidState);
    const std::string out = to_std(path);
    return e->start_image_export(AureaImageSettings(format, shortSide, maxWidth, fps, trimToContent), out.c_str()).raw();
}

- (nullable NSDictionary<NSString*, NSNumber*>*)imageExportPlan:(uint32_t)format shortSide:(uint32_t)shortSide
                                                        maxWidth:(uint32_t)maxWidth fps:(double)fps
                                                   trimToContent:(BOOL)trimToContent {
    auto* e = self.engine;
    if (!e) return nil;
    const aurea::ImageExportSettings s = AureaImageSettings(format, shortSide, maxWidth, fps, trimToContent);
    const aurea::ImageExportPlan plan = e->query_image_export_plan(s);
    if (plan.width == 0) return nil;
    return @{
        @"width": @(plan.width), @"height": @(plan.height), @"frames": @(plan.frames), @"alpha": @(plan.alpha),
        @"bytes": @(aurea::estimate_image_export_bytes(s.format, plan.width, plan.height, plan.frames, plan.alpha)),
        @"fps": @(plan.fps),
    };
}

// ---- AureaHyper ----------------------------------------------------------
- (NSDictionary<NSString*, id>*)hyperDeviceProfile:(BOOL)remeasure {
    auto* e = self.engine;
    if (!e) return @{};
    const aurea::hyper::DeviceProfile p = e->hyper_device_profile(remeasure == YES);
    auto finite = [](float x) { return std::isfinite(x) ? static_cast<double>(x) : 0.0; };
    return @{
        @"measured": @(p.measured), @"abi64": @(p.abi64), @"freeRamBytes": @(p.freeRamBytes), @"vulkan": @(p.vulkan),
        @"vulkanFp16": @(p.vulkanFp16), @"gles3": @(p.gles3), @"npu": @(p.npu),
        @"turboMsPerFrame": @(finite(p.turboMsPerFrame)), @"liteMsPerTile": @(finite(p.liteMsPerTile)),
        @"thermalAfter": @(finite(p.thermalAfter)), @"defaultPath": @(static_cast<int>(p.defaultPath)),
        @"tile": @(p.tile), @"tileMargin": @(p.tileMargin),
        @"backendNote": [NSString stringWithUTF8String:p.backendNote.c_str()] ?: @"",
    };
}

- (nullable NSArray<NSNumber*>*)hyperEstimate:(NSArray<NSNumber*>*)recipe source:(NSString*)sourcePath {
    auto* e = self.engine;
    aurea::hyper::Recipe r;
    if (!e || !hyper_recipe_from(recipe, r)) return nil;
    const std::string source = to_std(sourcePath);
    const aurea::hyper::Estimate est = e->hyper_estimate(r, source.c_str());
    return @[@(est.seconds[0]), @(est.seconds[1]), @(est.seconds[2]), @(est.seconds[3]), @(est.peakBytes),
             @(est.outputWidth), @(est.outputHeight), @(est.outputFps)];
}

- (NSDictionary<NSString*, id>*)hyperPreviewFrame:(NSArray<NSNumber*>*)recipe source:(NSString*)sourcePath
                                           seconds:(double)seconds path:(int32_t)path {
    auto* e = self.engine;
    aurea::hyper::Recipe r;
    if (!e || !hyper_recipe_from(recipe, r)) return @{@"status": @(static_cast<int32_t>(aurea::Errc::InvalidState))};
    const std::string source = to_std(sourcePath);
    std::vector<uint8_t> before, after;
    uint32_t w = 0, h = 0;
    const aurea::Status s = e->hyper_preview_frame(r, source.c_str(), std::isfinite(seconds) ? std::max(0.0, seconds) : 0.0,
                                                   static_cast<aurea::hyper::Path>(std::clamp<int32_t>(path, 0, 3)),
                                                   before, after, w, h);
    const size_t bytes = static_cast<size_t>(w) * h * 4;
    if (!s.ok() || w == 0 || h == 0 || before.size() < bytes || after.size() < bytes)
        return @{@"status": @(s.ok() ? static_cast<int32_t>(aurea::Errc::DecodeFailed) : s.raw())};
    return @{
        @"status": @0, @"width": @(w), @"height": @(h),
        @"before": [NSData dataWithBytes:before.data() length:bytes],
        @"after": [NSData dataWithBytes:after.data() length:bytes],
    };
}

- (int32_t)startHyperJob:(NSString*)sourcePath recipe:(NSArray<NSNumber*>*)recipe output:(NSString*)outputPath {
    auto* e = self.engine;
    if (!e) return static_cast<int32_t>(aurea::Errc::InvalidState);
    aurea::hyper::Recipe r;
    if (!hyper_recipe_from(recipe, r)) return static_cast<int32_t>(aurea::Errc::InvalidArgument);
    const std::string source = to_std(sourcePath), output = to_std(outputPath);
    return e->start_hyper_job(source.c_str(), r, output.c_str()).raw();
}

- (NSArray<NSNumber*>*)hyperJobSteps {
    auto* e = self.engine;
    if (!e) return @[];
    const aurea::hyper::JobSteps j = e->hyper_job_steps();
    constexpr uint32_t k = aurea::hyper::kStepCount;
    int32_t v[k * 2 + 11]{};
    for (uint32_t i = 0; i < k; ++i) {
        v[i] = !j.present[i] ? 3 : j.done[i] ? 2 : (j.running && static_cast<uint32_t>(j.current) == i ? 1 : 0);
        v[k + 8 + i] = static_cast<int32_t>(j.paths[i]);
    }
    v[k + 0] = j.active ? 1 : 0;
    v[k + 1] = j.running ? 1 : 0;
    v[k + 2] = j.finished ? 1 : 0;
    v[k + 3] = static_cast<int32_t>(j.result);
    v[k + 4] = static_cast<int32_t>(j.pass);
    v[k + 5] = static_cast<int32_t>(j.passCount);
    v[k + 6] = j.audioMuted ? 1 : 0;
    v[k + 7] = static_cast<int32_t>(std::lround(std::clamp(std::isfinite(j.progress) ? j.progress : 0.0f, 0.0f, 1.0f) * 1000.0f));
    v[2 * k + 8] = static_cast<int32_t>(j.outputWidth);
    v[2 * k + 9] = static_cast<int32_t>(j.outputHeight);
    v[2 * k + 10] = static_cast<int32_t>(j.outputFrames);
    NSMutableArray<NSNumber*>* out = [NSMutableArray arrayWithCapacity:k * 2 + 11];
    for (int32_t x : v) [out addObject:@(x)];
    return out;
}

+ (void)hyperSetModelDirectory:(NSString*)path {
    aurea::hyper::set_model_directory(to_std(path));
}

+ (NSArray<NSNumber*>*)hyperFaceStatus {
    return @[@(aurea::hyper::face_detector_available()), @(aurea::hyper::ondemand_model_ready("gfpgan-v1.4"))];
}

+ (BOOL)effectRequiresHyper:(uint32_t)typeId {
    return aurea::hyper::effect_requires_access(typeId) ? YES : NO;
}

+ (BOOL)effectOptionRequiresHyper:(uint32_t)typeId param:(uint32_t)paramIndex value:(float)value {
    return aurea::hyper::effect_option_requires_access(typeId, paramIndex, value) ? YES : NO;
}

+ (BOOL)text3DRequiresHyper {
    return aurea::hyper::text3d_requires_access() ? YES : NO;
}

+ (nullable NSString*)effectProductId:(uint32_t)typeId {
    const char* product = aurea::hyper::effect_product_id(typeId);
    return product ? [NSString stringWithUTF8String:product] : nil;
}

+ (NSString*)text3DProductId {
    return [NSString stringWithUTF8String:aurea::hyper::text3d_product_id()];
}

+ (NSString*)hyperSubscriptionId {
    return [NSString stringWithUTF8String:aurea::hyper::kHyperSubscriptionId];
}

+ (NSArray<NSString*>*)subscriptionProductIds {
    NSMutableArray<NSString*>* out = [NSMutableArray array];
    for (const std::string& id : aurea::hyper::subscription_product_ids()) [out addObject:[NSString stringWithUTF8String:id.c_str()]];
    return out;
}

+ (NSArray<NSString*>*)hyperPlansOnSale {
    NSMutableArray<NSString*>* out = [NSMutableArray array];
    for (const std::string& id : aurea::hyper::hyper_plans_on_sale()) [out addObject:[NSString stringWithUTF8String:id.c_str()]];
    return out;
}

+ (int32_t)hyperAnnualSavingsPercentWeekly:(int64_t)weeklyMicros monthly:(int64_t)monthlyMicros annual:(int64_t)annualMicros {
    return static_cast<int32_t>(aurea::hyper::hyper_annual_savings_percent(weeklyMicros, monthlyMicros, annualMicros));
}

+ (BOOL)hasPaidAccess:(NSArray<NSString*>*)owned item:(nullable NSString*)item {
    std::vector<std::string> products;
    products.reserve(owned.count);
    for (NSString* p in owned) products.emplace_back(p.UTF8String ? p.UTF8String : "");
    if (!item) return aurea::hyper::has_access(products, nullptr) ? YES : NO;
    const std::string itemProduct = item.UTF8String ? item.UTF8String : "";
    return aurea::hyper::has_access(products, itemProduct.c_str()) ? YES : NO;
}

+ (void)setHyperFaceDetector:(nullable NSArray<NSNumber*>* _Nullable (^)(NSData*, uint32_t, uint32_t, uint32_t, uint32_t))detector {
    {
        std::lock_guard<std::mutex> lock(g_hyperFaceMutex);
        g_hyperFaceBlock = [detector copy];
    }
    aurea::hyper::set_face_detector(detector ? &ios_hyper_face_detector : nullptr, nullptr);
}

+ (void)setHyperNpuAvailable:(BOOL)available {
    g_hyperNpuAvailable.store(available == YES, std::memory_order_release);
}

// Omega chrome (área 02): moldura do editor (EngineOmegaChrome.cpp).
static std::vector<aurea::u64> omega_chrome_ids(NSArray<NSNumber*>* list) {
    std::vector<aurea::u64> ids;
    ids.reserve(list.count);
    for (NSNumber* n in list) ids.push_back(static_cast<aurea::u64>(n.longLongValue));
    return ids;
}

- (NSArray<NSString*>*)compositionTrail {
    auto* e = self.engine;
    if (!e) return @[];
    const std::string trail = e->composition_trail();
    NSMutableArray<NSString*>* out = [NSMutableArray array];
    std::string part;
    for (const char c : trail) {
        if (c == '\x1F') { [out addObject:to_ns(part)]; part.clear(); }
        else part.push_back(c);
    }
    [out addObject:to_ns(part)];
    return out;
}

- (nullable NSNumber*)transportNavigation:(long long)layerId compositionFrame:(long long)compositionFrame
        direction:(int32_t)direction {
    auto* e = self.engine;
    aurea::i64 target = 0;
    if (!e || !e->query_transport_navigation(static_cast<aurea::u64>(layerId),
            static_cast<aurea::i64>(compositionFrame), direction, target)) return nil;
    return @(target);
}

- (uint32_t)multiTimeActions:(NSArray<NSNumber*>*)ids frame:(long long)frame {
    auto* e = self.engine;
    if (!e) return 0;
    const auto v = omega_chrome_ids(ids);
    return e->query_multi_time_actions(v.data(), static_cast<aurea::u32>(v.size()), static_cast<aurea::i64>(frame));
}

- (uint32_t)copiedStyleParts {
    auto* e = self.engine;
    return e ? e->copied_style_parts() : 0;
}

- (uint32_t)pasteStyleParts:(NSArray<NSNumber*>*)ids parts:(uint32_t)parts {
    auto* e = self.engine;
    if (!e) return 0;
    const auto v = omega_chrome_ids(ids);
    return e->paste_style_parts(v.data(), static_cast<aurea::u32>(v.size()), parts);
}

- (void)setPreviewView:(uint32_t)mode ids:(NSArray<NSNumber*>*)ids pixel:(BOOL)pixel {
    auto* e = self.engine;
    if (!e) return;
    const auto v = omega_chrome_ids(ids);
    e->set_preview_view(mode, v.data(), static_cast<aurea::u32>(v.size()), pixel == YES);
}

- (void)setPreviewSurround:(int32_t)rgb {
    if (auto* e = self.engine) e->set_preview_surround(rgb);
}

@end
