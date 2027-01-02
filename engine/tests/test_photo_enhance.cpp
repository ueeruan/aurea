// =============================================================================
//  AureaEnchance Image 1.0 (ai/PhotoEnhancer.hpp e EngineImageEnhance.cpp): o
//  plano, a rede contra a referência da conversão, a costura entre blocos, a
//  cor, o alfa, cancelar e aplicar num único Desfazer. Imagens sintéticas.
// =============================================================================
#include "TestFramework.hpp"

#include "aurea/Engine.hpp"
#include "aurea/ai/PhotoEnhancer.hpp"
#include "aurea/command/Command.hpp"
#include "aurea/media/ImageCache.hpp"
#include "aurea/project/Project.hpp"
#include "aurea/timeline/Composition.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace aurea;
using namespace aurea::test;

namespace {

/// Textura com fios, blocos de cor e um degradê: nada se repete a cada bloco da rede.
std::vector<u8> picture(u32 w, u32 h, bool cut = false) {
    std::vector<u8> px(static_cast<usize>(w) * h * 4, 255);
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            u8* p = px.data() + (static_cast<usize>(y) * w + x) * 4;
            const f64 wave = 26.0 * std::sin(x * 0.55 + y * 0.21) + 14.0 * std::sin(y * 0.9 - x * 0.13);
            const f64 base[3] = {150.0 + 50.0 * x / w, 110.0 + 30.0 * y / h, 90.0};
            for (int c = 0; c < 3; ++c) p[c] = static_cast<u8>(std::clamp(base[c] + wave, 0.0, 255.0));
            if (cut && x < w / 4) { p[0] = p[1] = p[2] = 0; p[3] = 0; }
        }
    return px;
}

/// O padrão do medidor das redes (NeuralCommon: reference_pattern), a entrada da referência gravada.
std::vector<u8> meter_pattern(u32 side) {
    std::vector<u8> px(static_cast<usize>(side) * side * 4, 255);
    for (u32 y = 0; y < side; ++y) for (u32 x = 0; x < side; ++x) for (u32 c = 0; c < 3; ++c)
        px[(static_cast<usize>(y) * side + x) * 4 + c] = static_cast<u8>(48 + ((x * x + 2 * y * y + 500 * c) / 24) % 128 + 24 * (((x / 8) + (y / 8) + c) % 2));
    return px;
}

struct Result_ { Status status; std::vector<u8> out; ai::PhotoPlan plan; ai::PhotoEnhancer::Report report; };
Result_ enhance(const std::vector<u8>& px, u32 w, u32 h, u32 scale, bool cpu) {
    Result_ r;
    const std::atomic<bool> cancel{false};
    r.status = ai::PhotoEnhancer::run(px.data(), w, h, scale, cancel, nullptr, nullptr, r.out, r.plan, &r.report, cpu);
    return r;
}

/// Média de um canal numa região do resultado.
f64 mean(const std::vector<u8>& px, u32 w, u32 x0, u32 y0, u32 x1, u32 y1, int c) {
    f64 sum = 0;
    for (u32 y = y0; y < y1; ++y) for (u32 x = x0; x < x1; ++x) sum += px[(static_cast<usize>(y) * w + x) * 4 + c];
    return sum / ((x1 - x0) * static_cast<f64>(y1 - y0));
}

f64 psnr(const std::vector<u8>& a, const std::vector<u8>& b) {
    f64 e = 0;
    for (usize i = 0; i < a.size(); ++i) { const f64 d = static_cast<f64>(a[i]) - b[i]; e += d * d; }
    return 10.0 * std::log10(65025.0 / std::max(e / static_cast<f64>(a.size()), 1e-6));
}

ImageEnhanceStatus wait_photo(Engine& e, int seconds = 90) {
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    ImageEnhanceStatus s = e.image_enhance_status();
    while (s.state == ImageEnhanceStatus::Running && std::chrono::steady_clock::now() < limit) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        s = e.image_enhance_status();
    }
    return s;
}

} // namespace

AUREA_TEST(PhotoEnhance, PlanKeepsTheShapeAndTheLimits) {
    struct { u32 w, h, scale; } const cases[]{{1000, 800, 2}, {1000, 800, 4}, {400, 300, 4}, {4000, 3000, 2}, {3000, 400, 4}, {6000, 4000, 4}, {320, 4096, 2}, {9, 9, 2}};
    for (const auto& c : cases) for (const bool gpu : {true, false}) {
        const ai::PhotoPlan p = ai::plan_photo(c.w, c.h, c.scale, gpu);
        AUREA_CHECK(p.valid());
        if (!p.valid()) continue;
        AUREA_CHECK(p.outWidth <= ai::kPhotoMaxSide && p.outHeight <= ai::kPhotoMaxSide);
        AUREA_CHECK(p.outWidth <= c.w * c.scale && p.outHeight <= c.h * c.scale);
        AUREA_CHECK(p.netWidth <= c.w && p.netHeight <= c.h);
        AUREA_CHECK_EQ(p.netWidth * 4, p.outWidth * p.divide);
        if (std::min(c.w, c.h) > 100) AUREA_CHECK_NEAR(static_cast<f64>(p.outWidth) / p.outHeight, static_cast<f64>(c.w) / c.h, 0.02 * c.w / c.h);
    }
    const ai::PhotoPlan two = ai::plan_photo(1000, 800, 2), four = ai::plan_photo(400, 300, 4);
    AUREA_CHECK_EQ(two.outWidth, 2000u);
    AUREA_CHECK_EQ(four.outHeight, 1200u);
    AUREA_CHECK(!ai::plan_photo(4, 4, 2).valid());
    AUREA_CHECK(!ai::plan_photo(100, 100, 3).valid());
    AUREA_CHECK(!ai::plan_photo(20000, 100, 2).valid());
}

AUREA_TEST(PhotoEnhance, NetworkMatchesTheConvertedReference) {
    if (!ai::PhotoEnhancer::available()) { std::printf("[sem a rede neste build] "); return; }
    const std::filesystem::path dir = std::filesystem::path(AUREA_TEST_DATA_DIR) / ".." / ".." / "assets/hyper/realesrgan-x4plus";
    std::ifstream in(dir / "reference-32-x4.rgb", std::ios::binary);
    std::vector<u8> bytes((std::istreambuf_iterator<char>(in)), {});
    AUREA_CHECK_EQ(bytes.size(), static_cast<usize>(128 * 128 * 3));
    if (bytes.size() != 128 * 128 * 3) return;
    const std::vector<u8> px = meter_pattern(32);
    const u8* want = bytes.data();
    for (const bool cpu : {true, false}) {
        const Result_ r = enhance(px, 32, 32, 4, cpu);
        AUREA_CHECK(r.status.ok());
        if (!r.status.ok()) return;
        AUREA_CHECK_EQ(r.plan.outWidth, 128u);
        // A trava só mexe na luz e na cor largas: o detalhe dentro de cada pixel da foto é o da rede.
        f64 error = 0;
        for (u32 by = 0; by < 32; ++by) for (u32 bx = 0; bx < 32; ++bx) for (int c = 0; c < 3; ++c) {
            f64 ma = 0, mb = 0;
            const auto at = [&](u32 k) { return static_cast<usize>(by * 4 + k / 4) * 128 + bx * 4 + k % 4; };
            for (u32 k = 0; k < 16; ++k) { ma += r.out[at(k) * 4 + c] / 16.0; mb += want[at(k) * 3 + c] / 16.0; }
            for (u32 k = 0; k < 16; ++k) { const f64 d = (r.out[at(k) * 4 + c] - ma) - (want[at(k) * 3 + c] - mb); error += d * d; }
        }
        const f64 db = 10.0 * std::log10(65025.0 / std::max(error / (128.0 * 128 * 3), 1e-6));
        std::printf("[%s: %.1f dB da referencia] ", r.report.gpu ? "GPU" : "CPU", db);
        AUREA_CHECK_MSG(db >= 34.0, "the embedded network gives the converted network's detail");
    }
}

AUREA_TEST(PhotoEnhance, TilesMeetWithoutASeamAndTheColourStays) {
    if (!ai::PhotoEnhancer::available()) return;
    constexpr u32 W = 230, H = 120;   // mais de um bloco na CPU (96)
    const std::vector<u8> px = picture(W, H);
    const Result_ r = enhance(px, W, H, 4, true);
    AUREA_CHECK(r.status.ok());
    if (!r.status.ok()) return;
    AUREA_CHECK(r.report.tiles >= 4);
    AUREA_CHECK_EQ(r.plan.outWidth, W * 4);
    const u32 w = r.plan.outWidth, h = r.plan.outHeight;
    // O salto médio entre colunas vizinhas na emenda contra o das colunas em volta.
    const auto jump = [&](u32 x) {
        f64 s = 0;
        for (u32 y = 0; y < h; ++y) s += std::abs(static_cast<int>(r.out[(static_cast<usize>(y) * w + x) * 4]) - r.out[(static_cast<usize>(y) * w + x - 1) * 4]);
        return s / h;
    };
    for (const u32 seam : {96u * 4, 192u * 4}) {
        f64 around = 0;
        u32 n = 0;
        for (u32 d = 2; d <= 24; ++d) { around += jump(seam - d) + jump(seam + d); n += 2; }
        around /= n;
        std::printf("[emenda %.2f, em volta %.2f] ", jump(seam), around);
        AUREA_CHECK_MSG(jump(seam) <= around * 1.25, "no visible line between tiles");
    }
    // A cor de cada região volta igual (a rede sozinha tinge).
    for (u32 cell = 0; cell < 4; ++cell) for (int c = 0; c < 3; ++c) {
        const u32 x = cell * W / 4;
        AUREA_CHECK_NEAR(mean(r.out, w, x * 4, 40, (x + W / 4) * 4, h - 40, c), mean(px, W, x, 10, x + W / 4, H - 10, c), 2.0);
    }
}

AUREA_TEST(PhotoEnhance, GpuAndCpuAgree) {
    if (!ai::PhotoEnhancer::available()) return;
    // Um bloco só nos dois (o menor tem 32, e o da GPU encolhe quando ela está
    // ocupada): aqui se compara a conta, não a divisão em blocos.
    const std::vector<u8> px = picture(32, 32);
    const Result_ gpu = enhance(px, 32, 32, 4, false), cpu = enhance(px, 32, 32, 4, true);
    AUREA_CHECK(gpu.status.ok() && cpu.status.ok());
    if (!gpu.status.ok() || !cpu.status.ok()) return;
    if (!gpu.report.gpu) { std::printf("[sem GPU para a rede] "); return; }
    const f64 db = psnr(gpu.out, cpu.out);
    std::printf("[GPU x CPU %.1f dB; %.0f e %.0f ms] ", db, gpu.report.milliseconds, cpu.report.milliseconds);
    AUREA_CHECK_MSG(db >= 38.0, "the same picture on the GPU and on the CPU");
}

AUREA_TEST(PhotoEnhance, ThinStrokesOfThePhotoStayDark) {
    if (!ai::PhotoEnhancer::available()) return;
    // Traço de um pixel, como letra pequena: a limpeza das linhas que a rede
    // inventa não pode clarear nem furar o que a foto mostra.
    constexpr u32 W = 64, H = 48;
    std::vector<u8> px(static_cast<usize>(W) * H * 4, 235);
    for (u32 y = 0; y < H; ++y) for (u32 x = 0; x < W; ++x) {
        u8* p = px.data() + (static_cast<usize>(y) * W + x) * 4;
        if ((x % 12 == 6 && y > 6 && y < 40) || (y == 24 && x > 4 && x < 60)) p[0] = p[1] = p[2] = 30;
        p[3] = 255;
    }
    const Result_ r = enhance(px, W, H, 4, true);
    AUREA_CHECK(r.status.ok());
    if (!r.status.ok()) return;
    int lightest = 0;
    for (u32 y = 10 * 4; y < 36 * 4; ++y) for (u32 k = 0; k < 4; ++k) {
        int dark = 255;
        for (u32 x = (k * 12 + 6) * 4 - 2; x < (k * 12 + 6) * 4 + 6; ++x) dark = std::min<int>(dark, r.out[(static_cast<usize>(y) * W * 4 + x) * 4 + 1]);
        lightest = std::max(lightest, dark);
    }
    std::printf("[ponto mais claro do traco %d] ", lightest);
    AUREA_CHECK_MSG(lightest <= 90, "the strokes stay dark and whole");
}

AUREA_TEST(PhotoEnhance, TransparencyIsKeptAndDoesNotDarkenTheEdge) {
    if (!ai::PhotoEnhancer::available()) return;
    constexpr u32 W = 96, H = 64;
    const Result_ cut = enhance(picture(W, H, true), W, H, 2, true), full = enhance(picture(W, H), W, H, 2, true);
    AUREA_CHECK(cut.status.ok() && full.status.ok());
    if (!cut.status.ok() || !full.status.ok()) return;
    const u32 w = cut.plan.outWidth, h = cut.plan.outHeight;
    AUREA_CHECK_NEAR(mean(cut.out, w, 0, 0, w / 4 - 4, h, 3), 0.0, 0.01);
    AUREA_CHECK_NEAR(mean(cut.out, w, w / 4 + 4, 0, w, h, 3), 255.0, 0.01);
    const f64 edge = mean(cut.out, w, w / 4 + 1, 8, w / 4 + 7, h - 8, 1) - mean(full.out, w, w / 4 + 1, 8, w / 4 + 7, h - 8, 1);
    std::printf("[borda do recorte %.1f] ", edge);
    AUREA_CHECK_MSG(std::abs(edge) <= 12.0, "the hidden black does not bleed into the object");
}

AUREA_TEST(PhotoEnhance, ApplyIsOneUndoAndCancelChangesNothing) {
    Engine e;
    EngineConfig cfg;
    cfg.workerCount = 1;
    cfg.disableAutosave = true;
    cfg.memoryBudgetBytes = 64ull << 20;
    cfg.documentsDirectory = (std::filesystem::temp_directory_path() / "aurea-foto").string();
    std::filesystem::create_directories(cfg.documentsDirectory);
    AUREA_CHECK(e.initialize(cfg).ok());
    AUREA_CHECK(e.new_project(640, 480, 30.0, "Foto").ok());
    constexpr u32 W = 120, H = 80;
    const std::vector<u8> px = picture(W, H);
    const auto id = e.import_image(px.data(), W, H, "Foto", "foto.png");
    AUREA_CHECK(id.ok());
    if (!id.ok()) return;
    const auto layer = [&] { return e.project()->timeline().composition(e.project()->timeline().root())->layer(LayerId::unpack(*id)); };
    const auto size = [&] { const Asset* a = e.project()->asset(layer()->source); return a ? std::pair{a->video.width, a->video.height} : std::pair{0u, 0u}; };
    AUREA_CHECK(!e.image_enhance_start(*id, 3).ok());
    AUREA_CHECK(!e.image_enhance_apply(1.0f).ok());
    if (!Engine::image_enhance_available()) { AUREA_CHECK(!e.image_enhance_start(*id, 2).ok()); return; }

    // Cancelar: nada muda e não sobra resultado para aplicar.
    const auto source = layer()->source;
    const auto depth = e.history().depth();
    AUREA_CHECK(e.image_enhance_start(*id, 4).ok());
    AUREA_CHECK(!e.image_enhance_start(*id, 2).ok());   // um por vez
    e.image_enhance_cancel();
    AUREA_CHECK_EQ(wait_photo(e).state, static_cast<i32>(ImageEnhanceStatus::Cancelled));
    AUREA_CHECK(!e.image_enhance_apply(1.0f).ok());
    AUREA_CHECK(layer()->source == source);

    AUREA_CHECK(e.image_enhance_start(*id, 2).ok());
    const ImageEnhanceStatus s = wait_photo(e);
    AUREA_CHECK_EQ(s.state, static_cast<i32>(ImageEnhanceStatus::Ready));
    if (s.state != ImageEnhanceStatus::Ready) return;
    AUREA_CHECK_EQ(s.width, W * 2);
    AUREA_CHECK_NEAR(s.progress, 1.0f, 0.001f);
    ImagePixels before, after;
    AUREA_CHECK(e.image_enhance_preview(false, 200, before) && e.image_enhance_preview(true, 200, after));
    AUREA_CHECK(before.width == after.width && before.height == after.height && before.width == 200);
    AUREA_CHECK(before.rgba != after.rgba);
    const Vec3 position = layer()->transform.position;
    AUREA_CHECK(e.image_enhance_apply(0.8f).ok());
    AUREA_CHECK(layer()->source != source);
    AUREA_CHECK_EQ(size().first, W * 2);
    AUREA_CHECK_NEAR(layer()->transform.position.x, position.x, 0.001f);
    AUREA_CHECK_EQ(e.history().depth(), depth + 1);
    const Asset* saved = e.project()->asset(layer()->source);
    // O projeto guarda o caminho relativo à pasta do app ("docs:").
    AUREA_CHECK(saved && saved->sourcePath.rfind("docs:", 0) == 0 &&
                std::filesystem::exists(std::filesystem::path(cfg.documentsDirectory) / saved->sourcePath.substr(5)));
    AUREA_CHECK_EQ(e.image_enhance_status().state, static_cast<i32>(ImageEnhanceStatus::Idle));
    Command undo;
    undo.type = CommandType::Undo;
    AUREA_CHECK(e.apply_command(undo).ok());
    AUREA_CHECK(layer()->source == source);
    e.shutdown();
}
