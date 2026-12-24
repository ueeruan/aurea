// Aurea / character / AnimeParts.cpp — ver AnimeParts.hpp.
#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "aurea/character/AnimeParts.hpp"

#include <datareader.h>
#include <net.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <string>

/// Modelos embutidos (cmake/AureaHyperNeural.cmake).
bool aurea_hyper_embedded_lookup(const char* id, const unsigned char** data, std::size_t* size);

namespace aurea::character {
namespace {

constexpr u32 kInput = 512;

/// O quadrado `center`/`side` da imagem em 512×512 (RGB −0,5..0,5), como no treino: a
/// sobra em volta da imagem é branca e, fora do quadrado que a contém, repete a borda.
void crop_input(const u8* rgba, u32 w, u32 h, Vec2 center, f32 side, ncnn::Mat& in) {
    const f32 whole = static_cast<f32>(std::max(w, h)), left = 0.5f * (static_cast<f32>(w) - whole), top = 0.5f * (static_cast<f32>(h) - whole);
    const f32 step = side / static_cast<f32>(kInput);
    const u32 taps = std::clamp(static_cast<u32>(std::ceil(step)), 1u, 16u);   // reduzindo, a média da área
    const f32 part = step / static_cast<f32>(taps), share = 1.0f / static_cast<f32>(taps * taps * 255u);
    const auto texel = [&](i32 x, i32 y, f32 c[3], f32 k) {
        const bool out = x < 0 || y < 0 || x >= static_cast<i32>(w) || y >= static_cast<i32>(h);
        const u8* p = out ? nullptr : rgba + (static_cast<usize>(y) * w + static_cast<usize>(x)) * 4;
        const f32 a = out ? 0.0f : static_cast<f32>(p[3]) / 255.0f;
        for (u32 m = 0; m < 3; ++m) c[m] += k * (255.0f + (out ? 0.0f : (static_cast<f32>(p[m]) - 255.0f) * a));
    };
    f32* plane[3] = {in.channel(0), in.channel(1), in.channel(2)};
    for (u32 y = 0; y < kInput; ++y)
        for (u32 x = 0; x < kInput; ++x) {
            f32 c[3] = {};
            for (u32 b = 0; b < taps; ++b) {
                const f32 v = std::clamp(center.y - 0.5f * side + step * static_cast<f32>(y) + part * (static_cast<f32>(b) + 0.5f), top + 0.5f, top + whole - 0.5f) - 0.5f;
                const i32 iy = static_cast<i32>(std::floor(v));
                const f32 ty = v - static_cast<f32>(iy);
                for (u32 a = 0; a < taps; ++a) {
                    const f32 u = std::clamp(center.x - 0.5f * side + step * static_cast<f32>(x) + part * (static_cast<f32>(a) + 0.5f), left + 0.5f, left + whole - 0.5f) - 0.5f;
                    const i32 ix = static_cast<i32>(std::floor(u));
                    const f32 tx = u - static_cast<f32>(ix);
                    texel(ix, iy, c, (1.0f - tx) * (1.0f - ty));
                    if (tx > 0.0f) texel(ix + 1, iy, c, tx * (1.0f - ty));
                    if (ty > 0.0f) texel(ix, iy + 1, c, (1.0f - tx) * ty);
                    if (tx > 0.0f && ty > 0.0f) texel(ix + 1, iy + 1, c, tx * ty);
                }
            }
            for (u32 m = 0; m < 3; ++m) plane[m][static_cast<usize>(y) * kInput + x] = c[m] * share - 0.5f;
        }
}

bool look(const ncnn::Net& net, const u8* rgba, u32 w, u32 h, Vec2 center, f32 side, AnimeMap& out) {
    constexpr usize S = AnimeMap::kSize, plane = S * S;
    ncnn::Mat in(static_cast<int>(kInput), static_cast<int>(kInput), 3), y;
    if (in.empty()) return false;
    crop_input(rgba, w, h, center, side, in);
    ncnn::Extractor ex = net.create_extractor();
    if (ex.input("in0", in) != 0 || ex.extract("out0", y) != 0 || y.w != static_cast<int>(S) || y.h != static_cast<int>(S)
        || y.c != static_cast<int>(kAnimeClassCount) || y.elemsize != sizeof(f32) || y.elempack != 1) return false;
    std::vector<f32> p(plane * kAnimeClassCount);
    for (u32 k = 0; k < kAnimeClassCount; ++k) std::memcpy(&p[k * plane], static_cast<const f32*>(y.channel(static_cast<int>(k))), plane * sizeof(f32));
    for (usize i = 0; i < plane; ++i) {
        f32 best = p[i], sum = 0.0f;
        for (u32 k = 1; k < kAnimeClassCount; ++k) best = std::max(best, p[k * plane + i]);
        if (!std::isfinite(best)) return false;
        for (u32 k = 0; k < kAnimeClassCount; ++k) sum += p[k * plane + i] = std::exp(p[k * plane + i] - best);
        for (u32 k = 0; k < kAnimeClassCount; ++k) p[k * plane + i] /= sum;
    }
    out.center = center;
    out.side = side;
    out.p = std::move(p);
    return true;
}

/// A cabeça para a segunda olhada: o rosto que a rede viu no lugar do rosto achado
/// (não o de outro personagem da imagem), com o mesmo enquadramento do treino.
bool head_frame(const AnimeMap& map, const Face& face, Vec2& center, f32& side) {
    constexpr u32 S = AnimeMap::kSize;
    constexpr usize plane = static_cast<usize>(S) * S;
    const f32 px = map.side / static_cast<f32>(S);
    Vec2 lo{1e9f, 1e9f}, hi{-1e9f, -1e9f};
    for (const Vec3& p : face.p) { lo.x = std::min(lo.x, p.x); lo.y = std::min(lo.y, p.y); hi.x = std::max(hi.x, p.x); hi.y = std::max(hi.y, p.y); }
    std::vector<u8> on(plane, 0);
    for (usize i = 0; i < plane; ++i) {
        u32 b = 0;
        for (u32 k = 1; k < kAnimeClassCount; ++k) if (map.p[k * plane + i] > map.p[b * plane + i]) b = k;
        on[i] = b == kAnimeFace || b == kAnimeEyes || b == kAnimeMouth || b == kAnimeNose;
    }
    usize most = 60;
    std::vector<u32> piece;
    for (u32 s = 0; s < plane; ++s) {
        if (on[s] != 1) continue;
        piece.assign(1, s);
        on[s] = 2;
        u32 x0 = S, y0 = S, x1 = 0, y1 = 0;
        usize inside = 0;
        for (usize k = 0; k < piece.size(); ++k) {
            const u32 i = piece[k], x = i % S, y = i / S;
            x0 = std::min(x0, x); x1 = std::max(x1, x + 1); y0 = std::min(y0, y); y1 = std::max(y1, y + 1);
            const f32 ix = map.center.x + (static_cast<f32>(x) + 0.5f) * px - 0.5f * map.side, iy = map.center.y + (static_cast<f32>(y) + 0.5f) * px - 0.5f * map.side;
            inside += ix > lo.x && ix < hi.x && iy > lo.y && iy < hi.y;
            const auto go = [&](u32 q) { if (on[q] == 1) { on[q] = 2; piece.push_back(q); } };
            if (x) go(i - 1);
            if (x + 1 < S) go(i + 1);
            if (y) go(i - S);
            if (y + 1 < S) go(i + S);
        }
        if (inside <= most) continue;
        most = inside;
        const f32 bw = static_cast<f32>(x1 - x0) * px, bh = static_cast<f32>(y1 - y0) * px;
        center = Vec2{map.center.x - 0.5f * map.side + 0.5f * static_cast<f32>(x0 + x1) * px, map.center.y - 0.5f * map.side + 0.5f * static_cast<f32>(y0 + y1) * px - 0.12f * bh};
        side = 2.6f * std::max(bw, bh);
    }
    if (most == 60) {   // rosto pequeno demais para a primeira olhada: vai pelo que o detector achou
        const f32 bw = hi.x - lo.x, bh = hi.y - lo.y;
        center = Vec2{0.5f * (lo.x + hi.x), 0.5f * (lo.y + hi.y) - 0.12f * bh};
        side = 2.6f * std::max(bw, bh);
    }
    return side > 8.0f && side < 0.8f * map.side;
}

} // namespace

bool read_anime_parts(const u8* rgba, u32 w, u32 h, const Face& face, AnimeParts& out, u32 threads) noexcept try {
    out = AnimeParts{};
    const unsigned char *param = nullptr, *bin = nullptr;
    std::size_t paramSize = 0, binSize = 0;
    if (!rgba || w < 16 || h < 16 || !aurea_hyper_embedded_lookup("../character/anime-parts.param", &param, &paramSize)
        || !aurea_hyper_embedded_lookup("../character/anime-parts.bin", &bin, &binSize) || !paramSize || !binSize) return false;
    std::vector<u32> weights((binSize + 3) / 4);   // o ncnn exige pesos alinhados enquanto a rede viver
    std::memcpy(weights.data(), bin, binSize);
    ncnn::Net net;
    net.opt.num_threads = static_cast<int>(std::clamp(threads, 1u, 8u));
    net.opt.use_vulkan_compute = false;
    net.opt.use_fp16_arithmetic = false;
    const std::string text(reinterpret_cast<const char*>(param), paramSize);
    const unsigned char* cursor = reinterpret_cast<const unsigned char*>(weights.data());
    ncnn::DataReaderFromMemory reader(cursor);
    if (net.load_param_mem(text.c_str()) != 0 || net.load_model(reader) != 0) return false;
    if (!look(net, rgba, w, h, Vec2{0.5f * static_cast<f32>(w), 0.5f * static_cast<f32>(h)}, static_cast<f32>(std::max(w, h)), out.whole)) return false;
    Vec2 center;
    f32 side = 0.0f;
    if (head_frame(out.whole, face, center, side)) (void)look(net, rgba, w, h, center, side, out.head);
    return true;
} catch (...) {
    out = AnimeParts{};
    return false;
}

bool AnimeMap::at(f32 x, f32 y, std::array<f32, kAnimeClassCount>& out) const noexcept {
    constexpr f32 last = static_cast<f32>(kSize) - 1.0f;
    if (p.empty() || !(side > 0.0f)) return false;
    const f32 u = ((x - center.x) / side + 0.5f) * static_cast<f32>(kSize) - 0.5f, v = ((y - center.y) / side + 0.5f) * static_cast<f32>(kSize) - 0.5f;
    if (!(u >= -0.5f && v >= -0.5f && u <= last + 0.5f && v <= last + 0.5f)) return false;
    const f32 fx = std::clamp(u, 0.0f, last), fy = std::clamp(v, 0.0f, last);
    const u32 x0 = static_cast<u32>(fx), y0 = static_cast<u32>(fy), x1 = std::min(x0 + 1, kSize - 1), y1 = std::min(y0 + 1, kSize - 1);
    const f32 tx = fx - static_cast<f32>(x0), ty = fy - static_cast<f32>(y0);
    for (u32 k = 0; k < kAnimeClassCount; ++k) {
        const f32* m = &p[static_cast<usize>(k) * kSize * kSize];
        out[k] = (m[y0 * kSize + x0] * (1.0f - tx) + m[y0 * kSize + x1] * tx) * (1.0f - ty) + (m[y1 * kSize + x0] * (1.0f - tx) + m[y1 * kSize + x1] * tx) * ty;
    }
    return true;
}

std::array<f32, kAnimeClassCount> AnimeParts::at(f32 x, f32 y) const noexcept {
    std::array<f32, kAnimeClassCount> a{}, b{};
    if (!whole.at(x, y, a)) { a = {}; a[kAnimeBackground] = 1.0f; }
    if (head.at(x, y, b)) {
        // A vista de perto some aos poucos na beirada dela: sem degrau.
        const f32 k = std::max(std::fabs(x - head.center.x), std::fabs(y - head.center.y)) / std::max(0.5f * head.side, 1.0f);
        const f32 e = std::clamp((k - 0.75f) / 0.2f, 0.0f, 1.0f), t = 1.0f - e * e * (3.0f - 2.0f * e);
        for (u32 c = 0; c < kAnimeClassCount; ++c) a[c] += (b[c] - a[c]) * t;
    }
    return a;
}

} // namespace aurea::character
