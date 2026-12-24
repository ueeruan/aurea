// =============================================================================
//  Aurea / text / Text.cpp
// =============================================================================
#include "aurea/text/Text.hpp"
#include "aurea/text/TextOutline.hpp"

#include "aurea/core/Log.hpp"
#include "aurea/timeline/Layer.hpp"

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
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"
#if defined(_MSC_VER)
    #pragma warning(pop)
#elif defined(__clang__)
    #pragma clang diagnostic pop
#elif defined(__GNUC__)
    #pragma GCC diagnostic pop
#endif

#include "aurea/text/FontManager.hpp"

#include "hb.h"
#include "hb-ot.h"

#include <algorithm>
#include <chrono>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace aurea::text {

namespace {
/// Número único por fonte carregada (nunca reaproveitado no processo).
std::atomic<u64> g_fontSerial{1};
} // namespace

struct Font::Impl {
    // Chave das entradas do atlas de glifos. Antes era o endereço do Impl:
    // uma fonte solta (cache limpo, fonte importada removida) e outra
    // alocada no mesmo endereço herdavam os glifos da anterior — inclusive
    // entradas vazias (w = 0), e as letras sumiam até trocar de fonte.
    const u64 serial = g_fontSerial.fetch_add(1, std::memory_order_relaxed);
    std::vector<u8> data;
    stbtt_fontinfo info{};
    int ascent = 0, descent = 0, lineGap = 0;
    // HarfBuzz sobre os MESMOS bytes (o shaping: kerning GPOS, ligaduras,
    // formas contextuais do árabe, marcas). Escala = unidades da fonte.
    hb_blob_t* blob = nullptr;
    hb_face_t* face = nullptr;
    hb_font_t* hb = nullptr;
    ~Impl() {
        if (hb) hb_font_destroy(hb);
        if (face) hb_face_destroy(face);
        if (blob) hb_blob_destroy(blob);
    }
};

Font::~Font() = default;

usize Font::memory_bytes() const noexcept { return impl_ ? impl_->data.size() : 0; }

namespace {
/// Zeros depois do arquivo: as contas de 16 bits do stb (endereço de tabela mais
/// índice de glifo, pontos e flags de um contorno) nunca passam disto. Uma fonte
/// cortada (download pela metade) lia além do buffer e fechava o app.
constexpr usize kFontGuard = 640u << 10;

/// O diretório cabe no arquivo e as tabelas que o stb lê começam dentro dele.
bool sfnt_readable(const std::vector<u8>& d, usize size, int offset) {
    const auto u16at = [&](usize p) { return static_cast<u32>(d[p] << 8 | d[p + 1]); };
    const auto u32at = [&](usize p) { return u16at(p) << 16 | u16at(p + 2); };
    if (offset < 0 || static_cast<usize>(offset) + 12 > size) return false;
    const usize dir = static_cast<usize>(offset) + 12, tables = u16at(static_cast<usize>(offset) + 4);
    if (dir + tables * 16 > size) return false;
    for (usize i = 0; i < tables; ++i) {
        const char* tag = reinterpret_cast<const char*>(d.data() + dir + i * 16);
        if (u32at(dir + i * 16 + 8) < size) continue;
        for (const char* used : {"cmap", "head", "hhea", "hmtx", "maxp", "loca", "glyf", "CFF ", "kern", "GPOS"})
            if (std::memcmp(tag, used, 4) == 0) return false;
    }
    return true;
}

/// O mapa de caracteres escolhido pelo stb cabe no arquivo e as medidas dão escala.
bool font_usable(const stbtt_fontinfo& info, const std::vector<u8>& d, usize size) {
    const u32 map = static_cast<u32>(info.index_map);
    if (map >= size) return false;
    const u32 format = static_cast<u32>(d[map] << 8 | d[map + 1]);
    if (format == 12 || format == 13) {
        const u64 groups = static_cast<u64>(d[map + 12]) << 24 | static_cast<u64>(d[map + 13]) << 16 | static_cast<u64>(d[map + 14]) << 8 | d[map + 15];
        if (map + 16 + groups * 12 > size) return false;
    }
    // Divisores de stbtt_ScaleForPixelHeight e stbtt_ScaleForMappingEmToPixels.
    const f32 height = stbtt_ScaleForPixelHeight(&info, 1.0f), em = stbtt_ScaleForMappingEmToPixels(&info, 1.0f);
    return std::isfinite(height) && std::isfinite(em);
}
} // namespace

std::shared_ptr<const Font> Font::load(const std::string& path) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return nullptr;
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > (1l << 30)) {
        std::fclose(f);
        return nullptr;
    }
    auto impl = std::make_unique<Impl>();
    const usize bytes = static_cast<usize>(size);
    impl->data.resize(bytes + kFontGuard);
    const usize got = std::fread(impl->data.data(), 1, bytes, f);
    std::fclose(f);
    if (got != bytes) return nullptr;
    const int offset = stbtt_GetFontOffsetForIndex(impl->data.data(), 0);
    if (!sfnt_readable(impl->data, bytes, offset)) return nullptr;
    impl->info.aurea_size = static_cast<int>(bytes);
    if (!stbtt_InitFont(&impl->info, impl->data.data(), offset) || !font_usable(impl->info, impl->data, bytes)) return nullptr;
    stbtt_GetFontVMetrics(&impl->info, &impl->ascent, &impl->descent, &impl->lineGap);
    impl->blob = hb_blob_create(reinterpret_cast<const char*>(impl->data.data()), static_cast<unsigned>(bytes),
                                HB_MEMORY_MODE_READONLY, nullptr, nullptr);
    impl->face = hb_face_create(impl->blob, 0);
    impl->hb = hb_font_create(impl->face);
    const unsigned upem = hb_face_get_upem(impl->face);
    hb_font_set_scale(impl->hb, static_cast<int>(upem), static_cast<int>(upem));
    auto font = std::shared_ptr<Font>(new Font());
    font->sourcePath_ = path;
    font->impl_ = std::move(impl);
    // Identidade pelos BYTES (uma passada na carga): o cache de geometria não
    // pode depender do endereço do objeto, que o alocador reaproveita.
    u64 h = 1469598103934665603ull;
    for (usize i = 0; i < bytes; ++i) {
        h ^= font->impl_->data[i];
        h *= 1099511628211ull;
    }
    font->contentId_ = h ? h : 1ull;
    return font;
}

namespace {

/// Distância euclidiana exata ao quadrado, 1D (Felzenszwalb & Huttenlocher).
void edt_1d(const f32* f, int n, f32* d, int* v, f32* z) {
    int k = 0;
    v[0] = 0;
    z[0] = -1e20f;
    z[1] = 1e20f;
    for (int q = 1; q < n; ++q) {
        f32 s = ((f[q] + static_cast<f32>(q * q)) - (f[v[k]] + static_cast<f32>(v[k] * v[k]))) / static_cast<f32>(2 * q - 2 * v[k]);
        while (k > 0 && s <= z[k]) {
            --k;
            s = ((f[q] + static_cast<f32>(q * q)) - (f[v[k]] + static_cast<f32>(v[k] * v[k]))) / static_cast<f32>(2 * q - 2 * v[k]);
        }
        ++k;
        v[k] = q;
        z[k] = s;
        z[k + 1] = 1e20f;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[k + 1] < static_cast<f32>(q)) ++k;
        const f32 dq = static_cast<f32>(q - v[k]);
        d[q] = dq * dq + f[v[k]];
    }
}

/// `g`: 0 nas sementes, "infinito" no resto → distância ao quadrado até a semente mais perto.
void edt_2d(std::vector<f32>& g, int w, int h) {
    const int n = std::max(w, h);
    std::vector<f32> f(static_cast<usize>(n)), d(static_cast<usize>(n)), z(static_cast<usize>(n) + 1);
    std::vector<int> v(static_cast<usize>(n));
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y) f[static_cast<usize>(y)] = g[static_cast<usize>(y) * w + x];
        edt_1d(f.data(), h, d.data(), v.data(), z.data());
        for (int y = 0; y < h; ++y) g[static_cast<usize>(y) * w + x] = d[static_cast<usize>(y)];
    }
    for (int y = 0; y < h; ++y) {
        f32* row = g.data() + static_cast<usize>(y) * w;
        std::copy(row, row + w, f.begin());
        edt_1d(f.data(), w, d.data(), v.data(), z.data());
        std::copy(d.begin(), d.begin() + w, row);
    }
}

/// Cobertura do glifo na MESMA grade do SDF do stb (caixa + `padding`).
std::vector<u8> glyph_coverage_grid(const stbtt_fontinfo* info, f32 scale, int glyph, int padding, int w, int h) {
    std::vector<u8> cov(static_cast<usize>(w) * h, 0);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBoxSubpixel(info, glyph, scale, scale, 0.0f, 0.0f, &x0, &y0, &x1, &y1);
    const int gw = x1 - x0, gh = y1 - y0;
    if (gw > 0 && gh > 0 && gw + 2 * padding <= w && gh + 2 * padding <= h) {
        stbtt_MakeGlyphBitmapSubpixel(info, cov.data() + static_cast<usize>(padding) * w + padding, gw, gh, w, scale, scale,
                                      0.0f, 0.0f, glyph);
    }
    return cov;
}

/// Pixels em que o SDF analítico contradiz a cobertura: "borda" no meio do
/// preenchimento (contornos sobrepostos — fontes variáveis e muitas fontes
/// baixadas — deixam a aresta interna no SDF: risco dentro da letra e
/// contorno do stroke no meio dela) ou preenchimento no vazio.
u32 sdf_contradictions(const u8* sdf, const std::vector<u8>& cov, int w, int h, u8 onedge, f32 distScale) {
    u32 bad = 0;
    const f32 margin = distScale * 0.5f;
    for (int y = 1; y + 1 < h; ++y) {
        for (int x = 1; x + 1 < w; ++x) {
            bool full = true, empty = true;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const u8 c = cov[static_cast<usize>(y + dy) * w + x + dx];
                    full = full && c == 255;
                    empty = empty && c == 0;
                }
            const f32 s = static_cast<f32>(sdf[static_cast<usize>(y) * w + x]);
            if ((full && s < onedge + margin) || (empty && s > onedge - margin)) ++bad;
        }
    }
    return bad;
}

/// SDF a partir da cobertura (regra de preenchimento correta mesmo com
/// contornos sobrepostos): EDT exata dos dois lados + borda sub-pixel pela
/// própria cobertura anti-serrilhada.
void sdf_from_coverage(const std::vector<u8>& cov, int w, int h, u8 onedge, f32 distScale, u8* out) {
    constexpr f32 kFar = 1e20f;
    std::vector<f32> toInside(cov.size()), toOutside(cov.size());
    for (usize i = 0; i < cov.size(); ++i) {
        const bool in = cov[i] >= 128;
        toInside[i] = in ? 0.0f : kFar;
        toOutside[i] = in ? kFar : 0.0f;
    }
    edt_2d(toInside, w, h);
    edt_2d(toOutside, w, h);
    for (usize i = 0; i < cov.size(); ++i) {
        f32 s = cov[i] >= 128 ? std::sqrt(toOutside[i]) - 0.5f : -(std::sqrt(toInside[i]) - 0.5f);
        if (cov[i] > 0 && cov[i] < 255) s = static_cast<f32>(cov[i]) / 255.0f - 0.5f;   // borda: fração coberta
        out[i] = static_cast<u8>(std::clamp(static_cast<f32>(onedge) + s * distScale, 0.0f, 255.0f));
    }
}

/// O mesmo campo de stbtt_GetGlyphSDF (mesmas contas, mesma grade), em px da
/// grade e sem quantizar. O stb mede, para CADA pixel, a distância a TODOS os
/// trechos do contorno e o cruzamento com todos eles: pixels × vértices. Numa
/// fonte "grunge" (milhares de vértices por letra) uma palavra nova levava mais
/// de 5 s dentro do quadro, com o projeto preso: a tela inteira parava (ANR).
/// Aqui cada trecho só visita os pixels a até `reach` dele — mais longe que
/// isso o valor de 8 bits já está saturado em 0 ou 255 — e o dentro/fora sai
/// dos cruzamentos da linha, uma vez por linha.
constexpr int kMaxGlyphSide = 8192;   ///< bem acima do atlas (kGlyphAtlasSize)

struct GlyphField {
    int w = 0, h = 0, x0 = 0, y0 = 0;
    std::vector<f32> dist;   // + dentro, − fora; |dist| <= reach
};

bool glyph_field(const stbtt_fontinfo* info, f32 scale, int glyph, int padding, f32 reach, GlyphField& out) {
    if (scale == 0.0f) return false;
    int ix0 = 0, iy0 = 0, ix1 = 0, iy1 = 0;
    stbtt_GetGlyphBitmapBoxSubpixel(info, glyph, scale, scale, 0.0f, 0.0f, &ix0, &iy0, &ix1, &iy1);
    if (ix0 == ix1 || iy0 == iy1) return false;
    ix0 -= padding; iy0 -= padding; ix1 += padding; iy1 += padding;
    const int w = ix1 - ix0, h = iy1 - iy0;
    if (w <= 0 || h <= 0) return false;
    // Caixa absurda (fonte com altura de linha quase zero): o campo pediria gigabytes.
    if (w > kMaxGlyphSide || h > kMaxGlyphSide) return false;
    out.w = w; out.h = h; out.x0 = ix0; out.y0 = iy0;
    out.dist.assign(static_cast<usize>(w) * h, reach);
    stbtt_vertex* verts = nullptr;
    const int count = stbtt_GetGlyphShape(info, glyph, &verts);
    const f32 sxScale = scale, syScale = -scale;
    for (int i = 1; i < count; ++i) {
        const bool line = verts[i].type == STBTT_vline, curve = verts[i].type == STBTT_vcurve;
        if (!line && !curve) continue;
        const f32 x0 = static_cast<f32>(verts[i].x) * sxScale, y0 = static_cast<f32>(verts[i].y) * syScale;
        const f32 px = static_cast<f32>(verts[i - 1].x) * sxScale, py = static_cast<f32>(verts[i - 1].y) * syScale;
        const f32 x1 = curve ? static_cast<f32>(verts[i].cx) * sxScale : px, y1 = curve ? static_cast<f32>(verts[i].cy) * syScale : py;
        const f32 bx0 = std::min(std::min(x0, x1), px), bx1 = std::max(std::max(x0, x1), px);
        const f32 by0 = std::min(std::min(y0, y1), py), by1 = std::max(std::max(y0, y1), py);
        const f32 lineLen = std::sqrt((px - x0) * (px - x0) + (py - y0) * (py - y0));
        if (line && lineLen == 0.0f) continue;
        const f32 invLen = line ? 1.0f / lineLen : 0.0f;
        const f32 ax = x1 - x0, ay = y1 - y0, bx = x0 - 2 * x1 + px, by = y0 - 2 * y1 + py;
        const f32 bb = bx * bx + by * by, aInv = bb != 0.0f ? 1.0f / bb : 0.0f;
        const int cx0 = std::max(0, static_cast<int>(std::floor(bx0 - reach - 0.5f)) - ix0);
        const int cx1 = std::min(w - 1, static_cast<int>(std::ceil(bx1 + reach - 0.5f)) - ix0);
        const int cy0 = std::max(0, static_cast<int>(std::floor(by0 - reach - 0.5f)) - iy0);
        const int cy1 = std::min(h - 1, static_cast<int>(std::ceil(by1 + reach - 0.5f)) - iy0);
        for (int y = cy0; y <= cy1; ++y) {
            const f32 sy = static_cast<f32>(y + iy0) + 0.5f;
            const f32 gy = std::max(0.0f, std::max(by0 - sy, sy - by1));
            f32* row = out.dist.data() + static_cast<usize>(y) * w;
            for (int x = cx0; x <= cx1; ++x) {
                f32 best = row[x];
                const f32 sx = static_cast<f32>(x + ix0) + 0.5f;
                const f32 gx = std::max(0.0f, std::max(bx0 - sx, sx - bx1));
                if (gx * gx + gy * gy >= best * best) continue;   // a caixa inteira já está mais longe
                const f32 mx = x0 - sx, my = y0 - sy;
                f32 d2 = mx * mx + my * my;
                if (d2 < best * best) best = std::sqrt(d2);
                if (line) {
                    const f32 dx = px - x0, dy = py - y0;
                    const f32 d = std::fabs(dx * my - dy * mx) * invLen;
                    if (d < best) {
                        const f32 t = -(mx * dx + my * dy) / (dx * dx + dy * dy);
                        if (t >= 0.0f && t <= 1.0f) best = d;
                    }
                } else {
                    f32 res[3] = {0.0f, 0.0f, 0.0f};
                    int num = 0;
                    if (aInv == 0.0f) {
                        const f32 a = 3 * (ax * bx + ay * by), b = 2 * (ax * ax + ay * ay) + (mx * bx + my * by), c = mx * ax + my * ay;
                        if (a == 0.0f) {
                            if (b != 0.0f) res[num++] = -c / b;
                        } else {
                            const f32 disc = b * b - 4 * a * c;
                            if (disc >= 0.0f) {
                                const f32 root = std::sqrt(disc);
                                res[0] = (-b - root) / (2 * a);
                                res[1] = (-b + root) / (2 * a);
                                num = 2;
                            }
                        }
                    } else {
                        num = stbtt__solve_cubic(3 * (ax * bx + ay * by) * aInv, (2 * (ax * ax + ay * ay) + (mx * bx + my * by)) * aInv,
                                                 (mx * ax + my * ay) * aInv, res);
                    }
                    for (int k = 0; k < num; ++k) {
                        const f32 t = res[k], it = 1.0f - t;
                        if (!(t >= 0.0f && t <= 1.0f)) continue;
                        const f32 qx = it * it * x0 + 2 * t * it * x1 + t * t * px, qy = it * it * y0 + 2 * t * it * y1 + t * t * py;
                        d2 = (qx - sx) * (qx - sx) + (qy - sy) * (qy - sy);
                        if (d2 < best * best) best = std::sqrt(d2);
                    }
                }
                row[x] = best;
            }
        }
    }
    // Dentro/fora: os cruzamentos de cada linha (unidades da fonte), como no
    // stbtt__compute_crossings_x — só que somados uma vez e não por pixel.
    std::vector<std::vector<int>> rows(static_cast<usize>(h));
    for (int i = 1; i < count; ++i) {
        if (verts[i].type != STBTT_vline && verts[i].type != STBTT_vcurve) continue;
        int lo = std::min<int>(verts[i - 1].y, verts[i].y), hi = std::max<int>(verts[i - 1].y, verts[i].y);
        if (verts[i].type == STBTT_vcurve) { lo = std::min<int>(lo, verts[i].cy); hi = std::max<int>(hi, verts[i].cy); }
        if (lo == hi) continue;
        const int a = std::max(0, static_cast<int>(std::floor(static_cast<f32>(hi) * syScale - 0.5f)) - iy0 - 1);
        const int b = std::min(h - 1, static_cast<int>(std::ceil(static_cast<f32>(lo) * syScale - 0.5f)) - iy0 + 1);
        for (int y = a; y <= b; ++y) rows[static_cast<usize>(y)].push_back(i);
    }
    std::vector<int> cross(static_cast<usize>(w) + 1);
    for (int y = 0; y < h; ++y) {
        std::fill(cross.begin(), cross.end(), 0);
        f32 gy = (static_cast<f32>(y + iy0) + 0.5f) / syScale;
        const f32 frac = std::fmod(gy, 1.0f);
        if (frac < 0.01f) gy += 0.01f;
        else if (frac > 0.99f) gy -= 0.01f;
        // Soma `sign` em todo pixel cujo x (unidades da fonte) passa de `at`.
        const auto hit = [&](f32 at, int sign) {
            int k = std::clamp(static_cast<int>(std::floor(std::clamp(at * sxScale - 0.5f - static_cast<f32>(ix0), -2.0f, static_cast<f32>(w) + 1.0f))), 0, w);
            while (k > 0 && (static_cast<f32>(k - 1 + ix0) + 0.5f) / sxScale > at) --k;
            while (k < w && !((static_cast<f32>(k + ix0) + 0.5f) / sxScale > at)) ++k;
            cross[static_cast<usize>(k)] += sign;
        };
        const auto straight = [&](int ax, int ay, int bx, int by) {
            if (gy > static_cast<f32>(std::min(ay, by)) && gy < static_cast<f32>(std::max(ay, by)))
                hit((gy - static_cast<f32>(ay)) / static_cast<f32>(by - ay) * static_cast<f32>(bx - ax) + static_cast<f32>(ax), ay < by ? 1 : -1);
        };
        for (const int i : rows[static_cast<usize>(y)]) {
            const stbtt_vertex &p = verts[i - 1], &v = verts[i];
            if (v.type == STBTT_vline) { straight(p.x, p.y, v.x, v.y); continue; }
            if ((p.x == v.cx && p.y == v.cy) || (v.cx == v.x && v.cy == v.y)) { straight(p.x, p.y, v.x, v.y); continue; }
            const int lo = std::min<int>(p.y, std::min<int>(v.cy, v.y)), hi = std::max<int>(p.y, std::max<int>(v.cy, v.y));
            if (!(gy > static_cast<f32>(lo) && gy < static_cast<f32>(hi))) continue;
            float q0[2] = {static_cast<f32>(p.x), static_cast<f32>(p.y)}, q1[2] = {static_cast<f32>(v.cx), static_cast<f32>(v.cy)};
            float q2[2] = {static_cast<f32>(v.x), static_cast<f32>(v.y)}, orig[2] = {0.0f, gy}, ray[2] = {1.0f, 0.0f}, hits[2][2];
            const int n = stbtt__ray_intersect_bezier(orig, ray, q0, q1, q2, hits);
            for (int k = 0; k < n; ++k) hit(hits[k][0], hits[k][1] < 0 ? -1 : 1);
        }
        int winding = 0;
        f32* row = out.dist.data() + static_cast<usize>(y) * w;
        for (int x = 0; x < w; ++x) {
            winding += cross[static_cast<usize>(x)];
            if (winding == 0) row[x] = -row[x];
        }
    }
    stbtt_FreeShape(info, verts);
    return true;
}

/// Alcance além do qual `onedge ± distScale·d` já saturou em 8 bits.
f32 glyph_reach(u8 onedge, f32 distScale) {
    return (static_cast<f32>(std::max<int>(onedge, 255 - onedge)) + 2.0f) / distScale;
}

void quantize_field(const GlyphField& f, u8 onedge, f32 distScale, u8* out) {
    for (usize i = 0; i < f.dist.size(); ++i)
        out[i] = static_cast<u8>(std::clamp(static_cast<f32>(onedge) + distScale * f.dist[i], 0.0f, 255.0f));
}

/// Substitui stbtt_GetGlyphSDF (solta com stbtt_FreeSDF).
u8* analytic_sdf(const stbtt_fontinfo* info, f32 scale, int glyph, int padding, u8 onedge, f32 distScale,
                 int* w, int* h, int* xoff, int* yoff, GlyphField* keep = nullptr) {
    GlyphField local;
    GlyphField& f = keep ? *keep : local;
    if (!glyph_field(info, scale, glyph, padding, glyph_reach(onedge, distScale), f)) return nullptr;
    u8* sdf = static_cast<u8*>(STBTT_malloc(f.dist.size(), info->userdata));
    if (!sdf) return nullptr;
    quantize_field(f, onedge, distScale, sdf);
    *w = f.w; *h = f.h; *xoff = f.x0; *yoff = f.y0;
    return sdf;
}

/// stbtt_GetGlyphSDF à prova de contornos sobrepostos. O analítico fica
/// quando concorda com a cobertura (a qualidade de sempre); se contradiz,
/// o SDF é refeito da cobertura na mesma grade (mesmo tamanho e offset).
u8* glyph_sdf(const stbtt_fontinfo* info, f32 scale, int glyph, int padding, u8 onedge, f32 distScale,
              int* w, int* h, int* xoff, int* yoff) {
    u8* sdf = analytic_sdf(info, scale, glyph, padding, onedge, distScale, w, h, xoff, yoff);
    if (!sdf || *w <= 2 || *h <= 2) return sdf;
    const std::vector<u8> cov = glyph_coverage_grid(info, scale, glyph, padding, *w, *h);
    if (sdf_contradictions(sdf, cov, *w, *h, onedge, distScale) == 0) return sdf;
    sdf_from_coverage(cov, *w, *h, onedge, distScale, sdf);
    return sdf;
}

/// Distância assinada (px da grade do SDF, + dentro) no centro de cada texel
/// `w`×`h` da grade do stb (caixa + `padding`), pela cobertura numa grade `S`×
/// mais fina (S par): EDT exata dos dois lados + borda pela cobertura
/// anti-serrilhada, depois a média dos 4 subpixels em volta do centro do
/// texel. Na grade do próprio SDF a borda pela fração coberta erra até ~0,2
/// texel nas diagonais e curvas: ampliada, a letra saía com a borda em degraus.
std::vector<f32> coverage_distance(const stbtt_fontinfo* info, f32 scale, int glyph, int padding, int w, int h, int S) {
    std::vector<f32> out(static_cast<usize>(w) * h, -static_cast<f32>(padding));
    int lx0 = 0, ly0 = 0, lx1 = 0, ly1 = 0;
    stbtt_GetGlyphBitmapBoxSubpixel(info, glyph, scale, scale, 0.0f, 0.0f, &lx0, &ly0, &lx1, &ly1);
    const f32 hs = scale * static_cast<f32>(S);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBoxSubpixel(info, glyph, hs, hs, 0.0f, 0.0f, &x0, &y0, &x1, &y1);
    const int W = w * S, H = h * S;
    // Origem da grade fina = origem da grade do SDF (lx0 - padding) × S.
    const int ox = x0 - (lx0 - padding) * S, oy = y0 - (ly0 - padding) * S;
    const int gw = x1 - x0, gh = y1 - y0;
    if (gw <= 0 || gh <= 0 || ox < 0 || oy < 0 || ox + gw > W || oy + gh > H) return out;
    std::vector<u8> cov(static_cast<usize>(W) * H, 0);
    stbtt_MakeGlyphBitmapSubpixel(info, cov.data() + static_cast<usize>(oy) * W + ox, gw, gh, W, hs, hs, 0.0f, 0.0f, glyph);
    constexpr f32 kFar = 1e20f;
    std::vector<f32> toInside(cov.size()), toOutside(cov.size());
    for (usize i = 0; i < cov.size(); ++i) {
        const bool in = cov[i] >= 128;
        toInside[i] = in ? 0.0f : kFar;
        toOutside[i] = in ? kFar : 0.0f;
    }
    edt_2d(toInside, W, H);
    edt_2d(toOutside, W, H);
    std::vector<f32>& fine = toInside;   // reaproveitado: distância fina (px da grade fina)
    for (usize i = 0; i < cov.size(); ++i) {
        f32 s = cov[i] >= 128 ? std::sqrt(toOutside[i]) - 0.5f : -(std::sqrt(toInside[i]) - 0.5f);
        if (cov[i] > 0 && cov[i] < 255) s = static_cast<f32>(cov[i]) / 255.0f - 0.5f;   // borda: fração coberta
        fine[i] = s;
    }
    const int half = S / 2;
    const f32 inv = 1.0f / static_cast<f32>(S);
    for (int y = 0; y < h; ++y) {
        const int fy = y * S + half - 1;
        for (int x = 0; x < w; ++x) {
            const int fx = x * S + half - 1;
            const usize a = static_cast<usize>(fy) * W + fx, b = a + static_cast<usize>(W);
            out[static_cast<usize>(y) * w + x] = 0.25f * (fine[a] + fine[a + 1] + fine[b] + fine[b + 1]) * inv;
        }
    }
    return out;
}

/// SDF do glifo para o ATLAS, na codificação de encode_glyph_distance.
/// `factor` = nível (1 ou kGlyphLargeFactor). O analítico do stb continua o
/// preferido quando concorda com a cobertura; vem em duas passadas, uma fina
/// (kGlyphEdgeSlope por px da base, satura perto da borda) e a linear de
/// sempre para o resto do alcance: o stb entrega 8 bits, e só a linear não
/// tem precisão na borda. Se contradiz (contornos sobrepostos, fontes CFF),
/// a distância vem da cobertura supersamplada (coverage_distance).
u8* glyph_sdf_atlas(const stbtt_fontinfo* info, f32 factor, int glyph, int* w, int* h, int* xoff, int* yoff) {
    const f32 scale = stbtt_ScaleForPixelHeight(info, kGlyphBasePx * factor);
    const int padding = static_cast<int>(kGlyphSpread * factor);
    const f32 coarseScale = kGlyphDistScale / factor;   // valor por px da grade
    GlyphField field;
    u8* sdf = analytic_sdf(info, scale, glyph, padding, 128, coarseScale, w, h, xoff, yoff, &field);
    if (!sdf) return sdf;
    const int W = *w, H = *h;
    const usize n = static_cast<usize>(W) * H;
    bool analytic = W <= 2 || H <= 2;
    if (!analytic) {
        const std::vector<u8> cov = glyph_coverage_grid(info, scale, glyph, padding, W, H);
        analytic = sdf_contradictions(sdf, cov, W, H, 128, coarseScale) == 0;
    }
    if (analytic) {
        // A fina sai do mesmo campo: antes o contorno inteiro era medido de novo.
        std::vector<u8> fine(n);
        quantize_field(field, 128, kGlyphEdgeSlope / factor, fine.data());
        for (usize i = 0; i < n; ++i) {
            f32 d = (static_cast<f32>(sdf[i]) - 128.0f) / kGlyphDistScale;   // px da base
            const f32 v = static_cast<f32>(fine[i]) - 128.0f;
            // Fora da saturação da fina (±127 níveis) ela manda: mais precisa.
            if (v > -120.0f && v < 120.0f) d = v / kGlyphEdgeSlope;
            sdf[i] = static_cast<u8>(std::lround(encode_glyph_distance(d)));
        }
        return sdf;
    }
    const int S = factor > 1.5f ? 2 : 4;
    const std::vector<f32> dist = coverage_distance(info, scale, glyph, padding, W, H, S);
    for (usize i = 0; i < n; ++i) sdf[i] = static_cast<u8>(std::lround(encode_glyph_distance(dist[i] / factor)));
    return sdf;
}

} // namespace

bool probe_glyph_sdf(const Font& font, u32 codepoint, bool analyticOnly, GlyphSdfProbe& out) {
    const Font::Impl& f = font.impl();
    const int glyph = stbtt_FindGlyphIndex(&f.info, static_cast<int>(codepoint));
    if (!glyph) return false;
    const f32 fs = stbtt_ScaleForPixelHeight(&f.info, kGlyphBasePx);
    int w = 0, h = 0, xo = 0, yo = 0;
    const int pad = static_cast<int>(kGlyphSpread);
    u8* sdf = analyticOnly ? analytic_sdf(&f.info, fs, glyph, pad, 128, kGlyphDistScale, &w, &h, &xo, &yo)
                           : glyph_sdf(&f.info, fs, glyph, pad, 128, kGlyphDistScale, &w, &h, &xo, &yo);
    if (!sdf) return false;
    out.w = w;
    out.h = h;
    out.sdf.assign(sdf, sdf + static_cast<usize>(w) * h);
    stbtt_FreeSDF(sdf, nullptr);
    out.coverage = glyph_coverage_grid(&f.info, fs, glyph, pad, w, h);
    out.contradictions = sdf_contradictions(out.sdf.data(), out.coverage, w, h, 128, kGlyphDistScale);
    return true;
}

bool compare_glyph_sdf(const Font& font, u32 codepoint, f32 px, GlyphSdfCompare& out) {
    const stbtt_fontinfo* info = &font.impl().info;
    const int glyph = stbtt_FindGlyphIndex(info, static_cast<int>(codepoint));
    if (!glyph) return false;
    const f32 fs = stbtt_ScaleForPixelHeight(info, px);
    const int pad = static_cast<int>(kGlyphSpread);
    int w = 0, h = 0, xo = 0, yo = 0, w2 = 0, h2 = 0, xo2 = 0, yo2 = 0;
    const auto t0 = std::chrono::steady_clock::now();
    u8* ref = stbtt_GetGlyphSDF(info, fs, glyph, pad, 128, kGlyphDistScale, &w, &h, &xo, &yo);
    const auto t1 = std::chrono::steady_clock::now();
    u8* got = analytic_sdf(info, fs, glyph, pad, 128, kGlyphDistScale, &w2, &h2, &xo2, &yo2);
    const auto t2 = std::chrono::steady_clock::now();
    const bool same = ref && got && w == w2 && h == h2 && xo == xo2 && yo == yo2;
    if (same) {
        out.pixels = static_cast<u32>(w) * static_cast<u32>(h);
        for (u32 i = 0; i < out.pixels; ++i) {
            const u32 d = static_cast<u32>(std::abs(static_cast<int>(ref[i]) - static_cast<int>(got[i])));
            out.maxDiff = std::max(out.maxDiff, d);
            if (d > 1) ++out.different;
        }
        out.referenceMs = std::chrono::duration<f64, std::milli>(t1 - t0).count();
        out.fastMs = std::chrono::duration<f64, std::milli>(t2 - t1).count();
    }
    if (ref) stbtt_FreeSDF(ref, nullptr);
    if (got) stbtt_FreeSDF(got, nullptr);
    return same;
}

namespace {
std::mutex g_fontMutex;
std::string g_fontPath;
std::shared_ptr<const Font> g_font;
bool g_fontTried = false;

/// UTF-8 → pontos de código (inválido vira U+FFFD).
std::vector<u32> decode_utf8(const std::string& s) {
    std::vector<u32> out;
    out.reserve(s.size());
    for (usize i = 0; i < s.size();) {
        const u8 c = static_cast<u8>(s[i]);
        u32 cp = 0xFFFD;
        usize n = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 0x6 && i + 1 < s.size()) { cp = ((c & 0x1Fu) << 6) | (static_cast<u8>(s[i + 1]) & 0x3Fu); n = 2; }
        else if ((c >> 4) == 0xE && i + 2 < s.size()) {
            cp = ((c & 0x0Fu) << 12) | ((static_cast<u8>(s[i + 1]) & 0x3Fu) << 6) | (static_cast<u8>(s[i + 2]) & 0x3Fu);
            n = 3;
        } else if ((c >> 3) == 0x1E && i + 3 < s.size()) {
            cp = ((c & 0x07u) << 18) | ((static_cast<u8>(s[i + 1]) & 0x3Fu) << 12) | ((static_cast<u8>(s[i + 2]) & 0x3Fu) << 6)
               | (static_cast<u8>(s[i + 3]) & 0x3Fu);
            n = 4;
        }
        out.push_back(cp);
        i += n;
    }
    return out;
}

// --- Fontes de reserva (fallback) ----------------------------------------------
// Caractere que a fonte escolhida não tem (árabe no Roboto, CJK, hebraico…)
// vai para a primeira fonte do aparelho que tem. Carregadas UMA A UMA, só
// quando um caractere precisa (8E): antes, o primeiro caractere ausente
// carregava as 12 candidatas de uma vez — o CJK sozinho tem ~20 MB. A busca
// começa pelas fontes da escrita do caractere; as outras só se ela não tiver.
constexpr const char* kFallbackPaths[] = {
    "/system/fonts/NotoNaskhArabic-Regular.ttf", "/system/fonts/NotoSansArabic-Regular.ttf",   // 0, 1 árabe
    "/system/fonts/NotoSansHebrew-Regular.ttf",                                                  // 2 hebraico
    "/system/fonts/NotoSansDevanagari-Regular.ttf",                                              // 3 devanágari
    "/system/fonts/NotoSansThai-Regular.ttf",                                                    // 4 tailandês
    "/system/fonts/NotoSansCJK-Regular.ttc", "/system/fonts/DroidSansFallback.ttf",              // 5, 6 CJK
    "C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/arial.ttf",                                // 7, 8 geral
    "C:/Windows/Fonts/msyh.ttc",                                                                 // 9 CJK (Windows)
    "C:/Windows/Fonts/seguisym.ttf", "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",     // 10, 11 símbolos
    "/system/fonts/NotoSansDevanagari-VF.ttf",                                                   // 12 devanágari (Android 12+)
    "",   // 13 árabe EMBARCADA: NotoNaskhArabic-Regular.ttf ao lado da fonte padrão (ver bundled_arabic_path)
    "",   // 14 japonês embarcado: funciona também no sandbox do iOS.
    "",   // 15 coreano embarcado: o NotoSansCJK do Android 15 é CFF2, que o stb não lê.
};
constexpr usize kFallbackCount = sizeof(kFallbackPaths) / sizeof(kFallbackPaths[0]);
constexpr u8 kBundledArabic = 13;
constexpr u8 kBundledJapanese = 14;
constexpr u8 kBundledKorean = 15;
static_assert(kBundledKorean + 1 == kFallbackCount, "a reserva embarcada e a ultima");
std::mutex g_fallbackMutex;
/// O app traz a Noto Naskh Arabic (OFL 1.1) na MESMA pasta da fonte padrão:
/// `Fonts/` do bundle no iOS (o iOS não deixa ler as fontes árabes do sistema
/// por caminho) e o cache no Android (copiada dos assets). Assim um título em
/// árabe desenha igual nos dois aparelhos, com ou sem fonte árabe do sistema.
std::string g_bundledArabicPath;
std::string g_bundledJapanesePath;
std::string g_bundledKoreanPath;
std::shared_ptr<const Font> g_fallbacks[kFallbackCount];
bool g_fallbackTried[kFallbackCount] = {};
u32 g_fallbackLoads = 0;
u64 g_fallbackBytes = 0;

/// Ordem de busca pela escrita do caractere (índices de kFallbackPaths).
void fallback_order(u32 cp, u8 (&order)[kFallbackCount], usize& n) {
    static constexpr u8 kArabic[] = {kBundledArabic, 0, 1}, kHebrew[] = {2}, kDeva[] = {3, 12}, kThai[] = {4}, kCjk[] = {kBundledJapanese, 5, 9, 6},
                        kKorean[] = {kBundledKorean, 5, 9, 6}, kGeneral[] = {7, 8, 10, 11, 6};
    const u8* first = kGeneral;
    usize nf = sizeof(kGeneral);
    if ((cp >= 0x0600 && cp <= 0x06FF) || (cp >= 0x0750 && cp <= 0x077F) || (cp >= 0x08A0 && cp <= 0x08FF)
        || (cp >= 0xFB50 && cp <= 0xFDFF) || (cp >= 0xFE70 && cp <= 0xFEFF)) { first = kArabic; nf = sizeof(kArabic); }
    else if ((cp >= 0x0590 && cp <= 0x05FF) || (cp >= 0xFB1D && cp <= 0xFB4F)) { first = kHebrew; nf = sizeof(kHebrew); }
    else if (cp >= 0x0900 && cp <= 0x097F) { first = kDeva; nf = sizeof(kDeva); }
    else if (cp >= 0x0E00 && cp <= 0x0E7F) { first = kThai; nf = sizeof(kThai); }
    else if ((cp >= 0x1100 && cp <= 0x11FF) || (cp >= 0x3130 && cp <= 0x318F) || (cp >= 0xA960 && cp <= 0xA97F) ||
             (cp >= 0xAC00 && cp <= 0xD7FF)) { first = kKorean; nf = sizeof(kKorean); }
    else if ((cp >= 0x2E80 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF)
             || (cp >= 0xFF00 && cp <= 0xFFEF) || (cp >= 0x20000 && cp <= 0x2FFFF)) { first = kCjk; nf = sizeof(kCjk); }
    bool used[kFallbackCount] = {};
    n = 0;
    for (usize i = 0; i < nf; ++i) { order[n++] = first[i]; used[first[i]] = true; }
    for (u8 i = 0; i < kFallbackCount; ++i) if (!used[i]) order[n++] = i;
}

bool is_mark(u32 cp) {
    const auto category = hb_unicode_general_category(hb_unicode_funcs_get_default(), cp);
    return category == HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK
        || category == HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK
        || category == HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK
        || cp == 0x200C || cp == 0x200D || (cp >= 0x1F3FB && cp <= 0x1F3FF)
        || (cp >= 0xE0020 && cp <= 0xE007F);
}

/// Check an entire grapheme-like cluster, not just its base. HarfBuzz can
/// normalize a base+mark into a supported precomposed glyph even when the mark
/// itself has no cmap entry; joiners/selectors are handled by the shaper too.
bool covers_cluster(const Font::Impl& font, const u32* chars, usize count) {
    bool complete = true;
    for (usize i = 0; i < count; ++i)
        if (!stbtt_FindGlyphIndex(&font.info, static_cast<int>(chars[i]))) { complete = false; break; }
    if (complete) return true;
    if (count == 1 && !is_mark(chars[0])) return false;
    hb_buffer_t* buffer = hb_buffer_create();
    hb_buffer_add_codepoints(buffer, chars, static_cast<int>(count), 0, static_cast<int>(count));
    hb_buffer_guess_segment_properties(buffer);
    hb_shape(font.hb, buffer, nullptr, 0);
    unsigned length = 0;
    const auto* glyphs = hb_buffer_get_glyph_infos(buffer, &length);
    complete = length != 0;
    for (unsigned i = 0; i < length; ++i) if (!glyphs[i].codepoint) { complete = false; break; }
    hb_buffer_destroy(buffer);
    return complete;
}

const Font::Impl* fallback_for(const u32* chars, usize count) {
    u8 order[kFallbackCount];
    usize n = 0;
    fallback_order(chars[0], order, n);
    std::lock_guard<std::mutex> lock(g_fallbackMutex);
    for (usize k = 0; k < n; ++k) {
        const u8 i = order[k];
        if (!g_fallbackTried[i]) {
            g_fallbackTried[i] = true;
            const std::string path = i == kBundledArabic ? g_bundledArabicPath
                                   : i == kBundledJapanese ? g_bundledJapanesePath
                                   : i == kBundledKorean ? g_bundledKoreanPath : std::string(kFallbackPaths[i]);
            if (!path.empty()) g_fallbacks[i] = Font::load(path);
            if (g_fallbacks[i]) {
                ++g_fallbackLoads;
                g_fallbackBytes += g_fallbacks[i]->memory_bytes();
            }
        }
        if (g_fallbacks[i] && covers_cluster(g_fallbacks[i]->impl(), chars, count)) return &g_fallbacks[i]->impl();
    }
    return nullptr;
}

/// Direção forte do caractere: 1 = RTL, 0 = LTR, −1 = neutro/fraco
/// (espaço, pontuação, dígitos seguem o contexto).
int strong_dir(u32 cp) {
    if ((cp >= 0x0590 && cp <= 0x08FF) || (cp >= 0xFB1D && cp <= 0xFDFF) || (cp >= 0xFE70 && cp <= 0xFEFF)
        || (cp >= 0x10800 && cp <= 0x10FFF) || (cp >= 0x1E800 && cp <= 0x1EFFF)) {
        return (cp >= 0x0660 && cp <= 0x0669) || (cp >= 0x06F0 && cp <= 0x06F9) ? -1 : 1;   // dígitos árabes: fracos
    }
    if (cp < 0x80) return ((cp | 0x20) >= 'a' && (cp | 0x20) <= 'z') ? 0 : -1;
    if (cp == 0x00A0 || (cp >= 0x2000 && cp <= 0x206F) || (cp >= 0x3000 && cp <= 0x303F) || is_mark(cp)) return -1;
    if (cp >= 0x00A1 && cp <= 0x00BF) return -1;
    return 0;
}

/// Classe bidirecional simplificada (UAX #9, tabela 4) — só as que o texto de
/// uma camada usa: sem embeddings/overrides/isolados explícitos.
enum BidiClass : u8 { kBidiL, kBidiR, kBidiAL, kBidiEN, kBidiAN, kBidiES, kBidiET, kBidiCS, kBidiNSM, kBidiON };

BidiClass bidi_class(u32 cp) {
    if (cp >= '0' && cp <= '9') return kBidiEN;
    if (cp >= 0x06F0 && cp <= 0x06F9) return kBidiEN;                              // dígitos persas
    if ((cp >= 0x0660 && cp <= 0x0669) || cp == 0x066B || cp == 0x066C) return kBidiAN; // árabe-índicos
    if (cp == '+' || cp == '-' || cp == 0x2212) return kBidiES;
    if (cp == '#' || cp == '$' || cp == '%' || cp == 0x00B0 || (cp >= 0x00A2 && cp <= 0x00A5) || cp == 0x066A
        || cp == 0x2030 || cp == 0x2031 || (cp >= 0x20A0 && cp <= 0x20CF)) return kBidiET;
    if (cp == ',' || cp == '.' || cp == ':' || cp == '/' || cp == 0x00A0 || cp == 0x060C) return kBidiCS;
    if (is_mark(cp)) return kBidiNSM;
    const int d = strong_dir(cp);
    if (d == 1) {
        // Escrita árabe (e siríaca/thaana/n'ko) é AL; hebraico é R. A diferença
        // importa em W2: "2026" depois de letra árabe vira número árabe (AN).
        const bool al = (cp >= 0x0600 && cp <= 0x07BF) || (cp >= 0x0860 && cp <= 0x08FF)
                     || (cp >= 0xFB50 && cp <= 0xFDFF) || (cp >= 0xFE70 && cp <= 0xFEFF);
        return al ? kBidiAL : kBidiR;
    }
    return d == 0 ? kBidiL : kBidiON;
}

/// Níveis de cps[a, b) num parágrafo de direção `para` (0 LTR, 1 RTL): regras
/// W1–W7, N1–N2 e I1–I2 do UAX #9. É o que o EditText/UITextView fazem com o
/// mesmo texto — a prévia tem de bater com o campo onde a pessoa digitou:
/// "مرحبا Aurea 2026" sai «2026 Aurea» à esquerda do árabe, "abc שלום 123" sai
/// com o 123 colado ao hebraico.
std::vector<u8> bidi_levels(const std::vector<u32>& cps, usize a, usize b, int para) {
    const usize n = b > a ? b - a : 0;
    std::vector<u8> c(n);
    for (usize i = 0; i < n; ++i) c[i] = bidi_class(cps[a + i]);
    const u8 sos = para ? kBidiR : kBidiL;
    // W1: marca combinante herda a classe de quem ela marca.
    for (usize i = 0; i < n; ++i) if (c[i] == kBidiNSM) c[i] = i ? c[i - 1] : sos;
    // W2: EN depois de AL (o forte anterior) vira AN. W3: AL vira R.
    u8 lastStrong = sos;
    for (usize i = 0; i < n; ++i) {
        if (c[i] == kBidiL || c[i] == kBidiR || c[i] == kBidiAL) lastStrong = c[i];
        else if (c[i] == kBidiEN && lastStrong == kBidiAL) c[i] = kBidiAN;
    }
    for (usize i = 0; i < n; ++i) if (c[i] == kBidiAL) c[i] = kBidiR;
    // W4: um separador sozinho entre dois números do mesmo tipo ("1.5", "12:30").
    for (usize i = 1; i + 1 < n; ++i) {
        if (c[i] == kBidiES && c[i - 1] == kBidiEN && c[i + 1] == kBidiEN) c[i] = kBidiEN;
        else if (c[i] == kBidiCS && c[i - 1] == c[i + 1] && (c[i - 1] == kBidiEN || c[i - 1] == kBidiAN)) c[i] = c[i - 1];
    }
    // W5: terminadores ("%", "$", "°") encostados num EN viram EN.
    for (usize i = 0; i < n;) {
        if (c[i] != kBidiET) { ++i; continue; }
        usize j = i;
        while (j < n && c[j] == kBidiET) ++j;
        const bool touches = (i > 0 && c[i - 1] == kBidiEN) || (j < n && c[j] == kBidiEN);
        if (touches) for (usize k = i; k < j; ++k) c[k] = kBidiEN;
        i = j;
    }
    // W6: o que sobrou de separador/terminador é neutro.
    for (usize i = 0; i < n; ++i) if (c[i] == kBidiES || c[i] == kBidiET || c[i] == kBidiCS) c[i] = kBidiON;
    // W7: EN cujo forte anterior é L vira L ("Aurea 2026" é um trecho LTR só).
    lastStrong = sos;
    for (usize i = 0; i < n; ++i) {
        if (c[i] == kBidiL || c[i] == kBidiR) lastStrong = c[i];
        else if (c[i] == kBidiEN && lastStrong == kBidiL) c[i] = kBidiL;
    }
    // N1/N2: neutros entre dois lados da mesma direção (número conta como R)
    // tomam essa direção; senão, a do parágrafo.
    auto side = [](u8 k) -> int { return k == kBidiL ? 0 : (k == kBidiR || k == kBidiEN || k == kBidiAN) ? 1 : -1; };
    for (usize i = 0; i < n;) {
        if (c[i] != kBidiON) { ++i; continue; }
        usize j = i;
        while (j < n && c[j] == kBidiON) ++j;
        const int before = i > 0 ? side(c[i - 1]) : para;
        const int after = j < n ? side(c[j]) : para;
        const u8 to = (before == after ? before : para) ? kBidiR : kBidiL;
        for (usize k = i; k < j; ++k) c[k] = to;
        i = j;
    }
    // I1/I2: nível final.
    std::vector<u8> level(n);
    for (usize i = 0; i < n; ++i) {
        const bool num = c[i] == kBidiEN || c[i] == kBidiAN;
        if (para == 0) level[i] = c[i] == kBidiR ? 1 : num ? 2 : 0;
        else level[i] = c[i] == kBidiR ? 1 : 2;
    }
    return level;
}

struct Glyph {
    const Font::Impl* font = nullptr;
    int id = 0;          ///< índice do glifo NA fonte dele
    f32 x = 0, y = 0;    ///< px (escala pedida): x a partir do começo da linha / da caixa depois de place()
    f32 fs = 1;          ///< px por unidade daquela fonte
    f32 advance = 0;     ///< avanço deste glifo (px)
    u32 cluster = 0;     ///< caractere de origem (índice lógico no texto inteiro)
    u32 line = 0;
};

struct Line {
    std::vector<Glyph> glyphs;
    f32 width = 0.0f;
    f32 scale = 1.0f;    ///< maior escala de trecho na linha (linha de base e entrelinha)
};

struct CharAttr {
    const Font::Impl* font = nullptr;
    f32 scale = 1.0f;
};

/// Shaping de cps[a, b) (um trecho de parágrafo), com contexto do parágrafo.
/// `para` = direção do parágrafo. Glifos em ordem visual, x a partir de 0.
Line shape_span(const Font::Impl& primary, const std::vector<u32>& cps, usize a, usize b, u32 globalBase, const std::vector<CharAttr>& attr,
                int para, f32 pxSize, f32 trackingPx, hb_buffer_t* buf) {
    Line L;
    if (b <= a) return L;
    // Níveis bidi do trecho (UAX #9 sem embeddings explícitos): ver bidi_levels.
    const std::vector<u8> level = bidi_levels(cps, a, b, para);
    struct Run { usize start, len; u8 level; const Font::Impl* font; f32 scale; };
    std::vector<Run> runs;
    for (usize i = a; i < b; ++i) {
        const u8 lv = level[i - a];
        if (!runs.empty() && runs.back().level == lv && runs.back().font == attr[i].font && runs.back().scale == attr[i].scale) {
            ++runs.back().len;
            continue;
        }
        runs.push_back({i, 1, lv, attr[i].font, attr[i].scale});
    }
    // L2: do maior nível até o menor nível ímpar, inverte toda sequência
    // contígua de trechos com nível >= k. A ordem DENTRO de cada trecho fica
    // com o HarfBuzz (direção do buffer = paridade do nível).
    std::vector<usize> order(runs.size());
    for (usize k = 0; k < runs.size(); ++k) order[k] = k;
    u8 maxLevel = 0, minOdd = 255;
    for (const Run& r : runs) {
        maxLevel = std::max(maxLevel, r.level);
        if (r.level & 1u) minOdd = std::min(minOdd, r.level);
    }
    for (int k = maxLevel; k >= static_cast<int>(minOdd) && k > 0; --k) {
        for (usize x = 0; x < order.size();) {
            if (runs[order[x]].level < k) { ++x; continue; }
            usize y = x;
            while (y < order.size() && runs[order[y]].level >= k) ++y;
            std::reverse(order.begin() + static_cast<long>(x), order.begin() + static_cast<long>(y));
            x = y;
        }
    }
    f32 pen = 0.0f;
    for (usize k : order) {
        const Run& r = runs[k];
        const Font::Impl& rf = *r.font;
        // Fonte de reserva no tamanho do EM da fonte da camada, não na altura
        // ascendente+descendente dela: a Noto Naskh tem linha 1,70 em contra
        // 1,17 do Roboto, e pela altura o árabe sairia com 69 % do tamanho do
        // latim na mesma frase. É o casamento por em de qualquer motor de texto.
        const f32 emPx = pxSize * r.scale * stbtt_ScaleForPixelHeight(&primary.info, 1.0f) / stbtt_ScaleForMappingEmToPixels(&primary.info, 1.0f);
        const f32 fs = &rf == &primary ? stbtt_ScaleForPixelHeight(&rf.info, pxSize * r.scale) : stbtt_ScaleForMappingEmToPixels(&rf.info, emPx);
        L.scale = std::max(L.scale, r.scale);
        hb_buffer_clear_contents(buf);
        hb_buffer_add_codepoints(buf, cps.data(), static_cast<int>(cps.size()), static_cast<unsigned>(r.start), static_cast<int>(r.len));
        hb_buffer_guess_segment_properties(buf);
        hb_buffer_set_direction(buf, (r.level & 1u) ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
        hb_shape(rf.hb, buf, nullptr, 0);
        unsigned n = 0;
        const hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf, &n);
        const hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &n);
        for (unsigned g = 0; g < n; ++g) {
            Glyph gl;
            gl.font = &rf;
            gl.id = static_cast<int>(info[g].codepoint);
            gl.fs = fs;
            gl.cluster = globalBase + info[g].cluster;
            gl.x = pen + static_cast<f32>(pos[g].x_offset) * fs;
            gl.y = -static_cast<f32>(pos[g].y_offset) * fs;
            gl.advance = static_cast<f32>(pos[g].x_advance) * fs + (pos[g].x_advance != 0 ? trackingPx : 0.0f);
            pen += gl.advance;
            L.glyphs.push_back(gl);
        }
    }
    if (!L.glyphs.empty() && trackingPx != 0.0f) pen -= trackingPx;
    L.width = std::max(0.0f, pen);
    return L;
}

/// v72, Character Alignment do AE: a letra trocada pelo deslocamento/valor de
/// caractere fica na VAGA da original (o avanço da original, medido na fonte do
/// glifo), alinhada à esquerda, ao centro ou à direita dela; as letras seguintes
/// andam como se a original estivesse lá. `slots` = TextData::charSlots.
void place_in_slots(const std::vector<u32>& slots, f32 trackingPx, Line& L) {
    f32 shift = 0.0f;
    for (Glyph& g : L.glyphs) {
        g.x += shift;
        const u32 slot = g.cluster < slots.size() ? slots[g.cluster] : 0u;
        if (!slot || g.advance == 0.0f || !g.font) continue;
        hb_codepoint_t gid = 0;
        if (!hb_font_get_nominal_glyph(g.font->hb, slot & 0x1FFFFFu, &gid)) continue;
        const f32 was = static_cast<f32>(hb_font_get_glyph_h_advance(g.font->hb, gid)) * g.fs + trackingPx;
        const f32 delta = was - g.advance;
        const u32 align = (slot >> 24) - 1u;   // 0 esquerda, 1 centro, 2 direita
        g.x += align == 1 ? delta * 0.5f : align == 2 ? delta : 0.0f;
        g.advance = was;
        shift += delta;
    }
    L.width = std::max(0.0f, L.width + shift);
}

/// Texto posicionado (escala pedida): glifos com x/y finais na caixa (linha
/// de base), largura/altura da caixa sem margem.
struct Placed {
    std::shared_ptr<const Font> defaultFallback; ///< Retains its glyph pointers through raster/outline generation.
    std::shared_ptr<const Font> spanFonts[10];   ///< Idem: a fonte de um trecho pode sair do gerenciador (importada apagada) no meio.
    std::vector<Glyph> glyphs;
    std::vector<f32> baselines;
    f32 width = 0, height = 0;
    u32 lines = 0;
    f32 sizeFactor = 1;   ///< modo "encolher para caber": fator aplicado ao tamanho
};

std::string default_family();

void place_once(const Font::Impl& f, const TextData& t, f32 pxScale, f32 factor, Placed& out) {
    const f32 size = std::max(1.0f, t.size) * factor;
    const f32 pxSize = size * pxScale;
    const f32 trackingPx = t.tracking * size / 1000.0f * pxScale;
    const f32 wrap = t.boxMode > 0 ? std::max(1.0f, t.box.w) * pxScale : 0.0f;
    const std::vector<u32> all = decode_utf8(t.content);
    // Atributos por caractere (índice lógico global): fonte (trecho → reserva) e escala.
    std::vector<CharAttr> attr(all.size());
    std::shared_ptr<const Font> spanFonts[10];
    std::shared_ptr<const Font> defaultFallback;
    auto spanFont = [&](u16 weight) -> const Font::Impl* {
        const u32 slot = std::min<u32>(9, weight / 100);
        if (!spanFonts[slot]) {
            TextData q;
            q.fontFamily = t.fontFamily.empty() ? default_family() : t.fontFamily;
            q.fontWeight = weight;
            q.fontItalic = t.fontItalic;
            spanFonts[slot] = FontManager::instance().font_for(q);
        }
        return spanFonts[slot] ? &spanFonts[slot]->impl() : &f;
    };
    for (usize i = 0; i < all.size(); ++i) {
        attr[i].font = &f;
        for (const TextSpan& sp : t.spans) {
            if (i < sp.start || i >= sp.end) continue;
            if (sp.weight) attr[i].font = spanFont(sp.weight);
            if (sp.scale > 0.0f) attr[i].scale = std::clamp(sp.scale, 0.1f, 10.0f);
        }
    }
    for (usize begin = 0; begin < all.size();) {
        usize end = begin + 1;
        while (end < all.size() && all[end] != '\n' && all[end] != '\r'
               && (is_mark(all[end]) || all[end - 1] == 0x200D
                   || (end == begin + 1 && all[begin] >= 0x1F1E6 && all[begin] <= 0x1F1FF && all[end] >= 0x1F1E6 && all[end] <= 0x1F1FF))) ++end;
        const Font::Impl* selected = attr[begin].font;
        const u32* chars = all.data() + begin;
        const usize count = end - begin;
        if (all[begin] != '\n' && all[begin] != '\r' && !covers_cluster(*selected, chars, count)) {
            if (selected != &f && covers_cluster(f, chars, count)) selected = &f;
            else {
                if (!defaultFallback) defaultFallback = default_font();
                if (defaultFallback && covers_cluster(defaultFallback->impl(), chars, count)) selected = &defaultFallback->impl();
                else if (const auto* alternate = fallback_for(chars, count)) selected = alternate;
            }
        }
        for (usize i = begin; i < end; ++i) attr[i].font = selected;
        begin = end;
    }
    std::vector<Line> lines;
    hb_buffer_t* buf = hb_buffer_create();
    usize p0 = 0;
    for (usize i = 0; i <= all.size(); ++i) {
        if (i < all.size() && all[i] != '\n') continue;
        // Parágrafo all[p0, i): cps locais (sem \r), mapa para o índice global.
        std::vector<u32> cps;
        std::vector<u32> gidx;
        std::vector<CharAttr> at;
        for (usize k = p0; k < i; ++k) {
            if (all[k] == '\r') continue;
            cps.push_back(all[k]);
            gidx.push_back(static_cast<u32>(k));
            at.push_back(attr[k]);
        }
        int para = -1;
        for (u32 cp : cps) if (strong_dir(cp) >= 0) { para = strong_dir(cp); break; }
        if (para < 0) para = 0;
        auto shapeRange = [&](usize a, usize b) {
            Line L = shape_span(f, cps, a, b, 0, at, para, pxSize, trackingPx, buf);
            for (Glyph& g : L.glyphs) g.cluster = g.cluster < gidx.size() ? gidx[g.cluster] : static_cast<u32>(i);
            if (!t.charSlots.empty()) place_in_slots(t.charSlots, trackingPx, L);
            return L;
        };
        if (cps.empty()) { lines.emplace_back(); p0 = i + 1; continue; }
        usize a = 0;
        while (a < cps.size()) {
            Line L = shapeRange(a, cps.size());
            if (wrap <= 0.0f || L.width <= wrap) { lines.push_back(std::move(L)); break; }
            // Largura do prefixo lógico [a, b): soma dos avanços dos glifos dele, na
            // ordem deles (a mesma soma em ponto flutuante de sempre). A posição de
            // cada glifo sai de uma busca só (`gidx` é crescente): procurá-la do
            // começo, por glifo e por corte testado, era n³ num parágrafo longo.
            std::vector<u32> local(L.glyphs.size());
            bool ordered = true;
            for (usize g = 0; g < local.size(); ++g) {
                const auto it = std::lower_bound(gidx.begin(), gidx.end(), L.glyphs[g].cluster);
                local[g] = it != gidx.end() && *it == L.glyphs[g].cluster ? static_cast<u32>(it - gidx.begin()) : static_cast<u32>(gidx.size());
                ordered = ordered && (g == 0 || local[g] >= local[g - 1]);
            }
            usize seen = 0;       // LTR: a soma continua de onde o corte anterior parou
            f32 running = 0;
            usize runningEnd = 0;
            auto prefix = [&](usize b) {
                if (ordered && b >= runningEnd) {
                    for (; seen < local.size() && local[seen] < b; ++seen) if (local[seen] >= a) running += L.glyphs[seen].advance;
                    runningEnd = b;
                    return running;
                }
                f32 w = 0;
                for (usize g = 0; g < local.size(); ++g) if (local[g] >= a && local[g] < b) w += L.glyphs[g].advance;
                return w;
            };
            usize best = 0;
            for (usize b = a + 1; b <= cps.size(); ++b) {
                if (prefix(b) > wrap) break;
                if (b < cps.size() && cps[b - 1] != ' ' && cps[b] == ' ') best = b;   // termina antes do espaço
                if (cps[b - 1] == ' ') best = b;
            }
            if (best <= a) {   // palavra maior que a linha: quebra dura
                best = a + 1;
                while (best < cps.size() && prefix(best + 1) <= wrap) ++best;
            }
            usize end = best;
            while (end > a && cps[end - 1] == ' ') --end;   // sem espaço no fim da linha
            lines.push_back(shapeRange(a, std::max(end, a + 1)));
            a = best;
            while (a < cps.size() && cps[a] == ' ') ++a;
        }
        p0 = i + 1;
    }
    hb_buffer_destroy(buf);
    // Caixa, alinhamento e linhas de base.
    const f32 fs0 = stbtt_ScaleForPixelHeight(&f.info, pxSize);
    const f32 asc = static_cast<f32>(f.ascent) * fs0, desc = static_cast<f32>(-f.descent) * fs0;
    const f32 lineAdvance = pxSize * std::max(0.1f, t.lineHeight);
    f32 maxW = 0;
    for (const Line& l : lines) maxW = std::max(maxW, l.width);
    const f32 boxW = wrap > 0.0f ? wrap : maxW;
    out = Placed{};
    out.defaultFallback = std::move(defaultFallback);
    std::move(std::begin(spanFonts), std::end(spanFonts), std::begin(out.spanFonts));
    out.lines = static_cast<u32>(lines.size());
    out.sizeFactor = factor;
    f32 baseline = 0;
    for (usize li = 0; li < lines.size(); ++li) {
        const Line& l = lines[li];
        baseline = li == 0 ? asc * l.scale : baseline + lineAdvance * l.scale;
        out.baselines.push_back(baseline);
        f32 x0 = 0;
        if (t.alignment == 1) x0 = (boxW - l.width) * 0.5f;
        else if (t.alignment == 2) x0 = boxW - l.width;
        for (Glyph g : l.glyphs) {
            g.x += x0;
            g.y += baseline;
            g.line = static_cast<u32>(li);
            out.glyphs.push_back(g);
        }
    }
    const f32 lastScale = lines.empty() ? 1.0f : lines.back().scale;
    out.width = boxW;
    out.height = lines.empty() ? asc + desc : baseline + desc * lastScale;
    if (t.boxMode >= 2) {
        const f32 boxH = std::max(1.0f, t.box.h) * pxScale;
        if (t.boxMode == 2) {
            // Caixa fixa: o que passa da altura some (linha inteira).
            std::vector<Glyph> kept;
            for (const Glyph& g : out.glyphs) if (out.baselines[g.line] + desc * lines[g.line].scale <= boxH + 0.5f) kept.push_back(g);
            out.glyphs.swap(kept);
        }
        out.height = boxH;
    }
}

void place(const Font::Impl& f, const TextData& t, f32 pxScale, Placed& out) {
    place_once(f, t, pxScale, 1.0f, out);
    if (t.boxMode != 3) return;
    // Encolher para caber: o maior tamanho (em passos de 5 %) cuja altura cabe.
    const f32 boxH = std::max(1.0f, t.box.h) * pxScale;
    f32 factor = 1.0f;
    Placed tmp = out;
    for (int it = 0; it < 40; ++it) {
        f32 used = 0;
        for (usize li = 0; li < tmp.baselines.size(); ++li) used = std::max(used, tmp.baselines[li]);
        const f32 fs0 = stbtt_ScaleForPixelHeight(&f.info, std::max(1.0f, t.size) * factor * pxScale);
        used += static_cast<f32>(-f.descent) * fs0;
        if (used <= boxH + 0.5f || factor < 0.06f) break;
        factor *= 0.95f;
        place_once(f, t, pxScale, factor, tmp);
    }
    out = std::move(tmp);
    out.height = boxH;
}

} // namespace

void set_default_font_path(const std::string& path) {
    {
        std::lock_guard<std::mutex> lock(g_fontMutex);
        if (path == g_fontPath) return;
        g_fontPath = path;
        g_font.reset();
        g_fontTried = false;
    }
    const usize slash = path.find_last_of("/\\");
    std::lock_guard<std::mutex> lock(g_fallbackMutex);
    g_bundledArabicPath = slash == std::string::npos ? std::string() : path.substr(0, slash + 1) + "NotoNaskhArabic-Regular.ttf";
    g_bundledJapanesePath = slash == std::string::npos ? std::string() : path.substr(0, slash + 1) + "NotoSansJP-Regular.otf";
    // Já carregada fica (glifos posicionados apontam para ela); só uma
    // tentativa que falhou é refeita com o caminho novo.
    if (!g_fallbacks[kBundledArabic]) g_fallbackTried[kBundledArabic] = false;
    if (!g_fallbacks[kBundledJapanese]) g_fallbackTried[kBundledJapanese] = false;
    g_bundledKoreanPath = slash == std::string::npos ? std::string() : path.substr(0, slash + 1) + "NotoSansKR-Hangul.otf";
    if (!g_fallbacks[kBundledKorean]) g_fallbackTried[kBundledKorean] = false;
}

std::shared_ptr<const Font> default_font() {
    std::lock_guard<std::mutex> lock(g_fontMutex);
    if (g_font || g_fontTried) return g_font;
    g_fontTried = true;
    std::vector<std::string> candidates;
    if (!g_fontPath.empty()) candidates.push_back(g_fontPath);
    for (const char* c : {"/system/fonts/Roboto-Regular.ttf", "/system/fonts/RobotoStatic-Regular.ttf",
                          "/system/fonts/NotoSans-Regular.ttf", "/system/fonts/DroidSans.ttf",
                          "C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/arial.ttf",
                          "/System/Library/Fonts/Helvetica.ttc", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"}) {
        candidates.emplace_back(c);
    }
    for (const std::string& p : candidates) {
        if ((g_font = Font::load(p))) {
            AUREA_LOG_INFO("texto: fonte padrao %s", p.c_str());
            return g_font;
        }
    }
    AUREA_LOG_ERROR("texto: nenhuma fonte encontrada — camadas de texto nao desenham");
    return nullptr;
}

namespace {
// 0.5.3: a família da fonte padrão para um trecho com peso próprio (TextSpan::weight)
// num texto sem família. A versão anterior percorria TODAS as fontes do sistema e
// comparava `FontManager::load(e.path)` com `default_font()` pelo ponteiro; como a
// fonte padrão é criada por `Font::load` direto (fora do cache do gerenciador), os
// ponteiros nunca coincidiam: o laço lia, calculava o hash e montava a face de cada
// arquivo de fonte, guardava todas na memória e devolvia "" de qualquer jeito. Isso
// acontecia na primeira vez, dentro do preparo do quadro, com o modelo travado.
// O resultado é o mesmo de antes ("" → `font_for` cai na fonte padrão), sem a carga.
// Achar a família de verdade faria o negrito do trecho trocar de fonte e mudaria o
// vídeo exportado: decisão do dono, fica como está.
std::string default_family() { return {}; }
} // namespace

TextExtent measure(const Font& font, const TextData& t) {
    Placed p;
    place(font.impl(), t, 1.0f, p);
    return TextExtent{std::max(1.0f, std::ceil(p.width)), std::max(1.0f, std::ceil(p.height))};
}

std::vector<std::string> source_dependencies(const Font& font, const TextData& t) {
    Placed placed;
    place(font.impl(), t, 1.0f, placed);
    std::vector<std::string> result{font.source_path()};
    std::lock_guard<std::mutex> lock(g_fallbackMutex);
    for (const auto& fallback : g_fallbacks) {
        if (!fallback) continue;
        if (std::any_of(placed.glyphs.begin(), placed.glyphs.end(), [&](const Glyph& g) { return g.font == &fallback->impl(); }) &&
            std::find(result.begin(), result.end(), fallback->source_path()) == result.end())
            result.push_back(fallback->source_path());
    }
    return result;
}

bool outline(const Font& font, const TextData& t, std::vector<std::vector<Vec2>>& contours, i32 glyphIndex,
             std::vector<u32>* contourGlyphs) {
    Placed p;
    place(font.impl(), t, 1.0f, p);
    const int steps = std::clamp(static_cast<int>(std::max(1.0f, t.size) / 8.0f), 4, 16);
    contours.clear();
    if (contourGlyphs) contourGlyphs->clear();
    i32 placedIndex = 0;
    for (const Glyph& gl : p.glyphs) {
        const u32 owner = static_cast<u32>(placedIndex++);
        if (glyphIndex >= 0 && owner != static_cast<u32>(glyphIndex)) continue;
        stbtt_vertex* v = nullptr;
        const int n = stbtt_GetGlyphShape(&gl.font->info, gl.id, &v);
        const f32 fs = gl.fs;
        auto P = [&](f32 fx, f32 fy) { return Vec2{gl.x + fx * fs, gl.y - fy * fs}; };
        Vec2 cur{0, 0};
        for (int k = 0; k < n; ++k) {
            const stbtt_vertex& e = v[k];
            const Vec2 to = P(e.x, e.y);
            if (e.type == STBTT_vmove) {
                contours.emplace_back();
                if (contourGlyphs) contourGlyphs->push_back(owner);
                contours.back().push_back(to);
            } else if (!contours.empty()) {
                std::vector<Vec2>& c = contours.back();
                if (e.type == STBTT_vline) {
                    c.push_back(to);
                } else if (e.type == STBTT_vcurve) {
                    const Vec2 q = P(e.cx, e.cy);
                    for (int st = 1; st <= steps; ++st) {
                        const f32 u = static_cast<f32>(st) / static_cast<f32>(steps), w = 1.0f - u;
                        c.push_back(Vec2{w * w * cur.x + 2 * w * u * q.x + u * u * to.x, w * w * cur.y + 2 * w * u * q.y + u * u * to.y});
                    }
                } else if (e.type == STBTT_vcubic) {
                    const Vec2 q0 = P(e.cx, e.cy), q1 = P(e.cx1, e.cy1);
                    for (int st = 1; st <= steps; ++st) {
                        const f32 u = static_cast<f32>(st) / static_cast<f32>(steps), w = 1.0f - u;
                        c.push_back(Vec2{w * w * w * cur.x + 3 * w * w * u * q0.x + 3 * w * u * u * q1.x + u * u * u * to.x,
                                         w * w * w * cur.y + 3 * w * w * u * q0.y + 3 * w * u * u * q1.y + u * u * u * to.y});
                    }
                }
            }
            cur = to;
        }
        if (v) stbtt_FreeShape(&gl.font->info, v);
    }
    // Fecho explícito repetido (último == primeiro) sai; contornos degenerados também.
    for (std::vector<Vec2>& c : contours) {
        while (c.size() > 1 && std::fabs(c.back().x - c.front().x) < 1e-4f && std::fabs(c.back().y - c.front().y) < 1e-4f) c.pop_back();
    }
    for (usize i = contours.size(); i-- > 0;) {
        if (contours[i].size() >= 3) continue;
        contours.erase(contours.begin() + static_cast<std::ptrdiff_t>(i));
        if (contourGlyphs) contourGlyphs->erase(contourGlyphs->begin() + static_cast<std::ptrdiff_t>(i));
    }
    return !contours.empty();
}

// Lote X (Create Shapes / Masks from Text): os mesmos contornos, sem achatar.
bool outline_bezier(const Font& font, const TextData& t, std::vector<GlyphOutline>& out) {
    Placed p;
    place(font.impl(), t, 1.0f, p);
    out.clear();
    for (const Glyph& gl : p.glyphs) {
        stbtt_vertex* v = nullptr;
        const int n = stbtt_GetGlyphShape(&gl.font->info, gl.id, &v);
        const f32 fs = gl.fs;
        auto P = [&](f32 fx, f32 fy) { return Vec2{gl.x + fx * fs, gl.y - fy * fs}; };
        GlyphOutline g;
        g.cluster = gl.cluster;
        g.line = gl.line;
        g.penX = gl.x;
        g.baseline = gl.y;
        g.advance = gl.advance;
        Vec2 cur{0, 0};
        for (int k = 0; k < n; ++k) {
            const stbtt_vertex& e = v[k];
            const Vec2 to = P(e.x, e.y);
            if (e.type == STBTT_vmove) {
                g.contours.emplace_back();
                g.contours.back().closed = true;
                g.contours.back().v.push_back(BezierVertex{to, {}, {}});
            } else if (!g.contours.empty()) {
                std::vector<BezierVertex>& c = g.contours.back().v;
                if (e.type == STBTT_vline) {
                    c.push_back(BezierVertex{to, {}, {}});
                } else if (e.type == STBTT_vcurve) {
                    // Quadrática (cur, q, to) → cúbica exata: alças a 2/3 do controle.
                    const Vec2 q = P(e.cx, e.cy);
                    c.back().out = Vec2{(q.x - cur.x) * (2.0f / 3.0f), (q.y - cur.y) * (2.0f / 3.0f)};
                    c.push_back(BezierVertex{to, Vec2{(q.x - to.x) * (2.0f / 3.0f), (q.y - to.y) * (2.0f / 3.0f)}, {}});
                } else if (e.type == STBTT_vcubic) {
                    const Vec2 q0 = P(e.cx, e.cy), q1 = P(e.cx1, e.cy1);
                    c.back().out = Vec2{q0.x - cur.x, q0.y - cur.y};
                    c.push_back(BezierVertex{to, Vec2{q1.x - to.x, q1.y - to.y}, {}});
                }
            }
            cur = to;
        }
        if (v) stbtt_FreeShape(&gl.font->info, v);
        // O contorno da fonte volta ao primeiro ponto: o vértice repetido sai e
        // a alça de chegada dele passa para o primeiro.
        for (BezierPath& c : g.contours) {
            if (c.v.size() > 1 && std::fabs(c.v.back().p.x - c.v.front().p.x) < 1e-4f && std::fabs(c.v.back().p.y - c.v.front().p.y) < 1e-4f) {
                c.v.front().in = c.v.back().in;
                c.v.pop_back();
            }
        }
        g.contours.erase(std::remove_if(g.contours.begin(), g.contours.end(), [](const BezierPath& c) { return c.v.size() < 2; }), g.contours.end());
        if (!g.contours.empty()) out.push_back(std::move(g));
    }
    return !out.empty();
}

// =============================================================================
// Atlas de glifos SDF
// =============================================================================
namespace {
struct AtlasEntry { u16 x = 0, y = 0, w = 0, h = 0; i16 xoff = 0, yoff = 0; bool oversize = false; };
struct Atlas {
    std::mutex mutex;
    std::vector<u8> px = std::vector<u8>(static_cast<usize>(kGlyphAtlasSize) * kGlyphAtlasSize, 0);
    std::unordered_map<u64, AtlasEntry> entries;
    u32 shelfX = 1, shelfY = 1, shelfH = 0;
    u64 generation = 1;
    bool dirty = true;
    /// Cresce a cada mudança dos pixels (glifo novo, atlas refeito). Cada
    /// renderer (prévia, export) guarda a revisão que já subiu: o `dirty`
    /// global era apagado pelo primeiro que lia — o renderer do export subia
    /// os glifos novos e a prévia nunca mais os enviava (letras sumiam).
    u64 revision = 1;
    u32 rasterized = 0;   ///< SDFs gerados (8E: em regime, 0 por quadro)
    u32 resets = 0;       ///< atlas cheio → refeito
};
Atlas& atlas() {
    static Atlas a;
    return a;
}

/// Entrada do glifo (rasteriza e empacota na 1ª vez). Falso = atlas cheio.
bool atlas_glyph(Atlas& A, const Font::Impl& f, int glyph, AtlasEntry& out, bool large = false) {
    // Glifo < 2^16 (OpenType): a fonte nos bits de cima, sem colisão; o nível no bit 16.
    const u64 key = (f.serial << 20) | (static_cast<u64>(glyph) & 0xFFFFull) | (large ? 0x10000ull : 0ull);
    if (auto it = A.entries.find(key); it != A.entries.end()) { out = it->second; return true; }
    const f32 factor = large ? kGlyphLargeFactor : 1.0f;
    int w = 0, h = 0, xo = 0, yo = 0;
    u8* sdf = glyph_sdf_atlas(&f.info, factor, glyph, &w, &h, &xo, &yo);
    AtlasEntry e;
    if (sdf && (w + 2 > static_cast<int>(kGlyphAtlasSize) || h + 2 > static_cast<int>(kGlyphAtlasSize))) {
        // Mais largo que o atlas inteiro (o ligado "﷽" no nível 3×): a cópia passava
        // da linha e, na última prateleira, do fim do buffer.
        e.oversize = true;
    } else if (sdf && w > 0 && h > 0) {
        if (A.shelfX + static_cast<u32>(w) + 1 > kGlyphAtlasSize) { A.shelfX = 1; A.shelfY += A.shelfH + 1; A.shelfH = 0; }
        if (A.shelfY + static_cast<u32>(h) + 1 > kGlyphAtlasSize) { stbtt_FreeSDF(sdf, nullptr); return false; }
        e.x = static_cast<u16>(A.shelfX);
        e.y = static_cast<u16>(A.shelfY);
        e.w = static_cast<u16>(w);
        e.h = static_cast<u16>(h);
        e.xoff = static_cast<i16>(xo);
        e.yoff = static_cast<i16>(yo);
        for (int yy = 0; yy < h; ++yy)
            std::memcpy(&A.px[static_cast<usize>(e.y + yy) * kGlyphAtlasSize + e.x], sdf + yy * w, static_cast<usize>(w));
        A.shelfX += static_cast<u32>(w) + 1;
        A.shelfH = std::max(A.shelfH, static_cast<u32>(h));
        A.dirty = true;
        ++A.revision;
    }
    if (sdf) stbtt_FreeSDF(sdf, nullptr);
    ++A.rasterized;
    A.entries[key] = e;
    out = e;
    return true;
}
} // namespace

const u8* glyph_atlas(u64& generation, bool& dirty) {
    Atlas& A = atlas();
    std::lock_guard<std::mutex> lock(A.mutex);
    generation = A.generation;
    dirty = A.dirty;
    return A.px.data();
}

u64 glyph_atlas_revision() noexcept {
    Atlas& A = atlas();
    std::lock_guard<std::mutex> lock(A.mutex);
    return A.revision;
}

u64 copy_glyph_atlas(std::vector<u8>& out, u64* generation) {
    Atlas& A = atlas();
    std::lock_guard<std::mutex> lock(A.mutex);
    out.assign(A.px.begin(), A.px.end());
    if (generation) *generation = A.generation;
    return A.revision;
}

void glyph_atlas_stats(u32& rasterized, u32& resets) noexcept {
    Atlas& A = atlas();
    std::lock_guard<std::mutex> lock(A.mutex);
    rasterized = A.rasterized;
    resets = A.resets;
}

void fallback_font_stats(u32& loaded, u64& bytes) noexcept {
    std::lock_guard<std::mutex> lock(g_fallbackMutex);
    loaded = g_fallbackLoads;
    bytes = g_fallbackBytes;
}

void glyph_atlas_clean() noexcept {
    Atlas& A = atlas();
    std::lock_guard<std::mutex> lock(A.mutex);
    A.dirty = false;
}

namespace {
// 0.5.3: o layout de uma camada de texto (shaping do HarfBuzz + quads do atlas) era
// refeito a cada quadro, dentro do preparo, com o modelo travado: ~15 vetores por
// camada e o HarfBuzz inteiro, mesmo com o texto parado. Aqui fica o resultado
// das últimas chamadas. A chave cobre tudo o que `place` e o laço abaixo leem
// (raster_key: conteúdo, fonte, tamanho, caixa, alinhamento, entrelinha,
// espaçamento, trechos, cor, vagas) mais a fonte, a margem e o nível dos glifos
// grandes. Os quads apontam para posições do atlas, que só mudam quando ele é
// refeito: a entrada vale para UMA geração do atlas. Igual à conta refeita, bit a
// bit (os quads saem dos mesmos glifos já no atlas). Guardado pela trava do atlas.
struct LayoutCacheEntry {
    u64 key = 0, generation = 0, lastUse = 0;
    bool ok = false;
    TextLayout layout;
};
struct LayoutCache {
    std::vector<LayoutCacheEntry> entries;
    u64 tick = 0;
    u64 hits = 0, misses = 0;
};
constexpr usize kLayoutCacheEntries = 64;
constexpr usize kLayoutCacheMaxQuads = 4096;   ///< texto enorme (legenda colada inteira): sem cache
LayoutCache& layout_cache() {
    static LayoutCache c;
    return c;
}
u64 layout_cache_key(const Font& font, const TextData& t, f32 pad, bool large) noexcept {
    u64 h = raster_key(t, 1.0f);
    auto mix = [&](u64 v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); };
    u32 padBits = 0;
    std::memcpy(&padBits, &pad, sizeof(padBits));
    mix(font.content_id());
    mix(padBits);
    mix(large ? 1u : 2u);
    return h;
}
} // namespace

bool layout_quads(const Font& font, const TextData& t, f32 pad, TextLayout& out, f32 shownPx) {
    const Font::Impl& f = font.impl();
    const bool wantLargeKey = shownPx >= kGlyphLargeFromPx;
    const u64 cacheKey = layout_cache_key(font, t, pad, wantLargeKey);
    {
        Atlas& A = atlas();
        std::lock_guard<std::mutex> lock(A.mutex);
        LayoutCache& cache = layout_cache();
        for (LayoutCacheEntry& e : cache.entries) {
            if (e.key != cacheKey || e.generation != A.generation) continue;
            e.lastUse = ++cache.tick;
            ++cache.hits;
            out = e.layout;
            return e.ok;
        }
        ++cache.misses;
    }
    Placed p;
    place(f, t, 1.0f, p);
    out = TextLayout{};
    out.pad = pad;
    out.lines = p.lines;
    out.contentWidth = std::ceil(p.width);
    out.contentHeight = std::ceil(p.height);
    out.width = std::max(1.0f, out.contentWidth + 2.0f * pad);
    out.height = std::max(1.0f, out.contentHeight + 2.0f * pad);
    {
        int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
        const bool hasCap = stbtt_GetCodepointBox(&f.info, 'H', &bx0, &by0, &bx1, &by1) != 0 && by1 > 0;
        out.capHeight = static_cast<f32>(hasCap ? by1 : f.ascent) * stbtt_ScaleForPixelHeight(&f.info, t.size) * (hasCap ? 1.0f : 0.8f);
    }
    // Palavra de cada caractere (separadas por espaço/quebra), em ordem lógica.
    const std::vector<u32> cps = decode_utf8(t.content);
    std::vector<u32> wordOf(cps.size() + 1, 0);
    u32 word = 0;
    bool inWord = false;
    for (usize i = 0; i < cps.size(); ++i) {
        const bool space = cps[i] == ' ' || cps[i] == '\t' || cps[i] == '\n' || cps[i] == 0x00A0 || cps[i] == '\r';
        if (!space && !inWord) inWord = true;
        if (space && inWord) { ++word; inWord = false; }
        wordOf[i] = word;
    }
    out.chars = static_cast<u32>(cps.size());
    out.words = word + (inWord ? 1u : 0u);
    Atlas& A = atlas();
    std::lock_guard<std::mutex> lock(A.mutex);
    // Tanto glifo grande que não cabe nem no atlas vazio: a última volta usa o nível normal.
    const bool wantLarge = shownPx >= kGlyphLargeFromPx;
    bool oversize = false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        const bool large = wantLarge && attempt < 2 && !oversize;
        const bool wasOversize = oversize;
        const f32 atlasK = large ? 1.0f / kGlyphLargeFactor : 1.0f;
        out.quads.clear();
        bool full = false;
        for (const Glyph& g : p.glyphs) {
            AtlasEntry e;
            if (!atlas_glyph(A, *g.font, g.id, e, large)) { full = true; break; }
            if (e.oversize && large) { oversize = true; break; }   // o texto todo no nível normal
            if (e.w == 0) continue;
            const f32 k = g.fs / stbtt_ScaleForPixelHeight(&g.font->info, kGlyphBasePx);
            const f32 box = k * atlasK;
            GlyphQuad q;
            q.penX = pad + g.x;
            q.baseline = pad + g.y;
            q.x0 = q.penX + static_cast<f32>(e.xoff) * box;
            q.y0 = q.baseline + static_cast<f32>(e.yoff) * box;
            q.x1 = q.x0 + static_cast<f32>(e.w) * box;
            q.y1 = q.y0 + static_cast<f32>(e.h) * box;
            const f32 inv = 1.0f / static_cast<f32>(kGlyphAtlasSize);
            q.u0 = static_cast<f32>(e.x) * inv;
            q.v0 = static_cast<f32>(e.y) * inv;
            q.u1 = static_cast<f32>(e.x + e.w) * inv;
            q.v1 = static_cast<f32>(e.y + e.h) * inv;
            q.k = k;
            q.advance = g.advance;
            q.lineIndex = g.line;
            q.charIndex = g.cluster;
            q.wordIndex = g.cluster < wordOf.size() ? wordOf[g.cluster] : 0;
            q.color = t.color;
            for (const TextSpan& sp : t.spans) if (sp.hasColor && g.cluster >= sp.start && g.cluster < sp.end) q.color = sp.color;
            out.quads.push_back(q);
        }
        if (oversize && !wasOversize) continue;   // refaz sem o nível grande; o atlas não encheu
        if (!full) break;
        std::fill(A.px.begin(), A.px.end(), 0);
        A.entries.clear();
        A.shelfX = A.shelfY = 1;
        A.shelfH = 0;
        ++A.generation;
        ++A.resets;
        A.dirty = true;
        ++A.revision;
    }
    const bool ok = !out.quads.empty();
    if (out.quads.size() <= kLayoutCacheMaxQuads) {
        LayoutCache& cache = layout_cache();
        // Entradas de outra geração do atlas não valem mais: saem primeiro.
        LayoutCacheEntry* slot = nullptr;
        for (LayoutCacheEntry& e : cache.entries) {
            if (e.key == cacheKey || e.generation != A.generation) { slot = &e; break; }
        }
        if (!slot && cache.entries.size() < kLayoutCacheEntries) slot = &cache.entries.emplace_back();
        if (!slot) {
            slot = &cache.entries.front();
            for (LayoutCacheEntry& e : cache.entries) if (e.lastUse < slot->lastUse) slot = &e;
        }
        slot->key = cacheKey;
        slot->generation = A.generation;
        slot->lastUse = ++cache.tick;
        slot->ok = ok;
        slot->layout = out;
    }
    return ok;
}

u64 layout_cache_hits() noexcept {
    std::lock_guard<std::mutex> lock(atlas().mutex);
    return layout_cache().hits;
}

u32 shaped_glyphs(const Font& font, const TextData& t, std::vector<ShapedGlyph>& out) {
    const Font::Impl& f = font.impl();
    Placed p;
    place(f, t, 1.0f, p);
    out.clear();
    // Linhas começam em x = 0 (como antes do place): tira o alinhamento da caixa.
    std::vector<f32> lineX(p.lines, 1e30f);
    for (const Glyph& g : p.glyphs) lineX[g.line] = std::min(lineX[g.line], g.x);
    for (const Glyph& g : p.glyphs) {
        ShapedGlyph s2;
        s2.glyph = static_cast<u32>(g.id);
        s2.cluster = g.cluster;
        s2.line = g.line;
        s2.x = t.alignment == 0 && t.boxMode == 0 ? g.x : g.x - lineX[g.line];
        s2.y = g.y - p.baselines[g.line];
        s2.fallback = g.font != &f;
        out.push_back(s2);
    }
    return static_cast<u32>(out.size());
}

u64 raster_key(const TextData& t, f32 scale) noexcept {
    u64 h = 1469598103934665603ull;
    auto mix = [&](const void* p, usize n) {
        const u8* b = static_cast<const u8*>(p);
        for (usize i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; }
    };
    mix(t.content.data(), t.content.size());
    mix(t.fontFamily.data(), t.fontFamily.size());
    mix(&t.fontWeight, sizeof(t.fontWeight));
    mix(&t.fontItalic, sizeof(t.fontItalic));
    mix(t.fontPath.data(), t.fontPath.size());
    mix(&t.size, sizeof(t.size));
    mix(&t.boxMode, sizeof(t.boxMode));
    mix(&t.box, sizeof(t.box));
    for (const TextSpan& sp : t.spans) mix(&sp, sizeof(sp));
    mix(&t.color, sizeof(t.color));
    mix(&t.strokeWidth, sizeof(t.strokeWidth));
    mix(&t.strokeColor, sizeof(t.strokeColor));
    mix(&t.alignment, sizeof(t.alignment));
    mix(&t.lineHeight, sizeof(t.lineHeight));
    mix(&t.tracking, sizeof(t.tracking));
    if (!t.charSlots.empty()) mix(t.charSlots.data(), t.charSlots.size() * sizeof(u32));   // v72: vagas do Character Alignment
    mix(&scale, sizeof(scale));
    return h;
}

bool rasterize(const Font& font, const TextData& t, f32 scale, TextRaster& out) {
    const Font::Impl& f = font.impl();
    scale = std::clamp(scale, 0.125f, 8.0f);
    Placed p;
    place(f, t, scale, p);
    const f32 stroke = std::max(0.0f, t.strokeWidth) * scale;
    const bool hasStroke = stroke > 0.0f && t.strokeColor.w > 0.0f;
    const i32 pad = static_cast<i32>(std::ceil(hasStroke ? stroke + 2.0f : 2.0f));
    const i32 W = std::max(1, static_cast<i32>(std::ceil(p.width)) + 2 * pad);
    const i32 H = std::max(1, static_cast<i32>(std::ceil(p.height)) + 2 * pad);
    if (static_cast<i64>(W) * H > 4096ll * 4096ll) return false;

    std::vector<u8> fill(static_cast<usize>(W) * H, 0);
    // Distância ao contorno (px de textura, positiva fora), só com contorno.
    std::vector<f32> dist;
    if (hasStroke) dist.assign(static_cast<usize>(W) * H, 1e9f);
    const i32 sdfPad = static_cast<i32>(std::ceil(stroke)) + 2;
    const f32 onedge = 128.0f;
    const f32 distScale = 127.0f / static_cast<f32>(sdfPad);

    {
        const f32 x = static_cast<f32>(pad), baseline = static_cast<f32>(pad);
        for (const Glyph& gl : p.glyphs) {
            const stbtt_fontinfo* gi = &gl.font->info;
            const f32 gfs = gl.fs;
            const f32 gx = x + gl.x, gy = baseline + gl.y;
            const f32 xs = gx - std::floor(gx);
            int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            stbtt_GetGlyphBitmapBoxSubpixel(gi, gl.id, gfs, gfs, xs, 0.0f, &x0, &y0, &x1, &y1);
            const int gw = x1 - x0, gh = y1 - y0;
            const int ox = static_cast<int>(std::floor(gx)) + x0;
            const int oy = static_cast<int>(std::floor(gy)) + y0;
            if (gw > 0 && gh > 0) {
                std::vector<u8> g(static_cast<usize>(gw) * gh);
                stbtt_MakeGlyphBitmapSubpixel(gi, g.data(), gw, gh, gw, gfs, gfs, xs, 0.0f, gl.id);
                for (int yy = 0; yy < gh; ++yy) {
                    const int py = oy + yy;
                    if (py < 0 || py >= H) continue;
                    for (int xx = 0; xx < gw; ++xx) {
                        const int px = ox + xx;
                        if (px < 0 || px >= W) continue;
                        u8& d = fill[static_cast<usize>(py) * W + px];
                        d = std::max(d, g[static_cast<usize>(yy) * gw + xx]);
                    }
                }
            }
            if (hasStroke) {
                int sw = 0, sh = 0, sx = 0, sy = 0;
                u8* sdf = glyph_sdf(gi, gfs, gl.id, sdfPad, static_cast<u8>(onedge), distScale, &sw, &sh, &sx, &sy);
                if (sdf) {
                    const int bx = static_cast<int>(std::floor(gx)) + sx;
                    const int by = static_cast<int>(std::floor(gy)) + sy;
                    for (int yy = 0; yy < sh; ++yy) {
                        const int py = by + yy;
                        if (py < 0 || py >= H) continue;
                        for (int xx = 0; xx < sw; ++xx) {
                            const int px = bx + xx;
                            if (px < 0 || px >= W) continue;
                            const f32 dd = (onedge - static_cast<f32>(sdf[yy * sw + xx])) / distScale;
                            f32& cur = dist[static_cast<usize>(py) * W + px];
                            cur = std::min(cur, dd);
                        }
                    }
                    stbtt_FreeSDF(sdf, nullptr);
                }
            }
        }
    }

    // Composição: preenchimento por cima do contorno (alfa reto, sRGB).
    out.rgba.assign(static_cast<usize>(W) * H * 4, 0);
    const Vec4 fc = t.color, sc = t.strokeColor;
    for (usize i = 0; i < static_cast<usize>(W) * H; ++i) {
        const f32 fa = static_cast<f32>(fill[i]) / 255.0f * fc.w;
        f32 sa = 0.0f;
        if (hasStroke) sa = std::clamp(stroke + 0.5f - dist[i], 0.0f, 1.0f) * sc.w;
        const f32 a = fa + sa * (1.0f - fa);
        if (a <= 0.0f) continue;
        const f32 r = (fc.x * fa + sc.x * sa * (1.0f - fa)) / a;
        const f32 g = (fc.y * fa + sc.y * sa * (1.0f - fa)) / a;
        const f32 b = (fc.z * fa + sc.z * sa * (1.0f - fa)) / a;
        u8* o = out.rgba.data() + i * 4;
        o[0] = static_cast<u8>(std::lround(std::clamp(r, 0.0f, 1.0f) * 255.0f));
        o[1] = static_cast<u8>(std::lround(std::clamp(g, 0.0f, 1.0f) * 255.0f));
        o[2] = static_cast<u8>(std::lround(std::clamp(b, 0.0f, 1.0f) * 255.0f));
        o[3] = static_cast<u8>(std::lround(std::clamp(a, 0.0f, 1.0f) * 255.0f));
    }
    out.width = static_cast<u32>(W);
    out.height = static_cast<u32>(H);
    out.layerWidth = static_cast<f32>(W) / scale;
    out.layerHeight = static_cast<f32>(H) / scale;
    out.padding = static_cast<f32>(pad) / scale;
    return true;
}

// =============================================================================
// AE animation (v68): keys do texto-fonte (sempre congelados).
// =============================================================================
i32 source_key_index(const TextData& t, i64 localFrame) noexcept {
    const auto& keys = t.sourceKeys;
    if (keys.empty()) return -1;
    const auto it = std::upper_bound(keys.begin(), keys.end(), localFrame,
                                     [](i64 f, const TextKey& k) { return f < k.frame; });
    return it == keys.begin() ? 0 : static_cast<i32>(it - keys.begin()) - 1;
}

bool apply_source_text(const TextData& t, i64 localFrame, TextData& out) {
    const i32 at = source_key_index(t, localFrame);
    if (at < 0) return false;
    const TextKey& k = t.sourceKeys[static_cast<usize>(at)];
    if (&out != &t) out = t;
    out.content = k.content;
    out.spans = k.spans;
    out.size = k.size;
    out.color = k.color;
    out.strokeWidth = k.strokeWidth;
    out.strokeColor = k.strokeColor;
    out.fontFamily = k.fontFamily;
    out.fontWeight = k.fontWeight;
    out.fontItalic = k.fontItalic;
    out.fontPath = k.fontPath;
    out.alignment = k.alignment;
    return true;
}

void capture_source_key(const TextData& t, TextKey& key) {
    key.content = t.content;
    key.spans = t.spans;
    key.size = t.size;
    key.color = t.color;
    key.strokeWidth = t.strokeWidth;
    key.strokeColor = t.strokeColor;
    key.fontFamily = t.fontFamily;
    key.fontWeight = t.fontWeight;
    key.fontItalic = t.fontItalic;
    key.fontPath = t.fontPath;
    key.alignment = t.alignment;
}

u32 upsert_source_key(TextData& t, TextKey key) {
    auto& keys = t.sourceKeys;
    const auto it = std::lower_bound(keys.begin(), keys.end(), key.frame,
                                     [](const TextKey& k, i64 f) { return k.frame < f; });
    if (it != keys.end() && it->frame == key.frame) {
        *it = std::move(key);
        return static_cast<u32>(it - keys.begin());
    }
    return static_cast<u32>(keys.insert(it, std::move(key)) - keys.begin());
}

} // namespace aurea::text
