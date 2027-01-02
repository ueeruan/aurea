// =============================================================================
//  Lote "Desfoque" (parte 2): DetailSharpen, EdgeAwareBlur, GrainRemove,
//  Deband, TransformMotionBlur e PrismDefocus.
//
//  Especificação por COMPORTAMENTO: a saída medida no After Effects em imagens
//  de teste (degraus, ruído cinza em várias escalas, pontos 5x5 para ver o
//  núcleo, faixas de 1 nível), um parâmetro por vez. Modelos e medições em
//  build/reference/sapphire-2026.5/LOTE_BLUR2.md. Nenhum código, shader ou
//  tabela de terceiros: as contas são do Aurea (shaders/effects/fx115_blur2.frag).
//
//  Regras medidas:
//   - nitidez rápida: máscara de nitidez com o desfoque de 3 caixas da largura;
//     a boa: 4 faixas de detalhe entre desfoques de 3 caixas de meias-larguras
//     tamanho·{0,66; 2,2; 5,4; 11,6}, cada uma vezes (escala − 1), e o limiar
//     tira detalhe forte na proporção t²/(t² + detalhe²);
//   - bordas: transformada de domínio (passo 1 + |Δcor|/(0,3·limiar), soma dos
//     três canais, guia = a imagem original), p caixas por eixo, X depois Y;
//   - grão: luma e croma em 3 caixas de meias-larguras suave·luma e suave·croma;
//     bordas = 26,7·escala·|∇luma| − limiar, luma com σ² = 1,71 + 0,147·largura²;
//   - movimento: amostras uniformes no tempo, z/giro/deslocamento lineares, a
//     posição na fonte gira ao contrário; fora da camada é transparente;
//   - prisma: por canal um disco de raio interno e um anel; raio do verde
//     W·(0,97 + 0,12·espessura), anel de largura 0,9·espessura·W, peso do anel
//     0,1 + 2,4·espessura; vermelho e azul com W·(1 ∓ separação).
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "FxBlurBase.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;
using namespace fxblur;

enum Blur2Mode : u32 { kSharpen = 1, kEdgeWalk, kGrainEdges, kGrain, kBandEdges, kDiffuse, kBandJoin, kMotion, kPrism, kPrismPrep, kSharpenLimit, kLumaStats, kBandWeight, kBandGrow, kEdgeSource, kEdgeMix, kBox4 };

class FxBlur2 : public FxBlur {
public:
    using FxBlur::FxBlur;
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_fx115_blur2_frag, work));
    }

protected:
    /// Passe do lote 2: `in` + até 4 imagens, mesmo tamanho de `in`.
    static Status pass2(EffectBuildContext& ctx, const LayerImage& in, AeUniforms u, u32 mode,
                        std::initializer_list<const LayerImage*> t, const char* name, LayerImage& out,
                        CommonSampler s = CommonSampler::LinearClamp) {
        u.p[0].x = static_cast<f32>(mode);
        PassTexture tex[5];
        tex[0] = PassTexture{in.texture, {}, s};
        u32 i = 1;
        for (const LayerImage* img : t) if (i < 5) tex[i++] = PassTexture{img->texture, {}, s};
        for (; i < 5; ++i) tex[i] = tex[i - 1];
        out = in;
        out.texture = ctx.texture(name, in.width, in.height);
        return ctx.fullscreen_pass(name, PassStage::Effects, out.texture, ShaderId::effects_fx115_blur2_frag, tex, 5, &u,
                                   sizeof(u)) == kInvalidIndex ? Status{Errc::PipelineCompileFailed} : OkStatus;
    }
    /// Acabamento neutro: a imagem pronta na forma da cor, alfa dela.
    static Status plain(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, u32 form, const LayerImage& img,
                        const char* name, LayerImage& out, f32 gain = 1.0f) {
        AeUniforms u = ae_uniforms(e, in);
        tone(u, form, Vec4{gain, gain, gain, 1}, Vec4{}, 0.0f, Vec4{1, 0, 0, 1});
        return finish(ctx, in, u, {&img}, name, out);
    }
    /// Meia-largura total de 3 caixas para um gaussiano de desvio σ (px).
    static f32 box3_for_sigma(f32 sigma) noexcept {
        const f32 s = std::max(fin(sigma, 0.0f), 0.0f);
        return 1.5f * (-1.0f + std::sqrt(1.0f + 4.0f * s * s));
    }
    static void add_px(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 hi = 300.0f) {
        p.add_float(id, label, def, 0.0f, hi, kPx, "px");
        p.typed_range(0.0f, 32767.0f);
    }
    static void add_amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi, f32 tlo = 0.0f,
                           f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
};

// --- DetailSharpen ---------------------------------------------------------------
const char* const kQualityItems[] = {"Melhor", "Rápida"};

class DetailSharpen final : public FxBlur2 {
public:
    enum : u32 { kQuality = 0, kAmp, kThreshold, kDetail, kTiny, kSmall, kMedium, kLarge, kWidth, kLuma, kChroma,
                 kRed, kGreen, kBlue, kOpacity };
    DetailSharpen() : FxBlur2({"aurea.blur.sharpen_detail_bands", "DetailSharpen", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_enum("quality", "Qualidade", kQualityItems, 2, 0);
        add_amount(p, "sharpen_amp", "Intensidade", 1.0f, 0.0f, 5.0f, -32767.0f, 32767.0f);
        add_amount(p, "edge_threshold", "Limiar de borda", 0.15f, 0.0f, 1.0f);
        add_px(p, "small_detail_size", "Tamanho do detalhe pequeno", 2.4f, 20.0f);
        add_amount(p, "scale_tiny_details", "Detalhes minúsculos", 3.0f, 0.0f, 6.0f);
        add_amount(p, "scale_small_details", "Detalhes pequenos", 1.5f, 0.0f, 6.0f);
        add_amount(p, "scale_medium_details", "Detalhes médios", 1.0f, 0.0f, 6.0f);
        add_amount(p, "scale_large_details", "Detalhes grandes", 2.0f, 0.0f, 6.0f);
        add_px(p, "sharpen_width", "Largura (rápida)", 26.88f);
        add_amount(p, "sharpen_luma", "Nitidez do luma", 1.0f, 0.0f, 4.0f);
        add_amount(p, "sharpen_chroma", "Nitidez do croma", 1.0f, 0.0f, 4.0f);
        add_amount(p, "sharpen_red", "Nitidez do vermelho", 1.0f, -4.0f, 4.0f, -32767.0f, 32767.0f);
        add_amount(p, "sharpen_green", "Nitidez do verde", 1.0f, -4.0f, 4.0f, -32767.0f, 32767.0f);
        add_amount(p, "sharpen_blue", "Nitidez do azul", 1.0f, -4.0f, 4.0f, -32767.0f, 32767.0f);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    /// Desvio (px por px do tamanho do detalhe) dos 4 desfoques entre as faixas e o ganho de cada
    /// faixa: ajustados juntos em 7 imagens de ruído cinza (limiar desligado), erro médio 1,2/255.
    static constexpr f32 kSigma[4] = {0.3342f, 0.8288f, 2.0054f, 3.6596f};
    static constexpr f32 kGain[4] = {1.102f, 1.031f, 0.947f, 1.379f};
    /// Limiar: a nitidez cai por t^p/(t^p + (c·contraste)^p), contraste = desvio do luma numa
    /// janela σ 16 px (bordas fortes não são afiadas). Ajustado junto em 3 imagens: c 2,135, p 10.
    static constexpr f32 kLimitPow = 10.04f, kLimitScale = 2.135f, kLimitWindow = 16.0f;
    f32 input_margin(const EffectEval& e) const noexcept override {
        return margin(e.e(kQuality) == 1 ? fin(e.f(kWidth), 0.0f)
                                         : std::max(3.0f * fin(e.f(kDetail), 2.4f) * kSigma[3], 2.0f * kLimitWindow));
    }
    bool is_identity(const EffectEval& e) const noexcept override { return fin(e.f(kAmp), 1.0f) == 0.0f; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 form = form_of(e.e(kOpacity));
        const bool fast = e.e(kQuality) == 1;
        LayerImage prep, g[4];
        if (Status s = prepare(ctx, e, in, form, 0, prep); !s.ok()) return s;
        AeUniforms u = ae_uniforms(e, in);
        u.p[1] = Vec4{flag(fast), fin(e.f(kAmp), 1.0f), std::max(fin(e.f(kThreshold), 0.15f), 0.0f), 0};
        if (fast) {
            const f32 w = texels(std::max(fin(e.f(kWidth), 0.0f), 0.0f), in, true);
            if (Status s = box_blur(ctx, prep, w, w, 3, g[0]); !s.ok()) return s;
        } else {
            const f32 d = std::max(fin(e.f(kDetail), 2.4f), 0.0f);
            for (u32 k = 0; k < 4; ++k) {
                const f32 w = texels(box3_for_sigma(d * kSigma[k]), in, true);
                if (Status s = box_blur(ctx, prep, w, w, 3, g[k]); !s.ok()) return s;
            }
            for (u32 k = 0; k < 4; ++k) set_channel(u.p[2], k, (std::max(fin(e.f(kTiny + k), 1.0f), 0.0f) - 1.0f) * kGain[k]);
        }
        u.p[3] = Vec4{fin(e.f(kLuma), 1.0f), fin(e.f(kChroma), 1.0f), 0, 0};
        u.c[0] = Vec4{fin(e.f(kRed), 1.0f), fin(e.f(kGreen), 1.0f), fin(e.f(kBlue), 1.0f), 1};
        LayerImage sharp;
        if (Status s = pass2(ctx, prep, u, kSharpen, {&g[0], &g[fast ? 0 : 1], &g[fast ? 0 : 2], &g[fast ? 0 : 3]}, "sharpen-bands", sharp);
            !s.ok()) return s;
        if (!fast) {
            // Contraste do luma: média de Y e de Y² numa janela grande.
            LayerImage luma, stats, statsSoft, limited;
            if (Status s = prepare(ctx, e, in, form, 1, luma); !s.ok()) return s;
            if (Status s = pass2(ctx, luma, ae_uniforms(e, luma), kLumaStats, {}, "sharpen-stats", stats); !s.ok()) return s;
            const f32 n = texels(box3_for_sigma(kLimitWindow), in, true);
            if (Status s = box_blur(ctx, stats, n, n, 3, statsSoft); !s.ok()) return s;
            AeUniforms l = ae_uniforms(e, in);
            l.p[1] = Vec4{std::max(fin(e.f(kThreshold), 0.15f), 0.0f), kLimitScale, kLimitPow, 0};
            if (Status s = pass2(ctx, prep, l, kSharpenLimit, {&sharp, &statsSoft}, "sharpen-limit", limited); !s.ok()) return s;
            sharp = limited;
        }
        return plain(ctx, e, in, form, sharp, "sharpen-finish", out);
    }
};

// --- EdgeAwareBlur ---------------------------------------------------------------
const char* const kBlurTypeItems[] = {"Bordas nítidas", "Bordas suaves", "Bordas mais suaves"};
const char* const kFilter4Items[] = {"Caixa", "Triângulo", "Gauss", "Suave"};

class EdgeAwareBlur final : public FxBlur2 {
public:
    enum : u32 { kAmount = 0, kRelX, kRelY, kThreshold, kSmooth, kAlphaEdges, kType, kFilter, kSubpixel, kOpacity };
    EdgeAwareBlur() : FxBlur2({"aurea.blur.edge_aware_domain", "EdgeAwareBlur", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_radius(p, "blur_amount", "Quantidade", 96.0f);
        add_rel(p, "blur_rel_x", "Relativo em X");
        add_rel(p, "blur_rel_y", "Relativo em Y");
        add_amount(p, "edge_threshold", "Limiar de borda", 0.1f, 0.0f, 1.0f);
        add_px(p, "edge_smooth", "Suavizar bordas", 0.0f, 20.0f);
        p.add_bool("use_alpha_edges", "Bordas do alfa", false);
        p.add_enum("blur_type", "Tipo", kBlurTypeItems, 3, 0);
        p.add_enum("filter", "Filtro", kFilter4Items, 4, 2);
        p.add_bool("subpixel", "Subpixel", true);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        return margin(fin(e.f(kAmount), 0.0f) * std::max(rel(e, kRelX), rel(e, kRelY)));
    }
    /// Meias-larguras inteiras de `p` caixas para o raio `n` (o resto vai para as últimas).
    static void halves(u32 n, u32 p, u32 out[4]) noexcept {
        for (u32 i = 0; i < p; ++i) out[i] = n / p + (i >= p - n % p ? 1u : 0u);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 form = form_of(e.e(kOpacity));
        const bool sub = e.b(kSubpixel);
        const f32 amt = std::max(fin(e.f(kAmount), 0.0f), 0.0f);
        LayerImage cur, guide;
        if (Status s = prepare(ctx, e, in, form, 0, cur); !s.ok()) return s;
        // Guia: a cor reta (as bordas do alfa só contam quando pedidas).
        if (Status s = prepare(ctx, e, in, e.b(kAlphaEdges) ? kPremult : kStraight, 0, guide); !s.ok()) return s;
        const f32 smooth = texels(std::max(fin(e.f(kSmooth), 0.0f), 0.0f), in, true);
        if (smooth > 1e-3) {
            LayerImage soft;
            if (Status s = box_blur(ctx, guide, smooth, smooth, 3, soft); !s.ok()) return s;
            guide = soft;
        }
        const u32 type = std::min(e.e(kType), 2u);
        const f32 t = std::max(fin(e.f(kThreshold), 0.1f), 1e-6f) * 0.3f * (type == 2 ? 2.0f : 1.0f);
        const u32 p = std::min(e.e(kFilter), 3u) + 1;
        const f32 cap = quality(ctx) < 0.99f ? 24.0f : 96.0f;
        static const char* const kNames[2][4] = {{"edge-x1", "edge-x2", "edge-x3", "edge-x4"}, {"edge-y1", "edge-y2", "edge-y3", "edge-y4"}};
        for (u32 axis = 0; axis < 2; ++axis) {
            const f32 r = texels(amt * rel(e, axis == 0 ? kRelX : kRelY), in, sub);
            u32 h[4]{};
            halves(static_cast<u32>(std::floor(r + 0.5f)), p, h);
            for (u32 i = 0; i < p; ++i) {
                if (!h[i]) continue;
                const f32 stride = std::max(1.0f, std::ceil(static_cast<f32>(h[i]) / cap));
                AeUniforms u = ae_uniforms(e, cur);
                u.p[1] = Vec4{axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f, static_cast<f32>(h[i]), 1.0f / t};
                u.p[2] = Vec4{std::ceil((static_cast<f32>(h[i]) + 0.5f) * (type == 2 ? 2.0f : 1.0f) / stride), stride, static_cast<f32>(type), 0};
                LayerImage next;
                if (Status s = pass2(ctx, cur, u, kEdgeWalk, {&guide}, kNames[axis][i], next, CommonSampler::NearestClamp); !s.ok())
                    return s;
                cur = next;
            }
        }
        return plain(ctx, e, in, form, cur, "edge-aware-finish", out);
    }
};

// --- GrainRemove -----------------------------------------------------------------
const char* const kShowItems[] = {"Resultado", "Bordas"};

class GrainRemove final : public FxBlur2 {
public:
    enum : u32 { kSmooth = 0, kLuma, kChroma, kEdgeWidth, kEdgeScale, kEdgeThreshold, kShow };
    GrainRemove() : FxBlur2({"aurea.blur.grain_remove_edges", "GrainRemove", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_px(p, "smooth", "Suavizar", 21.12f, 100.0f);
        add_amount(p, "smooth_luma", "Suavizar luma", 0.5f, 0.0f, 2.0f);
        add_amount(p, "smooth_chroma", "Suavizar croma", 1.0f, 0.0f, 2.0f);
        add_px(p, "edges_width", "Largura das bordas", 5.376f, 40.0f);
        add_amount(p, "edges_scale", "Escala das bordas", 0.25f, 0.0f, 2.0f);
        add_amount(p, "edges_threshold", "Limiar das bordas", 0.3f, 0.0f, 1.0f);
        p.add_enum("show", "Mostrar", kShowItems, 2, 0);
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        const f32 s = std::max(fin(e.f(kSmooth), 0.0f), 0.0f) * std::max({fin(e.f(kLuma), 0.5f), fin(e.f(kChroma), 1.0f), 0.0f});
        return margin(std::max(s, 3.0f * fin(e.f(kEdgeWidth), 0.0f)));
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const f32 sm = std::max(fin(e.f(kSmooth), 0.0f), 0.0f);
        LayerImage prep, luma, lumaSoft, edges, ls, cs;
        // Cor reta (medido com alfa: o grão não espalha a cor para fora do alfa).
        if (Status s = prepare(ctx, e, in, kStraight, 0, prep); !s.ok()) return s;
        const f32 rl = texels(sm * std::max(fin(e.f(kLuma), 0.5f), 0.0f), in, true);
        const f32 rc = texels(sm * std::max(fin(e.f(kChroma), 1.0f), 0.0f), in, true);
        if (Status s = box_blur(ctx, prep, rl, rl, 3, ls); !s.ok()) return s;
        if (Status s = box_blur(ctx, prep, rc, rc, 3, cs); !s.ok()) return s;
        // Bordas: gradiente do luma suavizado (medido σ² = 1,71 + 0,147·largura²).
        const f32 w = std::max(fin(e.f(kEdgeWidth), 0.0f), 0.0f);
        const f32 sigma = std::sqrt(1.71f + 0.1467f * w * w);
        if (Status s = prepare(ctx, e, in, kPremult, 1, luma); !s.ok()) return s;
        const f32 n = texels(box3_for_sigma(sigma), in, true);
        if (Status s = box_blur(ctx, luma, n, n, 3, lumaSoft); !s.ok()) return s;
        AeUniforms u = ae_uniforms(e, lumaSoft);
        // Gradiente por texel → por largura da camada (medido: o ganho cresce com a largura,
        // 26,7 numa camada de 256 px e 2,4× isso numa de 620 px).
        u.p[1] = Vec4{0.1043f * layer_width(e) * std::max(fin(e.f(kEdgeScale), 0.25f), 0.0f) * lumaSoft.texel_scale_x(),
                      fin(e.f(kEdgeThreshold), 0.3f), 0, 0};
        if (Status s = pass2(ctx, lumaSoft, u, kGrainEdges, {}, "grain-edges", edges); !s.ok()) return s;
        AeUniforms c = ae_uniforms(e, in);
        c.p[1] = Vec4{flag(e.e(kShow) == 1), 0, 0, 0};
        LayerImage clean;
        if (Status s = pass2(ctx, prep, c, kGrain, {&ls, &cs, &edges}, "grain-remove", clean); !s.ok()) return s;
        return plain(ctx, e, in, kStraight, clean, "grain-finish", out);
    }
};

// --- Deband ----------------------------------------------------------------------
class Deband final : public FxBlur2 {
public:
    enum : u32 { kThreshold = 0, kGrow, kShow, kDiffuseThreshold, kRadius, kPre, kPost, kOpacity };
    Deband() : FxBlur2({"aurea.blur.deband_diffuse", "Deband", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_amount(p, "edge_threshold", "Limiar de borda", 2.0f, 0.0f, 16.0f, 0.0f, 255.0f);
        add_px(p, "grow_edges", "Crescer bordas", 0.0f, 20.0f);
        p.add_enum("show", "Mostrar", kShowItems, 2, 0);
        add_amount(p, "diffuse_threshold", "Limiar de difusão", 1.0f, 0.0f, 8.0f);
        add_px(p, "diffuse_radius", "Raio de difusão", 12.0f, 64.0f);
        add_px(p, "pre_blur", "Desfoque antes", 0.0f, 10.0f);
        add_px(p, "post_blur", "Desfoque depois", 0.5f, 10.0f);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        return margin(fin(e.f(kRadius), 0.0f) + fin(e.f(kPre), 0.0f) + fin(e.f(kPost), 0.0f) + fin(e.f(kGrow), 0.0f));
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 form = form_of(e.e(kOpacity));
        LayerImage prep, pre, edges, diffused, joined;
        if (Status s = prepare(ctx, e, in, form, 0, prep); !s.ok()) return s;
        const f32 pb = texels(std::max(fin(e.f(kPre), 0.0f), 0.0f), in, true);
        if (Status s = box_blur(ctx, prep, pb, pb, 3, pre); !s.ok()) return s;
        AeUniforms u = ae_uniforms(e, pre);
        u.p[1] = Vec4{std::max(fin(e.f(kThreshold), 2.0f), 0.0f), 0, 0, 0};
        if (Status s = pass2(ctx, pre, u, kBandEdges, {}, "deband-edges", edges, CommonSampler::NearestClamp); !s.ok()) return s;
        // Medido: crescer = gaussiano de σ 0,175·crescer do mapa, ×3,5, preso em 1 (máscara suave).
        const f32 grow = std::max(fin(e.f(kGrow), 0.0f), 0.0f);
        if (grow > 1e-3) {
            LayerImage soft, grown;
            const f32 n = texels(box3_for_sigma(0.175f * grow), in, true);
            if (Status s = box_blur(ctx, edges, n, n, 3, soft); !s.ok()) return s;
            if (Status s = pass2(ctx, soft, ae_uniforms(e, soft), kBandGrow, {}, "deband-grow", grown); !s.ok()) return s;
            edges = grown;
        }
        AeUniforms d = ae_uniforms(e, pre);
        d.p[1] = Vec4{texels(std::max(fin(e.f(kRadius), 12.0f), 0.0f), in, true), std::max(fin(e.f(kDiffuseThreshold), 1.0f), 0.0f),
                      quality(ctx) < 0.99f ? 12.0f : 32.0f, 0.37f};
        if (Status s = pass2(ctx, pre, d, kDiffuse, {}, "deband-diffuse", diffused, CommonSampler::NearestClamp); !s.ok()) return s;
        // Medido: o desfoque final não atravessa as bordas (convolução normalizada fora delas).
        LayerImage wc, ww, wcSoft, wwSoft;
        AeUniforms wu = ae_uniforms(e, diffused);
        if (Status s = pass2(ctx, diffused, wu, kBandWeight, {&edges}, "deband-weighted", wc); !s.ok()) return s;
        wu.p[1].x = 1.0f;
        if (Status s = pass2(ctx, diffused, wu, kBandWeight, {&edges}, "deband-weight", ww); !s.ok()) return s;
        const f32 qb = texels(std::max(fin(e.f(kPost), 0.5f), 0.0f), in, true);
        if (Status s = box_blur(ctx, wc, qb, qb, 3, wcSoft); !s.ok()) return s;
        if (Status s = box_blur(ctx, ww, qb, qb, 3, wwSoft); !s.ok()) return s;
        AeUniforms j = ae_uniforms(e, in);
        j.p[1] = Vec4{flag(e.e(kShow) == 1), 0, 0, 0};
        if (Status s = pass2(ctx, prep, j, kBandJoin, {&wcSoft, &edges, &wwSoft}, "deband-join", joined); !s.ok()) return s;
        return plain(ctx, e, in, form, joined, "deband-finish", out);
    }
};

// --- TransformMotionBlur ---------------------------------------------------------
const char* const kMotionItems[] = {"Desfocar a cor", "Desfocar em mono"};
const char* const kWrapItems[] = {"Nada", "Repetir", "Espelhar"};
const char* const kResItems[] = {"Inteira", "Metade", "Um quarto"};

class TransformMotionBlur final : public FxBlur2 {
public:
    enum : u32 { kEffect = 0, kCenter, kFromZ, kFromRotate, kFromShiftX, kFromShiftY, kToZ, kToRotate, kToShiftX, kToShiftY,
                 kBias, kBright, kWrapX, kWrapY, kRes, kSubpixel, kOpacity };
    TransformMotionBlur() : FxBlur2({"aurea.blur.transform_motion_shutter", "TransformMotionBlur", "Desfoque", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_enum("effect", "Efeito", kMotionItems, 2, 0);
        p.add_point2("center", "Centro", Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        add_amount(p, "from_z_dist", "Distância inicial", 1.0f, 0.1f, 3.0f, 0.001f, 32767.0f);
        p.add_angle("from_rotate", "Giro inicial", 0.0f);
        add_amount(p, "from_shift_x", "Deslocamento inicial X", 0.0f, -200.0f, 200.0f, -32767.0f, 32767.0f);
        add_amount(p, "from_shift_y", "Deslocamento inicial Y", 0.0f, -200.0f, 200.0f, -32767.0f, 32767.0f);
        add_amount(p, "to_z_dist", "Distância final", 0.8f, 0.1f, 3.0f, 0.001f, 32767.0f);
        p.add_angle("to_rotate", "Giro final", 0.0f);
        add_amount(p, "to_shift_x", "Deslocamento final X", 0.0f, -200.0f, 200.0f, -32767.0f, 32767.0f);
        add_amount(p, "to_shift_y", "Deslocamento final Y", 0.0f, -200.0f, 200.0f, -32767.0f, 32767.0f);
        add_amount(p, "exposure_bias", "Viés da exposição", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        add_scale(p, "brightness", "Brilho");
        p.add_enum("wrap_x", "Borda X", kWrapItems, 3, 0);
        p.add_enum("wrap_y", "Borda Y", kWrapItems, 3, 0);
        p.add_enum("blur_res", "Resolução", kResItems, 3, 0);
        p.add_bool("subpixel", "Subpixel", true);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    bool needs_full_input() const noexcept override { return true; }
    bool is_identity(const EffectEval& e) const noexcept override {
        return fin(e.f(kFromZ), 1.0f) == fin(e.f(kToZ), 0.8f) && fin(e.f(kFromRotate), 0.0f) == fin(e.f(kToRotate), 0.0f) &&
               fin(e.f(kFromShiftX), 0.0f) == fin(e.f(kToShiftX), 0.0f) && fin(e.f(kFromShiftY), 0.0f) == fin(e.f(kToShiftY), 0.0f) &&
               fin(e.f(kFromZ), 1.0f) == 1.0f && fin(e.f(kFromRotate), 0.0f) == 0.0f && fin(e.f(kFromShiftX), 0.0f) == 0.0f &&
               fin(e.f(kFromShiftY), 0.0f) == 0.0f && e.e(kEffect) == 0 && fin(e.f(kBright), 1.0f) == 1.0f;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 form = form_of(e.e(kOpacity));
        LayerImage prep;
        if (Status s = prepare(ctx, e, in, form, 0, prep); !s.ok()) return s;
        for (u32 i = 0; i < std::min(e.e(kRes), 2u) && prep.width > 8 && prep.height > 8; ++i) {
            LayerImage half;
            if (Status s = half_size(ctx, prep, "motion-half", half); !s.ok()) return s;
            prep = half;
        }
        const Vec2 c = layer_point(e, in, kCenter), L = layer_size(e, in);
        const f32 fz = std::max(fin(e.f(kFromZ), 1.0f), 0.001f), tz = std::max(fin(e.f(kToZ), 0.8f), 0.001f);
        const f32 fr = fin(e.f(kFromRotate), 0.0f) * kRad, tr = fin(e.f(kToRotate), 0.0f) * kRad;
        const Vec2 fs{fin(e.f(kFromShiftX), 0.0f), fin(e.f(kFromShiftY), 0.0f)}, ts{fin(e.f(kToShiftX), 0.0f), fin(e.f(kToShiftY), 0.0f)};
        // Amostras: uma por texel do maior caminho (o canto mais longe do centro).
        const f32 far = std::hypot(std::max(c.x, L.x - c.x), std::max(c.y, L.y - c.y));
        const f32 path = (far * (std::abs(tz - fz) + std::abs(tr - fr) * std::max(fz, tz)) + std::hypot(ts.x - fs.x, ts.y - fs.y)) *
                         prep.texel_scale_x();
        const f32 cap = quality(ctx) < 0.99f ? 48.0f : 400.0f;
        AeUniforms u = ae_uniforms(e, prep);
        u.p[1] = Vec4{c.x, c.y, fz, tz};
        u.p[2] = Vec4{fr, tr, fs.x, fs.y};
        u.p[3] = Vec4{ts.x, ts.y, std::clamp(fin(e.f(kBias), 0.5f), 0.0f, 1.0f), std::clamp(std::ceil(path * 1.5f) + 1.0f, 2.0f, cap)};
        u.p[4] = Vec4{static_cast<f32>(std::min(e.e(kWrapX), 2u)), static_cast<f32>(std::min(e.e(kWrapY), 2u)), flag(e.e(kEffect) == 1), prep.texel_scale_x()};
        LayerImage moved;
        if (Status s = pass2(ctx, prep, u, kMotion, {}, "motion-blur", moved); !s.ok()) return s;
        return plain(ctx, e, in, form, moved, "motion-finish", out, std::max(fin(e.f(kBright), 1.0f), 0.0f));
    }
};

// --- PrismDefocus ----------------------------------------------------------------
const char* const kIrisItems[] = {"Círculo", "3 lados", "4 lados", "5 lados", "6 lados", "7 lados"};

class PrismDefocus final : public FxBlur2 {
public:
    enum : u32 { kWidth = 0, kRelHeight, kShape, kShowShape, kRoundness, kRotate, kBokeh, kNoise, kNoiseFreq, kNoiseRelX, kNoiseSeed,
                 kGauss, kGamma, kBoost, kHighlight, kBright, kOffset, kScaleColor, kSep, kRing, kDistort, kMix, kEdge, kOpacity };
    PrismDefocus() : FxBlur2({"aurea.blur.defocus_prism_rings", "PrismDefocus", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_px(p, "defocus_width", "Largura do desfoque", 21.12f, 200.0f);
        add_amount(p, "rel_height", "Altura relativa", 1.0f, 0.1f, 3.0f, 0.01f, 32767.0f);
        p.add_enum("shape", "Formato", kIrisItems, 6, 0);
        p.add_bool("show_shape", "Mostrar formato", false);
        add_amount(p, "roundness", "Arredondar", 0.0f, -1.0f, 1.0f, -32767.0f, 32767.0f);
        p.add_angle("rotate", "Girar", 0.0f);
        add_amount(p, "bokeh", "Bokeh", 0.0f, -1.0f, 1.0f, -32767.0f, 32767.0f);
        add_amount(p, "lens_noise", "Ruído da lente", 0.0f, 0.0f, 2.0f);
        add_amount(p, "noise_freq", "Frequência do ruído", 40.0f, 1.0f, 100.0f, 0.01f, 32767.0f);
        add_amount(p, "noise_freq_rel_x", "Frequência relativa em X", 1.0f, 0.1f, 4.0f, 0.01f, 32767.0f);
        add_amount(p, "noise_seed", "Semente do ruído", 0.123f, 0.0f, 1.0f);
        add_px(p, "gauss_blur", "Desfoque gaussiano", 0.0f, 50.0f);
        add_amount(p, "use_gamma", "Gama", 1.0f, 0.1f, 4.0f, 0.1f, 32767.0f);
        add_amount(p, "boost_highlights", "Reforçar luzes", 0.0f, 0.0f, 4.0f);
        add_amount(p, "highlight_threshold", "Limiar das luzes", 0.9f, 0.0f, 1.0f);
        add_scale(p, "brightness", "Brilho");
        add_offset(p, "offset_darks", "Clarear escuros", -32767.0f, 32767.0f);
        p.add_color("scale_color", "Escala da cor", Vec4{1, 1, 1, 1});
        add_amount(p, "chroma_sep", "Separação de cor", 0.3f, -1.0f, 1.0f, -1.0f, 1.0f);
        add_amount(p, "chroma_ringthick", "Espessura do anel", 0.3f, 0.01f, 2.0f, 0.01f, 32767.0f);
        add_amount(p, "chroma_distort", "Distorção de cor", 0.0f, -1.0f, 1.0f, -32767.0f, 32767.0f);
        add_mix(p);
        p.add_enum("edge_mode", "Borda", kEdgeItems, 3, 2);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    /// Núcleo de um canal em px: raio interno, externo, peso do anel, suavidade externa.
    static Vec4 ring(f32 w, f32 rt, f32 bokeh) noexcept {
        const f32 ri = std::max(w, 0.0f) * (0.97f + 0.12f * rt);
        const f32 ro = ri + 0.9f * rt * std::max(w, 0.0f) + 0.5f;
        const f32 a = std::clamp(0.1f + 2.4f * rt - 0.4f * bokeh, 0.0f, 1.0f);
        return Vec4{ri, ro, a, std::max(bokeh, 0.0f) * 0.2f * ro};
    }
    /// Escala do azul (separação s) e do vermelho (−s) em relação ao verde: medida em s = 0,1/0,3/0,6/1.
    static f32 side_scale(f32 s) noexcept {
        static constexpr f32 kAt[5] = {0.0f, 0.1f, 0.3f, 0.6f, 1.0f};
        static constexpr f32 kUp[5] = {1.0f, 1.075f, 1.225f, 1.475f, 1.675f}, kDown[5] = {1.0f, 0.9f, 0.75f, 0.525f, 0.175f};
        const f32 a = std::min(std::abs(s), 1.0f);
        const f32* t = s >= 0.0f ? kUp : kDown;
        for (u32 i = 1; i < 5; ++i)
            if (a <= kAt[i]) return t[i - 1] + (t[i] - t[i - 1]) * (a - kAt[i - 1]) / (kAt[i] - kAt[i - 1]);
        return t[4];
    }
    f32 reach(const EffectEval& e) const noexcept {
        const f32 w = std::max(fin(e.f(kWidth), 0.0f), 0.0f), sep = std::clamp(fin(e.f(kSep), 0.3f), -1.0f, 1.0f);
        const f32 rt = std::max(fin(e.f(kRing), 0.3f), 0.01f);
        const f32 grow = 1.0f + std::abs(fin(e.f(kDistort), 0.0f));
        return ring(w * (1.0f + 0.7f * std::abs(sep) * grow), rt, fin(e.f(kBokeh), 0.0f)).y *
               std::max(1.0f, std::max(fin(e.f(kRelHeight), 1.0f), 0.01f)) * 1.2f;
    }
    f32 input_margin(const EffectEval& e) const noexcept override { return margin(reach(e)); }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 form = form_of(e.e(kOpacity));
        LayerImage prep, lit;
        if (Status s = prepare(ctx, e, in, form, 0, prep); !s.ok()) return s;
        AeUniforms g = ae_uniforms(e, prep);
        g.p[1] = Vec4{std::max(fin(e.f(kGamma), 1.0f), 0.1f), std::max(fin(e.f(kBoost), 0.0f), 0.0f), fin(e.f(kHighlight), 0.9f), 0};
        if (Status s = pass2(ctx, prep, g, kPrismPrep, {}, "prism-prepare", lit); !s.ok()) return s;
        // O núcleo cabe em até `cap` texels de alcance: acima disso, a imagem reduz antes.
        const f32 cap = quality(ctx) < 0.99f ? 12.0f : 28.0f;
        f32 scale = in.texel_scale_x();
        for (u32 i = 0; i < 6 && reach(e) * scale > cap && lit.width > 8 && lit.height > 8; ++i) {
            LayerImage half;
            if (Status s = half_size(ctx, lit, "prism-half", half); !s.ok()) return s;
            lit = half;
            scale *= 0.5f;
        }
        const f32 w = std::max(fin(e.f(kWidth), 0.0f), 0.0f) * scale, sep = std::clamp(fin(e.f(kSep), 0.3f), -1.0f, 1.0f);
        const f32 rt = std::max(fin(e.f(kRing), 0.3f), 0.01f), bk = fin(e.f(kBokeh), 0.0f);
        AeUniforms u = ae_uniforms(e, lit);
        u.p[1] = ring(w * side_scale(-sep), rt, bk);
        u.p[2] = ring(w, rt, bk);
        u.p[3] = ring(w * side_scale(sep), rt, bk);
        const u32 shape = std::min(e.e(kShape), 5u);
        u.p[4] = Vec4{shape == 0 ? 0.0f : static_cast<f32>(shape + 2), fin(e.f(kRoundness), 0.0f), fin(e.f(kRotate), 0.0f) * kRad,
                      std::max(fin(e.f(kRelHeight), 1.0f), 0.01f)};
        u.p[5] = Vec4{std::min(std::ceil(reach(e) * scale) + 1.0f, cap + 1.0f), std::max(fin(e.f(kGamma), 1.0f), 0.1f),
                      std::max(fin(e.f(kNoise), 0.0f), 0.0f), std::max(fin(e.f(kNoiseFreq), 40.0f), 0.01f)};
        u.p[6] = Vec4{fin(e.f(kDistort), 0.0f), flag(e.b(kShowShape)), 0, static_cast<f32>(std::min(e.e(kEdge), 2u))};
        LayerImage blurred, soft;
        LayerImage box;
        if (Status s = pass2(ctx, lit, ae_uniforms(e, lit), kBox4, {}, "prism-box", box); !s.ok()) return s;
        if (Status s = pass2(ctx, lit, u, kPrism, {&box}, "prism-defocus", blurred, CommonSampler::LinearClamp); !s.ok()) return s;
        const f32 gb = texels(box3_for_sigma(std::max(fin(e.f(kGauss), 0.0f), 0.0f)), in, true);
        if (Status s = box_blur(ctx, blurred, gb, gb, 3, soft); !s.ok()) return s;
        AeUniforms f = ae_uniforms(e, in);
        const Vec4 sc = e.color(kScaleColor);
        const f32 b = fin(e.f(kBright), 1.0f), off = fin(e.f(kOffset), 0.0f);
        const auto enc = [](f32 v) { return Color::linear_to_srgb(std::max(fin(v, 1.0f), 0.0f)); };
        tone(f, form, Vec4{b * enc(sc.x), b * enc(sc.y), b * enc(sc.z), 1}, Vec4{off, off, off, 0}, fin(e.f(kMix), 0.0f),
             Vec4{1, 0, 1, 1}); // medido: o alfa da fonte fica
        return finish(ctx, in, f, {&soft}, "prism-finish", out);
    }
};


// --- RackDefocus -----------------------------------------------------------------
// Medido nos pontos 5x5: disco duro de raio 1,03·largura; bokeh > 0 = cúpula
// mix(1, 1 − ρ², b), < 0 = anel mix(1, ρ^1,5, −b); franja f ≥ 0: vermelho W/(1 + f),
// azul W/(1 − f/2) (espelhado para f < 0).
const char* const kRackModeItems[] = {"Desfocar a cor", "Desfocar em mono"};

class RackDefocus final : public FxBlur2 {
public:
    enum : u32 { kMode = 0, kWidth, kRelHeight, kShape, kShowShape, kRoundness, kRotate, kBokeh, kNoise, kNoiseFreq, kNoiseRelX,
                 kNoiseSeed, kGauss, kGamma, kBoost, kHighlight, kDistort, kFringe, kBright, kOffset, kMix, kEdge, kSoftBorders, kOpacity };
    RackDefocus() : FxBlur2({"aurea.blur.rack_defocus_iris", "RackDefocus", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_enum("mode", "Modo", kRackModeItems, 2, 0);
        add_px(p, "defocus_width", "Largura do desfoque", 21.12f, 200.0f);
        add_amount(p, "rel_height", "Altura relativa", 1.0f, 0.1f, 3.0f, 0.01f, 32767.0f);
        p.add_enum("shape", "Formato", kIrisItems, 6, 0);
        p.add_bool("show_shape", "Mostrar formato", false);
        add_amount(p, "roundness", "Arredondar", 0.0f, -1.0f, 1.0f, -32767.0f, 32767.0f);
        p.add_angle("rotate", "Girar", 0.0f);
        add_amount(p, "bokeh", "Bokeh", 0.0f, -1.0f, 1.0f, -32767.0f, 32767.0f);
        add_amount(p, "lens_noise", "Ruído da lente", 0.0f, 0.0f, 2.0f);
        add_amount(p, "noise_freq", "Frequência do ruído", 40.0f, 1.0f, 100.0f, 0.01f, 32767.0f);
        add_amount(p, "noise_freq_rel_x", "Frequência relativa em X", 1.0f, 0.1f, 4.0f, 0.01f, 32767.0f);
        add_amount(p, "noise_seed", "Semente do ruído", 0.123f, 0.0f, 1.0f);
        add_px(p, "gauss_blur", "Desfoque gaussiano", 0.0f, 50.0f);
        add_amount(p, "use_gamma", "Gama", 1.0f, 0.1f, 4.0f, 0.1f, 32767.0f);
        add_amount(p, "boost_highlights", "Reforçar luzes", 0.0f, 0.0f, 4.0f);
        add_amount(p, "highlight_threshold", "Limiar das luzes", 0.9f, 0.0f, 1.0f);
        add_amount(p, "chroma_distort", "Distorção de cor", 0.0f, -1.0f, 1.0f, -32767.0f, 32767.0f);
        add_amount(p, "color_fringing", "Franja de cor", 0.0f, -1.0f, 1.0f, -32767.0f, 32767.0f);
        add_scale(p, "brightness", "Brilho");
        add_offset(p, "offset_darks", "Clarear escuros", -32767.0f, 32767.0f);
        add_mix(p);
        p.add_enum("edge_mode", "Borda", kEdgeItems, 3, 2);
        p.add_bool("soft_borders", "Bordas suaves", false);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    /// Raio de cada canal (px): vermelho, verde, azul.
    static Vec3 radii(f32 w, f32 f) noexcept {
        const f32 g = 1.03f * std::max(w, 0.0f);
        const f32 r = f >= 0.0f ? g / (1.0f + f) : g / std::max(1.0f + 0.5f * f, 0.05f);
        const f32 b = f >= 0.0f ? g / std::max(1.0f - 0.5f * f, 0.05f) : g / (1.0f - f);
        return Vec3{r, g, b};
    }
    f32 reach(const EffectEval& e) const noexcept {
        const Vec3 r = radii(fin(e.f(kWidth), 0.0f), fin(e.f(kFringe), 0.0f));
        return std::max({r.x, r.y, r.z}) * (1.0f + std::abs(fin(e.f(kDistort), 0.0f))) *
               std::max(1.0f, std::max(fin(e.f(kRelHeight), 1.0f), 0.01f)) + 1.0f;
    }
    f32 input_margin(const EffectEval& e) const noexcept override { return margin(reach(e)); }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 form = form_of(e.e(kOpacity));
        LayerImage prep, lit;
        if (Status s = prepare(ctx, e, in, form, 0, prep); !s.ok()) return s;
        AeUniforms g = ae_uniforms(e, prep);
        g.p[1] = Vec4{std::max(fin(e.f(kGamma), 1.0f), 0.1f), std::max(fin(e.f(kBoost), 0.0f), 0.0f), fin(e.f(kHighlight), 0.9f), 0};
        if (Status s = pass2(ctx, prep, g, kPrismPrep, {}, "rack-prepare", lit); !s.ok()) return s;
        const f32 cap = quality(ctx) < 0.99f ? 12.0f : 28.0f;
        f32 scale = in.texel_scale_x();
        for (u32 i = 0; i < 6 && reach(e) * scale > cap && lit.width > 8 && lit.height > 8; ++i) {
            LayerImage half;
            if (Status s = half_size(ctx, lit, "rack-half", half); !s.ok()) return s;
            lit = half;
            scale *= 0.5f;
        }
        const Vec3 r = radii(fin(e.f(kWidth), 0.0f) * scale, fin(e.f(kFringe), 0.0f));
        AeUniforms u = ae_uniforms(e, lit);
        u.p[1] = Vec4{r.x, r.x + 0.01f, 0, 0};
        u.p[2] = Vec4{r.y, r.y + 0.01f, 0, 0};
        u.p[3] = Vec4{r.z, r.z + 0.01f, 0, 0};
        const u32 shape = std::min(e.e(kShape), 5u);
        u.p[4] = Vec4{shape == 0 ? 0.0f : static_cast<f32>(shape + 2), fin(e.f(kRoundness), 0.0f), fin(e.f(kRotate), 0.0f) * kRad,
                      std::max(fin(e.f(kRelHeight), 1.0f), 0.01f)};
        u.p[5] = Vec4{std::min(std::ceil(reach(e) * scale) + 1.0f, cap + 1.0f), std::max(fin(e.f(kGamma), 1.0f), 0.1f),
                      std::max(fin(e.f(kNoise), 0.0f), 0.0f), std::max(fin(e.f(kNoiseFreq), 40.0f), 0.01f)};
        const u32 edge = e.b(kSoftBorders) ? 0u : std::min(e.e(kEdge), 2u);
        u.p[6] = Vec4{fin(e.f(kDistort), 0.0f), flag(e.b(kShowShape)), std::clamp(fin(e.f(kBokeh), 0.0f), -1.0f, 1.0f),
                      static_cast<f32>(edge)};
        u.p[7] = Vec4{flag(e.e(kMode) == 1), 0, 0, 0};
        LayerImage blurred, soft;
        LayerImage box;
        if (Status s = pass2(ctx, lit, ae_uniforms(e, lit), kBox4, {}, "rack-box", box); !s.ok()) return s;
        if (Status s = pass2(ctx, lit, u, kPrism, {&box}, "rack-defocus", blurred, CommonSampler::LinearClamp); !s.ok()) return s;
        const f32 gb = texels(box3_for_sigma(std::max(fin(e.f(kGauss), 0.0f), 0.0f)), in, true);
        if (Status s = box_blur(ctx, blurred, gb, gb, 3, soft); !s.ok()) return s;
        AeUniforms f = ae_uniforms(e, in);
        const f32 b = fin(e.f(kBright), 1.0f), off = fin(e.f(kOffset), 0.0f);
        // Medido com alfa: este desfoca o alfa também (o prisma não).
        tone(f, form, Vec4{b, b, b, 1}, Vec4{off, off, off, 0}, fin(e.f(kMix), 0.0f), Vec4{1, 0, fin(e.f(kMix), 0.0f), 1});
        return finish(ctx, in, f, {&soft}, "rack-finish", out);
    }
};

// --- EdgeBlur --------------------------------------------------------------------
// Medido: bordas = 2,6·σ·força·|∇luma| − limiar, luma gaussiano σ = 0,35·largura da
// borda + 0,6; o resultado mistura a fonte com o desfoque Gauss de 3 caixas da largura
// do desfoque, na proporção da borda.
const char* const kMatteUseItems[] = {"Luma", "Alfa"};

class EdgeBlur final : public FxBlur2 {
public:
    enum : u32 { kBlurWidth = 0, kEdgeWidth, kStrength, kThreshold, kShow, kSubpixel, kMatteUse, kOpacity };
    EdgeBlur() : FxBlur2({"aurea.blur.edge_soften", "EdgeBlur", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_px(p, "blur_width", "Largura do desfoque", 26.88f, 200.0f);
        add_px(p, "edge_width", "Largura da borda", 26.88f, 200.0f);
        add_amount(p, "edge_strength", "Força da borda", 0.5f, 0.0f, 4.0f);
        add_amount(p, "edge_threshold", "Limiar da borda", 0.0f, 0.0f, 1.0f);
        p.add_enum("show", "Mostrar", kShowItems, 2, 0);
        p.add_bool("subpixel", "Subpixel", true);
        p.add_enum("matte_use", "Usar da máscara", kMatteUseItems, 2, 0);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        return margin(std::max(fin(e.f(kBlurWidth), 0.0f), 3.0f * (0.35f * fin(e.f(kEdgeWidth), 0.0f) + 0.6f)));
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 form = form_of(e.e(kOpacity));
        const bool sub = e.b(kSubpixel);
        LayerImage prep, premult, src, srcSoft, edges, blurred, mixed;
        if (Status s = prepare(ctx, e, in, form, 0, prep); !s.ok()) return s;
        if (Status s = prepare(ctx, e, in, kPremult, 0, premult); !s.ok()) return s;
        AeUniforms m = ae_uniforms(e, premult);
        m.p[1] = Vec4{flag(e.e(kMatteUse) == 1), 0, 0, 0};
        if (Status s = pass2(ctx, premult, m, kEdgeSource, {}, "edgeblur-source", src); !s.ok()) return s;
        const f32 sigma = 0.35f * std::max(fin(e.f(kEdgeWidth), 0.0f), 0.0f) + 0.6f;
        const f32 n = texels(box3_for_sigma(sigma), in, true);
        if (Status s = box_blur(ctx, src, n, n, 3, srcSoft); !s.ok()) return s;
        AeUniforms g = ae_uniforms(e, srcSoft);
        g.p[1] = Vec4{2.6f * sigma * std::max(fin(e.f(kStrength), 0.5f), 0.0f) * srcSoft.texel_scale_x(),
                      fin(e.f(kThreshold), 0.0f), 0, 0};
        if (Status s = pass2(ctx, srcSoft, g, kGrainEdges, {}, "edgeblur-edges", edges); !s.ok()) return s;
        const f32 bw = texels(std::max(fin(e.f(kBlurWidth), 0.0f), 0.0f), in, sub);
        if (Status s = box_blur(ctx, prep, bw, bw, 3, blurred); !s.ok()) return s;
        AeUniforms c = ae_uniforms(e, in);
        c.p[1] = Vec4{flag(e.e(kShow) == 1), 0, 0, 0};
        if (Status s = pass2(ctx, prep, c, kEdgeMix, {&blurred, &edges}, "edgeblur-mix", mixed); !s.ok()) return s;
        return plain(ctx, e, in, form, mixed, "edgeblur-finish", out);
    }
};

} // namespace

void register_fx_blur2(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<DetailSharpen>());
    (void)registry.add(std::make_unique<EdgeAwareBlur>());
    (void)registry.add(std::make_unique<GrainRemove>());
    (void)registry.add(std::make_unique<Deband>());
    (void)registry.add(std::make_unique<TransformMotionBlur>());
    (void)registry.add(std::make_unique<PrismDefocus>());
    (void)registry.add(std::make_unique<RackDefocus>());
    (void)registry.add(std::make_unique<EdgeBlur>());
}

} // namespace aurea::builtin
