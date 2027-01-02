// =============================================================================
//  Aurea / effects / FaceRigParts.cpp
//
//  Rig 2D de rosto v2 (effects/FaceRigParts.hpp): separar a imagem em partes
//  como um artista de rig, preencher o que cada parte esconde e o movimento de
//  cada parte. Sem IA, determinístico, tudo na CPU:
//
//   1. Cores em Lab; modelo de pele pelas amostras das bochechas/queixo (âncoras
//      do v1); paleta do cabelo pela faixa do topo da silhueta (k-médias).
//   2. Rótulos por prioridade: óculos (estrutura fina de cor própria que cruza
//      os dois olhos, achada pela ponte entre eles), olhos (branco neutro,
//      íris colorida/escura num disco, cílios escuros acima), boca (buraco na
//      pele perto da âncora, com os buracos dela preenchidos: dentes),
//      sobrancelhas, nariz, cabelo (núcleo grosso: o contorno fino não conta),
//      pele, corpo abaixo do queixo; o resto (contornos, fios soltos) herda do
//      vizinho mais perto.
//   3. Topologia: cabelo dentro do contorno do rosto = franja; cabelo abaixo
//      do queixo na frente do corpo = mechas; o resto = cabelo de trás. Pele
//      abaixo do queixo = pescoço (na coluna dele) ou corpo (mãos).
//   4. Pertinência suave (3×3) e alfa de cada parte resolvido de trás para a
//      frente para que a composição "sobre" devolva a imagem; atrás das partes
//      da frente, a parte de trás é preenchida (empurra-puxa + membrana) e a
//      cor da borda da parte da frente é separada da de trás (sem fantasma).
// =============================================================================
#include "aurea/effects/FaceRigParts.hpp"
#include "aurea/ai/Inpaint.hpp"
#include "aurea/effects/FaceRigLimbs.hpp"
#include "character/TraceTools.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>

namespace aurea::face_rig {
namespace {

constexpr u8 kNone = 255;

f32 sstep(f32 e0, f32 e1, f32 x) noexcept {
    if (e0 == e1) return x < e0 ? 0.0f : 1.0f;
    const f32 t = saturate((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

Vec2 rot(Vec2 v, f32 a) noexcept {
    const f32 c = std::cos(a), s = std::sin(a);
    return {c * v.x - s * v.y, s * v.x + c * v.y};
}

// --- Cor -------------------------------------------------------------------------

struct LabTable {
    f32 lin[256];
    LabTable() noexcept {
        for (u32 i = 0; i < 256; ++i) {
            const f32 c = static_cast<f32>(i) / 255.0f;
            lin[i] = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
        }
    }
};

f32 srgb_to_linear(u8 v) noexcept {
    static const LabTable table;
    return table.lin[v];
}

u8 linear_to_srgb8(f32 v) noexcept {
    const f32 x = saturate(v);
    const f32 s = x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f;
    return static_cast<u8>(std::lround(saturate(s) * 255.0f));
}

f32 lab_f(f32 t) noexcept { return t > 0.008856f ? std::cbrt(t) : 7.787f * t + 16.0f / 116.0f; }

void to_lab(u8 r8, u8 g8, u8 b8, f32& L, f32& A, f32& B) noexcept {
    static const LabTable table;
    const f32 r = table.lin[r8], g = table.lin[g8], b = table.lin[b8];
    const f32 x = (0.4124f * r + 0.3576f * g + 0.1805f * b) / 0.95047f;
    const f32 y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    const f32 z = (0.0193f * r + 0.1192f * g + 0.9505f * b) / 1.08883f;
    const f32 fx = lab_f(x), fy = lab_f(y), fz = lab_f(z);
    L = 116.0f * fy - 16.0f;
    A = 500.0f * (fx - fy);
    B = 200.0f * (fy - fz);
}

struct Canvas {
    u32 w = 0, h = 0;
    usize n = 0;
    const u8* rgba = nullptr;
    std::vector<f32> L, A, B, alpha;
    std::vector<u8> fg;    ///< figura (alfa ≥ 0,5, ou tudo sem transparência)
    std::vector<u8> vis;   ///< qualquer alfa
    bool hasAlpha = false;
    [[nodiscard]] usize at(i32 x, i32 y) const noexcept { return static_cast<usize>(y) * w + static_cast<usize>(x); }
    [[nodiscard]] f32 chroma(usize i) const noexcept { return std::sqrt(A[i] * A[i] + B[i] * B[i]); }
};

Canvas make_canvas(const u8* rgba, u32 w, u32 h) {
    Canvas c;
    c.w = w;
    c.h = h;
    c.n = static_cast<usize>(w) * h;
    c.rgba = rgba;
    c.L.resize(c.n);
    c.A.resize(c.n);
    c.B.resize(c.n);
    c.alpha.resize(c.n);
    c.fg.assign(c.n, 0);
    c.vis.assign(c.n, 0);
    usize clear = 0;
    for (usize i = 0; i < c.n; ++i) {
        const u8* p = rgba + i * 4;
        to_lab(p[0], p[1], p[2], c.L[i], c.A[i], c.B[i]);
        c.alpha[i] = static_cast<f32>(p[3]) / 255.0f;
        clear += p[3] < 128 ? 1u : 0u;
    }
    c.hasAlpha = clear * 100 > c.n * 3;
    for (usize i = 0; i < c.n; ++i) {
        c.vis[i] = c.alpha[i] > 0.0f ? 1 : 0;
        c.fg[i] = !c.hasAlpha || c.alpha[i] >= 0.5f ? 1 : 0;
    }
    return c;
}

// --- Máscaras --------------------------------------------------------------------

struct Box {
    i32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;   ///< [x0, x1) × [y0, y1)
    [[nodiscard]] bool empty() const noexcept { return x1 <= x0 || y1 <= y0; }
};

Box box_of(f32 x0, f32 y0, f32 x1, f32 y1, u32 w, u32 h) noexcept {
    Box b;
    b.x0 = std::clamp(static_cast<i32>(std::floor(x0)), 0, static_cast<i32>(w));
    b.y0 = std::clamp(static_cast<i32>(std::floor(y0)), 0, static_cast<i32>(h));
    b.x1 = std::clamp(static_cast<i32>(std::ceil(x1)), 0, static_cast<i32>(w));
    b.y1 = std::clamp(static_cast<i32>(std::ceil(y1)), 0, static_cast<i32>(h));
    return b;
}

bool in_ellipse(f32 x, f32 y, Vec2 c, Vec2 r) noexcept {
    const f32 a = (x - c.x) / std::max(r.x, 0.5f), b = (y - c.y) / std::max(r.y, 0.5f);
    return a * a + b * b <= 1.0f;
}

struct Comp {
    u32 n = 0;
    i32 x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
    f64 sx = 0.0, sy = 0.0;
    [[nodiscard]] f32 cx() const noexcept { return static_cast<f32>(sx / std::max<u32>(n, 1)); }
    [[nodiscard]] f32 cy() const noexcept { return static_cast<f32>(sy / std::max<u32>(n, 1)); }
};

/// Componentes de `mask` (≠ 0) dentro de `b`. `id` (tamanho da imagem) recebe
/// 1..N (0 = fora). Ordem de varredura: determinística.
u32 components(const std::vector<u8>& mask, u32 w, Box b, bool eight, std::vector<i32>& id, std::vector<Comp>& out) {
    id.assign(mask.size(), 0);
    out.clear();
    std::vector<usize> stack;
    for (i32 y = b.y0; y < b.y1; ++y)
        for (i32 x = b.x0; x < b.x1; ++x) {
            const usize s = static_cast<usize>(y) * w + static_cast<usize>(x);
            if (!mask[s] || id[s]) continue;
            Comp c;
            const i32 label = static_cast<i32>(out.size()) + 1;
            id[s] = label;
            stack.push_back(s);
            while (!stack.empty()) {
                const usize k = stack.back();
                stack.pop_back();
                const i32 kx = static_cast<i32>(k % w), ky = static_cast<i32>(k / w);
                ++c.n;
                c.sx += kx;
                c.sy += ky;
                c.x0 = std::min(c.x0, kx); c.x1 = std::max(c.x1, kx);
                c.y0 = std::min(c.y0, ky); c.y1 = std::max(c.y1, ky);
                for (i32 dy = -1; dy <= 1; ++dy)
                    for (i32 dx = -1; dx <= 1; ++dx) {
                        if ((dx == 0 && dy == 0) || (!eight && dx != 0 && dy != 0)) continue;
                        const i32 nx = kx + dx, ny = ky + dy;
                        if (nx < b.x0 || ny < b.y0 || nx >= b.x1 || ny >= b.y1) continue;
                        const usize q = static_cast<usize>(ny) * w + static_cast<usize>(nx);
                        if (!mask[q] || id[q]) continue;
                        id[q] = label;
                        stack.push_back(q);
                    }
            }
            out.push_back(c);
        }
    return static_cast<u32>(out.size());
}

/// Máximo (dilatar) ou mínimo (erodir) numa janela quadrada de raio `r`.
void morph(std::vector<u8>& m, u32 w, u32 h, i32 r, bool dilate) {
    if (r <= 0) return;
    std::vector<u8> tmp(m.size());
    const i32 W = static_cast<i32>(w), H = static_cast<i32>(h);
    const i32 full = 2 * r + 1;
    for (i32 y = 0; y < H; ++y) {
        i32 count = 0;
        const usize row = static_cast<usize>(y) * w;
        for (i32 x = -r; x < W + r; ++x) {
            const i32 add = x + r, sub = x - r - 1;
            if (add >= 0 && add < W && m[row + add]) ++count;
            if (sub >= 0 && sub < W && m[row + sub]) --count;
            if (x >= 0 && x < W) tmp[row + x] = dilate ? (count > 0) : (count == full);
        }
    }
    for (i32 x = 0; x < W; ++x) {
        i32 count = 0;
        for (i32 y = -r; y < H + r; ++y) {
            const i32 add = y + r, sub = y - r - 1;
            if (add >= 0 && add < H && tmp[static_cast<usize>(add) * w + x]) ++count;
            if (sub >= 0 && sub < H && tmp[static_cast<usize>(sub) * w + x]) --count;
            if (y >= 0 && y < H) m[static_cast<usize>(y) * w + x] = dilate ? (count > 0) : (count == full);
        }
    }
}

f32 cross(Vec2 o, Vec2 a, Vec2 b) noexcept { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); }

/// Fecho convexo (cadeia monótona) rasterizado: 1 dentro.
std::vector<u8> hull_mask(std::vector<Vec2> pts, u32 w, u32 h) {
    std::vector<u8> m(static_cast<usize>(w) * h, 0);
    if (pts.size() < 3) return m;
    std::sort(pts.begin(), pts.end(), [](Vec2 a, Vec2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    std::vector<Vec2> hull(2 * pts.size());
    usize k = 0;
    for (usize i = 0; i < pts.size(); ++i) {
        while (k >= 2 && cross(hull[k - 2], hull[k - 1], pts[i]) <= 0.0f) --k;
        hull[k++] = pts[i];
    }
    for (usize i = pts.size() - 1, t = k + 1; i-- > 0;) {
        while (k >= t && cross(hull[k - 2], hull[k - 1], pts[i]) <= 0.0f) --k;
        hull[k++] = pts[i];
    }
    hull.resize(k > 0 ? k - 1 : 0);
    if (hull.size() < 3) return m;
    f32 ymin = 1e30f, ymax = -1e30f;
    for (const Vec2& p : hull) { ymin = std::min(ymin, p.y); ymax = std::max(ymax, p.y); }
    const i32 ya = std::max(0, static_cast<i32>(std::floor(ymin))), yb = std::min(static_cast<i32>(h) - 1, static_cast<i32>(std::ceil(ymax)));
    for (i32 y = ya; y <= yb; ++y) {
        const f32 fy = static_cast<f32>(y) + 0.5f;
        f32 xa = 1e30f, xb = -1e30f;
        for (usize i = 0; i < hull.size(); ++i) {
            const Vec2 a = hull[i], b = hull[(i + 1) % hull.size()];
            if ((a.y <= fy && b.y >= fy) || (b.y <= fy && a.y >= fy)) {
                const f32 t = std::fabs(b.y - a.y) < 1e-6f ? 0.0f : (fy - a.y) / (b.y - a.y);
                const f32 x = a.x + t * (b.x - a.x);
                if (std::fabs(b.y - a.y) < 1e-6f) { xa = std::min({xa, a.x, b.x}); xb = std::max({xb, a.x, b.x}); }
                else { xa = std::min(xa, x); xb = std::max(xb, x); }
            }
        }
        if (xb < xa) continue;
        const i32 x0 = std::max(0, static_cast<i32>(std::ceil(xa - 0.5f))), x1 = std::min(static_cast<i32>(w) - 1, static_cast<i32>(std::floor(xb - 0.5f)));
        for (i32 x = x0; x <= x1; ++x) m[static_cast<usize>(y) * w + x] = 1;
    }
    return m;
}

/// Pontos das pontas de cada linha da máscara (o fecho convexo só precisa deles).
void row_extremes(const std::vector<u8>& m, u32 w, u32 h, std::vector<Vec2>& pts) {
    for (u32 y = 0; y < h; ++y) {
        i32 a = -1, b = -1;
        for (u32 x = 0; x < w; ++x)
            if (m[static_cast<usize>(y) * w + x]) { if (a < 0) a = static_cast<i32>(x); b = static_cast<i32>(x); }
        if (a < 0) continue;
        pts.push_back(Vec2{static_cast<f32>(a), static_cast<f32>(y)});
        pts.push_back(Vec2{static_cast<f32>(b) + 1.0f, static_cast<f32>(y)});
        pts.push_back(Vec2{static_cast<f32>(a), static_cast<f32>(y) + 1.0f});
        pts.push_back(Vec2{static_cast<f32>(b) + 1.0f, static_cast<f32>(y) + 1.0f});
    }
}

f32 median(std::vector<f32> v) {
    if (v.empty()) return 0.0f;
    const usize k = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

f32 percentile(std::vector<f32> v, f32 q) {
    if (v.empty()) return 0.0f;
    const usize k = std::min(v.size() - 1, static_cast<usize>(q * static_cast<f32>(v.size())));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

struct LabColor {
    f32 L = 0.0f, a = 0.0f, b = 0.0f;
};

f32 dist_lab(const Canvas& c, usize i, const LabColor& k, f32 wl) noexcept {
    const f32 dl = (c.L[i] - k.L) * wl, da = c.A[i] - k.a, db = c.B[i] - k.b;
    return std::sqrt(dl * dl + da * da + db * db);
}

/// k-médias determinístico (início pelos quantis da luminância).
std::vector<LabColor> kmeans(const std::vector<LabColor>& s, u32 k, f32 wl) {
    std::vector<LabColor> c;
    if (s.empty() || k == 0) return c;
    std::vector<LabColor> sorted = s;
    std::stable_sort(sorted.begin(), sorted.end(), [](const LabColor& a, const LabColor& b) { return a.L < b.L; });
    for (u32 i = 0; i < k; ++i) c.push_back(sorted[std::min(sorted.size() - 1, (2 * i + 1) * sorted.size() / (2 * k))]);
    std::vector<u32> owner(s.size(), 0);
    for (u32 it = 0; it < 10; ++it) {
        std::vector<f64> sum(k * 3, 0.0);
        std::vector<u32> cnt(k, 0);
        for (usize i = 0; i < s.size(); ++i) {
            f32 best = 1e30f;
            for (u32 j = 0; j < k; ++j) {
                const f32 dl = (s[i].L - c[j].L) * wl, da = s[i].a - c[j].a, db = s[i].b - c[j].b;
                const f32 d = dl * dl + da * da + db * db;
                if (d < best) { best = d; owner[i] = j; }
            }
            sum[owner[i] * 3] += s[i].L; sum[owner[i] * 3 + 1] += s[i].a; sum[owner[i] * 3 + 2] += s[i].b;
            ++cnt[owner[i]];
        }
        for (u32 j = 0; j < k; ++j)
            if (cnt[j]) c[j] = LabColor{static_cast<f32>(sum[j * 3] / cnt[j]), static_cast<f32>(sum[j * 3 + 1] / cnt[j]), static_cast<f32>(sum[j * 3 + 2] / cnt[j])};
    }
    // Só os grupos que pesam (≥ 4 % das amostras).
    std::vector<u32> cnt(k, 0);
    for (u32 o : owner) ++cnt[o];
    std::vector<LabColor> kept;
    for (u32 j = 0; j < k; ++j)
        if (cnt[j] * 100 >= s.size() * 4) kept.push_back(c[j]);
    return kept;
}

/// O que está em cada pixel antes da topologia.
enum Kind : u8 {
    kKindHair = 200,   ///< cabelo (franja/mechas/trás decidido depois)
    kKindSkin,         ///< pele (rosto/pescoço/orelha/corpo decidido depois)
};

bool front_of(u32 a, u32 b) noexcept { return a > b; }

/// Pertinência suave de um pixel: até 9 papéis com pesos (soma 1), na ordem de desenho.
struct Mix {
    u32 count = 0;
    u8 role[9]{};
    f32 m[9]{};
};

Mix mix_at(const std::vector<u8>& labels, u32 w, u32 h, i32 x, i32 y) noexcept {
    static constexpr f32 kTent[3] = {1.0f, 2.0f, 1.0f};
    Mix mx;
    f32 total = 0.0f;
    for (i32 dy = -1; dy <= 1; ++dy)
        for (i32 dx = -1; dx <= 1; ++dx) {
            const i32 nx = x + dx, ny = y + dy;
            if (nx < 0 || ny < 0 || nx >= static_cast<i32>(w) || ny >= static_cast<i32>(h)) continue;
            const u8 r = labels[static_cast<usize>(ny) * w + static_cast<usize>(nx)];
            if (r == kNone) continue;
            const f32 wt = kTent[dx + 1] * kTent[dy + 1];
            total += wt;
            u32 j = 0;
            while (j < mx.count && mx.role[j] != r) ++j;
            if (j == mx.count) { mx.role[j] = r; mx.m[j] = 0.0f; ++mx.count; }
            mx.m[j] += wt;
        }
    if (total <= 0.0f) return mx;
    for (u32 j = 0; j < mx.count; ++j) mx.m[j] /= total;
    // Ordem de desenho (de trás para a frente), estável.
    for (u32 a = 1; a < mx.count; ++a)
        for (u32 b = a; b > 0 && mx.role[b - 1] > mx.role[b]; --b) {
            std::swap(mx.role[b - 1], mx.role[b]);
            std::swap(mx.m[b - 1], mx.m[b]);
        }
    return mx;
}

/// Parte em construção: cor reta (3 floats) e alfa numa caixa da imagem.
struct Layer {
    Box box;
    std::vector<f32> rgb, a;
    [[nodiscard]] bool has(i32 x, i32 y) const noexcept { return x >= box.x0 && y >= box.y0 && x < box.x1 && y < box.y1; }
    [[nodiscard]] usize at(i32 x, i32 y) const noexcept {
        return static_cast<usize>(y - box.y0) * static_cast<usize>(box.x1 - box.x0) + static_cast<usize>(x - box.x0);
    }
};

void report(SplitProgress p, void* ctx, f32 v) {
    if (p) p(ctx, v);
}

} // namespace

// =============================================================================
//  Nomes e propriedades
// =============================================================================

const char* part_name(u32 role) noexcept {
    static const char* const kNames[kPartRoleCount] = {
        "Fundo", "Cabelo de trás", "Corpo", "Pescoço", "Rosto", "Orelhas",
        "Branco do olho esquerdo", "Branco do olho direito", "Íris esquerda", "Íris direita",
        "Cílios esquerdos", "Cílios direitos", "Sobrancelha esquerda", "Sobrancelha direita",
        "Nariz", "Boca", "Franja", "Mechas", "Óculos", "Acessório",
        "Braço esquerdo", "Braço direito", "Perna esquerda", "Perna direita",
    };
    return role < kPartRoleCount ? kNames[role] : "Parte";
}

f32 part_default_depth(u32 role) noexcept {
    switch (role) {
        case kPartHairBack: case kPartSideLocks: return -0.25f;
        case kPartEars: return -0.1f;
        // O olho, a boca e a sobrancelha andam colados na pele do rosto (já seguem
        // a cúpula dele): as peças levam um pouco de pele em volta, e qualquer
        // profundidade a mais fazia essa pele escorregar e mostrar a emenda ao virar
        // a cabeça. O branco, a íris e os cílios juntos: nada escondido sai de baixo.
        case kPartEyeWhiteL: case kPartEyeWhiteR: case kPartIrisL: case kPartIrisR:
        case kPartLashL: case kPartLashR: return 0.0f;
        case kPartBrowL: case kPartBrowR: return 0.0f;
        case kPartNose: return 0.04f;
        case kPartMouth: return 0.0f;
        case kPartHairFront: case kPartAccessory: return 0.06f;
        case kPartGlasses: return 0.3f;
        default: return 0.0f;
    }
}

// O acessório (laço, presilha) balança com a franja em que está preso.
bool part_is_hair(u32 role) noexcept { return role == kPartHairBack || role == kPartHairFront || role == kPartSideLocks || role == kPartAccessory; }

bool part_in_head(u32 role) noexcept {
    return role == kPartFace || role == kPartEars || (role >= kPartEyeWhiteL && role <= kPartMouth) || role == kPartHairFront
        || role == kPartGlasses || role == kPartAccessory;
}

// =============================================================================
//  Preenchimento
// =============================================================================

bool inpaint_fill(std::vector<f32>& rgb, const std::vector<u8>& known, const std::vector<u8>& region, u32 w, u32 h) {
    const usize n = static_cast<usize>(w) * h;
    if (!w || !h || rgb.size() < n * 3 || known.size() < n || region.size() < n) return false;
    std::vector<u8> px(n * 3);
    for (usize i = 0; i < n * 3; ++i) px[i] = linear_to_srgb8(rgb[i]);
    if (!ai::inpaint_rgb(px.data(), w, h, known.data(), region.data())) return false;
    // A rede treinou em fotos: num buraco grande de desenho chapado ela inventa
    // coisas (prédio na camiseta). Vale o que ela pinta perto do que se vê e nas
    // cores que já existem em volta; longe disso fica o preenchimento liso, que já
    // está em `rgb`.
    std::array<std::array<f32, 3>, 16> pal{};
    u32 palN = 0;
    {
        std::vector<std::array<f32, 3>> sample;
        usize count = 0;
        for (usize i = 0; i < n; ++i) count += known[i] && !region[i];
        if (!count) return false;
        const usize stride = std::max<usize>(1, count / 24000);
        usize k = 0;
        for (usize i = 0; i < n; ++i)
            if (known[i] && !region[i] && (k++ % stride) == 0)
                sample.push_back({px[i * 3] / 255.0f, px[i * 3 + 1] / 255.0f, px[i * 3 + 2] / 255.0f});
        palN = static_cast<u32>(std::min<usize>(pal.size(), sample.size()));
        for (u32 c = 0; c < palN; ++c) pal[c] = sample[(static_cast<usize>(c) * sample.size()) / palN];
        for (u32 it = 0; it < 8; ++it) {
            std::array<std::array<f64, 4>, 16> acc{};
            for (const auto& q : sample) {
                u32 best = 0;
                f32 bd = 1e9f;
                for (u32 c = 0; c < palN; ++c) {
                    const f32 d = (q[0] - pal[c][0]) * (q[0] - pal[c][0]) + (q[1] - pal[c][1]) * (q[1] - pal[c][1]) + (q[2] - pal[c][2]) * (q[2] - pal[c][2]);
                    if (d < bd) { bd = d; best = c; }
                }
                for (u32 k2 = 0; k2 < 3; ++k2) acc[best][k2] += q[k2];
                acc[best][3] += 1.0;
            }
            for (u32 c = 0; c < palN; ++c)
                if (acc[c][3] > 0.0)
                    for (u32 k2 = 0; k2 < 3; ++k2) pal[c][k2] = static_cast<f32>(acc[c][k2] / acc[c][3]);
        }
    }
    // Distância (px) até o que se vê: duas varreduras de chanfro.
    std::vector<f32> far(n, 1e9f);
    for (usize i = 0; i < n; ++i) if (known[i] && !region[i]) far[i] = 0.0f;
    const i32 W = static_cast<i32>(w), H = static_cast<i32>(h);
    for (i32 y = 0; y < H; ++y)
        for (i32 x = 0; x < W; ++x) {
            f32& d = far[static_cast<usize>(y) * w + x];
            if (x > 0) d = std::min(d, far[static_cast<usize>(y) * w + x - 1] + 1.0f);
            if (y > 0) d = std::min(d, far[static_cast<usize>(y - 1) * w + x] + 1.0f);
            if (x > 0 && y > 0) d = std::min(d, far[static_cast<usize>(y - 1) * w + x - 1] + 1.4142f);
            if (x + 1 < W && y > 0) d = std::min(d, far[static_cast<usize>(y - 1) * w + x + 1] + 1.4142f);
        }
    for (i32 y = H; y-- > 0;)
        for (i32 x = W; x-- > 0;) {
            f32& d = far[static_cast<usize>(y) * w + x];
            if (x + 1 < W) d = std::min(d, far[static_cast<usize>(y) * w + x + 1] + 1.0f);
            if (y + 1 < H) d = std::min(d, far[static_cast<usize>(y + 1) * w + x] + 1.0f);
            if (x + 1 < W && y + 1 < H) d = std::min(d, far[static_cast<usize>(y + 1) * w + x + 1] + 1.4142f);
            if (x > 0 && y + 1 < H) d = std::min(d, far[static_cast<usize>(y + 1) * w + x - 1] + 1.4142f);
        }
    const f32 reach = std::max(12.0f, 0.08f * static_cast<f32>(std::max(w, h)));
    for (usize i = 0; i < n; ++i) {
        if (!region[i]) continue;
        const f32 q[3] = {px[i * 3] / 255.0f, px[i * 3 + 1] / 255.0f, px[i * 3 + 2] / 255.0f};
        f32 bd = 1e9f;
        for (u32 c = 0; c < palN; ++c)
            bd = std::min(bd, (q[0] - pal[c][0]) * (q[0] - pal[c][0]) + (q[1] - pal[c][1]) * (q[1] - pal[c][1]) + (q[2] - pal[c][2]) * (q[2] - pal[c][2]));
        const f32 known_color = 1.0f - sstep(0.07f, 0.14f, std::sqrt(bd));
        const f32 near = 1.0f - sstep(0.5f * reach, reach, far[i]);
        const f32 t = known_color * near;
        for (u32 k = 0; k < 3; ++k) rgb[i * 3 + k] += t * (srgb_to_linear(px[i * 3 + k]) - rgb[i * 3 + k]);
    }
    return true;
}

void membrane_fill(std::vector<f32>& rgb, const std::vector<u8>& known, const std::vector<u8>& region, u32 w, u32 h) {
    if (!w || !h || rgb.size() < static_cast<usize>(w) * h * 3) return;
    // Pirâmide empurra-puxa: cada nível guarda cor ponderada e peso (≤ 1).
    struct Level {
        u32 w, h;
        std::vector<f32> c, wt;
    };
    std::vector<Level> pyr;
    {
        Level l0{w, h, std::vector<f32>(static_cast<usize>(w) * h * 3, 0.0f), std::vector<f32>(static_cast<usize>(w) * h, 0.0f)};
        usize any = 0;
        for (usize i = 0; i < static_cast<usize>(w) * h; ++i)
            if (known[i]) {
                l0.wt[i] = 1.0f;
                for (u32 k = 0; k < 3; ++k) l0.c[i * 3 + k] = rgb[i * 3 + k];
                ++any;
            }
        if (!any) return;
        pyr.push_back(std::move(l0));
    }
    while (pyr.back().w > 1 || pyr.back().h > 1) {
        const Level& f = pyr.back();
        Level c{(f.w + 1) / 2, (f.h + 1) / 2, {}, {}};
        c.c.assign(static_cast<usize>(c.w) * c.h * 3, 0.0f);
        c.wt.assign(static_cast<usize>(c.w) * c.h, 0.0f);
        for (u32 y = 0; y < c.h; ++y)
            for (u32 x = 0; x < c.w; ++x) {
                f32 sw = 0.0f, s[3] = {0, 0, 0};
                for (u32 dy = 0; dy < 2; ++dy)
                    for (u32 dx = 0; dx < 2; ++dx) {
                        const u32 fx = std::min(f.w - 1, 2 * x + dx), fy = std::min(f.h - 1, 2 * y + dy);
                        const usize i = static_cast<usize>(fy) * f.w + fx;
                        sw += f.wt[i];
                        for (u32 k = 0; k < 3; ++k) s[k] += f.wt[i] * f.c[i * 3 + k];
                    }
                const usize o = static_cast<usize>(y) * c.w + x;
                if (sw > 0.0f)
                    for (u32 k = 0; k < 3; ++k) c.c[o * 3 + k] = s[k] / sw;
                c.wt[o] = std::min(1.0f, sw);
            }
        pyr.push_back(std::move(c));
    }
    // Puxar: o buraco de cada nível vem do nível de cima (bilinear).
    for (usize li = pyr.size() - 1; li-- > 0;) {
        Level& f = pyr[li];
        const Level& c = pyr[li + 1];
        for (u32 y = 0; y < f.h; ++y)
            for (u32 x = 0; x < f.w; ++x) {
                const usize i = static_cast<usize>(y) * f.w + x;
                const f32 wt = f.wt[i];
                if (wt >= 1.0f) continue;
                const f32 sx = std::clamp((static_cast<f32>(x) + 0.5f) * 0.5f - 0.5f, 0.0f, static_cast<f32>(c.w - 1));
                const f32 sy = std::clamp((static_cast<f32>(y) + 0.5f) * 0.5f - 0.5f, 0.0f, static_cast<f32>(c.h - 1));
                const u32 x0 = static_cast<u32>(sx), y0 = static_cast<u32>(sy);
                const u32 x1 = std::min(c.w - 1, x0 + 1), y1 = std::min(c.h - 1, y0 + 1);
                const f32 tx = sx - static_cast<f32>(x0), ty = sy - static_cast<f32>(y0);
                for (u32 k = 0; k < 3; ++k) {
                    const f32 a = c.c[(static_cast<usize>(y0) * c.w + x0) * 3 + k], b = c.c[(static_cast<usize>(y0) * c.w + x1) * 3 + k];
                    const f32 d = c.c[(static_cast<usize>(y1) * c.w + x0) * 3 + k], e = c.c[(static_cast<usize>(y1) * c.w + x1) * 3 + k];
                    const f32 up = (a * (1 - tx) + b * tx) * (1 - ty) + (d * (1 - tx) + e * tx) * ty;
                    f.c[i * 3 + k] = wt * f.c[i * 3 + k] + (1.0f - wt) * up;
                }
                f.wt[i] = 1.0f;
            }
    }
    const Level& top = pyr[0];
    std::vector<usize> todo;
    for (usize i = 0; i < static_cast<usize>(w) * h; ++i)
        if (region[i] && !known[i]) {
            for (u32 k = 0; k < 3; ++k) rgb[i * 3 + k] = top.c[i * 3 + k];
            todo.push_back(i);
        }
    // Membrana: alisa o que veio da pirâmide (Gauss-Seidel em ordem fixa).
    for (u32 it = 0; it < 24; ++it)
        for (usize i : todo) {
            const u32 x = static_cast<u32>(i % w), y = static_cast<u32>(i / w);
            f32 s[3] = {0, 0, 0};
            u32 n = 0;
            const usize nb[4] = {x > 0 ? i - 1 : i, x + 1 < w ? i + 1 : i, y > 0 ? i - w : i, y + 1 < h ? i + w : i};
            for (usize q : nb) {
                // Pixel visível que não é fonte (traço, borda) não mancha o preenchimento.
                if (q == i || (!known[q] && !region[q])) continue;
                for (u32 k = 0; k < 3; ++k) s[k] += rgb[q * 3 + k];
                ++n;
            }
            if (n)
                for (u32 k = 0; k < 3; ++k) rgb[i * 3 + k] = s[k] / static_cast<f32>(n);
        }
}

// =============================================================================
//  Separar
// =============================================================================

namespace {

/// A busca por cor (sem rede): âncoras do v1 + Lab + topologia.
bool color_labels(const u8* rgba, u32 w, u32 h, const Anchors& anchors, PartLabels& out, SplitProgress progress, void* progressCtx) {
    out = PartLabels{};
    if (!rgba || w < 8 || h < 8) return false;
    report(progress, progressCtx, 0.02f);
    const Canvas c = make_canvas(rgba, w, h);
    const usize n = c.n;
    const Rig r = rig_of(anchors, static_cast<f32>(w), static_cast<f32>(h));
    const f32 eyeY = 0.5f * (r.eye[0].y + r.eye[1].y), midX = 0.5f * (r.eye[0].x + r.eye[1].x);
    const f32 d = std::max(4.0f, std::fabs(r.eye[1].x - r.eye[0].x));
    const f32 ery = std::max(1.0f, 0.5f * (r.eyeR[0].y + r.eyeR[1].y));
    const f32 chinY = r.neck.y - 0.05f * r.faceR.y;
    const f32 mouthSpan = std::max(r.mouth.y - eyeY, 0.3f * d);
    const i32 W = static_cast<i32>(w), H = static_cast<i32>(h);

    // --- 1) Pele: amostras nas bochechas, entre os olhos e a boca e no queixo.
    LabColor skin{88.0f, 8.0f, 16.0f};
    {
        const Vec2 seeds[] = {
            {r.eye[0].x, r.eye[0].y + 2.1f * r.eyeR[0].y}, {r.eye[1].x, r.eye[1].y + 2.1f * r.eyeR[1].y},
            {midX, eyeY + 0.5f * mouthSpan},
            {r.mouth.x - 1.6f * r.mouthR.x - 0.12f * d, r.mouth.y}, {r.mouth.x + 1.6f * r.mouthR.x + 0.12f * d, r.mouth.y},
            {midX, r.mouth.y + 0.55f * std::max(chinY - r.mouth.y, 1.0f)},
        };
        const f32 rad = std::max(2.0f, 0.12f * d);
        std::vector<f32> sl, sa, sb;
        for (const Vec2& s : seeds) {
            const Box b = box_of(s.x - rad, s.y - rad, s.x + rad + 1, s.y + rad + 1, w, h);
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const usize i = c.at(x, y);
                    if (!c.fg[i] || c.L[i] < 45.0f || c.chroma(i) > 45.0f) continue;
                    if ((x - s.x) * (x - s.x) + (y - s.y) * (y - s.y) > rad * rad) continue;
                    sl.push_back(c.L[i]); sa.push_back(c.A[i]); sb.push_back(c.B[i]);
                }
        }
        if (sl.size() >= 10) skin = LabColor{median(sl), median(sa), median(sb)};
    }
    auto skin_dist = [&](usize i) {
        const f32 dL = c.L[i] - skin.L;
        const f32 dl = std::max(0.0f, std::fabs(dL) - 8.0f) * (dL < 0.0f ? 0.45f : 0.8f);
        const f32 da = c.A[i] - skin.a, db = c.B[i] - skin.b;
        return std::sqrt(dl * dl + da * da + db * db);
    };
    std::vector<u8> skinM(n, 0);
    for (usize i = 0; i < n; ++i) skinM[i] = c.fg[i] && skin_dist(i) < 13.0f ? 1 : 0;
    auto is_white = [&](usize i) { return c.L[i] > 62.0f && c.B[i] < 3.0f && c.chroma(i) < 16.0f; };
    report(progress, progressCtx, 0.08f);

    // --- 2) Paleta do cabelo: a faixa do topo da silhueta.
    std::vector<LabColor> hairPalette;
    {
        // A cabeça acima dos olhos (topo + franja): o cabelo todo, sombra e brilho.
        const f32 top = std::max(0.0f, r.hairTop.y);
        const f32 bottom = std::max(top + 2.0f, eyeY - 1.5f * ery);
        const Box b = box_of(r.face.x - 1.1f * r.faceR.x, top, r.face.x + 1.1f * r.faceR.x, bottom, w, h);
        std::vector<LabColor> samples;
        const usize area = static_cast<usize>(std::max(0, b.x1 - b.x0)) * static_cast<usize>(std::max(0, b.y1 - b.y0));
        const i32 stride = std::max<i32>(1, static_cast<i32>(std::sqrt(static_cast<f64>(area) / 20000.0)));
        for (i32 y = b.y0; y < b.y1; y += stride)
            for (i32 x = b.x0; x < b.x1; x += stride) {
                const usize i = c.at(x, y);
                if (c.fg[i] && !skinM[i]) samples.push_back(LabColor{c.L[i], c.A[i], c.B[i]});
            }
        if (samples.size() >= 30) hairPalette = kmeans(samples, 5, 0.6f);
    }
    auto hair_like = [&](usize i) {
        if (!c.fg[i] || skinM[i] || hairPalette.empty()) return false;
        f32 best = 1e30f;
        for (const LabColor& k : hairPalette) best = std::min(best, dist_lab(c, i, k, 0.6f));
        return best < 18.0f;
    };
    std::vector<u8> hairCand(n, 0);
    for (usize i = 0; i < n; ++i) hairCand[i] = hair_like(i) ? 1 : 0;
    // Olhos e boca nunca são cabelo (pupila e cílios são escuros como ele).
    for (u32 e = 0; e < 2; ++e) {
        const Vec2 rr{1.3f * r.eyeR[e].x, 1.35f * r.eyeR[e].y};
        const Box b = box_of(r.eye[e].x - rr.x, r.eye[e].y - rr.y, r.eye[e].x + rr.x + 1, r.eye[e].y + rr.y + 1, w, h);
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x)
                if (in_ellipse(x + 0.5f, y + 0.5f, r.eye[e], rr)) hairCand[c.at(x, y)] = 0;
    }
    // Núcleo grosso: o contorno fino (traço do desenho) não é cabelo.
    const i32 re = std::max(1, static_cast<i32>(std::lround(0.12f * ery)));
    std::vector<u8> hairCore = hairCand;
    morph(hairCore, w, h, re, false);
    {
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(hairCore, w, Box{0, 0, W, H}, true, id, comps);
        u32 largest = 0;
        for (const Comp& k : comps) largest = std::max(largest, k.n);
        for (usize i = 0; i < n; ++i)
            if (id[i] && comps[static_cast<usize>(id[i] - 1)].n * 10 < largest) hairCore[i] = 0;
    }
    std::vector<u8> hair = hairCore;
    morph(hair, w, h, re + 1, true);
    for (usize i = 0; i < n; ++i) hair[i] = hair[i] && hairCand[i] ? 1 : 0;
    report(progress, progressCtx, 0.18f);

    std::vector<u8> labels(n, kNone);

    // --- 3) Óculos: a ponte entre os olhos tem uma cor que não é pele.
    {
        const f32 bx0 = r.eye[0].x + 0.9f * r.eyeR[0].x, bx1 = r.eye[1].x - 0.9f * r.eyeR[1].x;
        if (bx1 - bx0 >= 3.0f) {
            const Box strip = box_of(bx0, eyeY - 0.9f * ery, bx1, eyeY + 0.9f * ery, w, h);
            std::vector<f32> gl, ga, gb;
            std::vector<usize> seeds;
            for (i32 y = strip.y0; y < strip.y1; ++y)
                for (i32 x = strip.x0; x < strip.x1; ++x) {
                    const usize i = c.at(x, y);
                    if (!c.fg[i] || skinM[i] || hairCore[i] || is_white(i)) continue;
                    if (c.chroma(i) <= 10.0f && c.L[i] >= 40.0f) continue;
                    gl.push_back(c.L[i]); ga.push_back(c.A[i]); gb.push_back(c.B[i]);
                    seeds.push_back(i);
                }
            if (static_cast<f32>(seeds.size()) >= 0.6f * (bx1 - bx0)) {
                const LabColor g{median(gl), median(ga), median(gb)};
                const Box band = box_of(r.eye[0].x - 2.4f * r.eyeR[0].x, eyeY - 2.2f * ery, r.eye[1].x + 2.4f * r.eyeR[1].x,
                                        eyeY + 2.6f * ery, w, h);
                std::vector<u8> mask(n, 0);
                std::vector<usize> stack;
                const f32 strong = 16.0f;
                for (usize i : seeds)
                    if (dist_lab(c, i, g, 0.5f) < strong) { mask[i] = 1; stack.push_back(i); }
                while (!stack.empty()) {
                    const usize k = stack.back();
                    stack.pop_back();
                    const i32 kx = static_cast<i32>(k % w), ky = static_cast<i32>(k / w);
                    for (i32 dy = -1; dy <= 1; ++dy)
                        for (i32 dx = -1; dx <= 1; ++dx) {
                            const i32 nx = kx + dx, ny = ky + dy;
                            if (nx < band.x0 || ny < band.y0 || nx >= band.x1 || ny >= band.y1) continue;
                            const usize q = c.at(nx, ny);
                            if (mask[q] || !c.fg[q] || hairCore[q]) continue;
                            const f32 dg = dist_lab(c, q, g, 0.5f);
                            const bool near = std::fabs(c.L[q] - g.L) < 22.0f && !skinM[q] && !is_white(q);
                            if (dg < strong || (dg < 2.0f * strong && near)) {
                                mask[q] = 1;
                                stack.push_back(q);
                            }
                        }
                }
                usize total = 0, near[2] = {0, 0};
                for (i32 y = band.y0; y < band.y1; ++y)
                    for (i32 x = band.x0; x < band.x1; ++x) {
                        if (!mask[c.at(x, y)]) continue;
                        ++total;
                        for (u32 e = 0; e < 2; ++e) {
                            const f32 rr = std::max(r.eyeR[e].x, r.eyeR[e].y);
                            const f32 dd = std::hypot(x + 0.5f - r.eye[e].x, y + 0.5f - r.eye[e].y);
                            if (dd >= 0.6f * rr && dd <= 2.4f * rr) ++near[e];
                        }
                    }
                const usize bandArea = static_cast<usize>(band.x1 - band.x0) * static_cast<usize>(band.y1 - band.y0);
                const f32 needed = 0.8f * std::min(r.eyeR[0].x, r.eyeR[1].x);
                if (static_cast<f32>(near[0]) >= needed && static_cast<f32>(near[1]) >= needed && total * 4 < bandArea) {
                    // Um pixel a mais na borda (a mistura com a pele não fica no rosto).
                    std::vector<u8> grown = mask;
                    morph(grown, w, h, 1, true);
                    for (usize i = 0; i < n; ++i)
                        if (grown[i] && c.vis[i] && (mask[i] || skin_dist(i) > 6.0f) && !hairCore[i]) labels[i] = kPartGlasses;
                    out.glasses = true;
                }
            }
        }
    }
    report(progress, progressCtx, 0.24f);

    // --- 4) Olhos: branco neutro, íris num disco, cílios escuros acima.
    struct EyeShape {
        Vec2 iris{}, irisR{};
        bool found = false;
    } eyeShape[2];
    for (u32 e = 0; e < 2; ++e) {
        const Vec2 ce = r.eye[e], s = r.eyeR[e];
        const Vec2 er{1.25f * s.x, 1.3f * s.y};
        const Box b = box_of(ce.x - er.x, ce.y - er.y, ce.x + er.x + 1, ce.y + er.y + 1, w, h);
        auto inside = [&](i32 x, i32 y) { return in_ellipse(x + 0.5f, y + 0.5f, ce, er); };
        std::vector<f32> xs, ys;
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const usize i = c.at(x, y);
                if (!inside(x, y) || !c.fg[i] || labels[i] != kNone || skinM[i]) continue;
                if (c.chroma(i) >= 16.0f && c.L[i] < 90.0f && !is_white(i)) { xs.push_back(x + 0.5f); ys.push_back(y + 0.5f); }
            }
        if (xs.size() < std::max<usize>(6, static_cast<usize>(0.02f * er.x * er.y))) {
            xs.clear();
            ys.clear();
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const usize i = c.at(x, y);
                    if (!inside(x, y) || !c.fg[i] || labels[i] != kNone || c.L[i] >= 32.0f) continue;
                    if (y + 0.5f < ce.y - 0.5f * s.y) continue;   // os cílios de cima não entram no disco
                    xs.push_back(x + 0.5f);
                    ys.push_back(y + 0.5f);
                }
        }
        if (xs.size() >= 4) {
            f64 sx = 0, sy = 0;
            for (usize k = 0; k < xs.size(); ++k) { sx += xs[k]; sy += ys[k]; }
            eyeShape[e].iris = Vec2{static_cast<f32>(sx / xs.size()), static_cast<f32>(sy / ys.size())};
            const f32 rx = 0.5f * (percentile(xs, 0.98f) - percentile(xs, 0.02f)) * 1.08f + 0.5f;
            const f32 ry = 0.5f * (percentile(ys, 0.98f) - percentile(ys, 0.02f)) * 1.08f + 0.5f;
            eyeShape[e].irisR = Vec2{std::clamp(rx, 0.15f * s.x, 1.1f * s.x), std::clamp(std::max(ry, 0.6f * rx), 0.15f * s.y, 1.2f * s.y)};
            eyeShape[e].found = true;
        }
        const u8 white = static_cast<u8>(kPartEyeWhiteL + e), iris = static_cast<u8>(kPartIrisL + e), lash = static_cast<u8>(kPartLashL + e);
        const EyeShape& es = eyeShape[e];
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const usize i = c.at(x, y);
                if (!inside(x, y) || !c.fg[i] || labels[i] != kNone || hairCore[i]) continue;
                const f32 fx = x + 0.5f, fy = y + 0.5f;
                const bool inDisc = es.found && in_ellipse(fx, fy, es.iris, es.irisR);
                const bool dark = c.L[i] < 42.0f;
                const bool colored = c.chroma(i) >= 16.0f && !skinM[i];
                if (inDisc && (dark || colored || is_white(i) || !skinM[i])) labels[i] = iris;
                else if (is_white(i)) labels[i] = white;
                else if (dark || (!skinM[i] && c.L[i] < 60.0f)) {
                    const f32 split = es.found ? es.iris.y : ce.y;
                    if (fy < split) labels[i] = lash;
                    else if (es.found && in_ellipse(fx, fy, es.iris, es.irisR * 1.35f)) labels[i] = iris;   // fundo do olho
                    else labels[i] = static_cast<u8>(kPartFace);   // traço de baixo fica no rosto
                } else if (colored && es.found && in_ellipse(fx, fy, es.iris, es.irisR * 1.25f)) labels[i] = iris;
                else if (!skinM[i] && c.L[i] > 60.0f && c.B[i] < 6.0f) labels[i] = white;   // sombra do branco
            }
        // Cílios além da elipse: o traço escuro ligado a eles (rabo do delineado).
        const Box lb = box_of(ce.x - 1.7f * s.x, ce.y - 1.6f * s.y, ce.x + 1.7f * s.x + 1, ce.y + 0.2f * s.y + 1, w, h);
        std::vector<usize> stack;
        for (i32 y = lb.y0; y < lb.y1; ++y)
            for (i32 x = lb.x0; x < lb.x1; ++x)
                if (labels[c.at(x, y)] == lash) stack.push_back(c.at(x, y));
        while (!stack.empty()) {
            const usize k = stack.back();
            stack.pop_back();
            const i32 kx = static_cast<i32>(k % w), ky = static_cast<i32>(k / w);
            for (i32 dy = -1; dy <= 1; ++dy)
                for (i32 dx = -1; dx <= 1; ++dx) {
                    const i32 nx = kx + dx, ny = ky + dy;
                    if (nx < lb.x0 || ny < lb.y0 || nx >= lb.x1 || ny >= lb.y1) continue;
                    const usize q = c.at(nx, ny);
                    if (labels[q] != kNone || !c.fg[q] || hairCore[q] || c.L[q] >= 62.0f || skinM[q] || is_white(q)) continue;
                    labels[q] = lash;
                    stack.push_back(q);
                }
        }
    }
    report(progress, progressCtx, 0.32f);

    // --- 5) Boca: o buraco na pele perto da âncora, com os buracos dele (dentes).
    {
        const f32 hx = std::max(2.2f * r.mouthR.x, 0.32f * d);
        const Box b = box_of(r.mouth.x - hx, r.mouth.y - std::max(2.5f * r.mouthR.y, 0.1f * d), r.mouth.x + hx + 1,
                             r.mouth.y + std::max(5.0f * r.mouthR.y, 0.5f * std::max(chinY - r.mouth.y, 2.0f)) + 1, w, h);
        std::vector<u8> cand(n, 0);
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const usize i = c.at(x, y);
                cand[i] = c.fg[i] && !skinM[i] && labels[i] == kNone && !hair[i] ? 1 : 0;
            }
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(cand, w, b, true, id, comps);
        const f32 reach = std::max(1.2f * r.mouthR.x, 0.12f * d);
        std::vector<u8> pick(comps.size(), 0);
        bool any = false;
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const usize i = c.at(x, y);
                if (!id[i]) continue;
                if (std::hypot(x + 0.5f - r.mouth.x, (y + 0.5f - r.mouth.y) * 1.5f) <= reach) { pick[static_cast<usize>(id[i] - 1)] = 1; any = true; }
            }
        if (!any && !comps.empty()) {
            f32 best = 0.0f;
            usize bi = 0;
            for (usize k = 0; k < comps.size(); ++k) {
                const f32 dx = (comps[k].cx() - r.mouth.x) / d, dy = (comps[k].cy() - r.mouth.y) / d;
                const f32 score = static_cast<f32>(comps[k].n) / (1.0f + 25.0f * (dx * dx + dy * dy));
                if (score > best) { best = score; bi = k; }
            }
            pick[bi] = 1;
            any = true;
        }
        if (any) {
            // Nada grande demais: um traço comprido do queixo não é boca.
            for (usize k = 0; k < comps.size(); ++k)
                if (pick[k] && (comps[k].x1 - comps[k].x0 > 1.2f * d || comps[k].y1 - comps[k].y0 > 0.9f * d)) pick[k] = 0;
            std::vector<u8> m(n, 0);
            Box mb{W, H, 0, 0};
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const usize i = c.at(x, y);
                    if (id[i] && pick[static_cast<usize>(id[i] - 1)]) {
                        m[i] = 1;
                        mb.x0 = std::min(mb.x0, x); mb.y0 = std::min(mb.y0, y);
                        mb.x1 = std::max(mb.x1, x + 1); mb.y1 = std::max(mb.y1, y + 1);
                    }
                }
            if (!mb.empty()) {
                // Buracos (dentes, brilho): o que a borda da caixa não alcança por fora da boca.
                std::vector<u8> outside(n, 0);
                std::vector<usize> stack;
                for (i32 y = mb.y0; y < mb.y1; ++y)
                    for (i32 x = mb.x0; x < mb.x1; ++x) {
                        const bool edge = x == mb.x0 || y == mb.y0 || x == mb.x1 - 1 || y == mb.y1 - 1;
                        const usize i = c.at(x, y);
                        if (edge && !m[i]) { outside[i] = 1; stack.push_back(i); }
                    }
                while (!stack.empty()) {
                    const usize k = stack.back();
                    stack.pop_back();
                    const i32 kx = static_cast<i32>(k % w), ky = static_cast<i32>(k / w);
                    const i32 nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                    for (const auto& o : nb) {
                        const i32 nx = kx + o[0], ny = ky + o[1];
                        if (nx < mb.x0 || ny < mb.y0 || nx >= mb.x1 || ny >= mb.y1) continue;
                        const usize q = c.at(nx, ny);
                        if (m[q] || outside[q]) continue;
                        outside[q] = 1;
                        stack.push_back(q);
                    }
                }
                for (i32 y = mb.y0; y < mb.y1; ++y)
                    for (i32 x = mb.x0; x < mb.x1; ++x) {
                        const usize i = c.at(x, y);
                        if ((m[i] || !outside[i]) && labels[i] == kNone && c.vis[i]) labels[i] = kPartMouth;
                    }
            }
        }
    }
    report(progress, progressCtx, 0.38f);

    // --- 6) Sobrancelhas: traço escuro alongado acima de cada olho (fora do cabelo grosso).
    for (u32 e = 0; e < 2; ++e) {
        const Vec2 ce = r.eye[e], s = r.eyeR[e];
        const Box b = box_of(ce.x - 1.7f * s.x, ce.y - 3.4f * s.y, ce.x + 1.7f * s.x + 1, ce.y - 0.95f * s.y, w, h);
        if (b.empty()) continue;
        std::vector<u8> cand(n, 0);
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const usize i = c.at(x, y);
                cand[i] = c.fg[i] && labels[i] == kNone && !hair[i] && !skinM[i] && c.L[i] < skin.L - 8.0f ? 1 : 0;
            }
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(cand, w, b, true, id, comps);
        f32 best = 0.0f;
        i32 pickId = 0;
        for (usize k = 0; k < comps.size(); ++k) {
            const Comp& q = comps[k];
            const f32 bw = static_cast<f32>(q.x1 - q.x0 + 1), bh = static_cast<f32>(q.y1 - q.y0 + 1);
            if (bw < 0.6f * s.x || bh > 0.9f * bw || q.n < 4) continue;
            const f32 score = static_cast<f32>(q.n) * std::min(bw / bh, 6.0f) / (1.0f + std::fabs(q.cx() - ce.x) / s.x);
            if (score > best) { best = score; pickId = static_cast<i32>(k) + 1; }
        }
        if (!pickId) continue;
        const u8 brow = static_cast<u8>(kPartBrowL + e);
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x)
                if (id[c.at(x, y)] == pickId) labels[c.at(x, y)] = brow;
    }

    // --- 7) Nariz: marca pequena mais escura que a pele, entre os olhos e a boca.
    {
        const Box b = box_of(midX - 0.25f * d, eyeY + 0.3f * mouthSpan, midX + 0.25f * d + 1, eyeY + 0.85f * mouthSpan, w, h);
        if (!b.empty()) {
            std::vector<u8> cand(n, 0);
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x) {
                    const usize i = c.at(x, y);
                    cand[i] = c.fg[i] && labels[i] == kNone && !hair[i] && (c.L[i] < skin.L - 10.0f || skin_dist(i) > 14.0f) ? 1 : 0;
                }
            std::vector<i32> id;
            std::vector<Comp> comps;
            components(cand, w, b, true, id, comps);
            const Vec2 center{midX, eyeY + 0.6f * mouthSpan};
            f32 best = 1e30f;
            i32 pickId = 0;
            for (usize k = 0; k < comps.size(); ++k) {
                const Comp& q = comps[k];
                if (static_cast<f32>(q.n) > 0.02f * d * d || q.n < 2) continue;
                const f32 dd = std::hypot(q.cx() - center.x, q.cy() - center.y);
                if (dd < best) { best = dd; pickId = static_cast<i32>(k) + 1; }
            }
            if (pickId) {
                std::vector<u8> m(n, 0);
                for (i32 y = b.y0; y < b.y1; ++y)
                    for (i32 x = b.x0; x < b.x1; ++x)
                        if (id[c.at(x, y)] == pickId) m[c.at(x, y)] = 1;
                morph(m, w, h, 1, true);
                for (usize i = 0; i < n; ++i)
                    if (m[i] && labels[i] == kNone && c.vis[i]) labels[i] = kPartNose;
            }
        }
    }
    report(progress, progressCtx, 0.44f);

    // --- 8) Contorno do rosto: a pele ligada às bochechas (acima do queixo),
    //        com a testa (meia elipse sobre a linha dos olhos) que a franja esconde.
    std::vector<u8> faceShape;
    f32 halfW = r.faceR.x;
    {
        std::vector<u8> m(n, 0);
        const Vec2 fr{1.25f * r.faceR.x, 1.25f * r.faceR.y};
        for (i32 y = 0; y < H && static_cast<f32>(y) <= chinY; ++y)
            for (i32 x = 0; x < W; ++x) {
                const usize i = c.at(x, y);
                m[i] = skinM[i] && in_ellipse(x + 0.5f, y + 0.5f, r.face, fr) ? 1 : 0;
            }
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(m, w, Box{0, 0, W, H}, false, id, comps);
        std::vector<u8> keep(comps.size(), 0);
        const Vec2 probes[] = {{r.eye[0].x, r.eye[0].y + 2.1f * r.eyeR[0].y}, {r.eye[1].x, r.eye[1].y + 2.1f * r.eyeR[1].y},
                               {midX, eyeY + 0.5f * mouthSpan}};
        for (const Vec2& p : probes) {
            const f32 rad = std::max(2.0f, 0.12f * d);
            const Box b = box_of(p.x - rad, p.y - rad, p.x + rad + 1, p.y + rad + 1, w, h);
            for (i32 y = b.y0; y < b.y1; ++y)
                for (i32 x = b.x0; x < b.x1; ++x)
                    if (id[c.at(x, y)]) keep[static_cast<usize>(id[c.at(x, y)] - 1)] = 1;
        }
        // Pele da testa entre as mechas da franja: pedaços com o centro na parte
        // de cima do rosto também são rosto.
        for (usize k = 0; k < comps.size(); ++k)
            if (!keep[k] && comps[k].n >= 6 && comps[k].cy() < eyeY
                && in_ellipse(comps[k].cx() + 0.5f, comps[k].cy() + 0.5f, r.face, Vec2{0.8f * r.faceR.x, 1.15f * r.faceR.y}))
                keep[k] = 1;
        // Sem a sonda (rosto muito coberto): a maior pele dentro da elipse.
        if (std::find(keep.begin(), keep.end(), 1) == keep.end() && !comps.empty()) {
            usize bi = 0;
            for (usize k = 1; k < comps.size(); ++k)
                if (comps[k].n > comps[bi].n) bi = k;
            keep[bi] = 1;
        }
        std::vector<u8> face(n, 0);
        {
            f32 lo = 1e30f, hi = -1e30f;
            for (usize i = 0; i < n; ++i) {
                if (!id[i] || !keep[static_cast<usize>(id[i] - 1)]) continue;
                face[i] = 1;
                const f32 y = static_cast<f32>(i / w) + 0.5f;
                if (std::fabs(y - eyeY) <= std::max(1.5f * ery, 2.0f)) {
                    const f32 x = static_cast<f32>(i % w) + 0.5f;
                    lo = std::min(lo, x);
                    hi = std::max(hi, x);
                }
            }
            halfW = hi > lo ? 0.5f * (hi - lo) : r.faceR.x;
        }
        // Os olhos, a boca e o nariz ficam dentro (eles furam a pele).
        for (usize i = 0; i < n; ++i)
            if (labels[i] != kNone && labels[i] != kPartGlasses && static_cast<f32>(i / w) <= chinY) face[i] = 1;
        std::vector<Vec2> pts;
        row_extremes(face, w, h, pts);
        const f32 cx = r.face.x;
        const f32 rx = std::min(0.95f * halfW, 0.9f * r.faceR.x);
        const f32 ry = std::max(eyeY - (r.face.y - r.faceR.y), 0.5f * r.faceR.y);
        for (u32 k = 0; k <= 32; ++k) {
            const f32 t = kPi + kPi * static_cast<f32>(k) / 32.0f;
            pts.push_back(Vec2{cx + rx * std::cos(t), eyeY + ry * std::sin(t)});
        }
        faceShape = hull_mask(std::move(pts), w, h);
        for (i32 y = 0; y < H; ++y)
            if (static_cast<f32>(y) > chinY + 1.0f)
                std::fill(faceShape.begin() + static_cast<std::ptrdiff_t>(c.at(0, y)), faceShape.begin() + static_cast<std::ptrdiff_t>(c.at(0, y) + w), u8{0});
    }
    report(progress, progressCtx, 0.5f);

    // --- 9) Fundo (foto sem transparência): fora da cabeça e do tronco.
    if (!c.hasAlpha) {
        const Vec2 head{r.face.x, 0.5f * (r.hairTop.y + chinY)};
        const Vec2 headR{1.7f * r.faceR.x, std::max(0.5f * (chinY - r.hairTop.y), r.faceR.y) * 1.15f};
        for (i32 y = 0; y < H; ++y)
            for (i32 x = 0; x < W; ++x) {
                const usize i = c.at(x, y);
                if (labels[i] != kNone) continue;
                const f32 fx = x + 0.5f, fy = y + 0.5f;
                const f32 t = saturate((fy - chinY) / std::max(r.height - chinY, 1.0f));
                const bool torso = fy > chinY && std::fabs(fx - r.neck.x) < (0.8f + 1.9f * t) * r.faceR.x;
                if (!in_ellipse(fx, fy, head, headR) && !torso) labels[i] = kPartBackground;
            }
    }

    // --- 10) Cabelo, pele e corpo; o resto herda do vizinho. As pontas finas da
    //         franja sobre a testa (cor de cabelo acima dos olhos) são cabelo.
    const f32 browLine = eyeY - 1.1f * ery;
    for (usize i = 0; i < n; ++i) {
        if (labels[i] != kNone || !c.vis[i]) continue;
        if (hair[i] || (hairCand[i] && faceShape[i] && static_cast<f32>(i / w) < browLine)) labels[i] = kKindHair;
        else if (skinM[i]) labels[i] = kKindSkin;
        else if (c.fg[i] && static_cast<f32>(i / w) > chinY + 0.12f * r.faceR.y && !hairCand[i]) labels[i] = kPartBody;
    }
    {
        std::deque<usize> q;
        for (usize i = 0; i < n; ++i)
            if (labels[i] != kNone) q.push_back(i);
        while (!q.empty()) {
            const usize k = q.front();
            q.pop_front();
            const i32 kx = static_cast<i32>(k % w), ky = static_cast<i32>(k / w);
            const i32 nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const auto& o : nb) {
                const i32 nx = kx + o[0], ny = ky + o[1];
                if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                const usize p = c.at(nx, ny);
                if (labels[p] != kNone || !c.vis[p]) continue;
                labels[p] = labels[k];
                q.push_back(p);
            }
        }
        for (usize i = 0; i < n; ++i)
            if (c.vis[i] && labels[i] == kNone) labels[i] = static_cast<f32>(i / w) < chinY ? static_cast<u8>(kPartHairBack) : static_cast<u8>(kPartBody);
    }
    report(progress, progressCtx, 0.56f);

    // --- 11) Topologia: franja, mechas, cabelo de trás; rosto, orelha, pescoço, corpo.
    // Meia largura do pescoço: ~0,45 da meia largura do rosto na linha dos olhos.
    const f32 neckHalf = std::clamp(0.45f * halfW, 0.12f * r.faceR.x, 0.6f * r.faceR.x);
    std::vector<i32> bodyLo(h, W), bodyHi(h, -1);
    for (i32 y = 0; y < H; ++y)
        for (i32 x = 0; x < W; ++x)
            if (labels[c.at(x, y)] == kPartBody) { bodyLo[y] = std::min(bodyLo[y], x); bodyHi[y] = std::max(bodyHi[y], x); }
    {
        // Cabelo abaixo do queixo: componente a componente, na frente do corpo = mechas.
        std::vector<u8> below(n, 0);
        const i32 cy = std::clamp(static_cast<i32>(std::ceil(chinY)), 0, H);
        for (i32 y = cy; y < H; ++y)
            for (i32 x = 0; x < W; ++x) below[c.at(x, y)] = labels[c.at(x, y)] == kKindHair ? 1 : 0;
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(below, w, Box{0, cy, W, H}, true, id, comps);
        std::vector<u32> front(comps.size(), 0);
        for (i32 y = cy; y < H; ++y)
            for (i32 x = 0; x < W; ++x) {
                const i32 k = id[c.at(x, y)];
                if (k && x > bodyLo[y] && x < bodyHi[y]) ++front[static_cast<usize>(k - 1)];
            }
        // Franja: dentro do rosto ou na faixa logo acima dele (coluna a coluna).
        std::vector<i32> colTop(w, H);
        i32 faceTop = H;
        for (i32 y = 0; y < H; ++y)
            for (i32 x = 0; x < W; ++x)
                if (faceShape[c.at(x, y)] && colTop[x] == H) { colTop[x] = y; faceTop = std::min(faceTop, y); }
        const f32 bangs = 0.45f * std::max(eyeY - static_cast<f32>(faceTop), 2.0f * ery);
        for (usize i = 0; i < n; ++i) {
            if (labels[i] != kKindHair) continue;
            const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
            const bool above = colTop[x] < H && y < colTop[x] && static_cast<f32>(y) >= static_cast<f32>(colTop[x]) - bangs;
            if (faceShape[i] || above) labels[i] = kPartHairFront;
            else if (id[i] && front[static_cast<usize>(id[i] - 1)] * 4 >= comps[static_cast<usize>(id[i] - 1)].n) labels[i] = kPartSideLocks;
            else labels[i] = kPartHairBack;
        }
    }
    // Pescoço: a coluna logo abaixo do queixo (a sombra dele nem sempre é "pele").
    const f32 neckBottom = chinY + 0.45f * r.faceR.y;
    std::vector<u8> loose(n, 0);
    for (usize i = 0; i < n; ++i) {
        const f32 x = static_cast<f32>(i % w) + 0.5f, y = static_cast<f32>(i / w) + 0.5f;
        const bool column = y > chinY && y < neckBottom && std::fabs(x - r.neck.x) < neckHalf;
        if (column && (labels[i] == kKindSkin || labels[i] == kPartBody) && c.B[i] > 4.0f && c.A[i] > -2.0f && c.L[i] > 40.0f) {
            labels[i] = kPartNeck;
            continue;
        }
        if (labels[i] != kKindSkin) continue;
        if (y <= chinY) {
            if (faceShape[i]) labels[i] = kPartFace;
            else if (y >= eyeY - 0.2f * r.faceR.y && std::fabs(x - r.face.x) > 0.5f * r.faceR.x) labels[i] = kPartEars;
            else { labels[i] = kNone; loose[i] = 1; }   // brilho no cabelo: herda do vizinho
        } else labels[i] = column ? static_cast<u8>(kPartNeck) : static_cast<u8>(kPartBody);
    }
    {
        std::vector<u8> ears(n, 0);
        for (usize i = 0; i < n; ++i) ears[i] = labels[i] == kPartEars ? 1 : 0;
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(ears, w, Box{0, 0, W, H}, true, id, comps);
        const f32 minEar = 0.04f * halfW * halfW;
        for (usize i = 0; i < n; ++i)
            if (id[i] && static_cast<f32>(comps[static_cast<usize>(id[i] - 1)].n) < minEar) { labels[i] = kNone; loose[i] = 1; }
    }
    {
        std::deque<usize> q;
        for (usize i = 0; i < n; ++i)
            if (labels[i] != kNone && labels[i] < kPartRoleCount) q.push_back(i);
        while (!q.empty()) {
            const usize k = q.front();
            q.pop_front();
            const i32 kx = static_cast<i32>(k % w), ky = static_cast<i32>(k / w);
            const i32 nb[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const auto& o : nb) {
                const i32 nx = kx + o[0], ny = ky + o[1];
                if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                const usize p2 = c.at(nx, ny);
                if (!loose[p2] || labels[p2] != kNone) continue;
                labels[p2] = labels[k];
                q.push_back(p2);
            }
        }
        for (usize i = 0; i < n; ++i)
            if (loose[i] && labels[i] == kNone) labels[i] = kPartFace;
    }
    // Fresta de pele entre mechas (a maior parte da vizinhança é cabelo): o
    // artista pinta junto com o cabelo — vai com a mecha, não fica solta no rosto.
    {
        auto hairRole = [](u8 l) { return l == kPartHairFront || l == kPartHairBack || l == kPartSideLocks; };
        std::vector<u32> sum(static_cast<usize>(w + 1) * (h + 1), 0), front(static_cast<usize>(w + 1) * (h + 1), 0);
        for (i32 y = 0; y < H; ++y)
            for (i32 x = 0; x < W; ++x) {
                const usize o = static_cast<usize>(y + 1) * (w + 1) + static_cast<usize>(x + 1);
                const u8 l = labels[c.at(x, y)];
                sum[o] = (hairRole(l) ? 1u : 0u) + sum[o - 1] + sum[o - (w + 1)] - sum[o - (w + 1) - 1];
                front[o] = (l == kPartHairFront ? 1u : 0u) + front[o - 1] + front[o - (w + 1)] - front[o - (w + 1) - 1];
            }
        const i32 rad = std::max(3, static_cast<i32>(std::lround(0.03f * halfW)));
        std::vector<u8> next = labels;
        for (i32 y = 0; y < H; ++y)
            for (i32 x = 0; x < W; ++x) {
                const usize i = c.at(x, y);
                if (labels[i] != kPartFace && labels[i] != kPartEars) continue;
                const i32 x0 = std::max(0, x - rad), y0 = std::max(0, y - rad), x1 = std::min(W, x + rad + 1), y1 = std::min(H, y + rad + 1);
                auto box = [&](const std::vector<u32>& t) {
                    return t[static_cast<usize>(y1) * (w + 1) + x1] - t[static_cast<usize>(y0) * (w + 1) + x1]
                         - t[static_cast<usize>(y1) * (w + 1) + x0] + t[static_cast<usize>(y0) * (w + 1) + x0];
                };
                const u32 area = static_cast<u32>((x1 - x0) * (y1 - y0));
                const u32 hairs = box(sum);
                if (hairs * 10 < area * 6) continue;
                next[i] = box(front) > 0 ? static_cast<u8>(kPartHairFront) : static_cast<u8>(kPartHairBack);
            }
        labels.swap(next);
    }
    // O contorno (escuro ou alaranjado) das mechas da frente é delas: até 3 px
    // de traço que não é pele, colado na franja/mechas, vai junto com o cabelo
    // (a pele por baixo é preenchida, sem traço solto quando a cabeça vira).
    for (u32 pass = 0; pass < 3; ++pass) {
        std::vector<u8> next = labels;
        for (i32 y = 1; y + 1 < H; ++y)
            for (i32 x = 1; x + 1 < W; ++x) {
                const usize i = c.at(x, y);
                const bool faceLine = (labels[i] == kPartFace || labels[i] == kPartEars) && skin_dist(i) >= 10.0f;
                const bool bodyLine = labels[i] == kPartBody && (hairCand[i] || c.L[i] < 45.0f);
                if (!faceLine && !bodyLine) continue;
                for (i32 dy = -1; dy <= 1 && next[i] == labels[i]; ++dy)
                    for (i32 dx = -1; dx <= 1; ++dx) {
                        const u8 nl = labels[c.at(x + dx, y + dy)];
                        if (nl == kPartHairFront || nl == kPartSideLocks || (bodyLine && nl == kPartHairBack)) { next[i] = nl; break; }
                    }
            }
        labels.swap(next);
    }
    report(progress, progressCtx, 0.6f);

    out.source.assign(n, 0);
    for (usize i = 0; i < n; ++i) {
        const u8 l = labels[i];
        out.source[i] = l == kPartFace ? skinM[i]
                      : l == kPartBody || l == kPartNeck ? c.L[i] > 40.0f
                      : l == kPartHairBack ? (hairCand[i] || c.L[i] < 50.0f) && !skinM[i] : true;
    }
    for (u32 e = 0; e < 2; ++e) { out.iris[e] = eyeShape[e].iris; out.irisR[e] = eyeShape[e].irisR; out.irisFound[e] = eyeShape[e].found; }
    out.chinY = chinY;
    out.neckX = r.neck.x;
    out.neckHalf = neckHalf;
    out.role = std::move(labels);
    out.faceShape = std::move(faceShape);
    return true;
}

} // namespace

bool split_parts(const u8* rgba, u32 w, u32 h, const Anchors& anchors, PartSet& out, SplitProgress progress, void* progressCtx) {
    out = PartSet{};
    PartLabels labels;
    return color_labels(rgba, w, h, anchors, labels, progress, progressCtx)
        && build_parts(rgba, w, h, anchors, labels, out, progress, progressCtx);
}

MouthShape measure_mouth(const Part& part, i32 open, Vec2 left, Vec2 right) {
    MouthShape m;
    const u32 w = part.w, h = part.h;
    if (w < 3 || h < 1 || part.rgba.size() < static_cast<usize>(w) * h * 4) return m;
    // Altura e linha de cada coluna (traço: o meio dele; lábios: o escuro entre eles).
    std::vector<f32> tall(w, 0.0f), mid(w, 0.0f), dark(w, 0.0f);
    for (u32 x = 0; x < w; ++x) {
        f32 a = 0.0f, ay = 0.0f, top = -1.0f, bottom = 0.0f, hi = 0.0f;
        auto px = [&](u32 y) { return &part.rgba[(static_cast<usize>(y) * w + x) * 4]; };
        auto lum = [&](u32 y) { const u8* q = px(y); return 0.299f * q[0] + 0.587f * q[1] + 0.114f * q[2]; };
        for (u32 y = 0; y < h; ++y) {
            const f32 k = px(y)[3] / 255.0f;
            a += k;
            ay += k * (static_cast<f32>(y) + 0.5f);
            if (k > 0.5f) { if (top < 0.0f) top = static_cast<f32>(y); bottom = static_cast<f32>(y) + 1.0f; hi = std::max(hi, lum(y)); }
        }
        tall[x] = a;
        if (a < 0.5f) continue;
        mid[x] = dark[x] = ay / a;
        f32 s = 0.0f, sy = 0.0f;
        for (u32 y = 0; y < h && top >= 0.0f; ++y) {
            const f32 t = (static_cast<f32>(y) + 0.5f - top) / std::max(bottom - top, 1.0f);
            if (t < 0.15f || t > 0.85f || px(y)[3] < 128) continue;
            const f32 d = std::max(hi - lum(y), 0.0f), k = d * d * d * d;
            s += k;
            sy += k * (static_cast<f32>(y) + 0.5f);
        }
        if (s > 0.0f) dark[x] = sy / s;
    }
    u32 x0 = 0, x1 = w;
    while (x0 < x1 && tall[x0] < 0.5f) ++x0;
    while (x1 > x0 && tall[x1 - 1] < 0.5f) --x1;
    const bool corners = right.x - left.x > 4.0f;
    if (corners) {
        x0 = std::max(x0, static_cast<u32>(std::max(std::floor(left.x) - static_cast<f32>(part.x0), 0.0f)));
        x1 = std::min(x1, static_cast<u32>(std::max(std::ceil(right.x) - static_cast<f32>(part.x0), 0.0f)));
    }
    if (x1 < x0 + 3) return m;
    const f32 cx = 0.5f * static_cast<f32>(x0 + x1);
    m.half = 0.5f * static_cast<f32>(x1 - x0);
    std::vector<f32> core;
    for (u32 x = x0; x < x1; ++x) if (std::fabs(static_cast<f32>(x) + 0.5f - cx) <= 0.5f * m.half) core.push_back(tall[x]);
    std::nth_element(core.begin(), core.begin() + static_cast<std::ptrdiff_t>(core.size() / 2), core.end());
    m.thick = std::max(core[core.size() / 2], 1.0f);
    if (corners) m.thick = std::max(m.thick - 0.4f * m.half, 2.0f);   // sem a folga de pele
    const f32 ratio = m.thick / m.half;
    m.kind = open > 0 || (open < 0 && ratio > 1.3f) ? kMouthDrawnOpen : ratio < 0.45f ? kMouthLine : kMouthLips;
    // Parábola pela linha, sem deixar um canto torto puxar o resto.
    const std::vector<f32>& line = m.kind == kMouthLips || corners ? dark : mid;
    f64 c[3] = {0.5 * h, 0.0, 0.0};
    for (u32 round = 0; round < 5; ++round) {
        f64 A[3][4] = {};
        for (u32 x = x0; x < x1; ++x) {
            if (tall[x] < 0.5f) continue;
            const f64 u = (static_cast<f64>(x) + 0.5 - cx) / m.half, v[3] = {1.0, u, u * u};
            const f64 r = (line[x] - (c[0] + c[1] * u + c[2] * u * u)) / std::max(0.04 * m.half, 0.75);
            const f64 k = round ? 1.0 / (1.0 + r * r) : 1.0;
            for (u32 i = 0; i < 3; ++i) { for (u32 j = 0; j < 3; ++j) A[i][j] += k * v[i] * v[j]; A[i][3] += k * v[i] * line[x]; }
        }
        bool ok = true;
        for (u32 i = 0; i < 3 && ok; ++i) {
            u32 p = i;
            for (u32 j = i + 1; j < 3; ++j) if (std::fabs(A[j][i]) > std::fabs(A[p][i])) p = j;
            if (std::fabs(A[p][i]) < 1e-9) { ok = false; break; }
            std::swap(A[i], A[p]);
            for (u32 j = 0; j < 3; ++j) if (j != i) { const f64 f = A[j][i] / A[i][i]; for (u32 q = i; q < 4; ++q) A[j][q] -= f * A[i][q]; }
        }
        if (!ok) break;
        for (u32 i = 0; i < 3; ++i) c[i] = A[i][3] / A[i][i];
    }
    m.center = Vec2{static_cast<f32>(part.x0) + cx, static_cast<f32>(part.y0) + clampf(static_cast<f32>(c[0]), 0.0f, static_cast<f32>(h))};
    m.slope = clampf(static_cast<f32>(c[1]) / m.half, -0.6f, 0.6f);
    m.curve = clampf(static_cast<f32>(c[2]) / m.half, -0.8f, 0.8f);
    return m;
}

/// O anel de serrilhado que sobrou no rosto em volta de uma peça (um fio mais claro ou mais
/// escuro que a pele) vira parte dela, como véu: some quando ela se mexe, e as duas juntas
/// continuam sendo a imagem.
static void lift_halo(const u8* rgba, u32 w, u32 role, PartSet& out, bool edge = false, u32 under = kPartFace, const std::vector<u8>* keep = nullptr) {
    Part* face = nullptr;
    Part* top = nullptr;
    for (Part& p : out.parts) { if (p.role == under) face = &p; if (p.role == role) top = &p; }
    if (!face || !top) return;
    const i32 m = edge ? 1 : 3, fx = static_cast<i32>(face->x0), fy = static_cast<i32>(face->y0), FW = static_cast<i32>(face->w), FH = static_cast<i32>(face->h);
    const i32 x0 = std::max(static_cast<i32>(top->x0) - m, fx), y0 = std::max(static_cast<i32>(top->y0) - m, fy);
    const i32 x1 = std::min(static_cast<i32>(top->x0 + top->w) + m, fx + FW), y1 = std::min(static_cast<i32>(top->y0 + top->h) + m, fy + FH);
    if (x1 <= x0 || y1 <= y0) return;
    const i32 W = x1 - x0, H = y1 - y0;
    const auto alpha = [&](const Part& p, i32 x, i32 y) {
        const i32 px = x - static_cast<i32>(p.x0), py = y - static_cast<i32>(p.y0);
        return px < 0 || py < 0 || px >= static_cast<i32>(p.w) || py >= static_cast<i32>(p.h) ? 0 : static_cast<i32>(p.rgba[(static_cast<usize>(py) * p.w + px) * 4 + 3]);
    };
    const auto skin = [&](i32 x, i32 y) { return &face->rgba[(static_cast<usize>(y - fy) * face->w + (x - fx)) * 4]; };
    std::vector<u8> ring(static_cast<usize>(W) * H, 0);
    const auto at = [&](i32 x, i32 y) { return static_cast<usize>(y - y0) * W + (x - x0); };
    // O que é desenho na peça (ela pode levar junto uma tira de pele).
    const auto inked = [&](i32 x, i32 y) {
        if (x < x0 || y < y0 || x >= x1 || y >= y1 || alpha(*top, x, y) <= 20) return false;
        const u8 *q = &top->rgba[(static_cast<usize>(y - static_cast<i32>(top->y0)) * top->w + (x - static_cast<i32>(top->x0))) * 4], *f = skin(x, y);
        return std::max({std::abs(q[0] - f[0]), std::abs(q[1] - f[1]), std::abs(q[2] - f[2])}) > 45;
    };
    for (i32 y = y0; y < y1; ++y)
        for (i32 x = x0; x < x1; ++x) {
            // A faixa do contorno da peça: dos dois lados da borda.
            const i32 own = alpha(*top, x, y);
            const bool mine = inked(x, y);
            bool near = own > 0 && own < 255;
            for (i32 dy = -m; dy <= m && !near; ++dy) for (i32 dx = -m; dx <= m && !near; ++dx) near = dx * dx + dy * dy <= (edge ? 2 : m * m + 1) && inked(x + dx, y + dy) != mine;
            if (!near) continue;
            const u8 *f = skin(x, y), *o = rgba + (static_cast<usize>(y) * w + x) * 4;
            if (f[3] != 255 || o[3] != 255) continue;
            if (!own && std::max({std::abs(f[0] - o[0]), std::abs(f[1] - o[1]), std::abs(f[2] - o[2])}) > 1) continue;
            bool clear = true;
            // A mecha por cima da sobrancelha inteira: o que se separa é a cor dela, não a pele.
            for (const Part& p : out.parts) clear = clear && (&p == face || &p == top || p.role < under || p.role == kPartBackground || alpha(p, x, y) == 0 || (edge && own && (p.role == kPartBrowL || p.role == kPartBrowR) && alpha(p, x, y) == 255));
            ring[at(x, y)] = clear;
        }
    Part grown;
    grown.role = role;
    grown.x0 = std::min(top->x0, static_cast<u32>(x0));
    grown.y0 = std::min(top->y0, static_cast<u32>(y0));
    grown.w = std::max(top->x0 + top->w, static_cast<u32>(x1)) - grown.x0;
    grown.h = std::max(top->y0 + top->h, static_cast<u32>(y1)) - grown.y0;
    grown.rgba.assign(static_cast<usize>(grown.w) * grown.h * 4, 0);
    for (u32 y = 0; y < top->h; ++y)
        std::copy_n(&top->rgba[static_cast<usize>(y) * top->w * 4], static_cast<usize>(top->w) * 4, &grown.rgba[(static_cast<usize>(y + top->y0 - grown.y0) * grown.w + (top->x0 - grown.x0)) * 4]);
    // Entre o queixo e a sombra do pescoço há uma tira de pele clara: é ela que continua por
    // trás do queixo. Com o tom da sombra ali, a tira virava um fio claro preso ao queixo.
    std::vector<u8> lit;
    u8 strip[3] = {};
    // Perto do traço do pescoço nada muda: a borda macia dele não está na máscara.
    const auto stroke = [&](i32 x, i32 y) {
        if (!keep || keep->empty()) return false;
        for (i32 dy = -3; dy <= 3; ++dy)
            for (i32 dx = -4; dx <= 4; ++dx) {
                const i32 ax = x + dx, ay = y + dy;
                if (ax >= 0 && ay >= 0 && ax < static_cast<i32>(w) && static_cast<usize>(ay) * w + ax < keep->size() && (*keep)[static_cast<usize>(ay) * w + ax]) return true;
            }
        return false;
    };
    if (edge && role == kPartFace && under == kPartNeck) {
        const auto shine = [&](i32 x, i32 y) { const u8* q = skin(x, y); return 0.299f * q[0] + 0.587f * q[1] + 0.114f * q[2]; };
        std::vector<i32> foot(static_cast<usize>(W), -1);
        std::vector<u8> tone[3];
        u32 bright = 0, all = 0;
        for (i32 x = x0; x < x1; ++x) {
            i32 y = y1 - 1;
            while (y >= y0 && !alpha(*top, x, y)) --y;
            if (y < y0 || y + 20 >= fy + FH || skin(x, y)[3] != 255 || skin(x, y + 20)[3] != 255 || stroke(x, y)) continue;
            foot[static_cast<usize>(x - x0)] = y;
            ++all;
            f32 best = 0.0f, low = 255.0f;
            i32 from = y;
            for (i32 q = y; q <= y + 3; ++q) if (shine(x, q) > best) { best = shine(x, q); from = q; }
            for (i32 q = from; q <= y + 20; ++q) low = std::min(low, shine(x, q));
            if (best - low < 12.0f || low < 0.5f * best) continue;
            ++bright;
            if (std::fabs(shine(x, from + 1) - shine(x, from + 2)) < 2.0f && shine(x, from + 2) > best - 6.0f) for (u32 c = 0; c < 3; ++c) tone[c].push_back(skin(x, from + 2)[c]);
        }
        if (tone[0].size() > 8 && bright * 2 > all) {
            for (u32 c = 0; c < 3; ++c) { std::nth_element(tone[c].begin(), tone[c].begin() + static_cast<std::ptrdiff_t>(tone[c].size() / 2), tone[c].end()); strip[c] = tone[c][tone[c].size() / 2]; }
            lit.assign(static_cast<usize>(W), 0);
            for (i32 x = x0; x < x1; ++x) {
                const i32 y = foot[static_cast<usize>(x - x0)];
                if (y < 0) continue;
                lit[static_cast<usize>(x - x0)] = 1;
                const f32 ink = 0.7f * (0.299f * strip[0] + 0.587f * strip[1] + 0.114f * strip[2]);
                for (i32 q = y; q >= y0 && skin(x, q)[3] == 255; --q) if (alpha(*top, x, q) == 255 && shine(x, q) > ink && !stroke(x, q)) std::copy_n(strip, 3, skin(x, q));
            }
        }
    }
    const std::vector<u8> was = face->rgba;
    bool any = false;
    for (i32 y = y0; y < y1; ++y)
        for (i32 x = x0; x < x1; ++x) {
            if (!ring[at(x, y)]) continue;
            // A pele dali, pelo que não é anel.
            f32 s[3] = {}, n = 0.0f;
            for (i32 dy = -6; dy <= 6; ++dy)
                for (i32 dx = -6; dx <= 6; ++dx) {
                    const i32 ax = x + dx, ay = y + dy;
                    if (ax < fx || ay < fy || ax >= fx + FW || ay >= fy + FH || (ax >= x0 && ay >= y0 && ax < x1 && ay < y1 && ring[at(ax, ay)])) continue;
                    const u8* q = &was[(static_cast<usize>(ay - fy) * face->w + (ax - fx)) * 4];
                    if (q[3] != 255) continue;
                    const f32 k = std::exp(-0.12f * static_cast<f32>(dx * dx + dy * dy));
                    for (u32 c = 0; c < 3; ++c) s[c] += k * q[c];
                    n += k;
                }
            if (n < 0.05f) continue;
            const bool pale = !lit.empty() && lit[static_cast<usize>(x - x0)] && !stroke(x, y);
            if (pale) { for (u32 c = 0; c < 3; ++c) s[c] = strip[c]; n = 1.0f; }
            // O traço inventado que passa por ali não é anel: fica como está.
            if (keep && !keep->empty() && (*keep)[static_cast<usize>(y) * w + x]) { const u8* q = &was[(static_cast<usize>(y - fy) * face->w + (x - fx)) * 4]; for (u32 c = 0; c < 3; ++c) s[c] = q[c]; n = 1.0f; }
            const u8* o = rgba + (static_cast<usize>(y) * w + x) * 4;
            u8 fill[3];
            i32 far = 0;
            const Part* mid = nullptr;
            if (edge) for (const Part& p : out.parts) if ((p.role == kPartBrowL || p.role == kPartBrowR) && alpha(p, x, y) == 255) mid = &p;
            for (u32 c = 0; c < 3; ++c) { fill[c] = mid ? mid->rgba[(static_cast<usize>(y - static_cast<i32>(mid->y0)) * mid->w + (x - static_cast<i32>(mid->x0))) * 4 + c] : static_cast<u8>(std::lround(s[c] / n)); far = std::max(far, std::abs(fill[c] - o[c])); }
            u8* d = &grown.rgba[(static_cast<usize>(y - static_cast<i32>(grown.y0)) * grown.w + (x - static_cast<i32>(grown.x0))) * 4];
            // `edge`: a borda opaca da mecha também vira tinta com alfa, sem a pele que ela levava junto.
            bool rim = false;
            if (edge && (d[3] == 255 || pale)) for (i32 dy = -2; dy <= 2 && !rim; ++dy) for (i32 dx = -2; dx <= 2 && !rim; ++dx) rim = dx * dx + dy * dy <= 5 && alpha(*top, x + dx, y + dy) == 0;
            if (pale && (rim || !d[3]) && o[1] + 1 >= fill[1]) { d[3] = 0; std::copy_n(o, 3, skin(x, y)); any = true; continue; }   // a tira clara é do pescoço
            if (rim && far < 2 && !mid) { d[3] = 0; std::copy_n(o, 3, skin(x, y)); any = true; continue; }   // só o que há atrás
            if (d[3] == 255 && (!rim || far < 2)) { if (!mid) std::copy_n(fill, 3, skin(x, y)); any = true; continue; }
            if (!d[3] && far < 2) continue;
            if (!d[3] && far > (edge ? 18 : 40)) {
                // Outro traço do desenho fica; o resto solto da ponta da mecha, com só pele em volta, vai com ela.
                bool alone = edge && role == kPartHairFront && under == kPartFace;
                for (i32 dy = -4; dy <= 4 && alone; ++dy)
                    for (i32 dx = -4; dx <= 4 && alone; ++dx) {
                        const i32 ax = x + dx, ay = y + dy;
                        if (ax < fx || ay < fy || ax >= fx + FW || ay >= fy + FH) { alone = false; break; }
                        if (alpha(*top, ax, ay) || (ax >= x0 && ay >= y0 && ax < x1 && ay < y1 && ring[at(ax, ay)])) continue;
                        const u8* q = &was[(static_cast<usize>(ay - fy) * face->w + (ax - fx)) * 4];
                        alone = q[3] == 255 && std::max({std::abs(q[0] - fill[0]), std::abs(q[1] - fill[1]), std::abs(q[2] - fill[2])}) <= 16;
                    }
                if (!alone) continue;
            }
            // Véu: a menor opacidade que leva da pele à imagem (a mistura é em luz linear).
            f32 F[3], O[3], a = 0.0f;
            for (u32 c = 0; c < 3; ++c) {
                F[c] = srgb_to_linear(fill[c]);
                O[c] = srgb_to_linear(o[c]);
                a = std::max(a, O[c] > F[c] ? (O[c] - F[c]) / std::max(1.0f - F[c], 1e-3f) : (F[c] - O[c]) / std::max(F[c], 1e-3f));
            }
            // Brilho do serrilhado sobre pele quase branca: como véu seria branco opaco na beira da mecha.
            // Rente ao traço do pescoço o claro fica no pescoço: levado pelo queixo, cortava o traço no giro.
            if (role == kPartFace && under == kPartNeck && keep && !keep->empty() && far <= 24 && o[1] > fill[1]) {
                bool by = false;
                for (i32 dx = -9; dx <= 9 && !by; ++dx) for (i32 dy = -4; dy <= 1 && !by; ++dy) { const i32 ax = x + dx, ay = y + dy; by = ax >= 0 && ay >= 0 && ax < static_cast<i32>(w) && (static_cast<usize>(ay) * w + ax) < keep->size() && (*keep)[static_cast<usize>(ay) * w + ax]; }
                if (by) { d[3] = 0; std::copy_n(o, 3, skin(x, y)); any = true; continue; }
            }
            // O queixo sobre o pescoço fica com ele: parado no pescoço, aparecia como um fio claro.
            if (edge && (rim || !d[3]) && !mid && far <= 18 && a > 0.4f && !(role == kPartFace && under == kPartNeck)) { d[3] = 0; std::copy_n(o, 3, skin(x, y)); any = true; continue; }
            const u8 a8 = static_cast<u8>(std::clamp(static_cast<i32>(std::ceil(1.15f * a * 255.0f)), d[3] == 255 ? 12 : std::max(static_cast<i32>(d[3]), 12), 255));
            a = a8 / 255.0f;
            for (u32 c = 0; c < 3; ++c) d[c] = linear_to_srgb8(saturate((O[c] - (1.0f - a) * F[c]) / a));
            d[3] = a8;
            if (!mid) std::copy_n(fill, 3, skin(x, y));
            any = true;
        }
    if (any) *top = std::move(grown);
}

/// Pontinhos que ficaram no rosto por baixo da mecha (restos da borda dela): a cor da pele em volta.
static void clean_hidden(PartSet& out, u32 under, u32 over) {
    Part* f = nullptr;
    const Part* t = nullptr;
    for (Part& p : out.parts) { if (p.role == under) f = &p; if (p.role == over) t = &p; }
    if (!f || !t) return;
    const std::vector<u8> was = f->rgba;
    const i32 W = static_cast<i32>(f->w), H = static_cast<i32>(f->h);
    for (i32 y = 2; y + 2 < H; ++y)
        for (i32 x = 2; x + 2 < W; ++x) {
            const i32 tx = x + static_cast<i32>(f->x0) - static_cast<i32>(t->x0), ty = y + static_cast<i32>(f->y0) - static_cast<i32>(t->y0);
            if (tx < 0 || ty < 0 || tx >= static_cast<i32>(t->w) || ty >= static_cast<i32>(t->h) || t->rgba[(static_cast<usize>(ty) * t->w + tx) * 4 + 3] != 255) continue;
            u8* d = &f->rgba[(static_cast<usize>(y) * f->w + x) * 4];
            if (d[3] != 255) continue;
            u8 v[3][25];
            u32 n = 0, like = 0;
            for (i32 dy = -2; dy <= 2; ++dy)
                for (i32 dx = -2; dx <= 2; ++dx) {
                    const u8* q = &was[(static_cast<usize>(y + dy) * f->w + (x + dx)) * 4];
                    if (q[3] != 255) continue;
                    for (u32 c = 0; c < 3; ++c) v[c][n] = q[c];
                    ++n;
                    like += std::max({std::abs(q[0] - d[0]), std::abs(q[1] - d[1]), std::abs(q[2] - d[2])}) <= 8;
                }
            if (n < 15 || like > 7) continue;
            for (u32 c = 0; c < 3; ++c) { std::nth_element(v[c], v[c] + n / 2, v[c] + n); d[c] = v[c][n / 2]; }
        }
}

MouthCut measure_open_mouth(const Part& mouth, const Part& face) {
    MouthCut m;
    const i32 w = static_cast<i32>(mouth.w), h = static_cast<i32>(mouth.h);
    if (w < 8 || h < 5 || mouth.rgba.size() < static_cast<usize>(w) * h * 4) return m;
    const auto px = [&](i32 x, i32 y) { return &mouth.rgba[(static_cast<usize>(y) * w + x) * 4]; };
    const auto lum = [](const u8* q) { return 0.299f * q[0] + 0.587f * q[1] + 0.114f * q[2]; };
    const auto dist = [](const u8* a, const f32* b) { return std::max({std::fabs(a[0] - b[0]), std::fabs(a[1] - b[1]), std::fabs(a[2] - b[2])}); };
    // Quanto do pixel é boca: a diferença para a pele de baixo.
    std::vector<u8> in(static_cast<usize>(w) * h, 0);
    for (i32 y = 0; y < h; ++y)
        for (i32 x = 0; x < w; ++x) {
            const i32 fx = static_cast<i32>(mouth.x0) + x - static_cast<i32>(face.x0), fy = static_cast<i32>(mouth.y0) + y - static_cast<i32>(face.y0);
            if (fx < 0 || fy < 0 || fx >= static_cast<i32>(face.w) || fy >= static_cast<i32>(face.h) || px(x, y)[3] < 128) continue;
            const u8* s = &face.rgba[(static_cast<usize>(fy) * face.w + fx) * 4];
            const f32 under[3] = {static_cast<f32>(s[0]), static_cast<f32>(s[1]), static_cast<f32>(s[2])};
            in[static_cast<usize>(y) * w + x] = s[3] > 128 && dist(px(x, y), under) > 45.0f;
        }
    std::vector<i32> id;
    std::vector<Comp> comps;
    components(in, static_cast<u32>(w), Box{0, 0, w, h}, true, id, comps);
    if (comps.empty()) return m;
    usize big = 0;
    for (usize k = 1; k < comps.size(); ++k) if (comps[k].n > comps[big].n) big = k;
    std::vector<f32> top(static_cast<usize>(w), -1.0f), low(static_cast<usize>(w), -1.0f);
    i32 x0 = w, x1 = 0;
    for (i32 x = 0; x < w; ++x)
        for (i32 y = 0; y < h; ++y)
            if (id[static_cast<usize>(y) * w + x] == static_cast<i32>(big) + 1) {
                if (top[x] < 0.0f) top[x] = static_cast<f32>(y);
                low[x] = static_cast<f32>(y + 1);
                x0 = std::min(x0, x);
                x1 = std::max(x1, x + 1);
            }
    if (x1 - x0 < 8) return m;
    const f32 cx = 0.5f * static_cast<f32>(x0 + x1);
    // O traço: a tinta do contorno, do lado de fora para dentro.
    std::vector<f32> tone[3], width;
    for (i32 x = x0; x < x1; ++x) {
        if (top[x] < 0.0f || std::fabs(x + 0.5f - cx) > 0.3f * static_cast<f32>(x1 - x0)) continue;
        for (const bool down : {true, false}) {
            const i32 a = down ? static_cast<i32>(top[x]) : static_cast<i32>(low[x]) - 1, s = down ? 1 : -1, n = std::max(3, static_cast<i32>(0.3f * (low[x] - top[x])));
            const u8* best = px(x, a);
            for (i32 k = 1; k < n && a + s * k >= 0 && a + s * k < h; ++k) if (lum(px(x, a + s * k)) < lum(best)) best = px(x, a + s * k);
            for (u32 k = 0; k < 3; ++k) tone[k].push_back(best[k]);
        }
    }
    if (tone[0].size() < 6) return m;
    f32 ink[3] = {median(tone[0]), median(tone[1]), median(tone[2])};
    for (i32 x = x0; x < x1; ++x) {
        if (top[x] < 0.0f || std::fabs(x + 0.5f - cx) > 0.2f * static_cast<f32>(x1 - x0)) continue;
        for (const bool down : {true, false}) {
            const i32 s = down ? 1 : -1;
            i32 y = down ? static_cast<i32>(top[x]) : static_cast<i32>(low[x]) - 1, n = 0;
            while (y >= 0 && y < h && n < h / 2 && (n < 2 || dist(px(x, y), ink) < 40.0f)) { y += s; ++n; }
            width.push_back(static_cast<f32>(n));
        }
    }
    if (width.empty()) return m;
    const f32 tallest = *std::max_element(low.begin() + x0, low.begin() + x1) - *std::min_element(top.begin() + x0, top.begin() + x1, [](f32 a, f32 b) { return (a < 0.0f ? 1e9f : a) < (b < 0.0f ? 1e9f : b); });
    m.pen = clampf(median(width) - 0.5f, 1.0f, std::max(0.3f * tallest, 1.0f));
    // A cor, no meio do traço: a borda do desenho reduzido fica mais escura que a tinta.
    for (auto& t : tone) t.clear();
    for (i32 x = x0; x < x1; ++x) {
        if (top[x] < 0.0f || std::fabs(x + 0.5f - cx) > 0.3f * static_cast<f32>(x1 - x0)) continue;
        for (const i32 y : {static_cast<i32>(top[x] + 0.5f * m.pen), static_cast<i32>(low[x] - 0.5f * m.pen - 0.5f)})
            if (y >= 0 && y < h) for (u32 k = 0; k < 3; ++k) tone[k].push_back(px(x, y)[k]);
    }
    for (u32 k = 0; k < 3; ++k) if (!tone[k].empty()) ink[k] = median(tone[k]);
    // As duas bordas, no meio do traço.
    const f32 half = 0.5f * static_cast<f32>(x1 - x0) - 0.5f * m.pen;
    const auto ends = [&](i32 from, i32 s) {
        f32 y = 0.0f, n = 0.0f;
        for (i32 k = 0; k < 2; ++k) { const i32 x = from + s * k; if (x >= 0 && x < w && top[x] >= 0.0f) { y += 0.5f * (top[x] + low[x]); n += 1.0f; } }
        return n > 0.0f ? y / n : 0.5f * h;
    };
    const f32 yl = ends(x0, 1), yr = ends(x1 - 1, -1), y0 = 0.5f * (yl + yr), slope = 0.5f * (yr - yl);
    f32 worst = 0.0f;
    const auto fit = [&](bool upper, f32& size, Vec2& form) {
        f32 best = 1e30f;
        for (const f32 a : {1.6f, 2.0f, 2.5f, 3.2f, 4.5f, 7.0f})
            for (const f32 b : {0.35f, 0.5f, 0.65f, 0.8f, 1.0f, 1.3f}) {
                f32 sd = 0.0f, ss = 0.0f;
                for (u32 pass = 0; pass < 2; ++pass) {
                    const f32 k = ss > 0.0f ? sd / ss : 0.0f;
                    f32 err = 0.0f;
                    for (i32 x = x0; x < x1; ++x) {
                        const f32 u = (x + 0.5f - cx) / half;
                        if (top[x] < 0.0f || std::fabs(u) > 0.95f) continue;
                        const f32 f = std::pow(1.0f - std::pow(std::fabs(u), a), b), line = y0 + slope * u;
                        const f32 d = upper ? line - top[x] - 0.5f * m.pen : low[x] - 0.5f * m.pen - line;
                        if (!pass) { sd += f * d; ss += f * f; } else err = std::max(err, std::fabs(d - k * f));
                    }
                    if (pass && err < best) { best = err; size = k; form = Vec2{a, b}; }
                }
            }
        worst = std::max(worst, best);
    };
    fit(true, m.rise, m.up);
    fit(false, m.fall, m.low);
    if (worst > std::max(2.5f, 0.11f * half) || m.rise + m.fall < 2.0f) return m;
    const auto pack = [](f32 r, f32 g, f32 b) {
        return static_cast<u16>(static_cast<u32>(std::lround(r * 31.0f / 255.0f)) << 11 | static_cast<u32>(std::lround(g * 63.0f / 255.0f)) << 5 | static_cast<u32>(std::lround(b * 31.0f / 255.0f)));
    };
    m.ink = pack(ink[0], ink[1], ink[2]);
    // O miolo: dentes (claros, sem cor) no alto, língua embaixo, o resto é o fundo.
    std::vector<f32> white[3], rest;
    std::vector<std::array<f32, 4>> red;
    std::vector<std::array<f32, 2>> rows;
    for (i32 x = x0; x < x1; ++x) {
        if (top[x] < 0.0f) continue;
        const i32 a = static_cast<i32>(std::ceil(top[x] + m.pen + 1.0f)), b = static_cast<i32>(std::floor(low[x] - m.pen - 1.0f));
        i32 last = -1;
        for (i32 y = a; y < b; ++y) {
            const u8* q = px(x, y);
            const f32 hi = std::max({q[0], q[1], q[2]}), lo = std::min({q[0], q[1], q[2]});
            if (lo > 125.0f && hi - lo < 0.28f * hi) {
                for (u32 k = 0; k < 3; ++k) white[k].push_back(q[k]);
                if (y < a + 3 || last >= 0) last = y;
            } else if (dist(q, ink) > 24.0f) {
                red.push_back({static_cast<f32>(q[0]), static_cast<f32>(q[1]), static_cast<f32>(q[2]), low[x] - static_cast<f32>(y)});
                rest.push_back(lum(q));
            }
        }
        if (b > a + 1) rows.push_back({(x + 0.5f - cx) / half, last >= 0 ? static_cast<f32>(last + 1) - top[x] - 0.5f * m.pen : 0.0f});
    }
    f32 deep[3] = {110.0f, 28.0f, 36.0f}, fleshy[3] = {232.0f, 120.0f, 124.0f};
    if (red.size() >= 6) {
        // Dois tons: o escuro é o fundo, o claro (se houver) a língua.
        f32 lo = *std::min_element(rest.begin(), rest.end()), hi = *std::max_element(rest.begin(), rest.end());
        for (u32 k = 0; k < 6; ++k) {
            f32 s[2] = {}, n[2] = {};
            for (f32 v : rest) { const u32 t = v - lo > hi - v; s[t] += v; n[t] += 1.0f; }
            if (n[0] > 0.0f) lo = s[0] / n[0];
            if (n[1] > 0.0f) hi = s[1] / n[1];
        }
        bool two = hi - lo > 28.0f;
        std::vector<f32> back[3], front[3];
        for (const auto& q : red) {
            const f32 v = 0.299f * q[0] + 0.587f * q[1] + 0.114f * q[2];
            auto& to = two && v - lo > hi - v ? front : back;
            for (u32 k = 0; k < 3; ++k) to[k].push_back(q[k]);
        }
        // Língua é rosada; a mistura de dente com fundo na borda não é.
        if (two && !front[0].empty()) { const f32 q = median(front[0]); two = q - std::max(median(front[1]), median(front[2])) > 0.28f * q && (back[0].empty() || q > 1.5f * median(back[0])); }
        if (!back[0].empty()) for (u32 k = 0; k < 3; ++k) deep[k] = median(back[k]);
        if (two && front[0].size() * 30 > red.size()) {
            for (u32 k = 0; k < 3; ++k) fleshy[k] = median(front[k]);
            f32 tall = 0.0f, wide = 0.0f;
            for (i32 x = x0; x < x1; ++x) {
                if (top[x] < 0.0f) continue;
                f32 n = 0.0f;
                for (i32 y = static_cast<i32>(top[x] + m.pen) + 1; y < static_cast<i32>(low[x] - m.pen); ++y) n += dist(px(x, y), fleshy) < 30.0f;
                if (n >= 1.0f) { tall = std::max(tall, n); wide = std::max(wide, std::fabs(x + 0.5f - cx)); }
            }
            if (tall >= 1.0f) m.tongue = Vec2{tall + 0.5f * m.pen, wide + m.pen};
        }
    }
    m.inside = pack(deep[0], deep[1], deep[2]);
    m.flesh = pack(fleshy[0], fleshy[1], fleshy[2]);
    if (white[0].size() * 12 > white[0].size() + red.size()) {
        m.enamel = pack(median(white[0]), median(white[1]), median(white[2]));
        f64 n = 0, a = 0, aa = 0, t = 0, at = 0;   // altura = t0 + t1·u²
        for (const auto& q : rows) {
            if (std::fabs(q[0]) > 0.6f || q[1] <= 0.0f) continue;
            const f64 k = static_cast<f64>(q[0]) * q[0];
            n += 1; a += k; aa += k * k; t += q[1]; at += k * q[1];
        }
        const f64 det = n * aa - a * a;
        if (n >= 3) m.teeth = det > 1e-6 ? Vec2{static_cast<f32>((t * aa - at * a) / det), static_cast<f32>((n * at - a * t) / det)} : Vec2{static_cast<f32>(t / n), 0.0f};
        m.teeth.x = std::max(m.teeth.x, 0.0f);
        m.teeth.y = clampf(m.teeth.y, -m.teeth.x, 1.5f * half);
    }
    m.half = half;
    m.x = static_cast<f32>(mouth.x0) + cx;
    m.y = static_cast<f32>(mouth.y0) + y0;
    m.slope = slope;
    return m;
}

EyeShape measure_eye(const u8* image, const std::vector<u8>& role, u32 w, u32 h, const Rig& r, u32 eye,
                     const std::function<bool(i32, i32, u8 (&)[3])>& skin, std::vector<i32>* edge, i32* edgeX) {
    EyeShape s;
    const u32 e = eye & 1u;
    const Vec2 ce = r.eye[e], er{std::max(r.eyeR[e].x, 0.5f), std::max(r.eyeR[e].y, 0.5f)};
    const Box b = box_of(ce.x - 2.4f * er.x, ce.y - 2.0f * er.y, ce.x + 2.4f * er.x + 1, ce.y + 2.0f * er.y + 1, w, h);
    if (b.empty() || b.x1 - b.x0 < 5 || role.size() != static_cast<usize>(w) * h) return s;
    const auto at = [w](i32 x, i32 y) { return static_cast<usize>(y) * w + static_cast<usize>(x); };
    const u8 white = static_cast<u8>(kPartEyeWhiteL + e), iris = static_cast<u8>(kPartIrisL + e), lash = static_cast<u8>(kPartLashL + e);
    std::vector<u8> open(role.size(), 0);
    for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) open[at(x, y)] = role[at(x, y)] == white || role[at(x, y)] == iris;
    std::vector<i32> id;
    std::vector<Comp> comps;
    components(open, w, b, true, id, comps);
    usize big = 0;
    for (const Comp& q : comps) big = std::max<usize>(big, static_cast<usize>(q.n));
    if (big < 12) return s;
    // Distância da pele que há por baixo, e "escuro" perto dela.
    const auto lum = [](const u8* q) { return 0.299f * q[0] + 0.587f * q[1] + 0.114f * q[2]; };
    const auto away = [&](i32 x, i32 y, bool* dark) {
        u8 under[3];
        if (!skin(x, y, under)) { if (dark) *dark = false; return 0; }
        const u8* q = image + at(x, y) * 4;
        if (dark) *dark = lum(q) < 0.5f * lum(under);
        return std::max({std::abs(q[0] - under[0]), std::abs(q[1] - under[1]), std::abs(q[2] - under[2])});
    };
    const auto hides = [&](i32 x, i32 y) {
        const u8 l = y >= 0 ? role[at(x, y)] : kPartHairFront;
        return l == kPartHairFront || l == kPartSideLocks || l == kPartAccessory || l == kPartGlasses || l == kPartHairBack;
    };
    const usize cols = static_cast<usize>(b.x1 - b.x0);
    std::vector<i32> top(cols, -1), low(cols, -1);
    for (i32 x = b.x0; x < b.x1; ++x)
        for (i32 y = b.y0; y < b.y1; ++y) {
            const i32 k = id[at(x, y)];
            if (!k || static_cast<usize>(comps[static_cast<usize>(k - 1)].n) * 8 < big) continue;
            const usize c = static_cast<usize>(x - b.x0);
            if (top[c] < 0) top[c] = y;
            low[c] = y + 1;
        }
    std::vector<f32> tall;
    for (usize c = 0; c < cols; ++c) if (top[c] >= 0) tall.push_back(static_cast<f32>(low[c] - top[c]));
    const f32 whole = percentile(tall, 0.75f);
    if (whole < 3.0f) return s;
    for (usize c = 0; c < cols; ++c) {
        if (top[c] < 0) continue;
        const i32 x = b.x0 + static_cast<i32>(c), first = top[c], last = low[c] - 1;
        i32 y = first;
        bool dark = false;
        // A íris medida grande demais leva a pele e o cílio de cima: os dois não são olho.
        // (Sem borda na imagem entre o rótulo e a pele de fora, ainda é pele: a sombra roxa.)
        const auto like = [&](i32 a, i32 from) {
            if (from < b.y0 || from >= b.y1 || role[at(x, from)] != kPartFace) return false;
            const u8 *p = image + at(x, a) * 4, *q = image + at(x, from) * 4;
            return std::max({std::abs(p[0] - q[0]), std::abs(p[1] - q[1]), std::abs(p[2] - q[2])}) <= 18;
        };
        while (y < low[c] && role[at(x, y)] == iris && (away(x, y, nullptr) <= 22 || like(y, first - 2))) ++y;
        const i32 inkFrom = y;
        if (y > first || role[at(x, first)] == white) {
            for (i32 soft = 0; soft < 3 && y + 1 < low[c] && y > first && (away(x, y, &dark), !dark); ++soft) ++y;   // a borda macia do traço
            while (y < low[c] && (away(x, y, &dark), dark)) ++y;
            if (static_cast<f32>(y - inkFrom) > 0.45f * whole) y = inkFrom;
        }
        top[c] = y < low[c] ? y : first;
        while (low[c] - 1 > top[c] && role[at(x, low[c] - 1)] == iris && (away(x, low[c] - 1, nullptr) <= 16 || like(low[c] - 1, last + 2))) --low[c];
    }
    i32 x0 = -1, x1 = -1;
    for (usize c = 0; c < cols; ++c)
        if (top[c] >= 0 && static_cast<f32>(low[c] - top[c]) >= std::max(2.0f, (std::fabs(static_cast<f32>(b.x0) + static_cast<f32>(c) + 0.5f - ce.x) > 1.5f * er.x ? 0.35f : 0.12f) * whole)) {
            if (x0 < 0) x0 = b.x0 + static_cast<i32>(c);
            x1 = b.x0 + static_cast<i32>(c) + 1;
        }
    if (x1 - x0 < 5) return s;
    const f32 cx = 0.5f * static_cast<f32>(x0 + x1), half = 0.5f * static_cast<f32>(x1 - x0);
    // Parábola pela borda, sem deixar um cílio solto puxar o resto.
    f64 k[3] = {0, 0, 0};
    std::vector<Vec2> pts;
    std::vector<f32> bottoms, pens;
    u32 lined = 0, seen = 0;
    for (i32 x = x0; x < x1; ++x) {
        const usize c = static_cast<usize>(x - b.x0);
        if (top[c] < 0) continue;
        const f32 u = (static_cast<f32>(x) + 0.5f - cx) / half;
        if (std::fabs(u) < 0.45f) bottoms.push_back(static_cast<f32>(low[c]));
        if (hides(x, top[c] - 1) || hides(x, top[c] - 2)) continue;
        pts.push_back({u, static_cast<f32>(top[c])});
        if (std::fabs(u) > 0.85f) continue;
        // O cílio: a tinta logo acima da borda.
        i32 y = top[c] - 1, run = 0, miss = 0;
        f32 light = 0.0f;
        for (i32 q = y; q >= b.y0 && static_cast<f32>(top[c] - q) < 0.9f * whole; --q) if (!hides(x, q)) light = std::max(light, lum(image + at(x, q) * 4));
        for (; y >= b.y0 && miss < 2 && static_cast<f32>(top[c] - y) < 0.9f * whole; --y) {
            if (role[at(x, y)] == lash || away(x, y, nullptr) > 30 || lum(image + at(x, y) * 4) < 0.55f * light) { run = top[c] - y; miss = 0; }
            else ++miss;
        }
        ++seen;
        if (run > 0) { ++lined; pens.push_back(static_cast<f32>(run)); }
    }
    if (pts.size() < 5 || seen < 4 || lined * 20 < seen * 11 || bottoms.empty()) return s;
    for (u32 round = 0; round < 6; ++round) {
        f64 A[3][4] = {};
        for (const Vec2& p : pts) {
            const f64 v[3] = {1.0, p.x, static_cast<f64>(p.x) * p.x};
            const f64 d = (p.y - (k[0] + k[1] * v[1] + k[2] * v[2])) / std::max(0.06 * whole, 0.75);
            const f64 m = round ? 1.0 / (1.0 + d * d) : 1.0;
            for (u32 i = 0; i < 3; ++i) { for (u32 j = 0; j < 3; ++j) A[i][j] += m * v[i] * v[j]; A[i][3] += m * v[i] * p.y; }
        }
        for (u32 i = 0; i < 3; ++i) A[i][i] += 1e-6;
        for (u32 i = 0; i < 3; ++i) {
            u32 p = i;
            for (u32 j = i + 1; j < 3; ++j) if (std::fabs(A[j][i]) > std::fabs(A[p][i])) p = j;
            std::swap(A[i], A[p]);
            for (u32 j = 0; j < 3; ++j) if (j != i) { const f64 f = A[j][i] / A[i][i]; for (u32 q = i; q < 4; ++q) A[j][q] -= f * A[i][q]; }
        }
        for (u32 i = 0; i < 3; ++i) k[i] = A[i][3] / A[i][i];
    }
    const f32 floor = percentile(bottoms, 0.6f), t = static_cast<f32>(k[0]);
    if (!std::isfinite(t) || floor - t < 2.0f) return s;
    s.x = cx;
    s.half = half;
    s.top = t;
    s.low = floor;
    s.slope = clampf(static_cast<f32>(k[1]), -0.8f * half, 0.8f * half);
    s.bend = clampf(static_cast<f32>(k[2]), -0.35f * (floor - t), 1.2f * (floor - t));
    s.pen = percentile(pens, 0.8f) + 2.0f;
    if (s.pen - 2.0f < 0.13f * whole && s.bend > 0.2f * half) {
        // Contorno fino e redondo: o arco de elipse passa bem mais perto que a parábola?
        f64 err[2] = {}, fit[2] = {};
        for (u32 way = 0; way < 2; ++way) {
            // y = a + inclinação + b·g(u), por mínimos quadrados em a e b.
            f64 n = 0.0, g1 = 0.0, g2 = 0.0, y1 = 0.0, gy = 0.0;
            for (const Vec2& p : pts) { const f64 g = lid_curve(way == 1, p.x), y = p.y - k[1] * p.x; n += 1.0; g1 += g; g2 += g * g; y1 += y; gy += g * y; }
            const f64 det = n * g2 - g1 * g1;
            if (std::fabs(det) < 1e-6) return s;
            fit[way] = (n * gy - g1 * y1) / det;
            const f64 a = (y1 - fit[way] * g1) / n;
            for (const Vec2& p : pts) err[way] += std::fabs(p.y - k[1] * p.x - a - fit[way] * lid_curve(way == 1, p.x)) / n;
        }
        if (err[1] < 0.6 * err[0] && err[0] > 0.5) {
            s.round = true;
            s.bend = clampf(static_cast<f32>(fit[1]), -0.35f * (floor - t), 1.2f * (floor - t));
        }
    }
    if (edge) *edge = std::move(top);
    if (edgeX) *edgeX = b.x0;
    return s;
}

f32 lid_curve(bool round, f32 u) noexcept {
    if (!round) return u * u;
    const f32 e = 0.94f * std::min(std::fabs(u), 1.06f);
    return (1.0f - std::sqrt(1.0f - e * e)) / 0.6588f;
}

LidPose lid_pose(const EyeShape& s, const Rig& rig, u32 eye, f32 open, f32 smile, f32 brow) noexcept {
    LidPose p;
    if (!s.ok()) return p;
    const f32 k = 1.0f - saturate(open), tall = s.low - s.top, corner = s.top + s.bend;
    // Fechado, a borda passa dos cantos para baixo (convexa) e encontra a pálpebra de baixo,
    // que sobe só um pouco; sorrindo, é a de baixo que sobe e o arco fica para cima.
    f32 to = std::min(std::max(s.low - 0.14f * tall, corner + 0.10f * s.half), s.low + 0.10f * s.half);
    const f32 happy = sstep(0.35f, 0.85f, smile);
    const f32 glad = s.top + 0.55f * tall, gladCorner = std::max(glad + 0.34f * s.half - corner, 0.0f);
    to += (glad - to) * happy;
    p.shut = k;
    p.drop = k * (to - s.top);
    p.rise = k * (s.low - to);
    p.tilt = lid_tilt(rig, eye, brow, open);
    // Arco raso: o que passar disso, os cantos descem junto.
    const f32 flat = std::max(to - corner - 0.24f * s.half, 0.0f);
    p.corner = k * (flat + (gladCorner - flat) * happy);
    return p;
}

f32 lid_edge(const EyeShape& s, const LidPose& p, f32 x) noexcept {
    const f32 u = s.half > 0.0f ? (x - s.x) / s.half : 0.0f, q = std::max(1.0f - u * u, 0.0f);
    const f32 arc = s.round ? 1.0f - lid_curve(true, u) : q;
    return s.top + s.bend + s.slope * u - s.bend * arc
        + std::max(p.corner * (1.0f - sstep(1.0f, 1.6f, std::fabs(u))) + (p.drop - p.corner) * q + p.shut * s.bend * (arc - q), s.round ? -s.bend : 0.0f);
}

f32 lash_height(const EyeShape& s, f32 shut) noexcept {
    const f32 thin = 1.0f - 0.55f * sstep(0.12f, 0.22f, s.pen / std::max(s.half, 0.5f));
    return s.pen * (1.0f + (thin - 1.0f) * saturate(shut));
}

u32 ink_of(const Part& part) {
    std::vector<std::pair<f32, usize>> px;
    for (usize i = 0; i + 3 < part.rgba.size(); i += 4)
        if (part.rgba[i + 3] > 160) px.push_back({0.299f * part.rgba[i] + 0.587f * part.rgba[i + 1] + 0.114f * part.rgba[i + 2], i});
    if (px.empty()) return 0x2104u;
    const usize n = std::max<usize>(1, px.size() * 2 / 5);
    std::nth_element(px.begin(), px.begin() + static_cast<std::ptrdiff_t>(n - 1), px.end());
    f64 c[3] = {};
    for (usize k = 0; k < n; ++k) for (u32 j = 0; j < 3; ++j) c[j] += part.rgba[px[k].second + j];
    const auto q = [&](u32 j, f64 top) { return static_cast<u32>(std::lround(c[j] / static_cast<f64>(n) / 255.0 * top)); };
    return (q(0, 31.0) << 11) | (q(1, 63.0) << 5) | q(2, 31.0);
}

f32 drawn_mouth_half(const Rig& r, f32 open, f32 smile, f32 form) noexcept {
    const f32 o = saturate(open), s = clampf(smile, -1.0f, 1.0f), w0 = std::max(r.mouthR.x, 0.5f), fm = clampf(form, -1.0f, 1.0f);
    const f32 act = sstep(0.0f, 0.25f, std::max(std::max(o, std::fabs(s)), std::fabs(fm)));
    // Expressão se lê pelo tamanho do ROSTO: a boquinha do desenho cresce para falar.
    const f32 want = r.faceR.x * (0.15f + 0.11f * std::max(s, 0.0f) + 0.05f * std::max(s, 0.0f) * o);
    const f32 full = std::min(std::max(want, w0 * (1.0f + 0.15f * s)), std::max(0.42f * r.faceR.x, w0));
    // "O"/"U": os cantos vêm para o meio (até a metade); "I"/"E": esticam um pouco.
    const f32 shape = fm < 0.0f ? 1.0f + 0.5f * fm : 1.0f + 0.12f * fm;
    return (w0 + (full - w0) * act) * shape;
}

MouthPose mouth_pose(const MouthCut& c, f32 faceR, f32 chin, f32 drop, f32 open, f32 smile, f32 form) noexcept {
    const f32 o = saturate(open), fm = clampf(form, -1.0f, 1.0f), rnd = std::max(-fm, 0.0f);
    const f32 s = clampf(smile, -1.0f, 1.0f) * (1.0f - 0.85f * rnd), happy = std::max(s, 0.0f), sad = std::max(-s, 0.0f);
    MouthPose m;
    m.act = std::max({o, std::fabs(s), 0.6f * std::fabs(fm)});
    // A boquinha cresce para sorrir; a grande quase não alarga.
    const f32 wide = std::max(c.half * (1.0f + 0.10f * happy), std::min(0.20f * faceR, 1.7f * c.half));
    m.half = (c.half + (wide - c.half) * happy) * (1.0f - 0.08f * sad) * (fm < 0.0f ? 1.0f + 0.5f * fm : 1.0f + 0.12f * fm);
    m.half = std::max(m.half, std::min(c.half * (1.0f + 0.3f * o), (0.085f + 0.05f * o) * faceR));   // a boquinha não some no "o"
    const f32 k = m.half / c.half, had = clampf(std::max(-c.rise, 0.0f) / c.half, 0.0f, 0.6f);
    m.slope = c.slope * k;
    m.y = c.y;
    m.lift = m.half * (happy * std::max(0.38f - had, 0.10f) - sad * (0.24f + 0.8f * had));
    // Abrindo, cresce quase tudo para baixo; rindo, a borda de cima fica reta; triste, ela fecha um pouco.
    const f32 flat = c.rise > 0.0f ? c.rise + (std::min(c.rise, 0.06f * m.half) - c.rise) * happy : c.rise * k;
    m.rise = flat * (1.0f - 0.3f * sad) + 0.15f * drop;
    f32 depth = c.fall * (1.0f - 0.35f * sad);
    depth += (std::min(depth * std::max(k, 1.0f), std::max(1.15f * m.half - m.rise, 0.7f * c.fall)) - depth) * happy;
    m.fall = depth + 0.85f * drop;
    m.up = c.up;
    m.low = c.low;
    if (rnd > 0.0f) {
        // "O" e "U": uma elipse de altura parecida com a largura.
        const f32 now = m.rise + m.fall, tall = std::max(std::min(now, 1.3f * m.half), 2.1f * m.half * std::sqrt(o)), mid = 0.5f * (m.fall - m.rise);
        m.y += mid * rnd;
        m.rise += (0.5f * tall - m.rise) * rnd;
        m.fall += (0.5f * tall - m.fall) * rnd;
        const auto to = [rnd](Vec2 v) { return Vec2{v.x + (2.0f - v.x) * rnd, v.y + (0.5f - v.y) * rnd}; };
        m.up = to(m.up);
        m.low = to(m.low);
    }
    // Nunca passa do queixo.
    const f32 room = std::max(0.80f * (chin - m.y), c.fall), over = m.fall - std::max(room, 0.0f);
    if (over > 0.0f) { m.fall -= over; m.rise += 0.3f * over; }
    const f32 gap = m.rise + m.fall, was = std::max(c.rise + c.fall, 1.0f);
    // Funda e estreita vira um risco em pé: alarga com a abertura.
    m.half += std::max(0.52f * gap - m.half, 0.0f) * o * (1.0f - rnd);
    m.teeth = c.teeth * (1.0f - 0.75f * rnd);
    m.tongue = Vec2{c.tongue.x * clampf(gap / was, 0.6f, 2.2f), c.tongue.y * m.half / c.half};
    // Bem aberta, a língua aparece mesmo que o desenho não a mostre.
    const f32 show = sstep(0.25f, 0.7f, gap / std::max(m.half, 1.0f)) * sstep(0.1f, 0.5f, drop / std::max(was, 1.0f));
    m.tongue = Vec2{std::max(m.tongue.x, 0.30f * gap * show), std::max(m.tongue.y, 0.62f * m.half * show)};
    return m;
}

f32 jaw_dy(const Rig& r, f32 chin, f32 open, Vec2 p) noexcept {
    // Da boca ao queixo o rosto alonga por igual, sem olhar a coluna: o contorno continua a mesma
    // curva. Começa devagar, para não quebrar na altura da boca, e acaba parado, para o
    // traço do queixo não engrossar.
    const f32 t = saturate((p.y - r.mouth.y) / std::max(chin - r.mouth.y, 0.1f * r.faceR.y));
    const f32 f = t < 0.25f ? 2.0f * t * t : t < 0.84f ? t - 0.125f : 0.715f + (t - 0.84f) * (1.0f - (t - 0.84f) / 0.24f);
    return 0.6f * mouth_drop(r, open) * std::min(f, 0.775f) / 0.775f;
}

/// Sobrancelha por cima da franja: o cabelo é refeito por baixo dela e ela vira
/// uma parte, logo à frente dele, cuja soma com o cabelo refeito é a imagem.

/// A sobrancelha desenhada, coluna a coluna, inclusive onde a mecha passa na frente dela.
struct BrowArc {
    i32 x0 = 0;
    std::vector<f32> top, bot;   // bordas; top > bot = sem sobrancelha ali
    f32 ink[3] = {0, 0, 0}, skin[3] = {0, 0, 0};   // sRGB
    f64 arc[3] = {0, 0, 0};      // meio do traço, em unidades do olho e a partir dele
    bool fold = false;           // havia uma dobra de pálpebra embaixo dela
    [[nodiscard]] bool ok() const noexcept { return !top.empty(); }
};

/// Acha a sobrancelha pelo traço que tem pele em cima e embaixo. As mechas cortam o traço em
/// pedaços; os que seguem o mesmo arco e a mesma cor são um só. A dobra da pálpebra, mais fina
/// e mais perto do olho, não é ela. A ponta da mecha que encosta no traço volta para o cabelo.
static BrowArc find_brow(const Canvas& c, std::vector<u8>& labels, std::vector<u8>& source, std::vector<u8>& faceShape, const Rig& r, u32 e, const BrowArc* twin) {
    BrowArc none;
    const i32 W = static_cast<i32>(c.w), H = static_cast<i32>(c.h);
    const Vec2 ce = r.eye[e], s{std::max(r.eyeR[e].x, 2.0f), std::max(r.eyeR[e].y, 2.0f)};
    const u8 mine = static_cast<u8>(kPartBrowL + e);
    const Box z = box_of(ce.x - 1.75f * s.x, ce.y - 0.9f * r.faceR.y, ce.x + 1.75f * s.x, ce.y - 0.9f * s.y, c.w, c.h);
    if (z.x1 - z.x0 < 12 || z.y1 - z.y0 < 6) return none;
    f32 skin[3];
    {
        std::vector<f32> v[3];
        for (i32 y = z.y0; y < z.y1; ++y) for (i32 x = z.x0; x < z.x1; ++x) if (const usize i = c.at(x, y); labels[i] == kPartFace && source[i]) for (u32 k = 0; k < 3; ++k) v[k].push_back(c.rgba[i * 4 + k]);
        if (v[0].size() < 60) return none;
        for (u32 k = 0; k < 3; ++k) skin[k] = median(v[k]);
    }
    const auto gap = [&](usize i, const f32* q) { return std::max({std::fabs(c.rgba[i * 4] - q[0]), std::fabs(c.rgba[i * 4 + 1] - q[1]), std::fabs(c.rgba[i * 4 + 2] - q[2])}); };
    const auto busy = [&](u8 l) { return (l >= kPartEyeWhiteL && l <= kPartLashR) || l == kPartGlasses || l == kPartAccessory; };
    struct Run { i32 x, y0, y1; f32 col[3]; };
    struct Seg { std::vector<Run> runs; f32 col[3] = {0, 0, 0}, thick = 0.0f; };
    std::vector<Seg> segs;
    const i32 most = std::max(4, static_cast<i32>(0.24f * r.faceR.y));
    std::vector<usize> open;   // pedaços que chegam à coluna anterior
    for (i32 x = z.x0; x < z.x1; ++x) {
        std::vector<usize> now;
        for (i32 y = z.y0 + 1; y + 1 < z.y1; ++y) {
            if (gap(c.at(x, y), skin) <= 24.0f || gap(c.at(x, y - 1), skin) > 24.0f) continue;
            i32 end = y;
            bool clear = true;
            while (end < z.y1 && gap(c.at(x, end), skin) > 24.0f) { clear = clear && (!busy(labels[c.at(x, end)]) || ((labels[c.at(x, end)] == kPartLashL || labels[c.at(x, end)] == kPartLashR) && static_cast<f32>(end) < ce.y - 1.5f * s.y)); ++end; }
            const i32 t = end - y;
            if (!clear || end >= z.y1 || t < 2 || t > most) { y = end; continue; }
            Run q{x, y, end, {0, 0, 0}};
            f32 far = -1.0f;
            for (i32 k = y; k < end; ++k) if (const f32 g = gap(c.at(x, k), skin); g > far) { far = g; for (u32 j = 0; j < 3; ++j) q.col[j] = c.rgba[c.at(x, k) * 4 + j]; }
            if (t >= 5) for (u32 j = 0; j < 3; ++j) q.col[j] = c.rgba[c.at(x, y + t / 2) * 4 + j];   // no meio, longe da beirada
            y = end;
            if (far < 34.0f) continue;
            usize to = segs.size();
            for (const usize o : open) {
                const Run& p = segs[o].runs.back();
                if (p.x == x - 1 && std::abs(p.y0 - q.y0) <= 3 && std::abs(p.y1 - q.y1) <= 3) to = o;
            }
            if (to == segs.size()) segs.emplace_back();
            segs[to].runs.push_back(q);
            now.push_back(to);
        }
        open = now;
    }
    std::erase_if(segs, [&](const Seg& g) { return static_cast<f32>(g.runs.size()) < std::max(4.0f, 0.10f * s.x); });
    for (Seg& g : segs) {
        std::vector<f32> v[4];
        for (const Run& q : g.runs) { for (u32 k = 0; k < 3; ++k) v[k].push_back(q.col[k]); v[3].push_back(static_cast<f32>(q.y1 - q.y0)); }
        for (u32 k = 0; k < 3; ++k) g.col[k] = median(v[k]);
        g.thick = median(v[3]);
    }
    std::sort(segs.begin(), segs.end(), [](const Seg& a, const Seg& b) { return static_cast<f32>(a.runs.size()) * a.thick > static_cast<f32>(b.runs.size()) * b.thick; });
    // Um arco: parábola no meio do traço, em unidades do olho.
    struct Arc { std::vector<usize> in; f64 p[3] = {0, 0, 0}; f32 area = 0.0f, thick = 0.0f, mid = 0.0f; i32 cols = 0; };
    const auto fit = [&](const std::vector<usize>& in, f64 (&p)[3]) {
        f64 S[5] = {}, T[3] = {};
        i32 lo = W, hi = 0;
        for (const usize k : in) for (const Run& q : segs[k].runs) {
            const f64 u = (q.x - ce.x) / s.x, v = 0.5 * (q.y0 + q.y1);
            f64 m = 1.0;
            for (u32 j = 0; j < 5; ++j) { S[j] += m; if (j < 3) T[j] += m * v; m *= u; }
            lo = std::min(lo, q.x); hi = std::max(hi, q.x);
        }
        if (hi - lo < 0.45f * s.x) { const f64 d = S[0] * S[2] - S[1] * S[1]; p[2] = 0; p[1] = d > 1e-9 ? (S[0] * T[1] - S[1] * T[0]) / d : 0; p[0] = (T[0] - p[1] * S[1]) / S[0]; }
        else {
            const f64 D = S[0] * (S[2] * S[4] - S[3] * S[3]) - S[1] * (S[1] * S[4] - S[3] * S[2]) + S[2] * (S[1] * S[3] - S[2] * S[2]);
            if (std::fabs(D) < 1e-9) return 1e9;
            p[0] = (T[0] * (S[2] * S[4] - S[3] * S[3]) - S[1] * (T[1] * S[4] - S[3] * T[2]) + S[2] * (T[1] * S[3] - S[2] * T[2])) / D;
            p[1] = (S[0] * (T[1] * S[4] - T[2] * S[3]) - T[0] * (S[1] * S[4] - S[3] * S[2]) + S[2] * (S[1] * T[2] - T[1] * S[2])) / D;
            p[2] = (S[0] * (S[2] * T[2] - S[3] * T[1]) - S[1] * (S[1] * T[2] - S[2] * T[1]) + T[0] * (S[1] * S[3] - S[2] * S[2])) / D;
        }
        f64 err = 0.0;
        for (const usize k : in) for (const Run& q : segs[k].runs) { const f64 u = (q.x - ce.x) / s.x, d = p[0] + u * (p[1] + u * p[2]) - 0.5 * (q.y0 + q.y1); err += d * d; }
        return std::sqrt(err / S[0]);
    };
    std::vector<Arc> arcs;
    std::vector<u8> used(segs.size(), 0);
    for (usize a = 0; a < segs.size(); ++a) {
        if (used[a]) continue;
        Arc g;
        g.in = {a};
        used[a] = 1;
        for (usize b = a + 1; b < segs.size(); ++b) {
            if (used[b] || segs[b].thick > 2.2f * segs[a].thick || segs[a].thick > 2.6f * segs[b].thick) continue;
            f32 d = 0.0f;
            for (u32 k = 0; k < 3; ++k) d = std::max(d, std::fabs(segs[a].col[k] - segs[b].col[k]));
            if (d > 50.0f) continue;
            std::vector<usize> t = g.in;
            t.push_back(b);
            f64 p[3];
            if (const f64 er = fit(t, p); er > 1.2 + 0.012 * r.faceR.x || std::fabs(p[2]) > 0.55 * s.x) continue;
            g.in = t;
            used[b] = 1;
        }
        if (fit(g.in, g.p) > 1e8) continue;
        f32 tt = 0.0f;
        for (const usize k : g.in) { g.cols += static_cast<i32>(segs[k].runs.size()); tt += segs[k].thick * static_cast<f32>(segs[k].runs.size()); for (const Run& q : segs[k].runs) g.mid += 0.5f * static_cast<f32>(q.y0 + q.y1); }
        g.area = tt;
        g.thick = tt / static_cast<f32>(g.cols);
        g.mid /= static_cast<f32>(g.cols);
        // Com a do outro olho medida, um pedaço curto no lugar espelhado já basta.
        bool there = false;
        if (twin) {
            f64 u = 0.0;
            for (const usize k : g.in) for (const Run& q : segs[k].runs) u += (q.x - ce.x) / s.x;
            u /= g.cols;
            f32 d = 0.0f;
            for (u32 k = 0; k < 3; ++k) d = std::max(d, std::fabs(segs[g.in[0]].col[k] - twin->ink[k]));
            there = d < 45.0f && std::fabs(g.mid - ce.y - (twin->arc[0] + u * (-twin->arc[1] + u * twin->arc[2]))) < 0.05f * r.faceR.y + 1.0f;
            if (there) { g.p[0] = twin->arc[0] + ce.y; g.p[1] = -twin->arc[1]; g.p[2] = twin->arc[2]; g.p[0] += g.mid - (g.p[0] + u * (g.p[1] + u * g.p[2])); }
            else g.mid = 1e9f;   // dobra
        }
        if (there || (static_cast<f32>(g.cols) >= 0.32f * s.x && std::fabs(g.p[1]) < 1.1 * s.x)) arcs.push_back(g);
    }
    i32 pick = -1;
    bool folds = false;
    for (usize a = 0; a < arcs.size(); ++a) {
        // A dobra: há outro arco acima, e mais grosso.
        bool fold = arcs[a].mid > 1e8f;
        for (const Arc& b : arcs) fold = fold || (b.mid < arcs[a].mid - 0.5f * (b.thick + arcs[a].thick) && b.thick > 1.25f * arcs[a].thick && b.area > 0.25f * arcs[a].area);
        folds = folds || fold;
        if (!fold && (pick < 0 || arcs[a].area > arcs[static_cast<usize>(pick)].area)) pick = static_cast<i32>(a);
    }
    if (pick < 0) {
        // Só há a dobra da pálpebra: a sobrancelha está toda atrás do cabelo.
        if (folds && twin) for (usize i = 0; i < c.n; ++i) if (labels[i] == mine) { labels[i] = kPartFace; source[i] = 1; faceShape[i] = 1; }
        return none;
    }
    const Arc& g = arcs[static_cast<usize>(pick)];
    BrowArc out;
    out.fold = folds;
    for (u32 k = 0; k < 3; ++k) out.arc[k] = g.p[k] - (k ? 0.0 : static_cast<f64>(ce.y));
    std::vector<f32> col[3];
    std::vector<Run> runs;
    for (const usize k : g.in) for (const Run& q : segs[k].runs) { runs.push_back(q); for (u32 j = 0; j < 3; ++j) col[j].push_back(q.col[j]); }
    for (u32 j = 0; j < 3; ++j) { out.ink[j] = median(col[j]); out.skin[j] = skin[j]; }
    std::sort(runs.begin(), runs.end(), [](const Run& a, const Run& b) { return a.x < b.x; });
    std::vector<u8> own(c.n, 0);
    for (const Run& q : runs) for (i32 y = q.y0 - 1; y <= q.y1; ++y) if (gap(c.at(q.x, y), skin) > 6.0f) own[c.at(q.x, y)] = 1;
    // Onde a mecha encosta: o pedaço da cor dela, dentro do arco, até a tinta da mecha.
    const auto hairy = [&](i32 x, i32 y) { return x >= 0 && y >= 0 && x < W && y < H && (labels[c.at(x, y)] == kPartHairFront || labels[c.at(x, y)] == kPartSideLocks); };
    const auto line = [&](f32 x) { const f64 u = (x - ce.x) / s.x; return static_cast<f32>(g.p[0] + u * (g.p[1] + u * g.p[2])); };
    const i32 first = runs.front().x, last = runs.back().x;
    {
        f32 hair[3];
        std::vector<f32> v[3];
        for (i32 y = z.y0; y < z.y1; ++y) for (i32 x = z.x0; x < z.x1; ++x) if (const usize i = c.at(x, y); labels[i] == kPartHairFront && !own[i] && gap(i, out.ink) > 20.0f) for (u32 k = 0; k < 3; ++k) v[k].push_back(c.rgba[i * 4 + k]);
        f32 apart = 0.0f;
        if (v[0].size() > 20) { for (u32 k = 0; k < 3; ++k) { hair[k] = median(v[k]); apart = std::max(apart, std::fabs(hair[k] - out.ink[k])); } }
        // Cabelo da cor da sobrancelha: não dá para separar os dois pela cor.
        usize same = 0;
        for (i32 y = z.y0; y < z.y1; ++y) for (i32 x = z.x0; x < z.x1; ++x) if (const usize i = c.at(x, y); labels[i] == kPartHairFront && !own[i] && std::fabs(y - line(static_cast<f32>(x))) > 1.5f * g.thick && gap(i, out.ink) <= 20.0f) ++same;
        const bool split = apart > 30.0f && same * 12 < v[0].size();
        {
            const i32 reach = static_cast<i32>(0.5f * s.x);
            std::vector<usize> todo;
            for (const Run& q : runs) for (i32 y = q.y0; y < q.y1; ++y) if (gap(c.at(q.x, y), out.ink) <= 30.0f) todo.push_back(c.at(q.x, y));
            while (!todo.empty()) {
                const usize i = todo.back();
                todo.pop_back();
                for (const usize j : {i - 1, i + 1, i - c.w, i + c.w}) {
                    const i32 x = static_cast<i32>(j % c.w), y = static_cast<i32>(j / c.w);
                    if (own[j] || (!split && labels[j] != mine) || x <= z.x0 || x + 1 >= z.x1 || y <= z.y0 || y + 1 >= z.y1 || x < first - reach || x > last + reach || busy(labels[j])) continue;
                    if (gap(j, out.ink) > 30.0f || std::fabs(y + 0.5f - line(static_cast<f32>(x))) > 1.1f * g.thick + 2.0f) continue;
                    own[j] = 1;
                    todo.push_back(j);
                }
            }
            // Mecha da mesma cor: quem decide é a altura do traço. Fino é sobrancelha; comprido é a
            // mecha que passa na frente, e ela não pode ficar com um buraco ali.
            if (!split)
                for (i32 x = std::max(first - reach, z.x0 + 1); x < std::min(last + reach + 1, z.x1 - 1); ++x) {
                    const f32 m = line(static_cast<f32>(x));
                    for (i32 y = std::max(z.y0 + 1, static_cast<i32>(m - 0.5f * g.thick - 2.0f)); y < std::min(z.y1 - 1, static_cast<i32>(m + 0.5f * g.thick + 3.0f)); ++y) {
                        const usize i = c.at(x, y);
                        if (own[i] || busy(labels[i]) || gap(i, out.ink) > 30.0f) continue;
                        i32 a = y, b = y;
                        while (a > z.y0 && gap(c.at(x, a - 1), skin) > 24.0f) --a;
                        while (b + 1 < z.y1 && gap(c.at(x, b + 1), skin) > 24.0f) ++b;
                        if (static_cast<f32>(b - a + 1) <= 1.5f * g.thick + 2.0f) { for (i32 k = a; k <= b; ++k) own[c.at(x, k)] = 1; for (const usize j : {c.at(x, a - 1), c.at(x, b + 1)}) own[j] = own[j] || gap(j, skin) > 6.0f; }
                        else if (labels[i] != kPartHairFront) { labels[i] = kPartHairFront; source[i] = 0; faceShape[i] = 1; }
                    }
                }
        }
    }
    // O pixel com a tinta da mecha misturada é da mecha; a sobrancelha passa por baixo dele.
    {
        const std::vector<u8> was = own;
        for (i32 y = z.y0 + 2; y + 2 < z.y1; ++y) for (i32 x = z.x0 + 2; x + 2 < z.x1; ++x) {
            const usize i = c.at(x, y);
            if (!was[i] || gap(i, out.ink) <= 28.0f) continue;
            bool lock = false;
            for (i32 dy = -2; dy <= 2 && !lock; ++dy) for (i32 dx = -2; dx <= 2 && !lock; ++dx) { const usize j = c.at(x + dx, y + dy); lock = !was[j] && labels[j] == kPartHairFront && gap(j, skin) > 60.0f; }
            // Entre a sobrancelha e a pele é beirada dela mesma.
            f32 t = 0.0f, n = 0.0f, off = 0.0f;
            for (u32 k = 0; k < 3; ++k) { const f32 d = out.ink[k] - skin[k]; t += (c.rgba[i * 4 + k] - skin[k]) * d; n += d * d; }
            t = std::clamp(t / n, 0.0f, 1.0f);
            for (u32 k = 0; k < 3; ++k) off = std::max(off, std::fabs(c.rgba[i * 4 + k] - skin[k] - t * (out.ink[k] - skin[k])));
            if (lock && off > 20.0f) { own[i] = 0; labels[i] = kPartHairFront; source[i] = 0; faceShape[i] = 1; }
        }
    }
    // A beirada clara que tinha ido junto para o cabelo é pele.
    for (i32 y = z.y0 + 2; y + 2 < z.y1; ++y) for (i32 x = z.x0 + 2; x + 2 < z.x1; ++x) {
        const usize i = c.at(x, y);
        if (labels[i] != kPartHairFront || own[i] || gap(i, skin) > 24.0f) continue;
        bool by = false, lock = false;
        for (i32 dy = -2; dy <= 2; ++dy) for (i32 dx = -2; dx <= 2; ++dx) { const usize j = c.at(x + dx, y + dy); by = by || own[j]; lock = lock || (!own[j] && labels[j] == kPartHairFront && gap(j, skin) > 24.0f); }
        if (by && !lock) { labels[i] = kPartFace; source[i] = 0; faceShape[i] = 1; }
    }
    // O que já estava certo fica como estava.
    usize had = 0, both = 0, all = 0;
    for (i32 y = z.y0; y < z.y1; ++y) for (i32 x = z.x0; x < z.x1; ++x) { const usize i = c.at(x, y); had += labels[i] == mine; all += own[i]; both += own[i] && labels[i] == mine; }
    usize lost = 0;
    for (usize i = 0; i < c.n; ++i) lost += labels[i] == mine && !own[i];
    // As bordas por coluna; no meio de um vão (a mecha na frente) elas seguem o arco.
    const i32 tail = static_cast<i32>(0.45f * s.x);
    out.x0 = std::max(first - tail, 0);
    const i32 x1 = std::min(last + tail, W - 1);
    std::vector<i32> lo(static_cast<usize>(x1 - out.x0 + 1), 1 << 20), hi(lo.size(), -1);
    for (i32 y = z.y0; y < z.y1; ++y) for (i32 x = out.x0; x <= x1; ++x) if (own[c.at(x, y)]) { auto& a = lo[static_cast<usize>(x - out.x0)]; auto& b = hi[static_cast<usize>(x - out.x0)]; a = std::min(a, y); b = std::max(b, y + 1); }
    out.top.assign(lo.size(), 1.0f);
    out.bot.assign(lo.size(), 0.0f);
    std::vector<i32> sure;   // colunas medidas inteiras
    for (const Run& q : runs) { const usize k = static_cast<usize>(q.x - out.x0); if (sure.empty() || sure.back() != static_cast<i32>(k)) { sure.push_back(static_cast<i32>(k)); out.top[k] = static_cast<f32>(q.y0) + 0.5f; out.bot[k] = static_cast<f32>(q.y1) - 0.5f; } }
    const auto rel = [&](i32 k, bool up) { const f32 m = line(static_cast<f32>(k + out.x0)); return (up ? out.top : out.bot)[static_cast<usize>(k)] - m; };
    for (usize q = 1; q < sure.size(); ++q)
        for (i32 k = sure[q - 1] + 1; k < sure[q]; ++k) {
            // A borda medida pouco antes do vão: a última coluna já tem a tinta da mecha.
            const i32 a = sure[q > 2 && sure[q - 1] - sure[q - 2] == 1 ? q - 2 : q - 1], b = sure[q + 1 < sure.size() && sure[q + 1] - sure[q] == 1 ? q + 1 : q];
            const f32 t = static_cast<f32>(k - a) / static_cast<f32>(b - a), m = line(static_cast<f32>(k + out.x0));
            out.top[static_cast<usize>(k)] = m + rel(a, true) + t * (rel(b, true) - rel(a, true));
            out.bot[static_cast<usize>(k)] = m + rel(a, false) + t * (rel(b, false) - rel(a, false));
        }
    // A ponta que entra por baixo da mecha continua afinando.
    for (const i32 dir : {-1, 1}) {
        const i32 from = dir < 0 ? sure.front() : sure.back();
        bool under = false;
        for (i32 d = 1; d <= 3 && !under; ++d) under = hairy(from + out.x0 + dir * d, static_cast<i32>(line(static_cast<f32>(from + out.x0 + dir * d))));
        if (!under) continue;
        const f32 up = rel(from, true), down = rel(from, false), half = 0.5f * (down - up), mid = 0.5f * (down + up);
        for (i32 k = from + dir, d = 1; d < tail && k >= 0 && k < static_cast<i32>(out.top.size()); k += dir, ++d) {
            const f32 t = static_cast<f32>(d) / static_cast<f32>(tail), m = line(static_cast<f32>(k + out.x0)) + mid, v = half * std::sqrt(std::max(0.0f, 1.0f - t * t));
            out.top[static_cast<usize>(k)] = m - v;
            out.bot[static_cast<usize>(k)] = m + v;
        }
    }
    const bool same = had && lost * 20 < had && (all - both) * 4 < all;
    if (same) return out;
    if (had > 3 * all) return none;   // achou menos do que já havia
    // O que sobrou com o nome dela: a tinta ligada ao cabelo é da mecha; o resto é do rosto.
    std::vector<usize> todo;
    std::vector<u8> mark(c.n, 0);
    for (i32 y = 1; y + 1 < H; ++y) for (i32 x = 1; x + 1 < W; ++x) {
        const usize i = c.at(x, y);
        if (labels[i] != mine || own[i]) continue;
        mark[i] = 1;
        if (hairy(x - 1, y) || hairy(x + 1, y) || hairy(x, y - 1)) todo.push_back(i);
    }
    // A cor da dobra: outro arco, perto do olho.
    const auto fold = [&](usize i) {
        const i32 x = static_cast<i32>(i % c.w), y = static_cast<i32>(i / c.w);
        for (usize a = 0; a < arcs.size(); ++a) {
            if (static_cast<i32>(a) == pick) continue;
            const f64 u = (x - ce.x) / s.x;
            if (std::fabs(y + 0.5 - (arcs[a].p[0] + u * (arcs[a].p[1] + u * arcs[a].p[2]))) < 0.5 * arcs[a].thick + 1.5 && gap(i, segs[arcs[a].in[0]].col) < 40.0f) return true;
        }
        return false;
    };
    while (!todo.empty()) {
        const usize i = todo.back();
        todo.pop_back();
        if (mark[i] != 1) continue;
        if (gap(i, skin) < 60.0f || fold(i)) continue;
        mark[i] = 2;
        for (const usize j : {i - 1, i + 1, i - c.w, i + c.w}) if (mark[j] == 1) todo.push_back(j);
    }
    for (usize i = 0; i < c.n; ++i) {
        if (own[i]) { labels[i] = mine; source[i] = gap(i, out.ink) <= 30.0f; faceShape[i] = 1; }
        else if (mark[i] == 2) { labels[i] = kPartHairFront; source[i] = 0; faceShape[i] = 1; }
        else if (labels[i] == mine) { labels[i] = kPartFace; source[i] = 1; faceShape[i] = 1; }
    }
    return out;
}

/// Cada traço de contorno inteiro numa peça só: a da frente das duas que ele separa. Dividido ao
/// meio, ele virava dois riscos quando uma anda mais que a outra. A orelha fechada por traço
/// também passa a ser uma peça inteira (metade dela ficava com o rosto).
static void own_lines(const Canvas& c, std::vector<u8>& labels, std::vector<u8>& source, std::vector<u8>& faceShape, const Rig& r) {
    const u32 w = c.w, h = c.h;
    const i32 W = static_cast<i32>(w), H = static_cast<i32>(h), R = std::clamp(static_cast<i32>(std::lround(0.035f * r.faceR.x)) + 1, 2, 14);
    const auto part = [](u8 l) { return l <= kPartEars || l == kPartHairFront || l == kPartSideLocks || l == kPartAccessory; };
    // Traço: bem mais escuro que o que há dos dois lados (fechamento − imagem).
    std::vector<f32> L(c.n), hi, lo;
    for (usize i = 0; i < c.n; ++i) L[i] = (0.299f * c.rgba[i * 4] + 0.587f * c.rgba[i * 4 + 1] + 0.114f * c.rgba[i * 4 + 2]) * c.alpha[i] + 255.0f * (1.0f - c.alpha[i]);
    const auto sweep = [&](const std::vector<f32>& in, std::vector<f32>& out, bool up) {
        std::vector<f32> t(c.n);
        const auto best = [&](f32 a, f32 b) { return up ? std::max(a, b) : std::min(a, b); };
        for (i32 y = 0; y < H; ++y) for (i32 x = 0; x < W; ++x) { f32 v = in[c.at(x, y)]; for (i32 k = std::max(0, x - R); k <= std::min(W - 1, x + R); ++k) v = best(v, in[c.at(k, y)]); t[c.at(x, y)] = v; }
        out = t;
        for (i32 k = 1; k <= R; ++k) for (i32 y = 0; y < H; ++y) { const usize a = c.at(0, std::max(0, y - k)), b = c.at(0, std::min(H - 1, y + k)), o = c.at(0, y); for (i32 x = 0; x < W; ++x) out[o + x] = best(out[o + x], best(t[a + x], t[b + x])); }
    };
    sweep(L, hi, true);
    sweep(hi, lo, false);
    std::vector<u8> line(c.n, 0), core(c.n, 0);
    for (usize i = 0; i < c.n; ++i) if (part(labels[i])) { core[i] = lo[i] - L[i] > 45.0f && L[i] < 125.0f; line[i] = lo[i] - L[i] > 14.0f; }
    // O claro só conta encostado no traço (a borda suave dele).
    std::vector<u8> by = core;
    morph(by, w, h, 2, true);
    for (usize i = 0; i < c.n; ++i) line[i] = line[i] && by[i];
    // A grossura comum do traço.
    f32 pen = 0.0f;
    {
        const std::vector<f32> d = character::trace::inner_distance(line, w, h);
        std::vector<f32> v;
        for (i32 y = 1; y + 1 < H; ++y) for (i32 x = 1; x + 1 < W; ++x) if (const usize i = c.at(x, y); core[i] && d[i] >= d[i - 1] && d[i] >= d[i + 1] && d[i] >= d[i - w] && d[i] >= d[i + w]) v.push_back(d[i]);
        if (v.size() < 60) return;   // desenho sem contorno
        pen = 2.0f * median(v);
    }
    const auto jump = [&](usize a, usize b) { return std::max({std::abs(static_cast<i32>(c.rgba[a * 4]) - c.rgba[b * 4]), std::abs(static_cast<i32>(c.rgba[a * 4 + 1]) - c.rgba[b * 4 + 1]), std::abs(static_cast<i32>(c.rgba[a * 4 + 2]) - c.rgba[b * 4 + 2])}); };
    // Manchas lisas entre os traços.
    std::vector<i32> id(c.n, -1);
    std::vector<std::array<u32, kPartRoleCount>> votes;
    std::vector<u8> flat;   // manchas de verdade; a beirada solta de um traço não conta
    std::vector<usize> todo, all;
    const f32 head = 3.14159f * r.faceR.x * r.faceR.y;
    for (usize s = 0; s < c.n; ++s) {
        if (id[s] >= 0 || line[s] || !part(labels[s])) continue;
        const i32 k = static_cast<i32>(votes.size());
        votes.push_back({});
        all.clear();
        todo.assign(1, s);
        id[s] = k;
        while (!todo.empty()) {
            const usize i = todo.back();
            todo.pop_back();
            all.push_back(i);
            ++votes[static_cast<usize>(k)][labels[i]];
            const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
            const auto go = [&](usize j) { if (id[j] < 0 && !line[j] && part(labels[j]) && jump(i, j) <= 14) { id[j] = k; todo.push_back(j); } };
            if (x > 0) go(i - 1);
            if (x + 1 < W) go(i + 1);
            if (y > 0) go(i - w);
            if (y + 1 < H) go(i + w);
        }
        const auto& t = votes[static_cast<usize>(k)];
        const u32 most = static_cast<u32>(std::max_element(t.begin(), t.end()) - t.begin());
        const f32 area = static_cast<f32>(all.size());
        flat.push_back(area > pen * pen);
        u32 to = kPartRoleCount;
        // A orelha inteira: fechada pelo traço e pequena perto do rosto.
        if (t[kPartEars] > 0.25f * area && t[kPartFace] + t[kPartEars] > 0.8f * area && area < 0.12f * head) to = kPartEars;
        else if (area < 0.012f * head && t[most] > 0.5f * area && all.size() > 3) to = most;
        if (to == kPartRoleCount) continue;
        for (const usize i : all) if (labels[i] != to) { if (labels[i] == kPartFace) faceShape[i] = 1; labels[i] = static_cast<u8>(to); source[i] = 1; }
    }
    // Cabelo de trás e franja em manchas separadas pelo traço: a mancha de trás que estava
    // cortada em linha reta entre as duas peças volta a ser uma só.
    {
        bool fringe = false;
        for (const auto& t : votes) { u32 sum = 0; for (const u32 q : t) sum += q; fringe = fringe || (static_cast<f32>(t[kPartHairFront]) > 0.1f * head && t[kPartHairFront] * 10 > sum * 9); }
        std::vector<u8> whole(votes.size(), 0);
        for (usize k = 0; k < votes.size(); ++k) {
            const auto& t = votes[k];
            whole[k] = fringe && t[kPartHairBack] && t[kPartHairFront] && static_cast<f32>(t[kPartHairBack]) > 0.3f * static_cast<f32>(t[kPartHairBack] + t[kPartHairFront]);
        }
        for (usize i = 0; i < c.n; ++i) if (id[i] >= 0 && whole[static_cast<usize>(id[i])] && labels[i] == kPartHairFront) { labels[i] = kPartHairBack; source[i] = 1; }
    }
    // O cabelo que abraça a orelha passa por trás dela: dali para baixo ele é cabelo de trás.
    // (As duas peças de cabelo têm a mesma profundidade dos lados da cabeça: não racha.)
    for (const f32 side : {-1.0f, 1.0f}) {
        u32 touch = 0, rim = 0, low = 0;
        i32 top = H, x0 = W, x1 = 0, y1 = 0;
        for (i32 y = 1; y + 1 < H; ++y) for (i32 x = 1; x + 1 < W; ++x) if (labels[c.at(x, y)] == kPartEars && (static_cast<f32>(x) - r.face.x) * side > 0.0f) { top = std::min(top, y); y1 = std::max(y1, y); x0 = std::min(x0, x); x1 = std::max(x1, x); }
        if (x1 <= x0) continue;
        for (i32 y = top; y <= y1; ++y) for (i32 x = x0; x <= x1; ++x) {
            const usize i = c.at(x, y);
            if (labels[i] != kPartEars) continue;
            for (const usize j : {i - 1, i + 1, i - w, i + w}) if (labels[j] != kPartEars) { ++rim; if (labels[j] == kPartHairFront) { ++touch; low += y > (top + y1) / 2; } break; }
        }
        if (touch * 10 < rim * 3 || low * 20 < rim) continue;
        const i32 from = top - static_cast<i32>(pen);
        for (i32 y = std::max(from, 0); y < H; ++y) for (i32 x = 0; x < W; ++x)
            if (const usize i = c.at(x, y); labels[i] == kPartHairFront && (side < 0.0f ? x <= x1 : x >= x0)) labels[i] = kPartHairBack;
        // O traço da orelha encostado no cabelo escuro não serve de cor para o que há atrás dela.
        std::vector<u8> ear(c.n);
        for (usize i = 0; i < c.n; ++i) ear[i] = labels[i] == kPartEars;
        morph(ear, w, h, static_cast<i32>(std::ceil(pen)), true);
        f64 ink[3] = {}, fur[3] = {}, ni = 0.0, nf = 0.0;
        for (i32 y = top; y <= y1; ++y) for (i32 x = std::max(x0 - 4 * R, 0); x <= std::min(x1 + 4 * R, W - 1); ++x) {
            const usize i = c.at(x, y);
            const bool e = labels[i] == kPartEars && L[i] < 70.0f, f = labels[i] == kPartHairBack && !ear[i];
            for (u32 k = 0; k < 3; ++k) { if (e) ink[k] += c.rgba[i * 4 + k]; if (f) fur[k] += c.rgba[i * 4 + k]; }
            ni += e; nf += f;
        }
        for (usize i = 0; i < c.n; ++i) {
            if (!ear[i] || labels[i] != kPartHairBack) continue;
            source[i] = 0;
            f64 a = 0.0, b = 0.0;
            for (u32 k = 0; k < 3; ++k) { a += std::pow(c.rgba[i * 4 + k] - ink[k] / std::max(ni, 1.0), 2.0); b += std::pow(c.rgba[i * 4 + k] - fur[k] / std::max(nf, 1.0), 2.0); }
            if (ni > 20.0 && nf > 20.0 && a < b) labels[i] = kPartEars;
        }
    }
    // O dono: das duas manchas que o traço separa (uma de cada lado dele), a mais à frente.
    std::vector<u8> owner(c.n, kNone), tip(c.n, 0);
    {
        const i32 far = std::clamp(static_cast<i32>(std::ceil(1.7f * pen)) + 1, 3, 24);
        struct Step { i32 x, y; f32 d; };
        std::vector<Step> ring;
        for (i32 y = -far; y <= far; ++y) for (i32 x = -far; x <= far; ++x) if (const f32 d = std::sqrt(static_cast<f32>(x * x + y * y)); d > 0.0f && d <= static_cast<f32>(far)) ring.push_back({x, y, d});
        std::sort(ring.begin(), ring.end(), [](const Step& p, const Step& q) { return p.d < q.d; });
        for (i32 y = 0; y < H; ++y) for (i32 x = 0; x < W; ++x) {
            const usize i = c.at(x, y);
            if (!line[i]) continue;
            const Step* first = nullptr;
            u8 near = kNone;
            for (const Step& q : ring) {
                const i32 px = x + q.x, py = y + q.y;
                if (px < 0 || py < 0 || px >= W || py >= H) continue;
                const usize j = c.at(px, py);
                if (line[j] || id[j] < 0 || !flat[static_cast<usize>(id[j])]) continue;
                if (!first) { first = &q; near = labels[j]; continue; }
                if (static_cast<f32>(q.x * first->x + q.y * first->y) > -0.5f * q.d * first->d) continue;
                if (q.d + first->d > 1.9f * pen + 2.0f) break;
                owner[i] = std::max(near, labels[j]);
                tip[i] = near == labels[j];
                break;
            }
            // Encontro de três traços: fica com a mancha mais perto, se a dele está longe.
            if (owner[i] == kNone && first && near != labels[i] && labels[i] != kPartHairFront) {
                bool own = false;
                for (const Step& q : ring) {
                    if (q.d > first->d + 0.5f * pen) break;
                    const i32 px = x + q.x, py = y + q.y;
                    if (px < 0 || py < 0 || px >= W || py >= H) continue;
                    const usize j = c.at(px, py);
                    if (!line[j] && id[j] >= 0 && labels[j] == labels[i]) { own = true; break; }
                }
                if (!own) owner[i] = near;
            }
        }
    }
    // A ponta da mecha é só traço, com a mesma mancha dos dois lados: é da peça em que ela começa.
    {
        std::vector<u8> seen(c.n, 0);
        for (usize s = 0; s < c.n; ++s) {
            if (!tip[s] || seen[s]) continue;
            const u8 l = owner[s];
            u8 to = l;
            all.clear();
            todo.assign(1, s);
            seen[s] = 1;
            while (!todo.empty()) {
                const usize i = todo.back();
                todo.pop_back();
                all.push_back(i);
                const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                const auto go = [&](usize j) { if (tip[j] && owner[j] == l) { if (!seen[j]) { seen[j] = 1; todo.push_back(j); } } else if (line[j] && owner[j] != kNone && !tip[j]) to = std::max(to, owner[j]); else if (line[j] && owner[j] == kNone && l == kPartBackground && labels[j] == kPartHairFront) to = kPartHairFront; };
                if (x > 0) go(i - 1);
                if (x + 1 < W) go(i + 1);
                if (y > 0) go(i - w);
                if (y + 1 < H) go(i + w);
            }
            // O resto com a mesma mancha dos dois lados não é contorno (fio de cabelo solto): fica como está.
            const bool end = to != l && static_cast<f32>(all.size()) < 6.0f * pen * pen;
            for (const usize i : all) owner[i] = end ? to : labels[i];
        }
    }
    usize moved = 0;
    for (usize i = 0; i < c.n; ++i) {
        if (!line[i]) continue;
        source[i] = 0;
        if (owner[i] == kNone || owner[i] == kPartBackground || owner[i] == labels[i]) continue;   // traço é sempre de alguém
        if (labels[i] == kPartFace) faceShape[i] = 1;
        labels[i] = owner[i];
        ++moved;
    }
    // A pontinha do traço do pescoço que ficou com o rosto, no canto do queixo: é do pescoço.
    for (i32 y = 1; y < H; ++y)
        for (i32 x = 1; x + 1 < W; ++x) {
            if (labels[c.at(x, y)] != kPartFace || labels[c.at(x - 1, y)] == kPartFace) continue;
            i32 e = x;
            i32 ink = 0;
            while (e < W && labels[c.at(e, y)] == kPartFace) { ink += line[c.at(e, y)]; ++e; }
            const auto side = [&](i32 q) { const u8 l = q >= 0 && q < W ? labels[c.at(q, y)] : kPartBackground; return l == kPartNeck ? 1 : l == kPartHairBack || l == kPartBackground ? 2 : 0; };
            if (ink * 2 > e - x && static_cast<f32>(e - x) <= pen + 2.5f && side(x - 1) + side(e) == 3 && side(x - 1) * side(e) == 2)
                for (i32 q = x; q < e; ++q) labels[c.at(q, y)] = kPartNeck;
            x = e;
        }
    // Os farelos que sobram no encontro das três vão para quem está em volta.
    const usize crumb = static_cast<usize>(1.6f * pen * pen);
    std::fill(id.begin(), id.end(), -1);
    for (usize s = 0; s < c.n; ++s) {
        if (id[s] >= 0 || !part(labels[s])) continue;
        const u8 l = labels[s];
        std::array<u32, kPartRoleCount> t{};
        bool eye = false;   // pedaço de mecha entre o cílio e a íris: é dela
        all.clear();
        todo.assign(1, s);
        id[s] = 0;
        while (!todo.empty()) {
            const usize i = todo.back();
            todo.pop_back();
            all.push_back(i);
            const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
            const auto go = [&](usize j) { if (labels[j] == l) { if (id[j] < 0) { id[j] = 0; todo.push_back(j); } } else if (labels[j] < kPartRoleCount) { ++t[labels[j]]; eye = eye || !part(labels[j]); } else eye = true; };
            if (x > 0) go(i - 1);
            if (x + 1 < W) go(i + 1);
            if (y > 0) go(i - w);
            if (y + 1 < H) go(i + w);
        }
        const u32 to = static_cast<u32>(std::max_element(t.begin(), t.end()) - t.begin());
        // Ilha de rosto no meio do cabelo (o brilho da mecha) é cabelo.
        const bool isle = l == kPartFace && to == kPartHairFront && static_cast<f32>(all.size()) < 0.02f * head && std::count_if(t.begin(), t.end(), [](u32 q) { return q > 0; }) == 1;
        // Lasca com o nome da franja, solta dela, no meio da cortina de trás ou do rosto: não é mecha.
        const bool chip = l == kPartHairFront && !eye && static_cast<f32>(all.size()) < 7.0f * pen * pen && static_cast<f32>(all.size()) < 0.006f * head;
        if ((all.size() > crumb && !isle && !chip) || (eye && l == kPartHairFront)) continue;
        if (!t[to] || !part(static_cast<u8>(to))) continue;
        for (const usize i : all) { labels[i] = static_cast<u8>(to); source[i] = 0; }
    }
}

static void lift_hair_brows(const std::vector<u8>& mark, u32 w, f32 faceHalf, PartSet& out) {
    const auto hair = std::find_if(out.parts.begin(), out.parts.end(), [](const Part& p) { return p.role == kPartHairFront; });
    if (hair == out.parts.end() || !hair->w || !hair->h) return;
    Part& hp = *hair;
    const usize hn = static_cast<usize>(hp.w) * hp.h;
    const i32 HW = static_cast<i32>(hp.w), HH = static_cast<i32>(hp.h);
    const i32 grow = std::max(1, static_cast<i32>(std::lround(0.012f * faceHalf)));
    std::vector<Part> lifted;
    for (u32 e = 0; e < 2; ++e) {
        std::vector<u8> m(hn, 0);
        Box b{HW, HH, 0, 0};
        for (i32 y = 0; y < HH; ++y)
            for (i32 x = 0; x < HW; ++x) {
                if (mark[(static_cast<usize>(y) + hp.y0) * w + static_cast<usize>(x) + hp.x0] != e + 1) continue;
                m[static_cast<usize>(y) * hp.w + static_cast<usize>(x)] = 1;
                b.x0 = std::min(b.x0, x); b.y0 = std::min(b.y0, y); b.x1 = std::max(b.x1, x + 1); b.y1 = std::max(b.y1, y + 1);
            }
        if (b.empty()) continue;
        morph(m, hp.w, hp.h, grow, true);
        const i32 pad = grow + std::max(4, static_cast<i32>(std::lround(0.08f * faceHalf)));
        b = Box{std::max(b.x0 - pad, 0), std::max(b.y0 - pad, 0), std::min(b.x1 + pad, HW), std::min(b.y1 + pad, HH)};
        const u32 bw = static_cast<u32>(b.x1 - b.x0), bh = static_cast<u32>(b.y1 - b.y0);
        std::vector<f32> rgb(static_cast<usize>(bw) * bh * 3, 0.0f);
        std::vector<u8> known(static_cast<usize>(bw) * bh, 0), region(static_cast<usize>(bw) * bh, 0);
        usize sure = 0;
        for (u32 y = 0; y < bh; ++y)
            for (u32 x = 0; x < bw; ++x) {
                const usize i = (static_cast<usize>(y) + static_cast<usize>(b.y0)) * hp.w + x + static_cast<usize>(b.x0), o = static_cast<usize>(y) * bw + x;
                const u8* s = &hp.rgba[i * 4];
                for (u32 k = 0; k < 3; ++k) rgb[o * 3 + k] = srgb_to_linear(s[k]);
                region[o] = m[i] && s[3] == 255;
                known[o] = !m[i] && s[3] == 255;
                sure += known[o];
            }
        if (sure < 8) continue;
        const std::vector<f32> was = rgb;
        membrane_fill(rgb, known, region, bw, bh);
        // A tinta: o mais escuro do traço. O alfa é quanto cada pixel anda do cabelo até ela.
        std::vector<std::pair<f32, usize>> dark;
        for (usize o = 0; o < region.size(); ++o) if (region[o]) dark.push_back({was[o * 3] + was[o * 3 + 1] + was[o * 3 + 2], o});
        if (dark.size() < 4) continue;
        std::sort(dark.begin(), dark.end());
        f32 ink[3] = {0, 0, 0};
        const usize take = std::max<usize>(dark.size() / 8, 1);
        for (usize k = 0; k < take; ++k) for (u32 q = 0; q < 3; ++q) ink[q] += was[dark[k].second * 3 + q] / static_cast<f32>(take);
        Part p;
        p.role = kPartBrowL + e;
        p.x0 = hp.x0 + static_cast<u32>(b.x0);
        p.y0 = hp.y0 + static_cast<u32>(b.y0);
        p.w = bw;
        p.h = bh;
        p.rgba.assign(static_cast<usize>(bw) * bh * 4, 0);
        for (usize o = 0; o < region.size(); ++o) {
            if (!region[o]) continue;
            f32 num = 0.0f, den = 1e-5f;
            for (u32 k = 0; k < 3; ++k) { const f32 d = ink[k] - rgb[o * 3 + k]; num += (was[o * 3 + k] - rgb[o * 3 + k]) * d; den += d * d; }
            f32 a = saturate(num / den);
            f32 F[3];
            for (u32 k = 0; k < 3; ++k) {
                // O alfa que deixa a cor da peça dentro de 0..1: a soma fica exata.
                const f32 B = rgb[o * 3 + k], C = was[o * 3 + k];
                if (B > 1e-4f) a = std::max(a, (B - C) / B);
                if (B < 1.0f - 1e-4f) a = std::max(a, (C - B) / (1.0f - B));
            }
            a = saturate(a);
            const u8 a8 = static_cast<u8>(std::lround(a * 255.0f));
            const usize i = (o / bw + static_cast<usize>(b.y0)) * hp.w + o % bw + static_cast<usize>(b.x0);
            for (u32 k = 0; k < 3; ++k) hp.rgba[i * 4 + k] = linear_to_srgb8(rgb[o * 3 + k]);
            if (!a8) continue;
            for (u32 k = 0; k < 3; ++k) {
                F[k] = saturate((was[o * 3 + k] - (1.0f - a) * rgb[o * 3 + k]) / a);
                p.rgba[o * 4 + k] = linear_to_srgb8(F[k]);
            }
            p.rgba[o * 4 + 3] = a8;
        }
        lifted.push_back(std::move(p));
    }
    usize at = static_cast<usize>(hair - out.parts.begin()) + 1;
    for (Part& p : lifted) {
        // A dobra da pálpebra que tinha ficado no lugar dela volta a ser só uma parte.
        if (std::any_of(out.parts.begin(), out.parts.end(), [&](const Part& q) { return q.role == p.role; })) continue;
        out.parts.insert(out.parts.begin() + static_cast<std::ptrdiff_t>(at++), std::move(p));
    }
}

namespace {

/// O olho desenhado costuma ser mais largo que o dos pontos do rosto: o resto do branco (e o
/// traço cercado por ele) estava rotulado como rosto. Ele cresce pela cor até o traço fechar;
/// se vazar para a pele, fica como estava.
void widen_eye(const Canvas& c, std::vector<u8>& labels, std::vector<u8>& source, const Rig& r, u32 e) {
    const Vec2 m = r.eye[e], s{std::max(r.eyeR[e].x, 1.0f), std::max(r.eyeR[e].y, 1.0f)};
    const Box z = box_of(m.x - 2.4f * s.x, m.y - 1.7f * s.y, m.x + 2.4f * s.x, m.y + 1.7f * s.y, c.w, c.h);
    if (z.empty() || z.x1 - z.x0 < 6 || z.y1 - z.y0 < 6) return;
    const u8 white = static_cast<u8>(kPartEyeWhiteL + e), iris = static_cast<u8>(kPartIrisL + e);
    std::array<std::vector<f32>, 3> eye, skin;
    usize had = 0;
    for (i32 y = z.y0; y < z.y1; ++y)
        for (i32 x = z.x0; x < z.x1; ++x) {
            const usize i = c.at(x, y);
            const u8* q = &c.rgba[i * 4];
            had += labels[i] == white || labels[i] == iris;
            auto* to = labels[i] == white ? &eye : labels[i] == kPartFace && source[i] ? &skin : nullptr;
            if (to) for (u32 k = 0; k < 3; ++k) (*to)[k].push_back(q[k]);
        }
    if (eye[0].size() < 12 || skin[0].size() < 12) return;
    f32 W3[3], S3[3], apart = 0.0f;
    for (u32 k = 0; k < 3; ++k) { W3[k] = percentile(eye[k], 0.7f); S3[k] = median(skin[k]); apart = std::max(apart, std::fabs(W3[k] - S3[k])); }
    if (apart < 16.0f || 0.299f * W3[0] + 0.587f * W3[1] + 0.114f * W3[2] < 150.0f) return;
    const f32 near = clampf(0.4f * apart, 6.0f, 30.0f);
    const auto gap = [&](usize i, const f32* q) { f32 d = 0.0f; for (u32 k = 0; k < 3; ++k) d = std::max(d, std::fabs(static_cast<f32>(c.rgba[i * 4 + k]) - q[k])); return d; };
    std::vector<usize> todo, got;
    const std::vector<u8> was = labels;
    for (i32 y = z.y0 + 1; y + 1 < z.y1; ++y)
        for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) if (const usize i = c.at(x, y); labels[i] == white && gap(i, W3) <= near) todo.push_back(i);
    bool leak = false;
    while (!todo.empty() && !leak) {
        const usize i = todo.back();
        todo.pop_back();
        for (const usize j : {i - 1, i + 1, i - c.w, i + c.w}) {
            if (labels[j] != kPartFace || gap(j, W3) > near || gap(j, S3) < near) continue;
            const i32 x = static_cast<i32>(j % c.w), y = static_cast<i32>(j / c.w);
            if (x <= z.x0 + 1 || y <= z.y0 + 1 || x + 2 >= z.x1 || y + 2 >= z.y1) { leak = true; break; }
            labels[j] = white;
            got.push_back(j);
            todo.push_back(j);
        }
        leak = leak || got.size() > 2 * had;
    }
    if (leak || got.size() < 4) { labels = was; return; }
    for (usize i : got) source[i] = 0;
    // O traço e o anel da íris entre dois pedaços do olho, na mesma coluna, são do olho.
    for (i32 x = z.x0; x < z.x1; ++x) {
        i32 a = -1, b = -1;
        for (i32 y = z.y0; y < z.y1; ++y) if (const u8 l = labels[c.at(x, y)]; l == white || l == iris) { if (a < 0) a = y; b = y; }
        for (i32 y = a; a >= 0 && y < b; ++y) if (const usize i = c.at(x, y); labels[i] == kPartFace) { labels[i] = iris; source[i] = 0; }
    }
}

/// A mecha da franja que passa na frente do cílio e do olho ficava partida: a ponta dela
/// estava rotulada como cílio ou íris e descia com a pálpebra. Ela é seguida pela cor do
/// cabelo ali perto e leva o próprio contorno; o que há por baixo é refeito depois.
/// `held` = os pixels dela: nada do olho pode ser pintado com a cor deles.
void eye_strand(const Canvas& c, std::vector<u8>& labels, std::vector<u8>& source, const Rig& r, u32 e, std::vector<u8>& held) {
    const Vec2 m = r.eye[e], s{std::max(r.eyeR[e].x, 1.0f), std::max(r.eyeR[e].y, 1.0f)};
    const Box z = box_of(m.x - 2.1f * s.x, m.y - std::max(3.4f * s.y, 2.2f * s.x), m.x + 2.1f * s.x, m.y + std::max(1.5f * s.y, 1.1f * s.x), c.w, c.h);
    const i32 zw = z.x1 - z.x0, zh = z.y1 - z.y0;
    if (z.empty() || zw < 10 || zh < 10) return;
    const auto pick = [&](std::array<std::vector<f32>, 3>& to, usize i) { for (u32 k = 0; k < 3; ++k) to[k].push_back(c.rgba[i * 4 + k]); };
    const auto gap = [&](usize i, const f32* q) { f32 d = 0.0f; for (u32 k = 0; k < 3; ++k) d = std::max(d, std::fabs(static_cast<f32>(c.rgba[i * 4 + k]) - q[k])); return d; };
    const auto apart = [](const f32* a, const f32* b) { return std::max({std::fabs(a[0] - b[0]), std::fabs(a[1] - b[1]), std::fabs(a[2] - b[2])}); };
    const auto eyeLabel = [](u8 l) { return l >= kPartEyeWhiteL && l <= kPartIrisR; };
    std::array<std::vector<f32>, 3> hair, ink, skin, white;
    for (i32 y = z.y0 + 3; y + 3 < z.y1; ++y)
        for (i32 x = z.x0 + 3; x + 3 < z.x1; ++x) {
            const usize i = c.at(x, y);
            const u8 l = labels[i];
            if (l == kPartHairFront) { if (source[i] && labels[i - 3] == l && labels[i + 3] == l && labels[i - 2 * c.w] == l) pick(hair, i); }
            else if (l == kPartLashL + e) pick(ink, i);
            else if (l == kPartFace && source[i]) pick(skin, i);
            else if (l == kPartEyeWhiteL + e) pick(white, i);
        }
    if (hair[0].size() < 20 || ink[0].size() < 12 || skin[0].size() < 20) return;
    f32 H3[3], K3[3], S3[3], W3[3] = {-999.0f, -999.0f, -999.0f};
    for (u32 k = 0; k < 3; ++k) { H3[k] = median(hair[k]); K3[k] = percentile(ink[k], 0.35f); S3[k] = median(skin[k]); if (white[k].size() > 8) W3[k] = median(white[k]); }
    // Da mesma cor do cílio ou da pele não dá para separar.
    const f32 room = std::min(apart(H3, K3), apart(H3, S3));
    if (room < 14.0f) return;
    const f32 near = clampf(0.42f * room, 7.0f, 42.0f);
    const bool pale = apart(H3, W3) < 2.0f * near;
    std::vector<u8> mark(static_cast<usize>(zw) * zh, 0);   // 1 = achado agora
    const auto zat = [&](usize i) { return static_cast<usize>(static_cast<i32>(i / c.w) - z.y0) * zw + static_cast<usize>(static_cast<i32>(i % c.w) - z.x0); };
    const auto inside = [&](usize i) { const i32 x = static_cast<i32>(i % c.w), y = static_cast<i32>(i / c.w); return x > z.x0 && y > z.y0 && x + 1 < z.x1 && y + 1 < z.y1; };
    const auto loose = [&](usize i) { const u8 l = labels[i]; return l == kPartFace || l == kPartLashL + e || (!pale && eyeLabel(l)); };
    std::vector<usize> todo, got;
    for (i32 y = z.y0 + 1; y + 1 < z.y1; ++y)
        for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) if (const usize i = c.at(x, y); labels[i] == kPartHairFront && gap(i, H3) <= near) todo.push_back(i);
    while (!todo.empty()) {
        const usize i = todo.back();
        todo.pop_back();
        for (const usize j : {i - 1, i + 1, i + c.w, i + c.w - 1, i + c.w + 1}) {
            if (!inside(j) || mark[zat(j)] || !loose(j) || gap(j, H3) > near) continue;
            mark[zat(j)] = 1;
            got.push_back(j);
            todo.push_back(j);
        }
    }
    // Só mecha: linha estreita. Uma área larga da cor do cabelo é outra coisa; se quase tudo
    // é largo, nada dali é mecha.
    {
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(mark, static_cast<u32>(zw), Box{0, 0, zw, zh}, true, id, comps);
        std::vector<u32> wide(comps.size(), 0);
        std::vector<u8> fat(mark.size(), 0);
        for (i32 y = 0; y < zh; ++y)
            for (i32 x = 0; x < zw;) {
                const usize at = static_cast<usize>(y) * zw + x;
                i32 run = 0;
                while (x + run < zw && mark[at + run]) ++run;
                if (static_cast<f32>(run) > 0.45f * s.x) for (i32 q = 0; q < run; ++q) { fat[at + q] = 1; ++wide[static_cast<usize>(id[at + q] - 1)]; }
                x += std::max(run, 1);
            }
        std::erase_if(got, [&](usize i) {
            const usize at = zat(i), q = static_cast<usize>(id[at] - 1);
            if (!fat[at] && wide[q] * 2 < static_cast<u32>(comps[q].n)) return false;
            mark[at] = 0;
            return true;
        });
    }
    const std::vector<u8> was(labels);
    const auto take = [&](usize i) { labels[i] = kPartHairFront; source[i] = 0; held[i] = 255; };
    for (usize i : got) take(i);
    // O contorno do cabelo, medido onde ele faz divisa com a pele da testa.
    std::vector<f32> pens;
    std::array<std::vector<f32>, 3> line;
    usize bare = 0;
    const f32 light = 0.299f * S3[0] + 0.587f * S3[1] + 0.114f * S3[2], own = 0.299f * H3[0] + 0.587f * H3[1] + 0.114f * H3[2];
    const auto lum = [&](usize i) { return 0.299f * c.rgba[i * 4] + 0.587f * c.rgba[i * 4 + 1] + 0.114f * c.rgba[i * 4 + 2]; };
    const i32 most = std::max(3, static_cast<i32>(0.2f * s.x)), lid = static_cast<i32>(m.y - 1.35f * s.y);
    for (i32 y = z.y0 + 1; y < std::min(lid, z.y1 - 1); ++y)
        for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) {
            const usize i = c.at(x, y);
            if (labels[i] != kPartHairFront || gap(i, H3) > near) continue;
            for (const i32 step : {-1, 1}) {
                i32 q = 1, drawn = 0;
                for (; q <= most + 2 && x + step * q > z.x0 && x + step * q < z.x1; ++q) {
                    const usize j = c.at(x + step * q, y);
                    if (gap(j, H3) <= near || gap(j, S3) < 14.0f) break;
                    if (lum(j) < std::min(0.5f * light, own - 6.0f)) ++drawn;
                }
                if (q > most + 2 || x + step * q <= z.x0 || x + step * q >= z.x1 || gap(c.at(x + step * q, y), S3) >= 14.0f) continue;
                if (drawn) { pens.push_back(static_cast<f32>(q - 1)); pick(line, c.at(x + step * (1 + q / 2), y)); } else ++bare;
            }
        }
    std::vector<usize> edge;
    for (i32 y = std::max(z.y0 + 1, lid - 2); y + 1 < z.y1; ++y)
        for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) if (const usize i = c.at(x, y); labels[i] == kPartHairFront && gap(i, H3) <= near) edge.push_back(i);
    if (pens.size() > 12 && pens.size() > 2 * bare) {
        const i32 pen = std::min(most, static_cast<i32>(std::lround(percentile(pens, 0.6f)))), tip = 3 * pen;
        f32 L3[3];
        for (u32 k = 0; k < 3; ++k) L3[k] = median(line[k]);
        // Da tinta do contorno, ou no caminho dela para a cor da mecha (a borda macia). Se o
        // cílio tem outra cor, ela não entra.
        const f32 other = apart(L3, K3), slack = other > 16.0f ? std::min(0.45f * other, 24.0f) : 24.0f;
        f32 len = 0.0f;
        for (u32 k = 0; k < 3; ++k) len += (H3[k] - L3[k]) * (H3[k] - L3[k]);
        const auto drawn = [&](usize j) {
            f32 t = 0.0f, q[3];
            for (u32 k = 0; k < 3; ++k) t += (c.rgba[j * 4 + k] - L3[k]) * (H3[k] - L3[k]);
            t = clampf(t / std::max(len, 1.0f), 0.0f, 1.0f);
            for (u32 k = 0; k < 3; ++k) q[k] = L3[k] + t * (H3[k] - L3[k]);
            return gap(j, q) < slack && (t < 0.85f || apart(H3, S3) > 60.0f || gap(j, H3) < gap(j, S3));
        };
        const auto free = [&](u8 l) { return l == kPartFace || l == kPartLashL + e || eyeLabel(l); };
        for (const usize i : edge) {
            const i32 x = static_cast<i32>(i % c.w), y = static_cast<i32>(i / c.w);
            for (i32 dy = 0; dy <= tip; ++dy) {
                const i32 reach = dy <= pen ? pen : pen - (dy - pen) * pen / (tip - pen + 1);
                for (i32 dx = -reach; dx <= reach; ++dx) {
                    if (x + dx <= z.x0 || x + dx + 1 >= z.x1 || y + dy + 1 >= z.y1) continue;
                    if (const usize j = c.at(x + dx, y + dy); free(labels[j]) && drawn(j)) take(j);
                }
            }
        }
        // Falha de um ou dois pixels dentro da ponta.
        for (u32 round = 0; round < 2; ++round)
            for (i32 y = std::max(z.y0 + 2, lid - 2); y + 2 < z.y1; ++y)
                for (i32 x = z.x0 + 2; x + 2 < z.x1; ++x) {
                    const usize i = c.at(x, y);
                    if (!free(labels[i])) continue;
                    const auto hairy = [&](usize j) { return labels[j] == kPartHairFront; };
                    if ((hairy(i - 1) || hairy(i - 2)) && (hairy(i + 1) || hairy(i + 2)) && (hairy(i - c.w) || hairy(i - 2 * c.w))) take(i);
                }
    } else {
        // Sem contorno: só a borda macia da mecha achada (um pixel).
        for (const usize i : got)
            for (const usize j : {i - 1, i + 1, i + c.w}) {
                const u8 l = labels[j];
                if (inside(j) && (l == kPartFace || l == kPartLashL + e || eyeLabel(l)) && gap(j, H3) < 0.75f * room) take(j);
            }
    }
    // Onde a mecha cruza o cílio, a tinta dos dois é a mesma: a ponta sai da geometria. As
    // duas bordas são retas; com o contorno por fora elas se encontram na ponta.
    const bool inkedHair = pens.size() > 12 && pens.size() > 2 * bare;
    const f32 pen0 = inkedHair ? std::min(static_cast<f32>(most), percentile(pens, 0.6f)) : 0.7f;
    const auto core = [&](i32 x, i32 y) { const usize i = c.at(x, y); return labels[i] == kPartHairFront && gap(i, H3) <= near; };
    f32 N3[3] = {H3[0], H3[1], H3[2]}, far = 0.0f;
    if (inkedHair) for (u32 k = 0; k < 3; ++k) { N3[k] = median(line[k]); far += (H3[k] - N3[k]) * (H3[k] - N3[k]); }
    /// A cor é da mecha: a dela, a do contorno ou a passagem entre as duas.
    const auto hers = [&](usize j, bool sure = false) {
        if (sure && labels[j] != kPartFace) return true;   // no corpo da mecha a geometria basta
        if (!inkedHair) return gap(j, H3) < 0.75f * room;
        f32 t = 0.0f, v[3];
        for (u32 k = 0; k < 3; ++k) t += (c.rgba[j * 4 + k] - N3[k]) * (H3[k] - N3[k]);
        t = clampf(t / std::max(far, 1.0f), 0.0f, 1.0f);
        for (u32 k = 0; k < 3; ++k) v[k] = N3[k] + t * (H3[k] - N3[k]);
        const f32 d = gap(j, v);
        return d < 30.0f && d < gap(j, S3);
    };
    std::vector<u8> full(mark.size(), 0);    // quanto do pixel é dela
    std::vector<u8> wedge(mark.size(), 0);   // 1 = da mecha, 2 = logo ao lado dela
    const auto cell = [&](i32 x, i32 y) -> u8& { return wedge[static_cast<usize>(y - z.y0) * zw + static_cast<usize>(x - z.x0)]; };
    for (i32 y = z.y0 + 8; y + 2 < z.y1; ++y)
        for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) {
            if (!core(x, y) || core(x - 1, y)) continue;
            i32 a = x, b = x;
            while (b + 2 < z.x1 && core(b + 1, y)) ++b;
            bool end = true;
            for (i32 q = std::max(z.x0, a - 1); q <= std::min(z.x1 - 1, b + 1) && end; ++q) end = !core(q, y + 1);
            if (!end) continue;
            // Sobe pela mecha enquanto ela for estreita.
            std::vector<Vec2> row{{static_cast<f32>(a), static_cast<f32>(b + 1)}};
            for (i32 v = y - 1; v > z.y0 && row.size() < 96; --v) {
                i32 s0 = -1;
                for (i32 q = std::max(z.x0 + 1, a - 1); q <= std::min(z.x1 - 2, b + 1) && s0 < 0; ++q) if (core(q, v)) s0 = q;
                if (s0 < 0) break;
                i32 na = s0, nb = s0;
                while (na - 1 > z.x0 && core(na - 1, v)) --na;
                while (nb + 2 < z.x1 && core(nb + 1, v)) ++nb;
                if (static_cast<f32>(nb - na) > 0.9f * s.x || std::abs(na - a) > 4 || std::abs(nb - b) > 4) break;
                a = na; b = nb;
                row.push_back({static_cast<f32>(a), static_cast<f32>(b + 1)});
            }
            i32 n = static_cast<i32>(row.size());
            if (n < 8) continue;
            // Duas retas firmes (uma falha da cor não puxa).
            f32 k0[2], k1[2], worst = 1e9f;
            for (; worst > 1.2f && n >= 12; n = worst > 1.2f ? n * 2 / 3 : n) {
            worst = 0.0f;
            for (u32 w = 0; w < 2; ++w) {
                const auto at = [&](i32 i) { return w ? row[static_cast<usize>(i)].y : row[static_cast<usize>(i)].x; };
                std::vector<f32> tilt, off;
                for (i32 i = 0; i + n / 2 < n; ++i) tilt.push_back((at(i + n / 2) - at(i)) / static_cast<f32>(n / 2));
                k1[w] = median(tilt);
                for (i32 i = 0; i < n; ++i) off.push_back(at(i) - k1[w] * static_cast<f32>(i));
                k0[w] = median(off);
                for (f32& v : off) v = std::fabs(v - k0[w]);
                worst = std::max(worst, percentile(off, 0.8f));
            }
            }
            if (worst > 1.2f) continue;
            // Esta mecha tem contorno? (A franja pode ter e ela não.)
            f32 pen = pen0;
            if (inkedHair) {
                u32 yes = 0, all = 0;
                for (i32 i = 0; i < n; ++i)
                    for (u32 w = 0; w < 2; ++w) {
                        const Vec2 o = row[static_cast<usize>(i)];
                        const i32 q = static_cast<i32>(w ? o.y + 0.5f * pen0 : o.x - 0.5f * pen0 - 0.5f);
                        if (q <= z.x0 || q + 1 >= z.x1) continue;
                        ++all;
                        yes += gap(c.at(q, y - i), N3) < 30.0f && (apart(N3, K3) < 16.0f || gap(c.at(q, y - i), N3) < gap(c.at(q, y - i), K3) + 4.0f);
                    }
                if (yes * 2 < all) pen = 0.7f;
            }
            const f32 wa = pen * std::sqrt(1.0f + k1[0] * k1[0]), wb = pen * std::sqrt(1.0f + k1[1] * k1[1]);
            const auto span_at = [&](i32 v) {
                const f32 i = static_cast<f32>(y - v);
                Vec2 t{k0[0] + k1[0] * i - wa, k0[1] + k1[1] * i + wb};
                // Nunca longe do que se vê na própria linha.
                if (v <= y && y - v < n) { const Vec2 o = row[static_cast<usize>(y - v)]; t.x = std::max(t.x, o.x - wa - 1.2f); t.y = std::min(t.y, o.y + wb + 1.2f); }
                return t;
            };
            const i32 last = std::min(z.y1 - 2, y + static_cast<i32>(3.5f * pen) + 2);
            bool cross = false;
            for (i32 v = y - n + 1; v <= last && !cross; ++v) {
                const Vec2 t = span_at(v);
                for (i32 q = std::max(z.x0 + 1, static_cast<i32>(t.x) - 2); q < std::min(static_cast<f32>(z.x1 - 1), t.y + 2.0f) && !cross; ++q) cross = was[c.at(q, v)] == kPartLashL + e;
            }
            if (!cross) continue;
            bool ended = false;
            for (i32 v = y - n + 1; v <= last + 4 && v < z.y1 - 1; ++v) {
                const Vec2 t = span_at(v);
                if (v > y && !ended) {   // abaixo do miolo, só enquanto houver tinta
                    const i32 m0 = std::clamp(static_cast<i32>(0.5f * (t.x + t.y)), z.x0 + 1, z.x1 - 2);
                    ended = !hers(c.at(m0, v));
                }
                const bool some = !ended && v <= last && t.y > t.x;
                const f32 near1 = 3.0f * pen + 2.0f;
                for (i32 q = std::max(z.x0 + 1, static_cast<i32>(std::min(t.x, t.y) - near1)); q < std::min(static_cast<f32>(z.x1 - 1), std::max(t.x, t.y) + near1); ++q) {
                    const f32 mid = static_cast<f32>(q) + 0.5f;
                    const f32 part = some ? std::min(std::min(t.y, mid + 0.5f) - std::max(t.x, mid - 0.5f), 1.0f) : 0.0f;
                    if (part > 0.08f && (v <= y || gap(c.at(q, v), N3) < 30.0f)) { cell(q, v) = 1; u8& f = full[static_cast<usize>(v - z.y0) * zw + static_cast<usize>(q - z.x0)]; f = std::max(f, static_cast<u8>(1.0f + 254.0f * part)); }
                    else if (!cell(q, v)) cell(q, v) = 2;
                }
            }
        }
    for (i32 y = z.y0 + 1; y + 1 < z.y1; ++y)
        for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) {
            const usize i = c.at(x, y);
            const u8 t = cell(x, y), l = labels[i];
            if (t == 1 && l != kPartHairFront && (l == kPartFace || l == kPartLashL + e || eyeLabel(l) || l == kPartBrowL + e) && hers(i, full[zat(i)] > 150)) { take(i); held[i] = std::max<u8>(1, full[zat(i)]); }
            else if (t == 1 && l == kPartHairFront && gap(i, H3) > near) held[i] = std::max<u8>(1, full[zat(i)]);
            else if (t == 2 && l == kPartHairFront && gap(i, H3) > near) {
                // Fora da mecha: volta ao dono, ou ao cílio se é a tinta dele encostada nele.
                if (was[i] != kPartHairFront) { labels[i] = was[i]; held[i] = 0; continue; }
                bool touch = false;
                for (i32 dy = -2; dy <= 2 && !touch; ++dy) for (i32 dx = -2; dx <= 2 && !touch; ++dx) touch = was[c.at(std::clamp(x + dx, z.x0, z.x1 - 1), std::clamp(y + dy, z.y0, z.y1 - 1))] == kPartLashL + e;
                if (touch && gap(i, K3) < 30.0f) labels[i] = static_cast<u8>(kPartLashL + e);
            }
        }
    // Pingo solto da cor da mecha (a borda da pupila) não é dela.
    {
        std::vector<u8> all(mark.size(), 0);
        for (i32 y = z.y0; y < z.y1; ++y) for (i32 x = z.x0; x < z.x1; ++x) all[zat(c.at(x, y))] = labels[c.at(x, y)] == kPartHairFront;
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(all, static_cast<u32>(zw), Box{0, 0, zw, zh}, true, id, comps);
        for (i32 y = z.y0; y < z.y1; ++y)
            for (i32 x = z.x0; x < z.x1; ++x) {
                const usize i = c.at(x, y);
                const i32 k = id[zat(i)];
                if (k && held[i] && was[i] != kPartHairFront && static_cast<f32>(comps[static_cast<usize>(k - 1)].n) < 0.03f * s.x * s.x) { labels[i] = was[i]; held[i] = 0; }
            }
    }
}

/// O olho de desenho em peças. A pálpebra de cima é a pele do rosto, pronta por baixo das
/// peças; o cílio (com a dobra) anda inteiro e cobre o branco e a íris. Os rótulos erram na
/// borda do cílio, na ponta da mecha e no canto do olho: aqui quem manda é a cor da imagem.
/// Em volta do olho cada pixel fica com um dono só e a soma em repouso é a mesma.
EyeShape split_eye(const Canvas& c, std::vector<u8>& labels, std::array<Layer, kPartRoleCount>& layers, const Rig& r, u32 e, const std::vector<u8>& held) {
    Layer& lash = layers[kPartLashL + e];
    Layer& face = layers[kPartFace];
    Layer& wl = layers[kPartEyeWhiteL + e];
    Layer& il = layers[kPartIrisL + e];
    if (lash.box.empty() || face.box.empty()) return EyeShape{};
    const u32 w = c.w, h = c.h;
    const auto color = [&](i32 x, i32 y, u32 k) { return srgb_to_linear(c.rgba[c.at(x, y) * 4 + k]); };
    const auto lum = [&](i32 x, i32 y) { const u8* q = &c.rgba[c.at(x, y) * 4]; return 0.299f * q[0] + 0.587f * q[1] + 0.114f * q[2]; };
    EyeShape shape = measure_eye(c.rgba, labels, w, h, r, e, [&](i32 x, i32 y, u8 (&q)[3]) {
        if (!face.has(x, y) || face.a[face.at(x, y)] < 0.999f) return false;
        for (u32 k = 0; k < 3; ++k) q[k] = linear_to_srgb8(face.rgb[face.at(x, y) * 3 + k]);
        return true;
    });
    if (!shape.ok()) return EyeShape{};
    const f32 tall = shape.low - shape.top;
    const Box z = box_of(shape.x - 1.9f * shape.half, shape.top - 1.5f * tall - shape.pen - 4.0f, shape.x + 1.9f * shape.half + 1.0f, shape.low + 0.8f * tall + 4.0f, w, h);
    const i32 zw = z.x1 - z.x0, zh = z.y1 - z.y0;
    if (zw < 8 || zh < 8) return EyeShape{};
    const usize area = static_cast<usize>(zw) * static_cast<usize>(zh);
    const auto zat = [&](i32 x, i32 y) { return static_cast<usize>(y - z.y0) * static_cast<usize>(zw) + static_cast<usize>(x - z.x0); };
    const auto alpha_of = [](const Layer& l, i32 x, i32 y) { return l.has(x, y) ? l.a[l.at(x, y)] : 0.0f; };
    const auto line_at = [&](f32 x) { return lid_edge(shape, LidPose{}, x); };

    // A mecha na frente do olho fica opaca, com a cor da imagem: o que era a borda meio
    // transparente dela deixava a cor do cabelo no cílio que desce.
    if (Layer& hf = layers[kPartHairFront]; !hf.box.empty())
        for (i32 y = z.y0; y < z.y1; ++y)
            for (i32 x = z.x0; x < z.x1; ++x) {
                if (labels[c.at(x, y)] != kPartHairFront || !hf.has(x, y) || c.alpha[c.at(x, y)] < 0.999f) continue;
                const usize o = hf.at(x, y);
                if (hf.a[o] < 0.3f || hf.a[o] >= 0.999f) continue;
                bool front = false;
                for (u32 q = kPartHairFront + 1; q < kPartRoleCount; ++q) front = front || alpha_of(layers[q], x, y) > 0.0f;
                if (front) continue;
                hf.a[o] = 1.0f;
                for (u32 k = 0; k < 3; ++k) hf.rgb[o * 3 + k] = color(x, y, k);
            }

    // 0 = pele à vista, 1 = peça do olho, 2 = outra peça por cima (em parte), 3 = coberto por ela, 4 = sem rosto.
    std::vector<u8> kind(area, 0);
    for (i32 y = z.y0; y < z.y1; ++y)
        for (i32 x = z.x0; x < z.x1; ++x) {
            f32 over = 0.0f;
            for (u32 q = kPartFace + 1; q < kPartRoleCount; ++q)
                if (q != kPartEyeWhiteL + e && q != kPartIrisL + e && q != kPartLashL + e) over = std::max(over, alpha_of(layers[q], x, y));
            u8& t = kind[zat(x, y)];
            if (c.alpha[c.at(x, y)] < 0.999f || alpha_of(face, x, y) < 0.999f) t = 4;
            else if (over >= 0.999f) t = 3;
            else if (over > 0.0f) t = 2;
            else if (std::max({alpha_of(wl, x, y), alpha_of(il, x, y), alpha_of(lash, x, y)}) > 0.0f) t = 1;
        }

    // A tinta do cílio (o mais escuro em volta da borda) e a pele logo acima dele.
    std::array<std::vector<f32>, 3> dark, pale;
    std::vector<f32> darkness;
    for (u32 pass = 0; pass < 2; ++pass) {
        const f32 deep = pass ? percentile(darkness, 0.12f) : 0.0f;
        for (i32 y = z.y0; y < z.y1; ++y)
            for (i32 x = z.x0; x < z.x1; ++x) {
                const f32 mid = static_cast<f32>(x) + 0.5f, d = line_at(mid) - static_cast<f32>(y);
                const u8 k = kind[zat(x, y)];
                if (k > 1 || std::fabs(mid - shape.x) > shape.half) continue;
                const u8* q = &c.rgba[c.at(x, y) * 4];
                const f32 l = lum(x, y);
                if (d > -0.05f * tall && d < shape.pen + 0.1f * tall) {
                    if (!pass) darkness.push_back(l);
                    else if (l <= deep) for (u32 t = 0; t < 3; ++t) dark[t].push_back(q[t]);
                }
                if (pass && !k && d > 0.0f && d < shape.pen + 0.7f * tall && l > deep + 40.0f) for (u32 t = 0; t < 3; ++t) pale[t].push_back(q[t]);
            }
        if (darkness.size() < 8) return EyeShape{};
    }
    if (pale[0].size() < 12) return EyeShape{};
    f32 inkC[3], skinC[3], span = 0.0f;
    for (u32 k = 0; k < 3; ++k) { inkC[k] = median(dark[k]); skinC[k] = median(pale[k]); span += (skinC[k] - inkC[k]) * (skinC[k] - inkC[k]); }
    if (span < 50.0f * 50.0f) return EyeShape{};
    /// 0 = a pele de cima, 1 = a tinta.
    const auto inky = [&](i32 x, i32 y) {
        const u8* q = &c.rgba[c.at(x, y) * 4];
        f32 t = 0.0f;
        for (u32 k = 0; k < 3; ++k) t += (skinC[k] - q[k]) * (skinC[k] - inkC[k]);
        return t / span;
    };

    // A borda de baixo do cílio: o caminho mais marcado de escuro (em cima) para claro,
    // contínuo de canto a canto. Por baixo do cabelo e na pupila encostada ele segue reto.
    const i32 xa = std::max(z.x0, static_cast<i32>(shape.x - shape.half)), xb = std::min(z.x1, static_cast<i32>(shape.x + shape.half) + 1);
    const i32 nx = xb - xa;
    if (nx < 5) return EyeShape{};
    std::vector<f32> edge(static_cast<usize>(nx));
    const auto walk = [&](i32 reach) {
        const i32 rows = 2 * reach + 1;
        std::vector<f32> cost(static_cast<usize>(nx) * rows, 0.0f);
        std::vector<i32> from(static_cast<usize>(nx) * rows, 0);
        const auto base = [&](i32 x) { return static_cast<i32>(std::lround(line_at(static_cast<f32>(x) + 0.5f))); };
        for (i32 i = 0; i < nx; ++i) {
            const i32 x = xa + i;
            for (i32 j = 0; j < rows; ++j) {
                const i32 y = base(x) - reach + j;
                f32 g = 0.0f;
                bool seen = y - 3 >= z.y0 && y + 2 < z.y1;
                for (i32 q = -3; q <= 2 && seen; ++q) seen = kind[zat(x, y + q)] < 2;
                if (seen) {
                    const f32 up = (inky(x, y - 1) + inky(x, y - 2) + inky(x, y - 3)) / 3.0f, down = (inky(x, y) + inky(x, y + 1) + inky(x, y + 2)) / 3.0f;
                    g = up > 0.55f ? std::min(up, 1.0f) - clampf(down, 0.0f, 1.0f) : 0.0f;
                }
                const f32 off = static_cast<f32>(j - reach) / static_cast<f32>(reach);
                const f32 own = -g + 0.15f * off * off;
                f32 best = i ? 1e9f : 0.0f;
                i32 arg = j;
                if (i) {
                    const i32 step = base(x) - base(x - 1);
                    for (i32 q = std::max(0, j - 3 + step); q <= std::min(rows - 1, j + 3 + step); ++q) {
                        const f32 v = cost[static_cast<usize>(i - 1) * rows + q] + 0.22f * static_cast<f32>(std::abs(q - j - step));
                        if (v < best) { best = v; arg = q; }
                    }
                    if (best > 1e8f) best = cost[static_cast<usize>(i - 1) * rows + j] + 1.0f;
                }
                cost[static_cast<usize>(i) * rows + j] = best + own;
                from[static_cast<usize>(i) * rows + j] = arg;
            }
        }
        i32 j = 0;
        for (i32 q = 1; q < rows; ++q) if (cost[static_cast<usize>(nx - 1) * rows + q] < cost[static_cast<usize>(nx - 1) * rows + j]) j = q;
        for (i32 i = nx; i-- > 0;) { edge[static_cast<usize>(i)] = static_cast<f32>(base(xa + i) - reach + j); j = from[static_cast<usize>(i) * rows + j]; }
    };
    /// A parábola (a que o fragmento usa) pela borda; `firm` = a pupila encostada não puxa.
    const auto refit = [&](bool firm) {
        f64 k[3] = {shape.top, shape.slope, shape.bend};
        for (u32 round = 0; round < (firm ? 12u : 1u); ++round) {
            f64 A[3][4] = {};
            for (i32 i = 0; i < nx; ++i) {
                const f64 u = (xa + i + 0.5 - shape.x) / shape.half, v[3] = {1.0, u, lid_curve(shape.round, static_cast<f32>(u))};
                const f64 d = (edge[static_cast<usize>(i)] - (k[0] + k[1] * u + k[2] * v[2])) / std::max(0.03 * tall, 0.7), m = firm && round ? 1.0 / (1.0 + d * d) : 1.0;
                for (u32 a = 0; a < 3; ++a) { for (u32 b = 0; b < 3; ++b) A[a][b] += m * v[a] * v[b]; A[a][3] += m * v[a] * edge[static_cast<usize>(i)]; }
            }
            for (u32 a = 0; a < 3; ++a) A[a][a] += 1e-6;
            for (u32 a = 0; a < 3; ++a)
                for (u32 b = 0; b < 3; ++b) if (b != a) { const f64 q = A[b][a] / A[a][a]; for (u32 p = a; p < 4; ++p) A[b][p] -= q * A[a][p]; }
            for (u32 a = 0; a < 3; ++a) k[a] = A[a][3] / A[a][a];
        }
        const f32 top = static_cast<f32>(k[0]);
        if (!std::isfinite(top) || shape.low - top < 2.0f) return;
        shape.top = top;
        shape.slope = clampf(static_cast<f32>(k[1]), -0.8f * shape.half, 0.8f * shape.half);
        shape.bend = clampf(static_cast<f32>(k[2]), -0.35f * (shape.low - top), 1.2f * (shape.low - top));
    };
    walk(std::max(3, static_cast<i32>(0.28f * tall)));
    refit(true);
    walk(std::max(2, static_cast<i32>(0.07f * tall)));
    {
        const std::vector<f32> raw = edge;
        const i32 soft = std::max(1, static_cast<i32>(std::lround(0.05f * shape.half)));
        for (i32 i = 0; i < nx; ++i) {
            f32 s = 0.0f, n = 0.0f;
            for (i32 q = std::max(0, i - soft); q <= std::min(nx - 1, i + soft); ++q) { s += raw[static_cast<usize>(q)]; n += 1.0f; }
            edge[static_cast<usize>(i)] = s / n;
        }
    }
    refit(false);
    {
        f32 gain = 0.0f, n = 0.0f;
        for (i32 i = 0; i < nx; ++i) {
            const i32 x = xa + i, y = static_cast<i32>(std::lround(edge[static_cast<usize>(i)]));
            if (y - 3 < z.y0 || y + 4 >= z.y1 || kind[zat(x, y - 3)] > 1 || kind[zat(x, y + 4)] > 1) continue;
            gain += (inky(x, y - 1) + inky(x, y - 2) - inky(x, y + 2) - inky(x, y + 3)) * 0.5f;
            n += 1.0f;
        }
        if (n < 4.0f || gain < 0.33f * n) return {};
    }
    const auto edge_at = [&](i32 x) { return x >= xa && x < xb ? edge[static_cast<usize>(x - xa)] : line_at(static_cast<f32>(x) + 0.5f); };

    // O cílio: a tinta ligada à borda, até a altura que ele costuma ter.
    std::vector<f32> heights;
    for (i32 x = xa; x < xb; ++x) {
        i32 y = static_cast<i32>(edge_at(x)) - 1, n = 0;
        bool free = true;
        for (i32 miss = 0; y >= z.y0 && miss < 2; --y) {
            const u8 k = kind[zat(x, y)];
            if (k == 2 || k == 3) { free = false; break; }
            if (inky(x, y) > 0.45f) { n = static_cast<i32>(edge_at(x)) - y; miss = 0; } else ++miss;
        }
        if (free && n > 0) heights.push_back(static_cast<f32>(n));
    }
    if (heights.size() < 4) return EyeShape{};
    const f32 thick = median(heights), high = std::min(1.5f * thick + 0.1f * tall + 2.0f, percentile(heights, 0.95f) + 0.1f * tall + 2.0f);
    std::vector<u8> mine(area, 0);   // 1 = cílio, 2 = pele, 3 = olho
    std::vector<usize> front;
    const auto grow = [&](f32 least, f32 most, auto&& inside) {
        while (!front.empty()) {
            const usize i = front.back();
            front.pop_back();
            const i32 x = static_cast<i32>(i % static_cast<usize>(zw)) + z.x0, y = static_cast<i32>(i / static_cast<usize>(zw)) + z.y0;
            for (i32 dy = -1; dy <= 1; ++dy)
                for (i32 dx = -1; dx <= 1; ++dx) {
                    const i32 ax = x + dx, ay = y + dy;
                    if (ax < z.x0 || ay < z.y0 || ax >= z.x1 || ay >= z.y1) continue;
                    const usize q = zat(ax, ay);
                    if (mine[q] || kind[q] > 1 || !inside(ax, ay)) continue;
                    const f32 d = edge_at(ax) - static_cast<f32>(ay);
                    if (d > most || d <= least) continue;
                    mine[q] = 1;
                    front.push_back(q);
                }
        }
    };
    for (i32 x = xa; x < xb; ++x) {
        const i32 y = static_cast<i32>(edge_at(x)) - 2;
        if (y >= z.y0 && y < z.y1 && kind[zat(x, y)] < 2 && inky(x, y) > 0.5f) { mine[zat(x, y)] = 1; front.push_back(zat(x, y)); }
    }
    grow(-0.35f * tall, high, [&](i32 x, i32 y) {
        if (((x >= xa && x < xb) || shape.round) && static_cast<f32>(y) + 0.5f > edge_at(x)) return false;
        return inky(x, y) > 0.42f;
    });
    // A franja de um ou dois pixels em volta da tinta.
    const auto fringe = [&](f32 least) {
        for (u32 round = 0; round < 2; ++round) {
            std::vector<usize> add;
            for (i32 y = z.y0 + 1; y + 1 < z.y1; ++y)
                for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) {
                    const usize i = zat(x, y);
                    if (mine[i] || kind[i] > 1 || (x >= xa && x < xb && static_cast<f32>(y) + 0.5f > edge_at(x))) continue;
                    const usize row = static_cast<usize>(zw);
                    if (mine[i - 1] != 1 && mine[i + 1] != 1 && mine[i - row] != 1 && mine[i + row] != 1) continue;
                    if (inky(x, y) > least) add.push_back(i);
                }
            for (usize i : add) mine[i] = 1;
        }
    };
    // O que passa da altura do cílio e encosta no cabelo é ponta de mecha: fica parada.
    {
        const f32 cut = 1.15f * thick + 0.04f * tall + 1.5f;
        std::vector<u8> tall1(area, 0);
        for (i32 y = z.y0; y < z.y1; ++y)
            for (i32 x = z.x0; x < z.x1; ++x) if (mine[zat(x, y)] == 1 && edge_at(x) - static_cast<f32>(y) > cut) tall1[zat(x, y)] = 1;
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(tall1, static_cast<u32>(zw), Box{0, 0, zw, zh}, true, id, comps);
        std::vector<u8> tied(comps.size(), 0);
        for (i32 y = 2; y + 2 < zh; ++y)
            for (i32 x = 2; x + 2 < zw; ++x) {
                const i32 q = id[static_cast<usize>(y) * zw + x];
                if (!q || tied[static_cast<usize>(q - 1)]) continue;
                for (i32 dy = -2; dy <= 2; ++dy)
                    for (i32 dx = -2; dx <= 2; ++dx) {
                        const u8 l = labels[c.at(x + dx + z.x0, y + dy + z.y0)];
                        if (l == kPartHairFront || l == kPartHairBack || l == kPartSideLocks) tied[static_cast<usize>(q - 1)] = 1;
                    }
            }
        for (usize q = 0; q < comps.size(); ++q) {
            // Mecha da cor do cílio cruzando o meio dele: estreita e bem mais alta.
            const Comp& k = comps[q];
            if (static_cast<f32>(k.x1 - k.x0) < 0.35f * shape.half && static_cast<f32>(k.y1 - k.y0) > 0.45f * thick + 1.0f && std::fabs(k.cx() + static_cast<f32>(z.x0) - shape.x) < 0.75f * shape.half) tied[q] = 1;
        }
        for (usize i = 0; i < area; ++i) if (id[i] && tied[static_cast<usize>(id[i] - 1)]) mine[i] = kind[i] == 1 ? 2 : 4;
    }
    fringe(0.06f);

    // Tinta fina na pele à vista: o que some quando o claro em volta fecha por cima.
    const i32 rad = std::max(2, static_cast<i32>(std::lround(0.07f * shape.half)));
    std::vector<f32> light(area, -1.0f), bright(area, -1.0f), wide(area, -1.0f);
    for (i32 y = z.y0; y < z.y1; ++y)
        for (i32 x = z.x0; x < z.x1; ++x) if (kind[zat(x, y)] == 0 && !mine[zat(x, y)]) light[zat(x, y)] = lum(x, y);
    const auto spread = [&](const std::vector<f32>& a, std::vector<f32>& b, bool most) {
        std::vector<f32> mid(area, -1.0f);
        const auto pick = [most](f32 p, f32 q) { return q < 0.0f ? p : p < 0.0f ? q : most ? std::max(p, q) : std::min(p, q); };
        for (i32 y = 0; y < zh; ++y)
            for (i32 x = 0; x < zw; ++x)
                for (i32 d = std::max(-rad, -x); d <= std::min(rad, zw - 1 - x); ++d) { f32& m = mid[static_cast<usize>(y) * zw + x]; m = pick(m, a[static_cast<usize>(y) * zw + x + d]); }
        for (i32 y = 0; y < zh; ++y)
            for (i32 x = 0; x < zw; ++x)
                for (i32 d = std::max(-rad, -y); d <= std::min(rad, zh - 1 - y); ++d) { f32& m = b[static_cast<usize>(y) * zw + x]; m = pick(m, mid[static_cast<usize>(y + d) * zw + x]); }
    };
    spread(light, bright, true);
    spread(bright, wide, false);
    std::vector<u8> inked(area, 0);
    for (usize i = 0; i < area; ++i) inked[i] = light[i] >= 0.0f && wide[i] - light[i] > 20.0f;

    // A dobra da pálpebra (traço fino logo acima) anda com o cílio. Medida como um arco: inteira,
    // mesmo com a mecha na frente de um trecho dela.
    std::vector<f32> band(area, 0.0f);   // quanto de cada pixel é dela
    f32 foldInk[3] = {0, 0, 0};
    const auto off_line = [&](i32 x, i32 y) {   // cor que não é pele, dobra nem mistura das duas
        const u8* q = &c.rgba[c.at(x, y) * 4];
        f32 t = 0.0f, n = 1e-3f, off = 0.0f;
        for (u32 k = 0; k < 3; ++k) { const f32 d = foldInk[k] - skinC[k]; t += (q[k] - skinC[k]) * d; n += d * d; }
        t = saturate(t / n);
        for (u32 k = 0; k < 3; ++k) off = std::max(off, std::fabs(q[k] - skinC[k] - t * (foldInk[k] - skinC[k])));
        return off;
    };
    {
        const auto gap = [&](i32 x, i32 y) { const u8* q = &c.rgba[c.at(x, y) * 4]; return std::max({std::fabs(q[0] - skinC[0]), std::fabs(q[1] - skinC[1]), std::fabs(q[2] - skinC[2])}); };
        struct Cut { i32 x; f32 y0, y1; };
        std::vector<Cut> cuts;
        const i32 left = std::max(z.x0 + 1, static_cast<i32>(shape.x - 1.25f * shape.half)), right = std::min(z.x1 - 1, static_cast<i32>(shape.x + 1.25f * shape.half));
        const f32 most = 0.16f * tall + 2.0f;
        for (i32 x = left; x < right; ++x) {
            const i32 low = static_cast<i32>(edge_at(x) - 1.1f * thick) - 1;
            for (i32 y = std::min(low, z.y1 - 2); y > z.y0 + 1 && static_cast<f32>(low - y) < 0.55f * tall; --y) {
                if (kind[zat(x, y)] != 0 || gap(x, y) <= 22.0f) continue;
                const i32 b = y;
                while (y > z.y0 + 1 && kind[zat(x, y)] == 0 && gap(x, y) > 22.0f) --y;
                // Pele limpa em cima e embaixo, e mais clara que o cílio.
                if (b - y < 2 || static_cast<f32>(b - y) > most || kind[zat(x, y)] != 0 || kind[zat(x, b + 1)] != 0 || gap(x, b + 1) > 22.0f || mine[zat(x, b + 1)]) continue;
                if (inky(x, (b + y + 1) / 2) > 0.75f) continue;
                cuts.push_back({x, static_cast<f32>(y + 1), static_cast<f32>(b + 1)});
                break;
            }
        }
        // O arco: começa pela altura mais comum e fica só com o que o segue.
        f64 p[3] = {0, 0, 0};
        const auto arc = [&](f32 x) { const f64 u = (x - shape.x) / shape.half; return static_cast<f32>(p[0] + u * (p[1] + u * p[2])); };
        if (cuts.size() >= 8) {
            std::vector<f32> up;
            for (const Cut& q : cuts) up.push_back(edge_at(q.x) - 0.5f * (q.y0 + q.y1));
            const f32 usual = median(up);
            std::erase_if(cuts, [&](const Cut& q) { return std::fabs(edge_at(q.x) - 0.5f * (q.y0 + q.y1) - usual) > 0.16f * tall + 2.0f; });
            for (u32 round = 0; round < 4 && cuts.size() >= 8; ++round) {
                f64 A[3][4] = {};
                for (const Cut& q : cuts) {
                    const f64 u = (q.x + 0.5 - shape.x) / shape.half, v[3] = {1.0, u, u * u}, m = 0.5 * (q.y0 + q.y1), d = round ? (m - arc(static_cast<f32>(q.x) + 0.5f)) / 1.0 : 0.0, g = 1.0 / (1.0 + d * d);
                    for (u32 a = 0; a < 3; ++a) { for (u32 b = 0; b < 3; ++b) A[a][b] += g * v[a] * v[b]; A[a][3] += g * v[a] * m; }
                }
                for (u32 a = 0; a < 3; ++a) A[a][a] += 1e-6;
                for (u32 a = 0; a < 3; ++a) for (u32 b = 0; b < 3; ++b) if (b != a) { const f64 q = A[b][a] / A[a][a]; for (u32 k = a; k < 4; ++k) A[b][k] -= q * A[a][k]; }
                for (u32 a = 0; a < 3; ++a) p[a] = A[a][3] / A[a][a];
                if (round > 1) std::erase_if(cuts, [&](const Cut& q) { return std::fabs(0.5f * (q.y0 + q.y1) - arc(static_cast<f32>(q.x) + 0.5f)) > (round > 2 ? 1.6f : 3.0f); });
            }
        }
        if (static_cast<f32>(cuts.size()) >= std::max(8.0f, 0.3f * shape.half)) {
            std::vector<f32> col[3], fat;
            for (const Cut& q : cuts) { const usize i = c.at(q.x, static_cast<i32>(0.5f * (q.y0 + q.y1))) * 4; for (u32 k = 0; k < 3; ++k) col[k].push_back(c.rgba[i + k]); fat.push_back(q.y1 - q.y0); }
            for (u32 k = 0; k < 3; ++k) foldInk[k] = median(col[k]);
            const f32 wide = median(fat);
            std::erase_if(cuts, [&](const Cut& q) { return q.y1 - q.y0 > 1.7f * wide + 1.0f; });
            // O pedaço dela do outro lado da mecha, às vezes com o nome do cabelo.
            {
                std::vector<u8> has(static_cast<usize>(zw), 0);
                for (const Cut& q : cuts) has[static_cast<usize>(q.x - z.x0)] = 1;
                const auto ink = [&](i32 x, i32 y) { return y > z.y0 && y + 1 < z.y1 && gap(x, y) > 22.0f && off_line(x, y) <= 20.0f; };
                std::vector<Cut> more;
                for (i32 x = left; x < right; ++x) {
                    if (has[static_cast<usize>(x - z.x0)]) continue;
                    i32 y = static_cast<i32>(arc(static_cast<f32>(x) + 0.5f));
                    for (const i32 d : {0, 1, -1}) if (ink(x, y + d)) { y += d; break; }
                    if (!ink(x, y)) continue;
                    i32 b = y;
                    while (ink(x, y - 1)) --y;
                    while (ink(x, b + 1)) ++b;
                    if (y <= z.y0 + 1 || b + 2 >= z.y1 || gap(x, y - 1) > 22.0f || gap(x, b + 1) > 22.0f || static_cast<f32>(b + 1 - y) > 1.7f * wide + 1.0f) continue;
                    if (std::fabs(0.5f * static_cast<f32>(y + b + 1) - arc(static_cast<f32>(x) + 0.5f)) < 2.0f) more.push_back({x, static_cast<f32>(y), static_cast<f32>(b + 1)});
                }
                cuts.insert(cuts.end(), more.begin(), more.end());
                std::sort(cuts.begin(), cuts.end(), [](const Cut& a, const Cut& b) { return a.x < b.x; });
            }
            // As bordas por coluna; no vão da mecha, de um lado ao outro.
            std::vector<f32> top(static_cast<usize>(zw), 1.0f), bot(static_cast<usize>(zw), 0.0f);
            const auto set = [&](i32 x, f32 a, f32 b) { if (x >= z.x0 && x < z.x1) { top[static_cast<usize>(x - z.x0)] = a; bot[static_cast<usize>(x - z.x0)] = b; } };
            const auto behind = [&](i32 x) { const i32 y = static_cast<i32>(arc(static_cast<f32>(x) + 0.5f)); return x > z.x0 && x + 1 < z.x1 && y >= z.y0 && y < z.y1 && (kind[zat(x, y)] >= 2 || off_line(x, y) > 20.0f); };
            for (usize q = 0; q < cuts.size(); ++q) {
                set(cuts[q].x, cuts[q].y0 + 0.5f, cuts[q].y1 - 0.5f);
                if (!q || cuts[q].x - cuts[q - 1].x < 2) continue;
                const Cut &a = cuts[q > 2 && cuts[q - 1].x - cuts[q - 2].x == 1 ? q - 2 : q - 1], &b = cuts[q + 1 < cuts.size() && cuts[q + 1].x - cuts[q].x == 1 ? q + 1 : q];
                for (i32 x = cuts[q - 1].x + 1; x < cuts[q].x; ++x) {
                    const f32 t = static_cast<f32>(x - a.x) / static_cast<f32>(b.x - a.x), m = arc(static_cast<f32>(x) + 0.5f);
                    const f32 ma = arc(static_cast<f32>(a.x) + 0.5f), mb = arc(static_cast<f32>(b.x) + 0.5f);
                    set(x, m + (a.y0 + 0.5f - ma) * (1.0f - t) + (b.y0 + 0.5f - mb) * t, m + (a.y1 - 0.5f - ma) * (1.0f - t) + (b.y1 - 0.5f - mb) * t);
                }
            }
            // As pontas: a tinta que ainda segue o arco, ou afinando por baixo da mecha.
            const i32 tail = static_cast<i32>(0.4f * shape.half);
            for (const i32 dir : {-1, 1}) {
                const Cut& last = dir < 0 ? cuts.front() : cuts.back();
                const f32 ml = arc(static_cast<f32>(last.x) + 0.5f), half = 0.5f * (last.y1 - last.y0) - 0.5f, mid = 0.5f * (last.y0 + last.y1) - ml;
                i32 hid = 0;
                for (i32 d = 1; d < 2 * tail; ++d) {
                    const i32 x = last.x + dir * d;
                    const f32 m = arc(static_cast<f32>(x) + 0.5f) + mid;
                    const i32 y = static_cast<i32>(m);
                    if (x <= z.x0 || x + 1 >= z.x1 || y <= z.y0 || y + 1 >= z.y1) break;
                    if (behind(x)) ++hid;
                    else if (hid > 1 || gap(x, y) < 8.0f) break;
                    if (hid >= tail) break;
                    const f32 s = static_cast<f32>(hid) / static_cast<f32>(tail), v = std::max(half, 0.5f) * std::sqrt(std::max(0.0f, 1.0f - s * s));
                    set(x, m - v, m + v);
                }
            }
            for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) {
                const f32 a = top[static_cast<usize>(x - z.x0)], b = bot[static_cast<usize>(x - z.x0)];
                if (b <= a) continue;
                for (i32 y = std::max(z.y0 + 1, static_cast<i32>(a) - 2); y < std::min(z.y1 - 1, static_cast<i32>(b) + 3); ++y) {
                    const usize i = zat(x, y);
                    band[i] = saturate(std::min(static_cast<f32>(y + 1), b) - std::max(static_cast<f32>(y), a));
                    if (gap(x, y) < 3.0f || off_line(x, y) > 20.0f) continue;
                    if (kind[i] != 0) {
                        // Da cor dela, mas na peça da mecha: é dela.
                        Layer& hf = layers[kPartHairFront];
                        bool other = labels[c.at(x, y)] == kPartGlasses || kind[i] == 1 || kind[i] == 4 || alpha_of(hf, x, y) <= 0.0f || gap(x, y) < 10.0f;
                        for (u32 q = kPartFace + 1; q < kPartRoleCount && !other; ++q) other = q != kPartHairFront && q != kPartLashL + e && alpha_of(layers[q], x, y) > 0.0f;
                        if (other) continue;
                        hf.a[hf.at(x, y)] = 0.0f;
                        kind[i] = 0;
                    }
                    band[i] = std::max(band[i], 0.01f);
                    mine[i] = 1;
                }
            }
            shape.fold = true;
        }
    }
    if (!shape.fold) {
        std::vector<f32> folds;
        std::vector<usize> crease;
        u32 cols = 0;
        for (i32 x = xa; x < xb; ++x) {
            i32 t = static_cast<i32>(edge_at(x)) - 1;
            while (t >= z.y0 && mine[zat(x, t)] == 1) --t;
            if (t < z.y0 || kind[zat(x, t)] != 0) continue;
            ++cols;
            i32 a = t;
            while (a >= z.y0 && kind[zat(x, a)] == 0 && !inked[zat(x, a)]) --a;
            i32 b = a;
            while (b >= z.y0 && kind[zat(x, b)] == 0 && inked[zat(x, b)]) --b;
            if (b < a && b >= z.y0 && static_cast<f32>(t - a) < 0.35f * tall && static_cast<f32>(a - b) < 0.2f * tall + 2.0f) {
                folds.push_back(edge_at(x) - static_cast<f32>(b));
                crease.push_back(zat(x, a));
            }
        }
        if (folds.size() * 2 > cols && folds.size() >= 5) {
            // Só perto da altura dela: a ponta da mecha que encosta na dobra não vai junto.
            const f32 usual = median(folds), slack = 0.1f * tall + 2.0f;
            for (usize i : crease) {
                const i32 x = static_cast<i32>(i % static_cast<usize>(zw)) + z.x0, y = static_cast<i32>(i / static_cast<usize>(zw)) + z.y0;
                if (!mine[i] && std::fabs(edge_at(x) - static_cast<f32>(y) - usual) < slack) { mine[i] = 1; front.push_back(i); }
            }
            std::vector<f32> thin;
            const auto run = [&](usize i) {
                i32 n = 1;
                for (usize q = i; q >= static_cast<usize>(zw) && inked[q - static_cast<usize>(zw)]; q -= static_cast<usize>(zw)) ++n;
                for (usize q = i; q + static_cast<usize>(zw) < area && inked[q + static_cast<usize>(zw)]; q += static_cast<usize>(zw)) ++n;
                return static_cast<f32>(n);
            };
            for (usize i : crease) thin.push_back(run(i));
            const f32 fat = 2.0f * median(thin) + 1.5f;
            for (usize i : front) if (run(i) > fat) mine[i] = 0;
            std::erase_if(front, [&](usize i) { return !mine[i]; });
            grow(std::max(thick, usual - 1.5f * slack), usual + slack, [&](i32 x, i32 y) { return inked[zat(x, y)] && run(zat(x, y)) <= fat; });
            fringe(0.04f);
            shape.fold = true;
        }
    }

    // O olho: as peças dele abaixo da borda, mais o resto do traço de baixo na pele.
    for (i32 y = z.y0; y < z.y1; ++y)
        for (i32 x = z.x0; x < z.x1; ++x) {
            const usize i = zat(x, y);
            if (mine[i] || kind[i] != 1) continue;
            mine[i] = static_cast<f32>(y) + 0.5f > edge_at(x) || (x < xa || x >= xb) ? 3 : 2;
        }
    for (u32 round = 0; round < (shape.round ? 2u + static_cast<u32>(thick) : 2u); ++round) {
        std::vector<usize> add;
        for (i32 y = z.y0 + 1; y + 1 < z.y1; ++y)
            for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) {
                const usize i = zat(x, y), row = static_cast<usize>(zw);
                const f32 away = std::fabs(static_cast<f32>(x) + 0.5f - shape.x) / shape.half;
                // Redondo: no canto o contorno passa por fora da borda medida.
                const bool rim = shape.round && away > 0.9f && away < 1.25f && static_cast<f32>(y) > shape.top && inky(x, y) > 0.2f;
                if (mine[i] || kind[i] != 0 || (!rim && (!inked[i] || static_cast<f32>(y) < edge_at(x)))) continue;
                if (mine[i - 1] == 3 || mine[i + 1] == 3 || mine[i - row] == 3 || mine[i + row] == 3) add.push_back(i);
            }
        for (usize i : add) mine[i] = 3;
    }

    // A pele limpa, à vista e longe da tinta e das peças: a pálpebra (fechada, até o meio
    // do cílio) continua a pele de cima; dali para baixo, a de baixo do olho.
    std::vector<f32> skin(area * 3, 0.0f);
    std::vector<u8> known(area, 0), region(area, 0), under;
    usize seeds = 0;
    for (i32 y = 0; y < zh; ++y)
        for (i32 x = 0; x < zw; ++x) {
            const usize i = static_cast<usize>(y) * zw + x;
            for (u32 k = 0; k < 3; ++k) skin[i * 3 + k] = color(x + z.x0, y + z.y0, k);
            bool clean = kind[i] == 0 && !mine[i];
            const i32 away = shape.round ? 4 : 2;
            for (i32 dy = -away; dy <= away && clean; ++dy)
                for (i32 dx = -away; dx <= away && clean; ++dx)
                    if (x + dx >= 0 && y + dy >= 0 && x + dx < zw && y + dy < zh) {
                        const usize q = static_cast<usize>(y + dy) * zw + x + dx;
                        clean = !inked[q] && !mine[q] && kind[q] != 1 && kind[q] != 2 && kind[q] != 3;
                    }
            known[i] = clean;
            region[i] = !clean;
            seeds += clean;
        }
    if (seeds < 16) return EyeShape{};
    {
        const LidPose shut = lid_pose(shape, r, e, 0.0f, 0.0f, 0.0f);
        std::vector<f32> lid(static_cast<usize>(zw) * 3, 0.0f), got(static_cast<usize>(zw), 0.0f);
        std::array<std::vector<f32>, 3> all;
        for (i32 x = 0; x < zw; ++x) {
            const i32 start = static_cast<i32>(edge_at(x + z.x0)) - 1 - z.y0;
            u32 n = 0;
            for (i32 y = std::min(start, zh - 1); y >= 0 && static_cast<f32>(start - y) < high + 0.6f * tall && n < 3; --y) {
                const usize i = static_cast<usize>(y) * zw + x;
                if (!known[i]) continue;
                for (u32 k = 0; k < 3; ++k) lid[static_cast<usize>(x) * 3 + k] += skin[i * 3 + k];
                ++n;
            }
            got[static_cast<usize>(x)] = static_cast<f32>(n);
            if (n) for (u32 k = 0; k < 3; ++k) all[k].push_back(lid[static_cast<usize>(x) * 3 + k] / static_cast<f32>(n));
        }
        if (all[0].size() < 3) return EyeShape{};
        // Coluna que caiu numa mecha ou numa sombra dura não pinta a pálpebra.
        const f32 mid[3] = {median(all[0]), median(all[1]), median(all[2])};
        for (i32 x = 0; x < zw; ++x) {
            const f32 n = got[static_cast<usize>(x)];
            if (n <= 0.0f) continue;
            i32 d = 0;
            for (u32 k = 0; k < 3; ++k) d = std::max(d, std::abs(static_cast<i32>(linear_to_srgb8(lid[static_cast<usize>(x) * 3 + k] / n)) - static_cast<i32>(linear_to_srgb8(mid[k]))));
            if (d > 36) got[static_cast<usize>(x)] = 0.0f;
        }
        const f32 blur = std::max(2.0f, 0.22f * shape.half);
        std::vector<f32> lidOf(static_cast<usize>(zw) * 3, 0.0f);
        for (i32 x = 0; x < zw; ++x) {
            f32 sum = 0.0f;
            for (i32 q = 0; q < zw; ++q) {
                if (got[static_cast<usize>(q)] <= 0.0f) continue;
                const f32 d = static_cast<f32>(q - x) / blur, m = 1.0f / (1.0f + d * d * d * d);
                sum += m * got[static_cast<usize>(q)];
                for (u32 k = 0; k < 3; ++k) lidOf[static_cast<usize>(x) * 3 + k] += m * lid[static_cast<usize>(q) * 3 + k];
            }
            for (u32 k = 0; k < 3; ++k) lidOf[static_cast<usize>(x) * 3 + k] = sum > 0.0f ? lidOf[static_cast<usize>(x) * 3 + k] / sum : mid[k];
        }
        under = known;
        usize left = 0;
        for (i32 y = 0; y < zh; ++y)
            for (i32 x = 0; x < zw; ++x) {
                u8& q = under[static_cast<usize>(y) * zw + x];
                if (static_cast<f32>(y + z.y0) < edge_at(x + z.x0)) q = 0;
                left += q;
            }
        if (left < 8) under = known;
        membrane_fill(skin, under, region, static_cast<u32>(zw), static_cast<u32>(zh));
        for (i32 y = 0; y < zh; ++y)
            for (i32 x = 0; x < zw; ++x) {
                const usize i = static_cast<usize>(y) * zw + x;
                if (!region[i]) continue;
                const f32 m = 1.0f - sstep(-1.5f, 1.5f, static_cast<f32>(y + z.y0) + 0.5f - lid_edge(shape, shut, static_cast<f32>(x + z.x0) + 0.5f) + 0.5f * thick);
                for (u32 k = 0; k < 3; ++k) skin[i * 3 + k] += m * (lidOf[static_cast<usize>(x) * 3 + k] - skin[i * 3 + k]);
            }
    }

    // O halo do traço (pixels que não são da pele limpa, rente à peça) vai com ela.
    for (u32 round = 0; round < 2; ++round) {
        std::vector<std::pair<usize, u8>> add;
        for (i32 y = z.y0 + 1; y + 1 < z.y1; ++y)
            for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) {
                const usize i = zat(x, y), row = static_cast<usize>(zw);
                if ((mine[i] && mine[i] != 2) || (!mine[i] && kind[i] != 0)) continue;
                u8 to = 0;
                for (const usize q : {i - 1, i + 1, i - row, i + row, i - row - 1, i - row + 1, i + row - 1, i + row + 1}) if (mine[q] == 1 || (mine[q] == 3 && !to)) to = mine[q];
                if (!to) continue;
                i32 d = 0;
                for (u32 k = 0; k < 3; ++k) d = std::max(d, std::abs(static_cast<i32>(c.rgba[c.at(x, y) * 4 + k]) - static_cast<i32>(linear_to_srgb8(skin[i * 3 + k]))));
                if (d > 3) add.push_back({i, to});
            }
        for (const auto& [i, to] : add) mine[i] = to;
    }
    // Ponto solto ao lado da mecha: nem dela nem da pele. Vai com o cílio ou com o olho.
    for (i32 y = std::max(z.y0, static_cast<i32>(shape.top - 2.0f * thick)); y < std::min(z.y1, static_cast<i32>(shape.low + 0.6f * tall)); ++y)
        for (i32 x = xa; x < xb; ++x) {
            const usize i = zat(x, y);
            if (mine[i] || (kind[i] != 0 && kind[i] != 2)) continue;
            i32 d = 0;
            for (u32 k = 0; k < 3; ++k) d = std::max(d, std::abs(static_cast<i32>(c.rgba[c.at(x, y) * 4 + k]) - static_cast<i32>(linear_to_srgb8(skin[i * 3 + k]))));
            if (d < 7) continue;
            bool by = false;
            for (i32 dy = -3; dy <= 3 && !by; ++dy)
                for (i32 dx = -3; dx <= 3 && !by; ++dx) by = x + dx >= z.x0 && y + dy >= z.y0 && x + dx < z.x1 && y + dy < z.y1 && held[c.at(x + dx, y + dy)];
            if (!by) continue;
            if (kind[i] == 0) { mine[i] = static_cast<f32>(y) + 0.5f > edge_at(x) ? 3 : 1; continue; }
            // A borda macia da própria mecha: inteira nela, e a pele limpa por baixo.
            Layer& hf = layers[kPartHairFront];
            if (static_cast<f32>(y) < shape.low - 0.12f * tall) continue;   // por cima do olho a borda já está certa
            bool other = !hf.has(x, y) || hf.a[hf.at(x, y)] <= 0.0f;
            for (u32 q = kPartHairFront + 1; q < kPartRoleCount && !other; ++q) other = alpha_of(layers[q], x, y) > 0.0f;
            if (other) continue;
            hf.a[hf.at(x, y)] = 1.0f;
            for (u32 k = 0; k < 3; ++k) { hf.rgb[hf.at(x, y) * 3 + k] = color(x, y, k); face.rgb[face.at(x, y) * 3 + k] = skin[i * 3 + k]; }
        }

    shape.pen = thick + 1.0f;
    // As pontas de fora: o que sai da faixa do cílio. De cada uma, a raiz, a ponta e a largura.
    if (!shape.round) {
        const f32 out_ = e ? 1.0f : -1.0f, px = shape.x + out_ * shape.half;
        const f32 step = 0.04f * shape.half, fall = (line_at(px) - line_at(px - out_ * step)) / step;   // descida da borda até o canto
        const f32 len = std::sqrt(1.0f + fall * fall);
        std::vector<u8> off(area, 0);
        for (i32 y = z.y0; y < z.y1; ++y)
            for (i32 x = z.x0; x < z.x1; ++x) {
                const f32 mx = static_cast<f32>(x) + 0.5f, my = static_cast<f32>(y) + 0.5f, us = out_ * (mx - shape.x) / shape.half;
                if (mine[zat(x, y)] != 1 || band[zat(x, y)] > 0.0f || us < 0.5f || inky(x, y) < 0.5f) continue;
                const f32 h = us < 1.0f ? (line_at(mx) - my) / std::sqrt(1.0f + std::pow(line_at(mx + 0.5f) - line_at(mx - 0.5f), 2.0f))
                                        : (line_at(px) + fall * (out_ * (mx - px)) - my) / len;
                off[zat(x, y)] = h > (1.12f - 0.5f * sstep(0.6f, 0.9f, us)) * shape.pen;
            }
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(off, static_cast<u32>(zw), Box{0, 0, zw, zh}, true, id, comps);
        struct Tip { f32 size; Vec2 root, to; f32 wide; };
        std::vector<Tip> tips;
        for (usize q = 0; q < comps.size(); ++q) {
            const Comp& k = comps[q];
            if (static_cast<f32>(k.n) < 0.08f * shape.pen * shape.pen || k.n < 6) continue;
            // A ponta é o pixel mais longe da faixa; a raiz, o meio dos mais perto dela.
            f32 best = -1e9f, least = 1e9f, n = 0.0f;
            Vec2 to{}, root{};
            const auto each = [&](auto&& f) {
                for (i32 y = k.y0; y < k.y1; ++y) for (i32 x = k.x0; x < k.x1; ++x)
                    if (id[static_cast<usize>(y) * zw + x] == static_cast<i32>(q + 1)) f(Vec2{static_cast<f32>(x + z.x0) + 0.5f, static_cast<f32>(y + z.y0) + 0.5f});
            };
            const auto near1 = [&](Vec2 p) { const f32 bx = std::min(out_ * (p.x - shape.x), shape.half) * out_ + shape.x; return std::hypot(p.x - bx, p.y - line_at(bx)); };
            each([&](Vec2 p) { const f32 d = near1(p) + 0.5f * out_ * (p.x - px); if (d > best) { best = d; to = p; } least = std::min(least, near1(p)); });
            each([&](Vec2 p) { if (near1(p) < least + 2.0f) { root = root + p; n += 1.0f; } });
            root = root * (1.0f / std::max(n, 1.0f));
            const Vec2 way = to - root;
            const f32 size = way.length();
            if (size < 0.35f * shape.pen || size < 0.1f * shape.half) continue;
            const f32 wide = std::min(1.6f * static_cast<f32>(k.n) / size, 0.55f * shape.pen);
            // A raiz continua para dentro da faixa.
            const Vec2 in = root - way * (0.6f * shape.pen / size);
            tips.push_back({size, in, to - in, wide});
        }
        std::sort(tips.begin(), tips.end(), [](const Tip& a, const Tip& b) { return a.size > b.size; });
        if (tips.size() > 2) tips.resize(2);
        // A de baixo nasce no canto.
        std::sort(tips.begin(), tips.end(), [](const Tip& a, const Tip& b) { return a.root.y > b.root.y; });
        for (usize k = 0; k < tips.size(); ++k) {
            shape.tip[k] = Vec2{clampf((tips[k].root.x - shape.x) / shape.half, -1.2f, 1.2f), tips[k].wide / shape.half};
            shape.tipTo[k] = tips[k].to * (1.0f / shape.half);
        }
    }
    // Restinhos do traço de baixo cortados pela mecha vão com o olho.
    {
        std::vector<u8> rest(area, 0);
        for (i32 y = z.y0; y < z.y1; ++y)
            for (i32 x = z.x0; x < z.x1; ++x) {
                const usize i = zat(x, y);
                rest[i] = !mine[i] && kind[i] == 0 && inked[i] && static_cast<f32>(y) > edge_at(x) && static_cast<f32>(y) < shape.low + 0.35f * tall && x >= xa && x < xb;
                if (!rest[i]) continue;
                bool cut = false;
                for (i32 dy = -4; dy <= 4 && !cut; ++dy)
                    for (i32 dx = -4; dx <= 4 && !cut; ++dx) cut = x + dx >= z.x0 && y + dy >= z.y0 && x + dx < z.x1 && y + dy < z.y1 && held[c.at(x + dx, y + dy)];
                rest[i] = cut;
            }
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(rest, static_cast<u32>(zw), Box{0, 0, zw, zh}, true, id, comps);
        for (usize i = 0; i < area; ++i) if (id[i] && static_cast<f32>(comps[static_cast<usize>(id[i] - 1)].n) < 0.02f * shape.half * shape.half) mine[i] = 3;
    }
    // Cada pixel com o dono dele, e o rosto limpo por baixo.
    const auto cover = [&](Layer& l, u8 role) {
        Box need = l.box.empty() ? Box{1 << 30, 1 << 30, -1, -1} : l.box;
        for (i32 y = z.y0; y < z.y1; ++y)
            for (i32 x = z.x0; x < z.x1; ++x)
                if (mine[zat(x, y)] == role || (role == 1 && band[zat(x, y)] > 0.0f)) need = Box{std::min(need.x0, x), std::min(need.y0, y), std::max(need.x1, x + 1), std::max(need.y1, y + 1)};
        if (need.empty() || (!l.box.empty() && need.x0 == l.box.x0 && need.y0 == l.box.y0 && need.x1 == l.box.x1 && need.y1 == l.box.y1)) return;
        Layer big;
        big.box = need;
        const usize n = static_cast<usize>(need.x1 - need.x0) * static_cast<usize>(need.y1 - need.y0);
        big.rgb.assign(n * 3, 0.0f);
        big.a.assign(n, 0.0f);
        for (i32 y = l.box.y0; y < l.box.y1; ++y)
            for (i32 x = l.box.x0; x < l.box.x1; ++x) {
                big.a[big.at(x, y)] = l.a[l.at(x, y)];
                for (u32 k = 0; k < 3; ++k) big.rgb[big.at(x, y) * 3 + k] = l.rgb[l.at(x, y) * 3 + k];
            }
        l = std::move(big);
    };
    cover(lash, 1);
    cover(wl.box.empty() ? il : wl, 3);
    const auto solid = [&](Layer& l, i32 x, i32 y) {
        l.a[l.at(x, y)] = 1.0f;
        for (u32 k = 0; k < 3; ++k) l.rgb[l.at(x, y) * 3 + k] = color(x, y, k);
    };
    // A borda do cílio é suave: quanto de tinta há no pixel, sobre `back`. A conta devolve
    // a cor da imagem; quando não devolve, fica opaco.
    const auto soften = [&](i32 x, i32 y, const f32* back) {
        solid(lash, x, y);
        f32* own = &lash.rgb[lash.at(x, y) * 3];
        const auto gap = [&](const f32* q) { f32 d = 0.0f; for (u32 k = 0; k < 3; ++k) d += (q[k] - back[k]) * (q[k] - back[k]); return std::sqrt(d); };
        const f32 here = gap(own);
        f32 far = 0.0f;
        for (i32 dy = -2; dy <= 2; ++dy)
            for (i32 dx = -2; dx <= 2; ++dx) {
                const i32 ax = x + dx, ay = y + dy;
                if (ax < z.x0 || ay < z.y0 || ax >= z.x1 || ay >= z.y1 || mine[zat(ax, ay)] != 1) continue;
                const f32 q[3] = {color(ax, ay, 0), color(ax, ay, 1), color(ax, ay, 2)};
                far = std::max(far, gap(q));
            }
        if (far < 1e-3f || here >= 0.9f * far) return;
        const f32 a = std::max(here / far, 0.02f);
        f32 ink[3];
        for (u32 k = 0; k < 3; ++k) {
            ink[k] = (own[k] - (1.0f - a) * back[k]) / a;
            if (ink[k] < -0.002f || ink[k] > 1.002f) return;
        }
        for (u32 k = 0; k < 3; ++k) own[k] = saturate(ink[k]);
        lash.a[lash.at(x, y)] = a;
    };
    for (i32 y = z.y0; y < z.y1; ++y)
        for (i32 x = z.x0; x < z.x1; ++x) {
            const usize i = zat(x, y);
            // Todo coberto pela mecha: ali o cílio tinha a cor dela. Ele é refeito depois.
            if (kind[i] == 3 && lash.has(x, y)) lash.a[lash.at(x, y)] = 0.0f;
            if (!mine[i] || mine[i] == 4) continue;
            const usize fo = face.at(x, y);
            const bool iris = alpha_of(il, x, y) > 0.5f || (wl.box.empty() && il.has(x, y));
            if (mine[i] != 3) for (Layer* l : {&wl, &il}) if (l->has(x, y)) l->a[l->at(x, y)] = 0.0f;
            if (mine[i] != 1 && lash.has(x, y)) lash.a[lash.at(x, y)] = 0.0f;
            if (mine[i] == 2) {
                for (u32 k = 0; k < 3; ++k) face.rgb[fo * 3 + k] = color(x, y, k);
                labels[c.at(x, y)] = kPartFace;
                continue;
            }
            for (u32 k = 0; k < 3; ++k) face.rgb[fo * 3 + k] = skin[i * 3 + k];
            if (mine[i] == 1) { soften(x, y, &face.rgb[fo * 3]); labels[c.at(x, y)] = static_cast<u8>(kPartLashL + e); continue; }
            if (iris) solid(il, x, y);
            else {
                if (il.has(x, y)) il.a[il.at(x, y)] = 0.0f;
                solid(wl, x, y);
            }
            if (labels[c.at(x, y)] == kPartLashL + e || labels[c.at(x, y)] == kPartFace) labels[c.at(x, y)] = static_cast<u8>(kPartEyeWhiteL + e);
        }
    // A emenda do cílio com o olho, de dois pixels: a mesma cor nos dois, e o cílio some
    // aos poucos. Parado não muda nada; andando, a borda de baixo dele é lisa.
    for (i32 x = xa; x < xb; ++x)
        for (i32 y = static_cast<i32>(edge_at(x)) - 2; y <= static_cast<i32>(edge_at(x)) + 2; ++y) {
            if (x < z.x0 || y < z.y0 + 1 || y + 1 >= z.y1) continue;
            const usize i = zat(x, y);
            if (kind[i] > 1 || (mine[i] != 1 && mine[i] != 3)) continue;
            const f32 m = 1.0f - sstep(-1.2f, 1.2f, static_cast<f32>(y) + 0.5f - edge_at(x));
            if (m <= 0.0f || m >= 1.0f) continue;
            Layer* eye = nullptr;
            for (i32 q = y; q <= y + 3 && q < z.y1 && !eye; ++q) eye = alpha_of(il, x, q) > 0.5f ? &il : alpha_of(wl, x, q) > 0.5f ? &wl : nullptr;
            if (!eye || !eye->has(x, y) || !lash.has(x, y)) continue;
            solid(*eye, x, y);
            solid(lash, x, y);
            lash.a[lash.at(x, y)] = m;
        }
    // Por baixo da mecha o cílio segue a curva da pálpebra: a mesma altura, dos dois lados.
    {
        const std::vector<f32> a0(lash.a), c0(lash.rgb);
        const i32 reach = static_cast<i32>(1.3f * shape.half);
        const auto row = [&](i32 x, i32 d) { return static_cast<i32>(std::lround(edge_at(x))) - d; };
        const auto hid = [&](i32 x, i32 y) { return y < z.y0 || y >= z.y1 || kind[zat(x, y)] == 3; };
        for (i32 x = xa; x < xb; ++x)
            for (i32 d = -3; d <= static_cast<i32>(high) + 1; ++d) {
                const i32 y = row(x, d);
                if (y < z.y0 || y >= z.y1 || !lash.has(x, y) || !hid(x, y)) continue;
                i32 at[2] = {-1, -1};
                for (u32 k = 0; k < 2; ++k)
                    for (i32 q = 1, free = 0; q <= reach && at[k] < 0; ++q) {
                        const i32 ax = x + (k ? q : -q);
                        if (ax < xa || ax >= xb) break;
                        free = hid(ax, row(ax, d)) ? 0 : free + 1;
                        if (free == 3) at[k] = ax;   // dois pixels longe da borda da mecha
                    }
                f32 sum[4] = {}, total = 0.0f;
                for (u32 k = 0; k < 2; ++k) {
                    if (at[k] < 0) continue;
                    const i32 ay = row(at[k], d);
                    const f32 m = 1.0f / static_cast<f32>(std::abs(at[k] - x));
                    total += m;
                    if (!lash.has(at[k], ay)) continue;
                    const usize o = lash.at(at[k], ay);
                    sum[3] += m * a0[o];
                    for (u32 q = 0; q < 3; ++q) sum[q] += m * a0[o] * c0[o * 3 + q];
                }
                if (total <= 0.0f || sum[3] < 0.02f * total) continue;
                const usize o = lash.at(x, y);
                lash.a[o] = std::min(sum[3] / total, 1.0f);
                for (u32 q = 0; q < 3; ++q) lash.rgb[o * 3 + q] = sum[q] / sum[3];
            }
    }
    // A borda da mecha por cima do cílio, da mesma tinta: meio transparente, a soma não muda.
    if (Layer& hf = layers[kPartHairFront]; !hf.box.empty())
        for (i32 y = z.y0; y < z.y1; ++y)
            for (i32 x = z.x0; x < z.x1; ++x) {
                const u8 f = held[c.at(x, y)];
                if (!f || f == 255 || !hf.has(x, y) || hf.a[hf.at(x, y)] < 0.999f || !lash.has(x, y)) continue;
                const usize o = hf.at(x, y), l = lash.at(x, y);
                if (lash.a[l] < 0.99f) continue;
                const f32 a = std::max(static_cast<f32>(f - 1) / 254.0f, 0.05f);
                f32 own[3];
                bool ok = true;
                for (u32 k = 0; k < 3 && ok; ++k) {
                    own[k] = (color(x, y, k) - (1.0f - a) * lash.rgb[l * 3 + k]) / a;
                    ok = own[k] > -0.002f && std::fabs(own[k] - color(x, y, k)) < 0.05f;
                }
                if (!ok) continue;
                hf.a[o] = a;
                for (u32 k = 0; k < 3; ++k) hf.rgb[o * 3 + k] = saturate(own[k]);
            }
    // A borda da mecha por cima do olho: a cor é mistura das duas. Separa em mecha (com alfa)
    // e o que está atrás, com a mesma soma; e a pontinha que tinha ficado na íris volta para ela.
    if (Layer& hf = layers[kPartHairFront]; !hf.box.empty()) {
        if (const i32 to = std::min(z.y1, hf.box.y1 + 10); hf.box.y1 < to && hf.box.y1 > z.y0) {   // espaço para a pontinha
            hf.box.y1 = to;
            const usize room = static_cast<usize>(hf.box.x1 - hf.box.x0) * static_cast<usize>(hf.box.y1 - hf.box.y0);
            hf.a.resize(room, 0.0f);
            hf.rgb.resize(room * 3, 0.0f);
        }
        std::vector<u8> hair(area, 0);
        const auto in_zone = [&](i32 x, i32 y) { return x >= z.x0 && y >= z.y0 && x < z.x1 && y < z.y1; };
        for (i32 y = z.y0; y < z.y1; ++y) for (i32 x = z.x0; x < z.x1; ++x) hair[zat(x, y)] = hf.has(x, y) && hf.a[hf.at(x, y)] > 0.0f;
        const auto hairy = [&](i32 x, i32 y) { return !in_zone(x, y) || hair[zat(x, y)]; };
        const auto apart_px = [&](i32 x, i32 y, i32 u, i32 v) {
            f32 d = 0.0f;
            for (u32 k = 0; k < 3; ++k) d = std::max(d, std::fabs(static_cast<f32>(c.rgba[c.at(x, y) * 4 + k]) - static_cast<f32>(c.rgba[c.at(u, v) * 4 + k])));
            return d;
        };
        const auto deep = [&](i32 x, i32 y) {
            if (!in_zone(x, y) || !hair[zat(x, y)]) return false;
            return hairy(x - 1, y) && hairy(x + 1, y) && hairy(x - 2, y) && hairy(x + 2, y) && hairy(x, y + 4);
        };
        // Ao lado da mecha, acima do cílio: a borda dela estava no cílio ou na pele e ficava
        // parada quando o cabelo balança. Vai para a mecha, com a pele limpa por baixo.
        std::vector<usize> moved;
        for (i32 y = z.y0 + 2; y < z.y1 - 2; ++y)
            for (i32 x = z.x0 + 2; x < z.x1 - 2; ++x) {
                const usize i = zat(x, y);
                // Coberto pela mecha e fora da faixa: o cílio não continua ali.
                if (hair[i] && lash.has(x, y) && hf.a[hf.at(x, y)] > 0.999f && static_cast<f32>(y) + 0.5f < edge_at(x) - thick - 1.0f) lash.a[lash.at(x, y)] = 0.0f;
                if (hair[i] || !hf.has(x, y) || !face.has(x, y) || static_cast<f32>(y) + 0.5f > edge_at(x) - thick - 2.0f) continue;
                if (x < xa || x >= xb || kind[i] != 0) { if (!(lash.has(x, y) && lash.a[lash.at(x, y)] > 0.0f)) continue; }
                i32 d = 0;
                for (u32 k = 0; k < 3; ++k) d = std::max(d, std::abs(static_cast<i32>(c.rgba[c.at(x, y) * 4 + k]) - static_cast<i32>(linear_to_srgb8(skin[i * 3 + k]))));
                i32 hx = -1, hy = 0, best = 7;
                for (i32 dy = -2; dy <= 2; ++dy)
                    for (i32 dx = -2; dx <= 2; ++dx)
                        if (const i32 m = dx * dx + dy * dy; m < best && hair[zat(x + dx, y + dy)] && (held[c.at(x + dx, y + dy)] || (lash.has(x, y) && lash.a[lash.at(x, y)] > 0.0f))) { best = m; hx = x + dx; hy = y + dy; }
                if (hx < 0) continue;
                f32 ab = 0.0f, bb = 1e-6f;
                for (u32 k = 0; k < 3; ++k) { const f32 b = color(hx, hy, k) - skin[i * 3 + k]; ab += b * (color(x, y, k) - skin[i * 3 + k]); bb += b * b; }
                const f32 a = d < 2 ? 0.0f : std::max(saturate(ab / bb), 0.1f);
                f32 own[3] = {0, 0, 0};
                bool ok = true;
                for (u32 k = 0; k < 3 && a > 0.0f; ++k) { own[k] = (color(x, y, k) - (1.0f - a) * skin[i * 3 + k]) / a; ok = ok && own[k] > -0.03f && own[k] < 1.03f; }
                if (!ok) continue;
                if (lash.has(x, y)) lash.a[lash.at(x, y)] = 0.0f;
                hf.a[hf.at(x, y)] = a;
                for (u32 k = 0; k < 3; ++k) { face.rgb[face.at(x, y) * 3 + k] = skin[i * 3 + k]; if (a > 0.0f) hf.rgb[hf.at(x, y) * 3 + k] = saturate(own[k]); }
                if (a > 0.0f) moved.push_back(i);
            }
        for (const usize i : moved) hair[i] = 1;
        // A íris atrás da mecha: o lado espelhado dela, que está à mostra, em vez de borrar.
        if (Layer& iris = layers[kPartIrisL + e]; !iris.box.empty()) {
            std::vector<f32> mid;
            const auto shown = [&](i32 x, i32 y) { return iris.has(x, y) && in_zone(x, y) && iris.a[iris.at(x, y)] > 0.95f && !held[c.at(x, y)] && !hair[zat(x, y)]; };
            for (i32 y = iris.box.y0; y < iris.box.y1; ++y) {
                i32 first = -1, last = -1;
                for (i32 x = iris.box.x0; x < iris.box.x1; ++x) if (iris.a[iris.at(x, y)] > 0.5f) { if (first < 0) first = x; last = x; }
                if (last - first > 6) mid.push_back(0.5f * static_cast<f32>(first + last));
            }
            if (mid.size() > 6) {
                const f32 cx = percentile(mid, 0.5f);
                for (i32 y = iris.box.y0; y < iris.box.y1; ++y)
                    for (i32 x = iris.box.x0; x < iris.box.x1; ++x) {
                        const usize o = iris.at(x, y);
                        if (!in_zone(x, y) || !held[c.at(x, y)] || iris.a[o] <= 0.0f) continue;
                        i32 from = static_cast<i32>(std::lround(2.0f * cx)) - x;
                        if (!shown(from, y) || !shown(from - 1, y) || !shown(from + 1, y)) {
                            from = -1;
                            for (i32 d = 2; d < 40 && from < 0; ++d) for (const i32 q : {x - d, x + d}) if (from < 0 && shown(q, y) && shown(q + (q < x ? -2 : 2), y)) from = q + (q < x ? -2 : 2);
                        }
                        if (from < 0) continue;
                        for (u32 k = 0; k < 3; ++k) iris.rgb[o * 3 + k] = color(from, y, k);
                    }
            }
        }
        const i32 ya = std::max(z.y0 + 4, static_cast<i32>(shape.top)), yb = std::min(z.y1 - 4, static_cast<i32>(shape.low + 0.3f * tall));
        for (i32 y = ya; y < yb; ++y)
            for (i32 x = std::max(xa, z.x0 + 4); x < std::min(xb, z.x1 - 4); ++x) {
                if (static_cast<f32>(y) < edge_at(x) + 1.0f || !hf.has(x, y)) continue;
                const bool mineNow = hair[zat(x, y)] != 0;
                if (!mineNow) {
                    // Só logo abaixo da ponta: linha sem mecha, com mecha a até 8 linhas acima.
                    // Ou rente a ela: o pixel misturado que tinha ficado na íris.
                    bool tip = false, row = false;
                    for (i32 dx = -2; dx <= 2; ++dx) tip = tip || (in_zone(x + dx, y) && hair[zat(x + dx, y)]);
                    for (i32 dx = -3; dx <= 3; ++dx) row = row || (in_zone(x + dx, y) && held[c.at(x + dx, y)]);
                    for (i32 dy = 1; dy <= 8 && !row; ++dy) for (i32 dx = -2; dx <= 2; ++dx) tip = tip || (in_zone(x + dx, y - dy) && held[c.at(x + dx, y - dy)]);
                    if (!tip) continue;
                }
                if (mineNow && (deep(x, y) || hf.a[hf.at(x, y)] < 0.999f)) continue;
                i32 hx = -1, hy = 0, best = 1 << 20;
                for (i32 dy = -48; dy <= 2; ++dy)
                    for (i32 dx = -12; dx <= 12; ++dx)
                        if (const i32 d = 4 * dx * dx + dy * dy; d < best && deep(x + dx, y + dy)) { best = d; hx = x + dx; hy = y + dy; }
                if (hx < 0) continue;
                f32 a = 0.0f, err = 1e9f;
                for (i32 dy = -3; dy <= 3; ++dy)
                    for (i32 dx = -4; dx <= 4; ++dx) {
                        if (!in_zone(x + dx, y + dy) || hair[zat(x + dx, y + dy)] || std::abs(dx) < (mineNow ? 2 : 3)) continue;   // longe da própria borda
                        if (apart_px(x + dx, y + dy, hx, hy) < 30.0f) continue;
                        f32 ab = 0.0f, bb = 0.0f;
                        for (u32 k = 0; k < 3; ++k) {
                            const f32 b = color(hx, hy, k) - color(x + dx, y + dy, k);
                            ab += b * (color(x, y, k) - color(x + dx, y + dy, k));
                            bb += b * b;
                        }
                        const f32 t = bb > 0.0f ? saturate(ab / bb) : 0.0f;
                        f32 off = 0.0004f * static_cast<f32>(dx * dx + dy * dy);
                        for (u32 k = 0; k < 3; ++k) off += std::fabs(color(x, y, k) - color(x + dx, y + dy, k) - t * (color(hx, hy, k) - color(x + dx, y + dy, k)));
                        if (off < err) { err = off; a = t; }
                    }
                if (err > 0.1f || (!mineNow && a < 0.12f)) continue;
                Layer* under = nullptr;
                for (const u32 role : {kPartLashL + e, kPartIrisL + e, kPartEyeWhiteL + e, static_cast<u32>(kPartFace)})
                    if (!under && alpha_of(layers[role], x, y) > 0.99f) under = &layers[role];
                if (!under) continue;
                if (a > 0.97f) a = 1.0f;
                const usize o = hf.at(x, y), b = under->at(x, y);
                hf.a[o] = a;
                for (u32 k = 0; k < 3; ++k) {
                    const f32 h = a >= 1.0f ? color(x, y, k) : color(hx, hy, k);
                    const f32 rest = a < 0.9f ? saturate((color(x, y, k) - a * h) / (1.0f - a)) : under->rgb[b * 3 + k];
                    under->rgb[b * 3 + k] = rest;
                    hf.rgb[o * 3 + k] = a > 0.0f ? saturate((color(x, y, k) - (1.0f - a) * rest) / a) : h;
                }
            }
    }
    // O que ainda restou da borda da mecha nas peças do olho (pontinhos que apareciam quando ela
    // anda): a cor de trás vem de três pixels adiante, e o resto é mecha com alfa. A soma não muda.
    if (Layer& hf = layers[kPartHairFront]; !hf.box.empty()) {
        const auto lock = [&](i32 x, i32 y) { return alpha_of(hf, x, y) > 0.5f; };
        const auto core = [&](i32 x, i32 y) { return lock(x, y) && lock(x - 1, y) && lock(x + 1, y) && lock(x - 2, y) && lock(x + 2, y) && lock(x, y + 4); };
        const std::array<u32, 4> order{kPartLashL + e, kPartIrisL + e, kPartEyeWhiteL + e, static_cast<u32>(kPartFace)};
        struct Fix { i32 x, y; u32 role; f32 back[3], a, own[3]; };
        // Na íris, o lado espelhado dela (o mesmo que preenche o miolo escondido): o contorno da
        // pupila continua por baixo da mecha sem degrau.
        f32 axis = -1.0f;
        {
            const Layer& iris = layers[kPartIrisL + e];
            std::vector<f32> mid;
            for (i32 y = iris.box.y0; y < iris.box.y1; ++y) {
                i32 first = -1, last = -1;
                for (i32 x = iris.box.x0; x < iris.box.x1; ++x) if (iris.a[iris.at(x, y)] > 0.5f) { if (first < 0) first = x; last = x; }
                if (last - first > 6) mid.push_back(0.5f * static_cast<f32>(first + last));
            }
            if (mid.size() > 6) axis = median(mid);
        }
        std::vector<Fix> fixes;
        const i32 y0 = std::max(z.y0 + 2, static_cast<i32>(shape.top - 1.2f * thick)), y1 = std::min(z.y1 - 2, static_cast<i32>(shape.low + 0.3f * tall));
        for (i32 y = y0; y < y1; ++y)
            for (i32 x = std::max(xa, z.x0 + 5); x < std::min(xb, z.x1 - 5); ++x) {
                if (!hf.has(x, y) || core(x, y) || band[zat(x, y)] > 0.0f) continue;
                bool by = false, over = false;
                for (i32 dx = -2; dx <= 2; ++dx) by = by || lock(x + dx, y) || lock(x + dx / 2, y - std::abs(dx));
                for (u32 q = kPartHairFront + 1; q < kPartRoleCount; ++q) over = over || alpha_of(layers[q], x, y) > 0.0f;
                if (!by || over) continue;
                i32 hx = -1, hy = 0, best = 1 << 20;
                for (i32 dy = -40; dy <= 3; ++dy) for (i32 dx = -12; dx <= 12; ++dx) if (const i32 d = 4 * dx * dx + dy * dy; d < best && y + dy >= z.y0 && core(x + dx, y + dy)) { best = d; hx = x + dx; hy = y + dy; }
                if (hx < 0) continue;
                Fix f{x, y, 0, {0, 0, 0}, 0.0f, {0, 0, 0}};
                f32 least = 22.0f;
                // O lado de fora da mecha, o mais perto que já não tem a tinta dela.
                i32 dl = 9, dr = 9;
                for (i32 d = 1; d <= 5; ++d) { if (dl == 9 && !lock(x - d, y) && !lock(x - d - 1, y)) dl = d; if (dr == 9 && !lock(x + d, y) && !lock(x + d + 1, y)) dr = d; }
                const i32 s = dl < dr ? -1 : dr < dl ? 1 : lock(x - 2, y) || lock(x - 1, y) ? 1 : -1;
                for (i32 d = std::min(dl, dr); d <= std::min(dl, dr) + 2 && !f.role; ++d) {
                    i32 bx = x + d * s;
                    if (d == std::min(dl, dr)) {
                        bx = static_cast<i32>(std::lround(2.0f * axis)) - x;
                        if (axis < 0.0f || bx < z.x0 + 3 || bx + 3 >= z.x1 || alpha_of(layers[kPartIrisL + e], bx, y) < 0.95f || alpha_of(layers[kPartLashL + e], bx, y) > 0.0f || alpha_of(layers[kPartIrisL + e], x + (std::min(dl, dr) + 1) * s, y) < 0.95f) continue;
                        bool hid = false;
                        for (i32 q = -2; q <= 2; ++q) hid = hid || lock(bx + q, y);
                        if (hid) continue;
                    }
                    if (bx <= z.x0 || bx + 1 >= z.x1) break;
                    f32 t = 0.0f, n = 1e-3f, off = 0.0f;
                    const u8 *q = &c.rgba[c.at(x, y) * 4], *b = &c.rgba[c.at(bx, y) * 4], *h1 = &c.rgba[c.at(hx, hy) * 4];
                    for (u32 k = 0; k < 3; ++k) { const f32 d = static_cast<f32>(h1[k]) - b[k]; t += (static_cast<f32>(q[k]) - b[k]) * d; n += d * d; }
                    t = saturate(t / n);
                    for (u32 k = 0; k < 3; ++k) off = std::max(off, std::fabs(static_cast<f32>(q[k]) - b[k] - t * (static_cast<f32>(h1[k]) - b[k])));
                    if (off >= (d == std::min(dl, dr) ? 9.0f : least) || n < 900.0f) continue;
                    u32 role = 0;
                    for (const u32 r1 : order) if (!role && alpha_of(layers[r1], bx, y) > 0.9f) role = r1;
                    if (!role || !layers[role].has(x, y)) continue;
                    least = off;
                    f.role = role;
                    f.a = t < 0.05f ? 0.0f : t > 0.95f ? 1.0f : t;
                    for (u32 k = 0; k < 3; ++k) f.back[k] = color(bx, y, k);
                }
                if (!f.role) continue;
                if (f.a > 0.0f && f.a < 1.0f)
                {
                    // A mecha fica com a tinta dela e a diferença vai para o que está atrás.
                    bool ok = f.a < 0.9f;
                    f32 rest[3];
                    for (u32 k = 0; k < 3; ++k) { f.own[k] = color(hx, hy, k); rest[k] = (color(x, y, k) - f.a * f.own[k]) / (1.0f - f.a); ok = ok && rest[k] > -0.004f && rest[k] < 1.004f && std::fabs(rest[k] - f.back[k]) < 0.05f; }
                    if (ok) for (u32 k = 0; k < 3; ++k) f.back[k] = saturate(rest[k]);
                    else for (u32 k = 0; k < 3; ++k) { f.own[k] = (color(x, y, k) - (1.0f - f.a) * f.back[k]) / f.a; if (f.own[k] < -0.01f || f.own[k] > 1.01f) { f.a = 1.0f; break; } }
                }
                if (f.a >= 1.0f || f.a <= 0.0f) for (u32 k = 0; k < 3; ++k) (f.a > 0.0f ? f.own : f.back)[k] = color(x, y, k);
                fixes.push_back(f);
            }
        for (const Fix& f : fixes) {
            for (const u32 r1 : order) {
                if (r1 == f.role) break;
                if (layers[r1].has(f.x, f.y)) layers[r1].a[layers[r1].at(f.x, f.y)] = 0.0f;
            }
            Layer& l = layers[f.role];
            l.a[l.at(f.x, f.y)] = 1.0f;
            for (u32 k = 0; k < 3; ++k) { l.rgb[l.at(f.x, f.y) * 3 + k] = f.back[k]; hf.rgb[hf.at(f.x, f.y) * 3 + k] = saturate(f.own[k]); }
            hf.a[hf.at(f.x, f.y)] = f.a;
        }
        // Escondido pela mecha ou misturado com ela: a mediana em volta tira o salpico e guarda o contorno.
        for (const u32 role : {kPartIrisL + e, kPartEyeWhiteL + e}) {
            Layer& l = layers[role];
            for (u32 round = 0; round < 2; ++round) {
                const std::vector<f32> was = l.rgb;
                for (i32 y = std::max(y0, l.box.y0 + 2); y < std::min(y1, l.box.y1 - 2); ++y)
                    for (i32 x = l.box.x0 + 2; x < l.box.x1 - 2; ++x) {
                        const f32 hide = alpha_of(hf, x, y);
                        if (hide < 0.05f || l.a[l.at(x, y)] < 0.5f) continue;
                        bool top = true;   // a peça à vista logo atrás da mecha
                        for (const u32 r1 : order) { if (r1 == role) break; top = top && alpha_of(layers[r1], x, y) <= 0.0f; }
                        if (!top && hide < 0.999f) continue;
                        f32 v[3][25];
                        u32 n = 0;
                        for (i32 dy = -2; dy <= 2; ++dy) for (i32 dx = -2; dx <= 2; ++dx) if (const usize o = l.at(x + dx, y + dy); l.a[o] >= 0.5f) { for (u32 k = 0; k < 3; ++k) v[k][n] = was[o * 3 + k]; ++n; }
                        if (n < 13) continue;
                        f32 mid[3], own[3];
                        for (u32 k = 0; k < 3; ++k) { std::nth_element(v[k], v[k] + n / 2, v[k] + n); mid[k] = v[k][n / 2]; }
                        bool ok = true;
                        for (u32 k = 0; k < 3; ++k) { own[k] = (color(x, y, k) - (1.0f - hide) * mid[k]) / hide; ok = ok && own[k] > -0.01f && own[k] < 1.01f; }
                        if (hide < 0.999f && !ok) continue;
                        for (u32 k = 0; k < 3; ++k) { l.rgb[l.at(x, y) * 3 + k] = mid[k]; if (hide < 0.999f) hf.rgb[hf.at(x, y) * 3 + k] = saturate(own[k]); }
                    }
            }
        }
    }
    // Íris e branco continuam um pouco por baixo do cílio: duas bordas só encostadas abriam um
    // risco claro quando o rosto é reamostrado. O recorte das pálpebras esconde a sobra.
    const Layer& white = layers[kPartEyeWhiteL + e];
    f32 sclera[3] = {1, 1, 1};
    {
        std::vector<f32> v[3];
        for (i32 y = white.box.y0; y < white.box.y1; ++y)
            for (i32 x = white.box.x0; x < white.box.x1; ++x)
                if (static_cast<f32>(y) > edge_at(x) + 2.0f && static_cast<f32>(y) < shape.low - 2.0f && white.a[white.at(x, y)] >= 0.99f && labels[c.at(x, y)] == kPartEyeWhiteL + e)
                    for (u32 k = 0; k < 3; ++k) v[k].push_back(white.rgb[white.at(x, y) * 3 + k]);
        if (v[0].size() > 8) for (u32 k = 0; k < 3; ++k) sclera[k] = percentile(v[k], 0.6f);
    }
    for (const u32 role : {kPartIrisL + e, kPartEyeWhiteL + e}) {
        Layer& l = layers[role];
        // Logo acima da íris e da cor dela: é da íris, e não do branco.
        const auto hers = [&](i32 x, i32 y) {
            if (role != kPartIrisL + e || !white.has(x, y) || white.a[white.at(x, y)] < 0.5f) return false;
            f32 a = 0.0f, b = 0.0f;
            for (u32 k = 0; k < 3; ++k) { const f32 v = color(x, y, k); a += std::fabs(v - l.rgb[l.at(x, y + 1) * 3 + k]); b += std::fabs(v - sclera[k]); }
            return a < 0.5f * b;
        };
        for (i32 x = l.box.x0; x < l.box.x1; ++x) {
            i32 run = 0;
            for (i32 y = l.box.y1 - 2; y > l.box.y0; --y) {
                const usize o = l.at(x, y);
                if (l.a[o] >= 0.99f) { run = 0; continue; }
                if (l.a[l.at(x, y + 1)] < 0.99f || !((lash.has(x, y) && lash.a[lash.at(x, y)] >= 0.5f) || hers(x, y)) || ++run > 5) continue;
                const usize from = l.has(x, y + 3) && run == 1 && l.a[l.at(x, y + 3)] >= 0.99f ? l.at(x, y + 3) : l.at(x, y + 1);
                l.a[o] = 1.0f;
                for (u32 k = 0; k < 3; ++k) l.rgb[o * 3 + k] = l.rgb[from * 3 + k];
            }
        }
    }
    // A dobra inteira na peça do cílio: à mostra, a tinta dela; atrás da mecha, o arco medido.
    if (shape.fold)
        for (i32 y = z.y0 + 2; y + 2 < z.y1; ++y)
            for (i32 x = z.x0 + 2; x + 2 < z.x1; ++x) {
                const usize i = zat(x, y);
                if (band[i] <= 0.0f || !lash.has(x, y) || !face.has(x, y)) continue;
                Layer& hf = layers[kPartHairFront];
                for (u32 k = 0; k < 3; ++k) face.rgb[face.at(x, y) * 3 + k] = skin[i * 3 + k];
                if (mine[i] == 1) {
                    if (hf.has(x, y)) hf.a[hf.at(x, y)] = 0.0f;
                    soften(x, y, &face.rgb[face.at(x, y) * 3]);
                    continue;
                }
                // A peça da frente vale inteira ali: a soma continua sendo a imagem.
                Layer* over = nullptr;
                for (u32 q = kPartRoleCount; q-- > kPartFace + 1 && !over;) if (q != kPartLashL + e && alpha_of(layers[q], x, y) > 0.0f) over = &layers[q];
                if (!over && hf.has(x, y))
                    for (i32 dy = -2; dy <= 2 && !over; ++dy) for (i32 dx = -2; dx <= 2 && !over; ++dx) if (alpha_of(hf, x + dx, y + dy) >= 0.999f) over = &hf;
                if (!over) { lash.a[lash.at(x, y)] = 0.0f; for (u32 k = 0; k < 3; ++k) face.rgb[face.at(x, y) * 3 + k] = color(x, y, k); continue; }
                solid(*over, x, y);
                lash.a[lash.at(x, y)] = band[i];
                for (u32 k = 0; k < 3; ++k) lash.rgb[lash.at(x, y) * 3 + k] = srgb_to_linear(static_cast<u8>(foldInk[k]));
            }
    // Conferência: parado, a soma das peças é a imagem. O que saiu do lugar volta à cor exata.
    for (i32 y = z.y0; y < z.y1; ++y)
        for (i32 x = z.x0; x < z.x1; ++x) {
            f32 T = 1.0f, sum[3] = {0, 0, 0}, most = 0.0f;
            Layer* heavy = nullptr;
            Layer* front = nullptr;
            for (u32 role = kPartRoleCount; role-- > 0 && T > 0.001f;) {
                Layer& l = layers[role];
                if (!l.has(x, y)) continue;
                const usize o = l.at(x, y);
                const f32 w = T * l.a[o];
                if (w <= 0.0f) continue;
                if (!front) front = &l;
                if (w > most) { most = w; heavy = &l; }
                for (u32 k = 0; k < 3; ++k) sum[k] += w * l.rgb[o * 3 + k];
                T *= 1.0f - l.a[o];
            }
            if (T > 0.001f || !heavy) continue;
            i32 d = 0;
            for (u32 k = 0; k < 3; ++k) d = std::max(d, std::abs(static_cast<i32>(linear_to_srgb8(saturate(sum[k]))) - static_cast<i32>(c.rgba[c.at(x, y) * 4 + k])));
            if (d < 2) continue;
            f32 fixed[3];
            bool ok = true;
            for (u32 k = 0; k < 3; ++k) { fixed[k] = heavy->rgb[heavy->at(x, y) * 3 + k] + (color(x, y, k) - sum[k]) / most; ok = ok && fixed[k] > -0.001f && fixed[k] < 1.001f; }
            if (!ok) { heavy = front; front->a[front->at(x, y)] = 1.0f; }
            for (u32 k = 0; k < 3; ++k) heavy->rgb[heavy->at(x, y) * 3 + k] = ok ? saturate(fixed[k]) : color(x, y, k);
        }
    return shape;
}

bool build_parts_with(const u8* rgba, u32 w, u32 h, const Anchors& anchors, PartLabels& in, PartSet& out, bool lids, SplitProgress progress, void* progressCtx) {
    out = PartSet{};
    const usize n = static_cast<usize>(w) * h;
    if (!rgba || w < 8 || h < 8 || in.role.size() != n || in.faceShape.size() != n || in.source.size() != n) return false;
    const Canvas c = make_canvas(rgba, w, h);
    const Rig r = rig_of(anchors, static_cast<f32>(w), static_cast<f32>(h));
    const i32 W = static_cast<i32>(w), H = static_cast<i32>(h);
    const f32 chinY = in.chinY;
    std::vector<u8>& labels = in.role;
    out.width = w;
    out.height = h;
    out.glasses = in.glasses;
    if (in.traced && !c.hasAlpha) {
        // Ilha de "fundo" cercada pela cabeça não é fundo: ficaria parada, à mostra.
        std::vector<u8> bg(n, 0);
        for (usize i = 0; i < n; ++i) bg[i] = labels[i] == kPartBackground;
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(bg, w, Box{0, 0, W, H}, true, id, comps);
        std::vector<std::array<u32, kPartRoleCount>> ring(comps.size());
        for (auto& a : ring) a.fill(0);
        for (i32 y = 1; y + 1 < H; ++y)
            for (i32 x = 1; x + 1 < W; ++x) {
                const usize i = c.at(x, y);
                if (!id[i]) continue;
                for (const usize j : {i - 1, i + 1, i - w, i + w}) if (labels[j] < kPartRoleCount && !id[j]) ++ring[static_cast<usize>(id[i] - 1)][labels[j]];
            }
        for (usize i = 0; i < n; ++i) {
            if (!id[i]) continue;
            const usize k = static_cast<usize>(id[i] - 1);
            const Comp& q = comps[k];
            if (static_cast<f32>(q.n) > 0.02f * r.faceR.x * r.faceR.y || q.x0 <= 0 || q.y0 <= 0 || q.x1 >= W || q.y1 >= H) continue;
            labels[i] = static_cast<u8>(std::max_element(ring[k].begin(), ring[k].end()) - ring[k].begin());
            in.source[i] = 0;
        }
    }
    if (in.traced && in.drawing && !c.hasAlpha) {
        // Pedaço do fundo fechado entre o cabelo e o pescoço que ficou com a roupa: da
        // cor exata do fundo, acima do ombro e encostado no cabelo. O cabelo passa na
        // frente dele.
        f64 sum[3] = {0, 0, 0};
        usize count = 0;
        for (usize i = 0; i < n; ++i) if (labels[i] == kPartBackground && in.source[i]) { for (u32 k = 0; k < 3; ++k) sum[k] += c.rgba[i * 4 + k]; ++count; }
        if (count > n / 50) {
            std::vector<u8> same(n, 0);
            for (usize i = 0; i < n; ++i) {
                if (labels[i] != kPartBody) continue;
                f32 d = 0.0f;
                for (u32 k = 0; k < 3; ++k) d = std::max(d, std::fabs(static_cast<f32>(c.rgba[i * 4 + k]) - static_cast<f32>(sum[k] / static_cast<f64>(count))));
                same[i] = d < 14.0f;
            }
            std::vector<i32> id;
            std::vector<Comp> comps;
            components(same, w, Box{0, 0, W, H}, true, id, comps);
            const i32 pen = std::max(2, static_cast<i32>(std::lround(0.05f * r.faceR.x)));
            std::vector<u8> strand(n, 0);
            for (usize i = 0; i < n; ++i) strand[i] = labels[i] == kPartHairBack || labels[i] == kPartHairFront;
            morph(strand, w, h, pen, true);
            std::vector<u32> touch(comps.size(), 0);
            for (usize i = 0; i < n; ++i) if (id[i] && strand[i]) ++touch[static_cast<usize>(id[i] - 1)];
            std::vector<u8> gap(n, 0);
            for (usize i = 0; i < n; ++i) {
                if (!id[i]) continue;
                const usize k = static_cast<usize>(id[i] - 1);
                const Comp& q = comps[k];
                const f32 tall = static_cast<f32>(q.y1 - q.y0);
                gap[i] = static_cast<f32>(q.n) < 0.5f * r.faceR.x * r.faceR.y && static_cast<f32>(q.n) > 0.002f * r.faceR.x * r.faceR.y
                      && static_cast<f32>(q.y0) < chinY + 0.3f * r.faceR.y && static_cast<f32>(q.y1) < chinY + 0.8f * r.faceR.y
                      && static_cast<f32>(touch[k]) > 0.25f * static_cast<f32>(pen) * tall;
            }
            for (usize i = 0; i < n; ++i) if (gap[i]) labels[i] = kPartBackground;
        }
    }
    std::vector<u8> held(n, 0);   // a mecha na frente do olho
    if (in.traced && in.drawing && lids)
        for (u32 e = 0; e < 2; ++e) { widen_eye(c, labels, in.source, r, e); eye_strand(c, labels, in.source, r, e, held); }
    if (in.traced && in.drawing && lids && !c.hasAlpha) {
        // Barba: pedaço do "cabelo" que fica todo abaixo dos olhos e em volta da boca. É do rosto:
        // por cima dela a boca abre, e ela desce com o queixo.
        {
            std::vector<u8> hairy(n, 0);
            for (usize i = 0; i < n; ++i) hairy[i] = labels[i] == kPartHairFront;
            const Box all = box_of(0.0f, 0.0f, static_cast<f32>(w), static_cast<f32>(h), w, h);
            std::vector<i32> id;
            std::vector<Comp> comps;
            components(hairy, w, all, true, id, comps);
            std::vector<Box> ext(comps.size(), Box{static_cast<i32>(w), static_cast<i32>(h), 0, 0});
            for (i32 y = 0; y < static_cast<i32>(h); ++y)
                for (i32 x = 0; x < static_cast<i32>(w); ++x)
                    if (const i32 k = id[c.at(x, y)]) { Box& b = ext[static_cast<usize>(k - 1)]; b.x0 = std::min(b.x0, x); b.x1 = std::max(b.x1, x + 1); b.y0 = std::min(b.y0, y); b.y1 = std::max(b.y1, y + 1); }
            const f32 eyes = std::max(r.eye[0].y + 0.6f * r.eyeR[0].y, r.eye[1].y + 0.6f * r.eyeR[1].y);
            std::vector<u8> beard(comps.size(), 0);
            bool any = false;
            for (usize k = 0; k < comps.size(); ++k)
                any |= beard[k] = comps[k].n > 0.01f * r.faceR.x * r.faceR.y && ext[k].y0 > eyes && ext[k].x0 < r.mouth.x - r.mouthR.x && ext[k].x1 > r.mouth.x + r.mouthR.x
                               && ext[k].y0 < r.mouth.y + 2.0f * r.mouthR.y && ext[k].y1 > r.mouth.y && ext[k].y1 < r.neck.y + 0.5f * r.faceR.y;
            if (any) {
                std::vector<u8> mark(n, 0);
                for (usize i = 0; i < n; ++i) mark[i] = id[i] && beard[static_cast<usize>(id[i] - 1)];
                const std::vector<u8> core = mark;
                morph(mark, w, h, std::max(2, static_cast<i32>(std::lround(0.03f * r.faceR.x))), true);
                // O contorno dela também (tinta encostada que foi para o nariz ou para o cabelo de trás).
                for (usize i = 0; i < n; ++i) {
                    if (!mark[i]) continue;
                    const u8* q = &c.rgba[i * 4];
                    const bool dark = 0.299f * q[0] + 0.587f * q[1] + 0.114f * q[2] < 70.0f && static_cast<f32>(i / w) > eyes;
                    if (!core[i] && !(dark && (labels[i] == kPartNose || labels[i] == kPartHairBack || labels[i] == kPartHairFront || labels[i] == kPartNeck))) continue;
                    labels[i] = kPartFace;
                    in.source[i] = 1;
                    if (!in.faceShape.empty()) in.faceShape[i] = 1;
                }
            }
        }
        // Mecha fina por cima da testa e do olho que ficou com o rosto: ligada ao cabelo e
        // da cor dele. Só quando o cabelo tem cor bem diferente da pele.
        std::array<std::vector<f32>, 3> hair, skin;
        const Box z = box_of(r.face.x - 1.2f * r.faceR.x, r.face.y - 1.4f * r.faceR.y, r.face.x + 1.2f * r.faceR.x, r.eye[0].y + 1.0f * r.eyeR[0].y + 1.0f, w, h);
        for (i32 y = z.y0; y < z.y1; y += 2)
            for (i32 x = z.x0; x < z.x1; x += 2) {
                const usize i = c.at(x, y);
                auto* to = !in.source[i] ? nullptr : labels[i] == kPartHairFront || labels[i] == kPartHairBack ? &hair : labels[i] == kPartFace ? &skin : nullptr;
                if (to) for (u32 k = 0; k < 3; ++k) (*to)[k].push_back(c.rgba[i * 4 + k]);
            }
        if (hair[0].size() > 50 && skin[0].size() > 50) {
            f32 H3[3], S3[3], span = 0.0f;
            for (u32 k = 0; k < 3; ++k) { H3[k] = median(hair[k]); S3[k] = median(skin[k]); span += (H3[k] - S3[k]) * (H3[k] - S3[k]); }
            const f32 bright = 0.299f * H3[0] + 0.587f * H3[1] + 0.114f * H3[2];
            // Cabelo escuro não dá: a tinta do olho e da sobrancelha tem a mesma cor.
            if (span > 65.0f * 65.0f && bright > 95.0f) {
                const auto strand = [&](usize i) {
                    f32 t = 0.0f, off = 0.0f;
                    for (u32 k = 0; k < 3; ++k) t += (c.rgba[i * 4 + k] - S3[k]) * (H3[k] - S3[k]);
                    t /= span;
                    for (u32 k = 0; k < 3; ++k) { const f32 d = c.rgba[i * 4 + k] - (S3[k] + t * (H3[k] - S3[k])); off += d * d; }
                    return t > 0.4f && t < 2.2f && off < 0.12f * span && 0.299f * c.rgba[i * 4] + 0.587f * c.rgba[i * 4 + 1] + 0.114f * c.rgba[i * 4 + 2] > 0.62f * bright;
                };
                std::vector<usize> todo;
                const auto loose = [&](usize i) { return labels[i] == kPartFace || labels[i] == kPartLashL || labels[i] == kPartLashR || labels[i] == kPartBrowL || labels[i] == kPartBrowR; };
                for (i32 y = z.y0 + 1; y + 1 < z.y1; ++y)
                    for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) {
                        const usize i = c.at(x, y);
                        if (labels[i] == kPartHairFront && strand(i)) todo.push_back(i);
                    }
                std::vector<usize> got;
                const std::vector<u8> was = labels;
                while (!todo.empty()) {
                    const usize i = todo.back();
                    todo.pop_back();
                    const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                    if (x <= z.x0 || y <= z.y0 || x + 1 >= z.x1 || y + 1 >= z.y1) continue;
                    for (const usize j : {i - 1, i + 1, i - w, i + w, i + w - 1, i + w + 1}) {
                        if (!loose(j) || !strand(j)) continue;
                        labels[j] = kPartHairFront;
                        in.source[j] = 0;
                        got.push_back(j);
                        todo.push_back(j);
                    }
                }
                // Só mecha fina: uma área larga da cor do cabelo é outra coisa (sombra nos olhos).
                std::vector<u8> area(n, 0);
                for (usize i : got) area[i] = 1;
                std::vector<i32> id;
                std::vector<Comp> comps;
                components(area, w, z, true, id, comps);
                morph(area, w, h, std::max(2, static_cast<i32>(std::lround(0.05f * r.faceR.x))), false);
                std::vector<u32> core(comps.size(), 0);
                for (usize i : got) if (area[i] && id[i]) ++core[static_cast<usize>(id[i] - 1)];
                std::erase_if(got, [&](usize i) {
                    if (!id[i] || core[static_cast<usize>(id[i] - 1)] * 4 < comps[static_cast<usize>(id[i] - 1)].n) return false;
                    labels[i] = was[i];
                    return true;
                });
                // O contorno da mecha vai com ela (um pixel).
                for (usize i : got)
                    for (const usize j : {i - 1, i + 1, i + w}) if (labels[j] == kPartFace && !in.source[j]) labels[j] = kPartHairFront;
            } else if (span > 65.0f * 65.0f && bright + 60.0f < 0.299f * S3[0] + 0.587f * S3[1] + 0.114f * S3[2]) {
                // Cabelo escuro: a ponta da franja que ficou com o rosto ou com a sobrancelha. Vai
                // pela tinta e pela ligação com o cabelo, longe do olho; deitada, é sobrancelha.
                const auto dark = [&](usize i) {
                    const u8* p = &c.rgba[i * 4];
                    f32 d = 0.0f;
                    for (u32 k = 0; k < 3; ++k) d = std::max(d, std::fabs(p[k] - H3[k]));
                    return d < 40.0f && 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2] < bright + 14.0f;
                };
                const auto by_eye = [&](i32 x, i32 y) {
                    for (u32 e = 0; e < 2; ++e) if (std::fabs(x - r.eye[e].x) < 1.5f * r.eyeR[e].x && y > r.eye[e].y - 1.15f * r.eyeR[e].y) return true;
                    return false;
                };
                const auto free = [&](i32 x, i32 y) { const usize i = c.at(x, y); return (labels[i] == kPartFace || labels[i] == kPartBrowL || labels[i] == kPartBrowR) && dark(i) && !by_eye(x, y); };
                std::vector<u8> area(n, 0);
                for (i32 y = z.y0 + 1; y + 1 < z.y1; ++y) for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) area[c.at(x, y)] = free(x, y);
                std::vector<i32> id;
                std::vector<Comp> comps;
                components(area, w, z, true, id, comps);
                std::vector<u32> touch(comps.size(), 0);
                for (i32 y = z.y0 + 1; y + 1 < z.y1; ++y)
                    for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x)
                        if (const usize i = c.at(x, y); id[i]) for (const usize j : {i - 1, i + 1, i - w, i + w}) if (labels[j] == kPartHairFront && dark(j)) { ++touch[static_cast<usize>(id[i] - 1)]; break; }
                usize got = 0;
                for (i32 y = z.y0 + 1; y + 1 < z.y1; ++y)
                    for (i32 x = z.x0 + 1; x + 1 < z.x1; ++x) {
                        const usize i = c.at(x, y);
                        if (!id[i]) continue;
                        const Comp& q = comps[static_cast<usize>(id[i] - 1)];
                        if (touch[static_cast<usize>(id[i] - 1)] < 2 || q.x1 - q.x0 > q.y1 - q.y0 + 2) continue;
                        labels[i] = kPartHairFront;
                        in.source[i] = 0;
                        in.faceShape[i] = 1;   // o rosto continua por baixo
                        ++got;
                        for (const usize j : {i - 1, i + 1, i + w}) if (labels[j] == kPartFace && !in.source[j]) { labels[j] = kPartHairFront; in.faceShape[j] = 1; }
                    }
            }
        }
    }
    if (in.traced && in.drawing) {
        // O traço que fecha a franja (ou a aba do boné) por baixo é dela inteiro: a fileira que
        // ficou com o rosto não andava junto. Longe da silhueta, onde o traço já é do rosto.
        const i32 pen = std::max(2, static_cast<i32>(std::lround(0.028f * r.faceR.x)));
        const auto lum = [&](usize i) { return 0.299f * c.rgba[i * 4] + 0.587f * c.rgba[i * 4 + 1] + 0.114f * c.rgba[i * 4 + 2]; };
        std::vector<f32> v;
        for (usize i = 0; i < n; i += 3) if (labels[i] == kPartFace && in.source[i]) v.push_back(lum(i));
        const f32 dark = v.size() > 50 ? 0.5f * median(v) : 0.0f;
        std::vector<u8> out(n, 0);
        for (usize i = 0; i < n; ++i) out[i] = labels[i] == kPartBackground || labels[i] == kPartHairBack || labels[i] == kPartBody || labels[i] == kPartNeck || labels[i] == kPartEars || labels[i] >= kPartRoleCount;
        morph(out, w, h, 2 * pen, true);
        std::vector<usize> line, next;
        for (i32 y = 1; y + 1 < H; ++y) for (i32 x = 1; x + 1 < W; ++x) if (const usize i = c.at(x, y); labels[i] == kPartHairFront && lum(i) < dark) line.push_back(i);
        for (i32 step = 0; step < pen && !line.empty(); ++step) {
            next.clear();
            for (const usize i : line) for (const usize j : {i - 1, i + 1, i - w, i + w}) {
                const i32 x = static_cast<i32>(j % w), y = static_cast<i32>(j / w);
                if (labels[j] != kPartFace || lum(j) >= dark || out[j] || x < 1 || y < 1 || x + 1 >= W || y + 1 >= H) continue;
                i32 d = 0;
                for (u32 k = 0; k < 3; ++k) d = std::max(d, std::abs(static_cast<i32>(c.rgba[i * 4 + k]) - static_cast<i32>(c.rgba[j * 4 + k])));
                bool eye = false;
                for (u32 e = 0; e < 2; ++e) { const f32 ex = (x - r.eye[e].x) / std::max(r.eyeR[e].x, 1.0f), ey = (y - r.eye[e].y) / std::max(r.eyeR[e].y, 1.0f); eye = eye || ex * ex + ey * ey < 2.6f; }
                if (d > 40 || eye) continue;
                labels[j] = kPartHairFront;
                in.source[j] = 0;
                in.faceShape[j] = 1;
                next.push_back(j);
            }
            line.swap(next);
        }
    }

    std::array<BrowArc, 2> brows;
    if (in.traced && in.drawing)
        for (u32 pass = 0; pass < 3; ++pass) {
            // A terceira volta: um lado viu a dobra da pálpebra e a sobrancelha, o outro confundiu as duas.
            const u32 e = pass < 2 ? pass : brows[0].fold ? 1u : 0u;
            if (pass == 2 && (brows[0].fold == brows[1].fold || !brows[1 - e].ok())) break;
            if (std::any_of(in.hairBrow.begin(), in.hairBrow.end(), [&](u8 m) { return m == e + 1; })) continue;
            brows[e] = find_brow(c, labels, in.source, in.faceShape, r, e, pass == 2 ? &brows[1 - e] : nullptr);
        }

    if (in.traced && in.drawing) {
        // O traço do contorno é da parte da FRENTE: um pedaço dele esquecido na de
        // trás (cabelo, fundo) ficaria parado, em pontinhos, quando ela mexe.
        const auto lum = [&](usize i) { return 0.299f * c.rgba[i * 4] + 0.587f * c.rgba[i * 4 + 1] + 0.114f * c.rgba[i * 4 + 2]; };
        const auto back = [](u8 l) { return l == kPartBackground || l == kPartHairBack; };
        const auto front = [](u8 l, u8 b) {
            return l < kPartRoleCount && l > b && (l == kPartHairBack || l == kPartFace || l == kPartEars || l == kPartHairFront || l == kPartSideLocks || l == kPartAccessory);
        };
        const i32 reach = std::max(1, static_cast<i32>(std::lround(0.012f * r.faceR.x)));   // ~1 px num rosto de 80 px
        for (u32 round = 0; round < 4; ++round) {
            std::vector<std::pair<usize, u8>> moved;
            for (i32 y = 0; y < H; ++y)
                for (i32 x = 0; x < W; ++x) {
                    const usize i = c.at(x, y);
                    const u8 l = labels[i];
                    if (l >= kPartRoleCount || !back(l)) continue;
                    u8 to = kNone;
                    for (i32 dy = -reach; dy <= reach; ++dy)
                        for (i32 dx = -reach; dx <= reach; ++dx) {
                            const i32 px = x + dx, py = y + dy;
                            if (px < 0 || py < 0 || px >= W || py >= H) continue;
                            const u8 q = labels[c.at(px, py)];
                            if (front(q, l) && (to == kNone || q > to)) to = q;
                        }
                    if (to == kNone) continue;
                    // A cor limpa da parte de trás ali perto.
                    f32 s = 0.0f, k = 0.0f, dark = lum(i);
                    const i32 far = 4 + 3 * reach;
                    for (i32 dy = -far; dy <= far; ++dy)
                        for (i32 dx = -far; dx <= far; ++dx) {
                            const i32 px = x + dx, py = y + dy;
                            if (px < 0 || py < 0 || px >= W || py >= H) continue;
                            const usize j = c.at(px, py);
                            if (labels[j] == l && in.source[j]) { s += lum(j); k += 1.0f; }
                            if (std::abs(dx) <= reach + 1 && std::abs(dy) <= reach + 1) dark = std::min(dark, lum(j));
                        }
                    // Meio caminho entre o traço e a cor limpa: além dali a borda suave já é
                    // mais fundo que traço, e levaria um halo da cor dele.
                    if (k < 3.0f || lum(i) < s / k - std::max(16.0f, 0.5f * (s / k - dark))) moved.emplace_back(i, to);
                }
            if (moved.empty()) break;
            for (const auto& [i, to] : moved) { labels[i] = to; in.source[i] = 0; }
        }
        {
            // Pingo da parte de trás que sobrou cercado pela da frente: no giro ele ficava
            // para trás, em pontinhos, com um furo do tamanho dele no traço.
            std::vector<u8> m(n, 0);
            for (usize i = 0; i < n; ++i) m[i] = labels[i] < kPartRoleCount && back(labels[i]);
            std::vector<i32> id;
            std::vector<Comp> comps;
            components(m, w, Box{0, 0, W, H}, true, id, comps);
            std::vector<std::array<u32, kPartRoleCount>> ring(comps.size(), std::array<u32, kPartRoleCount>{});
            const f32 speck = std::max(4.0f, 0.001f * r.faceR.x * r.faceR.y);
            for (i32 y = 1; y + 1 < H; ++y)
                for (i32 x = 1; x + 1 < W; ++x) {
                    const usize i = c.at(x, y);
                    if (!id[i] || static_cast<f32>(comps[static_cast<usize>(id[i] - 1)].n) > speck) continue;
                    for (const usize j : {i - w, i + w, i - 1, i + 1})
                        if (!id[j] && labels[j] < kPartRoleCount) ++ring[static_cast<usize>(id[i] - 1)][labels[j]];
                }
            for (usize i = 0; i < n; ++i) {
                if (!id[i] || static_cast<f32>(comps[static_cast<usize>(id[i] - 1)].n) > speck) continue;
                const auto& t = ring[static_cast<usize>(id[i] - 1)];
                const auto best = std::max_element(t.begin(), t.end());
                if (*best) { labels[i] = static_cast<u8>(best - t.begin()); in.source[i] = 0; }
            }
        }
        // O contorno da mecha solta que ficou com a roupa (uma tira fina entre o cabelo
        // e o fundo, subindo do ombro) é do cabelo: senão fica parado quando ela balança.
        std::vector<u8> body(n, 0), hair(n, 0), open(n, 0);
        for (usize i = 0; i < n; ++i) {
            body[i] = labels[i] == kPartBody;
            hair[i] = labels[i] == kPartHairBack;
            open[i] = labels[i] == kPartBackground || labels[i] == kNone;
        }
        const i32 thin = std::max(1, static_cast<i32>(std::lround(0.035f * r.faceR.x)));
        std::vector<u8> thick = body;
        morph(thick, w, h, thin, false);
        morph(thick, w, h, thin + 1, true);
        morph(hair, w, h, 2 * thin + 1, true);
        morph(open, w, h, thin + 1, true);
        // Roupa preta: o canto fino da gola é escuro porque ela é, não porque é contorno.
        std::vector<u8> cloth(n, 0);
        for (usize i = 0; i < n; ++i) cloth[i] = thick[i] && lum(i) < 70.0f;
        morph(cloth, w, h, thin, false);
        morph(cloth, w, h, 3 * thin + 2, true);
        for (usize i = 0; i < n; ++i)
            if (body[i] && !thick[i] && hair[i] && (open[i] || (lum(i) < 70.0f && !cloth[i]))) { labels[i] = kPartHairBack; in.source[i] = 0; }
    }

    if (in.traced) {
        // A ponta da mecha que ficou com a roupa (a cor muda da raiz até ela): segue a
        // cor aos poucos a partir do cabelo e para no traço. Se vazar (roupa da mesma
        // cor), não vale.
        const auto differ = [&](usize a, usize b) {
            i32 d = 0;
            for (u32 k = 0; k < 3; ++k) d = std::max(d, std::abs(static_cast<i32>(c.rgba[a * 4 + k]) - static_cast<i32>(c.rgba[b * 4 + k])));
            return d;
        };
        std::vector<u32> from(n, ~0u);
        std::vector<usize> queue;
        std::vector<f32> hue;
        std::vector<std::array<f32, 3>> root;   // cor do cabelo de onde cada trecho saiu
        const i32 low = std::clamp(static_cast<i32>(chinY), 1, H - 1);
        const i32 far = std::max(2, static_cast<i32>(std::lround(0.05f * r.faceR.x)));
        for (i32 y = low; y + 1 < H; ++y)
            for (i32 x = far; x + far < W; ++x) {
                const usize i = c.at(x, y);
                if (labels[i] != kPartBody || from[i] != ~0u) continue;
                // A mecha desce: só vale a emenda em que o cabelo está em cima.
                const usize j = i - w;
                if (labels[j] != kPartHairBack || differ(i, j) > 5 || c.L[i] < 25.0f) continue;
                from[i] = static_cast<u32>(root.size());
                hue.push_back(c.chroma(j));
                root.push_back({static_cast<f32>(c.rgba[j * 4]), static_cast<f32>(c.rgba[j * 4 + 1]), static_cast<f32>(c.rgba[j * 4 + 2])});
                queue.push_back(i);
            }
        f32 usual = 0.0f;   // quanta cor o cabelo tem
        {
            f64 sum = 0.0;
            usize count = 0;
            for (usize i = 0; i < n; ++i) if ((labels[i] == kPartHairBack || labels[i] == kPartHairFront) && in.source[i]) { sum += c.chroma(i); ++count; }
            if (count) usual = static_cast<f32>(sum / static_cast<f64>(count));
        }
        const std::vector<usize> first = queue;
        for (usize q = 0; q < queue.size(); ++q) {
            const usize i = queue[q];
            const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
            for (const auto& [dx, dy] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
                const i32 px = x + dx, py = y + dy;
                if (px < 0 || py < low || px >= W || py >= H) continue;
                const usize j = c.at(px, py);
                if (labels[j] != kPartBody || from[j] != ~0u || differ(i, j) > 5) continue;
                f32 d = 0.0f;
                for (u32 k = 0; k < 3; ++k) d = std::max(d, std::fabs(static_cast<f32>(c.rgba[j * 4 + k]) - root[from[i]][k]));
                if (d > (usual > 15.0f ? 84.0f : 26.0f)) continue;
                // Cinza ao lado de cabelo colorido (luva, gola) não é mecha.
                if (const f32 hairHue = std::max(hue[from[i]], usual); hairHue > 8.0f && c.chroma(j) < 0.7f * hairHue) continue;
                from[j] = from[i];
                queue.push_back(j);
            }
        }
        if (!queue.empty()) {
            std::vector<u8> grown(n, 0), core;
            for (const usize i : queue) grown[i] = 1;
            std::vector<i32> id;
            std::vector<Comp> comps;
            components(grown, w, Box{0, 0, W, H}, true, id, comps);
            // Mecha é estreita: o miolo que sobra ao afinar diz se vazou para a roupa.
            core = grown;
            morph(core, w, h, std::max(2, static_cast<i32>(std::lround(0.24f * r.faceR.x))), false);
            std::vector<u8> bad(comps.size(), 0);
            std::vector<u32> joined(comps.size(), 0);
            for (const usize i : first) if (id[i]) ++joined[static_cast<usize>(id[i] - 1)];
            for (usize q = 0; q < comps.size(); ++q) bad[q] = static_cast<f32>(joined[q]) < 0.04f * r.faceR.x;
            for (usize i = 0; i < n; ++i) if (core[i] && id[i]) bad[static_cast<usize>(id[i] - 1)] = 1;
            for (usize i = 0; i < n; ++i) {
                grown[i] = id[i] && !bad[static_cast<usize>(id[i] - 1)] && static_cast<f32>(comps[static_cast<usize>(id[i] - 1)].n) < 1.2f * r.faceR.x * r.faceR.y;
            }
            // O traço e as sombras por dentro da mecha vão junto.
            std::vector<u8> all = grown;
            for (usize i = 0; i < n; ++i) all[i] = grown[i] || labels[i] == kPartHairBack;
            const std::vector<u8> before = all;
            const i32 gap = std::max(2, static_cast<i32>(std::lround(0.06f * r.faceR.x)));
            morph(all, w, h, gap, true);
            morph(all, w, h, gap, false);
            std::vector<u8> by = grown;
            morph(by, w, h, gap + 1, true);
            for (usize i = 0; i < n; ++i) {
                if (labels[i] != kPartBody || (!grown[i] && !(by[i] && all[i] && !before[i]))) continue;
                labels[i] = kPartHairBack;
                if (!grown[i]) in.source[i] = 0;
            }
            // E o contorno em volta dela, com as sombras escuras encostadas.
            const i32 pen = std::max(1, static_cast<i32>(std::lround(0.02f * r.faceR.x)));
            const auto dark = [&](usize i) { return 0.299f * c.rgba[i * 4] + 0.587f * c.rgba[i * 4 + 1] + 0.114f * c.rgba[i * 4 + 2] < 90.0f; };
            std::vector<u8> edge = grown, shade(n, 0);
            for (usize i = c.at(0, low); i < n; ++i) edge[i] = edge[i] || labels[i] == kPartHairBack;
            morph(edge, w, h, pen, true);
            for (usize i = 0; i < n; ++i) shade[i] = edge[i];
            morph(shade, w, h, std::max(3, static_cast<i32>(std::lround(0.16f * r.faceR.x))), true);
            for (usize i = 0; i < n; ++i) shade[i] = shade[i] && labels[i] == kPartBody && dark(i);
            const i32 line = std::max(1, pen - 1);
            morph(shade, w, h, line, false);
            morph(shade, w, h, line, true);
            components(shade, w, Box{0, 0, W, H}, true, id, comps);
            std::vector<u8> joins(comps.size(), 0);
            for (usize i = 0; i < n; ++i)
                if (id[i] && edge[i] && static_cast<f32>(comps[static_cast<usize>(id[i] - 1)].n) < 0.06f * r.faceR.x * r.faceR.y) joins[static_cast<usize>(id[i] - 1)] = 1;
            for (usize i = 0; i < n; ++i) if (id[i] && joins[static_cast<usize>(id[i] - 1)]) grown[i] = edge[i] = 1;
            edge = grown;
            morph(edge, w, h, pen, true);
            for (usize i = 0; i < n; ++i)
                if (edge[i] && labels[i] == kPartBody && (dark(i) || !in.source[i] || grown[i])) { labels[i] = kPartHairBack; in.source[i] = 0; }
            // A roupa rente a ela não serve de cor para o que fica por baixo.
            morph(edge, w, h, pen + 1, true);
            for (usize i = 0; i < n; ++i) if (edge[i] && labels[i] == kPartBody) in.source[i] = 0;
        }
        // Cabelo do lado da cabeça que termina no ombro passa por TRÁS dele.
        for (i32 x = 0; x < W; ++x) {
            if (std::fabs(static_cast<f32>(x) + 0.5f - r.face.x) < 0.95f * r.faceR.x) continue;
            bool cut = false;
            for (i32 y = H; y-- > low;) {
                const usize i = c.at(x, y);
                const u8 l = labels[i];
                if (l == kPartHairFront || l == kPartHairBack) { if (cut && l == kPartHairFront) labels[i] = kPartHairBack; }
                else cut = l == kPartBody;
            }
        }
        // Mecha comprida que cai NA FRENTE do ombro: roupa dos dois lados, estreita e
        // comprida. Vai por cima do corpo (que continua por baixo dela) e balança sem
        // abrir vão. Um vão entre a gola e o ombro é curto e largo: continua atrás.
        std::vector<u8> over(n, 0);
        const i32 widest = static_cast<i32>(1.1f * r.faceR.x);
        for (i32 y = std::clamp(static_cast<i32>(chinY - 0.1f * r.faceR.y), 0, H); y < H; ++y)
            for (i32 x = 0; x < W;) {
                if (labels[c.at(x, y)] != kPartHairBack) { ++x; continue; }
                const i32 from = x;
                while (x < W && labels[c.at(x, y)] == kPartHairBack) ++x;
                if (from > 0 && x < W && x - from <= widest && labels[c.at(from - 1, y)] == kPartBody && labels[c.at(x, y)] == kPartBody)
                    for (i32 q = from; q < x; ++q) over[c.at(q, y)] = 1;
            }
        // Num desenho de cabelo claro o traço separa a mecha do cabelo de trás que aparece no
        // vão do ombro, ao lado dela: cada pedaço é medido sozinho, e só a mecha vem à frente.
        std::vector<u8> ink(n, 0);
        if (in.drawing) {
            std::vector<f32> tone;
            for (usize i = 0; i < n; i += 3) if (labels[i] == kPartHairBack || labels[i] == kPartHairFront) tone.push_back(c.L[i]);
            if (tone.size() > 50) {
                std::nth_element(tone.begin(), tone.begin() + static_cast<std::ptrdiff_t>(tone.size() / 2), tone.end());
                if (const f32 mid = tone[tone.size() / 2]; mid > 45.0f) for (usize i = 0; i < n; ++i) ink[i] = over[i] && c.L[i] < 0.55f * mid;
            }
        }
        std::vector<u8> strand(n);
        for (usize i = 0; i < n; ++i) strand[i] = over[i] && !ink[i];
        std::vector<i32> id;
        std::vector<Comp> comps;
        components(strand, w, Box{0, 0, W, H}, true, id, comps);
        for (usize i = 0; i < n; ++i) {
            strand[i] = 0;
            if (!id[i]) continue;
            const Comp& q = comps[static_cast<usize>(id[i] - 1)];
            const f32 tall = static_cast<f32>(q.y1 - q.y0);
            strand[i] = tall > 0.45f * r.faceR.y && tall * tall > 1.8f * static_cast<f32>(q.n);
        }
        std::vector<u8> outline = strand;   // o contorno em volta dela vai junto
        morph(outline, w, h, std::max(1, static_cast<i32>(std::lround(0.045f * r.faceR.x))), true);
        for (usize i = 0; i < n; ++i) {
            if (strand[i] || (ink[i] && outline[i])) labels[i] = kPartSideLocks;
        }
        // O fio da ponta, fino demais para a busca de cima.
        for (i32 round = std::max(4, static_cast<i32>(std::lround(0.12f * r.faceR.x))); round > 0; --round) {
            std::vector<usize> next;
            for (i32 y = low; y + 1 < H; ++y)
                for (i32 x = 1; x + 1 < W; ++x) {
                    const usize i = c.at(x, y);
                    if (labels[i] != kPartBody) continue;
                    for (const usize j : {i - w, i - 1, i + 1, i + w})
                        if (labels[j] == kPartSideLocks && in.source[j] && differ(i, j) < 24) { next.push_back(i); break; }
                }
            if (next.empty() || static_cast<f32>(next.size()) > 1.5f * r.faceR.x) break;
            for (const usize i : next) labels[i] = kPartSideLocks;
        }
        // O traço em volta da mecha da frente é dela, e a roupa rente não serve de cor
        // para o que fica por baixo.
        std::vector<u8> edge(n, 0);
        for (usize i = 0; i < n; ++i) edge[i] = labels[i] == kPartSideLocks;
        const i32 pen = std::max(1, static_cast<i32>(std::lround(0.02f * r.faceR.x)));
        morph(edge, w, h, pen, true);
        for (usize i = 0; i < n; ++i)
            if (edge[i] && labels[i] == kPartBody && (in.drawing ? 0.299f * c.rgba[i * 4] + 0.587f * c.rgba[i * 4 + 1] + 0.114f * c.rgba[i * 4 + 2] < 130.0f : false)) { labels[i] = kPartSideLocks; in.source[i] = 0; }
        morph(edge, w, h, pen, true);
        for (usize i = 0; i < n; ++i) if (edge[i] && labels[i] == kPartBody) in.source[i] = 0;
    }

    if (in.traced && in.drawing) own_lines(c, labels, in.source, in.faceShape, r);

    // --- 12) Camadas: alfa de cada parte de trás para a frente (a soma devolve a imagem).
    std::array<Box, kPartRoleCount> boxes;
    for (Box& b : boxes) b = Box{W, H, 0, 0};
    auto grow = [&](u32 role, i32 x, i32 y) {
        Box& b = boxes[role];
        b.x0 = std::min(b.x0, x); b.y0 = std::min(b.y0, y);
        b.x1 = std::max(b.x1, x + 1); b.y1 = std::max(b.y1, y + 1);
    };
    for (i32 y = 0; y < H; ++y)
        for (i32 x = 0; x < W; ++x) {
            const u8 l = labels[c.at(x, y)];
            if (l < kPartRoleCount) {
                grow(l, std::max(0, x - 1), std::max(0, y - 1));
                grow(l, std::min(W - 1, x + 1), std::min(H - 1, y + 1));
            }
        }
    // Formas de preenchimento (onde a parte de trás continua por baixo das da frente).
    std::array<std::vector<u8>, kPartRoleCount> shape;
    // Barra do cabelo de trás escondida pelo pescoço: altura por coluna, traço e cor da tinta.
    std::vector<f32> hemY;
    f32 hemPen = 0.0f, hemInk[3] = {0.0f, 0.0f, 0.0f};
    // Contorno do pescoço, de cada lado, que continua escondido pelo queixo.
    f32 neckPen[2] = {0.0f, 0.0f}, neckInk[2][3] = {};
    std::vector<u8> strokes[2];   // onde esses traços foram riscados: pescoço, cabelo de trás
    auto role_hull = [&](std::initializer_list<u32> roles, f32 yMin, f32 yMax) {
        std::vector<u8> m(n, 0);
        for (usize i = 0; i < n; ++i) {
            const f32 y = static_cast<f32>(i / w);
            if (y < yMin || y > yMax) continue;
            for (u32 role : roles)
                if (labels[i] == role) { m[i] = 1; break; }
        }
        std::vector<Vec2> pts;
        row_extremes(m, w, h, pts);
        return hull_mask(std::move(pts), w, h);
    };
    shape[kPartFace] = in.faceShape;
    if (in.traced && in.drawing) {
        // O rosto continua um pouco por baixo da orelha: ela anda menos que ele, e a fresta
        // entre os dois mostrava o cabelo de trás.
        std::vector<u8> away(n);
        for (usize i = 0; i < n; ++i) away[i] = labels[i] != kPartFace;
        const std::vector<f32> d = character::trace::inner_distance(away, w, h);
        std::vector<u8> noOpen(n);
        for (usize i = 0; i < n; ++i) noOpen[i] = labels[i] >= kPartFace && labels[i] < kPartRoleCount && labels[i] != kPartSideLocks;
        const std::vector<f32> edge = character::trace::inner_distance(noOpen, w, h);
        const f32 under = 0.16f * r.faceR.x;
        for (usize i = 0; i < n; ++i) if ((labels[i] == kPartEars || labels[i] == kPartHairFront) && d[i] < (labels[i] == kPartEars ? 1.0f : 0.5f) * under && d[i] < edge[i]) shape[kPartFace][i] = 1;
        // E não passa do meio da mecha: a pele aparecia do outro lado dela quando a cabeça vira.
        for (usize i = 0; i < n; ++i) if (labels[i] == kPartHairFront && d[i] > edge[i]) shape[kPartFace][i] = 0;
    }
    if (in.traced && in.drawing) {
        // A orelha continua um pouco por baixo da mecha que passa na frente dela: entre o rosto
        // e ela aparecia um rasgo da cor do cabelo de trás quando a cabeça vira.
        std::vector<u8> away(n), noBack(n);
        for (usize i = 0; i < n; ++i) { away[i] = labels[i] != kPartEars; noBack[i] = !(labels[i] == kPartHairBack || labels[i] == kPartBackground || labels[i] >= kPartRoleCount); }
        const std::vector<f32> d = character::trace::inner_distance(away, w, h), edge = character::trace::inner_distance(noBack, w, h);
        std::vector<u8> m(n, 0);
        bool any = false;
        for (usize i = 0; i < n; ++i) if (labels[i] == kPartHairFront && d[i] < 0.14f * r.faceR.x && d[i] < edge[i]) m[i] = 1, any = true;
        if (any) shape[kPartEars] = std::move(m);
    }
    if (in.traced) {
        // O cabelo de trás só continua por baixo da cabeça perto de onde ele aparece:
        // cabelo curto não ganha uma placa até o ombro.
        std::vector<u8> m(n, 0);
        // Atrás da franja e das têmporas também há cabelo: sem ele, o fundo aparecia ali.
        for (usize i = 0; i < n; ++i) m[i] = labels[i] == kPartHairBack || labels[i] == kPartHairFront;
        morph(m, w, h, std::max(2, static_cast<i32>(std::lround(0.45f * r.faceR.x))), true);
        for (usize i = 0; i < n; ++i) {
            const u8 l = labels[i];
            const bool head = in.faceShape[i] || (in.drawing && l == kPartFace) || l == kPartHairFront || l == kPartEars || l == kPartAccessory || l == kPartGlasses;
            m[i] = m[i] && (l == kPartHairBack || (head && static_cast<f32>(i / w) < chinY + 0.1f * r.faceR.y));
        }
        // E por baixo da roupa e do pescoço, até onde o balanço do corpo e o da
        // mecha juntos alcançam: nenhum dos dois abre vão no ombro. Para os lados vai
        // mais longe que para baixo (a ponta da mecha continua onde está).
        std::vector<u8> under(n, 0);
        for (usize i = 0; i < n; ++i) under[i] = labels[i] == kPartHairBack;
        // Só mecha de verdade: o fio do contorno da roupa não vira cabelo.
        const i32 thin = std::max(1, static_cast<i32>(std::lround(0.02f * r.faceR.x)));
        morph(under, w, h, thin, false);
        morph(under, w, h, thin, true);
        {
            const i32 reach = std::max(2, static_cast<i32>(std::lround(0.50f * r.faceR.x)));
            std::vector<u8> wide(n, 0);
            for (i32 y = 0; y < H; ++y) {
                i32 left = -1 - reach, right = W + reach;
                for (i32 x = 0; x < W; ++x) { if (under[c.at(x, y)]) left = x; if (x - left <= reach) wide[c.at(x, y)] = 1; }
                for (i32 x = W; x-- > 0;) { if (under[c.at(x, y)]) right = x; if (right - x <= reach) wide[c.at(x, y)] = 1; }
            }
            morph(under, w, h, std::max(2, static_cast<i32>(std::lround(0.28f * r.faceR.x))), true);
            for (usize i = 0; i < n; ++i) under[i] = under[i] || wide[i];
            // O que é inventado fica longe do contorno do ombro: balançando, não pode
            // sair do outro lado da roupa. Só rente à mecha ele encosta na borda.
            std::vector<u8> open(n, 0), close(n, 0);
            for (usize i = 0; i < n; ++i) { open[i] = labels[i] == kPartBackground || labels[i] == kNone || c.alpha[i] < 0.999f; close[i] = labels[i] == kPartHairBack; }
            morph(close, w, h, thin, false);
            morph(close, w, h, thin + std::max(2, static_cast<i32>(std::lround(0.07f * r.faceR.x))), true);
            {
                // Só para os lados: para baixo a ponta da mecha continua onde está.
                const i32 side = std::max(2, static_cast<i32>(std::lround(0.10f * r.faceR.x)));
                const std::vector<u8> strand = close;
                for (i32 y = 0; y < H; ++y) {
                    i32 left = -1 - side, right = W + side;
                    for (i32 x = 0; x < W; ++x) { if (strand[c.at(x, y)]) left = x; if (x - left <= side) close[c.at(x, y)] = 1; }
                    for (i32 x = W; x-- > 0;) { if (strand[c.at(x, y)]) right = x; if (right - x <= side) close[c.at(x, y)] = 1; }
                }
            }
            morph(open, w, h, std::max(2, static_cast<i32>(std::lround(0.28f * r.faceR.x))), true);
            for (usize i = 0; i < n; ++i) under[i] = under[i] && (close[i] || !open[i]);
        }
        std::vector<u8> behind(n, 0);
        if (in.drawing) {
            // Linha a linha: cabelo dos dois lados do pescoço passa inteiro por trás dele; de um
            // lado só, entra até perto do outro. O recuo de cima, medido também para baixo,
            // abria uma fresta entre a mecha e o pescoço, e o fundo aparecia quando a cabeça vira.
            const i32 least = 2 * thin + 1, reach = static_cast<i32>(0.50f * r.faceR.x), gap = static_cast<i32>(0.28f * r.faceR.x), most = static_cast<i32>(2.4f * r.faceR.x);
            const auto back = [&](i32 x, i32 y, i32 step) {
                for (i32 k = 0; k < least; ++k, x += step) if (x < 0 || x >= W || labels[c.at(x, y)] != kPartHairBack) return false;
                return true;
            };
            for (i32 y = 0; y < H; ++y)
                for (i32 x = 0; x < W;) {
                    const auto skin = [&](i32 q) { const u8 l = labels[c.at(q, y)]; return l == kPartNeck || l == kPartBody; };
                    if (!skin(x)) { ++x; continue; }
                    const i32 from = x;
                    while (x < W && skin(x)) ++x;
                    const i32 wide = x - from;
                    const bool left = back(from - 1, y, -1), right = back(x, y, 1);
                    const i32 in0 = left && right && wide <= most ? wide : std::min(reach, wide - gap);
                    for (i32 k = 0; k < in0; ++k) {
                        if (left) behind[c.at(from + k, y)] = 1;
                        if (right) behind[c.at(x - 1 - k, y)] = 1;
                    }
                }
            for (usize i = 0; i < n; ++i) under[i] = under[i] || behind[i];
        }
        for (usize i = 0; i < n; ++i) if (under[i] && (labels[i] == kPartBody || labels[i] == kPartNeck)) m[i] = 1;
        if (in.drawing) {
            // Atrás da orelha, do brinco, do pescoço e da beirada do rosto há cabelo só até
            // onde ele está mais perto que o fundo: o cabelo inventado rente ao contorno de
            // fora aparecia como uma sobra quando a cabeça vira.
            std::vector<u8> noHair(n), noOpen(n);
            for (usize i = 0; i < n; ++i) {
                noHair[i] = labels[i] != kPartHairBack && labels[i] != kPartHairFront;
                noOpen[i] = !(labels[i] == kPartBackground || labels[i] == kNone || c.alpha[i] < 0.999f);
            }
            const std::vector<f32> dh = character::trace::inner_distance(noHair, w, h), dopen = character::trace::inner_distance(noOpen, w, h);
            const f32 deep = 0.35f * r.faceR.x;
            for (usize i = 0; i < n; ++i) {
                const u8 l = labels[i];
                if ((l == kPartEars || l == kPartAccessory || l == kPartNeck || l == kPartFace) && dopen[i] < deep && dh[i] > dopen[i] && !(behind[i] && dh[i] < 0.5f * deep)) m[i] = 0;
            }
        }
        {
            // Cantos redondos: as faixas e dilatações quadradas deixavam degraus e
            // retângulos na borda do cabelo inventado, que apareciam com o giro.
            const i32 k = std::max(2, static_cast<i32>(std::lround(0.06f * r.faceR.x)));
            std::vector<f32> f(n), g(n);
            for (usize i = 0; i < n; ++i) f[i] = m[i] ? 1.0f : 0.0f;
            for (u32 pass = 0; pass < 2; ++pass) {
                for (i32 y = 0; y < H; ++y) {
                    f32 s = 0.0f;
                    for (i32 x = -k; x < W + k; ++x) {
                        if (x + k < W) s += f[c.at(x + k, y)];
                        if (x - k - 1 >= 0) s -= f[c.at(x - k - 1, y)];
                        if (x >= 0 && x < W) g[c.at(x, y)] = s / static_cast<f32>(2 * k + 1);
                    }
                }
                for (i32 x = 0; x < W; ++x) {
                    f32 s = 0.0f;
                    for (i32 y = -k; y < H + k; ++y) {
                        if (y + k < H) s += g[c.at(x, y + k)];
                        if (y - k - 1 >= 0) s -= g[c.at(x, y - k - 1)];
                        if (y >= 0 && y < H) f[c.at(x, y)] = s / static_cast<f32>(2 * k + 1);
                    }
                }
            }
            for (usize i = 0; i < n; ++i) {
                const u8 l = labels[i];
                const bool allowed = l == kPartHairBack || l == kPartBody || l == kPartNeck || in.faceShape[i] || (in.drawing && l == kPartFace) || l == kPartHairFront || l == kPartEars || l == kPartAccessory || l == kPartGlasses;
                m[i] = l == kPartHairBack || (allowed && f[i] > 0.5f && (m[i] || f[i] > 0.62f)) ? 1 : 0;
            }
        }
        if (in.drawing) {
            // Furo cercado de cabelo por baixo da cabeça e do pescoço: o fundo aparecia por ele.
            std::vector<u8> hole(n);
            for (usize i = 0; i < n; ++i) hole[i] = m[i] ? 0 : 1;
            std::vector<i32> id;
            std::vector<Comp> comps;
            components(hole, w, Box{0, 0, W, H}, false, id, comps);
            std::vector<u8> open(comps.size(), 0);
            for (usize i = 0; i < n; ++i)
                if (id[i] && (labels[i] == kPartBackground || labels[i] == kNone || c.alpha[i] < 0.999f)) open[static_cast<usize>(id[i] - 1)] = 1;
            for (usize i = 0; i < n; ++i) if (id[i] && !open[static_cast<usize>(id[i] - 1)] && static_cast<f32>(comps[static_cast<usize>(id[i] - 1)].n) < 0.5f * r.faceR.x * r.faceR.y) m[i] = 1;
        }
        if (in.drawing) {
            // A barra do cabelo passa por trás do pescoço com a inclinação que tem dos lados, e
            // com o traço do contorno: reta e sem traço, ela aparecia quando a cabeça vira.
            i32 nx0 = W, nx1 = -1, ny0 = H, ny1 = 0;
            for (i32 y = 1; y + 1 < H; ++y) for (i32 x = 1; x + 1 < W; ++x) if (labels[c.at(x, y)] == kPartNeck && m[c.at(x, y)]) { nx0 = std::min(nx0, x); nx1 = std::max(nx1, x); ny0 = std::min(ny0, y); ny1 = std::max(ny1, y); }
            struct Side { bool ok = false; i32 x = 0; f32 y = 0, slope = 0, pen = 0, ink[3] = {0, 0, 0}; };
            const i32 up = static_cast<i32>(0.25f * r.faceR.y);
            const auto hem = [&](i32 x) {   // a última linha de cabelo sobre o fundo nesta coluna
                if (x < 0 || x >= W) return -1;
                for (i32 y = std::min(H - 2, ny1 + up); y > std::max(1, ny0 - up); --y)
                    if (labels[c.at(x, y)] == kPartHairBack && (labels[c.at(x, y + 1)] == kPartBackground || c.alpha[c.at(x, y + 1)] < 0.5f)) return y;
                return -1;
            };
            const auto apart = [&](usize a, usize b) { f32 d = 0.0f; for (u32 k = 0; k < 3; ++k) d = std::max(d, std::fabs(static_cast<f32>(c.rgba[a * 4 + k]) - static_cast<f32>(c.rgba[b * 4 + k]))); return d; };
            const auto look = [&](i32 from, i32 step) {
                Side s;
                const i32 far = std::max(6, static_cast<i32>(0.10f * r.faceR.x));
                for (i32 q = 2; q < far && !s.ok; ++q) {
                    const i32 x = from + step * q, y0 = hem(x), y1 = hem(x + step * far);
                    if (y0 < 0 || y1 < 0 || std::abs(y1 - y0) > 2 * far) continue;
                    s.ok = true; s.x = x; s.y = static_cast<f32>(y0) + 0.5f; s.slope = static_cast<f32>(y1 - y0) / static_cast<f32>(step * far);
                    const i32 most = static_cast<i32>(0.10f * r.faceR.x) + 2;
                    const usize ink = c.at(x, std::max(y0 - 2, 0));
                    i32 t = 2;
                    while (t < most + 2 && y0 - t > 0 && apart(c.at(x, y0 - t), ink) < 40.0f) ++t;
                    if (t <= most && y0 - t - 2 > 0 && apart(c.at(x, y0 - t - 2), ink) >= 40.0f) { s.pen = static_cast<f32>(t) - 0.5f; for (u32 k = 0; k < 3; ++k) s.ink[k] = srgb_to_linear(c.rgba[ink * 4 + k]); }
                }
                return s;
            };
            if (nx1 > nx0) {
                const Side a = look(nx0, -1), b = look(nx1, 1);
                const Side& s = a.ok ? a : b;
                const f32 wide = static_cast<f32>(nx1 - nx0);
                if (s.ok && wide < 1.6f * r.faceR.x && !(a.ok && b.ok && std::fabs(a.y - b.y) > 0.3f * wide)) {
                    hemPen = a.ok && b.ok ? 0.5f * (a.pen + b.pen) : s.pen;
                    for (u32 k = 0; k < 3; ++k) hemInk[k] = s.pen > 0.0f ? s.ink[k] : b.ink[k];
                    hemY.assign(w, -1.0f);
                    for (i32 x = (a.ok ? a.x : nx0) + 1; x < (b.ok ? b.x : nx1 + 1); ++x) {
                        f32 y;
                        if (a.ok && b.ok) {
                            const f32 L = static_cast<f32>(b.x - a.x), t = static_cast<f32>(x - a.x) / L, u = 1.0f - t;
                            y = (1.0f + 2.0f * t) * u * u * a.y + t * u * u * L * a.slope + t * t * (3.0f - 2.0f * t) * b.y - t * t * u * L * b.slope;
                        } else {
                            const f32 d = static_cast<f32>(x - s.x);
                            y = s.y + s.slope * d * (1.0f - 0.5f * std::min(std::fabs(d) / wide, 1.0f));
                        }
                        bool any = false;
                        for (i32 q = std::max(1, static_cast<i32>(y) - up); q < std::min(H - 1, static_cast<i32>(y) + 2 * up); ++q) {
                            const usize i = c.at(x, q);
                            if (labels[i] == kPartHairBack && static_cast<f32>(q) < y) any = true;
                            if (labels[i] != kPartNeck && labels[i] != kPartFace && labels[i] != kPartBody) continue;
                            if (static_cast<f32>(q) >= y) m[i] = 0;
                            else if (m[i] || (a.ok && b.ok)) { m[i] = 1; any = true; }
                        }
                        if (any) hemY[static_cast<usize>(x)] = y;
                    }
                }
            }
        }
        shape[kPartHairBack] = std::move(m);
    } else {
        shape[kPartHairBack] = role_hull({kPartHairBack, kPartSideLocks, kPartFace, kPartHairFront, kPartEars}, -1.0f, static_cast<f32>(h));
    }
    shape[kPartBody] = role_hull({kPartBody}, chinY - 0.2f * r.faceR.y, static_cast<f32>(h));
    {
        std::vector<i32> top(w, H);
        std::vector<u8> seen(w, 0);
        for (i32 x = 0; x < W; ++x) {
            for (i32 y = 0; y < H; ++y)
                if (labels[c.at(x, y)] == kPartBody) { top[x] = y; break; }
            if (top[x] >= H) continue;
            const u8 above = top[x] > 0 ? labels[c.at(x, top[x] - 1)] : kNone;
            seen[x] = above != kPartHairBack && above != kPartSideLocks && above != kPartHairFront ? 1 : 0;
        }
        std::vector<f32> env(w, static_cast<f32>(H));
        for (i32 x = 0; x < W; ++x) {
            if (top[x] >= H) continue;
            if (seen[x]) { env[x] = static_cast<f32>(top[x]); continue; }
            i32 a = x - 1, b = x + 1;
            while (a >= 0 && !seen[a]) --a;
            while (b < W && !seen[b]) ++b;
            if (a >= 0 && b < W) env[x] = static_cast<f32>(top[a]) + (static_cast<f32>(top[b] - top[a])) * static_cast<f32>(x - a) / static_cast<f32>(b - a);
            else if (a >= 0) env[x] = static_cast<f32>(top[a]);
            else if (b < W) env[x] = static_cast<f32>(top[b]);
            else env[x] = static_cast<f32>(top[x]);
        }
        for (i32 y = 0; y < H; ++y)
            for (i32 x = 0; x < W; ++x)
                if (static_cast<f32>(y) < env[x] - 1.0f) shape[kPartBody][c.at(x, y)] = 0;
        if (in.traced) {
            // A gola continua um pouco por baixo do queixo: a cabeça sobe sem abrir vão.
            std::vector<u8> m(n, 0);
            for (usize i = 0; i < n; ++i) {
                m[i] = labels[i] == kPartBody;
                if (labels[i] == kPartFace) shape[kPartBody][i] = 0;
            }
            morph(m, w, h, std::max(2, static_cast<i32>(std::lround(0.16f * r.faceR.y))), true);
            if (in.drawing) {
                // Só onde a cabeça toca a roupa ou o pescoço naquela coluna; ao lado do pescoço,
                // a roupa inventada no ar aparecia como uma ponta quando a cabeça vira.
                for (i32 x = 0; x < W; ++x) {
                    bool rests = false;
                    for (i32 y = H; y-- > 0;) {
                        const u8 l = labels[c.at(x, y)];
                        if (l != kPartFace) rests = l == kPartBody;
                        else if (!rests) m[c.at(x, y)] = 0;
                    }
                }
                // E entra por baixo da beirada do pescoço, que anda com a cabeça.
                std::vector<u8> cloth(n);
                for (usize i = 0; i < n; ++i) cloth[i] = labels[i] == kPartBody;
                morph(cloth, w, h, std::max(2, static_cast<i32>(std::lround(0.10f * r.faceR.y))), true);
                // Nunca acima da quina da gola: ao lado do pescoço isso é fundo.
                usize corner = 0;
                while (corner < n && labels[corner] != kPartBody) ++corner;
                for (usize i = corner + w * 2; i < n; ++i) if (cloth[i] && labels[i] == kPartNeck) shape[kPartBody][i] = 1;
            }
            for (usize i = 0; i < n; ++i) if (m[i] && labels[i] == kPartFace) shape[kPartBody][i] = 1;
        }
    }
    {
        std::vector<u8> m(n, 0);
        for (i32 y = 0; y < H; ++y)
            for (i32 x = 0; x < W; ++x) {
                const f32 fy = y + 0.5f, fx = x + 0.5f;
                m[c.at(x, y)] = std::fabs(fx - in.neckX) < in.neckHalf && fy >= chinY - 0.45f * r.faceR.y && fy <= chinY + 0.15f * r.faceR.y;
            }
        if (in.traced) {
            std::vector<u8> up(n, 0);
            for (usize i = 0; i < n; ++i) up[i] = labels[i] == kPartNeck;
            morph(up, w, h, std::max(2, static_cast<i32>(std::lround(0.22f * r.faceR.y))), true);
            for (usize i = 0; i < n; ++i) if (up[i] && labels[i] == kPartFace) m[i] = 1;
            if (in.drawing) {
                // Escondido pelo queixo ele afina para cima: mais largo, aparecia como um fio de
                // pele do lado de fora da mandíbula quando a cabeça vira.
                f32 half[2] = {}, jaw[2] = {};
                for (u32 s = 0; s < 2; ++s) {
                    const f32 dir = s ? 1.0f : -1.0f;
                    i32 best = -1, row = -1;
                    for (i32 y = 0; y < H; ++y) for (i32 x = 0; x < W; ++x) if (labels[c.at(x, y)] == kPartNeck) if (const i32 off = static_cast<i32>((static_cast<f32>(x) - in.neckX) * dir); off > best) best = off;
                    for (i32 y = 0; y < H && best >= 0; ++y) if (const i32 x = static_cast<i32>(in.neckX + dir * 0.9f * static_cast<f32>(best)); x >= 0 && x < W && labels[c.at(x, y)] == kPartFace) row = y;
                    half[s] = static_cast<f32>(best);
                    jaw[s] = static_cast<f32>(row);
                    // A beirada de verdade logo abaixo do queixo, e a espessura do traço dela.
                    const i32 most = static_cast<i32>(0.10f * r.faceR.x) + 2;
                    const auto apart = [&](usize a, const u8* q) { f32 d = 0.0f; for (u32 k = 0; k < 3; ++k) d = std::max(d, std::fabs(static_cast<f32>(c.rgba[a * 4 + k]) - static_cast<f32>(q[k]))); return d; };
                    for (i32 y = row + 2; row > 0 && y < std::min(H, row + 2 + static_cast<i32>(0.3f * r.faceR.y)); ++y) {
                        i32 edge = -1;
                        for (i32 k = best; k > 0 && edge < 0; --k) if (const i32 x = static_cast<i32>(in.neckX + dir * static_cast<f32>(k)); x >= 0 && x < W && labels[c.at(x, y)] == kPartNeck) edge = k;
                        if (edge < 0) continue;
                        const auto at = [&](i32 k) { return c.at(std::clamp(static_cast<i32>(in.neckX + dir * static_cast<f32>(k)), 0, W - 1), y); };
                        usize ink = at(edge);
                        for (i32 k = 0; k < 3; ++k) if (c.L[at(edge - k)] < c.L[ink]) ink = at(edge - k);
                        if (c.L[ink] > 45.0f) continue;
                        const u8* q = c.rgba + ink * 4;
                        i32 t = 2;
                        while (t < most + 2 && edge - t > 0 && apart(at(edge - t), q) < 40.0f) ++t;
                        if (t > most || edge - t - 2 <= 0 || apart(at(edge - t - 2), q) < 40.0f) continue;
                        // Rente ao queixo a linha ainda mede os dois traços juntos: vale a primeira fina.
                        if (t < 3 || neckPen[s] > 0.0f || static_cast<f32>(t) > std::max(0.07f * r.faceR.x, 4.0f)) continue;
                        neckPen[s] = static_cast<f32>(t) - 0.5f;
                        half[s] = static_cast<f32>(edge);
                        for (u32 k = 0; k < 3; ++k) neckInk[s][k] = srgb_to_linear(q[k]);
                    }
                }
                if (half[0] > 2.0f && half[1] > 2.0f && jaw[0] > 0.0f && jaw[1] > 0.0f)
                    for (i32 y = 0; y < H; ++y) for (i32 x = 0; x < W; ++x) {
                        const usize i = c.at(x, y);
                        const f32 off = static_cast<f32>(x) - in.neckX;
                        const u32 s = off > 0.0f;
                        if (m[i] && labels[i] == kPartFace && std::fabs(off) > half[s] - 0.6f * std::max(jaw[s] - static_cast<f32>(y), 0.0f)) m[i] = 0;
                    }
            }
        }
        shape[kPartNeck] = std::move(m);
    }
    if (!c.hasAlpha) shape[kPartBackground].assign(n, 1);
    for (u32 e = 0; e < 2 && (in.traced || out.glasses); ++e) {
        if (!in.irisFound[e]) continue;
        std::vector<u8> eye = role_hull({kPartEyeWhiteL + e, kPartIrisL + e}, -1.0f, static_cast<f32>(h));
        if (in.traced) {
            // O branco continua atrás da íris inteira (o olhar anda) e a íris
            // continua atrás dos cílios e da franja.
            std::vector<u8> iris(n, 0);
            for (i32 y = 0; y < H; ++y)
                for (i32 x = 0; x < W; ++x)
                    iris[c.at(x, y)] = in_ellipse(x + 0.5f, y + 0.5f, in.iris[e], in.irisR[e]);
            shape[kPartIrisL + e] = std::move(iris);
            shape[kPartEyeWhiteL + e] = std::move(eye);
            continue;
        }
        std::vector<u8> iris(n, 0), white(n, 0);
        for (i32 y = 0; y < H; ++y)
            for (i32 x = 0; x < W; ++x) {
                const usize i = c.at(x, y);
                if (!eye[i]) continue;
                if (in_ellipse(x + 0.5f, y + 0.5f, in.iris[e], in.irisR[e])) iris[i] = 1;
                else white[i] = 1;
            }
        shape[kPartIrisL + e] = std::move(iris);
        shape[kPartEyeWhiteL + e] = std::move(white);
    }
    for (u32 role = 0; role < kPartRoleCount; ++role) {
        if (shape[role].empty()) continue;
        for (i32 y = 0; y < H; ++y)
            for (i32 x = 0; x < W; ++x)
                if (shape[role][c.at(x, y)]) grow(role, x, y);
    }
    struct Seam {
        usize i;
        u8 role;
        f32 a;
    };
    std::vector<Seam> seams;
    {
        const i32 band = std::max(4, static_cast<i32>(std::lround(0.08f * r.faceR.y)));
        const i32 dirs[3][2] = {{0, -1}, {-1, 0}, {1, 0}};
        for (const auto& dv : dirs)
            for (i32 y = 0; y < H; ++y)
                for (i32 x = 0; x < W; ++x) {
                    const u8 l = labels[c.at(x, y)];
                    const i32 px = x + dv[0], py = y + dv[1];
                    if ((l != kPartSideLocks && l != kPartHairFront) || px < 0 || py < 0 || px >= W || py >= H
                        || labels[c.at(px, py)] != kPartHairBack)
                        continue;
                    for (i32 d = 1; d <= band; ++d) {
                        const i32 sx = x + d * dv[0], sy = y + d * dv[1];
                        if (sx < 0 || sy < 0 || sx >= W || sy >= H) break;
                        const usize i = c.at(sx, sy);
                        if (labels[i] != kPartHairBack || c.alpha[i] < 0.999f) break;
                        // Só cabelo (de trás e esta mecha) no pixel: a soma fica exata.
                        const Mix mx = mix_at(labels, w, h, sx, sy);
                        bool hairOnly = true;
                        for (u32 j = 0; j < mx.count; ++j) hairOnly = hairOnly && (mx.role[j] == kPartHairBack || mx.role[j] == l);
                        if (!hairOnly) continue;
                        seams.push_back(Seam{i, l, 1.0f - static_cast<f32>(d) / static_cast<f32>(band + 1)});
                        grow(l, sx, sy);
                    }
                }
    }
    // Quanto a peça de trás continua por baixo da da frente dentro da mesma tinta (passo 13b).
    // Proporcional ao rosto: é o quanto uma anda em relação à outra num giro comum.
    const i32 tuck = std::clamp(static_cast<i32>(std::lround(0.05f * r.faceR.x)), 2, 10);
    if (in.traced && in.drawing)
        for (u32 role = kPartHairBack; role <= kPartLashR; ++role) {
            Box& b = boxes[role];
            if (b.empty()) continue;
            b = Box{std::max(0, b.x0 - tuck), std::max(0, b.y0 - tuck), std::min(W, b.x1 + tuck), std::min(H, b.y1 + tuck)};
        }
    std::array<Layer, kPartRoleCount> layers;
    for (u32 role = 0; role < kPartRoleCount; ++role) {
        Layer& l = layers[role];
        l.box = boxes[role];
        if (l.box.empty()) continue;
        const usize area = static_cast<usize>(l.box.x1 - l.box.x0) * static_cast<usize>(l.box.y1 - l.box.y0);
        l.rgb.assign(area * 3, 0.0f);
        l.a.assign(area, 0.0f);
    }
    // A composição do renderer é em luz LINEAR: o alfa das partes, o recorte da
    // borda e o preenchimento são calculados nela (a soma na GPU dá a imagem).
    auto color = [&](usize i, u32 k) { return srgb_to_linear(c.rgba[i * 4 + k]); };
    for (i32 y = 0; y < H; ++y)
        for (i32 x = 0; x < W; ++x) {
            const usize i = c.at(x, y);
            if (!c.vis[i]) continue;
            const Mix mx = mix_at(labels, w, h, x, y);
            f32 T = 1.0f;
            const f32 alpha = c.alpha[i];
            for (u32 j = mx.count; j-- > 0;) {
                Layer& l = layers[mx.role[j]];
                if (!l.has(x, y)) continue;
                const f32 v = alpha * mx.m[j];
                const f32 a = T > 1e-6f ? std::min(1.0f, v / T) : 0.0f;
                T = std::max(0.0f, T - v);
                const usize o = l.at(x, y);
                l.a[o] = a;
                for (u32 k = 0; k < 3; ++k) l.rgb[o * 3 + k] = color(i, k);
            }
        }
    report(progress, progressCtx, 0.68f);

    // --- 13) Preencher atrás: a parte de trás continua por baixo das da frente.
    const u32 fillOrder[] = {kPartGlasses, kPartEars, kPartIrisL, kPartIrisR, kPartEyeWhiteL, kPartEyeWhiteR, kPartFace, kPartNeck,
                             kPartBody, kPartHairBack, kPartBackground};
    u32 done = 0;
    for (u32 role : fillOrder) {
        ++done;
        if (shape[role].empty()) continue;
        Layer& l = layers[role];
        if (l.box.empty()) continue;
        const i32 bw = l.box.x1 - l.box.x0, bh = l.box.y1 - l.box.y0;
        std::vector<u8> region(static_cast<usize>(bw) * bh, 0), known(static_cast<usize>(bw) * bh, 0);
        std::vector<f32> rgb(static_cast<usize>(bw) * bh * 3, 0.0f);
        std::vector<Mix> mixes(static_cast<usize>(bw) * bh);
        std::vector<u8> drawn(static_cast<usize>(bw) * bh, 0);   // traço inventado: a cor dele vale
        usize regionCount = 0, knownCount = 0;
        // Cabelo de trás quase todo escondido: a cor vem da própria franja.
        bool borrow = false;
        if (role == kPartHairBack && in.traced) {
            usize own = 0, bangs = 0;
            for (usize i = 0; i < n; ++i) { own += labels[i] == kPartHairBack; bangs += labels[i] == kPartHairFront; }
            borrow = own * 4 < bangs;
        }
        for (i32 y = l.box.y0; y < l.box.y1; ++y)
            for (i32 x = l.box.x0; x < l.box.x1; ++x) {
                const usize i = c.at(x, y), o = l.at(x, y);
                const u8 lab = labels[i];
                if ((lab == role || (borrow && lab == kPartHairFront)) && c.vis[i]) {
                    const Mix mx = mix_at(labels, w, h, x, y);
                    const bool pure = mx.count == 1;
                    // Fonte do preenchimento: a cor limpa da parte, sem o traço do
                    // contorno (que borraria por baixo de tudo).
                    // Em foto não há traço: em volta da boca toda pele serve, senão a luz
                    // de um lado do rosto não chega no preenchimento.
                    const bool lipSkin = role == kPartFace && in.traced && !in.drawing && std::fabs(x + 0.5f - r.mouth.x) < 2.2f * r.mouthR.x
                                      && std::fabs(y + 0.5f - r.mouth.y) < 1.6f * r.mouthR.x;
                    const bool source = in.source[i] != 0 || lipSkin;
                    if (pure && source && c.alpha[i] >= 0.999f) {
                        known[o] = 1;
                        ++knownCount;
                        for (u32 k = 0; k < 3; ++k) rgb[o * 3 + k] = color(i, k);
                    }
                }
                if (!shape[role][i] || c.alpha[i] < 0.999f) continue;
                const Mix mx = mix_at(labels, w, h, x, y);
                bool behind = false, inFront = false;
                for (u32 j = 0; j < mx.count; ++j) {
                    if (mx.role[j] < role) behind = true;
                    if (mx.role[j] > role) inFront = true;
                }
                if (behind || !inFront) continue;
                if (role == kPartBody) {
                    bool head = false;
                    for (u32 j = 0; j < mx.count; ++j)
                        head = head || (part_in_head(mx.role[j]) && !(in.traced && (mx.role[j] == kPartHairFront || mx.role[j] == kPartFace)));
                    if (head) continue;
                }
                region[o] = 1;
                mixes[o] = mx;
                ++regionCount;
            }
        if (!regionCount) continue;
        if (!knownCount) {
            // Sem fonte: a cor média do que a parte mostra.
            f64 s[3] = {0, 0, 0};
            f64 wsum = 0;
            for (usize o = 0; o < l.a.size(); ++o) {
                s[0] += l.rgb[o * 3] * l.a[o]; s[1] += l.rgb[o * 3 + 1] * l.a[o]; s[2] += l.rgb[o * 3 + 2] * l.a[o];
                wsum += l.a[o];
            }
            if (wsum <= 0.0) {
                // Olho sem nenhum branco à vista: o branco comum do desenho.
                if (role != kPartEyeWhiteL && role != kPartEyeWhiteR) continue;
                s[0] = s[1] = s[2] = 0.86;
                wsum = 1.0;
            }
            for (usize o = 0; o < region.size(); ++o)
                if (region[o])
                    for (u32 k = 0; k < 3; ++k) rgb[o * 3 + k] = static_cast<f32>(s[k] / wsum);
        } else {
            membrane_fill(rgb, known, region, static_cast<u32>(bw), static_cast<u32>(bh));
            if (role == kPartHairBack) {
                const f32 reach = std::max(4.0f, 0.8f * r.faceR.y);
                for (i32 x = 0; x < bw; ++x) {
                    f32 last[3] = {0, 0, 0};
                    i32 lastY = -1;
                    for (i32 y = 0; y < bh; ++y) {
                        const usize o = static_cast<usize>(y) * static_cast<usize>(bw) + static_cast<usize>(x);
                        if (known[o]) {
                            // Média curta da coluna: a mecha, não o pixel isolado.
                            for (u32 k = 0; k < 3; ++k) last[k] = lastY < 0 ? rgb[o * 3 + k] : 0.6f * last[k] + 0.4f * rgb[o * 3 + k];
                            lastY = y;
                        } else if (region[o] && lastY >= 0) {
                            const f32 wv = 0.7f * std::exp(-static_cast<f32>(y - lastY) / reach);
                            for (u32 k = 0; k < 3; ++k) rgb[o * 3 + k] += wv * (last[k] - rgb[o * 3 + k]);
                        }
                    }
                }
            }
            // O que fica atrás do personagem, do tronco e do cabelo: a rede de
            // preenchimento continua o desenho de verdade perto da borda (não um
            // borrão), só com a própria parte de contexto.
            if (role == kPartBackground) {
                // O cenário atrás do personagem é inventado inteiro pela rede (parede,
                // janela, chão continuam), não um borrão no formato do personagem.
                const usize bn = static_cast<usize>(bw) * static_cast<usize>(bh);
                std::vector<u8> px(bn * 3);
                for (usize i = 0; i < bn * 3; ++i) px[i] = linear_to_srgb8(rgb[i]);
                if (ai::inpaint_rgb(px.data(), static_cast<u32>(bw), static_cast<u32>(bh), known.data(), region.data()))
                    for (usize i = 0; i < bn; ++i)
                        if (region[i])
                            for (u32 k = 0; k < 3; ++k) rgb[i * 3 + k] = srgb_to_linear(px[i * 3 + k]);
            } else if (role == kPartBody || role == kPartNeck || role == kPartHairBack)
                (void)inpaint_fill(rgb, known, region, static_cast<u32>(bw), static_cast<u32>(bh));
            if (role == kPartNeck && (neckPen[0] > 0.0f || neckPen[1] > 0.0f))
                for (i32 y = l.box.y0; y < l.box.y1; ++y)
                    for (u32 s = 0; s < 2; ++s) {
                        if (neckPen[s] <= 0.0f) continue;
                        const i32 step = s ? -1 : 1, from = s ? l.box.x1 - 1 : l.box.x0;
                        i32 x = from;
                        while (x >= l.box.x0 && x < l.box.x1 && !shape[role][c.at(x, y)] && labels[c.at(x, y)] != kPartNeck) x += step;
                        for (i32 k = 0; k <= static_cast<i32>(neckPen[s]) + 1 && x >= l.box.x0 && x < l.box.x1; ++k, x += step) {
                            const usize o = l.at(x, y);
                            if (!region[o]) continue;
                            const f32 a = saturate(neckPen[s] - static_cast<f32>(k));
                            for (u32 q = 0; q < 3; ++q) rgb[o * 3 + q] += a * (neckInk[s][q] - rgb[o * 3 + q]);
                            if (a > 0.5f) drawn[o] = 1;
                        }
                    }
            if (role == kPartHairBack && hemPen > 0.0f)
                for (i32 x = l.box.x0; x < l.box.x1; ++x) {
                    const f32 y1 = hemY[static_cast<usize>(x)];
                    if (y1 < 0.0f) continue;
                    for (i32 y = std::max(l.box.y0, static_cast<i32>(y1 - hemPen) - 1); y < std::min(l.box.y1, static_cast<i32>(y1) + 1); ++y) {
                        const usize o = l.at(x, y);
                        if (!region[o]) continue;
                        const f32 a = saturate(static_cast<f32>(y) + 1.0f - (y1 - hemPen));
                        for (u32 k = 0; k < 3; ++k) rgb[o * 3 + k] += a * (hemInk[k] - rgb[o * 3 + k]);
                        if (a > 0.5f) drawn[o] = 1;
                    }
                }
        }
        if (role == kPartNeck || role == kPartHairBack) {
            std::vector<u8>& s = strokes[role == kPartHairBack];
            s.assign(n, 0);
            for (i32 y = l.box.y0; y < l.box.y1; ++y) for (i32 x = l.box.x0; x < l.box.x1; ++x) s[c.at(x, y)] = drawn[l.at(x, y)];
        }
        // Borda macia do que foi preenchido (até 3 px): sem linha reta quando a
        // parte da frente sai de cima. Só onde a parte de trás estava coberta.
        std::vector<u8> rim(region.size(), 0);
        {
            std::vector<u8> m(region.size(), 0);
            for (usize o = 0; o < region.size(); ++o) m[o] = region[o] || l.a[o] > 0.0f ? 1 : 0;
            for (u32 step = 1; step <= 3; ++step) {
                std::vector<u8> e(m.size(), 0);
                for (i32 y = 0; y < bh; ++y)
                    for (i32 x = 0; x < bw; ++x) {
                        const usize o = static_cast<usize>(y) * static_cast<usize>(bw) + static_cast<usize>(x);
                        if (!m[o]) continue;
                        bool inner = x > 0 && y > 0 && x + 1 < bw && y + 1 < bh;
                        inner = inner && m[o - 1] && m[o + 1] && m[o - static_cast<usize>(bw)] && m[o + static_cast<usize>(bw)];
                        e[o] = inner ? 1 : 0;
                        if (role == kPartNeck && (neckPen[0] > 0.0f || neckPen[1] > 0.0f)) { if (!inner && region[o] && step == 1) rim[o] = 2; }
                        else if (!inner && region[o] && !rim[o] ) rim[o] = role == kPartHairBack && hemPen > 0.0f && hemY[static_cast<usize>(x + l.box.x0)] >= 0.0f ? 4 : static_cast<u8>(step);
                    }
                m.swap(e);
            }
        }
        for (i32 y = l.box.y0; y < l.box.y1; ++y)
            for (i32 x = l.box.x0; x < l.box.x1; ++x) {
                const usize o = l.at(x, y);
                if (!region[o]) continue;
                const usize i = c.at(x, y);
                const Mix& mx = mixes[o];
                f32 mk = 0.0f;
                for (u32 j = 0; j < mx.count; ++j)
                    if (mx.role[j] == role) mk = mx.m[j];
                f32 B[3] = {rgb[o * 3], rgb[o * 3 + 1], rgb[o * 3 + 2]};
                // O cílio de cima fica fora: a tinta dele no rosto aparece quando o olho fecha.
                const bool lid = role == kPartFace && [&] {
                    for (u32 e = 0; e < 2; ++e)
                        if (std::fabs(x + 0.5f - r.eye[e].x) < 1.4f * r.eyeR[e].x && y + 0.5f < r.eye[e].y && y + 0.5f > r.eye[e].y - 2.0f * r.eyeR[e].y) return true;
                    return false;
                }();
                if (in.drawing && mk > 0.0f && !lid && !drawn[o]) {
                    // A cor de trás rente à borda é a que está à vista ali (o traço de baixo
                    // do olho, por exemplo), quando ela explica melhor o pixel que a
                    // preenchida: senão o traço se parte em pontinhos entre as duas peças.
                    f32 N[3] = {0, 0, 0}, near = 0.0f, F[3] = {0, 0, 0}, fn = 0.0f;
                    for (i32 dy = -2; dy <= 2; ++dy)
                        for (i32 dx = -2; dx <= 2; ++dx) {
                            const i32 nx = x + dx, ny = y + dy;
                            if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                            const usize j = c.at(nx, ny);
                            if (mix_at(labels, w, h, nx, ny).count != 1) continue;
                            const bool ours = labels[j] == role;
                            for (u32 k = 0; k < 3; ++k) (ours ? N : F)[k] += color(j, k);
                            (ours ? near : fn) += 1.0f;
                        }
                    if (near > 0.0f && fn > 0.0f) {
                        for (u32 k = 0; k < 3; ++k) { N[k] /= near; F[k] /= fn; }
                        const auto off = [&](const f32* Q) {
                            f32 den = 1e-9f, num = 0.0f, e = 0.0f;
                            for (u32 k = 0; k < 3; ++k) { den += (F[k] - Q[k]) * (F[k] - Q[k]); num += (color(i, k) - Q[k]) * (F[k] - Q[k]); }
                            const f32 t = saturate(num / den);
                            for (u32 k = 0; k < 3; ++k) { const f32 d = color(i, k) - (Q[k] + t * (F[k] - Q[k])); e += d * d; }
                            return e;
                        };
                        if (off(N) < off(B)) for (u32 k = 0; k < 3; ++k) B[k] = N[k];
                    }
                }
                const f32 front = std::max(1.0f - mk, 1e-4f);
                if (mk <= 0.0f && rim[o]) {
                    // Coberta por inteiro em repouso: o alfa da borda não muda a soma.
                    l.a[o] = static_cast<f32>(rim[o]) / 4.0f;
                    if (rim[o] == 4) l.a[o] = std::clamp(hemY[static_cast<usize>(x)] - static_cast<f32>(y), 0.15f, 1.0f);
                    for (u32 k = 0; k < 3; ++k) l.rgb[o * 3 + k] = B[k];
                    continue;
                }
                // Borda: recorte de verdade (como um matte). Com o fundo B
                // preenchido e a cor pura F das partes da frente ao lado, o alfa
                // delas é a posição de C entre B e F; a de trás fica inteira com
                // B (sem fantasma da borda quando a da frente anda).
                if (mk > 0.0f && mx.role[0] == role) {
                    bool frontHas = true;
                    for (u32 j = 1; j < mx.count; ++j) frontHas = frontHas && layers[mx.role[j]].has(x, y);
                    f32 F[3] = {0, 0, 0};
                    f32 fn = 0.0f;
                    for (i32 dy = -2; dy <= 2; ++dy)
                        for (i32 dx = -2; dx <= 2; ++dx) {
                            const i32 nx = x + dx, ny = y + dy;
                            if (nx < 0 || ny < 0 || nx >= W || ny >= H) continue;
                            const u8 nl = labels[c.at(nx, ny)];
                            bool ours = false;
                            for (u32 j = 1; j < mx.count; ++j) ours = ours || nl == mx.role[j];
                            if (!ours || mix_at(labels, w, h, nx, ny).count != 1) continue;
                            for (u32 k = 0; k < 3; ++k) F[k] += color(c.at(nx, ny), k);
                            fn += 1.0f;
                        }
                    f32 den = 0.0f, num = 0.0f;
                    if (fn > 0.0f)
                        for (u32 k = 0; k < 3; ++k) {
                            F[k] /= fn;
                            den += (F[k] - B[k]) * (F[k] - B[k]);
                            num += (color(i, k) - B[k]) * (F[k] - B[k]);
                        }
                    if (frontHas && den > 0.02f) {
                        // O alfa nunca abaixo do que deixa a cor da frente dentro de 0..1
                        // (aí a soma é exata).
                        f32 m = saturate(num / den);
                        for (u32 k = 0; k < 3; ++k) {
                            const f32 C = color(i, k);
                            if (B[k] > 1e-4f) m = std::max(m, (B[k] - C) / B[k]);
                            if (B[k] < 1.0f - 1e-4f) m = std::max(m, (C - B[k]) / (1.0f - B[k]));
                        }
                        m = saturate(m);
                        f32 Fp[3];
                        for (u32 k = 0; k < 3; ++k) Fp[k] = m > 0.0f ? saturate((color(i, k) - (1.0f - m) * B[k]) / m) : 0.0f;
                        // As da frente dividem a cobertura m na proporção delas, mesma cor.
                        f32 T = 1.0f;
                        for (u32 j = mx.count; j-- > 1;) {
                            Layer& f = layers[mx.role[j]];
                            const usize q = f.at(x, y);
                            const f32 v = m * mx.m[j] / std::max(1.0f - mk, 1e-6f);
                            f.a[q] = m < 1.0f / 255.0f ? 0.0f : std::min(1.0f, v / std::max(T, 1e-6f));
                            T = std::max(0.0f, T - v);
                            for (u32 k = 0; k < 3; ++k) f.rgb[q * 3 + k] = Fp[k];
                        }
                        l.a[o] = 1.0f;
                        for (u32 k = 0; k < 3; ++k) l.rgb[o * 3 + k] = B[k];
                        continue;
                    }
                }
                if (mk > 0.0f) {
                    // A parte de trás aparece na borda (peso mk) com a cor de fundo e
                    // a cor das da frente compensa. Sem passar de 0..1: a cor de
                    // fundo chega só até onde a compensação cabe (a soma fica exata).
                    f32 t = 1.0f;
                    const f32 g = mk / front;
                    for (u32 k = 0; k < 3; ++k) {
                        const f32 C = color(i, k), dB = B[k] - C;
                        if (std::fabs(dB) < 1e-6f) continue;
                        const f32 limit = dB > 0.0f ? C / (g * dB) : (C - 1.0f) / (g * dB);
                        t = std::min(t, std::max(0.0f, limit));
                    }
                    for (u32 k = 0; k < 3; ++k) B[k] = color(i, k) + t * (B[k] - color(i, k));
                }
                l.a[o] = 1.0f;
                for (u32 k = 0; k < 3; ++k) l.rgb[o * 3 + k] = B[k];
                if (mk <= 0.0f) continue;
                for (u32 j = 0; j < mx.count; ++j) {
                    if (mx.role[j] <= role) continue;
                    Layer& f = layers[mx.role[j]];
                    if (!f.has(x, y)) continue;
                    const usize q = f.at(x, y);
                    for (u32 k = 0; k < 3; ++k) {
                        const f32 C = color(i, k);
                        f.rgb[q * 3 + k] = saturate(C - (mk / front) * (B[k] - C));
                    }
                }
            }
        report(progress, progressCtx, 0.68f + 0.27f * static_cast<f32>(done) / static_cast<f32>(std::size(fillOrder)));
    }

    for (const Seam& sm : seams) {
        Layer& f = layers[sm.role];
        const i32 x = static_cast<i32>(sm.i % w), y = static_cast<i32>(sm.i / w);
        if (!f.has(x, y)) continue;
        const usize o = f.at(x, y);
        if (f.a[o] >= sm.a) continue;
        f.a[o] = sm.a;
        for (u32 k = 0; k < 3; ++k) f.rgb[o * 3 + k] = color(sm.i, k);
        // Por baixo, o cabelo de trás inteiro com a mesma cor.
        Layer& b = layers[kPartHairBack];
        if (b.has(x, y)) {
            const usize q = b.at(x, y);
            b.a[q] = 1.0f;
            for (u32 k = 0; k < 3; ++k) b.rgb[q * 3 + k] = color(sm.i, k);
        }
    }

    // Abertura de cada olho (branco + íris na coluna do meio): a pálpebra desce
    // do topo dela até a linha de baixo.
    for (u32 e = 0; e < 2; ++e) {
        const Vec2 ce = r.eye[e], s = Vec2{std::max(r.eyeR[e].x, 0.5f), std::max(r.eyeR[e].y, 0.5f)};
        const Box b = box_of(ce.x - 0.35f * s.x, ce.y - 1.5f * s.y, ce.x + 0.35f * s.x + 1, ce.y + 1.5f * s.y + 1, w, h);
        i32 top = H, low = -1;
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const u8 l = labels[c.at(x, y)];
                if (l == kPartEyeWhiteL + e || l == kPartIrisL + e) { top = std::min(top, y); low = std::max(low, y + 1); }
            }
        if (low > top && low - top >= 2)
            out.lid[e] = Vec2{std::clamp((static_cast<f32>(top) - ce.y) / s.y, -1.5f, 0.5f),
                              std::clamp((static_cast<f32>(low) - ce.y) / s.y, -0.5f, 1.5f)};
    }

    // Pele nas peças do rosto: a peça do olho, da íris, dos cílios, da sobrancelha e
    // do nariz leva um pedaço de pele em volta, que anda com ela (olhar, piscar,
    // sobrancelha) e mostrava o retângulo da peça. Onde a peça mostra a mesma cor
    // que o rosto preenchido por baixo, essa pele passa para o rosto: a imagem
    // parada é a mesma (a soma não muda) e a peça fica só com o desenho.
    {
        const Layer& face = layers[kPartFace];
        // O traço dos cílios inteiro fica na peça dos cílios: o pedaço dele que caiu
        // na íris (ou no branco) andava com o olhar e abria risquinhos na linha.
        // Junta na peça da frente sem mudar a soma.
        for (u32 e = 0; e < 2; ++e) {
            Layer& lash = layers[kPartLashL + e];
            if (lash.box.empty()) continue;
            const i32 lw = lash.box.x1 - lash.box.x0;
            std::vector<i32> top(static_cast<usize>(lw), -1), bot(static_cast<usize>(lw), -1);
            // Só o traço conta (a pele que a peça leva junto não).
            const Layer& skinL = layers[kPartFace];
            auto ink = [&](i32 x, i32 y) {
                const usize o = lash.at(x, y);
                if (lash.a[o] < 0.5f) return false;
                if (!skinL.has(x, y)) return true;
                const usize fo = skinL.at(x, y);
                f32 d = 0.0f;
                for (u32 k = 0; k < 3; ++k)
                    d = std::max(d, std::fabs(static_cast<f32>(linear_to_srgb8(lash.rgb[o * 3 + k])) - static_cast<f32>(linear_to_srgb8(skinL.rgb[fo * 3 + k]))));
                return d > 34.0f;
            };
            for (i32 x = lash.box.x0; x < lash.box.x1; ++x)
                for (i32 y = lash.box.y0; y < lash.box.y1; ++y)
                    if (ink(x, y)) {
                        const usize u = static_cast<usize>(x - lash.box.x0);
                        if (top[u] < 0) top[u] = y;
                        bot[u] = y;
                    }
            // Colunas sem traço no meio: o vão entre as vizinhas.
            i32 last = -1;
            for (i32 u = 0; u < lw; ++u) {
                if (top[static_cast<usize>(u)] < 0) continue;
                if (last >= 0 && u - last > 1)
                    for (i32 v = last + 1; v < u; ++v) {
                        const f32 t = static_cast<f32>(v - last) / static_cast<f32>(u - last);
                        top[static_cast<usize>(v)] = static_cast<i32>(std::lround(top[static_cast<usize>(last)] + t * (top[static_cast<usize>(u)] - top[static_cast<usize>(last)])));
                        bot[static_cast<usize>(v)] = static_cast<i32>(std::lround(bot[static_cast<usize>(last)] + t * (bot[static_cast<usize>(u)] - bot[static_cast<usize>(last)])));
                    }
                last = u;
            }
            // Só um traço fino: uma linha grossa demais não é cílio, é a íris.
            const i32 thick = std::max(3, static_cast<i32>(std::lround(0.9f * r.eyeR[e].y)));
            for (u32 src : {kPartIrisL + e, kPartEyeWhiteL + e}) {
                Layer& b = layers[src];
                if (b.box.empty()) continue;
                for (i32 x = std::max(b.box.x0, lash.box.x0); x < std::min(b.box.x1, lash.box.x1); ++x) {
                    const usize u = static_cast<usize>(x - lash.box.x0);
                    if (top[u] < 0 || bot[u] - top[u] > thick) continue;
                    for (i32 y = std::max(b.box.y0, top[u] - 1); y <= std::min(b.box.y1 - 1, bot[u] + 1); ++y) {
                        if (y < lash.box.y0 || y >= lash.box.y1) continue;
                        const usize bo = b.at(x, y), lo = lash.at(x, y);
                        const f32 ab = b.a[bo], al = lash.a[lo];
                        if (ab <= 0.0f) continue;
                        const f32 an = al + (1.0f - al) * ab;
                        for (u32 k = 0; k < 3; ++k)
                            lash.rgb[lo * 3 + k] = (lash.rgb[lo * 3 + k] * al + (1.0f - al) * ab * b.rgb[bo * 3 + k]) / an;
                        lash.a[lo] = an;
                        b.a[bo] = 0.0f;
                    }
                }
            }
        }
        // A íris leva junto o branco em volta dela: esse branco passa para a peça do
        // branco (que não anda com o olhar), senão ele escorrega para fora do olho.
        for (u32 e = 0; e < 2; ++e) {
            Layer& l = layers[kPartIrisL + e];
            Layer& wl = layers[kPartEyeWhiteL + e];
            if (l.box.empty() || wl.box.empty()) continue;
            for (i32 y = l.box.y0; y < l.box.y1; ++y)
                for (i32 x = l.box.x0; x < l.box.x1; ++x) {
                    const usize o = l.at(x, y);
                    const f32 af = l.a[o];
                    if (af <= 0.0f || !wl.has(x, y)) continue;
                    const usize wo = wl.at(x, y);
                    if (wl.a[wo] < 0.999f) continue;
                    f32 d = 0.0f;
                    for (u32 k = 0; k < 3; ++k)
                        d = std::max(d, std::fabs(static_cast<f32>(linear_to_srgb8(l.rgb[o * 3 + k])) - static_cast<f32>(linear_to_srgb8(wl.rgb[wo * 3 + k]))));
                    const f32 keep = sstep(14.0f, 34.0f, d);
                    if (keep >= 1.0f) continue;
                    const f32 moved = af * (1.0f - keep), rest = 1.0f - af * keep;
                    for (u32 k = 0; k < 3; ++k)
                        wl.rgb[wo * 3 + k] = rest > 1e-5f ? (l.rgb[o * 3 + k] * moved + wl.rgb[wo * 3 + k] * (1.0f - af)) / rest : wl.rgb[wo * 3 + k];
                    l.a[o] = af * keep;
                }
        }
        // O branco do olho não entra (branco rosado parece pele, e ele aparecia por
        // cima da pálpebra fechada); da íris só sai o que está fora do olho.
        const u32 feats[] = {kPartIrisL, kPartIrisR, kPartLashL, kPartLashR, kPartBrowL, kPartBrowR, kPartNose};
        for (u32 role : feats) {
            Layer& l = layers[role];
            if (l.box.empty() || face.box.empty()) continue;
            for (i32 y = l.box.y0; y < l.box.y1; ++y)
                for (i32 x = l.box.x0; x < l.box.x1; ++x) {
                    const usize o = l.at(x, y);
                    const f32 af = l.a[o];
                    if (af <= 0.0f || !face.has(x, y)) continue;
                    if (role == kPartIrisL || role == kPartIrisR) {
                        const u32 e = role - kPartIrisL;
                        const Vec2 s{std::max(r.eyeR[e].x, 0.5f), std::max(r.eyeR[e].y, 0.5f)};
                        const f32 ex = (x + 0.5f - r.eye[e].x) / s.x, ey = (y + 0.5f - r.eye[e].y) / s.y;
                        if (ex * ex + ey * ey < 1.1f) continue;
                    }
                    const usize fo = face.at(x, y);
                    if (face.a[fo] < 0.999f) continue;
                    // Nada entre o rosto e a peça neste pixel.
                    bool clear = true;
                    for (u32 mid = kPartFace + 1; mid < role && clear; ++mid) {
                        const Layer& m = layers[mid];
                        clear = !m.has(x, y) || m.a[m.at(x, y)] <= 0.0f;
                    }
                    if (!clear) continue;
                    f32 d = 0.0f;
                    for (u32 k = 0; k < 3; ++k)
                        d = std::max(d, std::fabs(static_cast<f32>(linear_to_srgb8(l.rgb[o * 3 + k])) - static_cast<f32>(linear_to_srgb8(face.rgb[fo * 3 + k]))));
                    const f32 keep = sstep(14.0f, 34.0f, d);
                    if (keep >= 1.0f) continue;
                    const f32 moved = af * (1.0f - keep), rest = 1.0f - af * keep;
                    Layer& fm = layers[kPartFace];
                    for (u32 k = 0; k < 3; ++k)
                        fm.rgb[fo * 3 + k] = rest > 1e-5f ? (l.rgb[o * 3 + k] * moved + fm.rgb[fo * 3 + k] * (1.0f - af)) / rest : fm.rgb[fo * 3 + k];
                    l.a[o] = af * keep;
                }
        }
    }

    if (in.traced && in.drawing && lids) {
        for (u32 e = 0; e < 2; ++e) out.eye[e] = split_eye(c, labels, layers, r, e, held);
        // O olho atrás do cabelo já está pronto: o preenchimento comum não mexe mais ali.
        for (u32 e = 0; e < 2; ++e)
            if (const Box& b = layers[kPartLashL + e].box; out.eye[e].ok())
                for (i32 y = b.y0; y < b.y1; ++y) for (i32 x = b.x0; x < b.x1; ++x) if (labels[c.at(x, y)] == kPartHairFront && !held[c.at(x, y)]) held[c.at(x, y)] = 255;
    }

    // A linha dos cílios e a sobrancelha continuam por baixo da mecha que passa
    // na frente delas: a franja anda com outra profundidade e, sem isso, abria um
    // risco de pele no meio do traço ao virar a cabeça.
    for (u32 role : {kPartLashL, kPartLashR, kPartBrowL, kPartBrowR}) {
        Layer& l = layers[role];
        if (l.box.empty()) continue;
        const u32 e = (role == kPartLashL || role == kPartBrowL) ? 0u : 1u;
        if ((role == kPartLashL || role == kPartLashR) && out.eye[e].ok()) continue;   // o split_eye já continuou o cílio
        const i32 gap = std::max(3, static_cast<i32>(std::lround(1.2f * r.eyeR[e].x)));
        const i32 tail = std::max(2, static_cast<i32>(std::lround(0.18f * r.eyeR[e].x)));
        auto covered = [&](i32 x, i32 y) {
            const u8 lab = labels[c.at(x, y)];
            if (lab != kPartHairFront && lab != kPartSideLocks && lab != kPartAccessory) return false;
            const Layer& f = layers[lab];
            return f.has(x, y) && f.a[f.at(x, y)] >= 0.999f;
        };
        if (role >= kPartBrowL && brows[e].ok()) {
            // A sobrancelha medida: atrás da mecha ela segue o arco, com a mesma grossura.
            const BrowArc& b = brows[e];
            for (i32 y = l.box.y0; y < l.box.y1; ++y)
                for (i32 x = std::max(l.box.x0, b.x0); x < std::min(l.box.x1, b.x0 + static_cast<i32>(b.top.size())); ++x) {
                    const usize k = static_cast<usize>(x - b.x0), o = l.at(x, y);
                    const f32 in1 = std::min(static_cast<f32>(y + 1), b.bot[k]) - std::max(static_cast<f32>(y), b.top[k]);
                    const u8 lab = labels[c.at(x, y)];
                    if (in1 <= 0.0f || l.a[o] >= 0.999f || (lab != kPartHairFront && lab != kPartSideLocks) || !layers[lab].has(x, y)) continue;
                    // A beirada da mecha por cima dela vale inteira: a soma continua sendo a imagem.
                    if (f32& a = layers[lab].a[layers[lab].at(x, y)]; a < 0.999f) { a = 1.0f; for (u32 q = 0; q < 3; ++q) layers[lab].rgb[layers[lab].at(x, y) * 3 + q] = color(c.at(x, y), q); }
                    l.a[o] = std::max(l.a[o], std::min(in1, 1.0f));
                    for (u32 q = 0; q < 3; ++q) l.rgb[o * 3 + q] = srgb_to_linear(static_cast<u8>(b.ink[q]));
                }
            // O pixel dividido entre ela e a mecha fica só com a mecha; por baixo, a cor limpa.
            for (i32 y = std::max(l.box.y0, 2); y < std::min(l.box.y1, H - 2); ++y)
                for (i32 x = std::max(l.box.x0, 2); x < std::min(l.box.x1, W - 2); ++x) {
                    const usize i = c.at(x, y), o = l.at(x, y);
                    Layer& hair = layers[kPartHairFront];
                    if (l.a[o] <= 0.0f || !hair.has(x, y)) continue;
                    // Entre ela e a pele é a beirada dela mesma.
                    f32 t = 0.0f, full = 1e-3f, off = 0.0f;
                    for (u32 q = 0; q < 3; ++q) { const f32 d = b.ink[q] - b.skin[q]; t += (c.rgba[i * 4 + q] - b.skin[q]) * d; full += d * d; }
                    t = saturate(t / full);
                    for (u32 q = 0; q < 3; ++q) off = std::max(off, std::fabs(c.rgba[i * 4 + q] - b.skin[q] - t * (b.ink[q] - b.skin[q])));
                    if (off <= 20.0f) {
                        if (labels[i] == kPartBrowL + e && hair.a[hair.at(x, y)] > 0.0f) { hair.a[hair.at(x, y)] = 0.0f; l.a[o] = c.alpha[i]; for (u32 q = 0; q < 3; ++q) l.rgb[o * 3 + q] = color(i, q); }
                        continue;
                    }
                    bool lock = false;
                    for (i32 dy = -1; dy <= 1 && !lock; ++dy) for (i32 dx = -1; dx <= 1 && !lock; ++dx) lock = labels[c.at(x + dx, y + dy)] == kPartHairFront;
                    if (!lock) continue;
                    f32& a = hair.a[hair.at(x, y)];
                    if (a < 0.999f) { a = 1.0f; for (u32 q = 0; q < 3; ++q) hair.rgb[hair.at(x, y) * 3 + q] = color(i, q); }
                    const i32 k = x - b.x0;
                    const bool in1 = k >= 0 && k < static_cast<i32>(b.top.size());
                    l.a[o] = in1 ? saturate(std::min(static_cast<f32>(y + 1), b.bot[static_cast<usize>(k)]) - std::max(static_cast<f32>(y), b.top[static_cast<usize>(k)])) : 0.0f;
                    for (u32 q = 0; q < 3; ++q) l.rgb[o * 3 + q] = srgb_to_linear(static_cast<u8>(b.ink[q]));
                }
            continue;
        }
        std::vector<f32> a0(l.a), rgb0(l.rgb);
        for (i32 y = l.box.y0; y < l.box.y1; ++y)
            for (i32 x = l.box.x0; x < l.box.x1; ++x) {
                const usize o = l.at(x, y);
                if (a0[o] > 0.0f || !covered(x, y)) continue;
                // O traço mais perto de cada lado, só com cabelo no caminho.
                i32 xl = x - 1, xr = x + 1;
                while (xl >= l.box.x0 && x - xl <= gap && a0[l.at(xl, y)] < 0.5f && covered(xl, y)) --xl;
                while (xr < l.box.x1 && xr - x <= gap && a0[l.at(xr, y)] < 0.5f && covered(xr, y)) ++xr;
                const bool hasL = xl >= l.box.x0 && x - xl <= gap && a0[l.at(xl, y)] >= 0.5f;
                const bool hasR = xr < l.box.x1 && xr - x <= gap && a0[l.at(xr, y)] >= 0.5f;
                if (!hasL && !hasR) continue;
                f32 a = 0.0f, col[3] = {0, 0, 0};
                // A cor vem de um pouco adiante: o pixel rente à mecha já tem a dela misturada.
                const auto past = [&](i32 from, i32 step) {
                    if ((role == kPartLashL || role == kPartLashR) && out.eye[e].ok())
                        for (i32 q = 3; q > 0; --q) if (const i32 ax = from + step * q; ax >= l.box.x0 && ax < l.box.x1 && a0[l.at(ax, y)] >= 0.99f && !covered(ax, y)) return l.at(ax, y);
                    return l.at(from, y);
                };
                if (hasL && hasR) {
                    const usize ol = past(xl, -1), orr = past(xr, 1);
                    const f32 t = static_cast<f32>(x - xl) / static_cast<f32>(xr - xl);
                    a = std::min(a0[ol], a0[orr]);
                    for (u32 k = 0; k < 3; ++k) col[k] = rgb0[ol * 3 + k] + t * (rgb0[orr * 3 + k] - rgb0[ol * 3 + k]);
                } else {
                    const i32 d = hasL ? x - xl : xr - x;
                    if (d > tail) continue;
                    const usize os = hasL ? past(xl, -1) : past(xr, 1);
                    a = a0[os] * (1.0f - static_cast<f32>(d) / static_cast<f32>(tail + 1));
                    for (u32 k = 0; k < 3; ++k) col[k] = rgb0[os * 3 + k];
                }
                l.a[o] = a;
                for (u32 k = 0; k < 3; ++k) l.rgb[o * 3 + k] = col[k];
            }
    }

    // --- 13b) A divisa entre duas peças que corta a MESMA tinta: qualquer giro reamostra as
    // duas bordas, elas ficam meio transparentes no mesmo lugar e a peça clara de baixo
    // riscava o traço. A de trás continua por baixo da da frente, com a tinta da imagem.
    if (in.traced && in.drawing) {
        std::vector<u8> top(n, kNone);
        for (u32 role = 0; role < kPartRoleCount; ++role) {
            const Layer& l = layers[role];
            for (i32 y = l.box.y0; y < l.box.y1; ++y)
                for (i32 x = l.box.x0; x < l.box.x1; ++x)
                    if (l.a[l.at(x, y)] > 0.004f) top[c.at(x, y)] = static_cast<u8>(role);
        }
        const auto apart = [&](usize a, usize b) {
            i32 d = 0;
            for (u32 k = 0; k < 3; ++k) d = std::max(d, std::abs(static_cast<i32>(c.rgba[a * 4 + k]) - static_cast<i32>(c.rgba[b * 4 + k])));
            return d;
        };
        const auto eyes = [&](i32 x, i32 y) {
            for (u32 e = 0; e < 2; ++e) {
                const f32 ex = (x + 0.5f - r.eye[e].x) / std::max(r.eyeR[e].x, 0.5f), ey = (y + 0.5f - r.eye[e].y) / std::max(r.eyeR[e].y, 0.5f);
                if (ex * ex + ey * ey < 2.6f) return true;
            }
            return false;
        };
        for (u32 role = kPartHairBack; role <= kPartLashR; ++role) {
            Layer& b = layers[role];
            if (b.box.empty()) continue;
            std::vector<std::pair<usize, u8>> under;
            std::vector<u8> seen(n, 0);
            std::vector<usize> line, next;
            for (i32 y = b.box.y0; y < b.box.y1; ++y)
                for (i32 x = b.box.x0; x < b.box.x1; ++x)
                    if (top[c.at(x, y)] == role && b.a[b.at(x, y)] > 0.5f) line.push_back(c.at(x, y));
            for (i32 step = 0; step < tuck && !line.empty(); ++step) {
                next.clear();
                for (const usize i : line) {
                    const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                    for (i32 ny = std::max(0, y - 1); ny <= std::min(H - 1, y + 1); ++ny)
                        for (i32 nx = std::max(0, x - 1); nx <= std::min(W - 1, x + 1); ++nx) {
                            const usize j = c.at(nx, ny);
                            if (seen[j] || top[j] >= kPartRoleCount || top[j] <= role || c.alpha[j] < 0.999f || !b.has(nx, ny)) continue;
                            // O olho fecha e sai dali: o rosto com a tinta do cílio ficaria à vista.
                            if (role < kPartEyeWhiteL && (top[j] <= kPartLashR ? top[j] >= kPartEyeWhiteL : eyes(nx, ny))) continue;
                            // Nem a sobrancelha clara, que sobe e desce.
                            if (role < kPartBrowL && (top[j] == kPartBrowL || top[j] == kPartBrowR)) continue;
                            // O olhar anda e a pálpebra desce: o que é da íris ou do cílio, gravado no
                            // branco (ou fundo na íris), ficaria parado no lugar antigo.
                            if ((role == kPartEyeWhiteL || role == kPartEyeWhiteR) && top[j] >= kPartIrisL && top[j] <= kPartLashR) continue;
                            if ((role == kPartIrisL || role == kPartIrisR) && step >= 2 && top[j] >= kPartLashL && top[j] <= kPartLashR) continue;
                            if (held[j] && role >= kPartEyeWhiteL && role <= kPartLashR) continue;
                            // O cílio em peça já continua por baixo da mecha; o contorno dela não é dele.
                            if (step >= 1 && (role == kPartLashL || role == kPartLashR) && out.eye[role - kPartLashL].ok()) continue;
                            // Entre as peças grandes cada traço já é de uma só: basta a borda. Mais que isso
                            // deixava um toco do traço do outro para trás. As duas partes do cabelo, cortadas
                            // no meio da mesma mecha, continuam uma por baixo da outra.
                            if (step >= 2 && role <= kPartEars && !(role == kPartHairBack && top[j] == kPartHairFront)) continue;
                            if (apart(i, j) > 20) continue;
                            seen[j] = 1;
                            next.push_back(j);
                            under.emplace_back(j, top[j]);
                        }
                }
                line.swap(next);
            }
            for (const auto& [i, upto] : under) {
                const i32 x = static_cast<i32>(i % w), y = static_cast<i32>(i / w);
                b.a[b.at(x, y)] = 1.0f;
                const bool hidden = layers[upto].a[layers[upto].at(x, y)] >= 0.999f;
                // As que estão entre as duas, escondidas ali, também: senão elas é que riscam. Com
                // todas na cor do pixel, a soma em repouso continua sendo ele.
                for (u32 q = role; q <= upto; ++q) {
                    Layer& l = layers[q];
                    if (!l.has(x, y) || l.a[l.at(x, y)] <= 0.0f) continue;
                    if (hidden && held[i] && q != role && q != upto && q >= kPartEyeWhiteL && q <= kPartLashR) continue;
                    if (hidden && q != role && q != upto && (q == kPartLashL || q == kPartLashR) && out.eye[q - kPartLashL].ok()) continue;   // ele desce: levaria a cor da mecha
                    for (u32 k = 0; k < 3; ++k) l.rgb[l.at(x, y) * 3 + k] = color(i, k);
                }
            }
        }
    }

    // --- 14) Saída: RGBA8 de alfa reto, recortado no que a parte tem.
    for (u32 role = 0; role < kPartRoleCount; ++role) {
        const Layer& l = layers[role];
        if (l.box.empty()) continue;
        Box b{W, H, 0, 0};
        for (i32 y = l.box.y0; y < l.box.y1; ++y)
            for (i32 x = l.box.x0; x < l.box.x1; ++x)
                if (l.a[l.at(x, y)] * 255.0f >= 0.5f) {
                    b.x0 = std::min(b.x0, x); b.y0 = std::min(b.y0, y);
                    b.x1 = std::max(b.x1, x + 1); b.y1 = std::max(b.y1, y + 1);
                }
        if (b.empty()) continue;
        Part p;
        p.role = role;
        p.x0 = static_cast<u32>(b.x0);
        p.y0 = static_cast<u32>(b.y0);
        p.w = static_cast<u32>(b.x1 - b.x0);
        p.h = static_cast<u32>(b.y1 - b.y0);
        p.rgba.assign(static_cast<usize>(p.w) * p.h * 4, 0);
        for (i32 y = b.y0; y < b.y1; ++y)
            for (i32 x = b.x0; x < b.x1; ++x) {
                const usize o = l.at(x, y);
                u8* dst = &p.rgba[(static_cast<usize>(y - b.y0) * p.w + static_cast<usize>(x - b.x0)) * 4];
                const f32 a = saturate(l.a[o]);
                const u8 a8 = static_cast<u8>(std::lround(a * 255.0f));
                if (!a8) continue;
                for (u32 k = 0; k < 3; ++k) dst[k] = linear_to_srgb8(l.rgb[o * 3 + k]);
                dst[3] = a8;
            }
        if (p.role == kPartMouth) {
            out.mouth = measure_mouth(p, in.mouthOpen, in.mouthL, in.mouthR);
            // Boca fechada de desenho, mesmo com lábio pintado, fala pelo traço.
            if (in.drawing && out.mouth.kind == kMouthLips) out.mouth.kind = kMouthLine;
            if (in.drawing && out.mouth.kind == kMouthDrawnOpen)
                for (const Part& q : out.parts) if (q.role == kPartFace) out.mouth.cut = measure_open_mouth(p, q);
        }
        out.parts.push_back(std::move(p));
    }
    if (in.traced && in.drawing) for (const u32 role : {kPartMouth, kPartNose, kPartBrowL, kPartBrowR}) lift_halo(rgba, w, role, out);
    if (in.traced && in.drawing) {
        // As bordas de todas as peças grandes, sobre cada uma que pode aparecer atrás delas.
        constexpr u32 pairs[][2] = {{kPartHairFront, kPartFace}, {kPartHairFront, kPartEars}, {kPartHairFront, kPartHairBack}, {kPartHairFront, kPartBackground}, {kPartSideLocks, kPartFace},
            {kPartSideLocks, kPartBody}, {kPartSideLocks, kPartBackground}, {kPartEars, kPartFace}, {kPartEars, kPartHairBack}, {kPartEars, kPartBackground}, {kPartFace, kPartNeck}, {kPartFace, kPartBody},
            {kPartFace, kPartHairBack}, {kPartFace, kPartBackground}, {kPartNeck, kPartBody}, {kPartNeck, kPartHairBack}, {kPartNeck, kPartBackground}, {kPartBody, kPartHairBack}, {kPartBody, kPartBackground}, {kPartHairBack, kPartBackground}};
        for (const auto& q : pairs) lift_halo(rgba, w, q[0], out, true, q[1], q[1] == kPartNeck ? &strokes[0] : q[1] == kPartHairBack ? &strokes[1] : nullptr);
    }
    if (in.traced && in.drawing) for (const u32 q : {kPartFace, kPartBrowL, kPartBrowR, kPartEars}) clean_hidden(out, q, kPartHairFront);
    if (!in.hairBrow.empty()) lift_hair_brows(in.hairBrow, w, r.faceR.x, out);
    out.drawing = in.drawing;
    out.labels = std::move(labels);
    for (u8& l : out.labels)
        if (l >= kPartRoleCount) l = kNone;
    report(progress, progressCtx, 1.0f);
    return !out.parts.empty();
}

} // namespace

bool build_parts(const u8* rgba, u32 w, u32 h, const Anchors& anchors, PartLabels& in, PartSet& out, SplitProgress progress, void* progressCtx) {
    if (!in.traced || !in.drawing) return build_parts_with(rgba, w, h, anchors, in, out, false, progress, progressCtx);
    // Se um dos olhos não deixa medir as pálpebras (lente escura, botão, olho tapado), o rosto
    // volta inteiro ao caminho antigo: nada do preparo fica na imagem e os dois piscam igual.
    struct Share { SplitProgress to; void* ctx; f32 from, size; } share{progress, progressCtx, 0.0f, 0.6f};
    const auto part = [](void* ctx, f32 v) { const Share& s = *static_cast<Share*>(ctx); report(s.to, s.ctx, s.from + s.size * v); };
    PartLabels kept = in;
    const bool built = build_parts_with(rgba, w, h, anchors, in, out, true, part, &share);
    if (!built || (out.eye[0].ok() && out.eye[1].ok())) { report(progress, progressCtx, 1.0f); return built; }
    in = std::move(kept);
    share.from = 0.6f;
    share.size = 0.4f;
    return build_parts_with(rgba, w, h, anchors, in, out, false, part, &share);
}

void composite_parts(const PartSet& set, std::vector<f32>& pm) {
    const usize n = static_cast<usize>(set.width) * set.height;
    pm.assign(n * 4, 0.0f);
    for (const Part& p : set.parts)
        for (u32 y = 0; y < p.h; ++y)
            for (u32 x = 0; x < p.w; ++x) {
                const u8* s = &p.rgba[(static_cast<usize>(y) * p.w + x) * 4];
                if (!s[3]) continue;
                const u32 gx = p.x0 + x, gy = p.y0 + y;
                if (gx >= set.width || gy >= set.height) continue;
                f32* d = &pm[(static_cast<usize>(gy) * set.width + gx) * 4];
                const f32 a = static_cast<f32>(s[3]) / 255.0f;
                for (u32 k = 0; k < 3; ++k) d[k] = srgb_to_linear(s[k]) * a + d[k] * (1.0f - a);
                d[3] = a + d[3] * (1.0f - a);
            }
}

// =============================================================================
//  Movimento
// =============================================================================

namespace {

/// Raio do olho e as linhas de abertura (topo da abertura e linha de baixo, em
/// px de repouso) a partir do formato medido `lid` (frações do raio y).
struct EyeOpen {
    Vec2 c, s;
    f32 top, low;
};
EyeOpen eye_open(const Rig& r, u32 eye, Vec2 lid) noexcept {
    EyeOpen o;
    o.c = r.eye[eye & 1u];
    o.s = Vec2{std::max(r.eyeR[eye & 1u].x, 0.5f), std::max(r.eyeR[eye & 1u].y, 0.5f)};
    o.top = o.c.y + lid.x * o.s.y;
    o.low = o.c.y + std::max(lid.y, lid.x + 0.1f) * o.s.y;
    return o;
}

/// Quanto a pálpebra desce na coluna `x` (fechamento k): mais no meio, nada nos cantos.
f32 lid_drop(const EyeOpen& o, f32 k, f32 x) noexcept {
    if (!(k > 0.0f)) return 0.0f;
    const f32 u = (x - o.c.x) / (1.1f * o.s.x);
    const f32 core = 1.0f - 0.45f * std::min(u * u, 1.0f);
    const f32 fade = 1.0f - sstep(1.9f, 2.6f, std::fabs(u));   // o rabo do delineado desce junto
    return std::min(k, 1.0f) * (o.low - o.top) * core * fade;
}

/// Olho arregalado (abertura > 1): a linha de baixo fica e o resto sobe.
f32 eye_wide_y(const EyeOpen& o, f32 open, f32 y) noexcept {
    return open > 1.0f ? o.low + (y - o.low) * (1.0f + 0.5f * std::min(open - 1.0f, 0.5f)) : y;
}

f32 eye_mean_y(const Rig& r) noexcept { return 0.5f * (r.eye[0].y + r.eye[1].y); }

/// A superfície do cabelo: uma cúpula lisa que encosta na do rosto no contorno
/// dele, sem o nariz nem as órbitas (a mecha reta continua reta ao virar).
f32 hair_depth(const Rig& r, Vec2 p) noexcept {
    const Vec2 e{(p.x - r.face.x) / std::max(r.faceR.x, 1.0f), (p.y - r.face.y) / std::max(r.faceR.y, 1.0f)};
    const f32 rho = e.length();
    return rho < 1.0f ? 1.0f - rho * rho : -0.4f * (1.0f - std::exp(-5.0f * (rho - 1.0f)));
}

/// 0 na cabeça → 1 no ombro: a mecha comprida da frente solta-se da cabeça aos poucos.
/// Cabelo da cabeça (franja, topo, presilhas): o alto anda pouco e a ponta anda
/// mais, numa curva só — a mecha entorta para um lado, sem fazer "S".
f32 crown_depth(const Rig& r, Vec2 p) noexcept {
    const f32 top = std::min(r.hairTop.y, r.face.y - r.faceR.y), eyeY = eye_mean_y(r);
    const f32 v = saturate((p.y - top) / std::max(eyeY - top, 1.0f));
    const f32 dx = (p.x - r.face.x) / std::max(r.faceR.x, 1.0f), d2 = dx * dx;
    return (0.22f + 0.60f * v * v) / (1.0f + 3.0f * d2 * d2);
}
/// Limite suave: perto de zero é o próprio ângulo; nunca passa de `limit`.
f32 soft_angle(f32 a, f32 limitDegrees) noexcept {
    const f32 l = limitDegrees * kDeg2Rad;
    return l * std::tanh(a / l);
}
/// Quanto o cabelo gira com a cabeça: inteiro até a bochecha, nada no ombro.
f32 hair_tilt(const Rig& r, Vec2 p) noexcept { return 1.0f - sstep(r.face.y + 0.3f * r.faceR.y, r.neck.y + 0.9f * r.faceR.y, p.y); }
/// O fundo em volta da cabeça vai com ela e para aos poucos: nunca abre vão
/// atrás do cabelo. Nas bordas da imagem ele não sai do lugar.
f32 backdrop_weight(const Rig& r, Vec2 p) noexcept {
    const Vec2 e{(p.x - r.face.x) / std::max(r.faceR.x, 1.0f), (p.y - r.face.y) / std::max(1.15f * r.faceR.y, 1.0f)};
    const f32 edge = std::min({p.x, r.width - p.x, p.y, r.height - p.y});
    return (1.0f - sstep(1.5f, 3.4f, e.length())) * sstep(0.0f, 0.6f * r.faceR.x, edge);
}
/// Seno do giro: igual ao ângulo no uso normal, para de crescer depois de 30°.
f32 turn_sine(f32 angle) noexcept {
    const f32 s = std::sin(angle), a = std::fabs(s);
    return a <= 0.5f ? s : std::copysign(0.5f + 0.12f * std::tanh((a - 0.5f) / 0.12f), s);
}
/// O tronco é um cilindro: o meio do peito anda, os ombros ficam (a silhueta não
/// abre vão) e o pé não sai do chão. A cabeça inteira vai junto com o meio dele.
f32 torso_shift(const Rig& r, Vec2 p) noexcept {
    const f32 half = std::max(1.9f * r.faceR.x, 1.0f), u = (p.x - r.neck.x) / half;
    const f32 dome = std::fabs(u) < 1.0f ? (1.0f - u * u) * (1.0f - u * u) : 0.0f;
    const f32 up = 1.0f - sstep(r.neck.y - 0.35f * r.faceR.y, r.neck.y + 0.25f * r.faceR.y, p.y);
    const f32 feet = 1.0f - 0.85f * sstep(r.neck.y + 2.0f * r.faceR.y, std::max(r.height, r.neck.y + 2.5f * r.faceR.y), p.y);
    return half * (up + (1.0f - up) * dome * feet);
}
f32 below(const Rig& r, Vec2 p) noexcept { return sstep(r.neck.y - 0.15f * r.faceR.y, r.neck.y + 0.8f * r.faceR.y, p.y); }

/// Deslocamento do ponto `q` (repouso `p`) ao virar e acenar.
Vec2 turn_shift(const Rig& r, const Pose& pose, u32 role, f32 depth, Vec2 p, Vec2 q) noexcept {
    const f32 turn = turn_sine(pose.turn), nod = turn_sine(pose.nod), eyeY = eye_mean_y(r), top = r.face.y - r.faceR.y;
    const Vec2 e{(q.x - r.face.x) / std::max(r.faceR.x, 1.0f), (q.y - r.face.y) / std::max(r.faceR.y, 1.0f)};
    const f32 rho = e.length(), drop = below(r, q);
    const f32 far = turn < 0.0f ? -e.x : e.x;   // + = o lado que se afasta
    f32 z = 0.0f, head = 1.0f, torso = 1.0f;
    switch (role) {
        case kPartFace: case kPartEyeWhiteL: case kPartEyeWhiteR: case kPartIrisL: case kPartIrisR: case kPartLashL:
        case kPartLashR: case kPartBrowL: case kPartBrowR: case kPartNose: case kPartMouth:
            // Cúpula do rosto: o contorno também anda (queixo e bochecha de perto);
            // a bochecha que se afasta encolhe.
            z = depth_at(r, q) + 0.25f * std::min(rho * rho, 1.0f) + depth - 0.25f * sstep(0.55f, 1.0f, far) * sstep(-0.8f, 0.1f, e.y);
            break;
        case kPartGlasses:
            // A armação abraça o rosto: solta na frente, presa nas têmporas.
            z = hair_depth(r, Vec2{q.x, eyeY}) + 0.4f * depth + 0.2f;
            break;
        case kPartHairFront: case kPartAccessory: case kPartHairBack: case kPartSideLocks: {
            // Uma superfície só para a frente e para trás: onde as duas partes se
            // encostam o número é o mesmo, e a mecha não racha. Sobre a testa ela está
            // à frente do rosto; dos lados passa para trás da cabeça.
            const bool front = role == kPartHairFront || role == kPartAccessory;
            const f32 behind = sstep(top, top + 0.6f * r.faceR.y, q.y) * sstep(1.0f, 1.55f, std::fabs(e.x));
            f32 surface = crown_depth(r, q) + 0.17f * sstep(top - 0.3f * r.faceR.y, eyeY, q.y) * sstep(1.05f, 0.6f, std::fabs(e.x));
            if (front) surface += depth * sstep(top, eyeY, q.y) * sstep(1.05f, 0.75f, std::fabs(e.x));
            z = (surface * (1.0f - behind) + (front ? -0.25f : std::min(depth, 0.0f)) * behind) * (1.0f - drop);
            if (front) {
                // A mecha que desce sobre o rosto, da sobrancelha para baixo, está
                // deitada na pele: anda com ela. Com outra profundidade ela se
                // descolava dos olhos e abria riscos no traço dos cílios.
                const f32 onFace = sstep(eyeY - 0.55f * r.faceR.y, eyeY - 0.15f * r.faceR.y, q.y) * (1.0f - sstep(0.85f, 1.15f, std::fabs(e.x)));
                const f32 skin = depth_at(r, q) + 0.25f * std::min(rho * rho, 1.0f);
                z += (skin - z) * onFace;
            }
            head = 1.0f - drop;
            break;
        }
        // A orelha de perto vem para a frente; a de longe some atrás do rosto.
        case kPartEars: z = depth + 0.10f - 0.12f * sstep(0.0f, 0.6f, far) + 0.12f * sstep(0.0f, 0.6f, -far); break;
        case kPartNeck: {
            const f32 up = 1.0f - sstep(r.neck.y - 0.1f * r.faceR.y, r.neck.y + 0.35f * r.faceR.y, q.y);
            z = 0.12f * up;
            head = up;
            break;
        }
        case kPartBackground: {
            const f32 w = backdrop_weight(r, p);
            z = crown_depth(r, q) * w * (1.0f - drop);
            head = w * (1.0f - drop);
            torso = w;
            break;
        }
        default: head = 0.0f; break;
    }
    return Vec2{turn * ((0.62f * z + 0.06f * head) * r.faceR.x + 0.15f * torso * torso_shift(r, q)),
                nod * (0.60f * z + 0.05f * head) * r.faceR.y};
}

} // namespace

f32 lid_line(const Rig& rig, u32 eye, f32 k, f32 x, Vec2 lid) noexcept {
    // Espelho de shaders/effects/face_rig_part.frag (lid_line).
    const EyeOpen o = eye_open(rig, eye, lid);
    const f32 u = (x - o.c.x) / (1.1f * o.s.x);
    const f32 uu = std::min(u * u, 1.0f);
    // Topo da abertura em arco (cantos mais baixos) descendo até a linha de baixo.
    const f32 arc = o.top + (o.c.y - o.top) * 0.8f * uu - 0.15f * o.s.y;
    const f32 lowArc = o.low - (o.low - o.c.y) * 0.3f * uu;
    return arc + saturate(k) * (lowArc - arc);
}

f32 lid_tilt(const Rig& r, u32 eye, f32 brow, f32 open) noexcept {
    return 0.24f * r.eyeR[eye & 1u].y * saturate(-brow) * saturate(open);
}

f32 hair_hang(const Rig& r, u32 role, Vec2 p) noexcept {
    const bool front = role == kPartHairFront || role == kPartAccessory;
    if (!front && role != kPartHairBack && role != kPartSideLocks) return 0.0f;
    const f32 root = r.face.y - 0.6f * r.faceR.y, tip = std::max(r.neck.y + 1.2f * r.faceR.y, root + 1.0f);
    const f32 t = saturate((p.y - root) / (tip - root)), back = t * t * (3.0f - 2.0f * t) * 0.6f + 0.4f * t;
    if (!front) return back;
    // A franja balança a partir da raiz dela; dos lados da cabeça ela é a mesma mecha de trás.
    const f32 eyeY = eye_mean_y(r), side = sstep(0.65f, 1.0f, std::fabs(p.x - r.face.x) / std::max(r.faceR.x, 1.0f));
    const f32 bangs = sstep(r.hairTop.y + 0.35f * std::max(eyeY - r.eyeR[0].y - r.hairTop.y, 1.0f), eyeY, p.y);
    return bangs + side * (back - bangs);
}

/// Quanto o cabelo anda no ponto de repouso `p` (px).
static Vec2 hair_flow(const Rig& r, u32 role, const HairMotion& m, Vec2 p) noexcept {
    const f32 rx = std::max(r.faceR.x, 1.0f), ry = std::max(r.faceR.y, 1.0f);
    const f32 hang = hair_hang(r, role, p);
    if (!(hang > 0.0f)) return Vec2{};
    // A franja (sobre o rosto) balança menos e nunca atravessa o rosto; o cabelo
    // comprido pode ir mais longe. O enfeite só acompanha a mecha ao lado dele.
    const bool front = role == kPartHairFront || role == kPartAccessory;
    const f32 across = (p.x - r.face.x) / rx;
    const f32 k = front ? std::max(below(r, p), sstep(0.65f, 1.0f, std::fabs(across))) : 1.0f;
    const f32 gain = role == kPartAccessory ? k : 0.45f + 0.55f * k;
    // Comprimento desde a raiz, em raios do rosto: diz o elo e o atraso da onda.
    const f32 along = std::max((p.y - (r.face.y - 0.6f * ry)) / ry, 0.0f);
    const f32 at = std::min(along * 0.75f, static_cast<f32>(kHairLinks - 1));
    const u32 l = std::min(static_cast<u32>(at), kHairLinks - 2);
    Vec2 d = (m.link[l] + (m.link[l + 1] - m.link[l]) * (at - static_cast<f32>(l))) * gain;
    // Perto do limite o cabelo endurece em vez de bater; puxado pela mão, vai mais longe.
    const f32 cap = (0.15f + 0.40f * k) * (1.0f + 0.5f * saturate(m.pull)) * rx, len = d.length(), soft = 0.6f * cap;
    if (len > soft) d = d * ((soft + (cap - soft) * std::tanh((len - soft) / (cap - soft))) / len);
    if (m.wind > 0.0f) {
        // Onda que desce pela mecha; mechas vizinhas vão quase juntas, as distantes não.
        constexpr f64 kTau = 6.283185307179586;
        const auto wave = [&](f64 period, f32 down, f32 side) {
            return std::sin(static_cast<f32>(std::fmod(m.seconds / period, 1.0) * kTau) - down * along + side * across);
        };
        const f32 reach = 1.0f + 0.7f * saturate((along - 2.8f) / 2.2f);
        const f32 sway = m.wind * rx * gain * reach * (0.20f * wave(2.9, 1.25f, 0.8f) + 0.11f * wave(4.7, 0.8f, -0.6f));
        // Ao abrir para fora a ponta também sobe, como num pêndulo.
        d += Vec2{sway, -0.35f * sway * clampf(across, -1.0f, 1.0f)};
    }
    return d * hang;
}

Vec2 part_displace(const Rig& r, const Pose& pose, u32 role, f32 depth, const HairMotion& swing, Vec2 lid, Vec2 p) noexcept {
    Vec2 q = p;
    // 1) O próprio movimento da parte.
    switch (role) {
        case kPartIrisL: case kPartIrisR: {
            const Vec2 er = r.eyeR[role - kPartIrisL];
            q.x += clampf(pose.gaze.x, -1.0f, 1.0f) * kGazeReachX * er.x;
            q.y += clampf(pose.gaze.y, -1.0f, 1.0f) * kGazeReachY * er.y;
            q.y = eye_wide_y(eye_open(r, role - kPartIrisL, lid), pose.eyeOpen[role - kPartIrisL], q.y);
            break;
        }
        case kPartFace: case kPartMouth: q.y += mouth_dy(r, saturate(pose.mouthOpen), pose.smile, q); break;
        case kPartBrowL: case kPartBrowR: {
            // A sobrancelha anda inteira; brava, a ponta de dentro desce mais.
            const u32 e = role - kPartBrowL;
            const f32 b = clampf(pose.brow[e], -1.0f, 1.0f), reach = clampf(1.0f * r.eyeR[e].y, 0.10f * r.faceR.y, 0.16f * r.faceR.y);
            const f32 inner = clampf((e ? -1.0f : 1.0f) * (q.x - r.eye[e].x) / std::max(r.eyeR[e].x, 0.5f), -1.3f, 1.3f);
            q.y -= b * reach * (b < 0.0f ? 0.62f + 0.48f * inner : 1.0f);
            break;
        }
        case kPartEyeWhiteL: case kPartEyeWhiteR: {
            const u32 e = role - kPartEyeWhiteL;
            q.y = eye_wide_y(eye_open(r, e, lid), pose.eyeOpen[e], q.y);
            break;
        }
        case kPartLashL: case kPartLashR: {
            // Fechando, a linha dos cílios desce até a de baixo e achata (o rabo
            // do delineado deita junto, sem ficar um "^" no canto).
            const u32 e = role - kPartLashL;
            const f32 k = 1.0f - saturate(pose.eyeOpen[e]);
            if (k > 0.0f) {
                const EyeOpen o = eye_open(r, e, lid);
                const f32 u = (q.x - o.c.x) / (1.1f * o.s.x);
                const f32 arc = o.top + (o.c.y - o.top) * 0.8f * std::min(u * u, 1.0f);
                q.y = arc + (q.y - arc) * (1.0f - 0.7f * k) + lid_drop(o, k, q.x);
            } else {
                q.y = eye_wide_y(eye_open(r, e, lid), pose.eyeOpen[e], q.y);
            }
            // Sobrancelha brava puxa a pálpebra: o canto de dentro desce, o de fora sobe.
            q.y += lid_tilt(r, e, pose.brow[e], pose.eyeOpen[e]) * clampf((e ? -1.0f : 1.0f) * (q.x - r.eye[e].x) / std::max(r.eyeR[e].x, 0.5f), -1.2f, 1.0f);
            break;
        }
        case kPartArmLeft: case kPartArmRight: case kPartLegLeft: case kPartLegRight: q = limb_displace(r, pose, role - kPartArmLeft, q); break;
        default: break;
    }
    // 2) Virar/acenar: a cabeça é um volume. A superfície do rosto, a franja, as
    // orelhas e o cabelo de trás têm cada um a sua profundidade, e o tronco
    // acompanha com menos giro — nada fica chapado.
    if (pose.turn != 0.0f || pose.nod != 0.0f) q += turn_shift(r, pose, role, depth, p, q);
    // 3) Inclinar: a cabeça gira em volta do pescoço; o cabelo comprido menos.
    if (pose.tilt != 0.0f) {
        // O eixo é a base do pescoço: o queixo anda junto e o pescoço dobra,
        // inteiro com a cabeça no queixo e parado na gola.
        const f32 tilt = soft_angle(pose.tilt, 13.0f);
        const Vec2 base{r.neck.x, r.neck.y + 0.35f * r.faceR.y};
        f32 wt = 0.0f;
        if (part_is_hair(role) || role == kPartAccessory) wt = hair_tilt(r, q);
        else if (part_in_head(role)) wt = 1.0f;
        else if (role == kPartNeck) wt = 1.0f - sstep(r.neck.y - 0.05f * r.faceR.y, base.y, q.y);
        else if (role == kPartBackground) wt = hair_tilt(r, q) * backdrop_weight(r, p);
        if (wt > 0.0f) q = base + rot(q - base, tilt * wt);
    }
    // 4) Cabelo: a ponta fica para trás do movimento da cabeça e a onda desce por ela.
    if ((part_is_hair(role) || role == kPartAccessory) && !swing.still()) q += hair_flow(r, role, swing, p);
    if (role == kPartBackground) {
        if (pose.sway != 0.0f) {
            const Vec2 pivot{r.neck.x, r.height};
            q += (pivot + rot(q - pivot, soft_angle(pose.sway, 6.0f)) - q) * backdrop_weight(r, p);
        }
        return std::isfinite(q.x) && std::isfinite(q.y) ? q : p;
    }
    // Cabelo cortado pela borda de cima da imagem: ali ele não desce (abriria vão).
    if (part_is_hair(role) && r.hairTop.y < 0.06f * r.faceR.y && q.y > p.y)
        q.y = p.y + (q.y - p.y) * sstep(0.0f, 0.5f * r.faceR.y, p.y);
    // 5) Corpo: o boneco inteiro balança em volta da base e respira.
    if (pose.sway != 0.0f) {
        const Vec2 pivot{r.neck.x, r.height};
        Vec2 d = pivot + rot(q - pivot, soft_angle(pose.sway, 6.0f)) - q;
        // O peito cortado pela borda de baixo só desliza de lado: subir ou
        // descer ali abriria um vão na base da imagem.
        d.y *= sstep(r.height, r.neck.y + 0.2f * r.faceR.y, q.y);
        q += d;
    }
    if (pose.breath != 0.0f) q.y -= pose.breath * r.faceR.y * sstep(r.height, r.neck.y + 0.4f * r.faceR.y, q.y);
    if (!std::isfinite(q.x) || !std::isfinite(q.y)) return p;
    return q;
}

Vec2 head_drive(const Rig& r, const Pose& pose) noexcept {
    Pose head = pose;
    head.eyeOpen[0] = head.eyeOpen[1] = 1.0f;
    head.mouthOpen = 0.0f;
    head.smile = 0.0f;
    head.brow[0] = head.brow[1] = 0.0f;
    const Vec2 root{r.face.x, r.face.y - 0.6f * r.faceR.y};
    return part_displace(r, head, kPartHairFront, 0.0f, HairMotion{}, Vec2{-0.6f, 0.7f}, root) - root;
}

} // namespace aurea::face_rig
