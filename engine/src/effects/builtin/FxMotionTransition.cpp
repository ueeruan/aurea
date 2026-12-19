// =============================================================================
//  Lote "Transições 3": transições de movimento entre a camada e uma camada de
//  fundo (SwishPan, CardFlip, Swish3D), no shader de estilizar (modo 15).
//
//  Especificação por COMPORTAMENTO medido no After Effects com a imagem de
//  coordenadas (azul = peso) sobre preto, e o contrário (LOTE_MOTION_TR.md).
//   - SwishPan: a camada sai deslizando a largura × curva; o fundo entra do outro
//     lado (largura × (1 − curva)); a curva é a mesma da Dissolve;
//   - CardFlip: carta girando π × voltas × curva, foco = largura/(2 × perspectiva);
//     a frente mostra a camada e o verso o fundo;
//   - Swish3D: a camada aproxima (escala da amostra 1 − 0,98·z·curva) e o fundo vem
//     de longe (1 + 1,04·z·(1 − curva)), com giro, deslocamento, escala e
//     cisalhamento na mesma proporção; mistura pela curva.
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "Fx115Base.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;

const char* const kTransitionDir[] = {"Sair para o fundo", "Entrar do fundo"};
const char* const kDirections[] = {"Esquerda", "Direita", "Para cima", "Para baixo"};
const char* const kOpacityItems[] = {"Tudo opaco", "Normal", "Como pré-multiplicado"};
const char* const kWrap[] = {"Nenhuma", "Repetir", "Refletir"};
const char* const kFadeItems[] = {"Saída e entrada", "Só a saída", "Só a entrada"};
const char* const kSwishMode[] = {"Desfoque", "Croma"};

/// Curva de entrada/saída lenta medida: aceleração constante até devagar-no-início ÷ 2,
/// velocidade constante, e desaceleração a partir de 1 − devagar-no-fim ÷ 2.
f32 slow_curve(f32 t, f32 slowIn, f32 slowOut) noexcept {
    const f32 a = 0.5f * std::clamp(slowIn, 0.0f, 1.0f), b = 0.5f * std::clamp(slowOut, 0.0f, 1.0f);
    const f32 v = 1.0f / (1.0f - 0.5f * a - 0.5f * b);
    t = std::clamp(t, 0.0f, 1.0f);
    if (t < a) return v * t * t / (2.0f * a);
    if (t > 1.0f - b) return 1.0f - v * (1.0f - t) * (1.0f - t) / (2.0f * b);
    return v * (0.5f * a + t - a);
}

class MotionTr : public Effect {
public:
    MotionTr(EffectInfo i, ShaderId shader) noexcept : info_(i), shader_(shader) {}
    const EffectInfo& info() const noexcept override { return info_; }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(shader_, work));
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[percent_index()] = ParamValue::scalar(40);
        return true;
    }

protected:
    virtual u32 percent_index() const noexcept { return 2; }
    static void amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi, f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
    static void head(ParameterRegistry& p, const char* percentId) {
        p.add_enum("transition_dir", "Direção da transição", kTransitionDir, 2, 0);
        p.add_bool("auto_transition", "Transição automática", false);
        p.add_float(percentId, "Progresso", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
    }
    /// "Entrar do fundo" corre o tempo ao contrário.
    static f32 progress(const EffectEval& e, u32 percent) noexcept {
        const f32 t = std::clamp(e.b(1) ? fin(e.clipProgress, 0.0f) : fin(e.f(percent), 0.0f) * 0.01f, 0.0f, 1.0f);
        return e.e(0) == 1 ? 1.0f - t : t;
    }
    Status run(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, u32 bgParam, AeUniforms& u, u32 opacity,
               LayerImage& out) const {
        const u64 ref = e.value(bgParam).ref;
        const LayerImage* bg = ref ? ctx.layer_input(ref) : nullptr;
        const Vec2 ls = layer_size(e, in);
        u.p[10] = Vec4{bg ? 1.0f : 0.0f, 0.0f, bg ? std::max(bg->region.w, 1.0f) : ls.x, bg ? std::max(bg->region.h, 1.0f) : ls.y};
        u.p[0] = Vec4{15.0f, 0.0f, 0.0f, static_cast<f32>(opacity)};
        const PassTexture tex[2] = {PassTexture{bg ? bg->texture : in.texture, {}, CommonSampler::LinearBorder},
                                    PassTexture{in.texture, {}, CommonSampler::LinearClamp}};
        return ae_pass(ctx, in, u, shader_, "motion-tr", CommonSampler::LinearClamp, out, tex, 2);
    }

private:
    EffectInfo info_;
    ShaderId shader_; ///< o shader só deste efeito (effects/stylize)
};

// --- SwishPan --------------------------------------------------------------------
class SwishPan final : public MotionTr {
public:
    enum : u32 { kDirT = 0, kAuto, kPercent, kDirection, kBlur, kOverlap, kSlowIn, kSlowOut, kOpacity, kSwishAuto, kBackground };
    SwishPan() : MotionTr({"aurea.transition.swish_pan_slide", "SwishPan", "Transição", EffectClass::Domain}, ShaderId::effects_stylize_swish_pan_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        head(p, "wipe_percent");
        p.add_enum("direction", "Direção", kDirections, 4, 0);
        amount(p, "blur_amount", "Desfoque", 480.0f, 0.0f, 2000.0f, 0.0f, 32767.0f);
        amount(p, "overlap", "Sobreposição", 0.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount(p, "slow_in", "Devagar no início", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "slow_out", "Devagar no fim", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
        p.add_bool("swish_auto_trans", "Swish automático", false);
        p.add_layer_ref("background", "Camada de fundo");
    }
    i32 input_layer_param() const noexcept override { return static_cast<i32>(kBackground); }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const f32 c = slow_curve(progress(e, kPercent), fin(e.f(kSlowIn), 0.5f), fin(e.f(kSlowOut), 0.5f));
        const u32 d = std::min(e.e(kDirection), 3u);
        const Vec2 dir = d == 0 ? Vec2{1, 0} : d == 1 ? Vec2{-1, 0} : d == 2 ? Vec2{0, 1} : Vec2{0, -1};
        u.p[1] = Vec4{c, dir.x, dir.y, std::clamp(fin(e.f(kOverlap), 0.0f), 0.0f, 1.0f)};
        return run(ctx, e, in, kBackground, u, std::min(e.e(kOpacity), 2u), out);
    }
};

// --- CardFlip --------------------------------------------------------------------
class CardFlip final : public MotionTr {
public:
    enum : u32 { kDirT = 0, kAuto, kAmount, kSlowIn, kSlowOut, kRevs, kSpinDir, kShift, kShiftDir, kPersp, kShadowColor, kShadowOpacity,
                 kShadowBlur, kShadowX, kShadowY, kOpacity, kBackground };
    CardFlip() : MotionTr({"aurea.transition.card_flip_spin", "CardFlip", "Transição", EffectClass::Domain}, ShaderId::effects_stylize_card_flip_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        head(p, "amount");
        amount(p, "slow_in", "Devagar no início", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "slow_out", "Devagar no fim", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "revolutions", "Voltas", 1.0f, 0.0f, 10.0f);
        p.add_enum("spin_direction", "Sentido do giro", kDirections, 4, 0);
        amount(p, "shift", "Afastar", 0.0f, 0.0f, 2.0f);
        p.add_enum("shift_direction", "Direção do afastamento", kDirections, 4, 0);
        amount(p, "perspective_amount", "Perspectiva", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        p.add_color("shadow_color", "Cor da sombra", Vec4{0, 0, 0, 1});
        amount(p, "shadow_opacity", "Opacidade da sombra", 2.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "shadow_blur", "Desfoque da sombra", 0.088f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount(p, "shadow_shift_x", "Sombra X", 0.0f, -1.0f, 1.0f);
        amount(p, "shadow_shift_y", "Sombra Y", 0.0f, -1.0f, 1.0f);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
        p.add_layer_ref("background", "Camada de fundo");
    }
    i32 input_layer_param() const noexcept override { return static_cast<i32>(kBackground); }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 L = layer_size(e, in);
        const f32 c = slow_curve(progress(e, kAmount), fin(e.f(kSlowIn), 0.5f), fin(e.f(kSlowOut), 0.5f));
        const u32 sd = std::min(e.e(kSpinDir), 3u), hd = std::min(e.e(kShiftDir), 3u);
        const bool vertical = sd >= 2;
        const f32 sign = (sd == 0 || sd == 2) ? 1.0f : -1.0f;
        const f32 persp = std::max(fin(e.f(kPersp), 1.0f), 1e-3f);
        const f32 f = 0.5f * L.x / persp; // medido: o foco segue a largura também no giro vertical
        u.p[1] = Vec4{3.14159265f * fin(e.f(kRevs), 1.0f) * c * sign, flag(vertical), f, 0};
        // Afastar: as duas se afastam na primeira metade e voltam na segunda.
        const f32 s = fin(e.f(kShift), 0.0f) * 4.0f * c * (1.0f - c);
        const Vec2 hv = hd == 0 ? Vec2{-1, 0} : hd == 1 ? Vec2{1, 0} : hd == 2 ? Vec2{0, -1} : Vec2{0, 1};
        u.p[2] = Vec4{hv.x * s * L.x, hv.y * s * L.y, 0, 0};
        return run(ctx, e, in, kBackground, u, std::min(e.e(kOpacity), 2u), out);
    }
    u32 percent_index() const noexcept override { return kAmount; }
};

// --- Swish3D ---------------------------------------------------------------------
class Swish3D final : public MotionTr {
public:
    enum : u32 { kMode = 0, kDirT, kAuto, kPercent, kCenter, kMotionBlur, kZ, kRotate, kSwivel, kTilt, kPersp, kShiftX, kShiftY, kScale, kScaleX,
                 kScaleY, kShearX, kShearY, kRelFrom, kRelTo, kFade, kFadeMid, kSlowIn, kSlowOut, kWrapFromX, kWrapFromY, kWrapToX, kWrapToY,
                 kFilter, kBright, kMidBright, kSwishAuto, kBackground };
    Swish3D() : MotionTr({"aurea.transition.swish_3d_move", "Swish3D", "Transição", EffectClass::Domain}, ShaderId::effects_stylize_swish_3d_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_enum("mode", "Modo", kSwishMode, 2, 0);
        p.add_enum("transition_dir", "Direção da transição", kTransitionDir, 2, 0);
        p.add_bool("auto_transition", "Transição automática", false);
        p.add_float("wipe_percent", "Progresso", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_point2("center", "Centro", Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        amount(p, "motion_blur", "Desfoque de movimento", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "z_dist", "Distância", 0.5f, -1.0f, 4.0f);
        p.add_angle("rotate", "Girar", 0.0f);
        p.add_angle("swivel", "Virar", 0.0f);
        p.add_angle("tilt", "Inclinar", 0.0f);
        amount(p, "perspective_amount", "Perspectiva", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "shift_x", "Deslocar X", 0.0f, -4.0f, 4.0f);
        amount(p, "shift_y", "Deslocar Y", 0.0f, -4.0f, 4.0f);
        amount(p, "scale", "Escala", 1.0f, 0.05f, 8.0f, 0.001f, 32767.0f);
        amount(p, "scale_rel_x", "Escala relativa X", 1.0f, 0.05f, 4.0f, 0.001f, 32767.0f);
        amount(p, "scale_rel_y", "Escala relativa Y", 1.0f, 0.05f, 4.0f, 0.001f, 32767.0f);
        amount(p, "shear_x", "Cisalhar X", 0.0f, -4.0f, 4.0f);
        amount(p, "shear_y", "Cisalhar Y", 0.0f, -4.0f, 4.0f);
        amount(p, "rel_amp_from", "Força na saída", 1.0f, -4.0f, 4.0f);
        amount(p, "rel_amp_to", "Força na entrada", -1.0f, -4.0f, 4.0f);
        p.add_enum("fade", "Esmaecer", kFadeItems, 3, 0);
        amount(p, "fade_mid_time", "Meio do esmaecimento", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "slow_in", "Devagar no início", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "slow_out", "Devagar no fim", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        p.add_enum("wrap_from_x", "Borda da saída X", kWrap, 3, 2);
        p.add_enum("wrap_from_y", "Borda da saída Y", kWrap, 3, 2);
        p.add_enum("wrap_to_x", "Borda da entrada X", kWrap, 3, 2);
        p.add_enum("wrap_to_y", "Borda da entrada Y", kWrap, 3, 2);
        p.add_bool("filter", "Filtrar", true);
        amount(p, "brightness", "Brilho", 1.0f, 0.0f, 4.0f);
        amount(p, "mid_brightness", "Brilho no meio", 1.0f, 0.0f, 4.0f);
        p.add_bool("swish_auto_trans", "Swish automático", false);
        p.add_layer_ref("background", "Camada de fundo");
    }
    i32 input_layer_param() const noexcept override { return static_cast<i32>(kBackground); }
    u32 percent_index() const noexcept override { return kPercent; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 L = layer_size(e, in), C = layer_point(e, in, kCenter);
        const f32 t = std::clamp(e.b(kAuto) ? fin(e.clipProgress, 0.0f) : fin(e.f(kPercent), 0.0f) * 0.01f, 0.0f, 1.0f);
        const f32 c = slow_curve(e.e(kDirT) == 1 ? 1.0f - t : t, fin(e.f(kSlowIn), 0.5f), fin(e.f(kSlowOut), 0.5f));
        const f32 z = fin(e.f(kZ), 0.5f);
        const auto side = [&](f32 amt, f32 zk, u32 slot) {
            u.p[slot] = Vec4{1.0f - zk * z * amt, fin(e.f(kRotate), 0.0f) * kRad * amt, fin(e.f(kShiftX), 0.0f) * L.x * amt,
                             fin(e.f(kShiftY), 0.0f) * L.y * amt};
            const f32 sc = std::pow(std::max(fin(e.f(kScale), 1.0f), 1e-3f), amt);
            u.p[slot + 1] = Vec4{sc * std::pow(std::max(fin(e.f(kScaleX), 1.0f), 1e-3f), amt), sc * std::pow(std::max(fin(e.f(kScaleY), 1.0f), 1e-3f), amt),
                                 fin(e.f(kShearX), 0.0f) * amt, fin(e.f(kShearY), 0.0f) * amt};
        };
        side(c * fin(e.f(kRelFrom), 1.0f), 0.98f, 2);
        side((1.0f - c) * fin(e.f(kRelTo), -1.0f), 1.04f, 4);
        // Mistura: a curva levada para que o meio do esmaecimento caia em 0,5.
        const f32 mid = std::clamp(fin(e.f(kFadeMid), 0.5f), 0.01f, 0.99f);
        const f32 w = std::pow(c, std::log(0.5f) / std::log(mid));
        const f32 bright = fin(e.f(kBright), 1.0f) * (1.0f + (fin(e.f(kMidBright), 1.0f) - 1.0f) * 4.0f * c * (1.0f - c));
        u.p[1] = Vec4{w, bright, static_cast<f32>(std::min(e.e(kFade), 2u)), 0};
        u.p[6] = Vec4{C.x, C.y, fin(e.f(kSwivel), 0.0f) * kRad, fin(e.f(kTilt), 0.0f) * kRad};
        u.p[7] = Vec4{c * fin(e.f(kRelFrom), 1.0f), (1.0f - c) * fin(e.f(kRelTo), -1.0f), 0.5f * L.x / std::max(fin(e.f(kPersp), 1.0f), 1e-3f), 0};
        u.p[11] = Vec4{static_cast<f32>(std::min(e.e(kWrapFromX), 2u)), static_cast<f32>(std::min(e.e(kWrapFromY), 2u)), 0, 0};
        return run(ctx, e, in, kBackground, u, 1, out);
    }
};

} // namespace

void register_fx_motion_transition(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<SwishPan>());
    (void)registry.add(std::make_unique<CardFlip>());
    (void)registry.add(std::make_unique<Swish3D>());
}

} // namespace aurea::builtin
