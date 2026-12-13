// =============================================================================
//  Lote "Faixas": StripSlide (Estilizar) e StripSlideTransition (Transição), no
//  shader de estilizar (modo 28).
//
//  Especificação por COMPORTAMENTO medido no After Effects com a imagem de
//  coordenadas (uvb.png: vermelho = x, verde = y), 19 progressos (LOTE_STRIP.md):
//   - faixas de largura tamanho × largura/2, com fronteira no centro da camada;
//   - cada faixa anda por 1/velocidade do progresso; a faixa de ordem r começa
//     em r·(1 − 1/velocidade)/(maior ordem) — ajuste com erro 0,1 % da largura;
//   - o percurso é a extensão da camada no eixo da faixa, com a curva lenta das
//     transições (partida lenta 1 = aceleração constante até a metade);
//   - ordens: de cima, de baixo, do centro (o par mais perto do centro primeiro,
//     o de cima antes), das bordas (o contrário) e sorteada;
//   - transição: sair (a frente desliza, a outra parada atrás), entrar (a outra
//     entra pela direita, logo atrás da faixa) e lado a lado.
//  Sem desfoque de movimento: no AE ele só aparece com o progresso animado.
//  A ordem dos parâmetros é um contrato (projetos e importação).
// =============================================================================
#include "FxBlurBase.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;
using namespace fxblur;

const char* const kStripOrder[] = {"De cima", "De baixo", "Sorteada", "Do centro", "Das bordas"};
const char* const kStripStyle[] = {"Sair", "Entrar", "Lado a lado"};
const char* const kStripDir[] = {"Sair para o fundo", "Entrar do fundo"};

class FxStrip : public FxBlur {
public:
    using FxBlur::FxBlur;
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_fx115_stylize_frag, work));
    }

protected:
    static void amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi, f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
    /// Os parâmetros das faixas a partir de `i` (desfoque, tamanho, sortear, ângulo, deslocamento, velocidade, partida, ordem, semente).
    static void strip_params(ParameterRegistry& p) {
        amount(p, "motion_blur", "Desfoque de movimento", 0.3f, 0.0f, 2.0f, 0.0f, 32767.0f);
        amount(p, "strip_size", "Largura da faixa", 0.1f, 0.01f, 1.0f, 0.001f, 32767.0f);
        amount(p, "randomize_size", "Sortear a largura", 0.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        p.add_angle("strip_angle", "Ângulo das faixas", 0.0f);
        amount(p, "strip_shift", "Deslocar as faixas", 0.0f, -1.0f, 1.0f);
        amount(p, "speed", "Velocidade", 10.0f, 1.0f, 50.0f, 1.0f, 32767.0f);
        amount(p, "slow_start", "Partida lenta", 1.0f, 0.0f, 2.0f, 0.0f, 2.0f);
        p.add_enum("order", "Ordem", kStripOrder, 5, 0);
        amount(p, "seed", "Semente", 0.123f, 0.0f, 1.0f, 0.0f, 32767.0f);
    }
    static Status run(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, u32 i, f32 progress, u32 style, u32 opacity,
                      const LayerImage* other, LayerImage& out) {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 ls = layer_size(e, in);
        const f32 S = std::max(fin(e.f(i + 1), 0.1f), 0.001f) * ls.x * 0.5f;
        u.p[0] = Vec4{28.0f, 0.0f, 0.0f, static_cast<f32>(opacity)};
        u.p[1] = Vec4{fin(e.f(i + 3), 0.0f) * kRad, S, fin(e.f(i + 4), 0.0f) * S, 1.0f / std::max(fin(e.f(i + 5), 10.0f), 1.0f)};
        u.p[2] = Vec4{std::clamp(progress, 0.0f, 1.0f), std::clamp(fin(e.f(i + 6), 1.0f), 0.0f, 2.0f), static_cast<f32>(std::min(e.e(i + 7), 4u)),
                      fin(e.f(i + 8), 0.123f)};
        u.p[3] = Vec4{static_cast<f32>(style), fin(e.f(i + 2), 0.0f), 0, 0};
        u.p[10] = Vec4{other ? 1.0f : 0.0f, 0.0f, other ? std::max(other->region.w, 1.0f) : ls.x, other ? std::max(other->region.h, 1.0f) : ls.y};
        const PassTexture tex[1] = {PassTexture{other ? other->texture : in.texture, {}, CommonSampler::LinearBorder}};
        return ae_pass(ctx, in, u, ShaderId::effects_fx115_stylize_frag, "strip-slide", CommonSampler::LinearClamp, out, tex, 1);
    }
};

class StripSlide final : public FxStrip {
public:
    enum : u32 { kBackground = 0, kAmount, kStrips, kOpacity = kStrips + 9 };
    StripSlide() : FxStrip({"aurea.stylize.strip_slide_off", "StripSlide", "Estilizar", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("background", "Camada de fundo");
        amount(p, "amount", "Quantidade", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        strip_params(p);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    i32 input_layer_param() const noexcept override { return kBackground; }
    bool is_identity(const EffectEval& e) const noexcept override { return !(fin(e.f(kAmount), 0.5f) > 0.0f); }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u64 ref = e.value(kBackground).ref;
        const LayerImage* bg = ref ? ctx.layer_input(ref) : nullptr;
        return run(ctx, e, in, kStrips, fin(e.f(kAmount), 0.5f), 0u, std::min(e.e(kOpacity), 2u), bg, out);
    }
};

class StripSlideTransition final : public FxStrip {
public:
    enum : u32 { kPercent = 0, kDir, kAuto, kStyle, kStrips, kOpacity = kStrips + 9, kTo };
    StripSlideTransition() : FxStrip({"aurea.transition.strip_slide_reveal", "StripSlideTransition", "Transição", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("amount", "Progresso", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_enum("transition_dir", "Direção da transição", kStripDir, 2, 0);
        p.add_bool("auto_transition", "Transição automática", false);
        p.add_enum("style", "Estilo", kStripStyle, 3, 0);
        strip_params(p);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
        p.add_layer_ref("to", "Camada que entra");
    }
    i32 input_layer_param() const noexcept override { return kTo; }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kPercent] = ParamValue::scalar(40);
        return true;
    }
    static f32 progress(const EffectEval& e) noexcept {
        const f32 t = std::clamp(e.b(kAuto) ? fin(e.clipProgress, 0.0f) : fin(e.f(kPercent), 0.0f) * 0.01f, 0.0f, 1.0f);
        return e.e(kDir) == 1 ? 1.0f - t : t;
    }
    bool is_identity(const EffectEval& e) const noexcept override { return progress(e) <= 0.0f; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u64 ref = e.value(kTo).ref;
        const LayerImage* to = ref ? ctx.layer_input(ref) : nullptr;
        return run(ctx, e, in, kStrips, progress(e), std::min(e.e(kStyle), 2u), std::min(e.e(kOpacity), 2u), to, out);
    }
};

} // namespace

void register_fx_strip(EffectRegistry& r) {
    (void)r.add(std::make_unique<StripSlide>());
    (void)r.add(std::make_unique<StripSlideTransition>());
}

} // namespace aurea::builtin
