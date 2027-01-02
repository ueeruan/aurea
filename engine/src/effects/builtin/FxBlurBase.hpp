// =============================================================================
//  Base dos lotes Desfoque (FxBlur.cpp, FxBlur2.cpp): preparar a cor na forma
//  medida, desfoque de p caixas e acabamento comum (fx115_blur.frag).
// =============================================================================
#pragma once
#include "Fx115Base.hpp"

namespace aurea::builtin::fxblur {
using namespace ae26;
using namespace fx115;

enum BlurMode : u32 { kPrepare = 1, kFinish, kLine, kMedian };
enum BlurKind : u32 { kKindTone = 0, kKindChroma, kKindSoft };
enum Form : u32 { kPremult = 0, kStraight, kOpaque };

inline constexpr const char* kOpacityItems[] = {"Tudo opaco", "Normal", "Como pré-multiplicado"};
inline constexpr const char* kFilterItems[] = {"Caixa", "Triângulo", "Gauss"};
inline constexpr const char* kEdgeItems[] = {"Transparente", "Repetir", "Refletir"};

/// Menu de opacidade → forma da cor no shader.
inline u32 form_of(u32 opacity) noexcept { return opacity == 0 ? kOpaque : (opacity == 1 ? kPremult : kStraight); }
inline void set_channel(Vec4& v, u32 c, f32 x) noexcept { (c == 0 ? v.x : c == 1 ? v.y : c == 2 ? v.z : v.w) = x; }
inline f32 sgn(f64 v) noexcept { return v > 0.0 ? 1.0f : (v < 0.0 ? -1.0f : 0.0f); }

// --- Núcleo de p caixas --------------------------------------------------------
/// Meias-larguras das `p` caixas para o raio inteiro `n` (o resto vai para as últimas).
inline std::array<u32, 3> box_halves(u32 n, u32 p) noexcept {
    std::array<u32, 3> h{};
    for (u32 i = 0; i < p; ++i) h[i] = n / p + (i >= p - n % p ? 1u : 0u);
    return h;
}
/// Núcleo inteiro (inteiro, centro em 0) de caixas ímpares seguidas.
inline std::vector<f64> boxes_full(const std::array<u32, 3>& h, u32 p) {
    std::vector<f64> k{1.0};
    for (u32 i = 0; i < p; ++i) {
        if (!h[i]) continue;
        const u32 len = 2 * h[i] + 1;
        std::vector<f64> next(k.size() + len - 1, 0.0);
        for (usize a = 0; a < k.size(); ++a)
            for (u32 b = 0; b < len; ++b) next[a + b] += k[a] / len;
        k.swap(next);
    }
    return k;
}
/// Metade direita do núcleo de raio fracionário `r` (mistura dos dois inteiros).
inline std::vector<f64> filter_kernel(f64 r, u32 p) {
    const u32 n = static_cast<u32>(r);
    const f64 f = r - n;
    std::vector<f64> a = boxes_full(box_halves(n, p), p);
    if (f >= 1e-3) {
        const std::vector<f64> b = boxes_full(box_halves(n + 1, p), p);
        const usize pad = (b.size() - a.size()) / 2;
        std::vector<f64> m(b.size(), 0.0);
        for (usize i = 0; i < b.size(); ++i)
            m[i] = b[i] * f + (i >= pad && i - pad < a.size() ? a[i - pad] * (1.0 - f) : 0.0);
        a.swap(m);
    }
    return std::vector<f64>(a.begin() + static_cast<std::ptrdiff_t>(a.size() / 2), a.end());
}

/// Os passes de um eixo. Um núcleo só quando cabe num passe; senão uma caixa por
/// passe (a caixa que cresce com a fração vira uma caixa fracionária, o mesmo
/// núcleo). Falso = precisa reduzir a imagem antes.
inline constexpr u32 kOnePass = 250;  // meia-largura máxima de um passe (kTaps pares)
inline constexpr f32 kBoxPass = 199;  // meia-largura máxima de uma caixa fracionária (half_box)
inline bool axis_passes(f64 r, u32 p, std::vector<std::vector<f64>>& out) {
    out.clear();
    if (!(r > 1e-4)) return true;
    const u32 n = static_cast<u32>(r);
    if (n + 1 <= kOnePass) { out.push_back(filter_kernel(r, p)); return true; }
    const f64 f = r - n;
    const std::array<u32, 3> a = box_halves(n, p), b = box_halves(n + 1, p);
    for (u32 i = 0; i < p; ++i) {
        const f32 w = static_cast<f32>(a[i]) + (b[i] != a[i] && f >= 1e-3 ? static_cast<f32>(f) : 0.0f);
        if (w + 1.0f > kBoxPass) return false;
        if (w > 0.0f) out.push_back(half_box(w));
    }
    return true;
}

class FxBlur : public Fx115 {
public:
    using Fx115::Fx115;

protected:
    ShaderId main_shader() const noexcept override { return ShaderId::effects_fx115_blur_frag; }

    /// Entrada → cor codificada na forma pedida (1 luma nos três canais, 2 croma + luma).
    static Status prepare(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, u32 form, u32 shape,
                          LayerImage& out) {
        AeUniforms u = ae_uniforms(e, in);
        u.p[0].x = static_cast<f32>(kPrepare);
        u.p[1] = Vec4{static_cast<f32>(form), static_cast<f32>(shape), 0, 0};
        return ae_pass(ctx, in, u, ShaderId::effects_fx115_blur_frag, "blur-prepare", CommonSampler::LinearClamp, out);
    }
    /// Desfoque de `p` caixas, raios em texels. Reduz a imagem quando o núcleo
    /// não cabe (ou passa do teto da prévia); o acabamento lê com interpolação.
    static Status box_blur(EffectBuildContext& ctx, const LayerImage& in, f64 rx, f64 ry, u32 p, LayerImage& out) {
        out = in;
        if (!(rx > 1e-4) && !(ry > 1e-4)) return OkStatus;
        // Acima de 72 texels o resultado é tão liso que a imagem pela metade dá o mesmo, com um quarto dos pixels
        // e metade das leituras.
        const f64 cap = quality(ctx) < 0.99f ? 48.0 : 72.0;
        std::vector<std::vector<f64>> px, py;
        LayerImage src = in;
        for (u32 i = 0; i < 8; ++i) {
            // Na qualidade cheia só reduz por economia quando a metade é exata: lado ímpar deslocaria a imagem.
            const bool exact = quality(ctx) < 0.99f || ((src.width | src.height) & 1u) == 0;
            const bool fits = axis_passes(rx, p, px) && axis_passes(ry, p, py) && (std::max(rx, ry) <= cap || !exact);
            if (fits || src.width <= 8 || src.height <= 8) break;
            LayerImage half;
            if (Status s = half_size(ctx, src, "blur-half", half); !s.ok()) return s;
            src = half;
            // Uma caixa de meia-largura r cobre 2r + 1 texels: na metade do tamanho, o "+ 1" vale dois. Sem descontar,
            // p caixas somariam p texels a mais e o desfoque sairia mais largo.
            const f64 extra = 0.25 * std::max(p, 1u);
            rx = rx > extra * 4.0 ? rx * 0.5 - extra : rx * 0.5;
            ry = ry > extra * 4.0 ? ry * 0.5 - extra : ry * 0.5;
        }
        if (!axis_passes(rx, p, px)) axis_passes(std::min<f64>(rx, kOnePass - 1), p, px);
        if (!axis_passes(ry, p, py)) axis_passes(std::min<f64>(ry, kOnePass - 1), p, py);
        LayerImage cur = src;
        for (const auto& k : px) {
            LayerImage next;
            if (Status s = kernel(ctx, cur, false, k, k, kBlur, 0, "blur-x", next); !s.ok()) return s;
            cur = next;
        }
        for (const auto& k : py) {
            LayerImage next;
            if (Status s = kernel(ctx, cur, true, k, k, kBlur, 0, "blur-y", next); !s.ok()) return s;
            cur = next;
        }
        out = cur;
        return OkStatus;
    }
    /// Fonte (decodificada de novo) + até 4 imagens; `u` já traz o resto.
    static Status finish(EffectBuildContext& ctx, const LayerImage& in, AeUniforms u, std::initializer_list<const LayerImage*> t,
                         const char* name, LayerImage& out) {
        u.p[0].x = static_cast<f32>(kFinish);
        PassTexture tex[5];
        tex[0] = PassTexture{in.texture, {}, CommonSampler::LinearClamp};
        u32 i = 1;
        for (const LayerImage* img : t) if (i < 5) tex[i++] = PassTexture{img->texture, {}, CommonSampler::LinearClamp};
        for (; i < 5; ++i) tex[i] = tex[i - 1];
        out = in;
        out.texture = ctx.texture(name, in.width, in.height);
        return ctx.fullscreen_pass(name, PassStage::Effects, out.texture, ShaderId::effects_fx115_blur_frag, tex, 5, &u,
                                   sizeof(u)) == kInvalidIndex ? Status{Errc::PipelineCompileFailed} : OkStatus;
    }
    /// Tom comum: ganho e clarear por canal, mistura com o original; alfa em p[3].
    static void tone(AeUniforms& u, u32 form, Vec4 gain, Vec4 offset, f32 mix, Vec4 alpha) noexcept {
        u.p[1] = Vec4{static_cast<f32>(kKindTone), static_cast<f32>(form), mix, 1.0f};
        u.c[0] = gain;
        u.c[1] = offset;
        u.p[3] = alpha;
    }
    static f32 rel(const EffectEval& e, u32 i) noexcept { return std::max(fin(e.f(i), 1.0f), 0.0f); }
    static void add_rel(ParameterRegistry& p, const char* id, const char* label, f32 def = 1.0f) {
        p.add_float(id, label, def, 0.0f, 4.0f, kAnim);
        p.typed_range(0.0f, 32767.0f);
    }
    static void add_scale(ParameterRegistry& p, const char* id, const char* label) {
        p.add_float(id, label, 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(0.0f, 32767.0f);
    }
    static void add_offset(ParameterRegistry& p, const char* id, const char* label, f32 lo = -8.0f, f32 hi = 2.0f) {
        p.add_float(id, label, 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(lo, hi);
    }
    static void add_mix(ParameterRegistry& p) { p.add_float("mix_with_source", "Misturar com o original", 0.0f, 0.0f, 1.0f, kAnim); }
    static void add_radius(ParameterRegistry& p, const char* id, const char* label, f32 def) {
        p.add_float(id, label, def, 0.0f, 300.0f, kPx, "px");
        p.typed_range(0.0f, 32767.0f);
    }
    static f32 margin(f32 px) noexcept { return std::clamp(fin(px, 0.0f) + 2.0f, 0.0f, 2002.0f); }
    /// Largura da camada (px) para os raios que crescem com ela.
    static f32 layer_width(const EffectEval& e) noexcept {
        return e.placement && e.placement->layerWidth ? static_cast<f32>(e.placement->layerWidth) : 1920.0f;
    }
};

} // namespace aurea::builtin::fxblur
