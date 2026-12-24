// =============================================================================
//  Aurea / scene3d / Terrain.cpp — Terreno 3D procedural (ver Terrain.hpp).
//
//  Tudo na CPU e determinístico: ruído com hash inteiro (sem rand), erosão
//  com gerador PCG semeado, assado das texturas por texel (as threads só
//  dividem linhas; cada texel é calculado sozinho, então o resultado não
//  depende de quantas threads rodaram).
//
//  Referências de comportamento (descrições públicas, código próprio):
//  ruído gradiente de Perlin com fade quíntico; fBm e "ridged multifractal"
//  de Musgrave; ruído celular de Worley (F1); erosão hidráulica por gotas
//  (partícula com inércia, capacidade de sedimento, erosão em raio) e
//  erosão térmica por ângulo de talude; mapeamento triplanar com pesos pela
//  normal elevada à quarta.
// =============================================================================
#include "aurea/scene3d/Terrain.hpp"

#include "aurea/export/ImageEncode.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/scene3d/ModelBudget.hpp"
#include "aurea/scene3d/Environment.hpp"   // 1.2.0 (F8): EXR pelo decodificador do HDRI

#if defined(_MSC_VER)
    #pragma warning(push, 0)
#elif defined(__clang__)
    #pragma clang diagnostic push
    #pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wall"
    #pragma GCC diagnostic ignored "-Wextra"
#endif
#include "stb_image.h"   // a implementação mora no GltfImporter.cpp
#if defined(_MSC_VER)
    #pragma warning(pop)
#elif defined(__clang__)
    #pragma clang diagnostic pop
#elif defined(__GNUC__)
    #pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>

namespace aurea::scene3d {

// GltfImporter.cpp: tangentes, limites e estatísticas (o mesmo fim das formas 3D).
ImportResult finalize_scene_asset(std::unique_ptr<SceneAsset> asset, const ImportOptions& options);

namespace {

constexpr f32 kPi = 3.14159265358979f;

f32 clamp01(f32 v) noexcept { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; }
f32 smoothstep(f32 a, f32 b, f32 x) noexcept {
    if (!(b > a)) return x >= b ? 1.0f : 0.0f;
    const f32 t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
f32 lerp(f32 a, f32 b, f32 t) noexcept { return a + (b - a) * t; }
f32 srgb_to_linear(f32 c) noexcept { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
f32 finite_or(f32 v, f32 fallback) noexcept { return std::isfinite(v) ? v : fallback; }

// -----------------------------------------------------------------------------
// Hash e gerador
// -----------------------------------------------------------------------------
u32 hash3(i32 x, i32 y, u32 seed) noexcept {
    u32 h = seed * 0x9E3779B9u ^ static_cast<u32>(x) * 0x85EBCA6Bu ^ static_cast<u32>(y) * 0xC2B2AE35u;
    h ^= h >> 16; h *= 0x7FEB352Du;
    h ^= h >> 15; h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

struct Pcg {
    u64 state;
    explicit Pcg(u64 seed) noexcept : state(seed * 6364136223846793005ull + 1442695040888963407ull) {}
    u32 next() noexcept {
        const u64 old = state;
        state = old * 6364136223846793005ull + 1442695040888963407ull;
        const u32 xorshifted = static_cast<u32>(((old >> 18u) ^ old) >> 27u);
        const u32 rot = static_cast<u32>(old >> 59u);
        return (xorshifted >> rot) | (xorshifted << ((32u - rot) & 31u));
    }
    f32 unit() noexcept { return static_cast<f32>(next() >> 8) * (1.0f / 16777216.0f); }
};

// 16 direções de gradiente (unitárias).
const std::array<Vec2, 16>& gradients() {
    static const std::array<Vec2, 16> g = [] {
        std::array<Vec2, 16> out{};
        for (u32 i = 0; i < 16; ++i) {
            const f32 a = (static_cast<f32>(i) + 0.5f) * (2.0f * kPi / 16.0f);
            out[i] = Vec2{std::cos(a), std::sin(a)};
        }
        return out;
    }();
    return g;
}

f32 fade(f32 t) noexcept { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

/// Perlin 2D em [-1, 1] aproximadamente. `period` > 0 = periódico (texturas que repetem).
f32 perlin(f32 x, f32 y, u32 seed, i32 period = 0) noexcept {
    const f32 fx = std::floor(x), fy = std::floor(y);
    i32 x0 = static_cast<i32>(fx), y0 = static_cast<i32>(fy);
    const f32 dx = x - fx, dy = y - fy;
    i32 x1 = x0 + 1, y1 = y0 + 1;
    if (period > 0) {
        auto wrap = [period](i32 v) { v %= period; return v < 0 ? v + period : v; };
        x0 = wrap(x0); y0 = wrap(y0); x1 = wrap(x1); y1 = wrap(y1);
    }
    const auto& g = gradients();
    auto dot = [&](i32 ix, i32 iy, f32 ox, f32 oy) {
        const Vec2 d = g[hash3(ix, iy, seed) & 15u];
        return d.x * ox + d.y * oy;
    };
    const f32 n00 = dot(x0, y0, dx, dy), n10 = dot(x1, y0, dx - 1.0f, dy);
    const f32 n01 = dot(x0, y1, dx, dy - 1.0f), n11 = dot(x1, y1, dx - 1.0f, dy - 1.0f);
    const f32 u = fade(dx), v = fade(dy);
    return lerp(lerp(n00, n10, u), lerp(n01, n11, u), v) * 1.41421356f;
}

/// Worley F1 (distância ao ponto mais próximo), ~[0, 1]. `period` > 0 = periódico.
f32 cellular(f32 x, f32 y, u32 seed, i32 period = 0) noexcept {
    const i32 cx = static_cast<i32>(std::floor(x)), cy = static_cast<i32>(std::floor(y));
    f32 best = 8.0f;
    for (i32 oy = -1; oy <= 1; ++oy)
        for (i32 ox = -1; ox <= 1; ++ox) {
            i32 ix = cx + ox, iy = cy + oy;
            i32 hx = ix, hy = iy;
            if (period > 0) { hx %= period; if (hx < 0) hx += period; hy %= period; if (hy < 0) hy += period; }
            const u32 h = hash3(hx, hy, seed);
            const f32 px = static_cast<f32>(ix) + static_cast<f32>(h & 0xFFFFu) * (1.0f / 65536.0f);
            const f32 py = static_cast<f32>(iy) + static_cast<f32>(h >> 16) * (1.0f / 65536.0f);
            const f32 d = (px - x) * (px - x) + (py - y) * (py - y);
            best = std::min(best, d);
        }
    return std::min(1.0f, std::sqrt(best));
}

/// Ruído com oitavas no ponto (x, y) ∈ [0,1]² do terreno. Valor livre (normalizado depois).
f32 sample_noise(const TerrainNoiseSpec& n, f32 x, f32 y) noexcept {
    const u32 seed = n.seed;
    // Deslocamento pela semente: sementes diferentes andam para outro canto do plano.
    const f32 offX = static_cast<f32>(hash3(17, 31, seed) & 0xFFFFu) * (1.0f / 256.0f);
    const f32 offY = static_cast<f32>(hash3(73, 11, seed) & 0xFFFFu) * (1.0f / 256.0f);
    f32 px = x * n.scale + offX, py = y * n.scale + offY;
    if (n.warp > 0.0f) {
        const f32 wx = perlin(px * 0.7f + 5.2f, py * 0.7f + 1.3f, seed + 101u) + 0.5f * perlin(px * 1.4f, py * 1.4f, seed + 102u);
        const f32 wy = perlin(px * 0.7f + 1.7f, py * 0.7f + 9.2f, seed + 103u) + 0.5f * perlin(px * 1.4f + 3.1f, py * 1.4f, seed + 104u);
        px += wx * n.warp * 1.2f;
        py += wy * n.warp * 1.2f;
    }
    f32 sum = 0.0f, norm = 0.0f, amp = 1.0f, freq = 1.0f, weight = 1.0f;
    for (u32 o = 0; o < n.octaves; ++o) {
        const u32 s = seed * 31u + o * 1013u;
        const f32 ox = px * freq, oy = py * freq;
        switch (n.type) {
            case TerrainNoise::Ridged: {
                // Musgrave: crista = 1 − |ruído|, ao quadrado; a oitava pesa pela anterior.
                f32 signal = 1.0f - std::fabs(perlin(ox, oy, s));
                signal *= signal;
                signal *= weight;
                weight = std::clamp(signal * 2.0f, 0.0f, 1.0f);
                sum += signal * amp;
                break;
            }
            case TerrainNoise::Voronoi:
                sum += (1.0f - cellular(ox, oy, s)) * amp;
                break;
            default:
                sum += (perlin(ox, oy, s) * 0.5f + 0.5f) * amp;
                break;
        }
        norm += amp;
        amp *= n.persistence;
        freq *= n.lacunarity;
    }
    return norm > 0.0f ? sum / norm : 0.0f;
}

void normalize_field(std::vector<f32>& h) noexcept {
    if (h.empty()) return;
    f32 lo = h[0], hi = h[0];
    for (f32 v : h) { lo = std::min(lo, v); hi = std::max(hi, v); }
    const f32 range = hi - lo;
    if (!(range > 1e-9f)) { std::fill(h.begin(), h.end(), 0.5f); return; }
    const f32 inv = 1.0f / range;
    for (f32& v : h) v = (v - lo) * inv;
}

/// Mesmo número de threads em qualquer chamada; cada linha é independente.
template <class Row>
void parallel_rows(u32 rows, Row&& row) {
    const u32 hw = std::max(1u, std::thread::hardware_concurrency());
    const u32 threads = std::min({hw, 8u, std::max(1u, rows / 16u)});
    if (threads <= 1) { for (u32 y = 0; y < rows; ++y) row(y); return; }
    std::vector<std::thread> pool;
    auto run = [&](u32 t) { for (u32 y = t; y < rows; y += threads) row(y); };
    u32 started = 1;
    try {
        for (; started < threads; ++started) pool.emplace_back(run, started);
    } catch (...) {
        // Processo no limite de threads: quem subiu continua; o resto roda aqui.
    }
    run(0);
    for (; started < threads; ++started) run(started);
    for (auto& th : pool) th.join();
}

void field_noise(const TerrainNoiseSpec& n, u32 N, std::vector<f32>& out) {
    out.assign(static_cast<usize>(N) * N, 0.0f);
    const f32 inv = N > 1 ? 1.0f / static_cast<f32>(N - 1) : 0.0f;
    parallel_rows(N, [&](u32 j) {
        for (u32 i = 0; i < N; ++i) out[static_cast<usize>(j) * N + i] = sample_noise(n, static_cast<f32>(i) * inv, static_cast<f32>(j) * inv);
    });
    normalize_field(out);
}

/// Amostra bilinear de uma grade quadrada `side`² em UV 0..1 (bordas presas).
f32 sample_grid(const f32* g, u32 side, f32 u, f32 v) noexcept {
    if (side < 2) return side ? g[0] : 0.0f;
    const f32 fx = std::clamp(u, 0.0f, 1.0f) * static_cast<f32>(side - 1);
    const f32 fy = std::clamp(v, 0.0f, 1.0f) * static_cast<f32>(side - 1);
    const u32 x0 = std::min(static_cast<u32>(fx), side - 2), y0 = std::min(static_cast<u32>(fy), side - 2);
    const f32 tx = fx - static_cast<f32>(x0), ty = fy - static_cast<f32>(y0);
    const f32* r0 = g + static_cast<usize>(y0) * side + x0;
    const f32* r1 = r0 + side;
    return lerp(lerp(r0[0], r0[1], tx), lerp(r1[0], r1[1], tx), ty);
}

f32 sample_mask(const std::vector<u8>& m, f32 u, f32 v) noexcept {
    constexpr u32 S = kTerrainMaskSize;
    if (m.size() != static_cast<usize>(S) * S) return 0.0f;
    const f32 fx = std::clamp(u, 0.0f, 1.0f) * static_cast<f32>(S - 1);
    const f32 fy = std::clamp(v, 0.0f, 1.0f) * static_cast<f32>(S - 1);
    const u32 x0 = std::min(static_cast<u32>(fx), S - 2), y0 = std::min(static_cast<u32>(fy), S - 2);
    const f32 tx = fx - static_cast<f32>(x0), ty = fy - static_cast<f32>(y0);
    const usize i = static_cast<usize>(y0) * S + x0;
    const f32 a = lerp(m[i], m[i + 1], tx), b = lerp(m[i + S], m[i + S + 1], tx);
    return lerp(a, b, ty) * (1.0f / 255.0f);
}

// -----------------------------------------------------------------------------
// Erosão
// -----------------------------------------------------------------------------
void thermal_erosion(std::vector<f32>& h, u32 N, u32 iterations, f32 talusHeight) {
    if (N < 3 || iterations == 0) return;
    static constexpr i32 dx[8] = {-1, 1, 0, 0, -1, 1, -1, 1};
    static constexpr i32 dy[8] = {0, 0, -1, 1, -1, -1, 1, 1};
    static constexpr f32 dist[8] = {1, 1, 1, 1, 1.41421356f, 1.41421356f, 1.41421356f, 1.41421356f};
    // Todas as células, bordas inclusive (uma borda que só recebe material
    // vira uma crista falsa na beira do terreno).
    const i32 n = static_cast<i32>(N);
    for (u32 it = 0; it < iterations; ++it) {
        for (i32 j = 0; j < n; ++j)
            for (i32 i = 0; i < n; ++i) {
                const usize c = static_cast<usize>(j) * N + static_cast<usize>(i);
                f32 maxDiff = 0.0f;
                usize lowest = c;
                f32 lowestDist = 1.0f;
                for (u32 k = 0; k < 8; ++k) {
                    const i32 x = i + dx[k], y = j + dy[k];
                    if (x < 0 || y < 0 || x >= n || y >= n) continue;
                    const usize o = static_cast<usize>(y) * N + static_cast<usize>(x);
                    const f32 d = (h[c] - h[o]) / dist[k];
                    if (d > maxDiff) { maxDiff = d; lowest = o; lowestDist = dist[k]; }
                }
                if (lowest != c && maxDiff > talusHeight) {
                    // Metade do excesso (em altura): o par fica no ângulo do talude, sem passar.
                    const f32 move = 0.5f * (maxDiff - talusHeight) * lowestDist;
                    h[c] -= move;
                    h[lowest] += move;
                }
            }
    }
}

struct DropletParams {
    f32 inertia = 0.05f, capacity = 4.0f, minSlope = 0.01f, erode = 0.3f, deposit = 0.3f;
    f32 evaporate = 0.02f, gravity = 4.0f;
    u32 lifetime = 30;
};

void hydraulic_erosion(std::vector<f32>& h, u32 N, u32 droplets, u64 seed) {
    if (N < 4 || droplets == 0) return;
    const DropletParams p;
    // Pincel de erosão: raio proporcional à grade (o mesmo desenho em 128 e 512).
    const i32 radius = std::max(1, static_cast<i32>(N) / 170);
    std::vector<std::pair<i32, f32>> brush;
    {
        f32 total = 0.0f;
        for (i32 y = -radius; y <= radius; ++y)
            for (i32 x = -radius; x <= radius; ++x) {
                const f32 d = std::sqrt(static_cast<f32>(x * x + y * y));
                if (d > static_cast<f32>(radius) + 0.01f) continue;
                const f32 w = 1.0f - d / (static_cast<f32>(radius) + 1.0f);
                brush.emplace_back(y * static_cast<i32>(N) + x, w);
                total += w;
            }
        for (auto& b : brush) b.second /= total;
    }
    const f32 limit = static_cast<f32>(N - 2);
    auto height_grad = [&](f32 x, f32 y, f32& gx, f32& gy) {
        const i32 ix = static_cast<i32>(x), iy = static_cast<i32>(y);
        const f32 u = x - static_cast<f32>(ix), v = y - static_cast<f32>(iy);
        const usize i = static_cast<usize>(iy) * N + static_cast<usize>(ix);
        const f32 nw = h[i], ne = h[i + 1], sw = h[i + N], se = h[i + N + 1];
        gx = (ne - nw) * (1.0f - v) + (se - sw) * v;
        gy = (sw - nw) * (1.0f - u) + (se - ne) * u;
        return nw * (1 - u) * (1 - v) + ne * u * (1 - v) + sw * (1 - u) * v + se * u * v;
    };
    // Alturas em unidades de grade: a capacidade depende da inclinação por célula.
    const f32 scale = static_cast<f32>(N) * 0.25f;
    for (f32& v : h) v *= scale;
    Pcg rng(seed * 2654435761ull + 977ull);
    for (u32 d = 0; d < droplets; ++d) {
        f32 x = 1.0f + rng.unit() * (limit - 1.0f), y = 1.0f + rng.unit() * (limit - 1.0f);
        f32 dirX = 0.0f, dirY = 0.0f, speed = 1.0f, water = 1.0f, sediment = 0.0f;
        for (u32 life = 0; life < p.lifetime; ++life) {
            const i32 ix = static_cast<i32>(x), iy = static_cast<i32>(y);
            const f32 cu = x - static_cast<f32>(ix), cv = y - static_cast<f32>(iy);
            f32 gx = 0, gy = 0;
            const f32 hOld = height_grad(x, y, gx, gy);
            dirX = dirX * p.inertia - gx * (1.0f - p.inertia);
            dirY = dirY * p.inertia - gy * (1.0f - p.inertia);
            const f32 len = std::sqrt(dirX * dirX + dirY * dirY);
            if (len < 1e-6f) break;
            dirX /= len; dirY /= len;
            x += dirX; y += dirY;
            if (!(x >= 1.0f && y >= 1.0f && x < limit && y < limit)) break;
            f32 ngx = 0, ngy = 0;
            const f32 hNew = height_grad(x, y, ngx, ngy);
            const f32 dh = hNew - hOld;
            const f32 cap = std::max(-dh * speed * water * p.capacity, p.minSlope);
            const usize cell = static_cast<usize>(iy) * N + static_cast<usize>(ix);
            if (sediment > cap || dh > 0.0f) {
                const f32 amount = dh > 0.0f ? std::min(dh, sediment) : (sediment - cap) * p.deposit;
                sediment -= amount;
                h[cell] += amount * (1 - cu) * (1 - cv);
                h[cell + 1] += amount * cu * (1 - cv);
                h[cell + N] += amount * (1 - cu) * cv;
                h[cell + N + 1] += amount * cu * cv;
            } else {
                const f32 amount = std::min((cap - sediment) * p.erode, -dh);
                for (const auto& [off, w] : brush) {
                    const i64 k = static_cast<i64>(cell) + off;
                    if (k < 0 || k >= static_cast<i64>(h.size())) continue;
                    const f32 take = std::min(h[static_cast<usize>(k)], amount * w);
                    h[static_cast<usize>(k)] -= take;
                    sediment += take;
                }
            }
            speed = std::sqrt(std::max(0.0f, speed * speed + dh * p.gravity));
            water *= 1.0f - p.evaporate;
        }
    }
    const f32 inv = 1.0f / scale;
    for (f32& v : h) v *= inv;
}

// -----------------------------------------------------------------------------
// Cache do campo sem escultura
// -----------------------------------------------------------------------------
struct HeightCacheEntry {
    std::string key;
    std::shared_ptr<const std::vector<f32>> heights;
};
std::mutex& height_cache_mutex() { static std::mutex m; return m; }
std::vector<HeightCacheEntry>& height_cache() { static std::vector<HeightCacheEntry> c; return c; }

void append_noise_key(std::string& k, const TerrainNoiseSpec& n) {
    char b[160];
    std::snprintf(b, sizeof(b), "%u/%.6g/%u/%.6g/%.6g/%u/%.6g|", static_cast<unsigned>(n.type), static_cast<double>(n.scale),
                  n.octaves, static_cast<double>(n.persistence), static_cast<double>(n.lacunarity), n.seed,
                  static_cast<double>(n.warp));
    k += b;
}

std::string generation_key(const TerrainSpec& s, const std::string& heightmapFile) {
    std::string k;
    append_noise_key(k, s.noise);
    char b[256];
    std::snprintf(b, sizeof(b), "%u|%.6g/%u/%u|%u/%.6g/%.6g/%.6g/%u/%.6g|%.6g/%.6g/%.6g/%.6g/%.6g|", s.resolution,
                  static_cast<double>(s.size), s.blend ? 1u : 0u, static_cast<unsigned>(s.blendMode),
                  static_cast<unsigned>(s.blendMask), static_cast<double>(s.blendWeight), static_cast<double>(s.falloff),
                  static_cast<double>(s.exponent), s.terraces, static_cast<double>(s.terraceStrength),
                  static_cast<double>(s.plateau), static_cast<double>(s.hydraulic), static_cast<double>(s.thermal),
                  static_cast<double>(s.talus), static_cast<double>(s.maxHeight));
    k += b;
    if (s.blend) append_noise_key(k, s.second);
    if (s.blend && s.blendMask == TerrainBlendMask::Painted && !s.mask.empty()) {
        u64 h = 1469598103934665603ull;
        for (u8 v : s.mask) { h ^= v; h *= 1099511628211ull; }
        k += std::to_string(h) + "|";
    }
    if (!heightmapFile.empty()) {
        std::error_code ec;
        const auto p = std::filesystem::u8path(heightmapFile);
        const auto size = std::filesystem::file_size(p, ec);
        const auto stamp = std::filesystem::last_write_time(p, ec);
        std::snprintf(b, sizeof(b), "%.6g|%llu|%lld|", static_cast<double>(s.heightmapMix), static_cast<unsigned long long>(ec ? 0 : size),
                 static_cast<long long>(ec ? 0 : stamp.time_since_epoch().count()));
        k += heightmapFile + "|" + b;
    }
    return k;
}

std::vector<f32> resample(const std::vector<f32>& src, u32 srcSide, u32 N) {
    std::vector<f32> out(static_cast<usize>(N) * N);
    const f32 inv = N > 1 ? 1.0f / static_cast<f32>(N - 1) : 0.0f;
    for (u32 j = 0; j < N; ++j)
        for (u32 i = 0; i < N; ++i)
            out[static_cast<usize>(j) * N + i] = sample_grid(src.data(), srcSide, static_cast<f32>(i) * inv, static_cast<f32>(j) * inv);
    return out;
}

std::vector<f32> generate_base(const TerrainSpec& s, const std::string& heightmapFile) {
    const u32 N = s.resolution;
    std::vector<f32> h;
    std::vector<f32> imported;
    u32 importedSide = 0;
    const bool haveImport = !heightmapFile.empty() && load_terrain_heightmap(heightmapFile, imported, importedSide);
    const bool needNoise = !haveImport || s.heightmapMix < 0.999f;
    if (needNoise) {
        field_noise(s.noise, N, h);
        if (s.blend && s.blendWeight > 0.0f) {
            std::vector<f32> second;
            field_noise(s.second, N, second);
            const f32 inv = N > 1 ? 1.0f / static_cast<f32>(N - 1) : 0.0f;
            for (u32 j = 0; j < N; ++j)
                for (u32 i = 0; i < N; ++i) {
                    const usize k = static_cast<usize>(j) * N + i;
                    const f32 a = h[k], b = second[k];
                    f32 m = 1.0f;
                    if (s.blendMask == TerrainBlendMask::Height) m = smoothstep(0.3f, 0.7f, a);
                    else if (s.blendMask == TerrainBlendMask::Painted) m = sample_mask(s.mask, static_cast<f32>(i) * inv, static_cast<f32>(j) * inv);
                    const f32 w = s.blendWeight * m;
                    switch (s.blendMode) {
                        case TerrainBlendMode::Add: h[k] = a + b * w; break;
                        case TerrainBlendMode::Max: h[k] = lerp(a, std::max(a, b), w); break;
                        default: h[k] = lerp(a, b, w); break;
                    }
                }
            if (s.blendMode == TerrainBlendMode::Add) normalize_field(h);
        }
    } else {
        h.assign(static_cast<usize>(N) * N, 0.0f);
    }
    if (haveImport) {
        const std::vector<f32> im = resample(imported, importedSide, N);
        const f32 mix = needNoise ? s.heightmapMix : 1.0f;
        for (usize k = 0; k < h.size(); ++k) h[k] = lerp(h[k], im[k], mix);
    }
    const f32 inv = N > 1 ? 1.0f / static_cast<f32>(N - 1) : 0.0f;
    // Forma: ilha, expoente, platô e terraços.
    for (u32 j = 0; j < N; ++j)
        for (u32 i = 0; i < N; ++i) {
            f32& v = h[static_cast<usize>(j) * N + i];
            v = clamp01(v);
            if (s.falloff > 0.0f) {
                const f32 dx = static_cast<f32>(i) * inv - 0.5f, dy = static_cast<f32>(j) * inv - 0.5f;
                const f32 r = std::sqrt(dx * dx + dy * dy) * 2.0f;
                v *= lerp(1.0f, 1.0f - smoothstep(0.3f, 0.95f, r), s.falloff);
            }
            if (s.exponent != 1.0f) v = std::pow(std::max(v, 0.0f), s.exponent);
            if (s.plateau < 0.999f) {
                const f32 P = s.plateau;
                const f32 t = smoothstep(P - 0.03f, P + 0.03f, v);
                v = lerp(v, P + (v - P) * 0.08f, t);
            }
            if (s.terraces >= 2 && s.terraceStrength > 0.0f) {
                const f32 n = static_cast<f32>(s.terraces);
                const f32 x = v * n, f = std::floor(x), fr = x - f;
                const f32 sharp = smoothstep(0.0f, 1.0f, std::clamp((fr - 0.5f) * (1.0f + 12.0f * s.terraceStrength) + 0.5f, 0.0f, 1.0f));
                v = lerp(v, (f + sharp) / n, s.terraceStrength);
            }
        }
    // Erosão (contagens fixas pela receita: determinística, com teto de trabalho).
    if (s.thermal > 0.0f) {
        const f32 cell = s.size / static_cast<f32>(std::max(1u, N - 1));
        const f32 talusH = std::tan(s.talus * kPi / 180.0f) * cell / std::max(s.maxHeight, 1e-3f);
        thermal_erosion(h, N, static_cast<u32>(std::lround(s.thermal * 40.0f)), talusH);
    }
    if (s.hydraulic > 0.0f) {
        const u32 droplets = static_cast<u32>(std::lround(s.hydraulic * static_cast<f32>(N) * static_cast<f32>(N) * 0.6f));
        hydraulic_erosion(h, N, droplets, static_cast<u64>(s.noise.seed) + 0x51ED27ull);
    }
    for (f32& v : h) v = clamp01(v);
    return h;
}

std::shared_ptr<const std::vector<f32>> base_heights(const TerrainSpec& s, const TerrainPathResolver& resolve) {
    const std::string file = s.heightmapPath.empty() ? std::string{} : (resolve ? resolve(s.heightmapPath) : s.heightmapPath);
    const std::string key = generation_key(s, file);
    {
        std::lock_guard<std::mutex> lock(height_cache_mutex());
        for (const auto& e : height_cache())
            if (e.key == key) return e.heights;
    }
    auto made = std::make_shared<const std::vector<f32>>(generate_base(s, file));
    std::lock_guard<std::mutex> lock(height_cache_mutex());
    auto& c = height_cache();
    c.insert(c.begin(), HeightCacheEntry{key, made});
    if (c.size() > 3) c.resize(3);
    return made;
}

void add_delta(const TerrainSpec& s, std::vector<f32>& h, u32 N) {
    if (s.delta.size() != static_cast<usize>(kTerrainDeltaSize) * kTerrainDeltaSize) return;
    const f32 inv = N > 1 ? 1.0f / static_cast<f32>(N - 1) : 0.0f;
    for (u32 j = 0; j < N; ++j)
        for (u32 i = 0; i < N; ++i)
            h[static_cast<usize>(j) * N + i] += sample_grid(s.delta.data(), kTerrainDeltaSize, static_cast<f32>(i) * inv, static_cast<f32>(j) * inv);
}

// -----------------------------------------------------------------------------
// Materiais prontos (gerados por código, repetem sem emenda)
// -----------------------------------------------------------------------------
constexpr u32 kMatSide = 256;

/// Material em dois RGBA8: A = cor sRGB + altura; B = normal XY (convenção glTF,
/// +Y para cima na imagem), rugosidade, oclusão.
struct MaterialTexture {
    u32 side = 0;
    std::vector<u8> a, b;
    f32 metallic = 0.0f;
    Vec3 mean{0.5f, 0.5f, 0.5f};   ///< cor média linear (prévia de cima)
};

f32 tile_fbm(f32 x, f32 y, u32 seed, i32 period, u32 octaves, f32 persistence = 0.5f) {
    f32 sum = 0, norm = 0, amp = 1;
    i32 p = period;
    f32 fx = x, fy = y;
    for (u32 o = 0; o < octaves; ++o) {
        sum += perlin(fx, fy, seed + o * 77u, p) * amp;
        norm += amp;
        amp *= persistence;
        fx *= 2; fy *= 2; p *= 2;
    }
    return sum / norm;
}

f32 tile_cells(f32 x, f32 y, u32 seed, i32 period) { return cellular(x, y, seed, period); }

std::shared_ptr<const MaterialTexture> make_builtin(TerrainMaterialKind kind) {
    auto m = std::make_shared<MaterialTexture>();
    constexpr u32 S = kMatSide;
    m->side = S;
    m->a.resize(static_cast<usize>(S) * S * 4);
    m->b.resize(static_cast<usize>(S) * S * 4);
    std::vector<f32> height(static_cast<usize>(S) * S), rough(height.size()), ao(height.size());
    std::vector<Vec3> color(height.size());
    const u32 seed = 0xA0E1u + static_cast<u32>(kind) * 131u;
    for (u32 y = 0; y < S; ++y)
        for (u32 x = 0; x < S; ++x) {
            const f32 u = static_cast<f32>(x) / S, v = static_cast<f32>(y) / S;
            const usize k = static_cast<usize>(y) * S + x;
            f32 hgt = 0.5f, r = 0.8f, o = 1.0f;
            Vec3 c{0.5f, 0.5f, 0.5f};
            switch (kind) {
                case TerrainMaterialKind::Grass: {
                    const f32 big = tile_fbm(u * 4, v * 4, seed, 4, 4);
                    const f32 blades = tile_fbm(u * 32, v * 64, seed + 9, 32, 2, 0.6f);
                    const f32 t = clamp01(0.5f + big * 0.6f);
                    c = Vec3::lerp(Vec3{0.18f, 0.32f, 0.08f}, Vec3{0.36f, 0.46f, 0.14f}, t);
                    c = c * (0.82f + 0.3f * (blades * 0.5f + 0.5f));
                    hgt = 0.5f + blades * 0.35f + big * 0.15f;
                    r = 0.88f; o = 0.85f + 0.15f * (blades * 0.5f + 0.5f);
                    break;
                }
                case TerrainMaterialKind::Rock: {
                    const f32 base = tile_fbm(u * 4, v * 4, seed, 4, 6, 0.55f);
                    const f32 cracks = tile_cells(u * 8, v * 8, seed + 5, 8);
                    const f32 strata = std::sin((v * 24.0f + base * 3.0f) * kPi) * 0.5f + 0.5f;
                    const f32 t = clamp01(0.5f + base * 0.7f);
                    c = Vec3::lerp(Vec3{0.30f, 0.28f, 0.26f}, Vec3{0.52f, 0.49f, 0.45f}, t) * (0.85f + 0.15f * strata);
                    hgt = 0.45f + base * 0.4f + std::min(cracks, 0.35f) * 0.6f;
                    if (cracks < 0.08f) { c = c * 0.55f; hgt -= 0.2f; }
                    r = 0.72f + 0.12f * t; o = 0.7f + 0.3f * smoothstep(0.0f, 0.3f, cracks);
                    break;
                }
                case TerrainMaterialKind::Snow: {
                    const f32 base = tile_fbm(u * 4, v * 4, seed, 4, 5, 0.5f);
                    const f32 sparkle = static_cast<f32>(hash3(static_cast<i32>(x), static_cast<i32>(y), seed) & 255u) / 255.0f;
                    c = Vec3::lerp(Vec3{0.78f, 0.82f, 0.90f}, Vec3{0.95f, 0.96f, 0.98f}, clamp01(0.6f + base * 0.6f));
                    hgt = 0.5f + base * 0.25f;
                    r = 0.45f - 0.2f * (sparkle > 0.97f ? 1.0f : 0.0f); o = 0.95f;
                    break;
                }
                case TerrainMaterialKind::Sand: {
                    const f32 warp = tile_fbm(u * 2, v * 2, seed, 2, 3);
                    const f32 ripple = std::sin((v * 20.0f + warp * 2.5f) * 2.0f * kPi) * 0.5f + 0.5f;
                    const f32 grain = static_cast<f32>(hash3(static_cast<i32>(x), static_cast<i32>(y), seed) & 255u) / 255.0f;
                    c = Vec3{0.76f, 0.63f, 0.42f} * (0.9f + 0.1f * ripple) * (0.94f + 0.08f * grain);
                    hgt = 0.35f + ripple * 0.4f + grain * 0.05f;
                    r = 0.9f; o = 0.9f + 0.1f * ripple;
                    break;
                }
                case TerrainMaterialKind::Dirt: {
                    const f32 base = tile_fbm(u * 4, v * 4, seed, 4, 5, 0.55f);
                    const f32 pebbles = tile_cells(u * 16, v * 16, seed + 3, 16);
                    c = Vec3::lerp(Vec3{0.24f, 0.17f, 0.11f}, Vec3{0.42f, 0.31f, 0.20f}, clamp01(0.5f + base * 0.7f));
                    if (pebbles < 0.22f) c = Vec3::lerp(c, Vec3{0.45f, 0.42f, 0.38f}, 0.5f);
                    hgt = 0.4f + base * 0.3f + (pebbles < 0.22f ? (0.22f - pebbles) * 1.5f : 0.0f);
                    r = 0.95f; o = 0.8f + 0.2f * smoothstep(0.0f, 0.25f, pebbles);
                    break;
                }
                case TerrainMaterialKind::Gravel:
                default: {
                    const f32 stones = tile_cells(u * 12, v * 12, seed, 12);
                    const u32 cellId = hash3(static_cast<i32>(u * 12 + 0.5f), static_cast<i32>(v * 12 + 0.5f), seed);
                    const f32 tone = static_cast<f32>(cellId & 255u) / 255.0f;
                    c = Vec3::lerp(Vec3{0.33f, 0.32f, 0.30f}, Vec3{0.58f, 0.56f, 0.52f}, tone);
                    hgt = 1.0f - stones;
                    if (stones > 0.42f) { c = c * 0.5f; }
                    r = 0.78f; o = 0.6f + 0.4f * (1.0f - smoothstep(0.3f, 0.5f, stones));
                    break;
                }
            }
            color[k] = c;
            height[k] = clamp01(hgt);
            rough[k] = clamp01(r);
            ao[k] = clamp01(o);
        }
    Vec3 mean{};
    for (u32 y = 0; y < S; ++y)
        for (u32 x = 0; x < S; ++x) {
            const usize k = static_cast<usize>(y) * S + x;
            const f32 l = height[static_cast<usize>(y) * S + (x + S - 1) % S], r = height[static_cast<usize>(y) * S + (x + 1) % S];
            const f32 up = height[static_cast<usize>((y + S - 1) % S) * S + x], dn = height[static_cast<usize>((y + 1) % S) * S + x];
            // Normal da altura (força 3): +X = direita, +Y = para cima na imagem (glTF).
            const f32 nx = -(r - l) * 3.0f, ny = (dn - up) * 3.0f;
            const f32 inv = 1.0f / std::sqrt(nx * nx + ny * ny + 1.0f);
            u8* pa = &m->a[k * 4];
            u8* pb = &m->b[k * 4];
            const Vec3 c = color[k];
            mean += Vec3{srgb_to_linear(c.x), srgb_to_linear(c.y), srgb_to_linear(c.z)};
            pa[0] = static_cast<u8>(clamp01(c.x) * 255.0f + 0.5f);
            pa[1] = static_cast<u8>(clamp01(c.y) * 255.0f + 0.5f);
            pa[2] = static_cast<u8>(clamp01(c.z) * 255.0f + 0.5f);
            pa[3] = static_cast<u8>(height[k] * 255.0f + 0.5f);
            pb[0] = static_cast<u8>(clamp01(nx * inv * 0.5f + 0.5f) * 255.0f + 0.5f);
            pb[1] = static_cast<u8>(clamp01(ny * inv * 0.5f + 0.5f) * 255.0f + 0.5f);
            pb[2] = static_cast<u8>(rough[k] * 255.0f + 0.5f);
            pb[3] = static_cast<u8>(ao[k] * 255.0f + 0.5f);
        }
    m->mean = mean / static_cast<f32>(S * S);
    return m;
}

std::shared_ptr<const MaterialTexture> builtin_material(TerrainMaterialKind kind) {
    static std::mutex mutex;
    static std::array<std::shared_ptr<const MaterialTexture>, kTerrainMaterialKindCount> cache;
    const u32 i = std::min(static_cast<u32>(kind), kTerrainMaterialKindCount - 1);
    std::lock_guard<std::mutex> lock(mutex);
    if (!cache[i]) cache[i] = make_builtin(static_cast<TerrainMaterialKind>(i));
    return cache[i];
}

/// Mapas do usuário (cor base obrigatória) no formato empacotado, no tamanho da cor base.
std::shared_ptr<const MaterialTexture> user_material(const TerrainMaterialSlot& slot, const TerrainPathResolver& resolve,
                                                     u32 maxSide, u64 budget, std::vector<std::string>& missing) {
    if (slot.maps[0].empty()) return nullptr;
    std::array<Image, kShapePbrMapsPerSet> maps;
    std::array<bool, kShapePbrMapsPerSet> loaded{};
    for (u32 i = 0; i < kShapePbrMapsPerSet; ++i) {
        if (slot.maps[i].empty()) continue;
        loaded[i] = load_shape3d_image(resolve ? resolve(slot.maps[i]) : slot.maps[i], maxSide, maps[i], budget);
        if (!loaded[i]) {
            const std::string& p = slot.maps[i];
            const usize cut = p.find_last_of("/\\:");
            missing.push_back(cut == std::string::npos ? p : p.substr(cut + 1));
        }
    }
    if (!loaded[0]) return nullptr;
    auto m = std::make_shared<MaterialTexture>();
    const u32 W = maps[0].width, H = maps[0].height;
    // Não quadrada: o lado menor (a repetição é a mesma nos dois eixos).
    const u32 S = std::max(1u, std::min(W, H));
    m->side = S;
    m->a.resize(static_cast<usize>(S) * S * 4);
    m->b.resize(static_cast<usize>(S) * S * 4);
    auto fetch = [&](u32 map, u32 x, u32 y, u32 c) -> f32 {
        const Image& im = maps[map];
        const auto& px = im.pixels();
        if (!loaded[map] || !im.width || !im.height || px.size() < static_cast<usize>(im.width) * im.height * 4) return -1.0f;
        const u32 ix = std::min(im.width - 1, x * im.width / S), iy = std::min(im.height - 1, y * im.height / S);
        return px[(static_cast<usize>(iy) * im.width + ix) * 4 + c] * (1.0f / 255.0f);
    };
    Vec3 mean{};
    for (u32 y = 0; y < S; ++y)
        for (u32 x = 0; x < S; ++x) {
            const usize k = static_cast<usize>(y) * S + x;
            u8* pa = &m->a[k * 4];
            u8* pb = &m->b[k * 4];
            for (u32 c = 0; c < 3; ++c) pa[c] = static_cast<u8>(fetch(0, x, y, c) * 255.0f + 0.5f);
            mean += Vec3{srgb_to_linear(pa[0] / 255.0f), srgb_to_linear(pa[1] / 255.0f), srgb_to_linear(pa[2] / 255.0f)};
            const f32 h = fetch(5, x, y, 0);
            pa[3] = static_cast<u8>((h < 0 ? 0.5f : h) * 255.0f + 0.5f);
            const f32 nx = fetch(1, x, y, 0), ny = fetch(1, x, y, 1);
            pb[0] = static_cast<u8>((nx < 0 ? 0.5f : nx) * 255.0f + 0.5f);
            pb[1] = static_cast<u8>((ny < 0 ? 0.5f : ny) * 255.0f + 0.5f);
            const f32 r = fetch(2, x, y, 1) >= 0 ? fetch(2, x, y, 1) : fetch(2, x, y, 0);
            pb[2] = static_cast<u8>((r < 0 ? 0.8f : r) * 255.0f + 0.5f);
            const f32 o = fetch(4, x, y, 0);
            pb[3] = static_cast<u8>((o < 0 ? 1.0f : o) * 255.0f + 0.5f);
        }
    if (loaded[3]) {
        f32 metal = 0;
        const auto& px = maps[3].pixels();
        const usize n = static_cast<usize>(maps[3].width) * maps[3].height;
        for (usize i = 0; i < n && i * 4 < px.size(); ++i) metal += px[i * 4] * (1.0f / 255.0f);
        m->metallic = n ? metal / static_cast<f32>(n) : 0.0f;
    }
    m->mean = mean / static_cast<f32>(S * S);
    return m;
}

struct MatSample {
    Vec3 color;      ///< linear
    f32 nx, ny;      ///< tangente (glTF), z implícito
    f32 rough, ao;
    f32 height = 0.5f;   ///< 1.2.0: canal de altura (deslocamento e mistura do anti-repetição)
};

const std::array<f32, 256>& srgb_lut() {
    static const std::array<f32, 256> t = [] {
        std::array<f32, 256> out{};
        for (u32 i = 0; i < 256; ++i) out[i] = srgb_to_linear(static_cast<f32>(i) / 255.0f);
        return out;
    }();
    return t;
}

MatSample sample_material(const MaterialTexture& m, f32 s, f32 t) noexcept {
    const u32 S = m.side;
    const f32 fx = (s - std::floor(s)) * static_cast<f32>(S) - 0.5f, fy = (t - std::floor(t)) * static_cast<f32>(S) - 0.5f;
    const i32 x0 = static_cast<i32>(std::floor(fx)), y0 = static_cast<i32>(std::floor(fy));
    const f32 tx = fx - static_cast<f32>(x0), ty = fy - static_cast<f32>(y0);
    auto wrap = [S](i32 v) { return static_cast<u32>((v % static_cast<i32>(S) + static_cast<i32>(S)) % static_cast<i32>(S)); };
    const u32 xa = wrap(x0), xb = wrap(x0 + 1), ya = wrap(y0), yb = wrap(y0 + 1);
    const usize i00 = (static_cast<usize>(ya) * S + xa) * 4, i10 = (static_cast<usize>(ya) * S + xb) * 4;
    const usize i01 = (static_cast<usize>(yb) * S + xa) * 4, i11 = (static_cast<usize>(yb) * S + xb) * 4;
    const f32 w00 = (1 - tx) * (1 - ty), w10 = tx * (1 - ty), w01 = (1 - tx) * ty, w11 = tx * ty;
    const auto& lut = srgb_lut();
    auto ca = [&](u32 c) { return lut[m.a[i00 + c]] * w00 + lut[m.a[i10 + c]] * w10 + lut[m.a[i01 + c]] * w01 + lut[m.a[i11 + c]] * w11; };
    auto cb = [&](u32 c) { return (m.b[i00 + c] * w00 + m.b[i10 + c] * w10 + m.b[i01 + c] * w01 + m.b[i11 + c] * w11) * (1.0f / 255.0f); };
    MatSample r;
    r.color = Vec3{ca(0), ca(1), ca(2)};
    r.nx = cb(0) * 2.0f - 1.0f;
    r.ny = cb(1) * 2.0f - 1.0f;
    r.rough = cb(2);
    r.ao = cb(3);
    r.height = (m.a[i00 + 3] * w00 + m.a[i10 + 3] * w10 + m.a[i01 + 3] * w01 + m.a[i11 + 3] * w11) * (1.0f / 255.0f);
    return r;
}

/// 1.2.0 (F3) ANTI-REPETIÇÃO: em vez de uma amostra na mesma posição de cada
/// repetição, um ruído lento escolhe entre deslocamentos por "célula" e mistura
/// as duas vizinhas pela altura (a costura some no relevo do material), e uma
/// segunda escala bem maior modula o tom (macro-variação). Referência de
/// comportamento: a técnica de "texture repetition" descrita por Inigo Quilez
/// (índice de deslocamento por ruído + mistura por diferença), código próprio.
MatSample sample_varied(const MaterialTexture& m, f32 s, f32 t, f32 amount) noexcept {
    const MatSample base = sample_material(m, s, t);
    if (!(amount > 0.0f)) return base;
    // Índice lento (≈ 4 repetições por variação) → dois deslocamentos vizinhos.
    const f32 k = std::clamp(perlin(s * 0.27f, t * 0.27f, 0x7A11u) * 0.5f + 0.5f, 0.0f, 1.0f) * 8.0f;
    const f32 fi = std::floor(k), f = k - fi;
    const i32 ia = static_cast<i32>(fi);
    auto offset = [](i32 i, u32 salt) {
        const u32 h = hash3(i, static_cast<i32>(salt), 0x0FF5E7u);
        return Vec2{static_cast<f32>(h & 0xFFFFu) * (1.0f / 65536.0f), static_cast<f32>(h >> 16) * (1.0f / 65536.0f)};
    };
    const Vec2 oa = offset(ia, 1u), ob = offset(ia + 1, 1u);
    const MatSample a = sample_material(m, s + oa.x, t + oa.y);
    const MatSample b = sample_material(m, s + ob.x, t + ob.y);
    // Mistura pela diferença de altura: a transição segue as pedras/folhas.
    const f32 blend = smoothstep(0.2f, 0.8f, f - 0.6f * (a.height - b.height));
    MatSample v;
    v.color = Vec3::lerp(a.color, b.color, blend);
    v.nx = lerp(a.nx, b.nx, blend);
    v.ny = lerp(a.ny, b.ny, blend);
    v.rough = lerp(a.rough, b.rough, blend);
    v.ao = lerp(a.ao, b.ao, blend);
    v.height = lerp(a.height, b.height, blend);
    // Segunda escala (0,19×) só no tom: manchas grandes que não repetem com o ladrilho.
    const MatSample macro = sample_material(m, s * 0.19f + 0.37f, t * 0.19f + 0.71f);
    const f32 lumM = macro.color.x * 0.2126f + macro.color.y * 0.7152f + macro.color.z * 0.0722f;
    const f32 lumB = std::max(1e-3f, m.mean.x * 0.2126f + m.mean.y * 0.7152f + m.mean.z * 0.0722f);
    const f32 tone = lerp(1.0f, std::clamp(lumM / lumB, 0.6f, 1.45f), 0.45f);
    v.color = v.color * tone;
    MatSample out;
    out.color = Vec3::lerp(base.color, v.color, amount);
    out.nx = lerp(base.nx, v.nx, amount);
    out.ny = lerp(base.ny, v.ny, amount);
    out.rough = lerp(base.rough, v.rough, amount);
    out.ao = lerp(base.ao, v.ao, amount);
    out.height = lerp(base.height, v.height, amount);
    return out;
}

/// Um material no ponto do mundo com projeção de cima ou triplanar. A normal de
/// detalhe sai como perturbação no MUNDO (somada à normal do relevo depois).
struct LayerSample {
    Vec3 color{};
    Vec3 perturb{};
    f32 rough = 0.8f, ao = 1.0f;
};

LayerSample sample_layer(const MaterialTexture& m, Vec3 p, Vec3 n, f32 tile, bool triplanar, Vec3 tint,
                         f32 antiTiling = 0.0f) noexcept {
    LayerSample out;
    f32 wx = 0, wy = 1, wz = 0;
    if (triplanar) {
        wx = std::pow(std::fabs(n.x), 4.0f); wy = std::pow(std::fabs(n.y), 4.0f); wz = std::pow(std::fabs(n.z), 4.0f);
        const f32 sum = wx + wy + wz;
        wx /= sum; wy /= sum; wz /= sum;
        wx = wx < 0.02f ? 0.0f : wx;
        wy = wy < 0.02f ? 0.0f : wy;
        wz = wz < 0.02f ? 0.0f : wz;
        const f32 s2 = wx + wy + wz;
        wx /= s2; wy /= s2; wz /= s2;
    }
    auto add = [&](const MatSample& s, f32 w, Vec3 axisRight, Vec3 axisUp) {
        out.color += s.color * w;
        out.perturb += (axisRight * s.nx + axisUp * s.ny) * w;
        out.rough += (s.rough - 0.8f) * w;
        out.ao += (s.ao - 1.0f) * w;
    };
    // Cima: coluna = X, linha = Z (para cima na imagem = −Z).
    if (antiTiling > 0.0f) {
        // 1.2.0 (F3): mesmo caminho, amostras variadas (o desligado fica byte a byte igual).
        if (wy > 0) add(sample_varied(m, p.x * tile, p.z * tile, antiTiling), wy, Vec3{1, 0, 0}, Vec3{0, 0, -1});
        if (wz > 0) add(sample_varied(m, p.x * tile, -p.y * tile, antiTiling), wz, Vec3{1, 0, 0}, Vec3{0, 1, 0});
        if (wx > 0) add(sample_varied(m, p.z * tile, -p.y * tile, antiTiling), wx, Vec3{0, 0, 1}, Vec3{0, 1, 0});
        // Ruído lento de tom no mundo (quebra o "xadrez" que sobra de longe).
        const f32 nz = perlin(p.x * tile * 0.071f, p.z * tile * 0.071f, 0x70E5u);
        out.color = out.color * (1.0f + 0.16f * antiTiling * nz);
    } else {
        if (wy > 0) add(sample_material(m, p.x * tile, p.z * tile), wy, Vec3{1, 0, 0}, Vec3{0, 0, -1});
        if (wz > 0) add(sample_material(m, p.x * tile, -p.y * tile), wz, Vec3{1, 0, 0}, Vec3{0, 1, 0});
        if (wx > 0) add(sample_material(m, p.z * tile, -p.y * tile), wx, Vec3{0, 0, 1}, Vec3{0, 1, 0});
    }
    out.color = Vec3{out.color.x * tint.x, out.color.y * tint.y, out.color.z * tint.z};
    return out;
}

struct SlotSource {
    std::shared_ptr<const MaterialTexture> tex;
    Vec3 tint{1, 1, 1};   ///< linear
};

// -----------------------------------------------------------------------------
// Pesos dos materiais (assado e prévia usam a mesma regra)
// -----------------------------------------------------------------------------
struct SlotWeights { f32 shore = 0, rock = 0, snow = 0; };

SlotWeights slot_weights(const TerrainSpec& s, f32 h, f32 slopeDeg, f32 curv, f32 jitter) noexcept {
    SlotWeights w;
    const f32 width = lerp(0.18f, 0.01f, s.sharpness);
    const f32 slopeWidth = lerp(16.0f, 1.0f, s.sharpness);
    const f32 effSlope = slopeDeg + jitter * 25.0f * (1.0f - 0.6f * s.sharpness) + s.curvature * curv * 14.0f;
    w.rock = smoothstep(s.rockSlope - slopeWidth, s.rockSlope + slopeWidth, effSlope);
    if (s.water) {
        const f32 top = s.seaLevel + s.shoreHeight;
        w.shore = (1.0f - smoothstep(top - width * 0.5f, top + width * 0.5f, h + jitter * 0.04f)) * (1.0f - w.rock);
    }
    if (s.snowLine <= 1.0f) {
        w.snow = smoothstep(s.snowLine - width, s.snowLine + width, h + jitter * 0.08f);
        w.snow *= 1.0f - 0.75f * smoothstep(s.rockSlope + 4.0f, s.rockSlope + 22.0f, effSlope);
    }
    return w;
}

// -----------------------------------------------------------------------------
// Codificação compacta das grades (delta e máscara)
// -----------------------------------------------------------------------------
constexpr f32 kDeltaQuant = 8192.0f;
constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

void put_varint(std::vector<u8>& o, u32 v) {
    while (v >= 0x80) { o.push_back(static_cast<u8>(v | 0x80)); v >>= 7; }
    o.push_back(static_cast<u8>(v));
}
bool get_varint(const std::vector<u8>& in, usize& at, u32& v) {
    v = 0;
    for (u32 shift = 0; shift < 35; shift += 7) {
        if (at >= in.size()) return false;
        const u8 b = in[at++];
        v |= static_cast<u32>(b & 0x7F) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

/// Zeros em corridas, o resto em zigzag/varint.
std::vector<u8> pack_values(const std::vector<i32>& values) {
    std::vector<u8> o;
    usize i = 0;
    while (i < values.size()) {
        u32 zeros = 0;
        while (i < values.size() && values[i] == 0) { ++zeros; ++i; }
        usize lit = i;
        while (lit < values.size() && !(values[lit] == 0 && (lit + 1 >= values.size() || values[lit + 1] == 0))) ++lit;
        put_varint(o, zeros);
        put_varint(o, static_cast<u32>(lit - i));
        for (; i < lit; ++i) put_varint(o, static_cast<u32>((values[i] << 1) ^ (values[i] >> 31)));
    }
    return o;
}

bool unpack_values(const std::vector<u8>& in, usize count, std::vector<i32>& out) {
    out.assign(count, 0);
    usize at = 0, i = 0;
    while (at < in.size()) {
        u32 zeros = 0, lit = 0;
        if (!get_varint(in, at, zeros) || !get_varint(in, at, lit)) return false;
        if (zeros > count - i) return false;
        i += zeros;
        if (lit > count - i) return false;
        for (u32 k = 0; k < lit; ++k) {
            u32 z = 0;
            if (!get_varint(in, at, z)) return false;
            out[i++] = static_cast<i32>(z >> 1) ^ -static_cast<i32>(z & 1);
        }
    }
    return true;
}

std::string b64(const std::vector<u8>& d) {
    std::string o;
    o.reserve((d.size() + 2) / 3 * 4);
    for (usize i = 0; i < d.size(); i += 3) {
        const u32 v = static_cast<u32>(d[i]) << 16 | (i + 1 < d.size() ? static_cast<u32>(d[i + 1]) << 8 : 0u) |
                      (i + 2 < d.size() ? d[i + 2] : 0u);
        o += kB64[(v >> 18) & 63];
        o += kB64[(v >> 12) & 63];
        if (i + 1 < d.size()) o += kB64[(v >> 6) & 63];
        if (i + 2 < d.size()) o += kB64[v & 63];
    }
    return o;
}

bool unb64(const std::string& s, std::vector<u8>& out) {
    auto val = [](char c) -> i32 {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '-') return 62;
        if (c == '_') return 63;
        return -1;
    };
    out.clear();
    u32 acc = 0, bits = 0;
    for (char c : s) {
        const i32 v = val(c);
        if (v < 0) return false;
        acc = (acc << 6) | static_cast<u32>(v);
        bits += 6;
        if (bits >= 8) { bits -= 8; out.push_back(static_cast<u8>((acc >> bits) & 0xFF)); }
    }
    return true;
}

f32 quantize_delta(f32 v) noexcept {
    return std::round(std::clamp(finite_or(v, 0.0f), -2.0f, 2.0f) * kDeltaQuant) / kDeltaQuant;
}

std::string hex_path(const std::string& path) {
    static constexpr char hex[] = "0123456789abcdef";
    std::string o;
    o.reserve(path.size() * 2);
    for (unsigned char ch : path) { o += hex[ch >> 4]; o += hex[ch & 15]; }
    return o;
}

bool unhex_path(const std::string& v, std::string& out) {
    if (v.size() % 2) return false;
    auto digit = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        return -1;
    };
    out.clear();
    for (usize k = 0; k < v.size(); k += 2) {
        const int hi = digit(v[k]), lo = digit(v[k + 1]);
        if (hi < 0 || lo < 0) return false;
        out += static_cast<char>(hi * 16 + lo);
    }
    return true;
}

std::vector<f32> split_floats(const std::string& v) {
    std::vector<f32> out;
    const char* p = v.c_str();
    while (*p) {
        char* end = nullptr;
        const f32 x = std::strtof(p, &end);
        if (end == p) break;
        out.push_back(x);
        p = end;
        if (*p == '/') ++p;
        else break;
    }
    return out;
}

void read_noise(const std::vector<f32>& f, usize at, TerrainNoiseSpec& n) {
    if (f.size() < at + 7) return;
    n.type = static_cast<TerrainNoise>(static_cast<u32>(std::max(0.0f, f[at])));
    n.scale = f[at + 1];
    n.octaves = static_cast<u32>(std::max(0.0f, f[at + 2]));
    n.persistence = f[at + 3];
    n.lacunarity = f[at + 4];
    n.seed = static_cast<u32>(std::max(0.0, static_cast<f64>(f[at + 5])));
    n.warp = f[at + 6];
}

std::string noise_text(const TerrainNoiseSpec& n) {
    char b[160];
    std::snprintf(b, sizeof(b), "%u/%.6g/%u/%.6g/%.6g/%u/%.6g", static_cast<unsigned>(n.type), static_cast<double>(n.scale),
                  n.octaves, static_cast<double>(n.persistence), static_cast<double>(n.lacunarity), n.seed,
                  static_cast<double>(n.warp));
    return b;
}

void sanitize_noise(TerrainNoiseSpec& n) noexcept {
    if (static_cast<u32>(n.type) >= static_cast<u32>(TerrainNoise::Count)) n.type = TerrainNoise::Perlin;
    n.scale = std::clamp(finite_or(n.scale, 3.0f), 0.25f, 32.0f);
    n.octaves = std::clamp(n.octaves, 1u, 10u);
    n.persistence = std::clamp(finite_or(n.persistence, 0.5f), 0.05f, 0.95f);
    n.lacunarity = std::clamp(finite_or(n.lacunarity, 2.0f), 1.5f, 3.5f);
    n.seed = std::min(n.seed, 9999999u);
    n.warp = std::clamp(finite_or(n.warp, 0.0f), 0.0f, 1.0f);
}

} // namespace

// =============================================================================
// Receita
// =============================================================================
TerrainSpec::TerrainSpec() {
    slots[0].kind = TerrainMaterialKind::Grass;
    slots[1].kind = TerrainMaterialKind::Rock;
    slots[2].kind = TerrainMaterialKind::Snow;
    slots[3].kind = TerrainMaterialKind::Sand;
}

const char* terrain_preset_key(TerrainPreset preset) noexcept {
    switch (preset) {
        case TerrainPreset::Mountains: return "mountains";
        case TerrainPreset::Hills:     return "hills";
        case TerrainPreset::Dunes:     return "dunes";
        case TerrainPreset::Canyon:    return "canyon";
        case TerrainPreset::Islands:   return "islands";
        case TerrainPreset::Plains:    return "plains";
        default: return nullptr;
    }
}

const char* terrain_material_key(TerrainMaterialKind kind) noexcept {
    switch (kind) {
        case TerrainMaterialKind::Grass:  return "grass";
        case TerrainMaterialKind::Rock:   return "rock";
        case TerrainMaterialKind::Snow:   return "snow";
        case TerrainMaterialKind::Sand:   return "sand";
        case TerrainMaterialKind::Dirt:   return "dirt";
        case TerrainMaterialKind::Gravel: return "gravel";
        default: return nullptr;
    }
}

void apply_terrain_preset(TerrainSpec& s, TerrainPreset preset) {
    const TerrainSpec d;   // padrões para os campos que o preset não fixa
    s.preset = preset;
    s.noise = d.noise;
    s.blend = false;
    s.falloff = 0.0f; s.exponent = 1.0f; s.plateau = 1.0f; s.terraces = 0; s.terraceStrength = d.terraceStrength;
    s.hydraulic = 0.0f; s.thermal = 0.0f; s.talus = 35.0f;
    s.water = false; s.seaLevel = d.seaLevel; s.waterColor = d.waterColor; s.waterOpacity = d.waterOpacity;
    s.snowLine = 1.2f; s.rockSlope = 34.0f; s.shoreHeight = 0.04f; s.curvature = 0.4f; s.sharpness = 0.5f;
    for (u32 i = 0; i < kTerrainSlots; ++i) { s.slots[i].kind = d.slots[i].kind; s.slots[i].tint = Vec3{1, 1, 1}; }
    auto& n = s.noise;
    switch (preset) {
        case TerrainPreset::Mountains:
            n = {TerrainNoise::Ridged, 2.2f, 7, 0.5f, 2.0f, 7, 0.15f};
            s.maxHeight = 3.2f; s.exponent = 1.4f; s.hydraulic = 0.45f; s.thermal = 0.25f; s.talus = 38.0f;
            s.snowLine = 0.68f; s.rockSlope = 30.0f;
            break;
        case TerrainPreset::Hills:
            n = {TerrainNoise::Perlin, 2.5f, 5, 0.45f, 2.0f, 11, 0.1f};
            s.maxHeight = 1.3f; s.exponent = 1.1f; s.hydraulic = 0.25f; s.thermal = 0.15f; s.rockSlope = 38.0f;
            break;
        case TerrainPreset::Dunes:
            n = {TerrainNoise::Ridged, 5.0f, 3, 0.3f, 2.2f, 3, 0.55f};
            s.maxHeight = 0.9f; s.thermal = 0.35f; s.talus = 32.0f; s.rockSlope = 48.0f; s.sharpness = 0.3f;
            s.slots[0].kind = TerrainMaterialKind::Sand;
            s.slots[1].kind = TerrainMaterialKind::Sand; s.slots[1].tint = Vec3{0.86f, 0.76f, 0.62f};
            s.slots[3].kind = TerrainMaterialKind::Sand;
            break;
        case TerrainPreset::Canyon:
            n = {TerrainNoise::Perlin, 1.8f, 6, 0.5f, 2.0f, 21, 0.3f};
            s.maxHeight = 2.4f; s.exponent = 0.8f; s.plateau = 0.62f; s.terraces = 7; s.terraceStrength = 0.75f;
            s.hydraulic = 0.3f; s.thermal = 0.1f; s.rockSlope = 25.0f;
            s.slots[0].kind = TerrainMaterialKind::Dirt; s.slots[0].tint = Vec3{0.95f, 0.62f, 0.45f};
            s.slots[1].kind = TerrainMaterialKind::Rock; s.slots[1].tint = Vec3{0.9f, 0.55f, 0.38f};
            break;
        case TerrainPreset::Islands:
            n = {TerrainNoise::Perlin, 2.8f, 6, 0.5f, 2.0f, 5, 0.2f};
            s.maxHeight = 1.8f; s.falloff = 0.85f; s.exponent = 1.3f; s.hydraulic = 0.3f; s.thermal = 0.15f;
            s.water = true; s.seaLevel = 0.32f; s.shoreHeight = 0.05f;
            break;
        case TerrainPreset::Plains:
            n = {TerrainNoise::Perlin, 1.6f, 4, 0.4f, 2.0f, 9, 0.0f};
            s.maxHeight = 0.45f; s.hydraulic = 0.1f; s.rockSlope = 40.0f;
            s.slots[1].kind = TerrainMaterialKind::Dirt;
            break;
        default: break;
    }
}

TerrainSpec default_terrain(TerrainPreset preset) {
    TerrainSpec s;
    apply_terrain_preset(s, preset);
    return s;
}

void sanitize_terrain(TerrainSpec& s, u32 maxResolution) noexcept {
    if (static_cast<u32>(s.preset) >= kTerrainPresetCount) s.preset = TerrainPreset::Mountains;
    sanitize_noise(s.noise);
    sanitize_noise(s.second);
    s.blendWeight = clamp01(finite_or(s.blendWeight, 0.5f));
    if (static_cast<u32>(s.blendMask) >= static_cast<u32>(TerrainBlendMask::Count)) s.blendMask = TerrainBlendMask::Uniform;
    if (static_cast<u32>(s.blendMode) >= static_cast<u32>(TerrainBlendMode::Count)) s.blendMode = TerrainBlendMode::Mix;
    s.size = std::clamp(finite_or(s.size, 10.0f), 1.0f, 100.0f);
    const u32 cap = std::clamp(maxResolution, kTerrainMinResolution, kTerrainMaxResolution);
    s.resolution = std::clamp(s.resolution, kTerrainMinResolution, cap);
    s.maxHeight = std::clamp(finite_or(s.maxHeight, 2.5f), 0.05f, 50.0f);
    s.falloff = clamp01(finite_or(s.falloff, 0.0f));
    s.exponent = std::clamp(finite_or(s.exponent, 1.0f), 0.3f, 4.0f);
    s.plateau = clamp01(finite_or(s.plateau, 1.0f));
    s.terraces = s.terraces < 2 ? 0 : std::min(s.terraces, 32u);
    s.terraceStrength = clamp01(finite_or(s.terraceStrength, 0.7f));
    s.hydraulic = clamp01(finite_or(s.hydraulic, 0.0f));
    s.thermal = clamp01(finite_or(s.thermal, 0.0f));
    s.talus = std::clamp(finite_or(s.talus, 35.0f), 10.0f, 70.0f);
    s.seaLevel = clamp01(finite_or(s.seaLevel, 0.3f));
    s.waterColor = Vec3{clamp01(s.waterColor.x), clamp01(s.waterColor.y), clamp01(s.waterColor.z)};
    s.waterOpacity = std::clamp(finite_or(s.waterOpacity, 0.75f), 0.05f, 1.0f);
    for (auto& slot : s.slots) {
        if (static_cast<u32>(slot.kind) >= kTerrainMaterialKindCount) slot.kind = TerrainMaterialKind::Grass;
        slot.tint = Vec3{clamp01(slot.tint.x), clamp01(slot.tint.y), clamp01(slot.tint.z)};
    }
    s.snowLine = std::clamp(finite_or(s.snowLine, 0.72f), 0.0f, 1.2f);
    s.rockSlope = std::clamp(finite_or(s.rockSlope, 32.0f), 5.0f, 85.0f);
    s.shoreHeight = std::clamp(finite_or(s.shoreHeight, 0.04f), 0.0f, 0.3f);
    s.curvature = std::clamp(finite_or(s.curvature, 0.4f), -1.0f, 1.0f);
    s.sharpness = clamp01(finite_or(s.sharpness, 0.5f));
    s.tiling = std::clamp(finite_or(s.tiling, 16.0f), 1.0f, 128.0f);
    s.textureSize = s.textureSize >= 2048 ? 2048u : s.textureSize >= 1024 ? 1024u : 512u;
    s.heightmapMix = clamp01(finite_or(s.heightmapMix, 1.0f));
    if (!s.delta.empty()) {
        if (s.delta.size() != static_cast<usize>(kTerrainDeltaSize) * kTerrainDeltaSize) s.delta.clear();
        else {
            bool any = false;
            for (f32& v : s.delta) { v = quantize_delta(v); any = any || v != 0.0f; }
            if (!any) s.delta.clear();
        }
    }
    if (!s.mask.empty()) {
        if (s.mask.size() != static_cast<usize>(kTerrainMaskSize) * kTerrainMaskSize) s.mask.clear();
        else if (std::all_of(s.mask.begin(), s.mask.end(), [](u8 v) { return v == 0; })) s.mask.clear();
    }
    // --- 1.2.0 (bloco B): fora da faixa volta ao padrão (= desligado) -----------------
    s.surfaceQuality = std::min(s.surfaceQuality, static_cast<u32>(TerrainQuality::Count) - 1);
    s.displacement = std::clamp(finite_or(s.displacement, 0.0f), 0.0f, 1.0f);
    s.antiTiling = clamp01(finite_or(s.antiTiling, 0.0f));
    s.detailNormal = clamp01(finite_or(s.detailNormal, 0.0f));
    s.snow = clamp01(finite_or(s.snow, 0.0f));
    s.snowDepth = std::clamp(finite_or(s.snowDepth, 0.1f), 0.0f, 5.0f);
    s.snowSlope = std::clamp(finite_or(s.snowSlope, 40.0f), 10.0f, 80.0f);
    s.snowDrift = clamp01(finite_or(s.snowDrift, 0.0f));
    s.snowMelt = clamp01(finite_or(s.snowMelt, 0.0f));
    s.snowSparkle = clamp01(finite_or(s.snowSparkle, 0.5f));
    s.snowSubsurface = clamp01(finite_or(s.snowSubsurface, 0.5f));
    {
        f32 d = std::fmod(finite_or(s.windDir, 45.0f), 360.0f);
        if (d < 0.0f) d += 360.0f;
        s.windDir = d;
    }
    s.windStrength = clamp01(finite_or(s.windStrength, 0.4f));
    if (static_cast<u32>(s.waterType) >= kTerrainWaterTypeCount) s.waterType = TerrainWaterType::Simple;
    s.waveHeight = std::clamp(finite_or(s.waveHeight, 1.0f), 0.0f, 2.0f);
    s.waterClarity = clamp01(finite_or(s.waterClarity, 0.5f));
    s.foam = clamp01(finite_or(s.foam, 0.5f));
    s.caustics = clamp01(finite_or(s.caustics, 0.5f));
    s.wetShore = clamp01(finite_or(s.wetShore, 0.5f));
    s.flowSpeed = clamp01(finite_or(s.flowSpeed, 0.5f));
    for (u32 i = 0; i < kTerrainSlots; ++i) {
        auto& layer = s.paint[i];
        if (!layer.empty()) {
            if (layer.size() != static_cast<usize>(kTerrainPaintSize) * kTerrainPaintSize) layer.clear();
            else if (std::all_of(layer.begin(), layer.end(), [](u8 v) { return v == 0; })) layer.clear();
        }
        if (static_cast<u32>(s.paintMaskBy[i]) >= static_cast<u32>(TerrainPaintMask::Count)) s.paintMaskBy[i] = TerrainPaintMask::None;
        s.paintMin[i] = clamp01(finite_or(s.paintMin[i], 0.0f));
        s.paintMax[i] = clamp01(finite_or(s.paintMax[i], 1.0f));
        if (s.paintMin[i] > s.paintMax[i]) std::swap(s.paintMin[i], s.paintMax[i]);
    }
}

Vec3 terrain_water_type_color(TerrainWaterType type) noexcept {
    switch (type) {
        case TerrainWaterType::Ocean:     return Vec3{0.04f, 0.22f, 0.34f};
        case TerrainWaterType::Lake:      return Vec3{0.08f, 0.27f, 0.31f};
        case TerrainWaterType::River:     return Vec3{0.15f, 0.31f, 0.27f};
        case TerrainWaterType::Pond:      return Vec3{0.13f, 0.25f, 0.15f};
        case TerrainWaterType::Waterfall: return Vec3{0.11f, 0.31f, 0.35f};
        case TerrainWaterType::Swamp:     return Vec3{0.17f, 0.18f, 0.08f};
        default:                          return Vec3{0.10f, 0.32f, 0.42f};
    }
}

std::string encode_terrain(const TerrainSpec& in) {
    TerrainSpec s = in;
    sanitize_terrain(s);
    std::string out = std::string(kTerrainScheme) + "v1;";
    char b[320];
    std::snprintf(b, sizeof(b), "p=%u;n=%s;", static_cast<unsigned>(s.preset), noise_text(s.noise).c_str());
    out += b;
    if (s.blend) {
        std::snprintf(b, sizeof(b), "b=%s/%.6g/%u/%u;", noise_text(s.second).c_str(), static_cast<double>(s.blendWeight),
                      static_cast<unsigned>(s.blendMask), static_cast<unsigned>(s.blendMode));
        out += b;
    }
    std::snprintf(b, sizeof(b), "g=%.6g/%u/%.6g;f=%.6g/%.6g/%.6g/%u/%.6g;e=%.6g/%.6g/%.6g;", static_cast<double>(s.size), s.resolution,
                  static_cast<double>(s.maxHeight), static_cast<double>(s.falloff), static_cast<double>(s.exponent),
                  static_cast<double>(s.plateau), s.terraces, static_cast<double>(s.terraceStrength),
                  static_cast<double>(s.hydraulic), static_cast<double>(s.thermal), static_cast<double>(s.talus));
    out += b;
    std::snprintf(b, sizeof(b), "w=%u/%.6g/%.6g/%.6g/%.6g/%.6g;", s.water ? 1u : 0u, static_cast<double>(s.seaLevel),
                  static_cast<double>(s.waterColor.x), static_cast<double>(s.waterColor.y), static_cast<double>(s.waterColor.z),
                  static_cast<double>(s.waterOpacity));
    out += b;
    std::snprintf(b, sizeof(b), "m=%.6g/%.6g/%.6g/%.6g/%.6g/%.6g/%u/%u;", static_cast<double>(s.snowLine), static_cast<double>(s.rockSlope),
                  static_cast<double>(s.shoreHeight), static_cast<double>(s.curvature), static_cast<double>(s.sharpness),
                  static_cast<double>(s.tiling), s.triplanar ? 1u : 0u, s.textureSize);
    out += b;
    for (u32 i = 0; i < kTerrainSlots; ++i) {
        const auto& slot = s.slots[i];
        std::snprintf(b, sizeof(b), "s%u=%u/%.4g/%.4g/%.4g;", i, static_cast<unsigned>(slot.kind), static_cast<double>(slot.tint.x),
                      static_cast<double>(slot.tint.y), static_cast<double>(slot.tint.z));
        out += b;
        for (u32 m = 0; m < kShapePbrMapsPerSet; ++m)
            if (!slot.maps[m].empty()) out += "t" + std::to_string(i) + "_" + std::to_string(m) + "=" + hex_path(slot.maps[m]) + ";";
    }
    if (!s.heightmapPath.empty()) {
        std::snprintf(b, sizeof(b), "hm=%.6g;", static_cast<double>(s.heightmapMix));
        out += b;
        out += "h=" + hex_path(s.heightmapPath) + ";";
    }
    if (!s.delta.empty()) {
        std::vector<i32> q(s.delta.size());
        for (usize i = 0; i < q.size(); ++i) q[i] = static_cast<i32>(std::lround(s.delta[i] * kDeltaQuant));
        out += "d=" + b64(pack_values(q)) + ";";
    }
    if (!s.mask.empty()) {
        std::vector<i32> q(s.mask.begin(), s.mask.end());
        out += "k=" + b64(pack_values(q)) + ";";
    }
    // 1.2.0 (bloco B): só os grupos que saíram do padrão — a receita de um
    // terreno sem nada novo continua IGUAL à de antes (e abre em versões velhas).
    const TerrainSpec d;
    if (s.surfaceQuality != d.surfaceQuality || s.displacement != d.displacement || s.antiTiling != d.antiTiling
        || s.detailNormal != d.detailNormal) {
        std::snprintf(b, sizeof(b), "sf=%u/%.6g/%.6g/%.6g;", s.surfaceQuality, static_cast<double>(s.displacement),
                      static_cast<double>(s.antiTiling), static_cast<double>(s.detailNormal));
        out += b;
    }
    if (s.snow != d.snow || s.snowDepth != d.snowDepth || s.snowSlope != d.snowSlope || s.snowDrift != d.snowDrift
        || s.snowMelt != d.snowMelt || s.snowSparkle != d.snowSparkle || s.snowSubsurface != d.snowSubsurface) {
        std::snprintf(b, sizeof(b), "sn=%.6g/%.6g/%.6g/%.6g/%.6g/%.6g/%.6g;", static_cast<double>(s.snow),
                      static_cast<double>(s.snowDepth), static_cast<double>(s.snowSlope), static_cast<double>(s.snowDrift),
                      static_cast<double>(s.snowMelt), static_cast<double>(s.snowSparkle), static_cast<double>(s.snowSubsurface));
        out += b;
    }
    if (s.windDir != d.windDir || s.windStrength != d.windStrength) {
        std::snprintf(b, sizeof(b), "wi=%.6g/%.6g;", static_cast<double>(s.windDir), static_cast<double>(s.windStrength));
        out += b;
    }
    if (s.waterType != d.waterType || s.waveHeight != d.waveHeight || s.waterClarity != d.waterClarity || s.foam != d.foam
        || s.caustics != d.caustics || s.wetShore != d.wetShore || s.flowSpeed != d.flowSpeed) {
        std::snprintf(b, sizeof(b), "wt=%u/%.6g/%.6g/%.6g/%.6g/%.6g/%.6g;", static_cast<unsigned>(s.waterType),
                      static_cast<double>(s.waveHeight), static_cast<double>(s.waterClarity), static_cast<double>(s.foam),
                      static_cast<double>(s.caustics), static_cast<double>(s.wetShore), static_cast<double>(s.flowSpeed));
        out += b;
    }
    for (u32 i = 0; i < kTerrainSlots; ++i) {
        if (s.paintMaskBy[i] != TerrainPaintMask::None || s.paintMin[i] != 0.0f || s.paintMax[i] != 1.0f) {
            std::snprintf(b, sizeof(b), "pm%u=%u/%.6g/%.6g;", i, static_cast<unsigned>(s.paintMaskBy[i]),
                          static_cast<double>(s.paintMin[i]), static_cast<double>(s.paintMax[i]));
            out += b;
        }
        if (!s.paint[i].empty()) {
            std::vector<i32> q(s.paint[i].begin(), s.paint[i].end());
            out += "pl" + std::to_string(i) + "=" + b64(pack_values(q)) + ";";
        }
    }
    return out;
}

bool decode_terrain(const std::string& src, TerrainSpec& outSpec) {
    if (!is_terrain_source(src)) return false;
    TerrainSpec s;
    bool versioned = false;
    usize at = std::strlen(kTerrainScheme);
    while (at < src.size()) {
        usize end = src.find(';', at);
        if (end == std::string::npos) end = src.size();
        const std::string item = src.substr(at, end - at);
        at = end + 1;
        if (item == "v1") { versioned = true; continue; }
        const usize eq = item.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = item.substr(0, eq), value = item.substr(eq + 1);
        if (key == "p") s.preset = static_cast<TerrainPreset>(std::strtoul(value.c_str(), nullptr, 10));
        else if (key == "n") read_noise(split_floats(value), 0, s.noise);
        else if (key == "b") {
            const auto f = split_floats(value);
            if (f.size() >= 10) {
                s.blend = true;
                read_noise(f, 0, s.second);
                s.blendWeight = f[7];
                s.blendMask = static_cast<TerrainBlendMask>(static_cast<u32>(std::max(0.0f, f[8])));
                s.blendMode = static_cast<TerrainBlendMode>(static_cast<u32>(std::max(0.0f, f[9])));
            }
        } else if (key == "g") {
            const auto f = split_floats(value);
            if (f.size() >= 3) { s.size = f[0]; s.resolution = static_cast<u32>(std::max(0.0f, f[1])); s.maxHeight = f[2]; }
        } else if (key == "f") {
            const auto f = split_floats(value);
            if (f.size() >= 5) {
                s.falloff = f[0]; s.exponent = f[1]; s.plateau = f[2];
                s.terraces = static_cast<u32>(std::max(0.0f, f[3])); s.terraceStrength = f[4];
            }
        } else if (key == "e") {
            const auto f = split_floats(value);
            if (f.size() >= 3) { s.hydraulic = f[0]; s.thermal = f[1]; s.talus = f[2]; }
        } else if (key == "w") {
            const auto f = split_floats(value);
            if (f.size() >= 6) {
                s.water = f[0] >= 0.5f; s.seaLevel = f[1]; s.waterColor = Vec3{f[2], f[3], f[4]}; s.waterOpacity = f[5];
            }
        } else if (key == "m") {
            const auto f = split_floats(value);
            if (f.size() >= 8) {
                s.snowLine = f[0]; s.rockSlope = f[1]; s.shoreHeight = f[2]; s.curvature = f[3]; s.sharpness = f[4];
                s.tiling = f[5]; s.triplanar = f[6] >= 0.5f; s.textureSize = static_cast<u32>(std::max(0.0f, f[7]));
            }
        } else if (key.size() == 2 && key[0] == 's' && key[1] >= '0' && key[1] < static_cast<char>('0' + kTerrainSlots)) {
            const auto f = split_floats(value);
            auto& slot = s.slots[static_cast<u32>(key[1] - '0')];
            if (f.size() >= 4) {
                slot.kind = static_cast<TerrainMaterialKind>(static_cast<u32>(std::max(0.0f, f[0])));
                slot.tint = Vec3{f[1], f[2], f[3]};
            }
        } else if (key.size() >= 4 && key[0] == 't' && key[2] == '_') {
            const u32 slot = static_cast<u32>(key[1] - '0');
            const u32 map = static_cast<u32>(std::strtoul(key.c_str() + 3, nullptr, 10));
            std::string path;
            if (slot < kTerrainSlots && map < kShapePbrMapsPerSet && unhex_path(value, path)) s.slots[slot].maps[map] = path;
        } else if (key == "hm") {
            s.heightmapMix = std::strtof(value.c_str(), nullptr);
        } else if (key == "h") {
            std::string path;
            if (unhex_path(value, path)) s.heightmapPath = path;
        } else if (key == "d") {
            std::vector<u8> bytes;
            std::vector<i32> q;
            constexpr usize n = static_cast<usize>(kTerrainDeltaSize) * kTerrainDeltaSize;
            if (unb64(value, bytes) && unpack_values(bytes, n, q)) {
                s.delta.resize(n);
                for (usize i = 0; i < n; ++i) s.delta[i] = static_cast<f32>(q[i]) / kDeltaQuant;
            }
        } else if (key == "k") {
            std::vector<u8> bytes;
            std::vector<i32> q;
            constexpr usize n = static_cast<usize>(kTerrainMaskSize) * kTerrainMaskSize;
            if (unb64(value, bytes) && unpack_values(bytes, n, q)) {
                s.mask.resize(n);
                for (usize i = 0; i < n; ++i) s.mask[i] = static_cast<u8>(std::clamp(q[i], 0, 255));
            }
        }
        else if (key == "sf") {
            // 1.2.0 (F3) superfície
            const auto f = split_floats(value);
            if (f.size() >= 4) {
                s.surfaceQuality = static_cast<u32>(std::max(0.0f, f[0]));
                s.displacement = f[1]; s.antiTiling = f[2]; s.detailNormal = f[3];
            }
        } else if (key == "sn") {
            // 1.2.0 (F4) neve
            const auto f = split_floats(value);
            if (f.size() >= 7) {
                s.snow = f[0]; s.snowDepth = f[1]; s.snowSlope = f[2]; s.snowDrift = f[3];
                s.snowMelt = f[4]; s.snowSparkle = f[5]; s.snowSubsurface = f[6];
            }
        } else if (key == "wi") {
            const auto f = split_floats(value);
            if (f.size() >= 2) { s.windDir = f[0]; s.windStrength = f[1]; }
        } else if (key == "wt") {
            // 1.2.0 (F5) água
            const auto f = split_floats(value);
            if (f.size() >= 7) {
                s.waterType = static_cast<TerrainWaterType>(static_cast<u32>(std::max(0.0f, f[0])));
                s.waveHeight = f[1]; s.waterClarity = f[2]; s.foam = f[3]; s.caustics = f[4]; s.wetShore = f[5]; s.flowSpeed = f[6];
            }
        } else if (key.size() == 3 && key[0] == 'p' && key[1] == 'm' && key[2] >= '0' && key[2] < static_cast<char>('0' + kTerrainSlots)) {
            // 1.2.0 (F6) máscara da camada pintada
            const auto f = split_floats(value);
            const u32 slot = static_cast<u32>(key[2] - '0');
            if (f.size() >= 3) {
                s.paintMaskBy[slot] = static_cast<TerrainPaintMask>(static_cast<u32>(std::max(0.0f, f[0])));
                s.paintMin[slot] = f[1]; s.paintMax[slot] = f[2];
            }
        } else if (key.size() == 3 && key[0] == 'p' && key[1] == 'l' && key[2] >= '0' && key[2] < static_cast<char>('0' + kTerrainSlots)) {
            // 1.2.0 (F6) tinta da camada
            std::vector<u8> bytes;
            std::vector<i32> q;
            constexpr usize n = static_cast<usize>(kTerrainPaintSize) * kTerrainPaintSize;
            auto& layer = s.paint[static_cast<u32>(key[2] - '0')];
            if (unb64(value, bytes) && unpack_values(bytes, n, q)) {
                layer.resize(n);
                for (usize i = 0; i < n; ++i) layer[i] = static_cast<u8>(std::clamp(q[i], 0, 255));
            }
        }
        // Chave desconhecida (versão nova): ignorada, o terreno abre com o resto.
    }
    if (!versioned) return false;
    sanitize_terrain(s);
    outSpec = std::move(s);
    return true;
}

// =============================================================================
// Pontes
// =============================================================================
void terrain_to_fields(const TerrainSpec& s, f32* o) noexcept {
    using namespace terrain_field;
    std::fill(o, o + Count, 0.0f);
    o[Preset] = static_cast<f32>(s.preset);
    o[NoiseType] = static_cast<f32>(s.noise.type); o[Scale] = s.noise.scale; o[Octaves] = static_cast<f32>(s.noise.octaves);
    o[Persistence] = s.noise.persistence; o[Lacunarity] = s.noise.lacunarity; o[Seed] = static_cast<f32>(s.noise.seed);
    o[Warp] = s.noise.warp;
    o[Size] = s.size; o[Resolution] = static_cast<f32>(s.resolution); o[MaxHeight] = s.maxHeight;
    o[Falloff] = s.falloff; o[Exponent] = s.exponent; o[Plateau] = s.plateau; o[Terraces] = static_cast<f32>(s.terraces);
    o[TerraceStrength] = s.terraceStrength;
    o[Hydraulic] = s.hydraulic; o[Thermal] = s.thermal; o[Talus] = s.talus;
    o[Water] = s.water ? 1.0f : 0.0f; o[SeaLevel] = s.seaLevel;
    o[WaterR] = s.waterColor.x; o[WaterG] = s.waterColor.y; o[WaterB] = s.waterColor.z; o[WaterOpacity] = s.waterOpacity;
    o[Blend] = s.blend ? 1.0f : 0.0f; o[SecondType] = static_cast<f32>(s.second.type); o[SecondScale] = s.second.scale;
    o[SecondOctaves] = static_cast<f32>(s.second.octaves); o[SecondPersistence] = s.second.persistence;
    o[SecondSeed] = static_cast<f32>(s.second.seed); o[BlendWeight] = s.blendWeight;
    o[BlendMask] = static_cast<f32>(s.blendMask); o[BlendMode] = static_cast<f32>(s.blendMode);
    o[SnowLine] = s.snowLine; o[RockSlope] = s.rockSlope; o[ShoreHeight] = s.shoreHeight; o[Curvature] = s.curvature;
    o[Sharpness] = s.sharpness; o[Tiling] = s.tiling; o[Triplanar] = s.triplanar ? 1.0f : 0.0f;
    o[TextureSize] = static_cast<f32>(s.textureSize);
    for (u32 i = 0; i < kTerrainSlots; ++i) o[Slot0 + i] = static_cast<f32>(s.slots[i].kind);
    o[HeightmapMix] = s.heightmapMix;
    o[HasHeightmap] = s.heightmapPath.empty() ? 0.0f : 1.0f;
    o[HasSculpt] = s.delta.empty() ? 0.0f : 1.0f;
    o[HasMask] = s.mask.empty() ? 0.0f : 1.0f;
    u32 bits = 0;
    for (u32 i = 0; i < kTerrainSlots; ++i)
        for (u32 m = 0; m < kShapePbrMapsPerSet; ++m)
            if (!s.slots[i].maps[m].empty()) bits |= 1u << (i * kShapePbrMapsPerSet + m);
    o[CustomMaps] = static_cast<f32>(bits);
    o[MaxResolution] = static_cast<f32>(kTerrainMaxResolution);
    // 1.2.0 (bloco B)
    o[SurfaceQuality] = static_cast<f32>(s.surfaceQuality); o[Displacement] = s.displacement;
    o[AntiTiling] = s.antiTiling; o[DetailNormal] = s.detailNormal;
    o[Snow] = s.snow; o[SnowDepth] = s.snowDepth; o[SnowSlope] = s.snowSlope; o[SnowDrift] = s.snowDrift;
    o[SnowMelt] = s.snowMelt; o[SnowSparkle] = s.snowSparkle; o[SnowSubsurface] = s.snowSubsurface;
    o[WindDir] = s.windDir; o[WindStrength] = s.windStrength;
    o[WaterType] = static_cast<f32>(s.waterType); o[WaveHeight] = s.waveHeight; o[WaterClarity] = s.waterClarity;
    o[Foam] = s.foam; o[Caustics] = s.caustics; o[WetShore] = s.wetShore; o[FlowSpeed] = s.flowSpeed;
    u32 painted = 0;
    for (u32 i = 0; i < kTerrainSlots; ++i) {
        o[PaintMaskBy0 + i] = static_cast<f32>(s.paintMaskBy[i]);
        o[PaintMin0 + i] = s.paintMin[i];
        o[PaintMax0 + i] = s.paintMax[i];
        if (!s.paint[i].empty()) painted |= 1u << i;
    }
    o[HasPaint] = static_cast<f32>(painted);
}

void terrain_from_fields(const f32* in, TerrainSpec& s) noexcept {
    using namespace terrain_field;
    auto u = [&](u32 i) { return static_cast<u32>(std::max(0.0f, finite_or(in[i], 0.0f)) + 0.5f); };
    // 1.2.0 (F5): o tipo de água leva a cor sugerida dele, a menos que a cor
    // também tenha mudado nesta chamada (a pessoa escolheu outra).
    const TerrainWaterType previousType = s.waterType;
    const Vec3 previousColor = s.waterColor;
    s.preset = static_cast<TerrainPreset>(u(Preset));
    s.noise.type = static_cast<TerrainNoise>(u(NoiseType)); s.noise.scale = in[Scale]; s.noise.octaves = u(Octaves);
    s.noise.persistence = in[Persistence]; s.noise.lacunarity = in[Lacunarity]; s.noise.seed = u(Seed); s.noise.warp = in[Warp];
    s.size = in[Size]; s.resolution = u(Resolution); s.maxHeight = in[MaxHeight];
    s.falloff = in[Falloff]; s.exponent = in[Exponent]; s.plateau = in[Plateau]; s.terraces = u(Terraces);
    s.terraceStrength = in[TerraceStrength];
    s.hydraulic = in[Hydraulic]; s.thermal = in[Thermal]; s.talus = in[Talus];
    s.water = in[Water] >= 0.5f; s.seaLevel = in[SeaLevel];
    s.waterColor = Vec3{in[WaterR], in[WaterG], in[WaterB]}; s.waterOpacity = in[WaterOpacity];
    s.blend = in[Blend] >= 0.5f; s.second.type = static_cast<TerrainNoise>(u(SecondType)); s.second.scale = in[SecondScale];
    s.second.octaves = u(SecondOctaves); s.second.persistence = in[SecondPersistence]; s.second.seed = u(SecondSeed);
    s.blendWeight = in[BlendWeight];
    s.blendMask = static_cast<TerrainBlendMask>(u(BlendMask)); s.blendMode = static_cast<TerrainBlendMode>(u(BlendMode));
    s.snowLine = in[SnowLine]; s.rockSlope = in[RockSlope]; s.shoreHeight = in[ShoreHeight]; s.curvature = in[Curvature];
    s.sharpness = in[Sharpness]; s.tiling = in[Tiling]; s.triplanar = in[Triplanar] >= 0.5f; s.textureSize = u(TextureSize);
    for (u32 i = 0; i < kTerrainSlots; ++i) s.slots[i].kind = static_cast<TerrainMaterialKind>(u(Slot0 + i));
    s.heightmapMix = in[HeightmapMix];
    // 1.2.0 (bloco B)
    s.surfaceQuality = u(SurfaceQuality); s.displacement = in[Displacement];
    s.antiTiling = in[AntiTiling]; s.detailNormal = in[DetailNormal];
    s.snow = in[Snow]; s.snowDepth = in[SnowDepth]; s.snowSlope = in[SnowSlope]; s.snowDrift = in[SnowDrift];
    s.snowMelt = in[SnowMelt]; s.snowSparkle = in[SnowSparkle]; s.snowSubsurface = in[SnowSubsurface];
    s.windDir = in[WindDir]; s.windStrength = in[WindStrength];
    s.waterType = static_cast<TerrainWaterType>(u(WaterType)); s.waveHeight = in[WaveHeight]; s.waterClarity = in[WaterClarity];
    s.foam = in[Foam]; s.caustics = in[Caustics]; s.wetShore = in[WetShore]; s.flowSpeed = in[FlowSpeed];
    for (u32 i = 0; i < kTerrainSlots; ++i) {
        s.paintMaskBy[i] = static_cast<TerrainPaintMask>(u(PaintMaskBy0 + i));
        s.paintMin[i] = in[PaintMin0 + i];
        s.paintMax[i] = in[PaintMax0 + i];
    }
    const bool sameColor = std::fabs(s.waterColor.x - previousColor.x) < 1e-4f && std::fabs(s.waterColor.y - previousColor.y) < 1e-4f
                        && std::fabs(s.waterColor.z - previousColor.z) < 1e-4f;
    if (s.waterType != previousType && static_cast<u32>(s.waterType) < kTerrainWaterTypeCount && sameColor)
        s.waterColor = terrain_water_type_color(s.waterType);
    sanitize_terrain(s);
}

// =============================================================================
// Alturas
// =============================================================================
std::vector<f32> generate_terrain_heights(const TerrainSpec& in, const TerrainPathResolver& resolve, bool withDelta) {
    TerrainSpec s = in;
    sanitize_terrain(s);
    std::vector<f32> h = *base_heights(s, resolve);
    if (withDelta) add_delta(s, h, s.resolution);
    return h;
}

f32 terrain_height_at(const TerrainSpec& in, f32 u, f32 v, const TerrainPathResolver& resolve) {
    TerrainSpec s = in;
    sanitize_terrain(s);
    const auto base = base_heights(s, resolve);
    f32 h = sample_grid(base->data(), s.resolution, u, v);
    if (s.delta.size() == static_cast<usize>(kTerrainDeltaSize) * kTerrainDeltaSize)
        h += sample_grid(s.delta.data(), kTerrainDeltaSize, u, v);
    return h;
}

bool terrain_sculpt(TerrainSpec& s, TerrainSculptOp op, const f32* uv, u32 count, f32 radius, f32 strength,
                    f32 flattenTarget, const TerrainPathResolver& resolve) {
    if (!uv || count == 0 || static_cast<u32>(op) >= static_cast<u32>(TerrainSculptOp::Count)) return false;
    radius = std::clamp(finite_or(radius, 0.05f), 0.005f, 0.5f);
    strength = clamp01(finite_or(strength, 0.5f));
    if (strength <= 0.0f) return false;
    // Pontos com espaçamento de ¼ do raio entre os toques (traço contínuo).
    std::vector<Vec2> dabs;
    for (u32 i = 0; i < count; ++i) {
        const Vec2 p{finite_or(uv[i * 2], -1.0f), finite_or(uv[i * 2 + 1], -1.0f)};
        if (!dabs.empty()) {
            const Vec2 a = dabs.back();
            const f32 len = (p - a).length();
            const u32 steps = std::min(256u, static_cast<u32>(len / (radius * 0.25f)));
            for (u32 k = 1; k < steps; ++k) dabs.push_back(a + (p - a) * (static_cast<f32>(k) / static_cast<f32>(steps)));
        }
        dabs.push_back(p);
    }
    const bool maskOp = op == TerrainSculptOp::PaintMask || op == TerrainSculptOp::EraseMask;
    const u32 S = maskOp ? kTerrainMaskSize : kTerrainDeltaSize;
    const usize cells = static_cast<usize>(S) * S;
    bool changed = false;
    if (maskOp) {
        if (s.mask.size() != cells) s.mask.assign(cells, 0);
    } else if (s.delta.size() != cells) {
        s.delta.assign(cells, 0.0f);
    }
    std::shared_ptr<const std::vector<f32>> base;
    u32 N = 0;
    if (op == TerrainSculptOp::Smooth || op == TerrainSculptOp::Flatten) {
        TerrainSpec clean = s;
        sanitize_terrain(clean);
        N = clean.resolution;
        base = base_heights(clean, resolve);
    }
    const f32 inv = 1.0f / static_cast<f32>(S - 1);
    auto current = [&](i32 x, i32 y) {
        x = std::clamp(x, 0, static_cast<i32>(S) - 1);
        y = std::clamp(y, 0, static_cast<i32>(S) - 1);
        const f32 b = base ? sample_grid(base->data(), N, static_cast<f32>(x) * inv, static_cast<f32>(y) * inv) : 0.0f;
        return b + s.delta[static_cast<usize>(y) * S + static_cast<usize>(x)];
    };
    for (const Vec2& d : dabs) {
        if (d.x < -radius || d.y < -radius || d.x > 1.0f + radius || d.y > 1.0f + radius) continue;
        const i32 x0 = std::max(0, static_cast<i32>(std::floor((d.x - radius) / inv)));
        const i32 x1 = std::min(static_cast<i32>(S) - 1, static_cast<i32>(std::ceil((d.x + radius) / inv)));
        const i32 y0 = std::max(0, static_cast<i32>(std::floor((d.y - radius) / inv)));
        const i32 y1 = std::min(static_cast<i32>(S) - 1, static_cast<i32>(std::ceil((d.y + radius) / inv)));
        for (i32 y = y0; y <= y1; ++y)
            for (i32 x = x0; x <= x1; ++x) {
                const f32 dx = static_cast<f32>(x) * inv - d.x, dy = static_cast<f32>(y) * inv - d.y;
                const f32 r = std::sqrt(dx * dx + dy * dy) / radius;
                if (r >= 1.0f) continue;
                const f32 q = 1.0f - r * r;
                const f32 w = q * q * strength;
                const usize k = static_cast<usize>(y) * S + static_cast<usize>(x);
                if (maskOp) {
                    const f32 next = std::clamp(static_cast<f32>(s.mask[k]) + (op == TerrainSculptOp::PaintMask ? 1.0f : -1.0f) * w * 90.0f, 0.0f, 255.0f);
                    const u8 v = static_cast<u8>(next + 0.5f);
                    changed = changed || v != s.mask[k];
                    s.mask[k] = v;
                    continue;
                }
                f32 change = 0.0f;
                switch (op) {
                    case TerrainSculptOp::Raise: change = w * 0.012f; break;
                    case TerrainSculptOp::Lower: change = -w * 0.012f; break;
                    case TerrainSculptOp::Smooth: {
                        const f32 c = current(x, y);
                        f32 avg = 0.0f;
                        for (i32 oy = -2; oy <= 2; ++oy)
                            for (i32 ox = -2; ox <= 2; ++ox) avg += current(x + ox, y + oy);
                        change = (avg / 25.0f - c) * w * 0.6f;
                        break;
                    }
                    case TerrainSculptOp::Flatten:
                        change = (finite_or(flattenTarget, 0.5f) - current(x, y)) * w * 0.3f;
                        break;
                    default: break;
                }
                const f32 next = quantize_delta(s.delta[k] + change);
                changed = changed || next != s.delta[k];
                s.delta[k] = next;
            }
    }
    if (!maskOp && std::all_of(s.delta.begin(), s.delta.end(), [](f32 v) { return v == 0.0f; })) s.delta.clear();
    if (maskOp && std::all_of(s.mask.begin(), s.mask.end(), [](u8 v) { return v == 0; })) s.mask.clear();
    return changed;
}

// =============================================================================
// Malha + texturas
// =============================================================================
namespace {

struct Field {
    const std::vector<f32>* h;
    u32 N;
    f32 at(f32 u, f32 v) const noexcept { return sample_grid(h->data(), N, u, v); }
};

void slot_sources(const TerrainSpec& s, const TerrainPathResolver& resolve, u32 maxSide, u64 budget,
                  std::array<SlotSource, kTerrainSlots>& out, std::vector<std::string>& missing) {
    for (u32 i = 0; i < kTerrainSlots; ++i) {
        const auto& slot = s.slots[i];
        out[i].tex = user_material(slot, resolve, std::min(maxSide, 1024u), budget / 8, missing);
        if (!out[i].tex) out[i].tex = builtin_material(slot.kind);
        out[i].tint = Vec3{srgb_to_linear(slot.tint.x), srgb_to_linear(slot.tint.y), srgb_to_linear(slot.tint.z)};
    }
}

f32 jitter_at(f32 u, f32 v) noexcept { return perlin(u * 23.0f, v * 23.0f, 0xBEEFu) * 0.6f + perlin(u * 61.0f, v * 61.0f, 0xBEF0u) * 0.4f; }

/// Curvatura (+ crista, − vale) adimensional a partir do laplaciano.
f32 curvature_at(const Field& f, f32 u, f32 v, f32 h, const TerrainSpec& s) noexcept {
    const f32 d = 2.0f / static_cast<f32>(std::max(2u, f.N - 1));
    const f32 sum = f.at(u + d, v) + f.at(u - d, v) + f.at(u, v + d) + f.at(u, v - d);
    return std::clamp(-(sum - 4.0f * h) * s.maxHeight / (d * s.size) * 2.0f, -1.0f, 1.0f);
}

Vec3 relief_normal(const Field& f, f32 u, f32 v, const TerrainSpec& s) noexcept {
    const f32 e = 1.0f / static_cast<f32>(std::max(2u, f.N - 1));
    const f32 dhdu = (f.at(u + e, v) - f.at(u - e, v)) / (2.0f * e);
    const f32 dhdv = (f.at(u, v + e) - f.at(u, v - e)) / (2.0f * e);
    const f32 k = s.maxHeight / s.size;
    return Vec3{-dhdu * k, 1.0f, -dhdv * k}.normalized();
}

f32 linear_to_srgb(f32 c) noexcept {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}
u8 to_srgb8(f32 c) noexcept { return static_cast<u8>(std::clamp(linear_to_srgb(c), 0.0f, 1.0f) * 255.0f + 0.5f); }
u8 to_unorm8(f32 c) noexcept { return static_cast<u8>(clamp01(c) * 255.0f + 0.5f); }
Vec3 srgb_vec(Vec3 c) noexcept { return Vec3{srgb_to_linear(c.x), srgb_to_linear(c.y), srgb_to_linear(c.z)}; }

// -----------------------------------------------------------------------------
// 1.2.0 (F6) Pintura de materiais
// -----------------------------------------------------------------------------
f32 sample_paint(const std::vector<u8>& m, f32 u, f32 v) noexcept {
    constexpr u32 S = kTerrainPaintSize;
    if (m.size() != static_cast<usize>(S) * S) return 0.0f;
    const f32 fx = std::clamp(u, 0.0f, 1.0f) * static_cast<f32>(S - 1);
    const f32 fy = std::clamp(v, 0.0f, 1.0f) * static_cast<f32>(S - 1);
    const u32 x0 = std::min(static_cast<u32>(fx), S - 2), y0 = std::min(static_cast<u32>(fy), S - 2);
    const f32 tx = fx - static_cast<f32>(x0), ty = fy - static_cast<f32>(y0);
    const usize i = static_cast<usize>(y0) * S + x0;
    const f32 a = lerp(m[i], m[i + 1], tx), b = lerp(m[i + S], m[i + S + 1], tx);
    return lerp(a, b, ty) * (1.0f / 255.0f);
}

/// Tinta da camada no ponto, já mascarada por altura/inclinação/curvatura.
f32 paint_weight(const TerrainSpec& s, u32 slot, f32 u, f32 v, f32 h, f32 slopeDeg, f32 curv) noexcept {
    f32 p = sample_paint(s.paint[slot], u, v);
    if (!(p > 0.0f)) return 0.0f;
    const TerrainPaintMask by = s.paintMaskBy[slot];
    if (by == TerrainPaintMask::None) return p;
    const f32 x = by == TerrainPaintMask::Height ? h : by == TerrainPaintMask::Slope ? slopeDeg / 90.0f : curv * 0.5f + 0.5f;
    constexpr f32 soft = 0.04f;
    const f32 lo = s.paintMin[slot], hi = s.paintMax[slot];
    if (lo > 0.0f) p *= smoothstep(lo - soft, lo + soft, x);
    if (hi < 1.0f) p *= 1.0f - smoothstep(hi - soft, hi + soft, x);
    return p;
}

bool any_paint(const TerrainSpec& s) noexcept {
    for (const auto& layer : s.paint) if (!layer.empty()) return true;
    return false;
}

/// Peso final de cada camada (a mesma ordem das misturas do assado: praia,
/// encosta, pico, depois as camadas pintadas 0..3). Para o deslocamento.
std::array<f32, kTerrainSlots> layer_weights(const TerrainSpec& s, f32 u, f32 v, f32 h, f32 slope, f32 cv, f32 jit) noexcept {
    const SlotWeights sw = slot_weights(s, h, slope, cv, jit);
    std::array<f32, kTerrainSlots> w{1.0f, 0.0f, 0.0f, 0.0f};
    auto over = [&](u32 slot, f32 t) {
        if (t <= 0.002f) return;
        for (f32& x : w) x *= 1.0f - t;
        w[slot] += t;
    };
    over(3, sw.shore);
    over(1, sw.rock);
    over(2, sw.snow);
    for (u32 i = 0; i < kTerrainSlots; ++i) over(i, paint_weight(s, i, u, v, h, slope, cv));
    return w;
}

// -----------------------------------------------------------------------------
// 1.2.0 (F4) Neve
// -----------------------------------------------------------------------------
Vec2 wind_vector(const TerrainSpec& s) noexcept {
    const f32 a = s.windDir * (kPi / 180.0f);
    return Vec2{std::cos(a), std::sin(a)};
}

/// Cobertura de neve (0..1+) na grade N×N: acumula no plano e no alto,
/// escorrega acima de `snowSlope`, junta no lado protegido do vento (a encosta
/// cuja normal aponta para onde o vento VAI) em montes alongados no sentido dele.
std::vector<f32> snow_cover(const TerrainSpec& s, const std::vector<f32>& h, u32 N) {
    std::vector<f32> c(static_cast<usize>(N) * N, 0.0f);
    const f32 line = 1.0f - s.snow * 1.15f;
    const Vec2 wind = wind_vector(s);
    const f32 cell = s.size / static_cast<f32>(std::max(1u, N - 1));
    const f32 inv = 1.0f / static_cast<f32>(std::max(1u, N - 1));
    parallel_rows(N, [&](u32 j) {
        for (u32 i = 0; i < N; ++i) {
            const usize k = static_cast<usize>(j) * N + i;
            const f32 hl = h[static_cast<usize>(j) * N + (i ? i - 1 : i)], hr = h[static_cast<usize>(j) * N + std::min(i + 1, N - 1)];
            const f32 hu = h[static_cast<usize>(j ? j - 1 : j) * N + i], hd = h[static_cast<usize>(std::min(j + 1, N - 1)) * N + i];
            const f32 sx = (i == 0 || i == N - 1) ? 1.0f : 2.0f, sz = (j == 0 || j == N - 1) ? 1.0f : 2.0f;
            const f32 dx = (hr - hl) * s.maxHeight / (sx * cell), dz = (hd - hu) * s.maxHeight / (sz * cell);
            const Vec3 n = Vec3{-dx, 1.0f, -dz}.normalized();
            const f32 slope = std::acos(std::clamp(n.y, -1.0f, 1.0f)) * (180.0f / kPi);
            const f32 flat = 1.0f - smoothstep(s.snowSlope - 6.0f, s.snowSlope + 6.0f, slope);
            const f32 alt = smoothstep(line - 0.1f, line + 0.1f, h[k]);
            const f32 lee = std::clamp((n.x * wind.x + n.z * wind.y) * 3.0f, -1.0f, 1.0f);
            const f32 u = static_cast<f32>(i) * inv, v = static_cast<f32>(j) * inv;
            const f32 along = u * wind.x + v * wind.y, across = -u * wind.y + v * wind.x;
            const f32 drift = perlin(along * 4.0f, across * 10.0f, 0xD21Fu);
            f32 cov = flat * alt + s.snowDrift * (0.45f * lee + 0.35f * drift) * alt;
            if (s.water) cov *= smoothstep(s.seaLevel + 0.004f, s.seaLevel + 0.03f, h[k]);
            c[k] = clamp01(cov);
        }
    });
    return c;
}

/// Espessura: a cobertura suavizada (sem degraus de uma célula, que viravam
/// espinhos na malha) levanta as alturas — o manto de neve é macio.
void add_snow_thickness(const TerrainSpec& s, const std::vector<f32>& cover, std::vector<f32>& h, u32 N) {
    if (cover.size() != h.size() || N < 2) return;
    std::vector<f32> soft = cover, tmp(cover.size());
    const i32 r = std::max(1, static_cast<i32>(N) / 96);
    const i32 n = static_cast<i32>(N);
    for (u32 pass = 0; pass < 2; ++pass) {
        for (i32 j = 0; j < n; ++j)
            for (i32 i = 0; i < n; ++i) {
                f32 sum = 0.0f;
                for (i32 d = -r; d <= r; ++d) sum += soft[static_cast<usize>(j) * N + static_cast<usize>(std::clamp(i + d, 0, n - 1))];
                tmp[static_cast<usize>(j) * N + static_cast<usize>(i)] = sum / static_cast<f32>(2 * r + 1);
            }
        for (i32 j = 0; j < n; ++j)
            for (i32 i = 0; i < n; ++i) {
                f32 sum = 0.0f;
                for (i32 d = -r; d <= r; ++d) sum += tmp[static_cast<usize>(std::clamp(j + d, 0, n - 1)) * N + static_cast<usize>(i)];
                soft[static_cast<usize>(j) * N + static_cast<usize>(i)] = sum / static_cast<f32>(2 * r + 1);
            }
    }
    const f32 k = s.snowDepth / std::max(s.maxHeight, 1e-3f);
    for (usize i = 0; i < h.size(); ++i) {
        const f32 t = smoothstep(0.15f, 0.7f, soft[i] - 0.25f * s.snowMelt);
        h[i] += t * k * (0.6f + 0.8f * soft[i]);
    }
}

/// Máscara de neve no assado: a cobertura com bordas rasgadas (derretimento).
f32 snow_mask_at(const TerrainSpec& s, const std::vector<f32>& cover, u32 N, f32 u, f32 v) noexcept {
    f32 c = sample_grid(cover.data(), N, u, v);
    const f32 n = perlin(u * 37.0f, v * 37.0f, 0x5A0Au) * 0.6f + perlin(u * 97.0f, v * 97.0f, 0x5A0Bu) * 0.4f;
    c += n * (0.07f + 0.35f * s.snowMelt);
    return smoothstep(0.3f, 0.6f, c - 0.25f * s.snowMelt);
}

// -----------------------------------------------------------------------------
// 1.2.0 (F3) Deslocamento pelo mapa de altura dos materiais
// -----------------------------------------------------------------------------
/// Alturas do material reduzidas por média em blocos: um texel por célula da
/// malha (sem serrilhado quando o material repete mais que a malha aguenta).
struct HeightMip {
    u32 side = 0;
    std::vector<f32> h;
};

HeightMip height_mip(const MaterialTexture& m, f32 texelsPerCell) {
    HeightMip out;
    const u32 S = std::max(1u, m.side);
    u32 f = 1;
    while (static_cast<f32>(f * 2) <= texelsPerCell && S / (f * 2) >= 4) f *= 2;
    out.side = std::max(1u, S / f);
    out.h.assign(static_cast<usize>(out.side) * out.side, 0.5f);
    const f32 norm = 1.0f / (255.0f * static_cast<f32>(f * f));
    for (u32 y = 0; y < out.side; ++y)
        for (u32 x = 0; x < out.side; ++x) {
            u32 sum = 0;
            for (u32 dy = 0; dy < f; ++dy)
                for (u32 dx = 0; dx < f; ++dx) sum += m.a[(static_cast<usize>(y * f + dy) * S + x * f + dx) * 4 + 3];
            out.h[static_cast<usize>(y) * out.side + x] = static_cast<f32>(sum) * norm;
        }
    return out;
}

f32 mip_at(const HeightMip& m, f32 s, f32 t) noexcept {
    const u32 S = m.side;
    if (!S) return 0.5f;
    const f32 fx = (s - std::floor(s)) * static_cast<f32>(S) - 0.5f, fy = (t - std::floor(t)) * static_cast<f32>(S) - 0.5f;
    const i32 x0 = static_cast<i32>(std::floor(fx)), y0 = static_cast<i32>(std::floor(fy));
    const f32 tx = fx - static_cast<f32>(x0), ty = fy - static_cast<f32>(y0);
    auto wrap = [S](i32 v) { return static_cast<u32>((v % static_cast<i32>(S) + static_cast<i32>(S)) % static_cast<i32>(S)); };
    const u32 xa = wrap(x0), xb = wrap(x0 + 1), ya = wrap(y0), yb = wrap(y0 + 1);
    const f32 a = lerp(m.h[static_cast<usize>(ya) * S + xa], m.h[static_cast<usize>(ya) * S + xb], tx);
    const f32 b = lerp(m.h[static_cast<usize>(yb) * S + xa], m.h[static_cast<usize>(yb) * S + xb], tx);
    return lerp(a, b, ty);
}

/// Altura do material no ponto com a mesma projeção (de cima ou triplanar) do assado.
f32 layer_height(const HeightMip& m, Vec3 p, Vec3 n, f32 tile, bool triplanar) noexcept {
    f32 wx = 0, wy = 1, wz = 0;
    if (triplanar) {
        wx = std::pow(std::fabs(n.x), 4.0f); wy = std::pow(std::fabs(n.y), 4.0f); wz = std::pow(std::fabs(n.z), 4.0f);
        const f32 sum = wx + wy + wz;
        wx /= sum; wy /= sum; wz /= sum;
    }
    f32 h = 0.0f;
    if (wy > 0) h += mip_at(m, p.x * tile, p.z * tile) * wy;
    if (wz > 0) h += mip_at(m, p.x * tile, -p.y * tile) * wz;
    if (wx > 0) h += mip_at(m, p.z * tile, -p.y * tile) * wx;
    return h;
}

/// Lado da malha de detalhe (com deslocamento): Baixa = a própria grade.
u32 detail_mesh_side(u32 N, u32 quality) noexcept {
    if (quality == 0) return N;
    const u32 cap = quality >= 2 ? 768u : 512u;
    return std::max(N, std::min(cap, N * 2 - 1));
}

u64 mesh_bytes(u32 n) noexcept {
    return static_cast<u64>(n) * n * (12 + 12 + 8 + 16) + static_cast<u64>(n - 1) * (n - 1) * 6 * 4;
}

// -----------------------------------------------------------------------------
// 1.2.0 (F5) Água
// -----------------------------------------------------------------------------
/// Aparência de cada tipo: tom do raso (sRGB), onda maior (fração do lado),
/// comprimento (fração do lado), período (s), rugosidade, espuma, transparência,
/// ondulação fina, "choppiness" de Gerstner e se as ondas seguem o FLUXO.
struct WaterLook {
    Vec3 shallow;
    f32 amp, wavelength, period, rough, foam, clarity, ripple, choppy;
    bool flow;
};

WaterLook water_look(TerrainWaterType t) noexcept {
    switch (t) {
        case TerrainWaterType::Ocean:     return {{0.18f, 0.60f, 0.64f}, 0.0100f, 0.16f, 6.0f, 0.05f, 1.00f, 0.80f, 0.80f, 0.60f, false};
        case TerrainWaterType::Lake:      return {{0.26f, 0.54f, 0.50f}, 0.0025f, 0.07f, 4.0f, 0.04f, 0.40f, 1.00f, 0.50f, 0.30f, false};
        case TerrainWaterType::River:     return {{0.34f, 0.52f, 0.42f}, 0.0018f, 0.045f, 2.5f, 0.07f, 0.80f, 0.70f, 0.70f, 0.25f, true};
        case TerrainWaterType::Pond:      return {{0.28f, 0.44f, 0.28f}, 0.0008f, 0.035f, 4.0f, 0.05f, 0.25f, 0.45f, 0.35f, 0.15f, false};
        case TerrainWaterType::Waterfall: return {{0.42f, 0.62f, 0.62f}, 0.0022f, 0.045f, 2.0f, 0.08f, 1.00f, 0.80f, 0.90f, 0.30f, true};
        case TerrainWaterType::Swamp:     return {{0.30f, 0.33f, 0.17f}, 0.0003f, 0.05f, 6.0f, 0.22f, 0.15f, 0.15f, 0.15f, 0.10f, false};
        default:                          return {{0.20f, 0.50f, 0.55f}, 0.0f, 0.1f, 4.0f, 0.12f, 0.0f, 1.0f, 0.0f, 0.0f, false};
    }
}

u32 water_grid_side(u32 quality) noexcept { return quality == 0 ? 48u : quality == 1 ? 96u : 160u; }
u32 water_texture_side(u32 quality) noexcept { return quality == 0 ? 256u : quality == 1 ? 512u : 1024u; }

/// Direção do FLUXO (rio, cachoeira): morro abaixo no leito suavizado; onde o
/// leito é plano, o vento.
Vec2 flow_dir(const Field& f, f32 u, f32 v, Vec2 wind) noexcept {
    constexpr f32 e = 0.035f;
    const f32 gx = f.at(u + e, v) - f.at(u - e, v);
    const f32 gz = f.at(u, v + e) - f.at(u, v - e);
    Vec2 d{-gx * 40.0f + wind.x * 0.12f, -gz * 40.0f + wind.y * 0.12f};
    const f32 len = std::sqrt(d.x * d.x + d.y * d.y);
    return len > 1e-5f ? Vec2{d.x / len, d.y / len} : wind;
}

/// Cachoeira: um ponto da margem com queda forte logo acima.
struct FallSite {
    Vec2 shore;   ///< UV na linha d'água
    Vec2 top;     ///< UV do alto da queda
    f32 drop;     ///< metros
};

std::vector<FallSite> find_waterfalls(const TerrainSpec& s, const Field& f) {
    std::vector<FallSite> cand;
    constexpr u32 G = 64;
    const f32 radius = 0.09f;
    for (u32 j = 1; j + 1 < G; ++j)
        for (u32 i = 1; i + 1 < G; ++i) {
            const f32 u = static_cast<f32>(i) / (G - 1), v = static_cast<f32>(j) / (G - 1);
            const f32 h = f.at(u, v);
            if (std::fabs(h - s.seaLevel) > 0.02f) continue;
            FallSite best{{u, v}, {u, v}, 0.0f};
            for (u32 k = 0; k < 16; ++k) {
                const f32 a = static_cast<f32>(k) * (2.0f * kPi / 16.0f);
                for (u32 r = 1; r <= 4; ++r) {
                    const f32 d = radius * static_cast<f32>(r) / 4.0f;
                    const Vec2 p{u + std::cos(a) * d, v + std::sin(a) * d};
                    if (p.x < 0 || p.y < 0 || p.x > 1 || p.y > 1) continue;
                    const f32 drop = (f.at(p.x, p.y) - s.seaLevel) * s.maxHeight;
                    // Íngreme (> ~40°) e mais alta que a já achada.
                    if (drop > best.drop && drop / (d * s.size) > 0.85f) { best.drop = drop; best.top = p; }
                }
            }
            if (best.drop > 0.12f * s.maxHeight) cand.push_back(best);
        }
    std::sort(cand.begin(), cand.end(), [](const FallSite& a, const FallSite& b) {
        if (a.drop != b.drop) return a.drop > b.drop;
        return a.shore.x != b.shore.x ? a.shore.x < b.shore.x : a.shore.y < b.shore.y;
    });
    std::vector<FallSite> out;
    for (const auto& c : cand) {
        bool far = true;
        for (const auto& o : out) far = far && (c.shore - o.shore).length() > 0.25f;
        if (far) out.push_back(c);
        if (out.size() >= 3) break;
    }
    return out;
}

TextureRef push_texture(SceneAsset& a, std::shared_ptr<std::vector<u8>> px, u32 w, u32 h, const char* name, Wrap wrap,
                        bool alpha = false) {
    Image im;
    im.name = name;
    im.width = w;
    im.height = h;
    im.hasAlpha = alpha;
    im.sharedRgba = std::move(px);
    a.images.push_back(std::move(im));
    TextureRef ref;
    ref.image = static_cast<i32>(a.images.size() - 1);
    Sampler smp;
    smp.wrapS = smp.wrapT = wrap;
    ref.sampler = static_cast<i32>(a.samplers.size());
    a.samplers.push_back(smp);
    return ref;
}

/// Ondulação fina que repete (o normal da água): ruído periódico em tangente.
std::shared_ptr<std::vector<u8>> ripple_tile(u32 S) {
    auto px = std::make_shared<std::vector<u8>>(static_cast<usize>(S) * S * 4);
    std::vector<f32> hgt(static_cast<usize>(S) * S);
    for (u32 y = 0; y < S; ++y)
        for (u32 x = 0; x < S; ++x) {
            const f32 u = static_cast<f32>(x) / S, v = static_cast<f32>(y) / S;
            hgt[static_cast<usize>(y) * S + x] = tile_fbm(u * 6, v * 6, 0x31F7u, 6, 4, 0.55f);
        }
    for (u32 y = 0; y < S; ++y)
        for (u32 x = 0; x < S; ++x) {
            const f32 l = hgt[static_cast<usize>(y) * S + (x + S - 1) % S], r = hgt[static_cast<usize>(y) * S + (x + 1) % S];
            const f32 up = hgt[static_cast<usize>((y + S - 1) % S) * S + x], dn = hgt[static_cast<usize>((y + 1) % S) * S + x];
            const f32 nx = -(r - l) * 6.0f, ny = (dn - up) * 6.0f;
            const f32 inv = 1.0f / std::sqrt(nx * nx + ny * ny + 1.0f);
            u8* p = &(*px)[(static_cast<usize>(y) * S + x) * 4];
            p[0] = to_unorm8(nx * inv * 0.5f + 0.5f);
            p[1] = to_unorm8(ny * inv * 0.5f + 0.5f);
            p[2] = to_unorm8(inv * 0.5f + 0.5f);
            p[3] = 255;
        }
    return px;
}

/// Água dos tipos novos: malha própria no nível do mar (corta o terreno pelo
/// depth), ondas por alvos de morph animados por um clipe que repete, textura
/// de cor/transparência pela profundidade com espuma, rugosidade e o normal
/// fino repetido. Cachoeira: cortinas nas quedas da margem e névoa na base.
void add_water_surface(SceneAsset& a, const TerrainSpec& s, const Field& field) {
    const WaterLook look = water_look(s.waterType);
    const u32 G = water_grid_side(s.surfaceQuality);
    const f32 level = s.seaLevel * s.maxHeight;
    const f32 size = s.size;
    const Vec2 wind = wind_vector(s);
    const f32 drive = look.flow ? s.flowSpeed : s.windStrength;
    const f32 amp0 = look.amp * size * s.waveHeight * (look.flow ? 0.5f + 0.5f * drive : 0.35f + 0.65f * drive);
    const f32 lambda0 = look.wavelength * size;
    const f32 period = look.period / (0.6f + 0.8f * drive);
    const f32 cell = size / static_cast<f32>(G - 1);
    const Vec3 deep = srgb_vec(s.waterColor);
    const Vec3 shallow = Vec3::lerp(deep, srgb_vec(look.shallow), 0.75f);

    // --- Componentes de onda: TEMPO em harmônicos (1, 2, 3 × ω0) para o clipe
    // repetir sem emenda no período; espaço livre (comprimentos 1, 0,62, 0,41).
    struct Wave { f32 amp, k, omega, phase, turn; };
    std::vector<Wave> waves;
    static constexpr f32 kAmp[3] = {1.0f, 0.5f, 0.28f}, kLen[3] = {1.0f, 0.62f, 0.41f}, kTurn[3] = {0.0f, 0.45f, -0.6f};
    for (u32 i = 0; i < 3; ++i) {
        f32 lambda = lambda0 * kLen[i];
        const f32 amp = amp0 * kAmp[i];
        if (!(amp > size * 1e-6f)) continue;
        // Menor que a malha aguenta: a primeira onda fica com 4 células (a lagoa
        // ainda ondula); as outras ficam só para o normal fino.
        if (lambda < cell * 4.0f) {
            if (i > 0) continue;
            lambda = cell * 4.0f;
        }
        const u32 h = hash3(static_cast<i32>(i), 7, 0x3A7Eu);
        waves.push_back(Wave{amp, 2.0f * kPi / lambda, 2.0f * kPi * static_cast<f32>(i + 1) / period,
                             static_cast<f32>(h & 0xFFFFu) * (2.0f * kPi / 65536.0f), kTurn[i]});
    }
    const f32 ampSum = [&] { f32 t = 0; for (const auto& w : waves) t += w.amp; return t; }();

    // --- Materiais ------------------------------------------------------------------
    const i32 waterMat = static_cast<i32>(a.materials.size());
    {
        const u32 T = water_texture_side(s.surfaceQuality);
        auto color = std::make_shared<std::vector<u8>>(static_cast<usize>(T) * T * 4);
        auto orm = std::make_shared<std::vector<u8>>(static_cast<usize>(T) * T * 4);
        const f32 vis = std::max(1e-4f, s.maxHeight * lerp(0.03f, 0.4f, s.waterClarity) * look.clarity);
        const f32 foamW = s.maxHeight * 0.025f * (0.4f + s.foam);
        const f32 foamK = s.foam * look.foam;
        const f32 baseRough = look.rough * (0.7f + 0.6f * drive);
        const f32 crestK = foamK * std::clamp((drive - 0.25f) * 1.6f, 0.0f, 1.0f) * (look.flow ? 1.4f : 1.0f);
        const std::vector<FallSite> falls = s.waterType == TerrainWaterType::Waterfall ? find_waterfalls(s, field) : std::vector<FallSite>{};
        parallel_rows(T, [&](u32 y) {
            for (u32 x = 0; x < T; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(T), v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(T);
                const f32 depth = level - field.at(u, v) * s.maxHeight;
                const f32 d = std::max(depth, 0.0f);
                // Cor e transparência pela profundidade: raso claro e transparente, fundo na cor da água.
                const f32 sh = std::exp(-d / vis);
                Vec3 c = Vec3::lerp(deep, shallow, sh);
                f32 alpha = lerp(s.waterOpacity, s.waterOpacity * 0.18f, sh);
                f32 rough = baseRough;
                // Espuma na margem (faixa rasa, quebrada por ruído).
                const f32 band = 1.0f - smoothstep(0.0f, foamW, d);
                const f32 pf = perlin(u * 70.0f, v * 70.0f, 0xF0A1u) * 0.5f + 0.5f + 0.3f * perlin(u * 170.0f, v * 170.0f, 0xF0A2u);
                f32 foamAmt = band * smoothstep(0.45f, 0.7f, pf * 0.8f + band * 0.5f) * foamK;
                // Cristas: estrias alongadas no sentido do vento (ou do fluxo).
                if (crestK > 0.0f) {
                    const Vec2 dir = look.flow ? flow_dir(field, u, v, wind) : wind;
                    const f32 along = u * dir.x + v * dir.y, across = -u * dir.y + v * dir.x;
                    const f32 streak = perlin(along * 18.0f, across * 70.0f, 0xC4E5u) * 0.5f + 0.5f;
                    foamAmt = std::max(foamAmt, smoothstep(0.62f, 0.8f, streak) * crestK * smoothstep(foamW, foamW * 3.0f, d));
                }
                // Base da cachoeira: espuma em volta da queda.
                for (const auto& fs : falls) {
                    const f32 r = (Vec2{u, v} - fs.shore).length();
                    foamAmt = std::max(foamAmt, (1.0f - smoothstep(0.01f, 0.07f, r)) * smoothstep(0.35f, 0.6f, pf) * std::max(0.4f, foamK));
                }
                // Pântano: manchas de lodo boiando.
                if (s.waterType == TerrainWaterType::Swamp) {
                    const f32 patch = smoothstep(0.52f, 0.66f, perlin(u * 13.0f, v * 13.0f, 0x5C0u) * 0.5f + 0.5f
                                                               + 0.25f * perlin(u * 47.0f, v * 47.0f, 0x5C1u));
                    c = Vec3::lerp(c, Vec3{0.06f, 0.09f, 0.025f}, patch);
                    alpha = lerp(alpha, 0.97f, patch);
                    rough = lerp(rough, 0.85f, patch);
                }
                foamAmt = clamp01(foamAmt);
                c = Vec3::lerp(c, Vec3{0.80f, 0.84f, 0.86f}, foamAmt);
                alpha = std::max(alpha, 0.92f * foamAmt);
                rough = lerp(rough, 0.65f, foamAmt);
                if (depth < 0.0f) alpha = 0.0f;   // embaixo do terreno: escondida mesmo
                const usize k = (static_cast<usize>(y) * T + x) * 4;
                (*color)[k] = to_srgb8(c.x);
                (*color)[k + 1] = to_srgb8(c.y);
                (*color)[k + 2] = to_srgb8(c.z);
                (*color)[k + 3] = to_unorm8(alpha);
                (*orm)[k] = 255;
                (*orm)[k + 1] = to_unorm8(std::clamp(rough, 0.03f, 1.0f));
                (*orm)[k + 2] = 0;
                (*orm)[k + 3] = 255;
            }
        });
        Material water;
        water.name = "water";
        water.baseColor = Vec4{1, 1, 1, 1};
        water.metallic = 0.0f;
        water.roughness = 1.0f;
        water.specular = 0.6f;
        water.ior = 1.33f;
        water.alphaMode = AlphaMode::Blend;
        water.authoredBaseColorTexture = true;
        water.baseColorTex = push_texture(a, color, T, T, "Water Color Depth Foam", Wrap::Clamp, true);
        water.metallicRoughnessTex = push_texture(a, orm, T, T, "Water Roughness", Wrap::Clamp);
        constexpr u32 R = 128;
        water.normalTex = push_texture(a, ripple_tile(R), R, R, "Water Ripples", Wrap::Repeat);
        const f32 rep = std::clamp(std::round(3.0f / look.wavelength), 8.0f, 160.0f);
        water.normalTex.scale = Vec2{rep, rep};
        water.normalScale = look.ripple * (0.4f + 0.6f * drive);
        a.materials.push_back(std::move(water));

        // --- Cachoeira: cortina d'água e névoa ------------------------------------------
        if (!falls.empty()) {
            const i32 curtainMat = static_cast<i32>(a.materials.size());
            constexpr u32 CW = 64, CH = 256;
            auto streaks = std::make_shared<std::vector<u8>>(static_cast<usize>(CW) * CH * 4);
            for (u32 y = 0; y < CH; ++y)
                for (u32 x = 0; x < CW; ++x) {
                    const f32 u = static_cast<f32>(x) / CW, v = static_cast<f32>(y) / CH;
                    const f32 st = perlin(u * 9.0f, v * 1.5f, 0xCA5Cu, 9) * 0.5f + 0.5f + 0.35f * perlin(u * 23.0f, v * 4.0f, 0xCA5Du, 23);
                    const f32 edge = smoothstep(0.0f, 0.18f, u) * smoothstep(0.0f, 0.18f, 1.0f - u);
                    const f32 white = smoothstep(0.45f, 0.85f, st);
                    const Vec3 col = Vec3::lerp(shallow, Vec3{0.85f, 0.9f, 0.92f}, 0.45f + 0.55f * white);
                    u8* p = &(*streaks)[(static_cast<usize>(y) * CW + x) * 4];
                    p[0] = to_srgb8(col.x); p[1] = to_srgb8(col.y); p[2] = to_srgb8(col.z);
                    p[3] = to_unorm8(edge * (0.45f + 0.5f * white) * smoothstep(0.0f, 0.06f, v));
                }
            Material curtain;
            curtain.name = "waterfall";
            curtain.baseColor = Vec4{1, 1, 1, 1};
            curtain.metallic = 0.0f;
            curtain.roughness = 0.25f;
            curtain.alphaMode = AlphaMode::Blend;
            curtain.doubleSided = true;
            curtain.authoredBaseColorTexture = true;
            curtain.baseColorTex = push_texture(a, streaks, CW, CH, "Waterfall Streaks", Wrap::Clamp, true);
            a.materials.push_back(std::move(curtain));
            const i32 mistMat = static_cast<i32>(a.materials.size());
            constexpr u32 MS = 128;
            auto puff = std::make_shared<std::vector<u8>>(static_cast<usize>(MS) * MS * 4);
            for (u32 y = 0; y < MS; ++y)
                for (u32 x = 0; x < MS; ++x) {
                    const f32 dx = (static_cast<f32>(x) + 0.5f) / MS * 2.0f - 1.0f, dy = (static_cast<f32>(y) + 0.5f) / MS * 2.0f - 1.0f;
                    const f32 r2 = std::min(1.0f, dx * dx + dy * dy);
                    const f32 n = perlin(dx * 3.0f, dy * 3.0f, 0x3157u) * 0.5f + 0.5f;
                    u8* p = &(*puff)[(static_cast<usize>(y) * MS + x) * 4];
                    p[0] = p[1] = p[2] = 245;
                    p[3] = to_unorm8((1.0f - r2) * (1.0f - r2) * (0.55f + 0.45f * n));
                }
            Material mist;
            mist.name = "waterfall mist";
            mist.baseColor = Vec4{1, 1, 1, 0.35f + 0.45f * s.flowSpeed};
            mist.metallic = 0.0f;
            mist.roughness = 1.0f;
            mist.unlit = true;
            mist.alphaMode = AlphaMode::Blend;
            mist.doubleSided = true;
            mist.authoredBaseColorTexture = true;
            mist.baseColorTex = push_texture(a, puff, MS, MS, "Waterfall Mist", Wrap::Clamp, true);
            a.materials.push_back(std::move(mist));

            Mesh mesh;
            mesh.name = "waterfall";
            for (const auto& fs : falls) {
                // Cortina: do alto até a margem, colada na encosta (um pouco para fora).
                Primitive c;
                constexpr u32 K = 14;
                const Vec2 dirUv = (fs.shore - fs.top).length() > 1e-5f ? (fs.shore - fs.top) * (1.0f / (fs.shore - fs.top).length()) : Vec2{1, 0};
                const Vec3 out{dirUv.x, 0.0f, dirUv.y};
                const Vec3 side{-dirUv.y, 0.0f, dirUv.x};
                const f32 width = 0.045f * size, lift = 0.006f * size;
                for (u32 k = 0; k <= K; ++k) {
                    const f32 t = static_cast<f32>(k) / K;
                    const Vec2 p = fs.top + (fs.shore - fs.top) * t;
                    const f32 yv = std::max(field.at(p.x, p.y) * s.maxHeight, level) + lift * 0.3f;
                    const Vec3 center{(p.x - 0.5f) * size, yv, (p.y - 0.5f) * size};
                    const Vec3 base = center + out * lift;
                    c.positions.push_back(base - side * (width * 0.5f));
                    c.positions.push_back(base + side * (width * 0.5f));
                    c.normals.push_back(out);
                    c.normals.push_back(out);
                    c.uv0.push_back(Vec2{0.0f, t});
                    c.uv0.push_back(Vec2{1.0f, t});
                }
                for (u32 k = 0; k < K; ++k) {
                    const u32 i0 = k * 2;
                    c.indices.insert(c.indices.end(), {i0, i0 + 1, i0 + 2, i0 + 1, i0 + 3, i0 + 2});
                }
                c.material = curtainMat;
                for (const Vec3& p : c.positions) c.bounds.add(p);
                mesh.primitives.push_back(std::move(c));
                // Névoa: três planos cruzados na base.
                Primitive m;
                const Vec3 foot{(fs.shore.x - 0.5f) * size, level, (fs.shore.y - 0.5f) * size};
                const f32 mw = 0.10f * size, mh = 0.07f * size;
                for (u32 q = 0; q < 3; ++q) {
                    const f32 ang = static_cast<f32>(q) * (kPi / 3.0f);
                    const Vec3 ax{std::cos(ang), 0.0f, std::sin(ang)};
                    const Vec3 nrm{-ax.z, 0.0f, ax.x};
                    const u32 b0 = static_cast<u32>(m.positions.size());
                    m.positions.push_back(foot - ax * (mw * 0.5f) + Vec3{0, -mh * 0.15f, 0});
                    m.positions.push_back(foot + ax * (mw * 0.5f) + Vec3{0, -mh * 0.15f, 0});
                    m.positions.push_back(foot - ax * (mw * 0.5f) + Vec3{0, mh * 0.85f, 0});
                    m.positions.push_back(foot + ax * (mw * 0.5f) + Vec3{0, mh * 0.85f, 0});
                    for (u32 r = 0; r < 4; ++r) m.normals.push_back(nrm);
                    m.uv0.insert(m.uv0.end(), {Vec2{0, 1}, Vec2{1, 1}, Vec2{0, 0}, Vec2{1, 0}});
                    m.indices.insert(m.indices.end(), {b0, b0 + 1, b0 + 2, b0 + 1, b0 + 3, b0 + 2});
                }
                m.material = mistMat;
                for (const Vec3& p : m.positions) m.bounds.add(p);
                mesh.primitives.push_back(std::move(m));
            }
            for (const auto& p : mesh.primitives) {
                mesh.bounds.add(p.bounds.min);
                mesh.bounds.add(p.bounds.max);
            }
            a.meshes.push_back(std::move(mesh));
            Node node;
            node.name = "waterfall";
            node.mesh = static_cast<i32>(a.meshes.size() - 1);
            a.nodes.push_back(std::move(node));
            a.roots.push_back(static_cast<i32>(a.nodes.size() - 1));
        }
    }

    // --- Malha da água ------------------------------------------------------------------
    Primitive w;
    const usize count = static_cast<usize>(G) * G;
    w.positions.resize(count);
    w.normals.assign(count, Vec3{0, 1, 0});
    w.uv0.resize(count);
    std::vector<f32> att(count);
    std::vector<Vec2> dir(count);
    std::vector<u8> above(count);
    const f32 inv = 1.0f / static_cast<f32>(G - 1);
    for (u32 j = 0; j < G; ++j)
        for (u32 i = 0; i < G; ++i) {
            const usize k = static_cast<usize>(j) * G + i;
            const f32 u = static_cast<f32>(i) * inv, v = static_cast<f32>(j) * inv;
            w.positions[k] = Vec3{(u - 0.5f) * size, level, (v - 0.5f) * size};
            w.uv0[k] = Vec2{u, v};
            const f32 ground = field.at(u, v) * s.maxHeight;
            const f32 depth = level - ground;
            // A onda morre no raso (não fura a praia).
            att[k] = 0.15f + 0.85f * smoothstep(0.0f, 0.06f * s.maxHeight, depth);
            dir[k] = look.flow ? flow_dir(field, u, v, wind) : wind;
            above[k] = ground > level + 3.0f * ampSum + cell * 0.05f ? 1 : 0;
        }
    // Alvos de morph: por onda, A (peso cos ωt) e B (peso sen ωt). Gerstner:
    // y = a·cos(θ − ωt), xz = −Q·a·d·sen(θ − ωt); normal linearizada.
    for (const Wave& wave : waves) {
        MorphTarget A, B;
        A.positions.resize(count); A.normals.resize(count);
        B.positions.resize(count); B.normals.resize(count);
        const f32 ct = std::cos(wave.turn), st = std::sin(wave.turn);
        for (usize k = 0; k < count; ++k) {
            const Vec2 d0 = dir[k];
            const Vec2 d{d0.x * ct - d0.y * st, d0.x * st + d0.y * ct};
            const Vec3& p = w.positions[k];
            const f32 th = wave.k * (d.x * p.x + d.y * p.z) + wave.phase;
            const f32 amp = wave.amp * att[k];
            const f32 c = std::cos(th), sn = std::sin(th);
            const f32 q = look.choppy;
            A.positions[k] = Vec3{-q * amp * d.x * sn, amp * c, -q * amp * d.y * sn};
            B.positions[k] = Vec3{q * amp * d.x * c, amp * sn, q * amp * d.y * c};
            const f32 ak = amp * wave.k;
            A.normals[k] = Vec3{ak * d.x * sn, 0.0f, ak * d.y * sn};
            B.normals[k] = Vec3{-ak * d.x * c, 0.0f, -ak * d.y * c};
        }
        w.morphTargets.push_back(std::move(A));
        w.morphTargets.push_back(std::move(B));
    }
    w.indices.reserve(static_cast<usize>(G - 1) * (G - 1) * 6);
    for (u32 j = 0; j + 1 < G; ++j)
        for (u32 i = 0; i + 1 < G; ++i) {
            const u32 q0 = j * G + i, q1 = q0 + 1, q2 = q0 + G, q3 = q2 + 1;
            // Terreno bem acima da água nos quatro cantos: sem triângulo (menos pintura escondida).
            if (above[q0] && above[q1] && above[q2] && above[q3]) continue;
            w.indices.insert(w.indices.end(), {q0, q2, q1, q1, q2, q3});
        }
    if (w.indices.empty()) return;   // nível abaixo do terreno inteiro: sem água
    w.material = waterMat;
    for (const Vec3& p : w.positions) {
        w.bounds.add(p + Vec3{0, ampSum * 1.2f, 0});
        w.bounds.add(p - Vec3{0, ampSum * 1.2f, 0});
    }
    Mesh mesh;
    mesh.name = "water";
    mesh.bounds = w.bounds;
    for (usize i = 0; i < waves.size(); ++i) { mesh.morphWeights.push_back(1.0f); mesh.morphWeights.push_back(0.0f); }
    mesh.primitives.push_back(std::move(w));
    a.meshes.push_back(std::move(mesh));
    Node node;
    node.name = "water";
    node.mesh = static_cast<i32>(a.meshes.size() - 1);
    a.nodes.push_back(std::move(node));
    const i32 waterNode = static_cast<i32>(a.nodes.size() - 1);
    a.roots.push_back(waterNode);
    // Clipe "Ondas": pesos cos/sen por onda num período; repete sem emenda.
    if (!waves.empty()) {
        Animation anim;
        anim.name = "Ondas";
        anim.duration = period;
        AnimSampler smp;
        smp.interpolation = AnimInterp::Linear;
        smp.components = static_cast<u32>(waves.size() * 2);
        constexpr u32 K = 60;
        for (u32 k = 0; k <= K; ++k) {
            const f32 t = period * static_cast<f32>(k) / static_cast<f32>(K);
            smp.times.push_back(t);
            for (const Wave& wave : waves) {
                smp.values.push_back(std::cos(wave.omega * t));
                smp.values.push_back(std::sin(wave.omega * t));
            }
        }
        anim.samplers.push_back(std::move(smp));
        AnimChannel ch;
        ch.node = waterNode;
        ch.path = AnimPath::Weights;
        ch.sampler = 0;
        anim.channels.push_back(ch);
        a.animations.push_back(std::move(anim));
    }
}

/// Micro-relevo do normal de detalhe (F3): duas oitavas na escala de poucos
/// texels do assado (o máximo de detalhe que a textura guarda sem serrilhar).
Vec3 detail_perturb(f32 u, f32 v, u32 T) noexcept {
    const f32 f1 = static_cast<f32>(T) / 5.0f, f2 = static_cast<f32>(T) / 11.0f;
    auto grad = [&](f32 f, u32 seed, f32& gx, f32& gz) {
        constexpr f32 e = 0.3f;
        gx = (perlin(u * f + e, v * f, seed) - perlin(u * f - e, v * f, seed)) / (2.0f * e);
        gz = (perlin(u * f, v * f + e, seed) - perlin(u * f, v * f - e, seed)) / (2.0f * e);
    };
    f32 ax = 0, az = 0, bx = 0, bz = 0;
    grad(f1, 0xDE7Au, ax, az);
    grad(f2, 0xDE7Bu, bx, bz);
    return Vec3{-(ax * 0.55f + bx * 0.45f), 0.0f, -(az * 0.55f + bz * 0.45f)};
}

/// Cáusticas (F5): rede de linhas claras de dois ruídos (|a + b| perto de zero).
f32 caustic_at(f32 x, f32 z) noexcept {
    const f32 a = perlin(x, z, 0xCA01u), b = perlin(x * 1.31f + 4.1f, z * 1.27f + 2.3f, 0xCA02u);
    const f32 l = 1.0f - std::min(1.0f, std::fabs(a + b) * 3.2f);
    return l * l * l * l;
}

} // namespace

bool terrain_paint(TerrainSpec& s, u32 slot, bool erase, const f32* uv, u32 count, f32 radius, f32 strength, f32 softness) {
    if (!uv || count == 0 || slot >= kTerrainSlots) return false;
    radius = std::clamp(finite_or(radius, 0.05f), 0.005f, 0.5f);
    strength = clamp01(finite_or(strength, 0.5f));
    softness = clamp01(finite_or(softness, 0.5f));
    if (strength <= 0.0f) return false;
    constexpr u32 S = kTerrainPaintSize;
    constexpr usize cells = static_cast<usize>(S) * S;
    auto& layer = s.paint[slot];
    if (layer.size() != cells) {
        if (erase) return false;   // nada pintado nesta camada
        layer.assign(cells, 0);
    }
    std::vector<Vec2> dabs;
    for (u32 i = 0; i < count; ++i) {
        const Vec2 p{finite_or(uv[i * 2], -1.0f), finite_or(uv[i * 2 + 1], -1.0f)};
        if (!dabs.empty()) {
            const Vec2 a = dabs.back();
            const f32 len = (p - a).length();
            const u32 steps = std::min(256u, static_cast<u32>(len / (radius * 0.25f)));
            for (u32 k = 1; k < steps; ++k) dabs.push_back(a + (p - a) * (static_cast<f32>(k) / static_cast<f32>(steps)));
        }
        dabs.push_back(p);
    }
    const f32 inv = 1.0f / static_cast<f32>(S - 1);
    bool changed = false;
    for (const Vec2& d : dabs) {
        if (d.x < -radius || d.y < -radius || d.x > 1.0f + radius || d.y > 1.0f + radius) continue;
        const i32 x0 = std::max(0, static_cast<i32>(std::floor((d.x - radius) / inv)));
        const i32 x1 = std::min(static_cast<i32>(S) - 1, static_cast<i32>(std::ceil((d.x + radius) / inv)));
        const i32 y0 = std::max(0, static_cast<i32>(std::floor((d.y - radius) / inv)));
        const i32 y1 = std::min(static_cast<i32>(S) - 1, static_cast<i32>(std::ceil((d.y + radius) / inv)));
        for (i32 y = y0; y <= y1; ++y)
            for (i32 x = x0; x <= x1; ++x) {
                const f32 dx = static_cast<f32>(x) * inv - d.x, dy = static_cast<f32>(y) * inv - d.y;
                const f32 r = std::sqrt(dx * dx + dy * dy) / radius;
                if (r >= 1.0f) continue;
                // Suavidade 0 = borda dura (cheio até o raio); 1 = cai desde o centro.
                const f32 edge = 1.0f - smoothstep(1.0f - softness, 1.0f, r);
                const f32 amount = edge * strength * 80.0f;
                if (amount <= 0.0f) continue;
                const usize k = static_cast<usize>(y) * S + static_cast<usize>(x);
                const f32 next = std::clamp(static_cast<f32>(layer[k]) + (erase ? -amount : amount), 0.0f, 255.0f);
                const u8 nv = static_cast<u8>(next + 0.5f);
                changed = changed || nv != layer[k];
                layer[k] = nv;
                if (erase) continue;
                // As camadas de cima perdem a tinta onde esta foi pintada (a pintada aparece).
                for (u32 up = slot + 1; up < kTerrainSlots; ++up) {
                    auto& other = s.paint[up];
                    if (other.size() != cells || other[k] == 0) continue;
                    const u8 ov = static_cast<u8>(std::clamp(static_cast<f32>(other[k]) - amount, 0.0f, 255.0f) + 0.5f);
                    changed = changed || ov != other[k];
                    other[k] = ov;
                }
            }
    }
    for (auto& l : s.paint)
        if (!l.empty() && std::all_of(l.begin(), l.end(), [](u8 v) { return v == 0; })) l.clear();
    return changed;
}

f32 terrain_displacement_meters(const TerrainSpec& in) noexcept {
    TerrainSpec s = in;
    sanitize_terrain(s);
    // O relevo do material é do tamanho do material: metade de um ladrilho no máximo
    // (pedra de 60 cm não sobe 2 m), e nunca mais que ¼ da altura do terreno.
    const f32 tileMeters = s.size / std::max(s.tiling, 1e-3f);
    return s.displacement * std::min(0.5f * tileMeters, 0.25f * s.maxHeight);
}

ImportResult build_terrain(const TerrainSpec& in, const TerrainPathResolver& resolve, u32 maxTextureSize, u64 memoryBudget,
                           const SceneAsset* reuseTextures, u32 draftTextureSize) {
    TerrainSpec s = in;
    sanitize_terrain(s);
    const u32 N = s.resolution;
    const bool newWater = s.water && s.waterType != TerrainWaterType::Simple;
    const bool displace = s.displacement > 0.0f;
    // Orçamento ANTES de alocar: malha (posição, normal, UV, tangente) + índices + texturas.
    const u64 meshBytes = mesh_bytes(N);
    u32 T = std::min(s.textureSize, maxTextureSize ? std::max(256u, maxTextureSize) : 2048u);
    auto texBytes = [](u32 t) { return static_cast<u64>(t) * t * 4 * 3; };
    // 1.2.0 (F3): malha de detalhe do deslocamento; sem espaço, cai para a grade (fallback).
    u32 M = displace ? detail_mesh_side(N, s.surfaceQuality) : N;
    u64 extraBytes = 0;
    if (newWater) {
        const u64 G = water_grid_side(s.surfaceQuality), WT = water_texture_side(s.surfaceQuality);
        extraBytes = G * G * (48 + 6 * 24) + WT * WT * 8 + 128 * 128 * 4;
    }
    if (memoryBudget) {
        if (meshBytes * 2 > memoryBudget) return {ImportError::TooHeavy, "terreno grande demais para este aparelho", nullptr};
        while (M > N && (mesh_bytes(M) + extraBytes) * 2 > memoryBudget / 2) M = std::max(N, M * 3 / 4);
        const u64 used = (M == N ? meshBytes : mesh_bytes(M)) + extraBytes;
        while (T > 256 && used * 2 + texBytes(T) * 2 > memoryBudget) T /= 2;
    }
    if (draftTextureSize) T = std::min(T, std::max(256u, draftTextureSize));
    std::vector<f32> heights = *base_heights(s, resolve);
    add_delta(s, heights, N);
    // 1.2.0 (F4): cobertura de neve e a espessura dela nas alturas.
    std::vector<f32> snowCover;
    if (s.snow > 0.0f) {
        snowCover = snow_cover(s, heights, N);
        if (s.snowDepth > 0.0f) add_snow_thickness(s, snowCover, heights, N);
    }
    const Field field{&heights, N};

    auto asset = std::make_unique<SceneAsset>();
    asset->sourceName = "terrain";

    // Fontes dos materiais: o assado e o deslocamento leem as mesmas.
    std::array<SlotSource, kTerrainSlots> src;
    bool haveSources = false;
    auto load_sources = [&](std::vector<std::string>& missing) {
        if (haveSources) return;
        slot_sources(s, resolve, maxTextureSize, memoryBudget, src, missing);
        haveSources = true;
    };
    const f32 tile = s.tiling / s.size;

    // --- Malha -------------------------------------------------------------------
    Primitive prim;
    if (!displace) {
        prim.positions.resize(static_cast<usize>(N) * N);
        prim.normals.resize(prim.positions.size());
        prim.uv0.resize(prim.positions.size());
        const f32 inv = 1.0f / static_cast<f32>(N - 1);
        const f32 cell = s.size * inv;
        for (u32 j = 0; j < N; ++j)
            for (u32 i = 0; i < N; ++i) {
                const usize k = static_cast<usize>(j) * N + i;
                const f32 u = static_cast<f32>(i) * inv, v = static_cast<f32>(j) * inv;
                prim.positions[k] = Vec3{(u - 0.5f) * s.size, heights[k] * s.maxHeight, (v - 0.5f) * s.size};
                const f32 hl = heights[static_cast<usize>(j) * N + (i ? i - 1 : i)], hr = heights[static_cast<usize>(j) * N + std::min(i + 1, N - 1)];
                const f32 hu = heights[static_cast<usize>(j ? j - 1 : j) * N + i], hd = heights[static_cast<usize>(std::min(j + 1, N - 1)) * N + i];
                const f32 sx = (i == 0 || i == N - 1) ? 1.0f : 2.0f, sz = (j == 0 || j == N - 1) ? 1.0f : 2.0f;
                const f32 dx = (hr - hl) * s.maxHeight / (sx * cell), dz = (hd - hu) * s.maxHeight / (sz * cell);
                prim.normals[k] = Vec3{-dx, 1.0f, -dz}.normalized();
                prim.uv0[k] = Vec2{u, v};
            }
        prim.indices.reserve(static_cast<usize>(N - 1) * (N - 1) * 6);
        for (u32 j = 0; j + 1 < N; ++j)
            for (u32 i = 0; i + 1 < N; ++i) {
                const u32 a = j * N + i, b = a + 1, c = a + N, d = c + 1;
                // Frente para +Y (anti-horário visto de cima, convenção glTF).
                prim.indices.insert(prim.indices.end(), {a, c, b, b, c, d});
            }
    } else {
        // 1.2.0 (F3) DESLOCAMENTO DE VERDADE: malha M×M (mais fina que a grade
        // conforme a qualidade), cada vértice empurrado ao longo da normal do
        // relevo pela altura dos materiais (mesmos pesos e projeção do assado;
        // triplanar nas encostas) — penhasco com profundidade, não só normal.
        load_sources(asset->missingTextures);
        std::array<HeightMip, kTerrainSlots> mips;
        const f32 texelsPerCell = s.tiling / static_cast<f32>(M - 1);
        for (u32 i = 0; i < kTerrainSlots; ++i) mips[i] = height_mip(*src[i].tex, texelsPerCell * static_cast<f32>(src[i].tex->side));
        const usize count = static_cast<usize>(M) * M;
        prim.positions.resize(count);
        prim.normals.resize(count);
        prim.uv0.resize(count);
        const f32 inv = 1.0f / static_cast<f32>(M - 1);
        const f32 amplitude = terrain_displacement_meters(s);
        parallel_rows(M, [&](u32 j) {
            for (u32 i = 0; i < M; ++i) {
                const usize k = static_cast<usize>(j) * M + i;
                const f32 u = static_cast<f32>(i) * inv, v = static_cast<f32>(j) * inv;
                const f32 h = M == N ? heights[k] : field.at(u, v);
                Vec3 p{(u - 0.5f) * s.size, h * s.maxHeight, (v - 0.5f) * s.size};
                const Vec3 n = relief_normal(field, u, v, s);
                const f32 slope = std::acos(std::clamp(n.y, -1.0f, 1.0f)) * (180.0f / kPi);
                const auto w = layer_weights(s, u, v, h, slope, curvature_at(field, u, v, h, s), jitter_at(u, v));
                f32 lh = 0.0f;
                for (u32 l = 0; l < kTerrainSlots; ++l)
                    if (w[l] > 0.002f) lh += w[l] * layer_height(mips[l], p, n, tile, s.triplanar);
                // A neve cobre o relevo do material; embaixo da água a areia assenta.
                f32 keep = 1.0f;
                if (!snowCover.empty()) keep *= 1.0f - snow_mask_at(s, snowCover, N, u, v);
                p += n * ((lh - 0.5f) * 2.0f * amplitude * keep);
                prim.positions[k] = p;
                prim.uv0[k] = Vec2{u, v};
            }
        });
        // Normais da superfície deslocada (diferenças centrais na grade).
        for (u32 j = 0; j < M; ++j)
            for (u32 i = 0; i < M; ++i) {
                const Vec3& l = prim.positions[static_cast<usize>(j) * M + (i ? i - 1 : i)];
                const Vec3& r = prim.positions[static_cast<usize>(j) * M + std::min(i + 1, M - 1)];
                const Vec3& up = prim.positions[static_cast<usize>(j ? j - 1 : j) * M + i];
                const Vec3& dn = prim.positions[static_cast<usize>(std::min(j + 1, M - 1)) * M + i];
                const Vec3 n = (dn - up).cross(r - l);
                prim.normals[static_cast<usize>(j) * M + i] = n.length() > 1e-12f ? n.normalized() : Vec3{0, 1, 0};
            }
        prim.indices.reserve(static_cast<usize>(M - 1) * (M - 1) * 6);
        for (u32 j = 0; j + 1 < M; ++j)
            for (u32 i = 0; i + 1 < M; ++i) {
                const u32 a = j * M + i, b = a + 1, c = a + M, d = c + 1;
                prim.indices.insert(prim.indices.end(), {a, c, b, b, c, d});
            }
    }
    prim.material = 0;
    for (const Vec3& p : prim.positions) prim.bounds.add(p);

    // --- Texturas ----------------------------------------------------------------
    Material mat;
    mat.name = "terrain";
    mat.baseColor = Vec4{1, 1, 1, 1};
    mat.metallic = 1.0f;
    mat.roughness = 1.0f;
    mat.specular = 0.5f;
    mat.authoredBaseColorTexture = true;
    bool reused = false;
    if (reuseTextures && reuseTextures->materials.size() >= 1 && reuseTextures->sourceName == "terrain") {
        const Material& old = reuseTextures->materials[0];
        // Só as 3 imagens do terreno (as primeiras): a água é refeita abaixo.
        if (old.baseColorTex.valid() && old.normalTex.valid() && old.metallicRoughnessTex.valid()
            && old.baseColorTex.image < 3 && old.normalTex.image < 3 && old.metallicRoughnessTex.image < 3
            && reuseTextures->images.size() >= 3 && reuseTextures->samplers.size() >= 3) {
            asset->samplers.assign(reuseTextures->samplers.begin(), reuseTextures->samplers.begin() + 3);
            for (usize i = 0; i < 3; ++i) {
                const Image& im = reuseTextures->images[i];
                Image copy;
                copy.name = im.name;
                copy.width = im.width; copy.height = im.height; copy.hasAlpha = im.hasAlpha;
                copy.sharedRgba = im.sharedRgba ? im.sharedRgba : std::make_shared<const std::vector<u8>>(im.rgba);
                asset->images.push_back(std::move(copy));
            }
            mat.baseColorTex = old.baseColorTex;
            mat.normalTex = old.normalTex;
            mat.metallicRoughnessTex = old.metallicRoughnessTex;
            mat.occlusionTex = old.occlusionTex;
            reused = true;
        }
    }
    if (!reused) {
        load_sources(asset->missingTextures);
        auto color = std::make_shared<std::vector<u8>>(static_cast<usize>(T) * T * 4);
        auto normal = std::make_shared<std::vector<u8>>(static_cast<usize>(T) * T * 4);
        auto orm = std::make_shared<std::vector<u8>>(static_cast<usize>(T) * T * 4);
        const f32 metallic[kTerrainSlots] = {src[0].tex->metallic, src[1].tex->metallic, src[2].tex->metallic, src[3].tex->metallic};
        const bool painted = any_paint(s);
        const auto snowTex = s.snow > 0.0f ? builtin_material(TerrainMaterialKind::Snow) : nullptr;
        const f32 level = s.seaLevel * s.maxHeight;
        const Vec3 waterDeep = srgb_vec(s.waterColor);
        const WaterLook look = water_look(s.waterType);
        const f32 vis = std::max(1e-4f, s.maxHeight * lerp(0.03f, 0.4f, s.waterClarity) * look.clarity);
        parallel_rows(T, [&](u32 y) {
            for (u32 x = 0; x < T; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(T), v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(T);
                const f32 h = field.at(u, v);
                const Vec3 n = relief_normal(field, u, v, s);
                const f32 slope = std::acos(std::clamp(n.y, -1.0f, 1.0f)) * (180.0f / kPi);
                const f32 cv = curvature_at(field, u, v, h, s);
                const f32 jit = jitter_at(u, v);
                const SlotWeights w = slot_weights(s, h, slope, cv, jit);
                const Vec3 p{(u - 0.5f) * s.size, h * s.maxHeight, (v - 0.5f) * s.size};
                LayerSample acc = sample_layer(*src[0].tex, p, n, tile, s.triplanar, src[0].tint, s.antiTiling);
                f32 metal = metallic[0];
                auto over = [&](u32 slot, f32 t) {
                    if (t <= 0.002f) return;
                    const LayerSample l = sample_layer(*src[slot].tex, p, n, tile, s.triplanar, src[slot].tint, s.antiTiling);
                    acc.color = Vec3::lerp(acc.color, l.color, t);
                    acc.perturb = Vec3::lerp(acc.perturb, l.perturb, t);
                    acc.rough = lerp(acc.rough, l.rough, t);
                    acc.ao = lerp(acc.ao, l.ao, t);
                    metal = lerp(metal, metallic[slot], t);
                };
                over(3, w.shore);
                over(1, w.rock);
                over(2, w.snow);
                // 1.2.0 (F6): camadas pintadas, em ordem, por cima dos pesos automáticos.
                if (painted)
                    for (u32 slot = 0; slot < kTerrainSlots; ++slot) over(slot, paint_weight(s, slot, u, v, h, slope, cv));
                // Oclusão grande dos vales (curvatura côncava).
                const f32 cavity = std::clamp(1.0f + std::min(cv, 0.0f) * 0.45f, 0.55f, 1.0f);
                // 1.2.0 (F4): camada de neve.
                f32 snowAmt = 0.0f;
                if (snowTex) {
                    snowAmt = snow_mask_at(s, snowCover, N, u, v);
                    if (snowAmt > 0.002f) {
                        LayerSample sl = sample_layer(*snowTex, p, n, tile * 1.3f, s.triplanar, Vec3{1, 1, 1}, s.antiTiling);
                        // Neve fina (borda da máscara): a luz atravessa — mais clara, levemente fria, menos oclusão.
                        const f32 thin = clamp01(snowAmt * (1.0f - snowAmt) * 4.0f) * s.snowSubsurface;
                        sl.color = Vec3::lerp(sl.color, Vec3{sl.color.x * 0.94f + 0.03f, sl.color.y * 0.98f + 0.04f, std::min(1.0f, sl.color.z * 1.05f + 0.06f)}, thin);
                        sl.ao = lerp(sl.ao, 1.0f, 0.5f * s.snowSubsurface);
                        // Sombras azuladas: onde a neve fica oculta (vales, oclusão) ela puxa o azul do céu.
                        const f32 shade = clamp01((1.0f - sl.ao * cavity) * 2.2f) * s.snowSubsurface;
                        sl.color = Vec3{sl.color.x * lerp(1.0f, 0.80f, shade), sl.color.y * lerp(1.0f, 0.88f, shade), sl.color.z * lerp(1.0f, 1.04f, shade)};
                        // Cintilação: cristais esparsos bem lisos (brilham quando a luz/câmera pega).
                        const u32 hs = hash3(static_cast<i32>(x), static_cast<i32>(y), 0x5BA2Cu);
                        const f32 sparkle = static_cast<f32>(hs & 0xFFFFu) * (1.0f / 65536.0f) > 1.0f - 0.035f * s.snowSparkle ? 1.0f : 0.0f;
                        sl.rough = lerp(sl.rough * (1.0f - 0.25f * s.snowSparkle), 0.06f, sparkle);
                        sl.color = sl.color * (1.0f + 0.25f * sparkle);
                        // Borda derretida: anel úmido, mais escuro e liso, a rocha aparecendo.
                        const f32 edge = clamp01(snowAmt * (1.0f - snowAmt) * 4.0f) * s.snowMelt;
                        acc.color = acc.color * (1.0f - 0.25f * edge);
                        acc.rough = lerp(acc.rough, acc.rough * 0.6f, edge);
                        acc.color = Vec3::lerp(acc.color, sl.color, snowAmt);
                        acc.perturb = Vec3::lerp(acc.perturb, sl.perturb * 0.6f, snowAmt);
                        acc.rough = lerp(acc.rough, sl.rough, snowAmt);
                        acc.ao = lerp(acc.ao, sl.ao, snowAmt);
                        metal = lerp(metal, 0.0f, snowAmt);
                    }
                }
                // Molhado embaixo da água: mais escuro e mais liso.
                if (s.water && h < s.seaLevel) {
                    const f32 wet = smoothstep(s.seaLevel, s.seaLevel - 0.03f, h);
                    acc.color = acc.color * (1.0f - 0.35f * wet);
                    acc.rough = lerp(acc.rough, acc.rough * 0.55f, wet);
                }
                if (newWater) {
                    const f32 depth = level - h * s.maxHeight;
                    if (depth > 0.0f) {
                        // Cáusticas no fundo raso e névoa submersa (cor da água com a profundidade).
                        const f32 shallowK = std::exp(-depth / (vis * 0.6f));
                        const f32 ca = caustic_at(p.x * 6.0f / std::max(0.05f, s.size * look.wavelength), p.z * 6.0f / std::max(0.05f, s.size * look.wavelength));
                        acc.color = acc.color * (1.0f + 1.2f * s.caustics * ca * shallowK);
                        const f32 fog = 1.0f - std::exp(-depth / vis);
                        acc.color = Vec3::lerp(acc.color, waterDeep * 0.55f, fog * 0.85f);
                    } else if (s.wetShore > 0.0f) {
                        // Areia molhada logo acima da linha d'água (borda com ruído).
                        const f32 band = 0.035f * s.wetShore * s.maxHeight;
                        const f32 jag = perlin(u * 90.0f, v * 90.0f, 0x3E7Au) * 0.35f * band;
                        const f32 wet = (1.0f - smoothstep(0.0f, band, -depth + jag)) * s.wetShore;
                        acc.color = acc.color * (1.0f - 0.32f * wet);
                        acc.rough = lerp(acc.rough, acc.rough * 0.45f, wet);
                    }
                }
                // 1.2.0 (F3) normal de detalhe: micro-relevo somado (menos na neve).
                if (s.detailNormal > 0.0f) acc.perturb += detail_perturb(u, v, T) * (0.22f * s.detailNormal * (1.0f - 0.7f * snowAmt));
                // Normal final no mundo → espaço tangente do terreno (T = +X, cima da imagem = −Z).
                Vec3 pert = acc.perturb - n * acc.perturb.dot(n);
                const Vec3 nw = (n + pert * 0.9f).normalized();
                const Vec3 tx = (Vec3{1, 0, 0} - n * n.x).normalized();
                const Vec3 ty = (Vec3{0, 0, -1} - n * (-n.z)).normalized();
                const f32 ex = nw.dot(tx), ey = nw.dot(ty), ez = nw.dot(n);
                const usize k = (static_cast<usize>(y) * T + x) * 4;
                auto srgb8 = [](f32 c) {
                    c = std::clamp(c, 0.0f, 1.0f);
                    const f32 sv = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
                    return static_cast<u8>(std::clamp(sv, 0.0f, 1.0f) * 255.0f + 0.5f);
                };
                (*color)[k] = srgb8(acc.color.x);
                (*color)[k + 1] = srgb8(acc.color.y);
                (*color)[k + 2] = srgb8(acc.color.z);
                (*color)[k + 3] = 255;
                (*normal)[k] = static_cast<u8>(clamp01(ex * 0.5f + 0.5f) * 255.0f + 0.5f);
                (*normal)[k + 1] = static_cast<u8>(clamp01(ey * 0.5f + 0.5f) * 255.0f + 0.5f);
                (*normal)[k + 2] = static_cast<u8>(clamp01(ez * 0.5f + 0.5f) * 255.0f + 0.5f);
                (*normal)[k + 3] = 255;
                (*orm)[k] = static_cast<u8>(clamp01(acc.ao * cavity) * 255.0f + 0.5f);
                (*orm)[k + 1] = static_cast<u8>(std::clamp(acc.rough, 0.04f, 1.0f) * 255.0f + 0.5f);
                (*orm)[k + 2] = static_cast<u8>(clamp01(metal) * 255.0f + 0.5f);
                (*orm)[k + 3] = 255;
            }
        });
        auto push = [&](std::shared_ptr<std::vector<u8>> px, const char* name) {
            Image im;
            im.name = name;
            im.width = im.height = T;
            im.sharedRgba = std::move(px);
            asset->images.push_back(std::move(im));
            TextureRef ref;
            ref.image = static_cast<i32>(asset->images.size() - 1);
            Sampler smp;
            smp.wrapS = smp.wrapT = Wrap::Clamp;
            ref.sampler = static_cast<i32>(asset->samplers.size());
            asset->samplers.push_back(smp);
            return ref;
        };
        mat.baseColorTex = push(color, "Terrain Base Color");
        mat.normalTex = push(normal, "Terrain Normal");
        mat.metallicRoughnessTex = push(orm, "Terrain Occlusion Roughness Metallic");
        mat.occlusionTex = mat.metallicRoughnessTex;
    }
    asset->materials.push_back(std::move(mat));
    {
        Mesh mesh;
        mesh.name = "terrain";
        mesh.bounds = prim.bounds;
        mesh.primitives.push_back(std::move(prim));
        asset->meshes.push_back(std::move(mesh));
        Node node;
        node.name = "terrain";
        node.mesh = 0;
        asset->nodes.push_back(std::move(node));
        asset->roots.push_back(0);
    }
    // --- Água ----------------------------------------------------------------------
    if (newWater) {
        // 1.2.0 (F5): os tipos novos.
        add_water_surface(*asset, s, field);
    } else if (s.water) {
        Material water;
        water.name = "water";
        water.baseColor = Vec4{srgb_to_linear(s.waterColor.x), srgb_to_linear(s.waterColor.y), srgb_to_linear(s.waterColor.z), s.waterOpacity};
        water.metallic = 0.0f;
        // Lisa, mas sem virar espelho branco do estúdio: a cor da água continua lendo.
        water.roughness = 0.12f;
        water.specular = 0.6f;
        water.alphaMode = s.waterOpacity < 0.999f ? AlphaMode::Blend : AlphaMode::Opaque;
        asset->materials.push_back(std::move(water));
        Primitive w;
        const f32 y = s.seaLevel * s.maxHeight, e = s.size * 0.5f;
        w.positions = {{-e, y, -e}, {e, y, -e}, {-e, y, e}, {e, y, e}};
        w.normals.assign(4, Vec3{0, 1, 0});
        w.uv0 = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
        w.indices = {0, 2, 1, 1, 2, 3};
        w.material = 1;
        for (const Vec3& p : w.positions) w.bounds.add(p);
        Mesh mesh;
        mesh.name = "water";
        mesh.bounds = w.bounds;
        mesh.primitives.push_back(std::move(w));
        asset->meshes.push_back(std::move(mesh));
        Node node;
        node.name = "water";
        node.mesh = 1;
        asset->nodes.push_back(std::move(node));
        asset->roots.push_back(1);
    }
    ImportOptions o;
    o.memoryBudget = memoryBudget;
    o.optimize = false;        // grade em ordem de linha: já amigável ao cache de vértices
    o.generateLods = false;
    ImportResult fin = finalize_scene_asset(std::move(asset), o);
    if (fin.ok()) fin.asset->stats.images = static_cast<u32>(fin.asset->images.size());
    return fin;
}

// =============================================================================
// Prévia de cima
// =============================================================================
std::vector<u8> terrain_preview(const TerrainSpec& in, u32 size, const TerrainPathResolver& resolve) {
    TerrainSpec s = in;
    sanitize_terrain(s);
    size = std::clamp(size, 16u, 1024u);
    std::vector<f32> heights = *base_heights(s, resolve);
    add_delta(s, heights, s.resolution);
    std::vector<f32> snowCover;
    if (s.snow > 0.0f) {
        snowCover = snow_cover(s, heights, s.resolution);
        if (s.snowDepth > 0.0f) add_snow_thickness(s, snowCover, heights, s.resolution);
    }
    const Field field{&heights, s.resolution};
    std::array<Vec3, kTerrainSlots> mean{};
    for (u32 i = 0; i < kTerrainSlots; ++i) {
        const auto tex = builtin_material(s.slots[i].kind);
        const Vec3 t{srgb_to_linear(s.slots[i].tint.x), srgb_to_linear(s.slots[i].tint.y), srgb_to_linear(s.slots[i].tint.z)};
        mean[i] = Vec3{tex->mean.x * t.x, tex->mean.y * t.y, tex->mean.z * t.z};
    }
    const Vec3 light = Vec3{-0.5f, 0.75f, -0.45f}.normalized();
    const Vec3 water{srgb_to_linear(s.waterColor.x), srgb_to_linear(s.waterColor.y), srgb_to_linear(s.waterColor.z)};
    const bool painted = any_paint(s);
    const bool newWater = s.water && s.waterType != TerrainWaterType::Simple;
    const Vec3 snowMean = builtin_material(TerrainMaterialKind::Snow)->mean;
    const WaterLook look = water_look(s.waterType);
    const Vec3 shallow = Vec3::lerp(water, srgb_vec(look.shallow), 0.75f);
    const f32 vis = std::max(1e-4f, s.maxHeight * lerp(0.03f, 0.4f, s.waterClarity) * look.clarity);
    std::vector<u8> out(static_cast<usize>(size) * size * 4);
    for (u32 y = 0; y < size; ++y)
        for (u32 x = 0; x < size; ++x) {
            const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(size), v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(size);
            const f32 h = field.at(u, v);
            const Vec3 n = relief_normal(field, u, v, s);
            const f32 slope = std::acos(std::clamp(n.y, -1.0f, 1.0f)) * (180.0f / kPi);
            const f32 cv = curvature_at(field, u, v, h, s);
            const SlotWeights w = slot_weights(s, h, slope, cv, jitter_at(u, v));
            Vec3 c = mean[0];
            c = Vec3::lerp(c, mean[3], w.shore);
            c = Vec3::lerp(c, mean[1], w.rock);
            c = Vec3::lerp(c, mean[2], w.snow);
            if (painted)
                for (u32 slot = 0; slot < kTerrainSlots; ++slot) c = Vec3::lerp(c, mean[slot], paint_weight(s, slot, u, v, h, slope, cv));
            if (!snowCover.empty()) c = Vec3::lerp(c, snowMean, snow_mask_at(s, snowCover, s.resolution, u, v));
            c = c * (0.35f + 0.85f * std::max(0.0f, n.dot(light)));
            if (newWater) {
                const f32 depth = (s.seaLevel - h) * s.maxHeight;
                if (depth > 0.0f) {
                    const f32 sh = std::exp(-depth / vis);
                    c = Vec3::lerp(c, Vec3::lerp(water, shallow, sh), std::clamp(lerp(s.waterOpacity, s.waterOpacity * 0.18f, sh) + 0.15f, 0.0f, 0.95f));
                }
            } else if (s.water && h < s.seaLevel) {
                c = Vec3::lerp(c, water, std::clamp(s.waterOpacity + (s.seaLevel - h) * 2.0f, 0.0f, 0.95f));
            }
            if (s.blend && s.blendMask == TerrainBlendMask::Painted) {
                const f32 m = sample_mask(s.mask, u, v);
                c = Vec3::lerp(c, Vec3{0.9f, 0.1f, 0.12f}, m * 0.55f);
            }
            u8* p = &out[(static_cast<usize>(y) * size + x) * 4];
            for (u32 k = 0; k < 3; ++k) {
                f32 lin = std::clamp((&c.x)[k], 0.0f, 1.0f);
                const f32 sv = lin <= 0.0031308f ? lin * 12.92f : 1.055f * std::pow(lin, 1.0f / 2.4f) - 0.055f;
                p[k] = static_cast<u8>(std::clamp(sv, 0.0f, 1.0f) * 255.0f + 0.5f);
            }
            p[3] = 255;
        }
    return out;
}

// =============================================================================
// Mapas de altura
// =============================================================================
bool encode_terrain_heightmap(const std::vector<f32>& heights, u32 side, TerrainHeightmapFormat format, std::vector<u8>& out) {
    if (side < 2 || heights.size() != static_cast<usize>(side) * side) return false;
    out.clear();
    auto sample16 = [&](usize i) { return static_cast<u16>(clamp01(heights[i]) * 65535.0f + 0.5f); };
    if (format == TerrainHeightmapFormat::Raw16) {
        out.resize(heights.size() * 2);
        for (usize i = 0; i < heights.size(); ++i) {
            const u16 v = sample16(i);
            out[i * 2] = static_cast<u8>(v & 0xFF);
            out[i * 2 + 1] = static_cast<u8>(v >> 8);
        }
        return true;
    }
    // PNG cinza 16 bits (big-endian), filtro 0 por linha.
    const usize row = static_cast<usize>(side) * 2 + 1;
    std::vector<u8> raw(row * side);
    for (u32 y = 0; y < side; ++y) {
        raw[y * row] = 0;
        for (u32 x = 0; x < side; ++x) {
            const u16 v = sample16(static_cast<usize>(y) * side + x);
            raw[y * row + 1 + x * 2] = static_cast<u8>(v >> 8);
            raw[y * row + 2 + x * 2] = static_cast<u8>(v & 0xFF);
        }
    }
    auto be32 = [&](u32 v) {
        out.push_back(static_cast<u8>(v >> 24)); out.push_back(static_cast<u8>(v >> 16));
        out.push_back(static_cast<u8>(v >> 8)); out.push_back(static_cast<u8>(v));
    };
    auto chunk = [&](const char type[4], const u8* data, usize n) {
        be32(static_cast<u32>(n));
        const usize start = out.size();
        out.insert(out.end(), type, type + 4);
        if (n) out.insert(out.end(), data, data + n);
        be32(crc32_update(0, out.data() + start, n + 4));
    };
    static constexpr u8 sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    out.insert(out.end(), sig, sig + 8);
    const u8 ihdr[13] = {static_cast<u8>(side >> 24), static_cast<u8>(side >> 16), static_cast<u8>(side >> 8), static_cast<u8>(side),
                         static_cast<u8>(side >> 24), static_cast<u8>(side >> 16), static_cast<u8>(side >> 8), static_cast<u8>(side),
                         16, 0, 0, 0, 0};
    chunk("IHDR", ihdr, 13);
    std::vector<u8> z;
    zlib_compress(raw.data(), raw.size(), z);
    chunk("IDAT", z.data(), z.size());
    chunk("IEND", nullptr, 0);
    return true;
}

bool decode_terrain_heightmap(const std::vector<u8>& bytes, std::vector<f32>& heights, u32& side) {
    heights.clear();
    side = 0;
    if (bytes.size() < 8) return false;
    // 1.2.0 (F8): OpenEXR em ponto flutuante — a encosta sem os degraus do 8/16 bits.
    // O canal R (ou Y) vai do mínimo ao máximo do arquivo para 0..1, a faixa do PNG16
    // (a altura em metros continua no "altura máxima" do terreno).
    if (bytes[0] == 0x76 && bytes[1] == 0x2f && bytes[2] == 0x31 && bytes[3] == 0x01) {
        const HdriDecode d = decode_hdri_detailed(bytes.data(), bytes.size(), 1.0f, 512ull << 20);
        if (d.status != HdriStatus::Ok || !d.pixels) return false;
        const HdriPixels& p = *d.pixels;
        if (p.width < 2 || p.height < 2 || static_cast<u64>(p.width) * p.height > 4096ull * 4096ull) return false;
        const u32 S = std::min(p.width, p.height);
        const u32 ox = (p.width - S) / 2, oy = (p.height - S) / 2;
        heights.resize(static_cast<usize>(S) * S);
        f32 lo = std::numeric_limits<f32>::max(), hi = std::numeric_limits<f32>::lowest();
        for (u32 y = 0; y < S; ++y)
            for (u32 x = 0; x < S; ++x) {
                f32 v = p.rgb[(static_cast<usize>(y + oy) * p.width + x + ox) * 3];
                if (!std::isfinite(v)) v = 0.0f;
                heights[static_cast<usize>(y) * S + x] = v;
                lo = std::min(lo, v);
                hi = std::max(hi, v);
            }
        const f32 span = hi - lo;
        for (f32& h : heights) h = span > 1e-12f ? (h - lo) / span : 0.0f;
        side = S;
        return true;
    }
    int w = 0, h = 0, comp = 0;
    if (bytes.size() < (1u << 30) && stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp)) {
        if (w < 2 || h < 2 || static_cast<u64>(w) * h > 4096ull * 4096ull) return false;
        stbi_us* px = stbi_load_16_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &comp, 1);
        if (!px) return false;
        // Não quadrado: o quadrado central do menor lado (o terreno é quadrado).
        const u32 S = static_cast<u32>(std::min(w, h));
        const u32 ox = (static_cast<u32>(w) - S) / 2, oy = (static_cast<u32>(h) - S) / 2;
        heights.resize(static_cast<usize>(S) * S);
        for (u32 y = 0; y < S; ++y)
            for (u32 x = 0; x < S; ++x)
                heights[static_cast<usize>(y) * S + x] = px[static_cast<usize>(y + oy) * static_cast<u32>(w) + x + ox] * (1.0f / 65535.0f);
        stbi_image_free(px);
        side = S;
        return true;
    }
    // RAW 16 bits little-endian, quadrado.
    if (bytes.size() % 2) return false;
    const u64 count = bytes.size() / 2;
    const u32 S = static_cast<u32>(std::lround(std::sqrt(static_cast<f64>(count))));
    if (S < 2 || static_cast<u64>(S) * S != count || S > 8192) return false;
    heights.resize(count);
    for (u64 i = 0; i < count; ++i) heights[i] = static_cast<f32>(bytes[i * 2] | (bytes[i * 2 + 1] << 8)) * (1.0f / 65535.0f);
    side = S;
    return true;
}

bool load_terrain_heightmap(const std::string& path, std::vector<f32>& heights, u32& side) {
    std::vector<u8> bytes;
    if (path.empty() || !fileio::read_all(path, bytes, 160u << 20)) return false;
    return decode_terrain_heightmap(bytes, heights, side);
}

} // namespace aurea::scene3d
