// =============================================================================
//  Som do projeto em WAV e abaixar a música com a voz (EngineAudioTools.cpp).
// =============================================================================
#include "TestFramework.hpp"
#include "SyntheticVideo.hpp"
#include "ShaderTranslate.hpp"
#include "aurea/shaders/ShaderIds.hpp"

#include "aurea/Engine.hpp"
#include "aurea/audio/Audio.hpp"
#include "aurea/command/Command.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/timeline/Composition.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

using namespace aurea;
using namespace aurea::test;

namespace {

SyntheticConfig tone_cfg(f64 seconds) {
    SyntheticConfig c;
    c.audioRate = 48000;
    c.audioChannels = 2;
    c.audioFreq = 440.0;
    c.audioSeconds = seconds;
    return c;
}

bool undo(Engine& e) {
    Command u;
    u.type = CommandType::Undo;
    return e.apply_command(u).ok();
}

} // namespace

AUREA_TEST(AudioTools, SpansBridgeShortPausesAndIgnoreClicks) {
    std::vector<f32> v(300, 0.001f);   // 10 s a 30 fps, chão baixo
    const auto fill = [&](i64 a, i64 b, f32 x) { for (i64 i = a; i < b; ++i) v[static_cast<usize>(i)] = x; };
    fill(30, 60, 0.3f);
    fill(66, 90, 0.25f);    // pausa de 0,2 s: uma fala só
    fill(180, 220, 0.2f);
    fill(260, 261, 0.4f);   // estalo de um quadro
    const auto spans = duck_spans(v, 30.0, 50.0f, 21);
    AUREA_CHECK_EQ(spans.size(), usize{2});
    if (spans.size() != 2) return;
    AUREA_CHECK_EQ(spans[0].begin, i64{30});
    AUREA_CHECK_EQ(spans[0].end, i64{90});
    AUREA_CHECK_EQ(spans[1].begin, i64{180});
    AUREA_CHECK_NEAR(duck_gain(spans, 60, 0.25f, 6, 15), 0.25, 1e-6);
    AUREA_CHECK_NEAR(duck_gain(spans, 24, 0.25f, 6, 15), 1.0, 1e-6);
    AUREA_CHECK_NEAR(duck_gain(spans, 27, 0.25f, 6, 15), 0.625, 1e-6);
    AUREA_CHECK_NEAR(duck_gain(spans, 105, 0.25f, 6, 15), 1.0, 1e-6);
    AUREA_CHECK_NEAR(duck_gain(spans, 140, 0.25f, 6, 15), 1.0, 1e-6);
    AUREA_CHECK(duck_spans({}, 30.0, 50.0f, 10).empty());
    AUREA_CHECK(duck_spans(std::vector<f32>(60, 0.0f), 30.0, 100.0f, 10).empty());   // silêncio
}

AUREA_TEST(AudioTools, DuckWritesVolumeKeysOnceAndUndoes) {
    SyntheticFactory factory(tone_cfg(10.0));
    EngineConfig cfg;
    cfg.workerCount = 2;
    cfg.memoryBudgetBytes = 64ull * 1024 * 1024;
    cfg.disableAutosave = true;
    cfg.mediaFactory = &factory;
    Engine e;
    AUREA_CHECK(e.initialize(cfg).ok());
    AUREA_CHECK(e.new_project(320, 180, 30.0, "voz").ok());
    VideoImport request;
    request.sourcePath = "musica";
    request.displayName = "musica";
    const auto music = e.import_audio(request);
    request.sourcePath = "voz";
    request.displayName = "voz";
    const auto voice = e.import_audio(request);
    AUREA_CHECK(music.ok() && voice.ok());
    if (!music.ok() || !voice.ok()) return;
    Composition* comp = e.project()->timeline().composition(e.project()->timeline().root());
    comp->layer(LayerId::unpack(*voice))->start = FrameIndex{60};
    comp->layer(LayerId::unpack(*voice))->end = FrameIndex{120};
    const auto volume = [&](i64 f) {
        const Composition* c = e.project()->timeline().composition(e.project()->timeline().root());
        const Layer* l = c->layer(LayerId::unpack(*music));
        return l->tracks.sample_or(TrackProperty::AudioVolume, l->local_time(FrameIndex{f}), 1.0f);
    };
    AUREA_CHECK_EQ(static_cast<int>(e.duck_audio(*music, *music, 12, 50, 0.2f, 0.5f).status().code()), static_cast<int>(Errc::InvalidArgument));
    const auto done = e.duck_audio(*music, *voice, 12.0f, 50.0f, 0.2f, 0.5f);
    AUREA_CHECK_MSG(done.ok() && *done == 1u, "uma fala");
    AUREA_CHECK_NEAR(volume(90), std::pow(10.0, -12.0 / 20.0), 0.01);
    AUREA_CHECK_NEAR(volume(10), 1.0, 1e-4);
    AUREA_CHECK_NEAR(volume(200), 1.0, 1e-4);
    // De novo, com outra força: parte do volume de antes, não soma.
    AUREA_CHECK(e.duck_audio(*music, *voice, 6.0f, 50.0f, 0.2f, 0.5f).ok());
    AUREA_CHECK_NEAR(volume(90), std::pow(10.0, -6.0 / 20.0), 0.01);
    AUREA_CHECK(undo(e));
    AUREA_CHECK_NEAR(volume(90), std::pow(10.0, -12.0 / 20.0), 0.01);
    AUREA_CHECK(undo(e));
    AUREA_CHECK_NEAR(volume(90), 1.0, 1e-4);
    e.shutdown();
}

AUREA_TEST(AudioTools, ExportsTheProjectSoundAsWav) {
    SyntheticFactory factory(tone_cfg(2.0));
    EngineConfig cfg;
    cfg.workerCount = 2;
    cfg.memoryBudgetBytes = 64ull * 1024 * 1024;
    cfg.disableAutosave = true;
    cfg.mediaFactory = &factory;
    Engine e;
    AUREA_CHECK(e.initialize(cfg).ok());
    AUREA_CHECK(e.new_project(320, 180, 30.0, "som").ok());
    const auto dir = std::filesystem::temp_directory_path();
    const std::string path = (dir / "aurea_som_teste.wav").string();
    AUREA_CHECK(!e.export_audio_file(path).ok());                 // sem som: erro e nenhum arquivo
    AUREA_CHECK(!std::filesystem::exists(path));
    VideoImport request;
    request.sourcePath = "musica";
    request.displayName = "musica";
    AUREA_CHECK(e.import_audio(request).ok());
    std::atomic<f32> progress{0.0f};
    AUREA_CHECK(e.export_audio_file(path, &progress).ok());
    AUREA_CHECK_NEAR(progress.load(), 1.0, 1e-6);
    std::ifstream in(path, std::ios::binary);
    const std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    AUREA_CHECK_EQ(raw.size(), usize{44 + 2 * 48000 * 4});
    if (raw.size() > 44) {
        AUREA_CHECK(std::memcmp(raw.data(), "RIFF", 4) == 0 && std::memcmp(raw.data() + 36, "data", 4) == 0);
        i16 peak = 0;
        for (usize i = 44; i + 1 < raw.size(); i += 2) {
            i16 s = 0;
            std::memcpy(&s, raw.data() + i, 2);
            peak = std::max<i16>(peak, s);
        }
        std::printf("    wav: pico %d\n", peak);
        AUREA_CHECK(peak > 3000);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
    e.shutdown();
}

// Os shaders embutidos novos (lote AeFxMore e a área livre das guias) passam
// pelo mesmo tradutor dos backends GLES (ESSL 3.10) e Metal.
AUREA_TEST(AeFxMoreShaders, TranslateForGlesAndMetal) {
    for (const ShaderId id : {ShaderId::composite_output_frag, ShaderId::effects_ae_auto_stats_frag, ShaderId::effects_ae_auto_apply_frag,
                              ShaderId::effects_ae_shadow_highlight_frag, ShaderId::effects_ae_tone_balance_frag, ShaderId::effects_ae_compound_blur_frag,
                              ShaderId::effects_ae_dust_frag, ShaderId::effects_ae_waves_frag, ShaderId::effects_ae_dabs_frag,
                              ShaderId::effects_ae_scribble_frag, ShaderId::effects_ae_curl_flow_frag, ShaderId::effects_ae_contour_field_frag,
                              ShaderId::effects_ae_contour_link_frag, ShaderId::effects_ae_contour_jump_frag, ShaderId::effects_ae_contour_draw_frag}) {
        const ShaderBlob& blob = shader_blob(id);
        AUREA_CHECK(blob.words && blob.bytes >= 20);
        std::string essl, msl, error;
        AUREA_CHECK_MSG(xlate::spirv_to_essl(blob.words, blob.bytes / 4, essl, error), error.c_str());
        AUREA_CHECK(essl.find("#version 310 es") != std::string::npos);
        u32 group[3]{};
        if (xlate::msl_available()) {
            AUREA_CHECK_MSG(xlate::spirv_to_msl(blob.words, blob.bytes / 4, "fs_main", 0xffffffffu, group, msl, error), error.c_str());
            AUREA_CHECK(msl.find("fs_main") != std::string::npos);
        }
        AUREA_CHECK(!xlate::spirv_writes_color1_or_more(blob.words, blob.bytes / 4));
        std::printf("    %-3u SPIR-V %zu KB, ESSL %zu KB, MSL %zu KB\n", static_cast<u32>(id), blob.bytes / 1024, essl.size() / 1024, msl.size() / 1024);
    }
}

// O vidro (lente, suavização e campo de distância) passa pelo mesmo tradutor.
AUREA_TEST(LiquidLensShaders, TranslateForGlesAndMetal) {
    for (const ShaderId id : {ShaderId::effects_liquid_lens_frag, ShaderId::effects_liquid_soften_frag, ShaderId::effects_liquid_field_frag}) {
        const ShaderBlob& blob = shader_blob(id);
        AUREA_CHECK(blob.words && blob.bytes >= 20);
        std::string essl, msl, error;
        AUREA_CHECK_MSG(xlate::spirv_to_essl(blob.words, blob.bytes / 4, essl, error), error.c_str());
        AUREA_CHECK(essl.find("#version 310 es") != std::string::npos);
        AUREA_CHECK(essl.find("#extension") == std::string::npos && essl.find("textureGather") == std::string::npos);
        u32 group[3]{};
        if (xlate::msl_available()) {
            AUREA_CHECK_MSG(xlate::spirv_to_msl(blob.words, blob.bytes / 4, "fs_main", 0xffffffffu, group, msl, error), error.c_str());
            AUREA_CHECK(msl.find("fs_main") != std::string::npos);
        }
        std::printf("    %-3u SPIR-V %zu KB, ESSL %zu KB, MSL %zu KB\n", static_cast<u32>(id), blob.bytes / 1024, essl.size() / 1024, msl.size() / 1024);
    }
}
