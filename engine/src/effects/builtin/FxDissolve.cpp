// =============================================================================
//  Lote "Transições 2": dissoluções entre a camada e uma camada de fundo
//  (DissolveLuma … DissolvePuddle), no shader de estilizar
//  (shaders/effects/fx115_stylize.glsl, modos 12 = por pixel e 13 = deformação).
//
//  Especificação por COMPORTAMENTO medido no After Effects com duas imagens de
//  teste (a de fundo é a de frente espelhada e com os canais trocados) e com a
//  imagem de coordenadas sobre preto (build/reference/sapphire-2026.5/LOTE_DISSOLVE.md).
//   - luma: padrão |luma(frente) − luma(fundo)| (5/8/3), peso clamp((t(1 + s) − p)/s);
//   - filme: (frente^γ·(1 − t) + fundo^γ·t)^(1/γ);
//   - desfoque: mistura linear; raio total = quantidade × t na frente e × (1 − t) no fundo;
//   - ondas, vórtice, poça: a deformação medida nas cortinas/deformações, com a força
//     vezes a curva de entrada/saída lenta (a mesma da Dissolve) na frente e
//     × relativa × (1 − curva) no fundo.
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "FxBlurBase.hpp"

#include <array>

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;
using namespace fxblur;

enum class Kind : u32 { Luma = 0, Film, Static, Speckle, Diffuse, Blur, Waves, Vortex, Bubble, Distort, Puddle };

enum Slot : u8 {
    sSoftness, sUseLuma, sInvert, sSmooth, sGamma, sFreq, sFreqRelY, sOctaves, sSeed, sEdgeSoft, sMaxAmount, sRelAmountX,
    sRelAmountY, sWrapX, sWrapY, sAmplitude, sRelAmpFrom, sRelAmpTo, sRelAmp2, sSmoothness, sRotateWarp, sAngle, sDisplaceAngle,
    sPhaseStart, sPhaseSpeed, sCenter, sVortexAmount, sRotateAmount, sInnerRadius, sRelHeight, sRotatePuddle, sInnerSoft,
    sOuterRadius, sOuterSoft, sBlurAmount, sBlurRelX, sBlurRelY, sBlurRelFrom, sBlurRelTo, sBlurFilter, sSlowIn, sSlowOut,
    sFilter, sOpacity, sCount
};
struct SlotDef {
    Slot s;
    f32 def;
};
struct Spec {
    Kind kind;
    const char* key;
    const char* name;
    std::array<SlotDef, 20> slots;
    u32 count;
};

const Spec kSpecs[] = {
    {Kind::Luma, "aurea.transition.dissolve_luma_pattern", "DissolveLuma",
     {{{sSoftness, 0.1f}, {sUseLuma, 0}, {sInvert, 0}, {sSmooth, 0}, {sOpacity, 1}}}, 5},
    {Kind::Film, "aurea.transition.dissolve_film_gamma", "DissolveFilm", {{{sGamma, 2}, {sOpacity, 1}}}, 2},
    {Kind::Static, "aurea.transition.dissolve_static_pixels", "DissolveStatic", {}, 0},
    {Kind::Speckle, "aurea.transition.dissolve_speckle_noise", "DissolveSpeckle",
     {{{sFreq, 40}, {sFreqRelY, 1}, {sOctaves, 1}, {sSeed, 0.23f}, {sOpacity, 1}, {sEdgeSoft, 0}}}, 6},
    {Kind::Diffuse, "aurea.transition.dissolve_diffuse_scatter", "DissolveDiffuse",
     {{{sMaxAmount, 192}, {sRelAmountX, 1}, {sRelAmountY, 1}, {sWrapX, 2}, {sWrapY, 2}}}, 5},
    {Kind::Blur, "aurea.transition.dissolve_blur_cross", "DissolveBlur",
     {{{sBlurAmount, 480}, {sBlurRelX, 1}, {sBlurRelY, 0}, {sBlurRelFrom, 1}, {sBlurRelTo, 1}, {sBlurFilter, 2}, {sOpacity, 1}}}, 7},
    {Kind::Waves, "aurea.transition.dissolve_waves_warp", "DissolveWaves",
     {{{sFreq, 3}, {sAmplitude, 0.3f}, {sRelAmp2, -1}, {sAngle, -45}, {sDisplaceAngle, -90}, {sPhaseStart, 0}, {sPhaseSpeed, 0},
       {sSlowIn, 0.5f}, {sSlowOut, 0.5f}, {sWrapX, 2}, {sWrapY, 2}, {sFilter, 1}, {sOpacity, 1}}}, 13},
    {Kind::Vortex, "aurea.transition.dissolve_vortex_warp", "DissolveVortex",
     {{{sCenter, 0}, {sVortexAmount, -72}, {sRelAmp2, -1}, {sRotateAmount, 0}, {sInnerRadius, 38.4f}, {sSlowIn, 0.5f}, {sSlowOut, 0.5f},
       {sWrapX, 2}, {sWrapY, 2}, {sFilter, 1}, {sOpacity, 1}}}, 11},
    {Kind::Bubble, "aurea.transition.dissolve_bubble_warp", "DissolveBubble",
     {{{sFreq, 8}, {sFreqRelY, 1}, {sOctaves, 1}, {sSeed, 0.23f}, {sAmplitude, 1}, {sRelAmp2, -1}, {sSlowIn, 0.5f}, {sSlowOut, 0.5f},
       {sWrapX, 2}, {sWrapY, 2}, {sFilter, 1}, {sOpacity, 1}}}, 12},
    {Kind::Distort, "aurea.transition.dissolve_distort_gradient", "DissolveDistort",
     {{{sAmplitude, 1}, {sRelAmpFrom, 1}, {sRelAmpTo, -1}, {sSmoothness, 60}, {sRotateWarp, 0}, {sSlowIn, 0.2f}, {sSlowOut, 0.2f},
       {sWrapX, 2}, {sWrapY, 2}, {sFilter, 1}, {sOpacity, 1}}}, 11},
    {Kind::Puddle, "aurea.transition.dissolve_puddle_rings", "DissolvePuddle",
     {{{sCenter, 0}, {sFreq, 5}, {sRelHeight, 0.75f}, {sAmplitude, 0.2f}, {sRelAmp2, -1}, {sRotatePuddle, 0}, {sPhaseStart, 0},
       {sPhaseSpeed, 1}, {sInnerRadius, 0}, {sInnerSoft, 96}, {sOuterRadius, 1344}, {sOuterSoft, 403.2f}, {sSlowIn, 0.2f}, {sSlowOut, 0.2f},
       {sWrapX, 2}, {sWrapY, 2}, {sFilter, 1}, {sOpacity, 1}}}, 18},
};

const char* const kTransitionDir[] = {"Sair para o fundo", "Entrar do fundo"};
const char* const kUseLuma[] = {"Diferença", "Subtrair", "Multiplicar", "Tela", "Primeiro plano", "Fundo"};
const char* const kWrap[] = {"Nenhuma", "Repetir", "Refletir"};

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

// Um shader por efeito (effects/stylize), na ordem de Kind.
constexpr ShaderId kDissolveShaders[] = {ShaderId::effects_stylize_dissolve_luma_frag,
                                         ShaderId::effects_stylize_dissolve_film_frag,
                                         ShaderId::effects_stylize_dissolve_static_frag,
                                         ShaderId::effects_stylize_dissolve_speckle_frag,
                                         ShaderId::effects_stylize_dissolve_diffuse_frag,
                                         ShaderId::effects_stylize_dissolve_blur_frag,
                                         ShaderId::effects_stylize_dissolve_waves_frag,
                                         ShaderId::effects_stylize_dissolve_vortex_frag,
                                         ShaderId::effects_stylize_dissolve_bubble_frag,
                                         ShaderId::effects_stylize_dissolve_distort_frag,
                                         ShaderId::effects_stylize_dissolve_puddle_frag};

class Dissolve2 final : public FxBlur {
public:
    explicit Dissolve2(const Spec& s) noexcept
        : FxBlur({s.key, s.name, "Transição", EffectClass::Neighborhood}), s_(s) {
        idx_.fill(-1);
        u32 i = kHead;
        for (u32 k = 0; k < s.count; ++k) idx_[s.slots[k].s] = static_cast<i32>(i++);
        bg_ = i;
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(kDissolveShaders[static_cast<u32>(s_.kind)], work));
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("dissolve_percent", "Progresso", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_enum("transition_dir", "Direção da transição", kTransitionDir, 2, 0);
        p.add_bool("auto_transition", "Transição automática", false);
        for (u32 k = 0; k < s_.count; ++k) declare_slot(p, s_.slots[k]);
        p.add_layer_ref("background", "Camada de fundo");
    }
    i32 input_layer_param() const noexcept override { return static_cast<i32>(bg_); }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kPercent] = ParamValue::scalar(50);
        return true;
    }
    f32 input_margin(const EffectEval&) const noexcept override { return 0.0f; }
    bool is_identity(const EffectEval& e) const noexcept override { return progress(e) <= 0.0f; }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 L = layer_size(e, in);
        const f32 t = progress(e);
        const u64 ref = e.value(bg_).ref;
        const LayerImage* bgImage = ref ? ctx.layer_input(ref) : nullptr;
        const bool warp = s_.kind >= Kind::Waves;
        const f32 curve = warp ? slow_curve(t, val(e, sSlowIn, 0.5f), val(e, sSlowOut, 0.5f)) : t;
        const f32 seconds = static_cast<f32>(e.time_frames() / std::max(e.framesPerSecond, 1e-6));
        u.p[1] = Vec4{0, t, curve, static_cast<f32>(e.time_frames())};
        u.p[11] = Vec4{has(sWrapX) ? static_cast<f32>(std::min(e.e(static_cast<u32>(idx_[sWrapX])), 2u)) : 2.0f,
                       has(sWrapY) ? static_cast<f32>(std::min(e.e(static_cast<u32>(idx_[sWrapY])), 2u)) : 2.0f, 0, 0};
        u.p[0].w = has(sOpacity) ? static_cast<f32>(std::min(e.e(static_cast<u32>(idx_[sOpacity])), 2u)) : 1.0f;
        u32 mode = warp ? 13u : 12u;
        switch (s_.kind) {
        case Kind::Luma:
            u.p[2] = Vec4{std::max(val(e, sSoftness, 0.1f), 1e-3f), static_cast<f32>(std::min(e.e(static_cast<u32>(idx_[sUseLuma])), 5u)),
                          flag(e.b(static_cast<u32>(idx_[sInvert]))), 0.4f * std::max(val(e, sSmooth, 0.0f), 0.0f)};
            break;
        case Kind::Film: u.p[2] = Vec4{std::max(val(e, sGamma, 2.0f), 0.01f), 0, 0, 0}; break;
        case Kind::Static: break;
        case Kind::Speckle:
            u.p[2] = Vec4{L.x / std::max(val(e, sFreq, 40.0f), 0.01f), std::max(val(e, sFreqRelY, 1.0f), 0.01f),
                          std::clamp(val(e, sOctaves, 1.0f), 1.0f, 8.0f), val(e, sSeed, 0.23f)};
            u.p[3] = Vec4{std::max(val(e, sEdgeSoft, 0.0f), 0.0f) / std::max(L.x, 1.0f), 0, 0, 0};
            break;
        case Kind::Diffuse:
            u.p[2] = Vec4{val(e, sMaxAmount, 192.0f) * val(e, sRelAmountX, 1.0f), val(e, sMaxAmount, 192.0f) * val(e, sRelAmountY, 1.0f), 0, 0};
            break;
        case Kind::Blur: return blur_dissolve(ctx, e, in, bgImage, u, t, out);
        case Kind::Waves: {
            const f32 a = val(e, sAngle, -45.0f) * kRad, d = a + val(e, sDisplaceAngle, -90.0f) * kRad;
            u.p[2] = Vec4{std::cos(a), std::sin(a), L.x / (2.0f * std::max(val(e, sFreq, 3.0f), 0.01f)),
                          6.2831853f * (val(e, sPhaseStart, 0.0f) + seconds * val(e, sPhaseSpeed, 0.0f))};
            u.p[3] = Vec4{std::cos(d), std::sin(d), val(e, sAmplitude, 0.3f) * 0.5f * L.x, val(e, sRelAmp2, -1.0f)};
            break;
        }
        case Kind::Vortex: {
            const Vec2 c = layer_point(e, in, static_cast<u32>(idx_[sCenter]));
            u.p[2] = Vec4{c.x, c.y, val(e, sVortexAmount, -72.0f), std::max(val(e, sInnerRadius, 38.4f), 1e-3f)};
            u.p[3] = Vec4{val(e, sRotateAmount, 0.0f) * kRad, 0, 0, val(e, sRelAmp2, -1.0f)};
            break;
        }
        case Kind::Bubble:
            u.p[2] = Vec4{L.x / std::max(val(e, sFreq, 8.0f), 0.01f), std::max(val(e, sFreqRelY, 1.0f), 0.01f),
                          std::clamp(val(e, sOctaves, 1.0f), 1.0f, 8.0f), val(e, sSeed, 0.23f)};
            u.p[3] = Vec4{0, 0, val(e, sAmplitude, 1.0f) * 0.6f * L.x, val(e, sRelAmp2, -1.0f)};
            break;
        case Kind::Distort:
            u.p[2] = Vec4{std::max(val(e, sSmoothness, 60.0f), 1.0f), val(e, sRotateWarp, 0.0f) * kRad, val(e, sRelAmpFrom, 1.0f), 0};
            u.p[3] = Vec4{0, 0, val(e, sAmplitude, 1.0f) * 0.25f * L.x, val(e, sRelAmpTo, -1.0f)};
            break;
        case Kind::Puddle: {
            const Vec2 c = layer_point(e, in, static_cast<u32>(idx_[sCenter]));
            u.p[2] = Vec4{c.x, c.y, L.x / (2.0f * std::max(val(e, sFreq, 5.0f), 0.01f)), std::max(val(e, sRelHeight, 0.75f), 0.01f)};
            // Medido: amplitude ≈ 1,1 × valor × meia largura; borda interna ≈ 0,13 × a suavidade.
            u.p[5] = Vec4{6.2831853f * val(e, sPhaseSpeed, 1.0f), 0, 0, 0};
            u.p[3] = Vec4{val(e, sRotatePuddle, 0.0f) * kRad, 6.2831853f * val(e, sPhaseStart, 0.0f),
                          1.1f * val(e, sAmplitude, 0.2f) * 0.5f * L.x, val(e, sRelAmp2, -1.0f)};
            u.p[4] = Vec4{val(e, sInnerRadius, 0.0f), std::max(0.13f * val(e, sInnerSoft, 96.0f), 1e-3f), val(e, sOuterRadius, 1344.0f),
                          std::max(val(e, sOuterSoft, 403.2f), 1e-3f)};
            break;
        }
        }
        u.p[1].x = static_cast<f32>(s_.kind);
        return composite(ctx, e, in, bgImage, u, mode, out);
    }

private:
    static constexpr u32 kPercent = 0, kDirT = 1, kAuto = 2, kHead = 3;

    static void amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi, f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
    void declare_slot(ParameterRegistry& p, SlotDef d) const {
        switch (d.s) {
        case sSoftness: amount(p, "softness", "Suavidade", d.def, 0.0f, 1.0f, 0.0f, 32767.0f); break;
        case sUseLuma: p.add_enum("use_luma_of", "Usar a luma de", kUseLuma, 6, 0); break;
        case sInvert: p.add_bool("invert_pattern", "Inverter o padrão", false); break;
        case sSmooth: amount(p, "smooth_pattern", "Suavizar o padrão", d.def, 0.0f, 50.0f, 0.0f, 32767.0f); break;
        case sGamma: amount(p, "gamma", "Gama", d.def, 0.1f, 8.0f, 0.01f, 32767.0f); break;
        case sFreq: amount(p, "frequency", "Frequência", d.def, 0.5f, 100.0f, 0.01f, 32767.0f); break;
        case sFreqRelY: amount(p, "frequency_rel_y", "Frequência relativa Y", d.def, 0.1f, 4.0f, 0.01f, 32767.0f); break;
        case sOctaves: amount(p, "octaves", "Oitavas", d.def, 1.0f, 8.0f, 1.0f, 32767.0f); break;
        case sSeed: amount(p, "seed", "Semente", d.def, 0.0f, 1.0f, 0.0f, 32767.0f); break;
        case sEdgeSoft: amount(p, "edge_softness", "Suavidade da borda", d.def, 0.0f, 100.0f, 0.0f, 32767.0f); break;
        case sMaxAmount: amount(p, "max_amount", "Distância máxima", d.def, 0.0f, 500.0f, 0.0f, 32767.0f); break;
        case sRelAmountX: amount(p, "rel_amount_x", "Relativa X", d.def, 0.0f, 4.0f); break;
        case sRelAmountY: amount(p, "rel_amount_y", "Relativa Y", d.def, 0.0f, 4.0f); break;
        case sWrapX: p.add_enum("wrap_x", "Borda em X", kWrap, 3, static_cast<u32>(d.def)); break;
        case sWrapY: p.add_enum("wrap_y", "Borda em Y", kWrap, 3, static_cast<u32>(d.def)); break;
        case sAmplitude: amount(p, "amplitude", "Amplitude", d.def, 0.0f, 4.0f); break;
        case sRelAmpFrom: amount(p, "rel_amp_from", "Amplitude relativa na saída", d.def, -4.0f, 4.0f); break;
        case sRelAmpTo: amount(p, "rel_amp_to", "Amplitude relativa na entrada", d.def, -4.0f, 4.0f); break;
        case sRelAmp2: amount(p, s_.kind == Kind::Vortex ? "rel_amount2" : "rel_amp2", "Força relativa do fundo", d.def, -4.0f, 4.0f); break;
        case sSmoothness: amount(p, "smoothness", "Suavidade", d.def, 1.0f, 300.0f, 0.0f, 32767.0f); break;
        case sRotateWarp: p.add_angle("rotate_warp_dir", "Girar a direção", d.def); break;
        case sAngle: p.add_angle("angle", "Ângulo", d.def); break;
        case sDisplaceAngle: p.add_angle("displace_angle", "Ângulo do deslocamento", d.def); break;
        case sPhaseStart: amount(p, "phase_start", "Fase inicial", d.def, -4.0f, 4.0f); break;
        case sPhaseSpeed: amount(p, "phase_speed", "Velocidade da fase", d.def, -10.0f, 10.0f); break;
        case sCenter:
            p.add_point2("center", "Centro", Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
            p.typed_range(-10.0f, 11.0f);
            break;
        case sVortexAmount: amount(p, "vortex_amount", "Giro do vórtice", d.def, -360.0f, 360.0f); break;
        case sRotateAmount: p.add_angle("rotate_amount", "Girar", d.def); break;
        case sInnerRadius: amount(p, "inner_radius", "Raio interno", d.def, 0.0f, 400.0f, 0.0f, 32767.0f); break;
        case sRelHeight: amount(p, "rel_height", "Altura relativa", d.def, 0.1f, 4.0f, 0.01f, 32767.0f); break;
        case sRotatePuddle: p.add_angle("rotate_puddle", "Girar a poça", d.def); break;
        case sInnerSoft: amount(p, "inner_softness", "Suavidade interna", d.def, 0.0f, 500.0f, 0.0f, 32767.0f); break;
        case sOuterRadius: amount(p, "outer_radius", "Raio externo", d.def, 0.0f, 4000.0f, 0.0f, 32767.0f); break;
        case sOuterSoft: amount(p, "outer_softness", "Suavidade externa", d.def, 0.0f, 2000.0f, 0.0f, 32767.0f); break;
        case sBlurAmount: amount(p, "blur_amount", "Desfoque", d.def, 0.0f, 1000.0f, 0.0f, 32767.0f); break;
        case sBlurRelX: amount(p, "blur_rel_x", "Desfoque relativo X", d.def, 0.0f, 4.0f, 0.0f, 32767.0f); break;
        case sBlurRelY: amount(p, "blur_rel_y", "Desfoque relativo Y", d.def, 0.0f, 4.0f, 0.0f, 32767.0f); break;
        case sBlurRelFrom: amount(p, "blur_rel_from", "Desfoque na saída", d.def, 0.0f, 4.0f, 0.0f, 32767.0f); break;
        case sBlurRelTo: amount(p, "blur_rel_to", "Desfoque na entrada", d.def, 0.0f, 4.0f, 0.0f, 32767.0f); break;
        case sBlurFilter: p.add_enum("blur_filter", "Filtro", kFilterItems, 3, static_cast<u32>(d.def)); break;
        case sSlowIn: amount(p, "slow_in", "Devagar no início", d.def, 0.0f, 1.0f, 0.0f, 1.0f); break;
        case sSlowOut: amount(p, "slow_out", "Devagar no fim", d.def, 0.0f, 1.0f, 0.0f, 1.0f); break;
        case sFilter: p.add_bool("filter", "Filtrar", true); break;
        case sOpacity: p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1); break;
        case sCount: break;
        }
    }
    bool has(Slot s) const noexcept { return idx_[s] >= 0; }
    f32 val(const EffectEval& e, Slot s, f32 fallback) const noexcept {
        return has(s) ? fin(e.f(static_cast<u32>(idx_[s])), fallback) : fallback;
    }
    /// "Entrar do fundo" corre o tempo ao contrário (no início só o fundo, no fim só a camada).
    static f32 progress(const EffectEval& e) noexcept {
        const f32 t = std::clamp(e.b(kAuto) ? fin(e.clipProgress, 0.0f) : fin(e.f(kPercent), 0.0f) * 0.01f, 0.0f, 1.0f);
        return e.e(kDirT) == 1 ? 1.0f - t : t;
    }
    Status composite(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, const LayerImage* bg, AeUniforms& u, u32 mode,
                     LayerImage& out, const LayerImage* fgBlur = nullptr) const {
        const Vec2 ls = layer_size(e, in);
        u.p[10] = Vec4{bg ? 1.0f : 0.0f, 0.0f, bg ? std::max(bg->region.w, 1.0f) : ls.x, bg ? std::max(bg->region.h, 1.0f) : ls.y};
        u.p[0].x = static_cast<f32>(mode);
        // u_tex1 = fundo; u_tex2 = frente já desfocada (desfoque), na mesma região da entrada.
        const PassTexture tex[2] = {PassTexture{bg ? bg->texture : in.texture, {}, CommonSampler::LinearBorder},
                                    PassTexture{fgBlur ? fgBlur->texture : in.texture, {}, CommonSampler::LinearClamp}};
        return ae_pass(ctx, in, u, kDissolveShaders[static_cast<u32>(s_.kind)], "dissolve2", CommonSampler::LinearClamp, out, tex, 2);
    }
    /// Desfoque: frente e fundo codificados e desfocados (raio total = quantidade × t e × (1 − t)), mistura linear.
    Status blur_dissolve(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, const LayerImage* bg, AeUniforms& u, f32 t,
                         LayerImage& out) const {
        const u32 filt = std::min(e.e(static_cast<u32>(idx_[sBlurFilter])), 2u), passes = filt + 1;
        const f32 amountPx = std::max(val(e, sBlurAmount, 480.0f), 0.0f) * (filt == 2 ? 1.2f : 1.0f);
        const f32 rx = std::max(val(e, sBlurRelX, 1.0f), 0.0f), ry = std::max(val(e, sBlurRelY, 0.0f), 0.0f);
        Levels a, b;
        if (Status s = encode(ctx, e, in, 0, a); !s.ok()) return s;
        LayerImage fgBlur, bgBlur;
        const f64 rf = amountPx * t * std::max(val(e, sBlurRelFrom, 1.0f), 0.0f);
        if (Status s = box_blur(ctx, a.image[0], rf * rx * in.texel_scale_x(), rf * ry * in.texel_scale_x(), passes, fgBlur); !s.ok()) return s;
        const LayerImage* bgOut = nullptr;
        if (bg) {
            if (Status s = encode(ctx, e, *bg, 0, b); !s.ok()) return s;
            const f64 rb = amountPx * (1.0f - t) * std::max(val(e, sBlurRelTo, 1.0f), 0.0f);
            if (Status s = box_blur(ctx, b.image[0], rb * rx * bg->texel_scale_x(), rb * ry * bg->texel_scale_x(), passes, bgBlur); !s.ok()) return s;
            bgOut = &bgBlur;
        }
        u.p[1].x = static_cast<f32>(Kind::Blur);
        u.p[0].z = 1.0f; // entradas já codificadas e pré-multiplicadas
        return composite(ctx, e, in, bgOut, u, 12, out, &fgBlur);
    }

    const Spec& s_;
    std::array<i32, sCount> idx_{};
    u32 bg_ = 0;
};

} // namespace

void register_fx_dissolve(EffectRegistry& registry) {
    for (const Spec& s : kSpecs) (void)registry.add(std::make_unique<Dissolve2>(s));
}

} // namespace aurea::builtin
