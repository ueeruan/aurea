// =============================================================================
//  Modelos do editor (01/2027): o arquivo dos modelos, a montagem, a ficha, a
//  música ligada e os quadros para olhar (AUREA_MOCK_OUT = pasta).
// =============================================================================
#include "TestFramework.hpp"
#include "ImageIO.hpp"
#include "SyntheticVideo.hpp"
#include "VulkanBackend.hpp"

#include "aurea/Engine.hpp"
#include "aurea/audio/MusicEnvelope.hpp"
#include "aurea/export/ExportSink.hpp"
#include "aurea/command/Command.hpp"
#include "aurea/expr/Expression.hpp"
#include "aurea/project/Mockups.hpp"
#include "aurea/project/Presets.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/project/Serialization.hpp"
#include "aurea/text/FontManager.hpp"
#include "aurea/text/Text.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/vector/Vector.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace aurea;
namespace fs = std::filesystem;

namespace {

/// AUREA_MOCK_WAV: um WAV PCM 16 estéreo de verdade (o vídeo do player); sem ele, o som sintético.
struct Wav {
    u32 rate = 0, channels = 0;
    std::vector<i16> pcm;
    bool load(const char* path) {
        std::ifstream f(path, std::ios::binary);
        std::vector<char> b(std::istreambuf_iterator<char>(f), {});
        if (b.size() < 44 || std::memcmp(b.data(), "RIFF", 4) != 0) return false;
        std::memcpy(&channels, b.data() + 22, 2);
        std::memcpy(&rate, b.data() + 24, 4);
        pcm.resize((b.size() - 44) / 2);
        std::memcpy(pcm.data(), b.data() + 44, pcm.size() * 2);
        return channels > 0 && rate > 0;
    }
};
class WavDecoder final : public audio::AudioDecoderBackend {
public:
    explicit WavDecoder(const Wav& w) : w_(w) {
        info_.sampleRate = w.rate; info_.channels = w.channels;
        total_ = static_cast<i64>(w.pcm.size() / w.channels);
        info_.durationUs = total_ * 1'000'000 / w.rate;
    }
    const audio::AudioStreamInfo& info() const noexcept override { return info_; }
    Status seek(i64 us) noexcept override { pos_ = std::max<i64>(0, us * w_.rate / 1'000'000) / 1024 * 1024; return OkStatus; }
    Status read(std::vector<f32>& out, i64& ptsUs, bool& eos) noexcept override {
        out.clear();
        eos = pos_ >= total_;
        if (eos) return OkStatus;
        const i64 n = std::min<i64>(1024, total_ - pos_);
        for (i64 i = 0; i < n * w_.channels; ++i) out.push_back(static_cast<f32>(w_.pcm[static_cast<usize>(pos_ * w_.channels + i)]) / 32768.0f);
        ptsUs = pos_ * 1'000'000 / w_.rate;
        pos_ += n;
        return OkStatus;
    }
private:
    const Wav& w_;
    audio::AudioStreamInfo info_{};
    i64 pos_ = 0, total_ = 0;
};
class MockFactory final : public VideoSourceFactory {
public:
    explicit MockFactory(const test::SyntheticConfig& c) : inner_(c) {
        if (const char* p = std::getenv("AUREA_MOCK_WAV")) has_ = wav_.load(p);
    }
    bool probe(const char* path, MediaProbe& out) override {
        const bool ok = inner_.probe(path, out);
        if (has_ && ok) { out.hasAudio = true; out.audioSampleRate = wav_.rate; out.audioChannels = wav_.channels;
            out.audioDurationUs = static_cast<i64>(wav_.pcm.size() / wav_.channels) * 1'000'000 / wav_.rate; }
        return ok;
    }
    std::unique_ptr<audio::AudioDecoderBackend> open_audio(const char* path) override {
        if (has_) return std::make_unique<WavDecoder>(wav_);
        return inner_.open_audio(path);
    }
    std::unique_ptr<VideoDecoderBackend> open_video(const Asset& a, MediaPriority p) override { return inner_.open_video(a, p); }
private:
    test::SyntheticFactory inner_;
    Wav wav_;
    bool has_ = false;
};

/// O que a exportação de verdade entrega, quadro a quadro (só o plano Y).
struct Capture { std::vector<std::vector<u8>> luma; u32 w = 0, h = 0; i64 samples = 0; };
class CaptureSink final : public ExportSink {
public:
    explicit CaptureSink(Capture* c) : c_(c) {}
    Status open(const char*, const VideoStreamConfig& v, const AudioStreamConfig*) noexcept override { c_->w = v.width; c_->h = v.height; return OkStatus; }
    Status write_video(const u8* y, u32 ys, const u8*, u32, i64) noexcept override {
        std::vector<u8> f(static_cast<usize>(c_->w) * c_->h);
        for (u32 r = 0; r < c_->h; ++r) std::memcpy(f.data() + static_cast<usize>(r) * c_->w, y + static_cast<usize>(r) * ys, c_->w);
        c_->luma.push_back(std::move(f));
        return OkStatus;
    }
    Status write_audio(const i16*, u32 n, i64) noexcept override { c_->samples += n; return OkStatus; }
    Status finish() noexcept override { return OkStatus; }
    void abort() noexcept override {}
private:
    Capture* c_;
};
std::unique_ptr<ExportSink> make_capture_sink(void* c) { return std::make_unique<CaptureSink>(static_cast<Capture*>(c)); }

struct Rig {
    MockFactory factory;
    Capture capture;
    Engine e;
    fs::path docs;
    bool ok = false;
    explicit Rig(const test::SyntheticConfig& sc, const char* name, bool clean = true) : factory(sc) {
        docs = fs::current_path() / "aurea_mockups" / name;
        std::error_code ec0;
        if (clean) fs::remove_all(docs, ec0);
        fs::create_directories(docs, ec0);
        EngineConfig ec;
        ec.backend = new vk::Backend();
        ec.backendConfig.enableValidation = false;
        ec.disableAutosave = true;
        ec.workerCount = 2;
        ec.mediaFactory = &factory;
        ec.documentsDirectory = docs.string();
        ec.exportSinkFactory = &make_capture_sink;
        ec.exportSinkContext = &capture;
        ec.defaultFontPath = (fs::path(__FILE__).parent_path().parent_path() / "assets/fonts/Roboto-Regular.ttf").string();
        ok = e.initialize(ec).ok();
    }
    ~Rig() { e.shutdown(); }
    Composition* comp() { return e.project()->timeline().composition(e.project()->timeline().current()); }
    void seek(f64 sec, f64 fps = 30.0) {
        Command s{};
        s.type = CommandType::PlaybackSeek;
        s.seek.time = tick_at(FrameIndex{static_cast<i64>(std::llround(sec * fps))}, fps);
        AUREA_CHECK(e.apply_command(s).ok());
    }
    void undo() { Command u{}; u.type = CommandType::Undo; AUREA_CHECK(e.apply_command(u).ok()); }
    json::Value ask(const std::string& request, bool expect = true) {
        const std::string r = e.mockup_command(request);
        json::Value v;
        const bool parsed = json::parse(r, v) && v.is_object() && v.get("ok");
        AUREA_CHECK(parsed);
        if (parsed && v.get("ok")->boolean != expect) { std::printf("\n    %s -> %s", request.c_str(), r.c_str()); AUREA_CHECK(false); }
        return v;
    }
    u64 insert(const std::string& id, const std::string& extra = {}) {
        const json::Value v = ask("{\"op\":\"insert\",\"id\":\"" + id + "\",\"lang\":\"pt\"" + extra + "}");
        return v.get("layer") ? static_cast<u64>(v.get("layer")->number) : 0;
    }
    Layer* layer(u64 id) { return comp()->layer(LayerId::unpack(id)); }
    Composition* inner(u64 id) {
        const Layer* l = layer(id);
        return l && l->kind == LayerKind::Composition ? e.project()->timeline().composition(l->nested.composition) : nullptr;
    }
    u64 import_music() {
        VideoImport v;
        v.sourcePath = (docs / "musica.wav").string();
        v.displayName = "Banda Teste - Minha Faixa.wav";
        std::ofstream(v.sourcePath, std::ios::binary) << "x";
        const auto id = e.import_audio(v);
        AUREA_CHECK(id.ok());
        return id.ok() ? *id : 0;
    }
    void range(u64 id, i64 start, i64 end, i64 offset) {
        Command c{};
        c.type = CommandType::LayerSetTimeRange;
        c.layer_range.layer = LayerId::unpack(id);
        c.layer_range.start = FrameIndex{start};
        c.layer_range.end = FrameIndex{end};
        c.layer_range.offset = FrameIndex{offset};
        c.layer_range.setOffset = true;
        AUREA_CHECK(e.apply_command(c).ok());
    }
    test::Image8 shot(u32 maxSide = 512) {
        test::Image8 img;
        AUREA_CHECK(e.capture_frame_rgba(maxSide, img.rgba, img.width, img.height).ok());
        return img;
    }
};

/// Diferença média por canal (0..255) entre duas capturas.
f64 diff(const test::Image8& a, const test::Image8& b) {
    if (a.rgba.size() != b.rgba.size() || a.rgba.empty()) return 999.0;
    u64 s = 0;
    for (usize i = 0; i < a.rgba.size(); ++i) s += static_cast<u64>(std::abs(int(a.rgba[i]) - int(b.rgba[i])));
    return static_cast<f64>(s) / static_cast<f64>(a.rgba.size());
}
/// Quantos pixels da borda do quadro saíram da cor do fundo (canto do quadro vazio).
u32 border(const test::Image8& im, const test::Image8& empty) {
    u32 n = 0;
    for (u32 y = 0; y < im.height; ++y) for (u32 x = 0; x < im.width; ++x) {
        if (x > 0 && y > 0 && x + 1 < im.width && y + 1 < im.height) continue;
        const usize i = (static_cast<usize>(y) * im.width + x) * 4;
        for (int c = 0; c < 3; ++c) if (std::abs(int(im.rgba[i + c]) - int(empty.rgba[i + c])) > 6) { ++n; break; }
    }
    return n;
}
/// Textos que não cabem na caixa deles ou saem do desenho.
u32 loose_texts(const Composition& c, bool say) {
    u32 bad = 0;
    for (u32 i = 0; i < c.order().size(); ++i) {
        const Layer* l = c.layer(c.order().at(i));
        if (!l || l->kind != LayerKind::Text || l->text.content.empty()) continue;
        const auto font = text::FontManager::instance().font_for(l->text);
        if (!font) continue;
        const text::TextExtent m = text::measure(*font, l->text);
        const Vec3 p = l->transform.position;
        const f32 w = static_cast<f32>(c.width()), h = static_cast<f32>(c.height());
        const f32 half = l->text.box.w * 0.5f;
        if (m.width > l->text.box.w * 1.02f + 2.0f || m.height > l->text.box.h * 1.08f + 2.0f || p.x - half < -2.0f || p.x + half > w + 2.0f || p.y > h || p.y < 0.0f) {
            ++bad;
            if (say) std::printf("\n    texto '%s' = '%s' mede %.0fx%.0f na caixa %.0fx%.0f em %.0f,%.0f de %.0fx%.0f", l->name.c_str(), l->text.content.c_str(),
                                 m.width, m.height, l->text.box.w, l->text.box.h, p.x, p.y, w, h);
        }
    }
    return bad;
}

} // namespace

/// AUREA_MOCK_SRC=arquivo: os modelos vêm dele, sem recompilar.
void load_source() {
    static bool once = false;
    const char* p = std::getenv("AUREA_MOCK_SRC");
    if (once || !p) return;
    once = true;
    std::ifstream f(p, std::ios::binary);
    mockup::replace_library_for_tests(std::string(std::istreambuf_iterator<char>(f), {}));
}

AUREA_TEST(Mockups, LibraryReads) {
    load_source();
    const mockup::Library& lib = mockup::library();
    if (!lib.error.empty()) std::printf("\n    %s", lib.error.c_str());
    AUREA_CHECK(lib.error.empty());
    std::printf(" %zu modelos ", lib.models.size());
    for (const auto& m : lib.models) {
        bool cat = false;
        for (const auto& c : lib.categories) cat |= c.first == m.category;
        AUREA_CHECK(cat);
        AUREA_CHECK(!m.lines.empty() && m.w > 0 && m.h > 0 && m.seconds > 0);
        for (const auto& n : m.name) AUREA_CHECK(!n.empty());
        // Toda chave @ existe, toda expressão compila.
        auto known = [&](const std::string& ref) {
            if (ref.empty() || ref[0] != '@') return;
            bool found = false;
            for (const auto& s : lib.strings) found |= "@" + s.first == ref;
            if (!found) std::printf("\n    %s: falta %s", m.id.c_str(), ref.c_str());
            AUREA_CHECK(found);
        };
        auto compiles = [&](std::string src) {
            for (usize at; (at = src.find("$k")) != std::string::npos;) src.replace(at, 2, "1");
            const auto x = expr::compile(src);
            if (!x || !x->program) std::printf("\n    %s: %s -> %s", m.id.c_str(), src.c_str(), x ? x->parseError.message.c_str() : "nula");
            AUREA_CHECK(x && x->program);
        };
        for (const auto& l : m.lines) {
            known(l.name); known(l.content);
            if (!l.expr.empty()) compiles(l.expr);
            for (const auto& a : l.anims) if (!a.expr.empty()) compiles(a.expr);
        }
        for (const auto& f : m.fields) { known(f.label); known(f.def); }
    }
}

AUREA_TEST(Mockups, CountsClockAndLines) {
    AUREA_CHECK_EQ(mockup::count_text("R$ 1.299,90", 1.0), std::string("R$ 1.299,90"));
    AUREA_CHECK_EQ(mockup::count_text("R$ 1.299,90", 0.0), std::string("R$ 0,00"));
    AUREA_CHECK_EQ(mockup::count_text("+248%", 0.5), std::string("+124%"));
    AUREA_CHECK_EQ(mockup::count_text("12,480 fans", 1.0), std::string("12,480 fans"));
    AUREA_CHECK_EQ(mockup::count_text("4.8", 0.5), std::string("2.4"));
    AUREA_CHECK_EQ(mockup::count_text("sem numero", 0.5), std::string("sem numero"));
    AUREA_CHECK_EQ(mockup::clock_text(65.2), std::string("1:05"));
    AUREA_CHECK_EQ(mockup::clock_text(3725.0), std::string("1:02:05"));
    f64 phase = 0.0;
    std::vector<std::string> all;
    AUREA_CHECK_EQ(mockup::line_at("[00:01.00] a\n[00:03.50] b", 3.6, 2.0, &phase, &all), 1);
    AUREA_CHECK(all.size() == 2 && all[1] == "b" && phase > 0.1 && phase < 0.4);
    AUREA_CHECK_EQ(mockup::line_at("[00:01.00] a", 0.5, 2.0, nullptr, nullptr), -1);
    AUREA_CHECK_EQ(mockup::line_at("a\nb\nc", 4.1, 2.0, nullptr, nullptr), 2);
}

/// Quadros para olhar: AUREA_MOCK_OUT=pasta [AUREA_MOCK_ONLY=id,id] [AUREA_MOCK_SIZE=WxH] [AUREA_MOCK_TIMES=1.2,3]
AUREA_TEST(MockupLook, Shots) {
    load_source();
    const char* out = std::getenv("AUREA_MOCK_OUT");
    if (!out) { std::printf("(sem AUREA_MOCK_OUT: pulado) "); return; }
    fs::create_directories(out);
    u32 W = 1080, H = 1920;
    if (const char* s = std::getenv("AUREA_MOCK_SIZE")) (void)std::sscanf(s, "%ux%u", &W, &H);
    const std::string only = std::getenv("AUREA_MOCK_ONLY") ? std::getenv("AUREA_MOCK_ONLY") : "";
    const std::string extra = std::getenv("AUREA_MOCK_EXTRA") ? std::getenv("AUREA_MOCK_EXTRA") : "";
    std::vector<f64> times;
    if (const char* t = std::getenv("AUREA_MOCK_TIMES")) { const char* p = t; while (*p) { char* q = nullptr; times.push_back(std::strtod(p, &q)); p = *q ? q + 1 : q; } }
    const u32 side = std::getenv("AUREA_MOCK_SIDE") ? static_cast<u32>(std::atoi(std::getenv("AUREA_MOCK_SIDE"))) : 720u;
    test::SyntheticConfig sc;
    Rig r(sc, "look");
    if (!r.ok) { std::printf("(sem GPU) "); return; }
    for (const auto& m : mockup::library().models) {
        if (!only.empty() && ("," + only + ",").find("," + m.id + ",") == std::string::npos) continue;
        AUREA_CHECK(r.e.new_project(W, H, 30.0, nullptr).ok());
        r.comp()->set_background({0.55f, 0.58f, 0.62f, 1.0f});
        r.seek(0.0);
        (void)r.insert(m.id, extra);
        for (f64 t : times.empty() ? std::vector<f64>{m.seconds * 0.6} : times) {
            r.seek(t);
            const auto img = r.shot(side);
            char name[128];
            std::snprintf(name, sizeof name, "%s_%05.2f.png", m.id.c_str(), t);
            (void)test::write_png((fs::path(out) / name).string(), img);
        }
    }
}

// =============================================================================
//  Os 50: montam, cabem, entram e saem, um desfazer, salvar e abrir, campos.
// =============================================================================
AUREA_TEST(MockupAll, AssembleFitEnterExitAndUndo) {
    load_source();
    test::SyntheticConfig sc;
    Rig r(sc, "todos");
    if (!r.ok) { std::printf("(sem GPU) "); return; }
    u32 most = 0, sum = 0;
    for (const auto [W, H] : {std::pair<u32, u32>{1080, 1920}, {1080, 1080}, {1920, 1080}}) {
        for (const auto& m : mockup::library().models) {
            AUREA_CHECK(r.e.new_project(W, H, 30.0, nullptr).ok());
            r.comp()->set_background({0.3f, 0.5f, 0.35f, 1.0f});
            r.comp()->set_duration(FrameIndex{300});
            r.seek(0.5);
            const auto empty = r.shot(480);
            const u64 id = r.insert(m.id);
            const Layer* p = r.layer(id);
            AUREA_CHECK(p != nullptr);
            if (!p) continue;
            AUREA_CHECK_EQ(p->start.value, 15ll);                                   // entrou no cabeçote
            AUREA_CHECK_EQ(p->end.value - p->start.value, std::llround(m.seconds * 30.0));
            AUREA_CHECK_EQ(r.comp()->layers().count(), 1u);                         // um grupo só
            const Composition* in = r.inner(id);
            most = std::max(most, static_cast<u32>(in->order().size()));
            sum += in->order().size();
            if (loose_texts(*in, true)) { std::printf(" <- %s %ux%u", m.id.c_str(), W, H); AUREA_CHECK(false); }
            const f64 t0 = 0.5, t1 = 0.5 + m.seconds;
            r.seek(t0);
            const f64 first = diff(r.shot(480), empty);
            r.seek(t0 + m.seconds * 0.6);
            const auto mid = r.shot(480);
            const f64 full = diff(mid, empty);
            r.seek(t1 - 1.0 / 30.0);
            const f64 last = diff(r.shot(480), empty);
            r.seek(t1 + 0.1);
            AUREA_CHECK(diff(r.shot(480), empty) < 0.01);                           // acabou: não sobra nada
            if (full < 0.4 || first > full * 0.5 || last > full * 0.6) {
                std::printf("\n    %s %ux%u: comeco %.2f meio %.2f fim %.2f", m.id.c_str(), W, H, first, full, last);
                AUREA_CHECK(false);
            }
            if (!m.full && m.fit < 1.0f) if (const u32 n = border(mid, empty); n > 0) { std::printf("\n    %s %ux%u: %u px na borda do quadro", m.id.c_str(), W, H, n); AUREA_CHECK(false); }
            r.undo();                                                               // um desfazer tira tudo
            AUREA_CHECK_EQ(r.comp()->layers().count(), 0u);
            AUREA_CHECK_EQ(r.comp()->duration().value, 300ll);
        }
    }
    const usize n = mockup::library().models.size();
    std::printf(" %zu modelos x 3 formatos, camadas: media %.1f, maximo %u ", n, static_cast<f64>(sum) / (3.0 * static_cast<f64>(n)), most);
}

AUREA_TEST(MockupAll, FieldsThemeColorSaveAndOpen) {
    load_source();
    test::SyntheticConfig sc;
    Rig r(sc, "campos");
    if (!r.ok) { std::printf("(sem GPU) "); return; }
    u32 texts = 0, medias = 0, numbers = 0, lines = 0, themes = 0;
    for (const auto& m : mockup::library().models) {
        AUREA_CHECK(r.e.new_project(1080, 1920, 30.0, nullptr).ok());
        r.seek(0.0);
        const u64 id = r.insert(m.id);
        const std::string at = ",\"layer\":" + std::to_string(id);
        const f64 when = m.seconds * 0.6;
        r.seek(when);
        const auto base = r.shot(480);
        auto changed = [&](const char* what, const std::string& field, f64 least) {
            r.seek(when);
            const f64 d = diff(r.shot(480), base);
            if (d <= least) { std::printf("\n    %s: %s %s nao mudou a imagem (%.4f)", m.id.c_str(), what, field.c_str(), d); AUREA_CHECK(false); }
            r.undo();
            r.seek(when);
            const f64 back = diff(r.shot(480), base);
            if (back > 0.0) { std::printf("\n    %s: desfazer %s %s deixou %.4f", m.id.c_str(), what, field.c_str(), back); AUREA_CHECK(false); }
        };
        for (const auto& f : m.fields) {
            const std::string head = "{\"op\":\"set\"" + at + ",\"field\":\"" + f.id + "\",\"value\":\"";
            if (f.type == "text") {
                ++texts;
                r.ask(head + "Um texto bem mais comprido para provar o encaixe 2048\"}");
                if (loose_texts(*r.inner(id), true)) { std::printf(" <- %s.%s", m.id.c_str(), f.id.c_str()); AUREA_CHECK(false); }
                changed("texto", f.id, 0.0);
            } else if (f.type == "lines") {
                ++lines;
                r.ask(head + "Primeira linha nova\\nSegunda linha nova\\nTerceira linha nova\"}");
                changed("falas", f.id, 0.0);
            } else if (f.type == "number") {
                ++numbers;
                const bool low = std::strtod(f.def.c_str(), nullptr) > (f.lo + f.hi) * 0.5f;
                r.ask(head + std::to_string(low ? f.lo : f.hi) + "\"}");
                changed("numero", f.id, 0.0);
            } else {
                ++medias;
                const json::Value b = r.ask("{\"op\":\"begin\"}");
                const u32 iw = 320, ih = 200;
                std::vector<u8> px(iw * ih * 4);
                for (u32 i = 0; i < iw * ih; ++i) { px[i * 4] = 250; px[i * 4 + 1] = static_cast<u8>(i % iw); px[i * 4 + 2] = 20; px[i * 4 + 3] = 255; }
                const auto im = r.e.import_image(px.data(), iw, ih, "foto", "foto.png");
                AUREA_CHECK(im.ok());
                const json::Value res = r.ask("{\"op\":\"media\"" + at + ",\"field\":\"" + f.id + "\",\"from\":" + std::to_string(*im) +
                                              ",\"mark\":" + std::to_string(static_cast<i64>(b.get("mark")->number)) +
                                              ",\"frames\":" + std::to_string(static_cast<i64>(b.get("frames")->number)) + "}");
                (void)res;
                AUREA_CHECK_EQ(r.comp()->layers().count(), 1u);
                changed("imagem", f.id, 0.02);
                AUREA_CHECK_EQ(r.comp()->layers().count(), 1u);
            }
        }
        r.ask("{\"op\":\"set\"" + at + ",\"field\":\"accent\",\"value\":\"#21C7A8\"}");
        changed("cor", "accent", 0.0);
        if (m.hasTheme) {
            ++themes;
            r.ask("{\"op\":\"set\"" + at + ",\"field\":\"theme\",\"value\":\"" + (m.light ? "dark" : "light") + "\"}");
            changed("tema", "theme", 0.3);
        }
        r.ask("{\"op\":\"duration\"" + at + ",\"seconds\":9.5}");
        AUREA_CHECK_EQ(r.layer(id)->end.value - r.layer(id)->start.value, 285ll);
        r.undo();
        // Salvar, abrir e continuar editável e igual.
        const std::string path = (r.docs / "um.aurea").string();
        AUREA_CHECK(r.e.save_project(path.c_str()).ok());
        AUREA_CHECK(r.e.new_project(640, 360, 30.0, nullptr).ok());
        AUREA_CHECK(r.e.load_project(path.c_str()).ok());
        r.seek(when);
        const f64 d = diff(r.shot(480), base);
        if (d > 0.0) { std::printf("\n    %s: reaberto difere %.4f", m.id.c_str(), d); AUREA_CHECK(false); }
        const json::Value again = r.ask("{\"op\":\"fields\",\"lang\":\"pt\"" + at + "}");
        AUREA_CHECK(again.get("model") && again.get("model")->string == m.id);
        AUREA_CHECK_EQ(again.get("fields")->array.size(), m.fields.size());
    }
    std::printf(" campos: %u textos, %u imagens, %u numeros, %u de linhas, %u temas ", texts, medias, numbers, lines, themes);
}

/// Os textos de fábrica cabem nos 8 idiomas.
AUREA_TEST(MockupAll, EveryLanguageFits) {
    load_source();
    test::SyntheticConfig sc;
    Rig r(sc, "idiomas");
    if (!r.ok) { std::printf("(sem GPU) "); return; }
    for (const char* lang : mockup::kLangs) {
        AUREA_CHECK(r.e.new_project(1080, 1920, 30.0, nullptr).ok());
        for (const auto& m : mockup::library().models) {
            const json::Value v = r.ask("{\"op\":\"insert\",\"id\":\"" + m.id + "\",\"lang\":\"" + lang + "\"}");
            const Composition* in = r.inner(static_cast<u64>(v.get("layer")->number));
            if (loose_texts(*in, true)) { std::printf(" <- %s %s", m.id.c_str(), lang); AUREA_CHECK(false); }
        }
    }
}

/// Um gesto inteiro (arrasto, digitação, importar) é um desfazer só.
AUREA_TEST(MockupAll, GestureIsOneUndo) {
    load_source();
    test::SyntheticConfig sc;
    sc.width = 320; sc.height = 180; sc.audioRate = 48000; sc.audioSeconds = 20.0; sc.audioBpm = 120.0;
    Rig r(sc, "gesto");
    if (!r.ok) { std::printf("(sem GPU) "); return; }
    AUREA_CHECK(r.e.new_project(1080, 1920, 30.0, nullptr).ok());
    r.seek(0.0);
    const u64 id = r.insert("player_cartao");
    const std::string at = ",\"layer\":" + std::to_string(id);
    auto mark = [&] { return ",\"mark\":" + std::to_string(static_cast<i64>(r.ask("{\"op\":\"begin\"}").get("mark")->number)); };
    auto value = [&](const std::string& f) {
        const json::Value v = r.ask("{\"op\":\"fields\"" + at + "}");
        for (const auto& x : v.get("fields")->array) if (x.get("id")->string == f) return x.get("value")->string;
        return std::string("?");
    };
    const std::string was = value("title");
    const std::string m1 = mark();
    for (const char* t : {"N", "No", "Nov", "Nova"}) r.ask("{\"op\":\"set\"" + at + m1 + ",\"field\":\"title\",\"value\":\"" + t + "\"}");
    AUREA_CHECK_EQ(value("title"), std::string("Nova"));
    r.undo();
    AUREA_CHECK_EQ(value("title"), was);
    const i64 end = r.layer(id)->end.value;
    const std::string m2 = mark();
    for (int i = 1; i < 9; ++i) r.ask("{\"op\":\"duration\"" + at + m2 + ",\"seconds\":" + std::to_string(5 + i) + "}");
    AUREA_CHECK(r.layer(id)->end.value != end);
    r.undo();
    AUREA_CHECK_EQ(r.layer(id)->end.value, end);
    // Importar a música e ligar: um desfazer tira as duas coisas.
    const std::string m3 = mark();
    const u64 music = r.import_music();
    r.ask("{\"op\":\"music\"" + at + m3 + ",\"music\":" + std::to_string(music) + "}");
    AUREA_CHECK_EQ(value("title"), std::string("Minha Faixa"));
    AUREA_CHECK_EQ(value("artist"), std::string("Banda Teste"));
    AUREA_CHECK_EQ(r.comp()->layers().count(), 2u);
    r.undo();
    AUREA_CHECK_EQ(r.comp()->layers().count(), 1u);
    AUREA_CHECK_EQ(value("title"), was);
    // Inserir já com a música importada: idem.
    const std::string m4 = mark();
    const u64 other = r.import_music();
    (void)r.insert("barras", m4 + ",\"music\":" + std::to_string(other));
    AUREA_CHECK_EQ(r.comp()->layers().count(), 3u);
    r.undo();
    AUREA_CHECK_EQ(r.comp()->layers().count(), 1u);
}

// =============================================================================
//  O player: tempo e barra exatos com a música aparada, deslocada, acelerada,
//  dividida; tocar, pular e exportar iguais.
// =============================================================================
namespace {
struct Reading { std::string clock, total; f64 bar = -1.0; bool playing = false; };
Reading read_player(Rig& r, u64 id, i64 frame) {
    Reading out;
    const mockup::Model* m = mockup::library().find("player_cartao");
    const Composition* in = r.inner(id);
    const Layer* p = r.layer(id);
    if (!in || !p || !in->mockup()) return out;
    expr::Scope scope(r.e.project()->timeline());
    const f64 local = static_cast<f64>(frame - p->start.value + p->offset.value);
    const auto& ids = in->mockup()->layers;
    for (usize i = 0; i < ids.size(); ++i) {
        const Layer* l = in->layer(ids[i]);
        if (!l) continue;
        if (l->kind == LayerKind::Text && m->lines[i].expr == "music(\"clock\")") { TextData t = l->text; (void)expr::apply_source_expression(*l, local, t); out.clock = t.content; }
        if (l->kind == LayerKind::Text && m->lines[i].expr == "music(\"clockTotal\")") { TextData t = l->text; (void)expr::apply_source_expression(*l, local, t); out.total = t.content; }
        for (const auto& a : m->lines[i].anims) {
            if (a.prop == "te" && a.expr == "100*music(\"progress\")") out.bar = vector::evaluate_group(l->shape.vector.groups[static_cast<usize>(a.group)], l->tracks, static_cast<u32>(a.group), local).trim.end;
        }
    }
    return out;
}
}

AUREA_TEST(MockupPlayer, FollowsTrimMoveSpeedAndSplit) {
    load_source();
    test::SyntheticConfig sc;
    sc.width = 0; sc.height = 0; sc.audioRate = 48000; sc.audioSeconds = 20.0; sc.audioBpm = 120.0;
    Rig r(sc, "player");
    if (!r.ok) { std::printf("(sem GPU) "); return; }
    AUREA_CHECK(r.e.new_project(1080, 1920, 30.0, nullptr).ok());
    r.comp()->set_duration(FrameIndex{900});
    const u64 music = r.import_music();
    r.seek(0.0);
    const u64 id = r.insert("player_cartao", ",\"seconds\":30,\"music\":" + std::to_string(music));
    // Primeiro contando a música inteira; o trecho usado tem o teste dele.
    (void)r.ask("{\"op\":\"set\",\"layer\":" + std::to_string(id) + ",\"field\":\"span\",\"value\":\"full\"}");
    u32 points = 0;
    f64 worst = 0.0;
    // `source` = o segundo da música que TEM de estar tocando no quadro, pela conta da camada (a do mixer).
    auto check = [&](const char* what, auto source) {
        for (i64 f = 0; f < 900; f += 7) {
            const f64 want = source(f);
            const Reading got = read_player(r, id, f);
            const f64 bar = want / 20.0 * 100.0;
            worst = std::max(worst, std::fabs(got.bar - bar));
            ++points;
            if (std::fabs(got.bar - bar) > 0.02 || got.clock != mockup::clock_text(want) || got.total != "0:20") {
                std::printf("\n    %s quadro %lld: barra %.3f (esperado %.3f) relogio %s (esperado %s) total %s", what, static_cast<long long>(f), got.bar, bar,
                            got.clock.c_str(), mockup::clock_text(want).c_str(), got.total.c_str());
                AUREA_CHECK(false);
                return;
            }
        }
    };
    auto inside = [&](i64 f, i64 s, i64 e) { return std::clamp<i64>(f, s, e - 1); };
    check("inteira", [&](i64 f) { return inside(f, 0, 600) / 30.0; });
    r.range(music, 90, 390, 0);                                   // deslocada e cortada no fim
    check("deslocada", [&](i64 f) { return (inside(f, 90, 390) - 90) / 30.0; });
    r.range(music, 90, 390, 150);                                 // aparada no começo: entra nos 5 s
    check("aparada", [&](i64 f) { return (inside(f, 90, 390) - 90 + 150) / 30.0; });
    r.range(music, 0, 600, 0);
    AUREA_CHECK(r.e.set_layer_speed_baked(music, 2.0f));          // 2x: 10 s no projeto
    {
        const Layer* l = r.layer(music);
        const i64 s = l->start.value, e = l->end.value;
        AUREA_CHECK_EQ(e - s, 300ll);
        check("2x", [&](i64 f) { return (inside(f, s, e) - s) * 2 / 30.0; });
    }
    r.undo();
    AUREA_CHECK(r.e.set_layer_speed_baked(music, 0.5f));
    {
        const Layer* l = r.layer(music);
        const i64 s = l->start.value, e = l->end.value;
        check("0,5x", [&](i64 f) { return (inside(f, s, e) - s) * 0.5 / 30.0; });
    }
    r.undo();
    // Dividida em 8 s e a segunda parte andando 2 s para a frente.
    Command cut{};
    cut.type = CommandType::LayerSplit;
    cut.layer_split.layer = LayerId::unpack(music);
    cut.layer_split.at = FrameIndex{240};
    AUREA_CHECK(r.e.apply_command(cut).ok());
    u64 second = 0;
    r.comp()->layers().for_each([&](LayerId l, const Layer& x) { if (x.kind == LayerKind::Audio && x.start.value == 240) second = l.pack(); });
    AUREA_CHECK(second != 0);
    if (second) {
        const i64 off = r.layer(second)->offset.value;
        r.range(second, 300, 660, off);
        check("dividida", [&](i64 f) { return f < 240 ? f / 30.0 : f < 300 ? 239 / 30.0 : (inside(f, 300, 660) - 300 + 240) / 30.0; });
    }
    // O player também anda e é aparado: a música continua mandando.
    r.range(id, 60, 860, 45);
    for (i64 f = 60; f < 860; f += 13) {
        const f64 want = f < 240 ? f / 30.0 : f < 300 ? 239 / 30.0 : std::min<i64>(f - 60, 599) / 30.0;
        const Reading got = read_player(r, id, f);
        ++points;
        if (std::fabs(got.bar - want * 5.0) > 0.02) { std::printf("\n    player deslocado, quadro %lld: %.3f, esperado %.3f", static_cast<long long>(f), got.bar, want * 5.0); AUREA_CHECK(false); break; }
    }
    std::printf(" %u pontos, maior erro da barra %.5f %% ", points, worst);
}

/// Mudar a duração do som muda a barra, o relógio e a duração escrita.
AUREA_TEST(MockupPlayer, DurationChangesTheBar) {
    load_source();
    test::SyntheticConfig sc;
    sc.width = 0; sc.height = 0; sc.audioRate = 48000; sc.audioSeconds = 20.0; sc.audioBpm = 120.0;
    Rig r(sc, "duracao");
    if (!r.ok) { std::printf("(sem GPU) "); return; }
    AUREA_CHECK(r.e.new_project(1080, 1920, 30.0, nullptr).ok());
    r.comp()->set_duration(FrameIndex{900});
    const u64 music = r.import_music();
    r.seek(0.0);
    const u64 id = r.insert("player_cartao", ",\"seconds\":30,\"music\":" + std::to_string(music));
    u32 points = 0;
    f64 worst = 0.0;
    auto check = [&](const char* what, f64 total, auto heard) {
        for (i64 f = 0; f < 900; f += 7) {
            const f64 want = heard(f), bar = want / total * 100.0;
            const Reading got = read_player(r, id, f);
            worst = std::max(worst, std::fabs(got.bar - bar));
            ++points;
            if (std::fabs(got.bar - bar) > 0.02 || got.clock != mockup::clock_text(want) || got.total != mockup::clock_text(total)) {
                std::printf("\n    %s quadro %lld: barra %.3f (esperado %.3f) relogio %s (esperado %s) total %s", what, static_cast<long long>(f), got.bar, bar,
                            got.clock.c_str(), mockup::clock_text(want).c_str(), got.total.c_str());
                AUREA_CHECK(false);
                return;
            }
        }
        std::printf("\n    %s: aos 5 s a barra marca %.1f %% de %s", what, read_player(r, id, 150).bar, read_player(r, id, 150).total.c_str());
    };
    auto within = [](i64 f, i64 s, i64 e) { return static_cast<f64>(std::clamp<i64>(f - s, 0, e - s)) / 30.0; };
    check("20 s", 20.0, [&](i64 f) { return within(f, 0, 600); });
    r.range(music, 0, 300, 0);
    check("aparada para 10 s", 10.0, [&](i64 f) { return within(f, 0, 300); });
    r.undo();
    check("desfeito", 20.0, [&](i64 f) { return within(f, 0, 600); });
    r.range(music, 60, 420, 150);
    check("12 s do meio", 12.0, [&](i64 f) { return within(f, 60, 420); });
    r.range(music, 0, 600, 0);
    AUREA_CHECK(r.e.set_layer_speed_baked(music, 2.0f));
    check("2x", 10.0, [&](i64 f) { return within(f, 0, 300); });
    r.undo();
    // Dividida e com um buraco: o trecho é a soma dos pedaços.
    Command cut{};
    cut.type = CommandType::LayerSplit;
    cut.layer_split.layer = LayerId::unpack(music);
    cut.layer_split.at = FrameIndex{240};
    AUREA_CHECK(r.e.apply_command(cut).ok());
    u64 second = 0;
    r.comp()->layers().for_each([&](LayerId l, const Layer& x) { if (x.kind == LayerKind::Audio && x.start.value == 240) second = l.pack(); });
    AUREA_CHECK(second != 0);
    if (second) {
        r.range(second, 300, 480, r.layer(second)->offset.value);
        check("dividida", 14.0, [&](i64 f) { return within(f, 0, 240) + within(f, 300, 480); });
    }
    std::printf("\n    %u pontos, maior erro da barra %.5f %% ", points, worst);
}

AUREA_TEST(MockupPlayer, PlaySeekAndExportAreEqual) {
    load_source();
    test::SyntheticConfig sc;
    sc.width = 0; sc.height = 0; sc.audioRate = 48000; sc.audioSeconds = 20.0; sc.audioBpm = 120.0;
    Rig r(sc, "igual");
    if (!r.ok) { std::printf("(sem GPU) "); return; }
    for (const char* model : {"player_cartao", "barras", "circulo_som"}) {
        AUREA_CHECK(r.e.new_project(540, 960, 30.0, nullptr).ok());
        const u64 music = r.import_music();
        r.comp()->set_duration(FrameIndex{60});
        r.seek(0.0);
        const u64 id = r.insert(model, ",\"seconds\":2,\"music\":" + std::to_string(music));
        r.range(music, -30, 570, 0);
        r.comp()->set_duration(FrameIndex{60});              // a música sobra dos dois lados
        AUREA_CHECK(r.ask("{\"op\":\"wait\",\"layer\":" + std::to_string(id) + ",\"ms\":30000}").get("ready")->boolean);
        // Em ordem, como o playback; depois em ordem trocada, como quem pula.
        std::vector<test::Image8> walk(60);
        for (i64 f = 0; f < 60; ++f) { r.seek(f / 30.0); walk[static_cast<usize>(f)] = r.shot(960); }
        f64 jump = 0.0, moved = 0.0;
        for (i64 k = 0; k < 60; ++k) { const i64 f = (k * 37) % 60; r.seek(f / 30.0); jump = std::max(jump, diff(r.shot(960), walk[static_cast<usize>(f)])); }
        for (i64 f = 21; f < 40; ++f) moved += diff(walk[static_cast<usize>(f)], walk[static_cast<usize>(f - 1)]);
        AUREA_CHECK_EQ(jump, 0.0);
        AUREA_CHECK(moved > 0.05);                          // e não é uma imagem parada
        // Tocando de verdade: o quadro em que parou é o mesmo do pulo.
        r.seek(0.0);
        Command play{}; play.type = CommandType::PlaybackPlay;
        AUREA_CHECK(r.e.apply_command(play).ok());
        for (int i = 0; i < 400 && r.e.read_status().playhead.value < 31; ++i) { (void)r.e.render_frame(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        Command pause{}; pause.type = CommandType::PlaybackPause;
        AUREA_CHECK(r.e.apply_command(pause).ok());
        const i64 at = r.e.read_status().playhead.value;
        AUREA_CHECK(at > 0 && at < 60);
        const f64 live = at >= 0 && at < 60 ? diff(r.shot(960), walk[static_cast<usize>(at)]) : 999.0;
        AUREA_CHECK_EQ(live, 0.0);
        // Exportação: o plano Y contra a luma da captura (BT.709 limitado).
        r.capture = {};
        ExportSettings s;                                    // lado maior x lado menor: sai 540x960
        s.width = 960; s.height = 540; s.fps = 30.0; s.dither = false;
        const std::string out = (r.docs / "saida.mp4").string();
        const Status st = r.e.start_export(s, out.c_str());
        if (!st.ok()) std::printf("\n    export: %d %s", st.raw(), std::string(st.detail()).c_str());
        AUREA_CHECK(st.ok());
        if (!st.ok()) break;
        for (int i = 0; i < 6000 && !r.e.export_progress().finished; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        AUREA_CHECK_EQ(r.capture.luma.size(), usize{60});
        f64 worst = 0.0, peak = 0.0;
        for (usize f = 0; f < r.capture.luma.size() && f < 60; ++f) {
            const auto& im = walk[f];
            if (im.width != r.capture.w || im.height != r.capture.h) { std::printf("\n    previa %ux%u, arquivo %ux%u", im.width, im.height, r.capture.w, r.capture.h); AUREA_CHECK(false); break; }
            f64 sum = 0.0;
            for (usize i = 0; i < r.capture.luma[f].size(); ++i) {
                const f64 y = 16.0 + (0.2126 * im.rgba[i * 4] + 0.7152 * im.rgba[i * 4 + 1] + 0.0722 * im.rgba[i * 4 + 2]) * 219.0 / 255.0;
                const f64 d = std::fabs(y - r.capture.luma[f][i]);
                sum += d;
                peak = std::max(peak, d);
            }
            worst = std::max(worst, sum / static_cast<f64>(r.capture.luma[f].size()));
        }
        AUREA_CHECK(worst < 0.6 && peak < 4.0);
        std::printf("\n    %s: pular %.4f, tocar (quadro %lld) %.4f, exportar: media %.3f, maior %.2f (niveis de 8 bits); som %lld amostras", model, jump,
                    static_cast<long long>(at), live, worst, peak, static_cast<long long>(r.capture.samples));
    }
}

/// O som manda nas barras: volume baixo encolhe, mudo zera, a batida aparece.
AUREA_TEST(MockupPlayer, EnvelopeFollowsSoundAndVolume) {
    test::SyntheticConfig sc;
    sc.width = 0; sc.height = 0; sc.audioRate = 48000; sc.audioSeconds = 10.0; sc.audioBpm = 120.0;
    test::SyntheticFactory f(sc);
    audio::AudioAssetRef ref;
    ref.path = "x";
    ref.durationSamples = 480000;
    const auto env = audio::compute_music_envelope(&f, ref);
    AUREA_CHECK(env != nullptr);
    if (!env) return;
    AUREA_CHECK(std::fabs(env->seconds - 10.0) < 0.05);
    f32 lo = 1.0f, hi = 0.0f;
    for (f64 t = 2.0; t < 4.0; t += 1.0 / 60.0) { const f32 v = env->at(t, 17); lo = std::min(lo, v); hi = std::max(hi, v); AUREA_CHECK(v >= 0.0f && v <= 1.0f); }
    std::printf(" grave de %.2f a %.2f na batida ", lo, hi);
    AUREA_CHECK(hi - lo > 0.15f);
    const auto again = audio::compute_music_envelope(&f, ref);
    AUREA_CHECK(again && again->rows == env->rows);
}

/// Quanto cada modelo custa na prévia (1080x1920 pedido a 540 de largura, como o palco do celular).
AUREA_TEST(MockupCost, Preview) {
    if (!std::getenv("AUREA_MOCK_COST")) { std::printf("(sem AUREA_MOCK_COST: pulado) "); return; }
    load_source();
    test::SyntheticConfig sc;
    Rig r(sc, "custo");
    if (!r.ok) { std::printf("(sem GPU) "); return; }
    auto run = [&](const char* id) {
        AUREA_CHECK(r.e.new_project(1080, 1920, 30.0, nullptr).ok());
        r.comp()->set_duration(FrameIndex{180});
        r.seek(0.0);
        if (id) (void)r.insert(id, ",\"seconds\":6");
        std::vector<f64> ms;
        for (int f = 0; f < 90; ++f) {
            r.seek(f * 2 / 30.0);
            const auto t0 = std::chrono::steady_clock::now();
            (void)r.shot(960);
            ms.push_back(std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count());
        }
        std::sort(ms.begin(), ms.end());
        return std::pair<f64, f64>{ms[ms.size() / 2], ms[ms.size() * 95 / 100]};
    };
    (void)run(nullptr);
    const auto zero = run(nullptr);
    std::printf("\n    vazio %.2f ms (p95 %.2f)", zero.first, zero.second);
    for (const auto& m : mockup::library().models) { const auto c = run(m.id.c_str()); std::printf("\n    custo %-18s %.2f ms  p95 %.2f", m.id.c_str(), c.first - zero.first, c.second); }
}

/// Quadros em sequência: AUREA_MOCK_SEQ=pasta, AUREA_MOCK_ONLY, AUREA_MOCK_SIZE, AUREA_MOCK_SIDE, AUREA_MOCK_FPS,
/// AUREA_MOCK_SECONDS (0 = o do modelo), AUREA_MOCK_BG=#rrggbb. Com AUREA_MOCK_WAV, a música entra ligada.
AUREA_TEST(MockupLook, Sequence) {
    load_source();
    const char* out = std::getenv("AUREA_MOCK_SEQ");
    if (!out) { std::printf("(sem AUREA_MOCK_SEQ: pulado) "); return; }
    auto env = [](const char* n, const char* d) { const char* v = std::getenv(n); return std::string(v ? v : d); };
    u32 W = 1080, H = 1920;
    (void)std::sscanf(env("AUREA_MOCK_SIZE", "1080x1920").c_str(), "%ux%u", &W, &H);
    const std::string only = env("AUREA_MOCK_ONLY", "");
    const u32 side = static_cast<u32>(std::atoi(env("AUREA_MOCK_SIDE", "720").c_str()));
    const f64 fps = std::atof(env("AUREA_MOCK_FPS", "30").c_str());
    const f64 want = std::atof(env("AUREA_MOCK_SECONDS", "0").c_str());
    Vec4 bg{0.1f, 0.1f, 0.12f, 1.0f};
    (void)mockup::parse_hex(env("AUREA_MOCK_BG", "#17191F"), bg);
    test::SyntheticConfig sc;
    sc.width = 0; sc.height = 0;
    Rig r(sc, "seq");
    if (!r.ok) { std::printf("(sem GPU) "); return; }
    for (const auto& m : mockup::library().models) {
        if (!only.empty() && ("," + only + ",").find("," + m.id + ",") == std::string::npos) continue;
        AUREA_CHECK(r.e.new_project(W, H, 30.0, nullptr).ok());
        r.comp()->set_background({bg.x, bg.y, bg.z, 1.0f});
        std::string extra = env("AUREA_MOCK_EXTRA", "");
        const f64 seconds = want > 0 ? want : m.seconds;
        extra += ",\"seconds\":" + std::to_string(seconds);
        if (std::getenv("AUREA_MOCK_WAV") && m.music) {
            const u64 music = r.import_music();
            if (const f64 cut = std::atof(env("AUREA_MOCK_CUT", "0").c_str()); cut > 0.0) r.range(music, 0, std::llround(cut * 30.0), 0);   // a música aparada
            extra += ",\"music\":" + std::to_string(music);
        }
        r.seek(0.0);
        const u64 id = r.insert(m.id, extra);
        if (std::getenv("AUREA_MOCK_WAV") && m.music) (void)r.ask("{\"op\":\"wait\",\"layer\":" + std::to_string(id) + "}");
        // Nas prévias da biblioteca a peça fica no meio do cartão.
        if (std::getenv("AUREA_MOCK_CENTER") && !m.full) if (Layer* l = r.comp()->layer(LayerId::unpack(id))) {
            const f32 dy = static_cast<f32>(H) * 0.5f - l->transform.position.y;
            l->transform.position.y += dy;
            r.comp()->touch();
        }
        fs::create_directories(fs::path(out) / m.id);
        const int n = static_cast<int>(std::lround(seconds * fps));
        for (int f = 0; f < n; ++f) {
            r.seek(f / fps);
            char name[32];
            std::snprintf(name, sizeof name, "%04d.png", f);
            (void)test::write_png((fs::path(out) / m.id / name).string(), r.shot(side));
        }
    }
}
