#include "aurea/Engine.hpp"
#include "aurea/export/FFmpegExportSink.hpp"
#include "aurea/export/PortableVideoSource.hpp"
#include "VulkanBackend.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>

namespace {
using namespace aurea;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

class PreviewSources final : public VideoSourceFactory {
    bool probe(const char* path, MediaProbe& out) override {
        const auto source = open_portable_video_source(path);
        if (!source) return false;
        out.video = source->info();
        out.hasVideo = true;
        return true;
    }

    std::unique_ptr<VideoDecoderBackend> open_video(const Asset& asset, MediaPriority) override {
        return open_portable_video_source(asset.sourcePath.c_str());
    }
};

u64 add_clip(Engine& engine, Composition& comp, const fs::path& path, i64 start, i64 end) {
    VideoImport clip;
    clip.sourcePath = path.string();
    clip.displayName = path.stem().string();
    const auto added = engine.import_video(clip);
    if (!added.ok()) return 0;
    Layer* layer = comp.layer(LayerId::unpack(*added));
    if (!layer) return 0;
    layer->start = FrameIndex{start};
    layer->end = FrameIndex{end};
    layer->offset = FrameIndex{start};
    layer->trackId = 1;
    return *added;
}

bool render_clip(Engine& engine, const fs::path& scenes, const fs::path& output,
                 u32 id, i64 cut, i64 total, u32 side, u32 fps, u32 height) {
    if (!engine.new_project(height * 16 / 9, height, fps, "Transition preview").ok()) return false;
    auto& timeline = engine.project()->timeline();
    auto& comp = *timeline.composition(timeline.current());
    const u64 outgoing = add_clip(engine, comp, scenes / "chart-A.mp4", 0, cut);
    const u64 incoming = add_clip(engine, comp, scenes / "chart-B.mp4", cut, total);
    if (!outgoing || !incoming || !engine.set_cut_transition(outgoing, incoming, id, side)) return false;
    comp.set_duration(FrameIndex{total});

    ExportSettings settings;
    settings.fps = fps;
    settings.height = height;
    settings.videoBitrateMbps = 28;
    settings.dither = false;
    if (!engine.start_export(settings, output.string().c_str()).ok()) return false;
    const auto deadline = std::chrono::steady_clock::now() + 3min;
    do {
        const auto progress = engine.export_progress();
        if (progress.finished) {
            constexpr u32 badFlags = Engine::kExportFrameFallback | Engine::kExportElementsOmitted;
            return progress.result == Errc::Ok && progress.framesDone == total && !(progress.flags & badFlags);
        }
        std::this_thread::sleep_for(40ms);
    } while (std::chrono::steady_clock::now() < deadline);
    (void)engine.cancel_export();
    return false;
}
} // namespace

int main(int argc, char** argv) {
    using namespace aurea;
    if (argc != 7 || std::string_view(argv[1]) != "--batch") {
        std::fprintf(stderr, "Usage: aurea_transition_preview_renderer --batch scenes catalog.tsv output fps height\n");
        return 1;
    }
    const fs::path scenes = argv[2];
    const fs::path output = argv[4];
    const auto fps = std::stoul(argv[5]);
    const auto height = std::stoul(argv[6]);
    std::ifstream listing(argv[3]);
    if (!listing) return 1;
    fs::create_directories(output);

    PreviewSources sources;
    EngineConfig config;
    config.backend = new vk::Backend();
    config.mediaFactory = &sources;
    config.exportSinkFactory = &make_ffmpeg_export_sink;
    config.usePortableCompositionExport = true;
    config.disableAutosave = true;
    config.exportPipelineDepth = 3;
    config.workerCount = 4;
    config.memoryBudgetBytes = 2048ull << 20;
    auto engine = std::make_unique<Engine>();
    if (!engine->initialize(config).ok()) return 1;

    u32 id, side;
    i64 cut, total;
    usize count = 0;
    bool ok = true;
    while (listing >> id >> cut >> total >> side) {
        const bool rendered = render_clip(*engine, scenes, output / (std::to_string(id) + ".mp4"),
                                          id, cut, total, side, fps, height);
        std::printf("BATCH %u %d\n", id, rendered ? 0 : 1);
        std::fflush(stdout);
        ok &= rendered;
        ++count;
    }
    engine->shutdown();
    return ok && count && listing.eof() ? 0 : 1;
}
