// =============================================================================
//  18/12/2026: 200 fotos de uma vez sem perder nitidez (relato do iOS: o import
//  parava na 33ª). Os pixels moram num cache com despejo LRU e voltam do
//  arquivo (media/ImageCache.hpp). Aqui as fotos são PNGs de verdade no disco,
//  lidos por um decodificador de teste como o da plataforma.
// =============================================================================
#include <array>
#include "CaptureRetry.hpp"
#include "aurea/export/ImageEncode.hpp"
#include "aurea/media/ImageCache.hpp"
#include "stb_image.h"   // a implementação mora no GltfImporter.cpp

namespace many_photos {
constexpr u32 kW = 1080, kH = 1920, kCount = 200;

/// Cada foto tem a sua cor (passo 51 por canal) e uma faixa de listras de 1 px
/// no topo: reduzir a foto apagaria as listras.
std::array<u8, 3> color_of(u32 i) { return {static_cast<u8>(i % 6 * 51), static_cast<u8>(i / 6 % 6 * 51), static_cast<u8>(i / 36 % 6 * 51)}; }
constexpr u32 kStripes = 64;

std::vector<u8> pixels_of(u32 i) {
    std::vector<u8> px(static_cast<usize>(kW) * kH * 4);
    const auto c = color_of(i);
    for (u32 y = 0; y < kH; ++y)
        for (u32 x = 0; x < kW; ++x) {
            u8* p = px.data() + (static_cast<usize>(y) * kW + x) * 4;
            if (y < kStripes) p[0] = p[1] = p[2] = x & 1 ? 255 : 0;
            else { p[0] = c[0]; p[1] = c[1]; p[2] = c[2]; }
            p[3] = 255;
        }
    return px;
}

struct Album {
    std::filesystem::path dir = std::filesystem::absolute("aurea_test_many_photos");
    std::vector<std::string> files;
    std::atomic<u32> decodes{0};
    bool ok = true;
    Album() {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        files.resize(kCount);
        std::atomic<u32> next{0}, failed{0};
        std::vector<std::thread> pool;
        for (u32 t = 0; t < 8; ++t)
            pool.emplace_back([&] {
                for (u32 i = next++; i < kCount; i = next++) {
                    files[i] = (dir / ("foto" + std::to_string(i) + ".png")).string();
                    std::vector<u8> png;
                    if (!encode_png(pixels_of(i).data(), kW, kH, false, png).ok() ||
                        !fileio::write_atomic(files[i], png.data(), png.size()).ok()) ++failed;
                }
            });
        for (auto& t : pool) t.join();
        ok = failed == 0;
    }
    ~Album() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
    static bool decode(const char* path, ImagePixels& out, void* self) {
        ++static_cast<Album*>(self)->decodes;
        std::vector<u8> file;
        if (!fileio::read_all(path, file, 64u << 20)) return false;
        int w = 0, h = 0, n = 0;
        stbi_uc* data = stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &w, &h, &n, 4);
        if (!data) return false;
        out.width = static_cast<u32>(w); out.height = static_cast<u32>(h);
        out.rgba.assign(data, data + static_cast<usize>(w) * h * 4);
        stbi_image_free(data);
        return true;
    }
};

struct Studio {
    BenchCapture cap;
    SyntheticFactory factory{SyntheticConfig{}};
    Engine e;
    bool ok = false;
    Studio(Album& album, u64 budget) {
        EngineConfig c;
        c.backend = new vk::Backend();
        c.backendConfig.enableValidation = false;
        c.mediaFactory = &factory;
        c.imageLoader = &Album::decode;
        c.imageLoaderContext = &album;
        c.exportSinkFactory = &make_bench_sink;
        c.exportSinkContext = &cap;
        c.memoryBudgetBytes = budget;
        c.disableAutosave = true;
        c.workerCount = 2;
        ok = e.initialize(c).ok();
    }
    ~Studio() { e.shutdown(); }
    Composition* comp() { return e.project()->timeline().composition(e.project()->timeline().current()); }
    void seek(i64 frame) {
        Command c; c.type = CommandType::PlaybackSeek; c.seek.time = tick_at(FrameIndex{frame}, 30.0);
        (void)e.apply_command(c);
    }
    /// Como a tela: decodifica, importa, solta o buffer. Devolve quantas entraram.
    u32 import_all(Album& album, std::vector<u64>& ids) {
        for (u32 i = 0; i < kCount; ++i) {
            ImagePixels px;
            if (!Album::decode(album.files[i].c_str(), px, &album)) return i;
            const auto id = e.import_image(px.rgba.data(), px.width, px.height, "foto", album.files[i].c_str(), 1);
            if (!id.ok()) return i;
            ids.push_back(*id);
        }
        return kCount;
    }
    /// Uma foto por quadro, na ordem do import.
    void one_frame_each(const std::vector<u64>& ids) {
        for (usize i = 0; i < ids.size(); ++i)
            if (Layer* l = comp()->layer(LayerId::unpack(ids[i]))) {
                l->start = FrameIndex{static_cast<i64>(i)};
                l->end = FrameIndex{static_cast<i64>(i) + 1};
            }
        comp()->set_duration(FrameIndex{static_cast<i64>(ids.size())});
    }
};

bool shows(const std::vector<u8>& px, u32 w, u32 h, u32 photo) {
    if (px.size() < static_cast<usize>(w) * h * 4 || !w || !h) return false;
    const u8* p = px.data() + (static_cast<usize>(h / 2) * w + w / 2) * 4;
    const auto c = color_of(photo);
    for (u32 k = 0; k < 3; ++k) if (std::abs(static_cast<i32>(p[k]) - c[k]) > 4) return false;
    return p[3] == 255;
}

/// Quadro NV12 do export: luma e croma BT.709 limitados da foto.
bool encoded(const std::vector<u8>& f, u32 w, u32 h, u32 photo) {
    if (f.size() < static_cast<usize>(w) * h * 3 / 2) return false;
    const auto c = color_of(photo);
    const f32 r = c[0] / 255.0f, g = c[1] / 255.0f, b = c[2] / 255.0f;
    const f32 y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    const f32 want[3] = {16 + 219 * y, 128 + 224 * (b - y) / 1.8556f, 128 + 224 * (r - y) / 1.5748f};
    const u8* uv = f.data() + static_cast<usize>(w) * h + static_cast<usize>(h / 4) * w + (w / 2 & ~1u);
    const f32 got[3] = {static_cast<f32>(f[static_cast<usize>(h / 2) * w + w / 2]), static_cast<f32>(uv[0]), static_cast<f32>(uv[1])};
    for (u32 k = 0; k < 3; ++k) if (std::abs(got[k] - want[k]) > 4.0f) return false;
    return true;
}

Album& album() { static Album a; return a; }
} // namespace many_photos

AUREA_TEST(ManyPhotos, TwoHundredImportPreviewAndExportSharp) {
    if (!gpu_ok()) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    using namespace many_photos;
    Album& a = album();
    AUREA_CHECK(a.ok); if (!a.ok) return;
    // iPhone (o padrão sem medição), Android de 4 GB com ~1,5 GB livres e o
    // mesmo Android apertado (o menor orçamento que o app aceita).
    for (const u64 budget : {384ull << 20, 375ull << 20, 96ull << 20}) {
        Studio s(a, budget);
        AUREA_CHECK(s.ok); if (!s.ok) return;
        AUREA_CHECK(s.e.new_project(kW, kH, 30.0, "200 fotos").ok());
        s.e.set_edit_mode(true);
        std::vector<u64> ids;
        AUREA_CHECK_EQ(s.import_all(a, ids), kCount);
        if (ids.size() != kCount) return;
        const u64 photo = static_cast<u64>(kW) * kH * 4;
        for (u32 i = 0; i < kCount; ++i) {
            bridge::LayerDetailPOD d;
            AUREA_CHECK(s.e.query_layer_detail(ids[i], d));
            AUREA_CHECK_EQ(d.sourceWidth, kW);   // nenhuma foto perdeu nitidez
            AUREA_CHECK_EQ(d.sourceHeight, kH);
            AUREA_CHECK_EQ(s.comp()->layer(LayerId::unpack(ids[i]))->start.value, static_cast<i64>(i) * 90);
        }
        s.one_frame_each(ids);
        // Prévia: indo, voltando e saltando. Cada tempo mostra a foto dele.
        std::vector<u8> px; u32 w = 0, h = 0, wrong = 0;
        std::vector<u32> order;
        for (u32 i = 0; i < kCount; ++i) order.push_back(i);
        for (u32 i = kCount; i-- > 0;) if (i % 7 == 0) order.push_back(i);
        for (u32 i = 0; i < 40; ++i) order.push_back(i * 73 % kCount);
        for (const u32 i : order) {
            s.seek(i);
            if (!s.e.capture_preview_frame_rgba(160, px, w, h).ok() || !shows(px, w, h, i)) ++wrong;
        }
        AUREA_CHECK_EQ(wrong, 0u);
        // Nitidez: as listras de 1 px saem inteiras no tamanho do vídeo.
        for (const u32 i : {3u, 150u, 199u}) {
            s.seek(i);
            AUREA_CHECK(s.e.capture_frame_rgba(kH, px, w, h).ok());
            AUREA_CHECK_EQ(w, kW); AUREA_CHECK_EQ(h, kH);
            if (w != kW || h != kH) continue;
            u32 soft = 0;
            for (u32 x = 0; x < kW; ++x) {
                const u8 v = px[(static_cast<usize>(kStripes / 2) * kW + x) * 4];
                if (x & 1 ? v < 250 : v > 5) ++soft;
            }
            AUREA_CHECK_EQ(soft, 0u);
        }
        // Miniaturas: a primeira chamada pode só pedir a foto; ela chega.
        for (const u32 i : {0u, 101u}) {
            std::vector<u8> t(64 * 64 * 4); u32 tw = 0, got = 0;
            for (u32 tries = 0; tries < 500 && !got; ++tries) {
                got = s.e.query_thumbnail(ids[i], static_cast<i32>(i), 32, t.data(), static_cast<u32>(t.size()), &tw);
                if (!got) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            AUREA_CHECK(got > 0);
            if (got && tw) AUREA_CHECK(std::abs(static_cast<i32>(t[(static_cast<usize>(16) * tw + tw / 2) * 4]) - color_of(i)[0]) <= 4);
        }
        const auto gpu = s.e.renderer().image_texture_stats();   // o export solta as texturas da prévia
        // Export: todas as fotos, cada uma no quadro dela.
        s.cap.keepFrames = true;
        ExportSettings out; out.width = 270; out.height = 480; out.fps = 30; out.dither = false;
        const std::string movie = "aurea_test_many_photos.mp4";
        AUREA_CHECK(s.e.start_export(out, movie.c_str()).ok());
        const u64 deadline = monotonic_ns() + 240'000'000'000ull;
        while (!s.e.export_progress().finished && monotonic_ns() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        AUREA_CHECK(s.e.export_progress().finished);
        AUREA_CHECK_EQ(s.e.export_progress().result, Errc::Ok);
        AUREA_CHECK_EQ(s.cap.frames.size(), usize{kCount});
        u32 bad = 0;
        for (usize i = 0; i < s.cap.frames.size(); ++i)
            if (!encoded(s.cap.frames[i], s.cap.video.width, s.cap.video.height, static_cast<u32>(i))) ++bad;
        AUREA_CHECK_EQ(bad, 0u);
        fileio::remove_file(movie);
        // A memória ficou no teto: o limite do cache e a foto em uso.
        const auto stats = s.e.image_cache_stats();
        std::printf("[%llu MB: fotos na RAM pico %llu MB, limite %llu MB, %llu releituras, %llu saidas; GPU %llu de %llu MB] ",
            budget >> 20, stats.peakBytes >> 20, stats.limitBytes >> 20, stats.loads, stats.evictions, gpu.bytes >> 20, gpu.budget >> 20);
        AUREA_CHECK(stats.peakBytes <= std::max(budget / 3, 24ull << 20) + 2 * photo);
        AUREA_CHECK(stats.evictions > 0);
        AUREA_CHECK(gpu.bytes <= gpu.budget);
    }
}

AUREA_TEST(ManyPhotos, StackedPhotosStayInsideTheTextureBudget) {
    if (!gpu_ok()) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    using namespace many_photos;
    Album& a = album();
    AUREA_CHECK(a.ok); if (!a.ok) return;
    // Modo clássico: todas nascem no cabeçote, uma por cima da outra.
    Studio s(a, 384ull << 20);
    AUREA_CHECK(s.ok); if (!s.ok) return;
    AUREA_CHECK(s.e.new_project(kW, kH, 30.0, "empilhadas").ok());
    std::vector<u64> ids;
    AUREA_CHECK_EQ(s.import_all(a, ids), kCount);
    if (ids.size() != kCount) return;
    std::vector<u8> px; u32 w = 0, h = 0;
    s.seek(0);
    AUREA_CHECK(s.e.capture_preview_frame_rgba(320, px, w, h).ok());
    AUREA_CHECK(shows(px, w, h, kCount - 1));
    auto gpu = s.e.renderer().image_texture_stats();
    AUREA_CHECK(gpu.bytes <= gpu.budget);
    // Todas pequenas e à vista ao mesmo tempo: uma grade de 10 x 20.
    for (u32 i = 0; i < kCount; ++i) {
        Layer* l = s.comp()->layer(LayerId::unpack(ids[i]));
        l->transform.scale = Vec3{0.1f, 0.05f, 1.0f};
        l->transform.position = Vec3{54.0f + 108.0f * static_cast<f32>(i % 10), 48.0f + 96.0f * static_cast<f32>(i / 10), 0.0f};
    }
    // Uns quadros: o primeiro ainda divide a GPU com as fotos cheias da pilha.
    for (i64 frame = 1; frame <= 6; ++frame) {
        s.seek(frame);
        AUREA_CHECK(retry_capture([&] { return s.e.capture_frame_rgba(kH, px, w, h); }).ok());
    }
    AUREA_CHECK_EQ(w, kW); AUREA_CHECK_EQ(h, kH);
    if (w != kW || h != kH) return;
    u32 wrong = 0;
    for (u32 i = 0; i < kCount; ++i) {
        const u8* p = px.data() + (static_cast<usize>(48 + 96 * (i / 10)) * w + 54 + 108 * (i % 10)) * 4;
        const auto c = color_of(i);
        for (u32 k = 0; k < 3; ++k) if (std::abs(static_cast<i32>(p[k]) - c[k]) > 4) { ++wrong; break; }
    }
    AUREA_CHECK_EQ(wrong, 0u);
    gpu = s.e.renderer().image_texture_stats();
    std::printf("[grade: %u texturas, %u reduzidas, %llu de %llu MB] ", gpu.textures, gpu.reduced, gpu.bytes >> 20, gpu.budget >> 20);
    // Teto macio: o que está à vista nunca sai. As que passam dele sobem no
    // tamanho que a camada mostra, com a versão linear delas.
    AUREA_CHECK(gpu.reduced > 0);
    AUREA_CHECK(gpu.bytes <= gpu.budget + gpu.budget / 2);
}

AUREA_TEST(ManyPhotos, SamePhotoSmallAndLargeUnderTexturePressure) {
    if (!gpu_ok()) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    using namespace many_photos;
    Album& a = album();
    AUREA_CHECK(a.ok); if (!a.ok) return;
    Studio s(a, 384ull << 20);
    AUREA_CHECK(s.ok); if (!s.ok) return;
    AUREA_CHECK(s.e.new_project(kW, kH, 30.0, "mesma foto").ok());
    ImagePixels photo;
    AUREA_CHECK(Album::decode(a.files[40].c_str(), photo, &a));
    const auto small = s.e.import_image(photo.rgba.data(), kW, kH, "foto", a.files[40].c_str(), 1);
    AUREA_CHECK(small.ok()); if (!small.ok()) return;
    Command duplicate; duplicate.type = CommandType::LayerDuplicate; duplicate.layer_ref.layer = LayerId::unpack(*small);
    AUREA_CHECK(s.e.apply_command(duplicate).ok());
    u64 copy = 0; AUREA_CHECK_EQ(s.e.get_selection(&copy, 1), 1u);
    AUREA_CHECK(copy != 0 && copy != *small);
    s.e.renderer().set_image_budget(16ull << 20);   // duas fotos: a seguinte já sobe reduzida
    for (u32 i = 0; i < 3; ++i) {
        AUREA_CHECK(Album::decode(a.files[i].c_str(), photo, &a));
        AUREA_CHECK(s.e.import_image(photo.rgba.data(), kW, kH, "outra", a.files[i].c_str(), 1).ok());
    }
    u32 n = 0;
    s.comp()->layers().for_each([&](LayerId id, Layer& l) {
        l.transform.scale = Vec3{0.1f, 0.1f, 1.0f};
        l.transform.position = Vec3{100.0f + 200.0f * static_cast<f32>(n++), 1800.0f, 0.0f};
        if (id.pack() == copy) { l.transform.scale = Vec3{1.0f, 0.5f, 1.0f}; l.transform.position = Vec3{540.0f, 480.0f, 0.0f}; }
    });
    std::vector<u8> px; u32 w = 0, h = 0;
    for (i64 frame = 1; frame <= 6; ++frame) {
        s.seek(frame);
        AUREA_CHECK(s.e.capture_frame_rgba(kH, px, w, h).ok());
        AUREA_CHECK_EQ(w, kW); if (w != kW || h != kH) return;
        const u8* p = px.data() + (static_cast<usize>(700) * w + 540) * 4;
        const auto c = color_of(40);
        for (u32 k = 0; k < 3; ++k) AUREA_CHECK(std::abs(static_cast<i32>(p[k]) - c[k]) <= 4);
        // A cópia grande continua nítida: listras de 1 px na horizontal.
        u32 soft = 0;
        for (u32 x = 8; x < kW - 8; ++x) { const u8 v = px[(static_cast<usize>(10) * w + x) * 4]; if (x & 1 ? v < 235 : v > 20) ++soft; }
        AUREA_CHECK_EQ(soft, 0u);
    }
}

AUREA_TEST(ManyPhotos, SavedProjectsReopenWithEveryPhoto) {
    if (!gpu_ok()) { std::printf("(sem GPU Vulkan: pulado) "); return; }
    using namespace many_photos;
    Album& a = album();
    AUREA_CHECK(a.ok); if (!a.ok) return;
    const std::string saved = "aurea_test_many_photos.aurea", old = "aurea_test_many_photos_old.aurea";
    struct Cleanup { std::string p, q; ~Cleanup() { fileio::remove_file(p); fileio::remove_file(q); } } cleanup{saved, old};
    {
        Studio s(a, 384ull << 20);
        AUREA_CHECK(s.ok); if (!s.ok) return;
        AUREA_CHECK(s.e.new_project(kW, kH, 30.0, "salvas").ok());
        std::vector<u64> ids;
        AUREA_CHECK_EQ(s.import_all(a, ids), kCount);
        if (ids.size() != kCount) return;
        s.one_frame_each(ids);
        AUREA_CHECK(s.e.save_project(saved.c_str()).ok());
        // Projeto antigo: sem o tamanho nem a orientação gravados.
        s.e.project()->for_each_asset([&](AssetId id, const Asset&) {
            if (Asset* asset = s.e.project()->asset(id)) { asset->video.width = asset->video.height = 0; asset->profile.profile = 0; }
        });
        AUREA_CHECK(s.e.save_project(old.c_str()).ok());
    }
    const std::string gone = a.files[120], aside = gone + ".fora";
    for (u32 pass = 0; pass < 3; ++pass) {
        const bool lost = pass == 2;
        if (lost) std::filesystem::rename(gone, aside);
        {
            Studio s(a, 384ull << 20);
            AUREA_CHECK(s.ok); if (!s.ok) return;
            const u32 before = a.decodes;
            AUREA_CHECK(s.e.load_project((pass == 1 ? old : saved).c_str()).ok());
            AUREA_CHECK_EQ(s.e.last_load_missing_assets(), lost ? 1u : 0u);
            // Abrir não lê as 200 fotos: só as que cabem na RAM.
            if (pass != 1) AUREA_CHECK(a.decodes - before < 40);
            AUREA_CHECK(s.e.image_cache_stats().peakBytes <= (128ull << 20) + 2ull * kW * kH * 4);
            std::vector<u8> px; u32 w = 0, h = 0, wrong = 0;
            for (u32 i = 0; i < kCount; i += 7) {
                s.seek(i);
                if (!s.e.capture_preview_frame_rgba(160, px, w, h).ok() || !shows(px, w, h, i)) ++wrong;
            }
            AUREA_CHECK_EQ(wrong, 0u);
        }
        if (lost) std::filesystem::rename(aside, gone);
    }
}
