// =============================================================================
//  Lote "Tempo 1": FreezeFrame, GetFrame, JitterFrames, ReverseEdits,
//  ReverseClip, RepairFrames, CutToDissolve, TimeAverage, TimeWarpRGB, Trails
//  e Flicker.
//
//  Especificação por COMPORTAMENTO medido no After Effects numa pré-composição
//  cujo vermelho codifica o número do quadro (e num impulso: um quadro branco
//  no meio de pretos), lido quadro a quadro (LOTE_TEMPO1.md):
//   - congelar: quadro = início + ⌊(t − início)/N⌋·N, preso ao começo da camada;
//   - pegar quadro: o número pedido (⌊n⌋, ou os dois vizinhos misturados);
//   - inverter trechos: cada trecho de N quadros de trás para a frente; com
//     "inverter tudo", a ordem dos trechos se inverte e cada um anda para a frente;
//   - inverter clipe: t → duração − 1 − t;
//   - reparar: os quadros ruins viram o último bom antes deles;
//   - corte em dissolução: N quadros em volta do corte, p = (k+1)/(N+2) antes
//     do corte e (k+2)/(N+2) depois (o meio fica no corte),
//     peso = ½(2p)^s (espelhado na metade de cima); antes do corte o lado B é
//     o quadro corte+1, depois dele o lado A é o quadro corte−2;
//   - média: pesos iguais nos N quadros até o atual;
//   - rastro: o estado S ← b·S + (1−b)·novo (Média) ou b·S + o·novo (Somar...),
//     começando no quadro mais antigo dos N passos, o novo escalado pela opacidade;
//   - cintilação: ganho 1 + A·(onda·cos 2π(f·t + fase) + ruído suave) por canal.
//  Os efeitos de tempo são declarativos (TimeTaps.hpp): o renderer troca o
//  tempo da camada ou soma os instantes. A ordem dos parâmetros é um contrato
//  (projetos e importação).
// =============================================================================
#include "FxBlurBase.hpp"
#include "aurea/effects/TimeTaps.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;
using namespace fxblur;

constexpr const char* kFreeze = "aurea.time.freeze_frames";
constexpr const char* kGetFrame = "aurea.time.get_frame";
constexpr const char* kJitter = "aurea.time.jitter_frames";
constexpr const char* kReverseEdits = "aurea.time.reverse_edits";
constexpr const char* kReverseClip = "aurea.time.reverse_clip";
constexpr const char* kRepair = "aurea.time.repair_frames";
constexpr const char* kCutDissolve = "aurea.time.cut_to_dissolve";
constexpr const char* kAverage = "aurea.time.time_average";
constexpr const char* kWarpRgb = "aurea.time.time_warp_channels";
constexpr const char* kTrails = "aurea.time.trails_feedback";

const char* const kRepairShow[] = {"Resultado", "Quadro ruim"};
const char* const kCutShow[] = {"Resultado", "Quadros do corte", "A", "B"};
const char* const kCombine[] = {"Média", "Máximo", "Tela", "Somar", "Sobre", "Sob", "Mínimo"};
const char* const kOutOpacity[] = {"Tudo opaco", "Copiar da entrada"};

/// Efeito de tempo declarativo: quem age é o renderer (TimeTaps.hpp).
class TimeFx : public Effect {
public:
    TimeFx(const char* key, const char* name) : info_{key, name, "Tempo", EffectClass::Temporal} {}
    const EffectInfo& info() const noexcept override { return info_; }
    bool is_identity(const EffectEval&) const noexcept override { return true; }

protected:
    static void amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi, f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }

private:
    EffectInfo info_;
};

class FreezeFrame final : public TimeFx {
public:
    FreezeFrame() : TimeFx(kFreeze, "FreezeFrame") {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "freeze_frames", "Quadros congelados", 5.0f, 1.0f, 120.0f, 1.0f, 32767.0f);
        amount(p, "frame_start", "Quadro inicial", 0.0f, 0.0f, 600.0f);
    }
};

class GetFrame final : public TimeFx {
public:
    GetFrame() : TimeFx(kGetFrame, "GetFrame") {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "get_frame", "Quadro", 0.0f, 0.0f, 600.0f, 0.0f, 32767.0f);
        p.add_bool("interp_frames", "Misturar quadros", false);
    }
};

class JitterFrames final : public TimeFx {
public:
    JitterFrames() : TimeFx(kJitter, "JitterFrames") {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "edit_frame_length", "Quadros por trecho", 1.0f, 1.0f, 30.0f, 1.0f, 32767.0f);
        amount(p, "jitter_frame_dist", "Distância do tremor", 10.0f, 0.0f, 60.0f, 0.0f, 32767.0f);
        amount(p, "seed", "Semente", 0.123f, 0.0f, 1.0f, 0.0f, 32767.0f);
    }
};

class ReverseEdits final : public TimeFx {
public:
    ReverseEdits() : TimeFx(kReverseEdits, "ReverseEdits") {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "edit_frame_length", "Quadros por trecho", 5.0f, 1.0f, 60.0f, 1.0f, 32767.0f);
        amount(p, "edits_start", "Início dos trechos", 0.0f, 0.0f, 600.0f);
        p.add_bool("reverse_all", "Inverter tudo", false);
    }
};

class ReverseClip final : public TimeFx {
public:
    ReverseClip() : TimeFx(kReverseClip, "ReverseClip") {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_bool("reverse", "Inverter", true);
    }
};

class RepairFrames final : public TimeFx {
public:
    RepairFrames() : TimeFx(kRepair, "RepairFrames") {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "first_bad_frame", "Primeiro quadro ruim", 5.0f, 1.0f, 600.0f, 1.0f, 32767.0f);
        amount(p, "bad_frame_count", "Quadros ruins", 1.0f, 1.0f, 30.0f, 1.0f, 32767.0f);
        p.add_enum("show", "Mostrar", kRepairShow, 2, 0);
    }
};

class CutToDissolve final : public TimeFx {
public:
    CutToDissolve() : TimeFx(kCutDissolve, "CutToDissolve") {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "cut_point", "Quadro do corte", 5.0f, 1.0f, 600.0f, 1.0f, 32767.0f);
        amount(p, "dissolve_length", "Duração da dissolução", 6.0f, 2.0f, 60.0f, 2.0f, 32767.0f);
        amount(p, "slow_in_out", "Entrada e saída suaves", 2.0f, 0.1f, 10.0f, 0.1f, 10.0f);
        amount(p, "gamma", "Gama", 1.0f, 0.1f, 10.0f, 0.1f, 10.0f);
        p.add_enum("show", "Mostrar", kCutShow, 4, 0);
    }
};

class TimeAverage final : public TimeFx {
public:
    TimeAverage() : TimeFx(kAverage, "TimeAverage") {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "ave_over_frames", "Quadros na média", 10.0f, 1.0f, 48.0f, 1.0f, 32767.0f);
        amount(p, "brightness", "Brilho", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
    }
};

class TimeWarpRgb final : public TimeFx {
public:
    TimeWarpRgb() : TimeFx(kWarpRgb, "TimeWarpRGB") {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "red_shift_frames", "Deslocar vermelho", 1.0f, -30.0f, 30.0f);
        amount(p, "green_shift_frames", "Deslocar verde", 0.0f, -30.0f, 30.0f);
        amount(p, "blue_shift_frames", "Deslocar azul", -1.0f, -30.0f, 30.0f);
        p.add_enum("output_opacity", "Opacidade da saída", kOutOpacity, 2, 0);
    }
};

class Trails final : public TimeFx {
public:
    Trails() : TimeFx(kTrails, "Trails") {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "max_steps", "Passos", 15.0f, 2.0f, 48.0f, 2.0f, 32767.0f);
        amount(p, "prev_brightness", "Brilho dos anteriores", 0.8f, 0.0f, 1.0f, 0.0f, 32767.0f);
        p.add_color("prev_color", "Cor dos anteriores", Vec4{1, 1, 1, 1});
        p.add_enum("combine_new", "Juntar o novo", kCombine, 7, 0);
        p.add_color("new_color", "Cor do novo", Vec4{1, 1, 1, 1});
        amount(p, "new_opacity", "Opacidade do novo", 1.0f, 0.0f, 10.0f, 0.0f, 10.0f);
    }
};

// --- Flicker: ganho por canal no quadro (modo 19 de fx115_stylize.glsl) -----------
f32 hash1(f64 k, f32 seed) noexcept {
    const f64 x = std::sin(k * 12.9898 + static_cast<f64>(seed) * 78.233) * 43758.5453;
    return static_cast<f32>(x - std::floor(x));
}
/// Ruído suave no tempo (−1..1): valores sorteados a cada 1/freq s, curva de Hermite entre eles.
f32 smooth_noise(f64 t, f32 seed) noexcept {
    const f64 i = std::floor(t), u = t - i, s = u * u * (3.0 - 2.0 * u);
    return static_cast<f32>(2.0 * ((1.0 - s) * hash1(i, seed) + s * hash1(i + 1.0, seed)) - 1.0);
}

class Flicker final : public FxBlur {
public:
    Flicker() : FxBlur({"aurea.time.flicker_light", "Flicker", "Tempo", EffectClass::Neighborhood}) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_flicker_frag, work));
    }
    void declare_parameters(ParameterRegistry& p) const override {
        auto amount = [&](const char* id, const char* label, f32 def, f32 lo, f32 hi, f32 tlo, f32 thi) {
            p.add_float(id, label, def, lo, hi, kAnim);
            p.typed_range(tlo, thi);
        };
        amount("amplitude", "Amplitude", 0.2f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount("rand_luma_amp", "Aleatório no brilho", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount("rand_color_amp", "Aleatório na cor", 0.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount("rand_freq", "Frequência do aleatório", 30.0f, 0.0f, 60.0f, 0.0f, 32767.0f);
        amount("wave_amp", "Amplitude da onda", 0.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount("wave_freq", "Frequência da onda", 5.0f, 0.0f, 30.0f, 0.0f, 32767.0f);
        amount("wave_r_phase", "Fase da onda no vermelho", 0.0f, -1.0f, 1.0f, -32767.0f, 32767.0f);
        amount("wave_g_phase", "Fase da onda no verde", 0.0f, -1.0f, 1.0f, -32767.0f, 32767.0f);
        amount("wave_b_phase", "Fase da onda no azul", 0.0f, -1.0f, 1.0f, -32767.0f, 32767.0f);
        amount("red_amp", "Vermelho", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount("green_amp", "Verde", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount("blue_amp", "Azul", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount("brightness", "Brilho", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount("seed", "Semente", 0.123f, 0.0f, 1.0f, 0.0f, 32767.0f);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[0] = ParamValue::scalar(0.6f);
        return true;
    }
    /// Ganho dos três canais no instante `t` (segundos).
    static Vec4 gain(const EffectEval& e, f64 t) noexcept {
        const f32 amp = fin(e.f(0), 0.2f), luma = fin(e.f(1), 1.0f), chroma = fin(e.f(2), 0.0f), rf = std::max(fin(e.f(3), 30.0f), 0.0f);
        const f32 wa = fin(e.f(4), 0.0f), wf = fin(e.f(5), 5.0f), seed = fin(e.f(13), 0.123f), bright = fin(e.f(12), 1.0f);
        const f64 tr = t * static_cast<f64>(rf);
        const f32 nl = luma * smooth_noise(tr, seed);
        f32 g[3];
        for (u32 c = 0; c < 3; ++c) {
            const f32 ph = fin(e.f(6 + c), 0.0f);
            const f32 wave = wa * static_cast<f32>(std::cos(6.283185307179586 * (static_cast<f64>(wf) * t + static_cast<f64>(ph))));
            const f32 nc = chroma * smooth_noise(tr + 101.0 * (c + 1), seed + 0.37f * static_cast<f32>(c + 1));
            g[c] = bright * std::max(0.0f, 1.0f + amp * fin(e.f(9 + c), 1.0f) * (wave + nl + nc));
        }
        return Vec4{g[0], g[1], g[2], 1.0f};
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        u.p[0] = Vec4{19.0f, 0.0f, 0.0f, 1.0f};
        u.p[1] = gain(e, e.time_frames() / std::max(e.framesPerSecond, 1.0));
        return ae_pass(ctx, in, u, ShaderId::effects_stylize_flicker_frag, "flicker", CommonSampler::LinearClamp, out);
    }
};

// --- Tempo 2: FlickerRemove/FlickerMatch e as versões cor/fosco (modos 20 e 21) -----
// Medido: ganho = nível ÷ luma média (5/8/3) do retângulo da fonte (manter) ou média
// do retângulo da camada de referência ÷ nível (casar); na versão cor, canal a canal;
// com fosco, a média é ponderada pelo fosco (luma ou alfa) na camada inteira.
const char* const kMatteUseItems2[] = {"Luma", "Alfa"};

class FlickerFix final : public FxBlur {
public:
    FlickerFix(const char* key, const char* name, bool match, bool color, bool matte)
        : FxBlur({key, name, "Tempo", EffectClass::Neighborhood}), match_(match), color_(color), matte_(matte) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_flicker_mean_frag, work));
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_flicker_gain_frag, work));
    }
    void declare_parameters(ParameterRegistry& p) const override {
        if (match_) p.add_layer_ref("match", "Camada de referência");
        if (matte_) p.add_layer_ref("matte", "Camada do fosco");
        else {
            p.add_point2("rect_corner1", "Canto 1", Vec2{0.2083f, 0.7943f}, 0.0f, 1.0f, kAnim | kParamRelative);
            p.add_point2("rect_corner2", "Canto 2", Vec2{0.7917f, 0.2057f}, 0.0f, 1.0f, kAnim | kParamRelative);
        }
        const char* id = match_ ? (color_ ? "match_color" : "match_level") : (color_ ? "hold_color" : "hold_level");
        const char* label = match_ ? (color_ ? "Cor de referência" : "Nível de referência") : (color_ ? "Cor mantida" : "Nível mantido");
        if (color_) p.add_color(id, label, screen(127, 127, 127));
        else {
            p.add_float(id, label, 0.5f, 0.01f, 1.0f, kAnim);
            p.typed_range(0.01f, 32767.0f);
        }
        if (matte_) {
            p.add_enum("matte_use", "Usar do fosco", kMatteUseItems2, 2, 1);
            p.add_bool("invert_matte", "Inverter o fosco", false);
        }
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        const u32 i = (match_ ? 1u : 0u) + (matte_ ? 1u : 2u);
        if (color_) v[i] = ParamValue::color(0.8f, 0.45f, 0.3f, 1.0f);
        else v[i] = ParamValue::scalar(0.8f);
        return true;
    }
    i32 input_layer_param() const noexcept override { return match_ ? 0 : (matte_ ? 0 : -1); }
    u32 input_layer_count() const noexcept override { return (match_ ? 1u : 0u) + (matte_ ? 1u : 0u); }
    i32 input_layer_param_at(u32 slot) const noexcept override {
        return slot < input_layer_count() ? static_cast<i32>(slot) : -1;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 ls = layer_size(e, in);
        u32 i = 0;
        const LayerImage* ref = nullptr;
        const LayerImage* mat = nullptr;
        if (match_) { const u64 r = e.value(i++).ref; ref = r ? ctx.layer_input(r) : nullptr; }
        if (matte_) { const u64 r = e.value(i++).ref; mat = r ? ctx.layer_input(r) : nullptr; }
        Vec4 rect{0, 0, ls.x, ls.y};
        if (!matte_) {
            const Vec2 a = e.p2(i), b = e.p2(i + 1);
            rect = Vec4{fin(a.x, 0.2083f) * ls.x, fin(a.y, 0.7943f) * ls.y, fin(b.x, 0.7917f) * ls.x, fin(b.y, 0.2057f) * ls.y};
            i += 2;
        }
        const Vec4 level = color_ ? e.color(i) : Vec4{0, 0, 0, std::max(fin(e.f(i), 0.5f), 0.01f)};
        ++i;
        bool useAlpha = true, invert = false;
        if (matte_) { useAlpha = e.e(i) == 1u; invert = e.b(i + 1); i += 2; }
        const u32 opacity = std::min(e.e(i), 2u);
        if (match_ && !ref) { out = in; return OkStatus; }   // sem referência: nada a casar
        // 1) A média (1×1).
        u.p[0] = Vec4{20.0f, ref ? 1.0f : 0.0f, 0.0f, static_cast<f32>(opacity)};
        u.p[1] = rect;
        u.p[2] = Vec4{flag(matte_ && mat), flag(useAlpha), flag(invert), 0};
        u.p[10] = Vec4{0, 0, ref ? std::max(ref->region.w, 1.0f) : ls.x, ref ? std::max(ref->region.h, 1.0f) : ls.y};
        u.p[11] = Vec4{0, 0, mat ? std::max(mat->region.w, 1.0f) : ls.x, mat ? std::max(mat->region.h, 1.0f) : ls.y};
        const FGTexture mean = ctx.texture("flicker-media", 1, 1);
        const PassTexture st[3] = {PassTexture{in.texture, {}, CommonSampler::LinearClamp},
                                   PassTexture{ref ? ref->texture : in.texture, {}, CommonSampler::LinearBorder},
                                   PassTexture{mat ? mat->texture : in.texture, {}, CommonSampler::LinearBorder}};
        if (ctx.fullscreen_pass("flicker-media", PassStage::Effects, mean, ShaderId::effects_stylize_flicker_mean_frag, st, 3, &u, sizeof(u)) == kInvalidIndex)
            return Errc::PipelineCompileFailed;
        // 2) O ganho.
        u.p[0] = Vec4{21.0f, 0.0f, 0.0f, static_cast<f32>(opacity)};
        u.p[3] = Vec4{static_cast<f32>((match_ ? 2u : 0u) + (color_ ? 1u : 0u)), 0, 0, 0};
        u.p[4] = color_ ? Vec4{level.x, level.y, level.z, 0.0f} : level;
        const PassTexture tex[3] = {PassTexture{in.texture, {}, CommonSampler::LinearClamp}, PassTexture{in.texture, {}, CommonSampler::LinearClamp},
                                    PassTexture{mean, {}, CommonSampler::NearestClamp}};
        return ae_pass(ctx, in, u, ShaderId::effects_stylize_flicker_gain_frag, "flicker-ganho", CommonSampler::LinearClamp, out, tex, 3);
    }

private:
    bool match_, color_, matte_;
};

// --- Tempo 3: MotionDetect (modo 22) -------------------------------------------------
// Medido: d = |atual − anterior| (ou só o que clareou/escureceu), d·brilho +
// clarear·(1 − d), saturação em volta da luma 5/8/3; juntar com a fonte por
// multiplicar, somar, tela, diferença, sobrepor ou subtrair.
const char* const kMotionItems[] = {"Tudo", "Mais claro", "Mais escuro"};
const char* const kMotionCombine[] = {"Só o movimento", "Multiplicar", "Somar", "Tela", "Diferença", "Sobrepor", "Subtrair"};

class MotionDetectFx final : public FxBlur {
public:
    enum : u32 { kDelay = 0, kBright, kOffset, kSat, kMotion, kCombine, kInOpacity, kOutOpacityParam };
    MotionDetectFx() : FxBlur({"aurea.time.motion_detect_frames", "MotionDetect", "Tempo", EffectClass::Neighborhood}) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_motion_detect_frag, work));
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("delay_frames", "Quadros de atraso", 1.0f, 1.0f, 30.0f, kAnim);
        p.typed_range(1.0f, 1200.0f);
        p.add_float("brightness", "Brilho", 1.0f, 0.0f, 10.0f, kAnim);
        p.typed_range(0.0f, 32767.0f);
        p.add_float("offset_darks", "Clarear escuros", 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(-8.0f, 2.0f);
        p.add_float("saturation", "Saturação", 1.0f, 0.0f, 4.0f, kAnim);
        p.typed_range(-2.0f, 10.0f);
        p.add_enum("motion", "Movimento", kMotionItems, 3, 0);
        p.add_enum("combine", "Juntar", kMotionCombine, 7, 0);
        p.add_enum("input_opacity", "Opacidade da entrada", kOpacityItems, 3, 1);
        p.add_enum("output_opacity", "Opacidade da saída", kOutOpacity, 2, 0);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kBright] = ParamValue::scalar(4.0f);
        return true;
    }
    bool wants_history() const noexcept override { return true; }
    f64 history_delay_frames(const EffectEval& e) const noexcept override {
        return std::clamp(std::round(static_cast<f64>(fin(e.f(kDelay), 1.0f))), 1.0, 1200.0);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const LayerImage& past = ctx.history();
        const bool has = past.valid();
        AeUniforms u = ae_uniforms(e, in);
        u.p[0] = Vec4{22.0f, 0.0f, 0.0f, static_cast<f32>(std::min(e.e(kInOpacity), 2u))};
        u.p[1] = Vec4{std::max(fin(e.f(kBright), 1.0f), 0.0f), std::clamp(fin(e.f(kOffset), 0.0f), -8.0f, 2.0f),
                      fin(e.f(kSat), 1.0f), static_cast<f32>(std::min(e.e(kMotion), 2u))};
        u.p[2] = Vec4{static_cast<f32>(std::min(e.e(kCombine), 6u)), flag(has), flag(e.e(kOutOpacityParam) == 1u), 0};
        u.p[5] = has ? EffectBuildContext::uv_map(in.region, past.region) : Vec4{1, 1, 0, 0};
        const PassTexture tex[1] = {PassTexture{has ? past.texture : in.texture, {}, CommonSampler::LinearBorder}};
        return ae_pass(ctx, in, u, ShaderId::effects_stylize_motion_detect_frag, "motion-detect", CommonSampler::LinearClamp, out, tex, 1);
    }
};

// --- O plano dos instantes (TimeTaps.hpp) -------------------------------------------
f32 vf(const ParamValue* v, u32 n, u32 i, f32 def) noexcept {
    return i < n && std::isfinite(v[i].v[0]) ? v[i].v[0] : def;
}

/// Peso do lado B no corte em dissolução: ½(2p)^s, espelhado (medido).
f64 cut_weight(f64 p, f64 s) noexcept {
    p = std::clamp(p, 0.0, 1.0);
    return p < 0.5 ? 0.5 * std::pow(2.0 * p, s) : 1.0 - 0.5 * std::pow(2.0 * (1.0 - p), s);
}

/// Toques por canal quando a cor não é cinza; um só (máscara 0) quando é.
void push_colored(std::vector<time_taps::Tap>& out, f64 at, f32 w, Vec3 c) {
    if (std::fabs(c.x - c.y) < 1e-4f && std::fabs(c.y - c.z) < 1e-4f) {
        out.push_back({at, w * c.x, Vec3{0, 0, 0}});
        return;
    }
    out.push_back({at, w * c.x, Vec3{1, 0, 0}});
    out.push_back({at, w * c.y, Vec3{0, 1, 0}});
    out.push_back({at, w * c.z, Vec3{0, 0, 1}});
}

} // namespace
} // namespace aurea::builtin

namespace aurea::time_taps {
using namespace aurea::builtin;

bool handles(EffectTypeId t) noexcept {
    static const EffectTypeId kTypes[] = {effect_type_id(kFreeze), effect_type_id(kGetFrame), effect_type_id(kJitter),
        effect_type_id(kReverseEdits), effect_type_id(kReverseClip), effect_type_id(kRepair), effect_type_id(kCutDissolve),
        effect_type_id(kAverage), effect_type_id(kWarpRgb), effect_type_id(kTrails)};
    for (const EffectTypeId k : kTypes) if (k == t) return true;
    return false;
}

bool plan(EffectTypeId t, const ParamValue* v, u32 n, i64 elapsed, i64 duration, std::vector<Tap>& out) noexcept {
    out.clear();
    const f64 e = static_cast<f64>(elapsed);
    const f64 last = static_cast<f64>(std::max<i64>(duration, 1) - 1);
    const auto clampf = [&](f64 a) { return std::clamp(std::floor(a + 1e-6), 0.0, last); };
    const auto one = [&](f64 a) { out.push_back({clampf(a), 1.0f, Vec3{0, 0, 0}}); return clampf(a) != e; };
    if (t == effect_type_id(kFreeze)) {
        const f64 N = std::max(1.0, std::round(static_cast<f64>(vf(v, n, 0, 5.0f)))), s = vf(v, n, 1, 0.0f);
        return one(s + std::floor((e - s) / N) * N);
    }
    if (t == effect_type_id(kGetFrame)) {
        const f64 g = std::max(0.0, static_cast<f64>(vf(v, n, 0, 0.0f)));
        const f64 lo = std::floor(g), fr = g - lo;
        if (n > 1 && v[1].as_bool() && fr > 1e-3) {
            out.push_back({clampf(lo), static_cast<f32>(1.0 - fr), Vec3{0, 0, 0}});
            out.push_back({clampf(lo + 1.0), static_cast<f32>(fr), Vec3{0, 0, 0}});
            return true;
        }
        return one(lo);
    }
    if (t == effect_type_id(kJitter)) {
        const f64 L = std::max(1.0, std::round(static_cast<f64>(vf(v, n, 0, 1.0f)))), d = std::max(0.0f, vf(v, n, 1, 10.0f));
        const f64 group = std::floor(e / L);
        const f64 off = std::round((2.0 * hash1(group, vf(v, n, 2, 0.123f)) - 1.0) * d);
        return one(e + off);
    }
    if (t == effect_type_id(kReverseEdits)) {
        const f64 L = std::max(1.0, std::round(static_cast<f64>(vf(v, n, 0, 5.0f)))), s = vf(v, n, 1, 0.0f);
        const f64 seg = std::floor((e - s) / L), s0 = s + seg * L;
        if (n > 2 && v[2].as_bool()) {
            const f64 lastSeg = std::floor((last - s) / L);
            return one(s + (lastSeg - seg) * L + (e - s0));
        }
        return one(2.0 * s0 + L - 1.0 - e);
    }
    if (t == effect_type_id(kReverseClip)) {
        if (n > 0 && !v[0].as_bool()) return false;
        return one(last - e);
    }
    if (t == effect_type_id(kRepair)) {
        const f64 F = std::round(static_cast<f64>(vf(v, n, 0, 5.0f))), C = std::max(1.0, std::round(static_cast<f64>(vf(v, n, 1, 1.0f))));
        if (n > 2 && v[2].as_enum() == 1) return one(F);
        if (e < F || e >= F + C) return false;
        return one(F - 1.0);
    }
    if (t == effect_type_id(kCutDissolve)) {
        const f64 c = std::round(static_cast<f64>(vf(v, n, 0, 5.0f)));
        const i64 L = std::max<i64>(2, std::llround(vf(v, n, 1, 6.0f)));
        const f64 s = std::clamp(static_cast<f64>(vf(v, n, 2, 2.0f)), 0.1, 10.0);
        const u32 show = n > 4 ? v[4].as_enum() : 0u;
        const f64 start = c - static_cast<f64>(L / 2);
        const f64 A = e < c ? e : c - 2.0, B = e < c ? c + 1.0 : e;
        if (show == 1) return one(e < c ? c - 1.0 : c);
        const bool inside = e >= start && e < start + static_cast<f64>(L);
        if (show == 2) return one(e < c ? e : (inside ? A : e));
        if (show == 3) return one(e >= c ? e : (inside ? B : e));
        if (!inside) return false;
        const f64 w = cut_weight((e - start + (e < c ? 1.0 : 2.0)) / static_cast<f64>(L + 2), s);
        out.push_back({clampf(A), static_cast<f32>(1.0 - w), Vec3{0, 0, 0}});
        out.push_back({clampf(B), static_cast<f32>(w), Vec3{0, 0, 0}});
        return true;
    }
    if (t == effect_type_id(kAverage)) {
        const i64 N = std::clamp<i64>(std::llround(vf(v, n, 0, 10.0f)), 1, kMaxTaps);
        const f32 w = std::max(0.0f, vf(v, n, 1, 1.0f)) / static_cast<f32>(N);
        if (N == 1 && std::fabs(w - 1.0f) < 1e-6f) return false;
        for (i64 k = 0; k < N; ++k) out.push_back({clampf(e - static_cast<f64>(k)), w, Vec3{0, 0, 0}});
        return true;
    }
    if (t == effect_type_id(kWarpRgb)) {
        bool any = false;
        for (u32 c = 0; c < 3; ++c) {
            const f64 sft = vf(v, n, c, c == 0 ? 1.0f : c == 1 ? 0.0f : -1.0f);
            const f64 lo = std::floor(sft), fr = sft - lo;
            Vec3 m{0, 0, 0};
            (c == 0 ? m.x : c == 1 ? m.y : m.z) = 1.0f;
            any = any || std::fabs(sft) > 1e-4;
            out.push_back({clampf(e + lo), static_cast<f32>(fr > 1e-3 ? 1.0 - fr : 1.0), m});
            if (fr > 1e-3) out.push_back({clampf(e + lo + 1.0), static_cast<f32>(fr), m});
        }
        return any;
    }
    if (t == effect_type_id(kTrails)) {
        const i64 N = std::clamp<i64>(std::llround(vf(v, n, 0, 15.0f)), 2, kMaxTaps / 3);
        const f64 b = std::max(0.0f, vf(v, n, 1, 0.8f));
        const Vec4 pc = n > 2 ? v[2].as_color() : Vec4{1, 1, 1, 1};
        const u32 op = n > 3 ? v[3].as_enum() : 0u;
        const Vec4 nc = n > 4 ? v[4].as_color() : Vec4{1, 1, 1, 1};
        const f64 o = std::max(0.0f, vf(v, n, 5, 1.0f));
        Vec3 col{nc.x, nc.y, nc.z};
        for (i64 k = 0; k < N; ++k) {
            const bool oldest = k == N - 1;
            f64 w;
            if (op == 0 || op == 6) w = oldest ? std::pow(b, static_cast<f64>(k)) : (1.0 - b) * std::pow(b, static_cast<f64>(k)) * (k == 0 ? o : 1.0);
            else if (op == 5) w = oldest ? std::pow(b, static_cast<f64>(k)) : (1.0 - b) * o * std::pow(b, static_cast<f64>(k));
            else if (op == 4) {
                const f64 q = std::max(0.0, 1.0 - o) * b;
                w = oldest ? std::pow(q, static_cast<f64>(k)) : std::min(o, 1.0) * std::pow(q, static_cast<f64>(k));
            } else w = (k == 0 ? o : 1.0) * std::pow(b, static_cast<f64>(k));
            if (w < 1e-4) { if (oldest) break; continue; }
            push_colored(out, clampf(e - static_cast<f64>(k)), static_cast<f32>(w), col);
            col = Vec3{col.x * pc.x, col.y * pc.y, col.z * pc.z};
        }
        return true;
    }
    return false;
}

} // namespace aurea::time_taps

namespace aurea::builtin {

void register_fx_time(EffectRegistry& r) {
    (void)r.add(std::make_unique<FreezeFrame>());
    (void)r.add(std::make_unique<GetFrame>());
    (void)r.add(std::make_unique<JitterFrames>());
    (void)r.add(std::make_unique<ReverseEdits>());
    (void)r.add(std::make_unique<ReverseClip>());
    (void)r.add(std::make_unique<RepairFrames>());
    (void)r.add(std::make_unique<CutToDissolve>());
    (void)r.add(std::make_unique<TimeAverage>());
    (void)r.add(std::make_unique<TimeWarpRgb>());
    (void)r.add(std::make_unique<Trails>());
    (void)r.add(std::make_unique<Flicker>());
    (void)r.add(std::make_unique<FlickerFix>("aurea.time.flicker_remove_level", "FlickerRemove", false, false, false));
    (void)r.add(std::make_unique<FlickerFix>("aurea.time.flicker_remove_color", "FlickerRemoveColor", false, true, false));
    (void)r.add(std::make_unique<FlickerFix>("aurea.time.flicker_remove_matte", "FlickerRemoveMatte", false, false, true));
    (void)r.add(std::make_unique<FlickerFix>("aurea.time.flicker_remove_matte_color", "FlickerRmMatteColor", false, true, true));
    (void)r.add(std::make_unique<FlickerFix>("aurea.time.flicker_match_level", "FlickerMatch", true, false, false));
    (void)r.add(std::make_unique<FlickerFix>("aurea.time.flicker_match_color", "FlickerMatchColor", true, true, false));
    (void)r.add(std::make_unique<FlickerFix>("aurea.time.flicker_match_matte", "FlickerMatchMatte", true, false, true));
    (void)r.add(std::make_unique<FlickerFix>("aurea.time.flicker_match_matte_color", "FlickerMchMatteColor", true, true, true));
    (void)r.add(std::make_unique<MotionDetectFx>());
}

} // namespace aurea::builtin
