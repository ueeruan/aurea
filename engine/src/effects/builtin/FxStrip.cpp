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
#include "aurea/timeline/Layer.hpp"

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
    FxStrip(EffectInfo i, ShaderId shader) noexcept : FxBlur(i), shader_(shader) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(shader_, work));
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
        return ae_pass(ctx, in, u, ShaderId::effects_stylize_strip_slide_frag, "strip-slide", CommonSampler::LinearClamp, out, tex, 1);
    }

    const ShaderId shader_; ///< o shader só deste efeito (effects/stylize)
};

class StripSlide final : public FxStrip {
public:
    enum : u32 { kBackground = 0, kAmount, kStrips, kOpacity = kStrips + 9 };
    StripSlide() : FxStrip({"aurea.stylize.strip_slide_off", "StripSlide", "Estilizar", EffectClass::Neighborhood}, ShaderId::effects_stylize_strip_slide_frag) {}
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
    StripSlideTransition() : FxStrip({"aurea.transition.strip_slide_reveal", "StripSlideTransition", "Transição", EffectClass::Neighborhood}, ShaderId::effects_stylize_strip_slide_frag) {}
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

// --- FlutterCut: cortes rápidos entre os dois clipes (medido quadro a quadro) ---------
// Ciclo = [cores antes da saída] saída [cores depois da saída][depois de ambos]
//         entrada [cores depois da entrada][depois de ambos];
// comprimento de cada clipe no ciclo = arredonda(início + (fim − início)·s^aceleração),
// s = quadro do começo do ciclo ÷ duração do clipe. Inverter: um clipe, os dois ou o
// padrão próprio (normais antes, invertidos, normais depois), contado em quadros.
const char* const kColorPos[] = {"Antes da saída", "Depois da saída", "Depois da entrada", "Depois de ambos"};
const char* const kInvertItems[] = {"Nenhum", "Clipe que sai", "Clipe que entra", "Os dois", "Padrão próprio"};

class FlutterCut final : public FxStrip {
public:
    enum : u32 { kFromStart = 0, kFromEnd, kFromAccel, kToStart, kToEnd, kToAccel, kColor1, kColor1Frames, kColor1Pos, kColor2, kColor2Frames, kColor2Pos,
                 kInvert, kInvertLength, kNormalBefore, kNormalAfter, kBackground };
    FlutterCut() : FxStrip({"aurea.transition.flutter_cut_frames", "FlutterCut", "Transição", EffectClass::Neighborhood}, ShaderId::effects_stylize_flutter_cut_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "from_start_frames", "Saída: quadros no início", 2.0f, 0.0f, 30.0f, 0.0f, 32767.0f);
        amount(p, "from_end_frames", "Saída: quadros no fim", 2.0f, 0.0f, 30.0f, 0.0f, 32767.0f);
        amount(p, "from_acceleration", "Saída: aceleração", 1.0f, 0.1f, 5.0f, 0.01f, 32767.0f);
        amount(p, "to_start_frames", "Entrada: quadros no início", 2.0f, 0.0f, 30.0f, 0.0f, 32767.0f);
        amount(p, "to_end_frames", "Entrada: quadros no fim", 2.0f, 0.0f, 30.0f, 0.0f, 32767.0f);
        amount(p, "to_acceleration", "Entrada: aceleração", 1.0f, 0.1f, 5.0f, 0.01f, 32767.0f);
        p.add_color("color1", "Cor 1", Vec4{0, 0, 0, 1});
        amount(p, "color1_frames", "Quadros da cor 1", 0.0f, 0.0f, 30.0f, 0.0f, 32767.0f);
        p.add_enum("color1_position", "Posição da cor 1", kColorPos, 4, 3);
        p.add_color("color2", "Cor 2", Vec4{1, 1, 1, 1});
        amount(p, "color2_frames", "Quadros da cor 2", 0.0f, 0.0f, 30.0f, 0.0f, 32767.0f);
        p.add_enum("color2_position", "Posição da cor 2", kColorPos, 4, 3);
        p.add_enum("invert", "Inverter", kInvertItems, 5, 0);
        amount(p, "invert_length", "Quadros invertidos", 1.0f, 1.0f, 30.0f, 1.0f, 32767.0f);
        amount(p, "normal_before", "Normais antes", 1.0f, 0.0f, 30.0f, 0.0f, 32767.0f);
        amount(p, "normal_after", "Normais depois", 0.0f, 0.0f, 30.0f, 0.0f, 32767.0f);
        p.add_layer_ref("background", "Camada que entra");
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kFromStart] = ParamValue::scalar(0.0f);   // a prévia mostra o quadro da entrada
        v[kFromEnd] = ParamValue::scalar(0.0f);
        return true;
    }
    i32 input_layer_param() const noexcept override { return kBackground; }
    /// O que o quadro `f` (desde o início do clipe, de `total`) mostra: 0 saída, 1 entrada, 2 cor 1, 3 cor 2; e se inverte.
    static void pick(const EffectEval& e, i64 f, i64 total, u32& what, bool& invert) noexcept {
        const auto len = [&](u32 a, u32 b, u32 acc, f64 s) {
            const f64 k = std::pow(std::clamp(s, 0.0, 1.0), std::max(static_cast<f64>(fin(e.f(acc), 1.0f)), 0.01));
            return std::max<i64>(0, std::llround(fin(e.f(a), 2.0f) + (fin(e.f(b), 2.0f) - fin(e.f(a), 2.0f)) * k));
        };
        const i64 c1 = std::max<i64>(0, std::llround(fin(e.f(kColor1Frames), 0.0f))), c2 = std::max<i64>(0, std::llround(fin(e.f(kColor2Frames), 0.0f)));
        const u32 p1 = std::min(e.e(kColor1Pos), 3u), p2 = std::min(e.e(kColor2Pos), 3u);
        what = 0;
        i64 start = 0;
        for (u32 guard = 0; guard < 100000; ++guard) {
            const f64 s = total > 0 ? static_cast<f64>(start) / static_cast<f64>(total) : 0.0;
            const i64 nf = len(kFromStart, kFromEnd, kFromAccel, s), nt = len(kToStart, kToEnd, kToAccel, s);
            // Segmentos do ciclo, na ordem medida.
            struct Seg { u32 what; i64 n; };
            Seg seg[10];
            u32 n = 0;
            const auto colors = [&](u32 pos) { if (p1 == pos && c1) seg[n++] = {2, c1}; if (p2 == pos && c2) seg[n++] = {3, c2}; };
            colors(0); seg[n++] = {0, nf}; colors(1); colors(3); seg[n++] = {1, nt}; colors(2); colors(3);
            i64 cyc = 0;
            for (u32 k = 0; k < n; ++k) cyc += seg[k].n;
            if (cyc <= 0) { what = 0; break; }
            if (f < start + cyc) {
                i64 at = f - start;
                for (u32 k = 0; k < n; ++k) { if (at < seg[k].n) { what = seg[k].what; break; } at -= seg[k].n; }
                break;
            }
            start += cyc;
        }
        const u32 inv = std::min(e.e(kInvert), 4u);
        if (inv == 4u) {
            const i64 nb = std::max<i64>(0, std::llround(fin(e.f(kNormalBefore), 1.0f))), ni = std::max<i64>(1, std::llround(fin(e.f(kInvertLength), 1.0f)));
            const i64 na = std::max<i64>(0, std::llround(fin(e.f(kNormalAfter), 0.0f))), per = nb + ni + na;
            const i64 r = ((f % per) + per) % per;
            invert = r >= nb && r < nb + ni;
        } else {
            invert = (inv == 1u && what == 0) || (inv == 2u && what == 1) || (inv == 3u && what <= 1);
        }
    }
    void resolve_resources(EffectEval& e) const noexcept override {
        u32 what = 0;
        bool inv = false;
        i64 total = 0, f = 0;
        if (e.layer) {
            total = std::max<i64>(1, e.layer->end.value - e.layer->start.value);
            f = std::clamp<i64>(std::llround(static_cast<f64>(e.clipProgress) * static_cast<f64>(total)), 0, total - 1);
        }
        pick(e, f, total, what, inv);
        e.auxInfo = Vec4{static_cast<f32>(what), inv ? 1.0f : 0.0f, 0, 0};
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u64 ref = e.value(kBackground).ref;
        const LayerImage* bg = ref ? ctx.layer_input(ref) : nullptr;
        const Vec2 ls = layer_size(e, in);
        AeUniforms u = ae_uniforms(e, in);
        const u32 what = static_cast<u32>(e.auxInfo.x + 0.5f);
        const Vec4 c = encoded(e.color(what == 3 ? kColor2 : kColor1));
        u.p[0] = Vec4{29.0f, 0.0f, 0.0f, 1.0f};
        u.p[1] = Vec4{static_cast<f32>(what), e.auxInfo.y, 0, 0};
        u.p[2] = Vec4{c.x, c.y, c.z, 1.0f};
        u.p[10] = Vec4{bg ? 1.0f : 0.0f, 0.0f, bg ? std::max(bg->region.w, 1.0f) : ls.x, bg ? std::max(bg->region.h, 1.0f) : ls.y};
        const PassTexture tex[1] = {PassTexture{bg ? bg->texture : in.texture, {}, CommonSampler::LinearBorder}};
        return ae_pass(ctx, in, u, shader_, "flutter-cut", CommonSampler::LinearClamp, out, tex, 1);
    }
};

} // namespace

void register_fx_strip(EffectRegistry& r) {
    (void)r.add(std::make_unique<StripSlide>());
    (void)r.add(std::make_unique<StripSlideTransition>());
    (void)r.add(std::make_unique<FlutterCut>());
}

} // namespace aurea::builtin
