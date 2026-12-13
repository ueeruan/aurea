// =============================================================================
//  Substituir mídia (camada mantém tudo, tempo encolhe com clipe curto, um
//  desfazer) e arquivo do projeto (pacote com/sem mídia, religar, versão
//  futura, arquivo que não é projeto, nunca sobrescreve).
// =============================================================================
#include "TestFramework.hpp"
#include "SyntheticVideo.hpp"

#include "aurea/Engine.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/project/ProjectPackage.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/project/Serialization.hpp"
#include "aurea/export/ImageEncode.hpp"
#include "aurea/media/ImageResample.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

using namespace aurea;
using namespace aurea::test;

namespace {

namespace fs = std::filesystem;

std::string s8(const fs::path& p) {
    const auto u = p.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

/// Dois clipes sintéticos: "longo" (10 s) e "curto" (2 s, outro tamanho).
class TwoClips final : public VideoSourceFactory {
public:
    TwoClips() : longo_(cfg(300, 64, 36)), curto_(cfg(60, 32, 32)) {}
    bool probe(const char* path, MediaProbe& out) override { return pick(path).probe(path, out); }
    std::unique_ptr<VideoDecoderBackend> open_video(const Asset& a, MediaPriority p) override {
        return pick(a.sourcePath.c_str()).open_video(a, p);
    }
    std::unique_ptr<audio::AudioDecoderBackend> open_audio(const char*) override { return nullptr; }

private:
    static SyntheticConfig cfg(u32 frames, u32 w, u32 h) {
        SyntheticConfig c;
        c.frameCount = frames;
        c.width = w;
        c.height = h;
        return c;
    }
    SyntheticFactory& pick(const char* path) { return std::string(path).find("curto") != std::string::npos ? curto_ : longo_; }
    SyntheticFactory longo_, curto_;
};

class UpgradeClips final : public VideoSourceFactory {
public:
    static SyntheticConfig config(u32 width, u32 height, u32 frames, f64 tone = 440.0) {
        SyntheticConfig c;
        c.width = width;
        c.height = height;
        c.frameCount = frames;
        c.audioRate = 48000;
        c.audioSeconds = frames / c.fps;
        c.audioFreq = tone;
        return c;
    }

    bool probe(const char* path, MediaProbe& out) override { return pick(path).probe(path, out); }
    std::unique_ptr<VideoDecoderBackend> open_video(const Asset& a, MediaPriority p) override {
        return pick(a.sourcePath.c_str()).open_video(a, p);
    }
    std::unique_ptr<audio::AudioDecoderBackend> open_audio(const char* path) override {
        return pick(path).open_audio(path);
    }

private:
    SyntheticFactory& pick(std::string_view path) {
        if (path.ends_with("upgrade-wrong-audio.mp4")) return wrongAudio_;
        if (path.ends_with("upgrade-unrelated.mp4")) return unrelated_;
        if (path.ends_with("upgrade-high.mp4")) return high_;
        return low_;
    }

    SyntheticFactory low_{config(64, 36, 90)};
    SyntheticFactory high_{config(128, 72, 150)};
    SyntheticFactory wrongAudio_{config(128, 72, 150, 880.0)};
    SyntheticFactory unrelated_{[] {
        auto c = config(128, 72, 150);
        c.pattern = SyntheticPattern::FrameGray;
        return c;
    }()};
};

struct Rig {
    TwoClips factory;
    Engine e;
    LayerId layer{};
    Rig() {
        EngineConfig ec;
        ec.workerCount = 2;
        ec.memoryBudgetBytes = 64ull << 20;
        ec.disableAutosave = true;
        ec.mediaFactory = &factory;
        AUREA_CHECK(e.initialize(ec).ok());
        AUREA_CHECK(e.new_project(64, 36, 30.0, nullptr).ok());
        VideoImport vi;
        vi.sourcePath = "longo.mp4";
        vi.displayName = "longo";
        auto id = e.import_video(vi);
        AUREA_CHECK(id.ok());
        if (id.ok()) layer = LayerId::unpack(*id);
    }
    ~Rig() { e.shutdown(); }
    Composition* comp() { return e.project()->timeline().composition(e.project()->timeline().current()); }
    Layer* L() { return comp()->layer(layer); }
};

void write_text(const std::string& path, const std::string& text) {
    std::FILE* f = fileio::open_file(path, "wb");
    AUREA_CHECK(f != nullptr);
    if (!f) return;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
}

std::string read_text(const std::string& path) {
    std::string out;
    std::FILE* f = fileio::open_file(path, "rb");
    if (!f) return out;
    char buf[4096];
    usize n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    std::fclose(f);
    return out;
}

fs::path scratch(const char* name) {
    const fs::path dir = fs::temp_directory_path() / "aurea_pacote_teste" / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

} // namespace

AUREA_TEST(ReplaceMedia, AudioLayerSwapsOnlyTheSoundAndUndoes) {
    UpgradeClips factory;
    Engine e;
    EngineConfig ec;
    ec.workerCount = 2;
    ec.memoryBudgetBytes = 64ull << 20;
    ec.disableAutosave = true;
    ec.mediaFactory = &factory;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(64, 36, 30.0, nullptr).ok());
    const auto added = e.import_audio(VideoImport{"upgrade-high.mp4", "longa"});   // 5 s
    AUREA_CHECK(added.ok());
    if (!added.ok()) { e.shutdown(); return; }
    const auto layer = [&] { return e.project()->timeline().composition(e.project()->timeline().current())->layer(LayerId::unpack(*added)); };
    layer()->gain = 0.5f;
    const AssetId before = layer()->source;
    AUREA_CHECK_EQ(layer()->end.value, i64{150});

    const auto swapped = e.replace_layer_video(*added, VideoImport{"curta.m4a", "curta"});   // 3 s
    AUREA_CHECK(swapped.ok() && *swapped == *added);
    AUREA_CHECK(layer()->kind == LayerKind::Audio && layer()->source != before);
    AUREA_CHECK_EQ(layer()->end.value, i64{90});
    AUREA_CHECK_NEAR(layer()->gain, 0.5f, 1e-6f);
    AUREA_CHECK(layer()->name == "curta");
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK(layer()->source == before && layer()->name == "longa");
    AUREA_CHECK_EQ(layer()->end.value, i64{150});
    // Nome dado pela pessoa não é trocado.
    layer()->name = "Minha trilha";
    AUREA_CHECK(e.replace_layer_video(*added, VideoImport{"curta.m4a", "curta"}).ok());
    AUREA_CHECK(layer()->name == "Minha trilha");
    e.shutdown();
}

AUREA_TEST(ReplaceMedia, KeepsLayerStateClampsShortClipAndUndoes) {
    Rig r;
    Layer* l = r.L();
    AUREA_CHECK(l != nullptr);
    if (!l) return;
    l->transform.position = Vec3{10.0f, 12.0f, 0.0f};
    l->transform.rotation.z = 30.0f;
    l->offset = FrameIndex{30};
    l->end = FrameIndex{200};
    Mask m;
    m.id = 1;
    m.points = {{Vec2{64.0f, 36.0f}}, {Vec2{0.0f, 0.0f}}, {Vec2{64.0f, 0.0f}}};
    l->masks.push_back(m);
    Command fx;
    fx.type = CommandType::EffectAdd;
    fx.effect_add.layer = r.layer;
    fx.effect_add.effectType = effect_type_id(effect_keys::kGaussianBlur);
    fx.effect_add.index = kInvalidIndex;
    AUREA_CHECK(r.e.apply_command(fx).ok());
    const AssetId before = r.L()->source;
    const f32 scaleBefore = r.L()->transform.scale.x;

    VideoImport vi;
    vi.sourcePath = "curto.mp4";
    vi.displayName = "curto";
    const auto res = r.e.replace_layer_video(r.layer.pack(), vi);
    AUREA_CHECK(res.ok() && *res == r.layer.pack());
    l = r.L();
    AUREA_CHECK(l->source != before);
    AUREA_CHECK(l->transform.position.x == 10.0f && l->transform.rotation.z == 30.0f);
    AUREA_CHECK_EQ(l->effects.size(), usize{1});
    // 2 s de fonte = 60 quadros; entrada no 30 → cabem 30 quadros.
    AUREA_CHECK_EQ(l->offset.value, i64{30});
    AUREA_CHECK_EQ(l->end.value, i64{30});
    // 32×32 dentro da caixa de 64×36: escala ×(36/32), âncora no centro novo, máscara na proporção.
    AUREA_CHECK_NEAR(l->transform.scale.x, scaleBefore * (36.0f / 32.0f), 1e-4f);
    AUREA_CHECK_NEAR(l->transform.anchor.x, 16.0f, 1e-4f);
    AUREA_CHECK_NEAR(l->transform.anchor.y, 16.0f, 1e-4f);
    AUREA_CHECK_NEAR(l->masks[0].points[0].position.x, 32.0f, 1e-4f);
    AUREA_CHECK_NEAR(l->masks[0].points[0].position.y, 32.0f, 1e-4f);

    Command u;
    u.type = CommandType::Undo;
    AUREA_CHECK(r.e.apply_command(u).ok());
    l = r.L();
    AUREA_CHECK(l->source == before);
    AUREA_CHECK_EQ(l->end.value, i64{200});
    AUREA_CHECK_NEAR(l->transform.anchor.x, 32.0f, 1e-4f);

    // Foto no lugar do vídeo: vira camada de imagem, tempo inteiro.
    std::vector<u8> px(8 * 4 * 4, 255);
    const auto img = r.e.replace_layer_image(r.layer.pack(), px.data(), 8, 4, "foto", "foto.png");
    AUREA_CHECK(img.ok());
    AUREA_CHECK(r.L()->kind == LayerKind::Image && r.L()->end.value == 200);
    AUREA_CHECK(!r.e.replace_layer_image(0xDEAD, px.data(), 8, 4, "x", "x").ok());
}

AUREA_TEST(ReplaceMedia, UsesAvailableImageQuotaAndPreservesUndoOnFailure) {
    Engine e;
    EngineConfig config;
    config.workerCount = 1;
    config.disableAutosave = true;
    config.memoryBudgetBytes = 4ull << 20;
    AUREA_CHECK(e.initialize(config).ok());
    AUREA_CHECK(e.new_project(800, 800, 30.0, "Memory replacement").ok());
    std::vector<u8> original(128 * 128 * 4, 255);
    const auto id = e.import_image(original.data(), 128, 128, "Original", "original.png");
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    auto layer = [&]() -> Layer* {
        return e.project()->timeline().composition(e.project()->timeline().root())->layer(LayerId::unpack(*id));
    };
    const AssetId oldSource = layer()->source;
    layer()->transform.position = {312, 108, 0};
    ImagePixels replacement;
    replacement.width = replacement.height = 800;
    replacement.orientation = 6;
    replacement.rgba.assign(800 * 800 * 4, 120);
    const auto applied = e.replace_layer_image_pixels(*id, std::move(replacement), "Replacement", "replacement.png");
    AUREA_CHECK(applied.ok());
    if (!applied.ok()) return;
    const auto newSource = layer()->source;
    const auto* asset = e.project()->asset(newSource);
    AUREA_CHECK(newSource != oldSource && asset && asset->video.width >= 512 && asset->video.width < 800);
    AUREA_CHECK_NEAR(layer()->transform.position.x, 312.f, 0.001f);

    e.project()->mark_clean();
    const auto depth = e.history().depth();
    const auto assets = e.project()->asset_count();
    const std::vector<u8> tooLarge(800 * 800 * 4, 90);
    AUREA_CHECK_EQ(e.replace_layer_image(*id, tooLarge.data(), 800, 800, "Too large", "other.png").code(),
                   Errc::BudgetExceeded);
    AUREA_CHECK_EQ(e.history().depth(), depth);
    AUREA_CHECK_EQ(e.project()->asset_count(), assets);
    AUREA_CHECK(!e.project()->dirty() && layer()->source == newSource);
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK(layer()->source == oldSource);
}

AUREA_TEST(ReplaceMedia, PaddedRowsAndRotationMatchTheOriginalPixels) {
    constexpr u32 width = 6, height = 4;
    constexpr usize stride = width * 4 + 8;
    std::vector<u8> tight(width * height * 4), padded(stride * height, 13);
    for (u32 y = 0; y < height; ++y) for (u32 x = 0; x < width; ++x) {
        const u8 color[]{u8(19 * x), u8(51 * y), u8(7 * x + y), 255};
        std::copy_n(color, 4, tight.data() + (y * width + x) * 4);
        std::copy_n(color, 4, padded.data() + y * stride + x * 4);
    }
    for (u8 orientation = 1; orientation <= 8; ++orientation) {
        const auto shown = image::oriented_size(width, height, orientation);
        const image::Size target{shown.width / 2, shown.height / 2};
        std::vector<u8> turned(tight.size()), expected(target.width * target.height * 4), actual;
        AUREA_CHECK(image::orient(tight.data(), width, height, orientation, turned.data()));
        AUREA_CHECK(image::resample_area(turned.data(), shown.width, shown.height, expected.data(), target.width, target.height));
        AUREA_CHECK(image::make_display_pixels(padded.data(), width, height, orientation, target, actual, stride));
        AUREA_CHECK(actual == expected);
    }
}

AUREA_TEST(ImproveVideoSource, MatchesWindowAndPreservesEditsOrRejectsCandidate) {
    UpgradeClips factory;
    Engine e;
    EngineConfig ec;
    ec.workerCount = 2;
    ec.memoryBudgetBytes = 64ull << 20;
    ec.disableAutosave = true;
    ec.mediaFactory = &factory;
    AUREA_CHECK(e.initialize(ec).ok());
    AUREA_CHECK(e.new_project(64, 36, 30.0, nullptr).ok());
    const auto imported = e.import_video(VideoImport{"upgrade-low.mp4", "Gravação", 1'000'000});
    AUREA_CHECK(imported.ok());
    if (!imported.ok()) return;
    const LayerId id = LayerId::unpack(*imported);
    auto* comp = e.project()->timeline().composition(e.project()->timeline().current());
    Layer* layer = comp->layer(id);
    layer->start = FrameIndex{15};
    layer->end = FrameIndex{45};
    layer->offset = FrameIndex{42};
    layer->speed = 1.25f;
    layer->reversed = true;
    Command fx;
    fx.type = CommandType::EffectAdd;
    fx.effect_add.layer = id;
    fx.effect_add.effectType = effect_type_id(effect_keys::kGaussianBlur);
    fx.effect_add.index = kInvalidIndex;
    AUREA_CHECK(e.apply_command(fx).ok());
    const Layer before = *comp->layer(id);

    const auto upgrade = [&](const char* path) { return e.replace_layer_video(id.pack(), VideoImport{path, "Alternativa"}, true); };
    AUREA_CHECK(upgrade("upgrade-same-res.mp4").status().code() == Errc::OutOfRange);
    AUREA_CHECK(upgrade("upgrade-unrelated.mp4").status().code() == Errc::ChecksumMismatch);
    AUREA_CHECK(upgrade("upgrade-wrong-audio.mp4").status().code() == Errc::ChecksumMismatch);
    AUREA_CHECK(comp->layer(id)->source == before.source);

    const auto replaced = upgrade("upgrade-high.mp4");
    AUREA_CHECK(replaced.ok());
    if (!replaced.ok()) return;
    AUREA_CHECK_EQ(*replaced, id.pack());
    layer = comp->layer(id);
    const Asset* source = e.project()->asset(layer->source);
    AUREA_CHECK(source && source->video.width == 128 && source->has_audio() && source->windowStartUs == 0);
    AUREA_CHECK(layer->source != before.source && layer->name == before.name);
    AUREA_CHECK(layer->start == before.start && layer->end == before.end && layer->offset == before.offset);
    AUREA_CHECK(layer->speed == before.speed && layer->reversed == before.reversed);
    AUREA_CHECK_EQ(layer->effects.size(), before.effects.size());
    AUREA_CHECK_NEAR(layer->transform.scale.x * 2, before.transform.scale.x, 1e-5f);
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK(e.project()->timeline().composition(e.project()->timeline().current())->layer(id)->source == before.source);
}

AUREA_TEST(ProjectPackage, ExportImportRelinksMediaAndNeverOverwrites) {
    const fs::path dir = scratch("ida_volta");
    const std::string media = s8(dir / "longo.mp4");
    write_text(media, std::string(5000, 'v'));
    const std::string aurea = s8(dir / "origem.aurea");
    {
        Rig r;
        VideoImport vi;
        vi.sourcePath = media;   // "longo" no nome: o clipe de 10 s
        vi.displayName = "longo.mp4";
        AUREA_CHECK(r.e.import_video(vi).ok());
        AUREA_CHECK(r.e.save_project(aurea.c_str()).ok());
        std::vector<package::MediaRef> refs;
        AUREA_CHECK(r.e.project_file_media(aurea.c_str(), refs).ok());
        AUREA_CHECK_EQ(refs.size(), usize{2});   // "longo.mp4" do Rig e o arquivo real
    }

    std::vector<package::MediaRef> refs;
    AUREA_CHECK(package::list_media(aurea, refs).ok());
    std::vector<package::MediaFile> files;
    for (const auto& m : refs) files.push_back({m.stored, m.stored, m.name});
    const std::string pkg = s8(dir / "Meu projeto.aureaproj");
    package::ExportResult ex;
    AUREA_CHECK(package::write_package(aurea, pkg, "Meu projeto", "2.0", files, &ex).ok());
    AUREA_CHECK_EQ(ex.included, 1u);   // "longo.mp4" relativo não existe em disco: pulado
    AUREA_CHECK_EQ(ex.skipped, 1u);
    AUREA_CHECK(!fs::exists(pkg + ".tmp"));

    const std::string out = s8(dir / "importado.aurea");
    const std::string mediaDir = s8(dir / "midia");
    package::ImportResult in;
    AUREA_CHECK(package::read_package(pkg, out, mediaDir, in).ok());
    AUREA_CHECK(in.title == "Meu projeto" && in.appVersion == "2.0");
    AUREA_CHECK_EQ(in.relinked, 1u);
    AUREA_CHECK_EQ(in.missing, 1u);
    std::vector<package::MediaRef> after;
    AUREA_CHECK(package::list_media(out, after).ok());
    bool found = false;
    for (const auto& m : after) {
        if (m.stored.find("midia") != std::string::npos) {
            found = true;
            AUREA_CHECK(read_text(m.stored) == std::string(5000, 'v'));
            AUREA_CHECK(s8(fs::u8path(m.stored).filename()) == "longo.mp4");
        }
    }
    AUREA_CHECK(found);
    // Nunca por cima de um projeto que já existe.
    AUREA_CHECK(package::read_package(pkg, out, mediaDir, in).code() == Errc::AlreadyExists);

    // Sem mídia: o projeto vem, a mídia fica contada como ausente.
    const std::string pkg2 = s8(dir / "so_projeto.aureaproj");
    AUREA_CHECK(package::write_package(aurea, pkg2, "So", "2.0", {}, nullptr).ok());
    package::ImportResult in2;
    AUREA_CHECK(package::read_package(pkg2, s8(dir / "b.aurea"), s8(dir / "midia_b"), in2).ok());
    AUREA_CHECK_EQ(in2.missing, 2u);
    AUREA_CHECK(!fs::exists(dir / "midia_b"));

    // Um `.aurea` solto também serve.
    package::ImportResult in3;
    AUREA_CHECK(package::read_package(aurea, s8(dir / "c.aurea"), s8(dir / "midia_c"), in3).ok());
    AUREA_CHECK_EQ(in3.missing, 2u);
    // Pacote e .aurea solto sem organização: nada fixado, sem favorito nem tags.
    AUREA_CHECK(!in2.library.pinned && !in2.library.favorite && in2.library.tags.empty());
    AUREA_CHECK(!in3.library.pinned && !in3.library.favorite && in3.library.tags.empty());

    // 1.2.0 (F12): fixado, favorito e tags viajam no manifesto (tag repetida sai uma vez).
    package::LibraryInfo lib;
    lib.pinned = true;
    lib.favorite = true;
    lib.tags = {"Cliente X", "Reels 2026", "Cliente X", "ação"};
    const std::string pkg3 = s8(dir / "organizado.aureaproj");
    AUREA_CHECK(package::write_package(aurea, pkg3, "Org", "1.2.0", {}, nullptr, {}, &lib).ok());
    package::ImportResult in4;
    AUREA_CHECK(package::read_package(pkg3, s8(dir / "d.aurea"), s8(dir / "midia_d"), in4).ok());
    AUREA_CHECK(in4.library.pinned && in4.library.favorite);
    AUREA_CHECK(in4.library.tags == (std::vector<std::string>{"Cliente X", "Reels 2026", "ação"}));
    AUREA_CHECK_EQ(in4.title, std::string("Org"));
}

AUREA_TEST(ProjectPackage, BackupRestoresEveryProjectAndRejectsDamageBeforePublishing) {
    const auto dir = scratch("library-backup");
    const auto target = dir / "official";
    const auto existing = s8(target / "Existing.aurea");
    std::error_code ec;
    fs::create_directory(target, ec);
    Rig rig;
    const auto source = s8(dir / "source.aurea");
    AUREA_CHECK(rig.e.save_project(source.c_str()).ok());
    const auto original = read_text(source);
    const auto media = s8(dir / "longo.mp4");
    write_text(media, "local video bytes");
    write_text(existing, original);
    const std::vector<package::MediaFile> mediaFiles{{"longo.mp4", media, "longo.mp4"}};
    const auto archive = s8(dir / "library.aureabackup");
    const auto pkg = s8(dir / "single.aureaproj");
    for (u32 index = 0; index < 2; ++index) {
        AUREA_CHECK(package::write_package(source, pkg, index ? "Second" : "First", "1", mediaFiles).ok());
        AUREA_CHECK(package::append_backup_project(archive, pkg, index, 2).ok());
    }
    auto damaged = read_text(archive);
    AUREA_CHECK(damaged.size() > 32);
    if (damaged.size() <= 32) return;
    damaged.back() ^= 0x01;
    const auto corrupt = s8(dir / "corrupt.aureabackup");
    write_text(corrupt, damaged);
    package::BackupRestoreResult result;
    const auto mediaRoot = s8(target / "media");
    AUREA_CHECK_EQ(package::restore_backup(corrupt, s8(target), mediaRoot, "bad", result).code(), Errc::ChecksumMismatch);
    AUREA_CHECK_EQ(result.projects, 0u);
    AUREA_CHECK(!fs::exists(target / "restored-bad-1.aurea"));
    AUREA_CHECK(!fs::exists(target / "media" / "backup-bad"));
    const auto incomplete = s8(dir / "incomplete.aureabackup");
    AUREA_CHECK(package::write_package(source, pkg, "Missing media", "1", {}).ok());
    AUREA_CHECK(package::append_backup_project(incomplete, pkg, 0, 1).ok());
    AUREA_CHECK_EQ(package::restore_backup(incomplete, s8(target), mediaRoot, "dead", result).code(), Errc::MediaSourceMissing);
    AUREA_CHECK(!fs::exists(target / "restored-dead-1.aurea"));
    AUREA_CHECK(package::restore_backup(archive, s8(target), mediaRoot, "ace", result).ok());
    AUREA_CHECK_EQ(result.projects, 2u);
    AUREA_CHECK_EQ(read_text(existing), original);
    AUREA_CHECK_EQ(read_text(source), original);
    for (u32 index = 1; index <= result.projects; ++index) {
        const auto path = s8(target / ("restored-ace-" + std::to_string(index) + ".aurea"));
        std::vector<package::MediaRef> restoredMedia;
        AUREA_CHECK(package::list_media(path, restoredMedia).ok());
        AUREA_CHECK_EQ(restoredMedia.size(), 1u);
        if (!restoredMedia.empty()) AUREA_CHECK_EQ(read_text(restoredMedia.front().stored), "local video bytes");
        AUREA_CHECK(read_text(path + ".meta.json").find(index == 1 ? "First" : "Second") != std::string::npos);
    }
    AUREA_CHECK(!package::restore_backup(archive, s8(target), mediaRoot, "ace", result).ok());
    AUREA_CHECK(fs::exists(target / "restored-ace-1.aurea"));
}

AUREA_TEST(ProjectPackage, RejectsMalformedDirectoryAndMismatchedLocalHeader) {
    const fs::path dir = scratch("malformed_directory");
    const auto project = s8(dir / "original.aurea");
    { Rig r; AUREA_CHECK(r.e.save_project(project.c_str()).ok()); }
    const auto path = s8(dir / "package.aureaproj");
    AUREA_CHECK(package::write_package(project, path, "Test", "2.0", {}, nullptr).ok());
    const auto original = read_text(path);
    const std::string centralSignature("PK\1\2", 4);
    const usize last = original.rfind(centralSignature);
    AUREA_CHECK(last != std::string::npos && original.size() > 22);
    if (last == std::string::npos || original.size() <= 22) return;
    for (int mutation = 0; mutation < 5; ++mutation) {
        auto bytes = original;
        if (mutation == 0) { bytes[last + 30] = '\xff'; bytes[last + 31] = '\xff'; } // truncated extra
        if (mutation == 1) bytes[last + 8] |= 1; // encrypted central entry
        if (mutation == 2) bytes[30] ^= 1; // local name no longer matches directory
        if (mutation == 3) bytes[bytes.size() - 22 + 4] = 1; // foreign disk
        if (mutation == 4) { bytes[last + 32] = '\xff'; bytes[last + 33] = '\xff'; } // truncated comment
        write_text(path, bytes);
        const auto out = s8(dir / ("output" + std::to_string(mutation) + ".aurea"));
        package::ImportResult result;
        AUREA_CHECK(!package::read_package(path, out, s8(dir / "media"), result).ok());
        AUREA_CHECK(!fs::exists(fs::u8path(out)));
    }
    // A legal ZIP comment can itself contain an EOCD-looking sequence.
    auto bytes = original;
    bytes[bytes.size() - 2] = 30;
    bytes += std::string("PK\5\6", 4) + std::string(26, '\0');
    write_text(path, bytes);
    package::ImportResult result;
    AUREA_CHECK(package::read_package(path, s8(dir / "comment.aurea"), s8(dir / "media"), result).ok());
}

AUREA_TEST(ProjectPackage, FailedReplacementPreservesExistingPackage) {
    const fs::path dir = scratch("failed_replace");
    const auto project = s8(dir / "original.aurea");
    { Rig r; AUREA_CHECK(r.e.save_project(project.c_str()).ok()); }
    const auto path = s8(dir / "package.aureaproj");
    AUREA_CHECK(package::write_package(project, path, "Before", "2.0", {}, nullptr).ok());
    const auto before = read_text(path);
    fileio::FaultInjection fault;
    fault.kind = fileio::Fault::RenameFails;
    fault.pathContains = "failed_replace";
    fileio::set_fault_injection(fault);
    const Status failed = package::write_package(project, path, "After", "2.0", {}, nullptr);
    const auto failures = fileio::injected_failures();
    fileio::clear_fault_injection();
    AUREA_CHECK(!failed.ok());
    AUREA_CHECK_EQ(failures, 1u);
    AUREA_CHECK(read_text(path) == before);
    AUREA_CHECK(!fs::exists(fs::u8path(path + ".tmp")));
    AUREA_CHECK(package::write_package(project, path, "After", "2.0", {}, nullptr).ok());
    AUREA_CHECK(read_text(path) != before);
    const auto directoryTarget = dir / "existing-directory";
    fs::create_directory(directoryTarget);
    AUREA_CHECK(!package::write_package(project, s8(directoryTarget), "After", "2.0", {}, nullptr).ok());
    AUREA_CHECK(fs::is_directory(directoryTarget));
}

AUREA_TEST(ProjectPackage, DirectoryNamesHaveABoundedMemoryBudget) {
    const fs::path dir = scratch("directory_budget");
    for (bool aggregate : {false, true}) {
        std::string bytes(30, '\0');
        auto put = [](std::string& buffer, usize at, u32 value, usize size) {
            for (usize i = 0; i < size; ++i) buffer[at + i] = static_cast<char>(value >> (8 * i));
        };
        put(bytes, 0, 0x04034b50u, 4);
        const u32 count = aggregate ? 2049u : 1u;
        for (u32 i = 0; i < count; ++i) {
            const auto number = std::to_string(i);
            const auto length = aggregate ? 4096u : 4097u;
            const auto start = bytes.size();
            bytes.resize(start + 46, '\0');
            put(bytes, start, 0x02014b50u, 4);
            put(bytes, start + 28, length, 2);
            bytes += std::string(length - number.size(), 'n') + number;
        }
        const auto end = bytes.size();
        bytes.resize(end + 22, '\0');
        put(bytes, end, 0x06054b50u, 4);
        put(bytes, end + 8, count, 2); put(bytes, end + 10, count, 2);
        put(bytes, end + 12, static_cast<u32>(end - 30), 4); put(bytes, end + 16, 30, 4);
        const auto path = s8(dir / "oversized.aureaproj");
        write_text(path, bytes);
        package::ImportResult result;
        const auto out = s8(dir / "output.aurea");
        AUREA_CHECK(package::read_package(path, out, s8(dir / "media"), result).code() == Errc::BudgetExceeded);
        AUREA_CHECK(!fs::exists(fs::u8path(out)));
    }
}

AUREA_TEST(ProjectPackage, RejectsForeignNewerAndCorruptFiles) {
    const fs::path dir = scratch("erros");
    const std::string junk = s8(dir / "lixo.aureaproj");
    write_text(junk, "isto nao e um projeto");
    package::ImportResult r;
    AUREA_CHECK(package::read_package(junk, s8(dir / "a.aurea"), s8(dir / "m"), r).code() == Errc::UnsupportedFormat);
    AUREA_CHECK(!fs::exists(dir / "a.aurea"));

    // Pacote de uma versão futura do app: recusa com o motivo certo.
    const std::string aurea = s8(dir / "p.aurea");
    {
        Rig rig;
        AUREA_CHECK(rig.e.save_project(aurea.c_str()).ok());
    }
    const std::string pkg = s8(dir / "futuro.aureaproj");
    AUREA_CHECK(package::write_package(aurea, pkg, "F", "9.0", {}, nullptr).ok());
    std::string bytes = read_text(pkg);
    const usize at = bytes.find("aurea-project 1");
    AUREA_CHECK(at != std::string::npos);
    // Mesmo tamanho: "1" → "9". Só o CRC muda — refeito nos dois cabeçalhos.
    bytes[at + 14] = '9';
    const usize end = bytes.find('\0', at);   // o manifesto é a última entrada antes do diretório
    (void)end;
    const usize local = bytes.find("manifest.txt");
    const usize central = bytes.find("manifest.txt", local + 1);
    AUREA_CHECK(local != std::string::npos && central != std::string::npos);
    const usize manifestSize = static_cast<unsigned char>(bytes[local - 30 + 22]) | (static_cast<unsigned char>(bytes[local - 30 + 23]) << 8);
    u32 crc = 0xFFFFFFFFu;
    for (usize i = 0; i < manifestSize; ++i) {
        crc ^= static_cast<unsigned char>(bytes[local + 12 + i]);
        for (int k = 0; k < 8; ++k) crc = (crc & 1u) ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
    }
    crc = ~crc;
    for (int b = 0; b < 4; ++b) {
        bytes[local - 30 + 14 + b] = static_cast<char>((crc >> (8 * b)) & 0xFF);
        bytes[central - 46 + 16 + b] = static_cast<char>((crc >> (8 * b)) & 0xFF);
    }
    write_text(pkg, bytes);
    AUREA_CHECK(package::read_package(pkg, s8(dir / "b.aurea"), s8(dir / "m"), r).code() == Errc::UnsupportedVersion);
    AUREA_CHECK(!fs::exists(dir / "b.aurea"));
    // Um byte do manifesto trocado sem refazer o CRC: pacote danificado.
    bytes[local + 12] = 'X';
    write_text(pkg, bytes);
    AUREA_CHECK(package::read_package(pkg, s8(dir / "b.aurea"), s8(dir / "m"), r).code() == Errc::ChecksumMismatch);

    // Projeto por dentro ilegível (bytes trocados no meio do .aurea).
    std::string proj = read_text(aurea);
    for (usize i = proj.size() / 2; i < proj.size() / 2 + 64 && i < proj.size(); ++i) proj[i] = static_cast<char>(proj[i] ^ 0x5A);
    const std::string bad = s8(dir / "ruim.aurea");
    write_text(bad, proj);
    const std::string pkgBad = s8(dir / "ruim.aureaproj");
    // Modo de resgate: o projeto que não abre sai assim mesmo, marcado no
    // manifesto, para a pessoa conseguir tirar o arquivo do aparelho.
    AUREA_CHECK(package::write_package(bad, pkgBad, "R", "1", {}, nullptr).ok());
    AUREA_CHECK(read_text(pkgBad).find("damaged 1") != std::string::npos);
}

// Galaxy A32: "importei o arquivo do projeto e o app fechou". Pacote de outro
// aparelho é entrada NÃO confiável: bytes trocados no diretório, no cabeçalho
// local, no manifesto ou no fim cortado têm de virar um erro — nunca crash,
// nunca arquivo fora da pasta de mídia, nunca projeto pela metade no lugar.
AUREA_TEST(ProjectPackage, FuzzedPackagesFailCleanlyAndStayInsideTheMediaDir) {
    const fs::path dir = scratch("fuzz");
    const std::string media = s8(dir / "longo.mp4");
    write_text(media, std::string(3000, 'v'));
    const std::string aurea = s8(dir / "origem.aurea");
    {
        Rig r;
        VideoImport vi;
        vi.sourcePath = media;
        vi.displayName = "longo.mp4";
        AUREA_CHECK(r.e.import_video(vi).ok());
        AUREA_CHECK(r.e.save_project(aurea.c_str()).ok());
    }
    std::vector<package::MediaRef> refs;
    AUREA_CHECK(package::list_media(aurea, refs).ok());
    std::vector<package::MediaFile> files;
    for (const auto& m : refs) files.push_back({m.stored, m.stored, m.name});
    const std::string pkg = s8(dir / "base.aureaproj");
    AUREA_CHECK(package::write_package(aurea, pkg, "Base", "2.0", files, nullptr).ok());
    const std::string base = read_text(pkg);
    AUREA_CHECK(base.size() > 200);
    if (base.size() <= 200) return;

    const fs::path work = dir / "caso";
    u64 state = 0xA32A32A32ull;
    auto next = [&]() { state ^= state << 13; state ^= state >> 7; state ^= state << 17; return state; };
    u32 opened = 0, refused = 0;
    for (u32 it = 0; it < 400; ++it) {
        std::error_code ec;
        fs::remove_all(work, ec);
        fs::create_directories(work, ec);
        std::string bytes = base;
        const u32 kind = static_cast<u32>(next() % 4);
        if (kind == 3) {
            bytes.resize(static_cast<usize>(next() % bytes.size()));   // arquivo cortado
        } else {
            const u32 mutations = 1 + static_cast<u32>(next() % 6);
            for (u32 m = 0; m < mutations; ++m) {
                // Metade das trocas no fim (diretório central + EOCD), onde
                // moram contagens, tamanhos e deslocamentos.
                const usize tail = std::min<usize>(bytes.size(), 160);
                const usize at = (next() & 1) ? bytes.size() - 1 - static_cast<usize>(next() % tail)
                                              : static_cast<usize>(next() % bytes.size());
                switch (kind) {
                    case 0: bytes[at] = static_cast<char>(bytes[at] ^ (1 << (next() % 8))); break;
                    case 1: bytes[at] = static_cast<char>(next()); break;
                    default: bytes[at] = static_cast<char>(0xFF); break;
                }
            }
        }
        const std::string casePkg = s8(work / "caso.aureaproj");
        write_text(casePkg, bytes);
        const fs::path out = work / "importado.aurea";
        const fs::path mediaDir = work / "midia";
        package::ImportResult res;
        const Status s = package::read_package(casePkg, s8(out), s8(mediaDir), res);
        if (s.ok()) {
            ++opened;
            Project p;
            LoadReport report;
            AUREA_CHECK(ProjectSerializer::load(p, s8(out), LoadOptions{}, &report, nullptr).ok());
        } else {
            ++refused;
            // Recusado: nada de projeto pela metade.
            AUREA_CHECK(!fs::exists(out));
        }
        // Nada fora de `work`: só o pacote, o projeto e a pasta de mídia.
        for (const auto& entry : fs::directory_iterator(work, ec)) {
            const fs::path name = entry.path().filename();
            AUREA_CHECK(name == "caso.aureaproj" || name == "importado.aurea" || name == "midia");
        }
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            const fs::path name = entry.path().filename();
            AUREA_CHECK(name == "longo.mp4" || name == "origem.aurea" || name == "base.aureaproj" || name == "caso"
                        || name.u8string().rfind(u8"origem.aurea.", 0) == 0);
        }
    }
    AUREA_CHECK(refused > 0);
    std::printf("(%u pacotes mutados: %u abriram, %u recusados) ", opened + refused, opened, refused);
}

namespace {
struct ModelZipFile { std::string name, data; bool deflated; };
std::string model_zip(const std::vector<ModelZipFile>& files) {
    std::string out, directory;
    const auto u16le = [](std::string& bytes, u32 n) { for (int i = 0; i < 2; ++i) bytes += char(n >> (i * 8)); };
    const auto u32le = [](std::string& bytes, u32 n) { for (int i = 0; i < 4; ++i) bytes += char(n >> (i * 8)); };
    for (const auto& file : files) {
        std::string payload = file.data;
        if (file.deflated) {
            std::vector<u8> zlib;
            zlib_compress(reinterpret_cast<const u8*>(file.data.data()), file.data.size(), zlib);
            payload.assign(reinterpret_cast<const char*>(zlib.data() + 2), zlib.size() - 6);
        }
        const u32 crc = crc32_update(0, reinterpret_cast<const u8*>(file.data.data()), file.data.size());
        const u32 offset = static_cast<u32>(out.size());
        u32le(out, 0x04034b50); u16le(out, 20); u16le(out, 0x800); u16le(out, file.deflated ? 8 : 0);
        u32le(out, 0); u32le(out, crc); u32le(out, payload.size()); u32le(out, file.data.size());
        u16le(out, file.name.size()); u16le(out, 0); out += file.name; out += payload;
        u32le(directory, 0x02014b50); u16le(directory, 20); u16le(directory, 20);
        u16le(directory, 0x800); u16le(directory, file.deflated ? 8 : 0); u32le(directory, 0);
        u32le(directory, crc); u32le(directory, payload.size()); u32le(directory, file.data.size());
        u16le(directory, file.name.size()); u16le(directory, 0); u16le(directory, 0);
        u16le(directory, 0); u16le(directory, 0); u32le(directory, 0); u32le(directory, offset);
        directory += file.name;
    }
    const u32 offset = static_cast<u32>(out.size());
    out += directory;
    u32le(out, 0x06054b50); u16le(out, 0); u16le(out, 0); u16le(out, files.size());
    u16le(out, files.size()); u32le(out, directory.size()); u32le(out, offset); u16le(out, 0);
    return out;
}
}

AUREA_TEST(ModelArchive, StoredAndDeflatedPreserveNestedResourcesAndEmptyFiles) {
    const fs::path dir = scratch("model-zip");
    const std::string obj = "mtllib material.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    const std::string mtl = "newmtl green\nmap_Kd textures/green.png\n";
    const std::string texture(32768, '\x52');
    for (bool deflated : {false, true}) {
        const fs::path root = dir / (deflated ? "compressed" : "stored");
        const std::string archive = s8(dir / "models.zip");
        write_text(archive, model_zip({{"model/plane.obj", obj, deflated}, {"model/material.mtl", mtl, deflated},
                                       {"model/textures/green.png", texture, deflated}, {"model/empty.txt", "", deflated}}));
        std::vector<std::string> files;
        const Status status = package::extract_model_archive(archive, s8(root), files);
        if (!status.ok()) std::printf("model archive deflated=%d error=%u message=%.*s\n", deflated, unsigned(status.code()), int(status.message().size()), status.message().data());
        AUREA_CHECK(status.ok());
        AUREA_CHECK(files.size() == 4);
        AUREA_CHECK(read_text(s8(root / "model/plane.obj")) == obj);
        AUREA_CHECK(read_text(s8(root / "model/material.mtl")) == mtl);
        AUREA_CHECK(read_text(s8(root / "model/textures/green.png")) == texture);
        AUREA_CHECK(fs::exists(root / "model/empty.txt") && fs::file_size(root / "model/empty.txt") == 0);
    }
}

AUREA_TEST(ModelArchive, InvalidNamesAndCorruptPayloadLeaveNoPartialDirectory) {
    const fs::path dir = scratch("model-zip-invalid");
    const std::string archive = s8(dir / "models.zip");
    const fs::path root = dir / "extracted";
    for (const std::string name : {"../outside.obj", "folder/../../outside.obj", "/outside.obj", "C:\\outside.obj", "a//b.obj"}) {
        write_text(archive, model_zip({{name, "model", true}}));
        std::vector<std::string> files;
        AUREA_CHECK(!package::extract_model_archive(archive, s8(root), files).ok());
        AUREA_CHECK(files.empty() && !fs::exists(root));
        AUREA_CHECK(!fs::exists(dir / "outside.obj"));
    }
    for (const char* name : {"model/\xFF.obj", "model/\xED\xA0\x80.obj", "model/\xF4\x90\x80\x80.obj"}) {
        write_text(archive, model_zip({{"first.obj", "good", false}, {name, "model", false}}));
        std::vector<std::string> files;
        AUREA_CHECK(package::extract_model_archive(archive, s8(root), files).code() == Errc::CorruptData);
        AUREA_CHECK(files.empty() && !fs::exists(root));
    }
    write_text(archive, model_zip({{"plane.obj", "one", false}, {"Plane.obj", "two", true}}));
    std::vector<std::string> files;
    AUREA_CHECK(!package::extract_model_archive(archive, s8(root), files).ok());
    AUREA_CHECK(!fs::exists(root));
    // The second stored file fails CRC after the first was successfully written.
    std::string bytes = model_zip({{"plane.obj", "good", false}, {"material.mtl", "bad-material", false}});
    bytes[bytes.find("bad-material")] ^= 0x40;
    write_text(archive, bytes);
    AUREA_CHECK(!package::extract_model_archive(archive, s8(root), files).ok());
    AUREA_CHECK(files.empty() && !fs::exists(root));
    fs::create_directories(root);
    write_text(s8(root / "keep.txt"), "existing user data");
    AUREA_CHECK(package::extract_model_archive(archive, s8(root), files).code() == Errc::AlreadyExists);
    AUREA_CHECK(read_text(s8(root / "keep.txt")) == "existing user data");
}

// =============================================================================
// Bugs 0.3.4 (importar projeto): o arquivo do projeto exportado pela versão
// anterior abre na atual. `data/legacy-032/projeto-032-v50.aurea` foi gravado
// pelo motor da 0.3.2 (timeline v50; câmera 3D, luz pontual, texto e uma
// imagem) e `Projeto 0.3.2.aureaproj` é esse projeto empacotado como o
// ZipWriter da 0.3.2 grava (entradas "stored": mídia, project.aurea,
// manifest.txt — o escritor não mudou desde 7ce8822f).
// =============================================================================
namespace {
u32 count_kind(Project& p, LayerKind kind) {
    u32 n = 0;
    p.timeline().for_each_composition([&](CompositionId, Composition& c) {
        c.layers().for_each([&](LayerId, Layer& l) { if (l.kind == kind) ++n; });
    });
    return n;
}
} // namespace

AUREA_TEST(ProjectPackage, PackageFromVersion032OpensWithMediaRelinked) {
    const fs::path dir = scratch("legado_032");
    const std::string data = std::string(AUREA_TEST_DATA_DIR) + "/legacy-032";
    const std::string pkg = data + "/Projeto 0.3.2.aureaproj";
    const std::string legacy = data + "/projeto-032-v50.aurea";

    // A fixture é mesmo do formato antigo (o teste não pode passar à toa).
    {
        Project p;
        LoadReport report;
        AUREA_CHECK(ProjectSerializer::load(p, legacy, LoadOptions{}, &report, nullptr).ok());
        AUREA_CHECK_EQ(report.timelineVersion, 50u);
        AUREA_CHECK(report.olderFormat && !report.partial);
    }

    const std::string out = s8(dir / "importado.aurea");
    const std::string mediaDir = s8(dir / "midia");
    package::ImportResult in;
    const Status s = package::read_package(pkg, out, mediaDir, in);
    if (!s.ok()) std::printf("pacote 0.3.2: erro %u (%.*s)\n", unsigned(s.code()), int(s.message().size()), s.message().data());
    AUREA_CHECK(s.ok());
    AUREA_CHECK(in.title == "Projeto 0.3.2" && in.appVersion == "0.3.2");
    AUREA_CHECK_EQ(in.relinked, 1u);
    AUREA_CHECK_EQ(in.missing, 0u);

    Project p;
    LoadReport report;
    AUREA_CHECK(ProjectSerializer::load(p, out, LoadOptions{}, &report, nullptr).ok());
    AUREA_CHECK(!report.partial);
    // Religar a mídia regrava o projeto no formato atual, com tudo dentro.
    AUREA_CHECK_EQ(report.timelineVersion, kTimelineSectionVersion);
    AUREA_CHECK(count_kind(p, LayerKind::Camera) >= 1u);
    AUREA_CHECK(count_kind(p, LayerKind::Light) >= 1u);
    AUREA_CHECK(count_kind(p, LayerKind::Image) >= 1u);   // a fixture tem câmera, luz e imagem (sem texto)
    bool relinked = false;
    p.for_each_asset([&](AssetId, const Asset& a) {
        if (a.kind == AssetKind::Image && a.sourcePath.find("midia") != std::string::npos) relinked = fs::exists(fs::u8path(a.sourcePath));
    });
    AUREA_CHECK(relinked);

    // O `.aurea` solto da 0.3.2 também entra (byte a byte, sem regravar).
    const std::string loose = s8(dir / "solto.aurea");
    package::ImportResult in2;
    AUREA_CHECK(package::read_package(legacy, loose, s8(dir / "midia_solto"), in2).ok());
    AUREA_CHECK_EQ(in2.missing, 1u);
    Project p2;
    LoadReport report2;
    AUREA_CHECK(ProjectSerializer::load(p2, loose, LoadOptions{}, &report2, nullptr).ok());
    AUREA_CHECK_EQ(report2.timelineVersion, 50u);
    AUREA_CHECK(count_kind(p2, LayerKind::Camera) >= 1u);

    // Projetos ainda mais antigos (v44, v30) empacotados pelo mesmo escritor.
    int k = 0;
    for (const std::string& old : {std::string(AUREA_TEST_DATA_DIR) + "/../import-silent.aurea",
                                   std::string(AUREA_TEST_DATA_DIR) + "/manual-editing/manual-editing.aurea"}) {
        const std::string oldPkg = s8(dir / ("antigo" + std::to_string(k) + ".aureaproj"));
        AUREA_CHECK(package::write_package(old, oldPkg, "Antigo", "0.2", {}, nullptr).ok());
        package::ImportResult r3;
        AUREA_CHECK(package::read_package(oldPkg, s8(dir / ("antigo" + std::to_string(k) + ".aurea")),
                                          s8(dir / ("midia_antigo" + std::to_string(k))), r3).ok());
        ++k;
    }
}

AUREA_TEST(ProjectPackage, RecompressedPackageFromAnotherProgramStillOpens) {
    const fs::path dir = scratch("recompactado");
    const std::string legacy = std::string(AUREA_TEST_DATA_DIR) + "/legacy-032/projeto-032-v50.aurea";
    const std::string aurea = read_text(legacy);
    AUREA_CHECK(!aurea.empty());
    const std::string png = std::string("\x89PNG\r\n\x1a\n", 8) + std::string(64, '\x42');   // só os bytes: a importação não decodifica

    // Descompactado e compactado de novo: pasta por cima, "deflate", "\r\n" no
    // manifesto e o lixo do macOS ao lado.
    const std::string manifest = "aurea-project 1\r\ntitle Recompactado\r\napp 0.3.3\r\n"
                                 "media media/001-camreg_padrao.png\t./camreg_padrao.png\r\n";
    const std::string pkg = s8(dir / "Recompactado.zip");
    write_text(pkg, model_zip({{"Recompactado/media/001-camreg_padrao.png", png, true},
                               {"Recompactado/project.aurea", aurea, true},
                               {"Recompactado/manifest.txt", manifest, true},
                               {"__MACOSX/Recompactado/._project.aurea", "x", false}}));
    package::ImportResult in;
    const Status s = package::read_package(pkg, s8(dir / "a.aurea"), s8(dir / "midia_a"), in);
    if (!s.ok()) std::printf("recompactado: erro %u (%.*s)\n", unsigned(s.code()), int(s.message().size()), s.message().data());
    AUREA_CHECK(s.ok());
    AUREA_CHECK(in.title == "Recompactado" && in.appVersion == "0.3.3");
    AUREA_CHECK_EQ(in.relinked, 1u);
    AUREA_CHECK(read_text(s8(dir / "midia_a" / "camreg_padrao.png")) == png);

    // Um `.aurea` compactado sozinho (sem manifesto): o projeto, sem mídia.
    const std::string zipped = s8(dir / "so-o-projeto.zip");
    write_text(zipped, model_zip({{"Meu projeto.aurea", aurea, true}}));
    package::ImportResult in2;
    AUREA_CHECK(package::read_package(zipped, s8(dir / "b.aurea"), s8(dir / "midia_b"), in2).ok());
    AUREA_CHECK(in2.title.empty());
    AUREA_CHECK_EQ(in2.missing, 1u);

    // Dois `.aurea` sem manifesto: não dá para saber qual é o projeto.
    const std::string two = s8(dir / "dois.zip");
    write_text(two, model_zip({{"a.aurea", aurea, false}, {"b.aurea", aurea, false}}));
    package::ImportResult in3;
    AUREA_CHECK(package::read_package(two, s8(dir / "c.aurea"), s8(dir / "midia_c"), in3).code() == Errc::UnsupportedFormat);
    AUREA_CHECK(!fs::exists(dir / "c.aurea"));

    // Deflate danificado: erro limpo, nada fica para trás.
    std::string bad = model_zip({{"project.aurea", aurea, true}, {"manifest.txt", "aurea-project 1\n", true}});
    bad[30 + 13 + 6] = static_cast<char>(bad[30 + 13 + 6] ^ 0x5A);   // no meio do deflate de project.aurea
    const std::string badPath = s8(dir / "ruim.aureaproj");
    write_text(badPath, bad);
    package::ImportResult in4;
    AUREA_CHECK(!package::read_package(badPath, s8(dir / "d.aurea"), s8(dir / "midia_d"), in4).ok());
    AUREA_CHECK(!fs::exists(dir / "d.aurea"));
}
