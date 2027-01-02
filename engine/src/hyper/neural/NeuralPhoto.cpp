// AureaEnchance Image 1.0: ver include/aurea/ai/PhotoEnhancer.hpp.
#include "aurea/ai/PhotoEnhancer.hpp"

#include "hyper/neural/NeuralCommon.hpp"

#include "aurea/core/Log.hpp"
#include "aurea/media/ImageResample.hpp"
#include "aurea/platform/AddressSpace.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>

namespace aurea::ai {
namespace {

constexpr u64 kNetMaxPixelsGpu = 2'200'000;  // entrada da rede: teto de tempo (a foto maior entra reduzida)
constexpr u64 kNetMaxPixelsCpu = 1'100'000;
constexpr f32 kBandGain = 0.7f;            // detalhe da foto mais fino que a entrada da rede

/// Um plano float w x h (canais intercalados) lido com filtro linear no centro do pixel.
struct Plane {
    u32 w = 0, h = 0, channels = 3;
    std::vector<f32> v;
    void resize(u32 width, u32 height, u32 c) { w = width; h = height; channels = c; v.assign(static_cast<usize>(w) * h * c, 0.0f); }
    [[nodiscard]] f32* row(u32 y) noexcept { return v.data() + static_cast<usize>(y) * w * channels; }
    [[nodiscard]] const f32* row(u32 y) const noexcept { return v.data() + static_cast<usize>(y) * w * channels; }
};

struct Tap { u32 a, b; f32 t; };
std::vector<Tap> linear_taps(u32 from, u32 to) {
    std::vector<Tap> taps(to);
    for (u32 i = 0; i < to; ++i) {
        const f32 at = std::clamp((static_cast<f32>(i) + 0.5f) * static_cast<f32>(from) / static_cast<f32>(to) - 0.5f, 0.0f,
                                  static_cast<f32>(from - 1));
        const u32 a = static_cast<u32>(at);
        taps[i] = {a, std::min(a + 1, from - 1), at - static_cast<f32>(a)};
    }
    return taps;
}

/// Catmull-Rom (a = -0,5), 4 amostras por eixo, borda repetida.
struct CubicTap { u32 at[4]; f32 w[4]; };
std::vector<CubicTap> cubic_taps(u32 from, u32 to) {
    std::vector<CubicTap> taps(to);
    for (u32 i = 0; i < to; ++i) {
        const f32 at = (static_cast<f32>(i) + 0.5f) * static_cast<f32>(from) / static_cast<f32>(to) - 0.5f;
        const i32 base = static_cast<i32>(std::floor(at));
        const f32 t = at - static_cast<f32>(base), t2 = t * t, t3 = t2 * t;
        const f32 w[4] = {-0.5f * t3 + t2 - 0.5f * t, 1.5f * t3 - 2.5f * t2 + 1.0f, -1.5f * t3 + 2.0f * t2 + 0.5f * t, 0.5f * t3 - 0.5f * t2};
        for (i32 k = 0; k < 4; ++k) {
            taps[i].at[k] = static_cast<u32>(std::clamp(base - 1 + k, 0, static_cast<i32>(from) - 1));
            taps[i].w[k] = w[k];
        }
    }
    return taps;
}
/// Uma linha da imagem `src` (w x h, `n` canais de 8 bits) ampliada para `columns`.
void cubic_row(const u8* src, u32 w, u32 n, const CubicTap& rowTap, const std::vector<CubicTap>& columns, f32* out) noexcept {
    const u8* rows[4];
    for (u32 k = 0; k < 4; ++k) rows[k] = src + static_cast<usize>(rowTap.at[k]) * w * n;
    for (usize x = 0; x < columns.size(); ++x)
        for (u32 c = 0; c < n; ++c) {
            f32 sum = 0.0f;
            for (u32 j = 0; j < 4; ++j) {
                f32 line = 0.0f;
                for (u32 i = 0; i < 4; ++i) line += columns[x].w[i] * static_cast<f32>(rows[j][static_cast<usize>(columns[x].at[i]) * n + c]);
                sum += rowTap.w[j] * line;
            }
            out[x * n + c] = sum;
        }
}

void gaussian(Plane& p, f32 sigma) {
    const i32 radius = static_cast<i32>(std::ceil(sigma * 3.0f));
    std::vector<f32> kernel(static_cast<usize>(radius) * 2 + 1);
    f32 total = 0.0f;
    for (i32 i = -radius; i <= radius; ++i) total += kernel[static_cast<usize>(i + radius)] = std::exp(-0.5f * static_cast<f32>(i * i) / (sigma * sigma));
    for (f32& k : kernel) k /= total;
    Plane t;
    t.resize(p.w, p.h, p.channels);
    const i32 w = static_cast<i32>(p.w), h = static_cast<i32>(p.h);
    const u32 n = p.channels;
    for (i32 y = 0; y < h; ++y) {
        const f32* src = p.row(static_cast<u32>(y));
        f32* dst = t.row(static_cast<u32>(y));
        for (i32 i = -radius; i <= radius; ++i) {
            const f32 k = kernel[static_cast<usize>(i + radius)];
            for (i32 x = 0; x < w; ++x) {
                const f32* s = src + static_cast<usize>(std::clamp(x + i, 0, w - 1)) * n;
                for (u32 c = 0; c < n; ++c) dst[static_cast<usize>(x) * n + c] += k * s[c];
            }
        }
    }
    std::fill(p.v.begin(), p.v.end(), 0.0f);
    for (i32 y = 0; y < h; ++y) {
        f32* dst = p.row(static_cast<u32>(y));
        for (i32 i = -radius; i <= radius; ++i) {
            const f32 k = kernel[static_cast<usize>(i + radius)];
            const f32* s = t.row(static_cast<u32>(std::clamp(y + i, 0, h - 1)));
            for (usize x = 0; x < static_cast<usize>(w) * n; ++x) dst[x] += k * s[x];
        }
    }
}

/// RGB da foto; os pixels transparentes recebem a cor visível mais perto (a
/// rede nunca viu transparência: com preto ali ela escureceria a borda).
void opaque_rgb(const u8* rgba, u32 w, u32 h, std::vector<u8>& rgb, bool& hasAlpha) {
    const usize n = static_cast<usize>(w) * h;
    rgb.resize(n * 3);
    hasAlpha = false;
    for (usize i = 0; i < n; ++i) {
        std::memcpy(rgb.data() + i * 3, rgba + i * 4, 3);
        hasAlpha = hasAlpha || rgba[i * 4 + 3] != 255;
    }
    if (!hasAlpha) return;
    std::vector<u8> known(n);
    for (usize i = 0; i < n; ++i) known[i] = rgba[i * 4 + 3] > 8;
    // Duas varreduras (ida e volta) levam a cor do vizinho já conhecido.
    const auto take = [&](usize to, usize from) {
        if (known[to] || !known[from]) return;
        std::memcpy(rgb.data() + to * 3, rgb.data() + from * 3, 3);
        known[to] = 1;
    };
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x) {
            const usize i = static_cast<usize>(y) * w + x;
            if (x) take(i, i - 1);
            if (y) take(i, i - w);
        }
    for (u32 y = h; y-- > 0;)
        for (u32 x = w; x-- > 0;) {
            const usize i = static_cast<usize>(y) * w + x;
            if (x + 1 < w) take(i, i + 1);
            if (y + 1 < h) take(i, i + w);
        }
}

/// Redução por área de um RGB8 (o resample_area do import trabalha em RGBA pré-multiplicado).
void reduce_rgb(const std::vector<u8>& src, u32 w, u32 h, u32 tw, u32 th, std::vector<u8>& out) {
    if (tw == w && th == h) { out = src; return; }
    std::vector<u8> rgba(static_cast<usize>(w) * h * 4, 255), small(static_cast<usize>(tw) * th * 4);
    for (usize i = 0; i < static_cast<usize>(w) * h; ++i) std::memcpy(rgba.data() + i * 4, src.data() + i * 3, 3);
    (void)image::resample_area(rgba.data(), w, h, small.data(), tw, th, static_cast<usize>(w) * 4);
    out.resize(static_cast<usize>(tw) * th * 3);
    for (usize i = 0; i < static_cast<usize>(tw) * th; ++i) std::memcpy(out.data() + i * 3, small.data() + i * 4, 3);
}

u8 byte(f32 v) noexcept { return static_cast<u8>(std::clamp(v, 0.0f, 255.0f) + 0.5f); }

/// Máximo (ou mínimo) num disco de raio r, borda repetida.
void disc(const std::vector<u8>& src, u32 w, u32 h, i32 r, bool highest, std::vector<u8>& out) {
    out.resize(src.size());
    std::vector<u8> line(static_cast<usize>(w) + 2 * static_cast<usize>(r));
    std::vector<i32> half(static_cast<usize>(r) * 2 + 1);
    for (i32 dy = -r; dy <= r; ++dy)
        half[static_cast<usize>(dy + r)] = static_cast<i32>(std::lround(std::sqrt(static_cast<f32>(r * r - dy * dy))));
    for (u32 y = 0; y < h; ++y) {
        u8* dst = out.data() + static_cast<usize>(y) * w;
        std::memset(dst, highest ? 0 : 255, w);
        for (i32 dy = -r; dy <= r; ++dy) {
            const u8* from = src.data() + static_cast<usize>(std::clamp(static_cast<i32>(y) + dy, 0, static_cast<i32>(h) - 1)) * w;
            std::memset(line.data(), from[0], static_cast<usize>(r));
            std::memcpy(line.data() + r, from, w);
            std::memset(line.data() + r + w, from[w - 1], static_cast<usize>(r));
            const i32 reach = half[static_cast<usize>(dy + r)];
            for (i32 dx = -reach; dx <= reach; ++dx) {
                const u8* s = line.data() + r + dx;
                if (highest) for (u32 x = 0; x < w; ++x) dst[x] = std::max(dst[x], s[x]);
                else for (u32 x = 0; x < w; ++x) dst[x] = std::min(dst[x], s[x]);
            }
        }
    }
}
/// Quanto cada pixel é uma linha fina escura (`dark`) ou clara, em níveis de 8 bits.
void thin_lines(const std::vector<u8>& luma, u32 w, u32 h, i32 r, bool dark, std::vector<u8>& out) {
    std::vector<u8> t;
    disc(luma, w, h, r, dark, t);
    disc(t, w, h, r, !dark, out);
    for (usize i = 0; i < out.size(); ++i) out[i] = static_cast<u8>(dark ? std::max(out[i] - luma[i], 0) : std::max(luma[i] - out[i], 0));
}

/// A rede desenha rachaduras escuras em textura que não entende. Elas são linhas
/// escuras sozinhas (cabelo e pelo têm fios claros e escuros juntos) que a foto
/// quase não tem: ali o resultado volta para perto da foto ampliada. Linha que a
/// foto mostra (letra, cílio, traço) fica. Roda antes da trava de luz e cor, que
/// devolve o brilho somado aqui. `f` = pixels do resultado por pixel da rede.
void drop_invented_lines(std::vector<u8>& out, u32 W, u32 H, const std::vector<u8>& rgb, u32 width, u32 height, u32 nw, u32 nh, u32 f) {
    if (f < 2) return;
    const auto luma = [](const auto* p) { return 0.2126f * static_cast<f32>(p[0]) + 0.7152f * static_cast<f32>(p[1]) + 0.0722f * static_cast<f32>(p[2]); };
    const auto sx = cubic_taps(width, W), sy = cubic_taps(height, H);
    const usize pixels = static_cast<usize>(W) * H;
    std::vector<f32> line(static_cast<usize>(W) * 3);
    std::vector<u8> fresh(pixels), photo(pixels), dark, other;
    for (u32 y = 0; y < H; ++y) {
        cubic_row(rgb.data(), width, 3, sy[y], sx, line.data());
        for (u32 x = 0; x < W; ++x) {
            const usize i = static_cast<usize>(y) * W + x;
            fresh[i] = byte(luma(out.data() + i * 3));
            photo[i] = byte(luma(line.data() + static_cast<usize>(x) * 3));
        }
    }
    const i32 r = static_cast<i32>(f);
    // Por pixel da rede: média das linhas escuras, média das claras, e a maior linha escura da foto.
    Plane mean, seen, cells;
    mean.resize(nw, nh, 2);
    seen.resize(nw, nh, 1);
    cells.resize(nw, nh, 1);
    const f32 part = 1.0f / static_cast<f32>(f * f);
    const auto gather = [&](const std::vector<u8>& from, auto&& add) {
        for (u32 y = 0; y < H; ++y)
            for (u32 x = 0; x < W; ++x) add(x / f, y / f, static_cast<f32>(from[static_cast<usize>(y) * W + x]));
    };
    thin_lines(photo, W, H, r, true, other);
    gather(other, [&](u32 x, u32 y, f32 v) { cells.row(y)[x] = std::max(cells.row(y)[x], v); });
    // Com as vizinhas: o traço da rede pode cair na célula ao lado.
    for (u32 y = 0; y < nh; ++y)
        for (u32 x = 0; x < nw; ++x)
            for (u32 j = y ? y - 1 : 0; j <= std::min(y + 1, nh - 1); ++j)
                for (u32 i = x ? x - 1 : 0; i <= std::min(x + 1, nw - 1); ++i) seen.row(y)[x] = std::max(seen.row(y)[x], cells.row(j)[i]);
    photo = {};
    thin_lines(fresh, W, H, r, false, other);
    gather(other, [&](u32 x, u32 y, f32 v) { mean.row(y)[x * 2 + 1] += v * part; });
    other = {};
    thin_lines(fresh, W, H, r, true, dark);
    gather(dark, [&](u32 x, u32 y, f32 v) { mean.row(y)[x * 2] += v * part; });
    gaussian(mean, 2.5f);
    const auto lx = linear_taps(nw, W), ly = linear_taps(nh, H);
    for (u32 y = 0; y < H; ++y) {
        cubic_row(rgb.data(), width, 3, sy[y], sx, line.data());
        const Tap& v = ly[y];
        for (u32 x = 0; x < W; ++x) {
            const usize i = static_cast<usize>(y) * W + x;
            const f32 depth = dark[i];
            if (depth <= 2.0f) continue;
            const Tap& u = lx[x];
            const auto at = [&](const Plane& p, u32 c) {
                const u32 k = p.channels;
                const f32 *a = p.row(v.a), *b = p.row(v.b);
                const f32 top = a[u.a * k + c] + (a[u.b * k + c] - a[u.a * k + c]) * u.t, low = b[u.a * k + c] + (b[u.b * k + c] - b[u.a * k + c]) * u.t;
                return top + (low - top) * v.t;
            };
            const f32 had = at(seen, 0), excess = depth - 2.0f - std::min(1.5f, had / 120.0f) * had;
            // Contraste forte na própria foto (letra, cílio, traço) nunca é invenção.
            const f32 doubt = std::clamp((95.0f - had) / 45.0f, 0.0f, 1.0f);
            if (excess <= 0.0f || doubt <= 0.0f) continue;
            const f32 alone = std::clamp((at(mean, 0) / (at(mean, 1) + 0.5f) - 1.2f) / 0.6f, 0.0f, 1.0f);
            const f32 t = doubt * excess / depth * alone * alone * (3.0f - 2.0f * alone);
            u8* p = out.data() + i * 3;
            for (u32 c = 0; c < 3; ++c) {
                // Meio caminho entre a foto ampliada e a linha fechada: a foto
                // borrada ainda guarda um resto escuro da linha.
                const f32 now = p[c], filled = now + depth, seenThere = line[static_cast<usize>(x) * 3 + c];
                const f32 back = std::clamp(seenThere + 0.5f * std::max(filled - seenThere, 0.0f), now, filled);
                p[c] = byte(now + (back - now) * t);
            }
        }
    }
}


} // namespace

PhotoPlan plan_photo(u32 width, u32 height, u32 scale, bool gpu) noexcept {
    PhotoPlan plan;
    if (width < 8 || height < 8 || width > 16384 || height > 16384 || (scale != 2 && scale != 4)) return plan;
    const f64 w = width, h = height;
    f64 k = std::min({static_cast<f64>(scale), kPhotoMaxSide / std::max(w, h), std::sqrt(static_cast<f64>(kPhotoMaxPixels) / (w * h))});
    k = std::max(k, std::min(1.0, kPhotoMaxSide / std::max(w, h)));
    for (u32 d : {1u, 2u, 4u}) {
        const u32 nw = static_cast<u32>(std::floor(w * k * d / 4.0 + 1e-6)), nh = static_cast<u32>(std::floor(h * k * d / 4.0 + 1e-6));
        if (nw < 2 || nh < 2 || nw > width || nh > height) continue;
        if (plan.valid() && static_cast<u64>(nw) * nh > (gpu ? kNetMaxPixelsGpu : kNetMaxPixelsCpu)) continue;
        plan = {nw * 4 / d, nh * 4 / d, nw, nh, d};
    }
    return plan;
}

bool PhotoEnhancer::available() noexcept {
    return static_cast<bool>(hyper::neural::embedded("realesrgan-x4plus/x4plus-fp16.param")) &&
           static_cast<bool>(hyper::neural::embedded("realesrgan-x4plus/x4plus-fp16.bin"));
}

Status PhotoEnhancer::run(const u8* rgba, u32 width, u32 height, u32 scale, const std::atomic<bool>& cancel, Progress progress,
                          void* context, std::vector<u8>& out, PhotoPlan& plan, Report* report, bool cpuOnly) noexcept try {
    using namespace hyper::neural;
    const auto began = std::chrono::steady_clock::now();
    plan = plan_photo(width, height, scale);
    if (!rgba || !plan.valid()) return Status{Errc::InvalidArgument, "tamanho da foto fora do limite"};
    if (cancel.load(std::memory_order_relaxed)) return Errc::Cancelled;

    NetSource src;
    src.param = embedded("realesrgan-x4plus/x4plus-fp16.param");
    src.weights = embedded("realesrgan-x4plus/x4plus-fp16.bin");
    src.cpuFp16 = true;            // 64 MB de pesos em fp32: metade onde a CPU tem fp16
    src.cpuFp16Arithmetic = true;
    // 69 blocos em série: em 16 bits o arredondamento se acumula e a GPU desenha um
    // detalhe um pouco diferente da CPU. Em 32 bits as duas batem, mas a foto grande
    // leva 3 vezes mais (e os blocos encolhem): só na que cabe num bloco.
    src.gpuFull32 = static_cast<u64>(plan.netWidth) * plan.netHeight <= 128u * 128u;
    NetRunner runner;
    const Status loaded = runner.load(src, cpuOnly ? Backend::Cpu : Backend::Vulkan, false, true);
    if (!loaded.ok()) return loaded;
    if (runner.backend() == Backend::Cpu) plan = plan_photo(width, height, scale, false);

    const u32 W = plan.outWidth, H = plan.outHeight, nw = plan.netWidth, nh = plan.netHeight;
    const u64 fixed = static_cast<u64>(width) * height * 7 + static_cast<u64>(W) * H * 9 + static_cast<u64>(nw) * nh * 35;
    const u64 available = system_available_bytes();
    if (available && fixed + (160ull << 20) > available)
        return Status{Errc::BudgetExceeded, "memoria insuficiente para ampliar esta foto"};

    std::vector<u8> rgb, net;
    bool hasAlpha = false;
    opaque_rgb(rgba, width, height, rgb, hasAlpha);
    reduce_rgb(rgb, width, height, nw, nh, net);
    std::vector<u8> fresh;
    // Soma dos blocos com peso: 16 x 16 partes por pixel, 255 * 256 cabe em 16 bits.
    std::vector<u16> blend;

    hyper::DeviceProfile profile;
    profile.abi64 = !kAddressSpace32;
    const u64 budget = std::max<u64>(inference_budget(profile, 0), 96ull << 20);
    // Três mapas de 64 canais na resolução final do bloco mandam no pico.
    const auto peakOf = [](u32 side, u32 bytes) { const u64 e = side * 4ull; return e * e * 64 * 3 * bytes; };

    // Um bloco (com a borda) pela rede. false = falhou (sem memória, driver).
    const auto infer = [&](u32 x0, u32 y0, u32 tw, u32 th, std::vector<u8>& input, ncnn::Mat& result, ncnn::Allocator* allocator) {
        static constexpr float kNorm[3] = {1.0f / 255.0f, 1.0f / 255.0f, 1.0f / 255.0f};
        input.resize(static_cast<usize>(tw) * th * 3);
        for (u32 row = 0; row < th; ++row)
            std::memcpy(input.data() + static_cast<usize>(row) * tw * 3, net.data() + (static_cast<usize>(y0 + row) * nw + x0) * 3, tw * 3u);
        ncnn::Mat in = ncnn::Mat::from_pixels(input.data(), ncnn::Mat::PIXEL_RGB, static_cast<int>(tw), static_cast<int>(th), allocator);
        if (in.empty()) return false;
        in.substract_mean_normalize(nullptr, kNorm);
        if (!runner.infer(in, result, allocator) || result.w != static_cast<int>(tw * 4) || result.h != static_cast<int>(th * 4) || result.c != 3)
            return false;
        // Driver que devolve NaN ou um bloco sem nada: vale como falha.
        f64 sum = 0.0, given = 0.0;
        for (int c = 0; c < 3; ++c) { const float* p = result.channel(c); for (int i = 0; i < result.w * result.h; i += 37) sum += p[i]; }
        for (usize i = 0; i < input.size(); i += 37) given += input[i];
        given /= static_cast<f64>((input.size() + 36) / 37) * 255.0;
        sum /= 3.0 * ((result.w * result.h + 36) / 37);
        return std::isfinite(sum) && std::fabs(sum - given) < 0.25;
    };
    // A rede enxerga mais longe que a margem: com corte seco a emenda aparecia
    // (salto de até 2x o das colunas em volta). Os blocos se misturam em meia
    // margem de cada lado.
    const auto marginOf = [](u32 tile) { return tile >= 128 ? 24u : 16u; };
    u32 tiles = 0;
    u64 peak = 0;
    f32 shown = 0.0f;
    std::mutex progressMutex, blendMutex;
    const auto pass = [&](u32 tile, u32 workers, u64 perWorker) -> Status {
        const u32 columns = (nw + tile - 1) / tile, rows = (nh + tile - 1) / tile, margin = marginOf(tile), reach = margin / 2;
        tiles = columns * rows;
        WorkerPool pool;
        const Status started = pool.start(workers);
        if (!started.ok()) return started;
        std::vector<std::unique_ptr<BoundedAllocator>> allocators;
        std::vector<std::vector<u8>> inputs(pool.size()), pieces(pool.size());
        blend.assign(static_cast<usize>(W) * H * 3, 0);
        for (u32 i = 0; i < pool.size(); ++i) allocators.push_back(std::make_unique<BoundedAllocator>(perWorker));
        std::atomic<u32> done{0};
        std::atomic<bool> failed{false};
        const u32 f = 4 / plan.divide;
        pool.run(tiles, [&](u32 job, u32 worker) {
            if (failed.load(std::memory_order_relaxed) || cancel.load(std::memory_order_relaxed)) return;
            const u32 x = (job % columns) * tile, y = (job / columns) * tile;
            const u32 x0 = x > margin ? x - margin : 0, y0 = y > margin ? y - margin : 0;
            const u32 x1 = std::min(nw, x + tile + margin), y1 = std::min(nh, y + tile + margin);
            // O que este bloco escreve, e o peso (0..16) em cada eixo. A rampa do
            // vizinho é o complemento exato: a soma dá sempre 256.
            const u32 wx0 = (x ? x - reach : 0) * f, wy0 = (y ? y - reach : 0) * f;
            const u32 wx1 = std::min(nw, x + tile + reach) * f, wy1 = std::min(nh, y + tile + reach) * f;
            const auto weight = [&](u32 at, u32 start, u32 size) {
                const i32 half = static_cast<i32>(reach * f);
                const auto ramp = [&](u32 edge) {
                    return static_cast<u32>(std::clamp((static_cast<i32>(at) - static_cast<i32>(edge * f) + half) * 16 / (2 * half), 0, 16));
                };
                const u32 end = start + tile;
                return (start ? ramp(start) : 16u) - (end < size ? ramp(end) : 0u);
            };
            try {
                ncnn::Mat result;
                if (!infer(x0, y0, x1 - x0, y1 - y0, inputs[worker], result, allocators[worker].get())) { failed.store(true); return; }
                const u32 pw = wx1 - wx0, ph = wy1 - wy0;
                std::vector<u8>& piece = pieces[worker];
                piece.resize(static_cast<usize>(pw) * ph * 3);
                mat_to_rgb(result, plan.divide, wx0 - x0 * f, wy0 - y0 * f, pw, ph, piece.data(), pw * 3);
                std::vector<u16> across(pw);
                for (u32 i = 0; i < pw; ++i) across[i] = static_cast<u16>(weight(wx0 + i, x, nw));
                std::lock_guard<std::mutex> lock(blendMutex);
                for (u32 j = 0; j < ph; ++j) {
                    const u32 down = weight(wy0 + j, y, nh);
                    const u8* from = piece.data() + static_cast<usize>(j) * pw * 3;
                    u16* to = blend.data() + (static_cast<usize>(wy0 + j) * W + wx0) * 3;
                    for (u32 i = 0; i < pw; ++i)
                        for (u32 c = 0; c < 3; ++c) to[i * 3 + c] = static_cast<u16>(to[i * 3 + c] + from[i * 3 + c] * across[i] * down);
                }
            } catch (...) { failed.store(true); return; }
            const f32 part = 0.96f * static_cast<f32>(done.fetch_add(1) + 1) / static_cast<f32>(tiles);
            std::lock_guard<std::mutex> lock(progressMutex);
            shown = std::max(shown, part);
            if (progress) progress(context, shown);
        });
        pool.stop();
        peak = 0;
        for (const auto& a : allocators) peak += a->peak();
        if (cancel.load(std::memory_order_relaxed)) return Errc::Cancelled;
        return failed.load() ? Status{Errc::BudgetExceeded, "a rede nao terminou um bloco da foto"} : OkStatus;
    };
    Status ran = Errc::InvalidState;
    if (runner.backend() == Backend::Vulkan) {
        // O ncnn manda a rede inteira numa submissão: num celular um bloco
        // grande passa de segundos e o sistema derruba a GPU. Um bloco pequeno
        // mede a velocidade e decide o lado.
        const u32 pw = std::min(nw, 64u), ph = std::min(nh, 64u);
        std::vector<u8> input;
        ncnn::Mat result;
        BoundedAllocator probe{std::max(budget, peakOf(64, 4))};
        bool ok = infer((nw - pw) / 2, (nh - ph) / 2, pw, ph, input, result, &probe);   // aquece
        const auto t0 = std::chrono::steady_clock::now();
        ok = ok && infer((nw - pw) / 2, (nh - ph) / 2, pw, ph, input, result, &probe);
        const f32 ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count() * 4096.0f / static_cast<f32>(pw * ph);
        result.release();
        // ~0,8 s por submissão, com a borda.
        const f32 side = std::sqrt(800.0f / std::max(ms, 0.5f)) * 64.0f;
        u32 tile = std::clamp(static_cast<u32>(std::max(side - 48.0f, 0.0f)) / 16 * 16, 32u, 192u);
        while (tile > 32 && peakOf(tile + 2 * marginOf(tile), src.gpuFull32 ? 4 : 2) > budget) tile -= 16;
        if (ok) ran = pass(tile, 1, std::max<u64>(budget, 256ull << 20));
        if (!ran.ok() && ran.code() != Errc::Cancelled) {
            AUREA_LOG_WARN("AureaEnchance Image: a GPU falhou num bloco; segue na CPU");
            const Status cpu = runner.fallback_to_cpu();
            if (!cpu.ok()) return cpu;
        }
    }
    if (!ran.ok() && ran.code() != Errc::Cancelled) {
        // CPU: uma thread por bloco (o ncnn está sem OpenMP), blocos menores.
        u32 workers = cpu_workers(profile), tile = 96;
        const auto need = [&] { return peakOf(tile + 2 * marginOf(tile), 4); };
        while (workers > 1 && need() * workers > budget) --workers;
        while (tile > 32 && need() > budget) tile -= 16;
        ran = pass(tile, workers, std::max(budget / workers, need() * 2));
    }
    if (!ran.ok()) return ran;
    if (report) { report->gpu = runner.backend() == Backend::Vulkan; report->tiles = tiles; report->peakBytes = peak; }
    runner.release();
    fresh.resize(blend.size());
    for (usize i = 0; i < blend.size(); ++i) fresh[i] = static_cast<u8>((blend[i] + 128u) >> 8);
    blend = {};
    if (cancel.load(std::memory_order_relaxed)) return Errc::Cancelled;
    drop_invented_lines(fresh, W, H, rgb, width, height, nw, nh, 4 / plan.divide);

    // A luz e a cor voltam a ser as da foto: a diferença, na resolução da
    // entrada da rede, suavizada (luz larga; cor mais justa, que é onde a rede
    // tinge o cinza).
    Plane light, colour;
    light.resize(nw, nh, 1);
    colour.resize(nw, nh, 3);
    {
        const u32 f = 4 / plan.divide;
        const f32 inv = 1.0f / static_cast<f32>(f * f);
        for (u32 y = 0; y < nh; ++y)
            for (u32 x = 0; x < nw; ++x) {
                f32 d[3];
                for (u32 c = 0; c < 3; ++c) {
                    u32 sum = 0;
                    for (u32 j = 0; j < f; ++j)
                        for (u32 i = 0; i < f; ++i) sum += fresh[(static_cast<usize>(y * f + j) * W + x * f + i) * 3 + c];
                    d[c] = static_cast<f32>(net[(static_cast<usize>(y) * nw + x) * 3 + c]) - static_cast<f32>(sum) * inv;
                }
                const f32 l = 0.2126f * d[0] + 0.7152f * d[1] + 0.0722f * d[2];
                light.row(y)[x] = l;
                for (u32 c = 0; c < 3; ++c) colour.row(y)[x * 3 + c] = d[c] - l;
            }
    }
    gaussian(light, 4.0f);
    gaussian(colour, 1.5f);
    if (cancel.load(std::memory_order_relaxed)) return Errc::Cancelled;

    const bool band = static_cast<f64>(nw) < 0.97 * width;
    const auto lx = linear_taps(nw, W), ly = linear_taps(nh, H);
    const auto nx = cubic_taps(nw, W), ny = cubic_taps(nh, H), sx = cubic_taps(width, W), sy = cubic_taps(height, H);
    std::vector<u8> alpha;
    if (hasAlpha) {
        alpha.resize(static_cast<usize>(width) * height);
        for (usize i = 0; i < alpha.size(); ++i) alpha[i] = rgba[i * 4 + 3];
    }
    std::vector<f32> whole(static_cast<usize>(W) * 3), seen(static_cast<usize>(W) * 3), matte(W);
    out.resize(static_cast<usize>(W) * H * 4);
    for (u32 y = 0; y < H; ++y) {
        if (band) {
            cubic_row(rgb.data(), width, 3, sy[y], sx, whole.data());
            cubic_row(net.data(), nw, 3, ny[y], nx, seen.data());
        }
        if (hasAlpha) cubic_row(alpha.data(), width, 1, sy[y], sx, matte.data());
        const f32 *l0 = light.row(ly[y].a), *l1 = light.row(ly[y].b), *c0 = colour.row(ly[y].a), *c1 = colour.row(ly[y].b);
        const u8* src8 = fresh.data() + static_cast<usize>(y) * W * 3;
        u8* dst = out.data() + static_cast<usize>(y) * W * 4;
        for (u32 x = 0; x < W; ++x) {
            const Tap& t = lx[x];
            const auto lerp2 = [&](const f32* a, const f32* b, u32 n, u32 c) {
                const f32 top = a[t.a * n + c] + (a[t.b * n + c] - a[t.a * n + c]) * t.t;
                const f32 low = b[t.a * n + c] + (b[t.b * n + c] - b[t.a * n + c]) * t.t;
                return top + (low - top) * ly[y].t;
            };
            const f32 l = lerp2(l0, l1, 1, 0);
            for (u32 c = 0; c < 3; ++c) {
                f32 v = static_cast<f32>(src8[x * 3 + c]) + l + lerp2(c0, c1, 3, c);
                if (band) v += kBandGain * (whole[x * 3 + c] - seen[x * 3 + c]);
                dst[x * 4 + c] = byte(v);
            }
            dst[x * 4 + 3] = hasAlpha ? byte(matte[x]) : 255;
        }
    }
    if (progress) progress(context, 1.0f);
    if (report) report->milliseconds = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - began).count();
    return cancel.load(std::memory_order_relaxed) ? Status{Errc::Cancelled} : OkStatus;
} catch (const std::bad_alloc&) {
    return Status{Errc::OutOfMemory, "memoria insuficiente para ampliar esta foto"};
} catch (...) {
    return Status{Errc::InvalidState, "a rede da foto falhou"};
}

bool PhotoEnhancer::blend(const u8* rgba, u32 width, u32 height, f32 amount, std::vector<u8>& enhanced, u32 W, u32 H) noexcept try {
    if (!rgba || !width || !height || !W || !H || enhanced.size() != static_cast<usize>(W) * H * 4) return false;
    const f32 k = std::isfinite(amount) ? std::clamp(amount, 0.0f, 1.0f) : 1.0f;
    if (k >= 0.999f) return true;
    std::vector<u8> rgb;
    bool hasAlpha = false;
    opaque_rgb(rgba, width, height, rgb, hasAlpha);
    const auto sx = cubic_taps(width, W), sy = cubic_taps(height, H);
    std::vector<f32> line(static_cast<usize>(W) * 3);
    for (u32 y = 0; y < H; ++y) {
        cubic_row(rgb.data(), width, 3, sy[y], sx, line.data());
        u8* dst = enhanced.data() + static_cast<usize>(y) * W * 4;
        for (u32 x = 0; x < W; ++x)
            for (u32 c = 0; c < 3; ++c) dst[x * 4 + c] = byte(line[x * 3 + c] * (1.0f - k) + static_cast<f32>(dst[x * 4 + c]) * k);
    }
    return true;
} catch (...) {
    return false;
}

} // namespace aurea::ai
