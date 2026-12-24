// =============================================================================
//  Biblioteca de edits (1.2.0): o edit de letra "Tipografia" — regras puras e
//  o edit montado sobre uma música (letra injetada no lugar do Whisper), com
//  quadros salvos para comparar com build/reference/edits-tipografia1.
// =============================================================================
#include "TestFramework.hpp"
#include "ImageIO.hpp"
#include "SyntheticVideo.hpp"
#include "VulkanBackend.hpp"

#include "aurea/Engine.hpp"
#include "aurea/autoedit/LyricEdit.hpp"
#include "aurea/command/Command.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/text/LocalWhisper.hpp"
#include "aurea/timeline/Composition.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <atomic>
#include <string>
#include <vector>

using namespace aurea;
namespace lyr = aurea::autoedit::lyric;

namespace {

/// A letra do começo da referência, nos tempos medidos (s).
std::vector<autoedit::Word> reference_lyrics() {
    return {
        {"era", 0.73, 0.90}, {"dezembro", 0.93, 1.25}, {"passado.", 1.30, 1.90},
        {"você", 2.00, 2.25}, {"estava", 2.30, 2.60}, {"deitada", 2.65, 3.00}, {"no", 3.05, 3.15}, {"meu", 3.20, 3.40},
        {"peito,", 3.45, 4.40},
        {"ainda", 4.80, 5.10}, {"me", 5.17, 5.30}, {"lembro.", 6.07, 6.70},
        {"eu", 6.73, 6.90}, {"estava", 6.93, 7.20}, {"com", 7.25, 7.40}, {"medo", 7.45, 7.90}, {"de", 8.00, 8.20},
        {"respirar.", 8.30, 9.40},
        {"não", 10.27, 10.80}, {"queria", 10.87, 11.40}, {"que", 11.50, 11.60}, {"você", 11.65, 11.90}, {"movesse", 12.00, 12.60},
        {"sua", 12.70, 12.95}, {"cabeça.", 13.00, 13.90},
    };
}


} // namespace

AUREA_TEST(LyricEdit, TextHelpers) {
    AUREA_CHECK_EQ(lyr::display_word("peito,"), std::string("peito"));
    AUREA_CHECK_EQ(lyr::display_word("cama?"), std::string("cama?"));
    AUREA_CHECK_EQ(lyr::upper("respirar ação"), std::string("RESPIRAR AÇÃO"));
    AUREA_CHECK_EQ(lyr::utf8_length("Forças"), static_cast<usize>(6));
    AUREA_CHECK_EQ(lyr::utf8_prefix("Forças", 5), std::string("Força"));
    AUREA_CHECK_EQ(lyr::wrap("você estava deitada no meu peito", 12), std::string("você estava\ndeitada no\nmeu peito"));
    AUREA_CHECK_EQ(lyr::resolve_edit("nao-existe"), std::string(lyr::kTipografia));
}

AUREA_TEST(LyricEdit, PastedLyricsFollowTheHeardTiming) {
    // Ouvido em inglês, colado em português (a tradução, como na referência).
    const std::vector<autoedit::Word> heard{{"It", 0.7, 0.9}, {"was", 0.9, 1.2}, {"last", 1.3, 1.6}, {"December", 1.7, 2.4},
                                            {"you", 3.0, 3.2}, {"were", 3.2, 3.4}, {"lying", 3.5, 3.9}, {"on", 4.0, 4.1}, {"my", 4.1, 4.3}, {"chest", 4.3, 5.0}};
    const auto w = lyr::retime_pasted_lyrics(heard, "era dezembro passado\nvocê estava deitada no meu peito");
    AUREA_CHECK_EQ(w.size(), static_cast<usize>(9));
    if (w.size() != 9) return;
    AUREA_CHECK(w[0].text == "era" && w[2].text == "passado." && w[8].text == "peito");   // a linha vira frase
    for (usize i = 1; i < w.size(); ++i) AUREA_CHECK(w[i].start >= w[i - 1].start && w[i - 1].end <= w[i].start + 1e-9);
    AUREA_CHECK(w.front().start >= 0.7 - 1e-9 && w.back().start < 5.0);
    AUREA_CHECK(w[3].start > 1.5 && w[3].start < 3.6);   // "você" na posição proporcional (entre "December" e "you")
    AUREA_CHECK(lyr::retime_pasted_lyrics({}, "nada").empty());
    // A quebra de linha fecha a frase no plano.
    const auto plan = lyr::plan_tipografia(w, autoedit::Language::Pt, 3);
    u32 phrases = plan.states.empty() ? 0 : 1;
    for (usize i = 1; i < plan.states.size(); ++i) phrases += plan.states[i].phrase_index != plan.states[i - 1].phrase_index;
    AUREA_CHECK_EQ(phrases, 2u);
}

AUREA_TEST(LyricEdit, PhrasesHeroTypingAndBackground) {
    const auto words = reference_lyrics();
    const lyr::Plan plan = lyr::plan_tipografia(words, autoedit::Language::Pt, 7);
    AUREA_CHECK(!plan.states.empty());
    if (plan.states.empty()) return;
    // Frases: "era dezembro passado." | "você estava deitada no meu peito," | ...
    u32 phrases = 0, typed = 0, punches = 0, toggles = 0;
    for (usize i = 0; i < plan.states.size(); ++i) {
        const auto& s = plan.states[i];
        AUREA_CHECK(s.end > s.start);
        if (i > 0) {
            AUREA_CHECK(s.start >= plan.states[i - 1].end - 1e-9);   // sem sobreposição
            if (s.light != plan.states[i - 1].light) ++toggles;
            if (s.phrase_index != plan.states[i - 1].phrase_index) ++phrases;
        }
        if (s.heroKind == lyr::HeroKind::Script) ++typed;
        if (s.punch) ++punches;
    }
    ++phrases;
    std::printf("\n    %zu estados, %u frases, %u letras digitadas, %u zooms, %u trocas de fundo",
                plan.states.size(), phrases, typed, punches, toggles);
    AUREA_CHECK(phrases >= 4 && phrases <= 6);
    // A primeira frase tem destaque cursivo: "Passado" digitado letra a letra, o zoom no fim.
    AUREA_CHECK(typed >= 7);
    AUREA_CHECK(punches >= 1);
    const auto first = std::find_if(plan.states.begin(), plan.states.end(), [](const lyr::State& s) { return s.punch; });
    AUREA_CHECK(first != plan.states.end() && first->hero == "Passado" && first->phrase == "era dezembro");
    // O fundo troca na maioria das palavras.
    AUREA_CHECK(toggles * 2 > static_cast<u32>(plan.states.size()));
    // Determinístico.
    const lyr::Plan again = lyr::plan_tipografia(words, autoedit::Language::Pt, 7);
    AUREA_CHECK(again.states.size() == plan.states.size());
    for (usize i = 0; i < std::min(again.states.size(), plan.states.size()); ++i)
        AUREA_CHECK(again.states[i].light == plan.states[i].light && again.states[i].phrase == plan.states[i].phrase);
    // A frase longa quebra em linhas.
    bool wrapped = false;
    for (const auto& s : plan.states) wrapped |= s.phrase.find('\n') != std::string::npos;
    AUREA_CHECK(wrapped);
}

AUREA_TEST(Gpu, LyricEditTipografiaOverMusic) {
    namespace fs = std::filesystem;
    const fs::path docs = fs::current_path() / "aurea_lyric_edit";
    std::error_code ec0;
    fs::remove_all(docs, ec0);
    fs::create_directories(docs, ec0);
    // A música: 16 s de áudio sintético (a fábrica de teste; o motor de teste não lê arquivo).
    test::SyntheticConfig sc;
    sc.audioRate = 48000; sc.audioSeconds = 16.0; sc.audioBpm = 120;
    test::SyntheticFactory factory(sc);
    Engine e;
    EngineConfig ec;
    ec.backend = new vk::Backend();
    ec.backendConfig.enableValidation = false;
    ec.disableAutosave = true;
    ec.workerCount = 2;
    ec.mediaFactory = &factory;
    ec.documentsDirectory = docs.string();
    ec.defaultFontPath = (fs::path(__FILE__).parent_path().parent_path() / "assets/fonts/Roboto-Regular.ttf").string();
    if (!e.initialize(ec).ok()) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    AUREA_CHECK(e.new_project(512, 288, 30.0, nullptr).ok());
    VideoImport vi;
    vi.sourcePath = "synthetic-music";
    vi.displayName = "Passado";
    const auto audio = e.import_audio(vi);
    AUREA_CHECK(audio.ok());
    if (!audio.ok()) { e.shutdown(); return; }
    std::string request = "{\"edit\":\"tipografia\",\"language\":\"pt\",\"seed\":7,\"words\":[";
    bool firstWord = true;
    for (const auto& w : reference_lyrics()) {
        char buf[160];
        std::snprintf(buf, sizeof buf, "%s{\"text\":\"%s\",\"start\":%.3f,\"end\":%.3f}", firstWord ? "" : ",", w.text.c_str(), w.start, w.end);
        request += buf;
        firstWord = false;
    }
    request += "]}";
    const std::string report = e.lyric_edit(*audio, request);
    std::printf("\n    %s", report.c_str());
    json::Value v;
    AUREA_CHECK(json::parse(report, v) && v.is_object());
    const json::Value* ok = v.is_object() ? v.get("ok") : nullptr;
    AUREA_CHECK(ok && ok->type == json::Value::Type::Bool && ok->boolean);
    const json::Value* missing = v.is_object() ? v.get("missingFonts") : nullptr;
    AUREA_CHECK(missing && missing->is_array() && missing->array.empty());
    // A composição do edit por cima, no tempo da música; um desfazer volta tudo.
    Composition* comp = e.project()->timeline().composition(e.project()->timeline().current());
    const Layer* group = comp && !comp->order().empty() ? comp->layer(comp->order().at(comp->order().size() - 1)) : nullptr;
    AUREA_CHECK(group && group->kind == LayerKind::Composition);
    // Quadros: preto com texto claro, claro com texto escuro, a cursiva digitada e completa.
    auto seek = [&](f64 sec) {
        Command s{};
        s.type = CommandType::PlaybackSeek;
        s.seek.time = tick_at(FrameIndex{static_cast<i64>(std::llround(sec * 30.0))}, 30.0);
        AUREA_CHECK(e.apply_command(s).ok());
    };
    u32 dark = 0, light = 0;
    for (f64 t : {0.80, 1.00, 1.45, 1.95, 2.10, 2.70, 3.60, 5.00, 7.30, 8.60, 9.00, 11.0, 13.2}) {
        seek(t);
        test::Image8 img;
        AUREA_CHECK(e.capture_frame_rgba(512, img.rgba, img.width, img.height).ok());
        if (img.rgba.empty()) continue;
        char name[64];
        std::snprintf(name, sizeof name, "lyric_t%05.2f.png", t);
        (void)test::write_png((docs / name).string(), img);
        // O canto (sem texto) é o fundo.
        const u8 corner = img.rgba[(static_cast<usize>(img.height / 2) * img.width + 4) * 4];
        if (corner < 20) ++dark; else if (corner > 120) ++light;
    }
    std::printf("\n    quadros em %s: %u pretos, %u claros", docs.string().c_str(), dark, light);
    AUREA_CHECK(dark >= 3 && light >= 3);
    Command u{};
    u.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(u).ok());
    comp = e.project()->timeline().composition(e.project()->timeline().current());
    AUREA_CHECK(comp && comp->order().size() == 1);
    e.shutdown();
}

// Letra de uma música de verdade (fora do app): AUREA_LYRIC_PCM = áudio f32 mono
// 16 kHz cru, AUREA_WHISPER_MODEL = o ggml do aparelho. Compara a transcrição no
// modo de fala (legendas) com o modo de letra (biblioteca de edits).
namespace {
class PcmDecoder final : public audio::AudioDecoderBackend {
public:
    explicit PcmDecoder(std::vector<f32> x) : x_(std::move(x)) {
        info_.sampleRate = 16000; info_.channels = 1;
        info_.durationUs = static_cast<i64>(x_.size()) * 1'000'000 / 16000;
    }
    const audio::AudioStreamInfo& info() const noexcept override { return info_; }
    Status seek(i64 us) noexcept override { pos_ = std::max<i64>(0, us * 16000 / 1'000'000); return OkStatus; }
    Status read(std::vector<f32>& out, i64& pts, bool& eos) noexcept override {
        const i64 frames = static_cast<i64>(x_.size());
        out.clear(); eos = pos_ >= frames;
        if (eos) return OkStatus;
        const i64 n = std::min<i64>(4096, frames - pos_);
        out.assign(x_.begin() + pos_, x_.begin() + pos_ + n);
        pts = pos_ * 1'000'000 / 16000;
        pos_ += n;
        return OkStatus;
    }
private:
    std::vector<f32> x_;
    audio::AudioStreamInfo info_{};
    i64 pos_ = 0;
};
class PcmFactory final : public VideoSourceFactory {
public:
    explicit PcmFactory(std::vector<f32> x) : x_(std::move(x)) {}
    bool probe(const char*, MediaProbe& out) override {
        out.hasVideo = false; out.hasAudio = true; out.audioSampleRate = 16000; out.audioChannels = 1;
        out.audioDurationUs = static_cast<i64>(x_.size()) * 1'000'000 / 16000;
        return true;
    }
    std::unique_ptr<VideoDecoderBackend> open_video(const Asset&, MediaPriority) override { return nullptr; }
    std::unique_ptr<audio::AudioDecoderBackend> open_audio(const char*) override { return std::make_unique<PcmDecoder>(x_); }
private:
    std::vector<f32> x_;
};
} // namespace

AUREA_TEST(LyricEdit, RealSongLyricsVsSpeechMode) {
    const char* pcm = std::getenv("AUREA_LYRIC_PCM");
    const char* model = std::getenv("AUREA_WHISPER_MODEL");
    if (!pcm || !model) { std::printf("(sem AUREA_LYRIC_PCM/AUREA_WHISPER_MODEL: pulado) "); return; }
    std::ifstream in(pcm, std::ios::binary | std::ios::ate);
    const auto bytes = static_cast<usize>(in.tellg());
    std::vector<f32> x(bytes / 4);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(x.data()), static_cast<std::streamsize>(x.size() * 4));
    PcmFactory factory(x);
    std::atomic<bool> cancelled{false};
    std::string hint;
    if (const char* h = std::getenv("AUREA_LYRIC_HINT")) { std::ifstream hf(h, std::ios::binary); hint.assign(std::istreambuf_iterator<char>(hf), {}); }
    usize counts[3] = {0, 0, 0};
    for (int mode = 0; mode < (hint.empty() ? 2 : 3); ++mode) {
        const char* lang = std::getenv("AUREA_LYRIC_LANG");
        auto r = text::transcribe_local(factory, "musica", model, lang ? lang : "pt", cancelled, [](int) {}, 0, 0, false, mode >= 1, mode == 2 ? hint : std::string{});
        AUREA_CHECK(r.ok());
        if (!r.ok()) continue;
        counts[mode] = r->size();
        std::printf("\n    %s: %zu palavras:", mode == 2 ? "letra colada" : mode ? "letra" : "fala", r->size());
        for (usize i = 0; i < r->size() && i < 200; ++i) std::printf("%s%s@%.2f", i % 12 ? " " : "\n      ", (*r)[i].text.c_str(), (*r)[i].start);
    }
    std::printf("\n    palavras: fala %zu, letra %zu, letra colada %zu", counts[0], counts[1], counts[2]);
}

// 1.2.3 (2248): a transcrição fechava o app quando sobravam menos de ~160 ms de
// áudio depois do último trecho ouvido (filtro de mediana do alinhamento). Com o
// modelo de verdade: recortes que terminam em cada resto possível, mais trecho
// menor que o mínimo e silêncio.
AUREA_TEST(LyricEdit, ShortAudioTailsNeverAbortTranscription) {
    const char* pcm = std::getenv("AUREA_LYRIC_PCM");
    const char* model = std::getenv("AUREA_WHISPER_MODEL");
    if (!pcm || !model) { std::printf("(sem AUREA_LYRIC_PCM/AUREA_WHISPER_MODEL: pulado) "); return; }
    std::ifstream in(pcm, std::ios::binary | std::ios::ate);
    const auto bytes = static_cast<usize>(in.tellg());
    std::vector<f32> all(bytes / 4);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(all.data()), static_cast<std::streamsize>(all.size() * 4));
    std::atomic<bool> cancelled{false};
    std::vector<std::vector<f32>> clips;
    clips.emplace_back(16000 * 2, 0.0f);                       // silêncio
    clips.emplace_back(all.begin(), all.begin() + 1000);       // 62 ms
    const usize from = std::min<usize>(all.size() / 2, 16000u * 20u);
    for (u32 k = 0; k < 12; ++k) {
        const usize n = 16000u * 2u + k * 1280u;               // 2 s + k * 80 ms
        if (from + n <= all.size()) clips.emplace_back(all.begin() + from, all.begin() + from + n);
    }
    const char* lang = std::getenv("AUREA_LYRIC_LANG");
    for (const auto& clip : clips) {
        PcmFactory factory(clip);
        const f64 seconds = static_cast<f64>(clip.size()) / 16000.0;
        auto r = text::transcribe_local(factory, "trecho", model, lang ? lang : "pt", cancelled, [](int) {}, 0, 0, false, true, {});
        AUREA_CHECK(r.ok());
        if (!r.ok()) continue;
        f64 last = 0.0;
        for (const auto& w : *r) {
            AUREA_CHECK(std::isfinite(w.start) && std::isfinite(w.end) && w.start >= last - 1e-3 && w.end >= w.start);
            AUREA_CHECK(w.start <= seconds + 0.05);
            last = w.start;
        }
    }
}
