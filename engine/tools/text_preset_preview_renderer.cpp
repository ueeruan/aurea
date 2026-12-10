// Quadros reais dos presets de texto para os cartões dos seletores (Android e iOS).
// Para cada id da lista: projeto novo, uma camada de texto, `apply_text_preset`
// e a captura de cada quadro pelo próprio motor (a mesma renderização da prévia
// e da exportação). Sai um arquivo <id>.rgba por preset: u32 largura, u32 altura,
// u32 quadros e os quadros RGBA8 seguidos. tools/build_text_preset_previews.py
// monta o atlas que os apps tocam.
#include "aurea/Engine.hpp"
#include "VulkanBackend.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {
using namespace aurea;
namespace fs = std::filesystem;

constexpr u32 kSide = 360;          // composição quadrada; o cartão corta o que sobra
constexpr f64 kFps = 30.0;
constexpr const char* kSample = "Aurea\nEditor";

bool seek(Engine& engine, i64 frame) {
    Command c;
    c.type = CommandType::PlaybackSeek;
    c.seek.time = tick_at(FrameIndex{frame}, kFps);
    return engine.apply_command(c).ok();
}

bool render_preset(Engine& engine, u32 preset, u32 frames, u32 step, u32 thumb, const fs::path& out) {
    if (!engine.new_project(kSide, kSide, kFps, "Text preset preview").ok()) return false;
    auto& timeline = engine.project()->timeline();
    Composition& comp = *timeline.composition(timeline.current());
    const i64 total = static_cast<i64>(frames) * step;
    comp.set_duration(FrameIndex{total});
    const auto added = engine.add_text(kSample);
    if (!added.ok()) return false;
    if (Layer* layer = comp.layer(LayerId::unpack(*added))) {
        layer->start = FrameIndex{0};
        layer->end = FrameIndex{total};
        layer->transform.scale = Vec3{2.0f, 2.0f, 1.0f};
    }
    if (!engine.apply_text_preset(*added, preset)) return false;

    std::vector<u8> all;
    u32 w = 0, h = 0;
    for (u32 i = 0; i < frames; ++i) {
        if (!seek(engine, static_cast<i64>(i) * step)) return false;
        std::vector<u8> rgba;
        u32 fw = 0, fh = 0;
        if (!engine.capture_frame_rgba(thumb, rgba, fw, fh).ok() || rgba.size() != usize(fw) * fh * 4) return false;
        if (i == 0) { w = fw; h = fh; }
        if (fw != w || fh != h) return false;
        all.insert(all.end(), rgba.begin(), rgba.end());
    }
    std::ofstream file(out, std::ios::binary);
    const u32 header[3]{w, h, frames};
    file.write(reinterpret_cast<const char*>(header), sizeof header);
    file.write(reinterpret_cast<const char*>(all.data()), static_cast<std::streamsize>(all.size()));
    return static_cast<bool>(file);
}
} // namespace

int main(int argc, char** argv) {
    using namespace aurea;
    // --batch fonte.ttf ids.txt saida quadros passo lado
    if (argc != 8 || std::string_view(argv[1]) != "--batch") {
        std::fprintf(stderr, "Usage: aurea_text_preset_preview_renderer --batch font.ttf ids.txt output frames step thumb\n");
        return 1;
    }
    std::ifstream listing(argv[3]);
    if (!listing) return 1;
    const fs::path output = argv[4];
    const u32 frames = static_cast<u32>(std::stoul(argv[5]));
    const u32 step = static_cast<u32>(std::stoul(argv[6]));
    const u32 thumb = static_cast<u32>(std::stoul(argv[7]));
    fs::create_directories(output);

    EngineConfig config;
    config.backend = new vk::Backend();
    config.backendConfig.enableValidation = false;
    config.disableAutosave = true;
    config.defaultFontPath = argv[2];   // a Roboto do app (o motor troca a fonte padrão no initialize)
    config.workerCount = 4;
    auto engine = std::make_unique<Engine>();
    if (!engine->initialize(config).ok()) return 1;

    u32 id = 0;
    usize count = 0, failed = 0;
    while (listing >> id) {
        const bool ok = render_preset(*engine, id, frames, step, thumb, output / (std::to_string(id) + ".rgba"));
        std::printf("BATCH %u %d\n", id, ok ? 0 : 1);
        std::fflush(stdout);
        failed += ok ? 0 : 1;
        ++count;
    }
    engine->shutdown();
    return count && !failed ? 0 : 2;
}
