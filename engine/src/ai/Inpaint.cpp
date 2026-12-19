#include "aurea/ai/Inpaint.hpp"

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include <datareader.h>
#include <net.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

/// Modelos embutidos (cmake/AureaHyperNeural.cmake).
bool aurea_hyper_embedded_lookup(const char* id, const unsigned char** data, std::size_t* size);

namespace aurea::ai {
namespace {

constexpr i32 kSide = 512;   // entrada fixa do gerador
constexpr i32 kCell = 8;     // grade para juntar buracos próximos

struct Net {
    ncnn::Net net;
    std::vector<u32> weights;  // o ncnn exige pesos alinhados enquanto a rede viver
};

std::unique_ptr<Net> load_net() {
    const unsigned char *param = nullptr, *bin = nullptr;
    std::size_t paramSize = 0, binSize = 0;
    if (!aurea_hyper_embedded_lookup("../character/inpaint.param", &param, &paramSize)
        || !aurea_hyper_embedded_lookup("../character/inpaint.bin", &bin, &binSize) || !paramSize || !binSize) return nullptr;
    auto n = std::make_unique<Net>();
    n->net.opt.num_threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 4u));
    n->net.opt.use_vulkan_compute = false;
    n->net.opt.use_fp16_arithmetic = false;
    n->weights.resize((binSize + 3) / 4);
    std::memcpy(n->weights.data(), bin, binSize);
    const std::string text(reinterpret_cast<const char*>(param), paramSize);
    const unsigned char* cursor = reinterpret_cast<const unsigned char*>(n->weights.data());
    ncnn::DataReaderFromMemory reader(cursor);
    if (n->net.load_param_mem(text.c_str()) != 0 || n->net.load_model(reader) != 0) return nullptr;
    return n;
}

struct Box {
    i32 x0, y0, x1, y1;
    bool touches(const Box& o) const noexcept { return x0 < o.x1 && o.x0 < x1 && y0 < o.y1 && o.y0 < y1; }
    void take(const Box& o) noexcept { x0 = std::min(x0, o.x0); y0 = std::min(y0, o.y0); x1 = std::max(x1, o.x1); y1 = std::max(y1, o.y1); }
};

/// Os grupos de buracos: componentes na grade de 8 px, cada um com a margem de
/// contexto que vai pedir; os que se encostam viram um só.
std::vector<Box> groups(const u8* paint, i32 W, i32 H) {
    const i32 gw = (W + kCell - 1) / kCell, gh = (H + kCell - 1) / kCell;
    std::vector<u8> cell(static_cast<usize>(gw) * gh, 0);
    for (i32 y = 0; y < H; ++y)
        for (i32 x = 0; x < W; ++x)
            if (paint[static_cast<usize>(y) * W + x]) cell[static_cast<usize>(y / kCell) * gw + x / kCell] = 1;
    std::vector<i32> mark(cell.size(), -1), stack;
    std::vector<Box> out;
    for (i32 s = 0; s < gw * gh; ++s) {
        if (!cell[s] || mark[s] >= 0) continue;
        Box b{gw, gh, 0, 0};
        const i32 id = static_cast<i32>(out.size());
        stack.assign(1, s);
        mark[s] = id;
        while (!stack.empty()) {
            const i32 c = stack.back();
            stack.pop_back();
            const i32 cx = c % gw, cy = c / gw;
            b.take(Box{cx, cy, cx + 1, cy + 1});
            for (i32 dy = -1; dy <= 1; ++dy)
                for (i32 dx = -1; dx <= 1; ++dx) {
                    const i32 nx = cx + dx, ny = cy + dy;
                    if (nx < 0 || ny < 0 || nx >= gw || ny >= gh) continue;
                    const i32 n = ny * gw + nx;
                    if (cell[n] && mark[n] < 0) { mark[n] = id; stack.push_back(n); }
                }
        }
        out.push_back(Box{b.x0 * kCell, b.y0 * kCell, std::min(b.x1 * kCell, W), std::min(b.y1 * kCell, H)});
    }
    // Com a margem que cada um vai usar, os que se tocam dividem o recorte.
    const auto grown = [](const Box& b) {
        const i32 m = std::max(24, (std::max(b.x1 - b.x0, b.y1 - b.y0) * 2) / 5);
        return Box{b.x0 - m, b.y0 - m, b.x1 + m, b.y1 + m};
    };
    for (bool merged = true; merged;) {
        merged = false;
        for (usize i = 0; i < out.size() && !merged; ++i)
            for (usize j = i + 1; j < out.size(); ++j)
                if (grown(out[i]).touches(grown(out[j]))) { out[i].take(out[j]); out.erase(out.begin() + static_cast<std::ptrdiff_t>(j)); merged = true; break; }
    }
    if (out.size() > 12) {
        Box all = out.front();
        for (const Box& b : out) all.take(b);
        out.assign(1, all);
    }
    return out;
}

bool fill_group(const Net& n, u8* rgb, const u8* known, const u8* paint, i32 W, i32 H, const Box& hole) {
    const i32 big = std::max(hole.x1 - hole.x0, hole.y1 - hole.y0);
    // Recorte quadrado: o buraco ocupa no máximo ~55% do lado; contexto mínimo de
    // 384 px (ou a imagem toda, se for menor) para a rede ver o desenho em volta.
    i32 side = big + 2 * std::max(24, (big * 2) / 5);
    side = std::max(side, std::min(384, std::max(W, H)));
    const i32 cxm = (hole.x0 + hole.x1) / 2, cym = (hole.y0 + hole.y1) / 2;
    const auto place = [side](i32 center, i32 dim) {
        i32 o = center - side / 2;
        if (side <= dim) o = std::clamp(o, 0, dim - side);
        return o;
    };
    const i32 ox = place(cxm, W), oy = place(cym, H);
    const f32 step = static_cast<f32>(side) / static_cast<f32>(kSide);
    const i32 taps = std::clamp(static_cast<i32>(std::ceil(step)), 1, 4);

    ncnn::Mat in(kSide, kSide, 4);
    if (in.empty()) return false;
    f32* mask = in.channel(0);
    f32* plane[3] = {in.channel(1), in.channel(2), in.channel(3)};
    for (i32 v = 0; v < kSide; ++v)
        for (i32 u = 0; u < kSide; ++u) {
            f32 sum[3] = {0, 0, 0};
            i32 good = 0, all = 0;
            for (i32 j = 0; j < taps; ++j)
                for (i32 i = 0; i < taps; ++i) {
                    const f32 fx = static_cast<f32>(ox) + (static_cast<f32>(u) + (static_cast<f32>(i) + 0.5f) / static_cast<f32>(taps)) * step;
                    const f32 fy = static_cast<f32>(oy) + (static_cast<f32>(v) + (static_cast<f32>(j) + 0.5f) / static_cast<f32>(taps)) * step;
                    const i32 x = static_cast<i32>(std::floor(fx)), y = static_cast<i32>(std::floor(fy));
                    ++all;
                    if (x < 0 || y < 0 || x >= W || y >= H) continue;
                    const usize p = static_cast<usize>(y) * W + x;
                    if (!known[p] || paint[p]) continue;
                    ++good;
                    for (u32 k = 0; k < 3; ++k) sum[k] += static_cast<f32>(rgb[p * 3 + k]);
                }
            const usize o = static_cast<usize>(v) * kSide + u;
            const bool sure = good == all;  // só conta como conhecido o que é todo conhecido
            mask[o] = (sure ? 1.0f : 0.0f) - 0.5f;
            for (u32 k = 0; k < 3; ++k) plane[k][o] = sure ? sum[k] / static_cast<f32>(good) * (2.0f / 255.0f) - 1.0f : 0.0f;
        }
    ncnn::Mat out;
    {
        ncnn::Extractor ex = n.net.create_extractor();
        if (ex.input("in0", in) != 0 || ex.extract("out0", out) != 0) return false;
    }
    if (out.w != kSide || out.h != kSide || out.c < 3) return false;
    const f32* res[3] = {out.channel(0), out.channel(1), out.channel(2)};
    const f32 inv = 1.0f / step;
    const i32 x0 = std::max(ox, 0), y0 = std::max(oy, 0), x1 = std::min(ox + side, W), y1 = std::min(oy + side, H);
    for (i32 y = y0; y < y1; ++y)
        for (i32 x = x0; x < x1; ++x) {
            const usize p = static_cast<usize>(y) * W + x;
            if (!paint[p]) continue;
            const f32 u = std::clamp((static_cast<f32>(x - ox) + 0.5f) * inv - 0.5f, 0.0f, static_cast<f32>(kSide - 1));
            const f32 v = std::clamp((static_cast<f32>(y - oy) + 0.5f) * inv - 0.5f, 0.0f, static_cast<f32>(kSide - 1));
            const i32 iu = std::min(static_cast<i32>(u), kSide - 2), iv = std::min(static_cast<i32>(v), kSide - 2);
            const f32 a = u - static_cast<f32>(iu), b = v - static_cast<f32>(iv);
            for (u32 k = 0; k < 3; ++k) {
                const f32* r = res[k] + static_cast<usize>(iv) * kSide + iu;
                const f32 t = (r[0] * (1 - a) + r[1] * a) * (1 - b) + (r[kSide] * (1 - a) + r[kSide + 1] * a) * b;
                rgb[p * 3 + k] = static_cast<u8>(std::clamp(std::lround((t * 0.5f + 0.5f) * 255.0f), 0L, 255L));
            }
        }
    return true;
}

}  // namespace

bool inpaint_rgb(u8* rgb, u32 width, u32 height, const u8* known, const u8* paint) noexcept try {
    if (!rgb || !known || !paint || width < 8 || height < 8) return false;
    const i32 W = static_cast<i32>(width), H = static_cast<i32>(height);
    const std::vector<Box> holes = groups(paint, W, H);
    if (holes.empty()) return true;
    const std::unique_ptr<Net> n = load_net();
    if (!n) return false;
    for (const Box& b : holes)
        if (!fill_group(*n, rgb, known, paint, W, H, b)) return false;
    return true;
} catch (...) {
    return false;
}

}  // namespace aurea::ai
