// =============================================================================
//  Lote "Transições 1": as cortinas geométricas e a dissolução simples
//  (WipeCircle … WipeDiffuse, Dissolve), de um passe só no shader de estilizar
//  (shaders/effects/fx115_stylize.glsl, modos 10 e 11).
//
//  Especificação por COMPORTAMENTO medido no After Effects: cada cortina foi
//  varrida de 2 % a 98 % numa camada branca sobre fundo preto, e o "campo de
//  troca" (o instante em que cada pixel passa para o fundo) foi ajustado por
//  fórmulas (build/reference/sapphire-2026.5/LOTE_WIPES.md). As contas são do Aurea.
//   - círculo/retângulo/estrela: 1 − métrica/R, R = maior métrica nos cantos;
//   - linha e cunhas: métrica normalizada entre o mínimo e o máximo na borda do quadro;
//   - relógio: duas bordas giram de "abertura" a "fechamento" (+360° na segunda);
//   - xadrez/listras/pontos/anéis/ladrilhos: padrões de período largura ÷ frequência;
//   - borda suave = rampa de 2× o valor em px; faixa colorida centrada na troca;
//     brilho = linha desfocada (σ = 0,34·largura por canal) somada em tela.
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "Fx115Base.hpp"

#include <array>

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;

enum class Kind : u32 { Circle = 0, Rect, Clock, Line, Wedge, DWedge, FWedge, Star, Checker, Stripes, Dots, Rings, Tiles, Pixelate, Diffuse,
                        Blobs, Clouds, Cells, Weave, Pointalize, Bubble, Flux, Plasma };

// Parâmetros próprios de cada forma, na ordem do original.
enum Slot : u8 {
    sDir, sSoft, sRelW, sRotate, sAngle, sCenter, sOpen, sClose, sPoint, sPoints, sAspect, sFreq, sRelWPre, sShift,
    sShiftStripes, sGradAdd, sGradAngle, sBulge, sRadial, sTileShape, sMorph, sEdgeW, sChunky, sSeed, sDiffuse, sWrapX, sWrapY,
    sOctaves, sCells, sStrands, sRelLen, sBubbleAmt, sFreqRelX, sShiftStartX, sShiftStartY, sShiftSpeedX, sShiftSpeedY, sHSpeed, sVSpeed,
    sStrokeLen, sStrokeAlign, sBubbleSmooth, sMorphX, sMorphY, sMorphSpeed, sPlasmaGrad, sPlasmaGradAngle, sLayers, sPhaseStart, sPhaseSpeed,
    sCount
};
struct SlotDef {
    Slot s;
    f32 def;
};

struct Spec {
    Kind kind;
    const char* key;
    const char* name;
    std::array<SlotDef, 16> slots;
    u32 count;
    bool tail; // borda, brilho e opacidade
};

constexpr f32 kNoDef = 0.0f;
const Spec kSpecs[] = {
    {Kind::Circle, "aurea.transition.wipe_circle_shape", "WipeCircle",
     {{{sDir, 0}, {sSoft, 0}, {sRelW, 1}, {sRotate, 0}, {sCenter, kNoDef}}}, 5, true},
    {Kind::Rect, "aurea.transition.wipe_rectangle_shape", "WipeRectangle",
     {{{sDir, 0}, {sSoft, 0}, {sAngle, 0}, {sRelW, 1.25f}, {sCenter, kNoDef}}}, 5, true},
    {Kind::Clock, "aurea.transition.wipe_clock_hands", "WipeClock",
     {{{sDir, 0}, {sSoft, 0}, {sOpen, 0}, {sClose, 0}, {sCenter, kNoDef}}}, 5, true},
    {Kind::Line, "aurea.transition.wipe_line_edge", "WipeLine", {{{sSoft, 0}, {sAngle, -45}}}, 2, true},
    {Kind::Wedge, "aurea.transition.wipe_wedge_point", "WipeWedge", {{{sDir, 0}, {sSoft, 0}, {sAngle, 0}, {sPoint, 2}}}, 4, true},
    {Kind::DWedge, "aurea.transition.wipe_double_wedge", "WipeDoubleWedge",
     {{{sDir, 0}, {sSoft, 0}, {sAngle, 0}, {sPoint, 2}}}, 4, true},
    {Kind::FWedge, "aurea.transition.wipe_four_wedges", "WipeFourWedges",
     {{{sDir, 0}, {sSoft, 0}, {sAngle, 0}, {sAspect, 1}}}, 4, true},
    {Kind::Star, "aurea.transition.wipe_star_points", "WipeStar",
     {{{sDir, 0}, {sSoft, 0}, {sPoints, 5}, {sPoint, 1.1f}, {sAngle, 0}, {sRelW, 1}, {sCenter, kNoDef}}}, 7, true},
    {Kind::Checker, "aurea.transition.wipe_checker_grid", "WipeChecker",
     {{{sDir, 1}, {sSoft, 0}, {sAngle, -45}, {sFreq, 6}, {sRelW, 1}, {sRelWPre, 1}, {sShift, kNoDef}, {sGradAdd, 0}, {sGradAngle, 0}}}, 9, true},
    {Kind::Stripes, "aurea.transition.wipe_stripes_band", "WipeStripes",
     {{{sSoft, 0}, {sAngle, -45}, {sFreq, 6}, {sShiftStripes, 0}, {sGradAdd, 0}, {sGradAngle, 0}}}, 6, true},
    {Kind::Dots, "aurea.transition.wipe_dots_grid", "WipeDots",
     {{{sDir, 1}, {sSoft, 0}, {sAngle, -45}, {sFreq, 6}, {sRelW, 1}, {sRelWPre, 1}, {sShift, kNoDef}, {sGradAdd, 0}, {sGradAngle, 0}}}, 9, true},
    {Kind::Rings, "aurea.transition.wipe_rings_band", "WipeRings",
     {{{sSoft, 0}, {sFreq, 4}, {sRelW, 1}, {sShiftStripes, 0}, {sCenter, kNoDef}, {sBulge, 0}, {sRotate, 0}, {sGradAdd, 0}, {sGradAngle, 0}, {sRadial, 0}}}, 10, true},
    {Kind::Tiles, "aurea.transition.wipe_tiles_grid", "WipeTiles",
     {{{sTileShape, 0}, {sDir, 1}, {sSoft, 0}, {sAngle, 0}, {sFreq, 4}, {sRelW, 1}, {sRelWPre, 1}, {sShift, kNoDef}, {sMorph, 0}, {sGradAdd, 0}, {sGradAngle, 0}}}, 11, true},
    {Kind::Pixelate, "aurea.transition.wipe_pixelate_blocks", "WipePixelate",
     {{{sEdgeW, 960}, {sAngle, 0}, {sFreq, 20}, {sRelW, 1}, {sChunky, 0}, {sSeed, 0.23f}}}, 6, false},
    {Kind::Diffuse, "aurea.transition.wipe_diffuse_grain", "WipeDiffuse",
     {{{sEdgeW, 1344}, {sAngle, 0}, {sDiffuse, 192}, {sWrapX, 2}, {sWrapY, 2}}}, 5, false},
};
// Registradas no fim (register_fx_wipe_noise), depois de todos os lotes anteriores.
const Spec kNoiseSpecs[] = {
    // Cortinas de ruído: ruído próprio, com a escala e o ritmo de revelação medidos no AE.
    {Kind::Blobs, "aurea.transition.wipe_blobs_noise", "WipeBlobs",
     {{{sSoft, 0}, {sFreq, 6}, {sRelW, 1}, {sOctaves, 1}, {sSeed, 0.432f}, {sShift, kNoDef}, {sGradAdd, 0}, {sGradAngle, 0}}}, 8, true},
    {Kind::Clouds, "aurea.transition.wipe_clouds_noise", "WipeClouds",
     {{{sSoft, 0}, {sFreq, 2}, {sFreqRelX, 0.4f}, {sOctaves, 8}, {sSeed, 0.23f}, {sShiftStartX, 0}, {sShiftStartY, 0}, {sShiftSpeedX, 1920}, {sShiftSpeedY, 0},
       {sGradAdd, 0}, {sGradAngle, 0}}}, 11, true},
    {Kind::Cells, "aurea.transition.wipe_cells_grow", "WipeCells",
     {{{sSoft, 0}, {sCells, 2}, {sFreq, 6}, {sRelW, 1}, {sSeed, 0.432f}, {sShift, kNoDef}, {sGradAdd, 0}, {sGradAngle, 0}}}, 8, true},
    {Kind::Weave, "aurea.transition.wipe_weave_strands", "WipeWeave",
     {{{sSoft, 0}, {sStrands, 2}, {sFreq, 20}, {sRelLen, 10}, {sOctaves, 2}, {sSeed, 0.123f}, {sShift, kNoDef}, {sHSpeed, 0}, {sVSpeed, 0}, {sGradAdd, 0},
       {sGradAngle, 0}}}, 11, true},
    {Kind::Pointalize, "aurea.transition.wipe_pointalize_cells", "WipePointalize",
     {{{sEdgeW, 960}, {sAngle, 0}, {sFreq, 20}, {sChunky, 0}, {sStrokeLen, 0}, {sStrokeAlign, 0.5f}, {sSeed, 0.23f}}}, 7, false},
    {Kind::Bubble, "aurea.transition.wipe_bubble_front", "WipeBubble",
     {{{sEdgeW, 1344}, {sAngle, 0}, {sBubbleAmt, 0.5f}, {sFreq, 8}, {sFreqRelX, 1}, {sOctaves, 8}, {sSeed, 0.23f}, {sWrapX, 2}, {sWrapY, 2}}}, 9, false},
};
// Cortinas de ruído 2 (registradas no fim por register_fx_wipe_noise2): ritmo de revelação medido no AE.
const Spec kNoiseSpecs2[] = {
    {Kind::Flux, "aurea.transition.wipe_flux_noise", "WipeFlux",
     {{{sSoft, 0}, {sFreq, 6}, {sFreqRelX, 1}, {sSeed, 0.432f}, {sShift, kNoDef}, {sOctaves, 2}, {sBubbleAmt, 1}, {sBubbleSmooth, 60}, {sRotate, 0},
       {sMorphX, 0}, {sMorphY, 1}, {sMorphSpeed, 0.3f}, {sGradAdd, 0}, {sGradAngle, 0}}}, 14, true},
    {Kind::Plasma, "aurea.transition.wipe_plasma_noise", "WipePlasma",
     {{{sSoft, 0}, {sFreq, 4}, {sFreqRelX, 1}, {sOctaves, 4}, {sSeed, 0.12f}, {sPlasmaGrad, 0}, {sPlasmaGradAngle, 0}, {sLayers, 8}, {sShift, kNoDef},
       {sPhaseStart, 0}, {sPhaseSpeed, 2}, {sGradAdd, 0.5f}, {sGradAngle, 0}}}, 13, true},
};

const char* const kTransitionDir[] = {"Sair para o fundo", "Entrar do fundo"};
const char* const kInOut[] = {"Para dentro", "Para fora"};
const char* const kClockDir[] = {"Horário", "Anti-horário"};
const char* const kShrinkGrow[] = {"Encolher", "Crescer"};
const char* const kTileShapes[] = {"Hexágonos", "Triângulos", "Losangos", "Estrelas"};
const char* const kWrap[] = {"Nenhuma", "Repetir", "Refletir"};
const char* const kOpacityItems[] = {"Tudo opaco", "Normal", "Como pré-multiplicado"};

// 2D: (x cos a + y sin a, −x sin a + y cos a), o mesmo giro do shader.
Vec2 rot(Vec2 p, f32 a) noexcept {
    const f32 c = std::cos(a), s = std::sin(a);
    return Vec2{p.x * c + p.y * s, -p.x * s + p.y * c};
}
template <class F>
Vec2 border_range(Vec2 L, F f) noexcept {
    f32 lo = 1e30f, hi = -1e30f;
    for (int i = 0; i <= 64; ++i) {
        const f32 t = static_cast<f32>(i) / 64.0f;
        for (const Vec2 q : {Vec2{t * L.x, 0}, Vec2{t * L.x, L.y}, Vec2{0, t * L.y}, Vec2{L.x, t * L.y}}) {
            const f32 v = f(Vec2{q.x - 0.5f * L.x, q.y - 0.5f * L.y});
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    }
    return Vec2{lo, hi};
}
template <class F>
f32 corner_max(Vec2 L, F f) noexcept {
    f32 m = 0.0f;
    for (const Vec2 q : {Vec2{0, 0}, Vec2{L.x, 0}, Vec2{0, L.y}, Vec2{L.x, L.y}}) m = std::max(m, f(q));
    return std::max(m, 1e-3f);
}

// Um shader por cortina (effects/stylize), na ordem de Kind.
constexpr ShaderId kWipeShaders[] = {ShaderId::effects_stylize_wipe_circle_frag,
                                     ShaderId::effects_stylize_wipe_rectangle_frag,
                                     ShaderId::effects_stylize_wipe_clock_frag,
                                     ShaderId::effects_stylize_wipe_line_frag,
                                     ShaderId::effects_stylize_wipe_wedge_frag,
                                     ShaderId::effects_stylize_wipe_double_wedge_frag,
                                     ShaderId::effects_stylize_wipe_four_wedges_frag,
                                     ShaderId::effects_stylize_wipe_star_frag,
                                     ShaderId::effects_stylize_wipe_checker_frag,
                                     ShaderId::effects_stylize_wipe_stripes_frag,
                                     ShaderId::effects_stylize_wipe_dots_frag,
                                     ShaderId::effects_stylize_wipe_rings_frag,
                                     ShaderId::effects_stylize_wipe_tiles_frag,
                                     ShaderId::effects_stylize_wipe_pixelate_frag,
                                     ShaderId::effects_stylize_wipe_diffuse_frag,
                                     ShaderId::effects_stylize_wipe_blobs_frag,
                                     ShaderId::effects_stylize_wipe_clouds_frag,
                                     ShaderId::effects_stylize_wipe_cells_frag,
                                     ShaderId::effects_stylize_wipe_weave_frag,
                                     ShaderId::effects_stylize_wipe_pointalize_frag,
                                     ShaderId::effects_stylize_wipe_bubble_frag,
                                     ShaderId::effects_stylize_wipe_flux_frag,
                                     ShaderId::effects_stylize_wipe_plasma_frag};

class Wipe final : public Effect {
public:
    explicit Wipe(const Spec& s) noexcept : s_(s), info_{s.key, s.name, "Transição", EffectClass::Domain} {
        idx_.fill(-1);
        u32 i = kHead;
        for (u32 k = 0; k < s.count; ++k) idx_[s.slots[k].s] = static_cast<i32>(i++);
        tail_ = i;
        bg_ = s.tail ? tail_ + kTailCount : tail_;
    }
    const EffectInfo& info() const noexcept override { return info_; }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(kWipeShaders[static_cast<u32>(s_.kind)], work));
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("wipe_percent", "Progresso", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_enum("transition_dir", "Direção da transição", kTransitionDir, 2, 0);
        p.add_bool("auto_transition", "Transição automática", false);
        for (u32 k = 0; k < s_.count; ++k) declare_slot(p, s_.slots[k]);
        if (s_.tail) {
            add_amount(p, "border_width", "Largura da faixa", 0.0f, 0.0f, 100.0f, 0.0f, 32767.0f);
            p.add_color("border_color", "Cor da faixa", screen_color(191, 0, 0));
            add_amount(p, "border_opacity", "Opacidade da faixa", 1.0f, 0.0f, 1.0f, 0.0f, 1.0f);
            add_amount(p, "border_softness", "Suavidade da faixa", 0.0f, 0.0f, 50.0f, 0.0f, 32767.0f);
            add_amount(p, "border_shift", "Deslocar a faixa", 0.0f, -2.0f, 2.0f);
            add_amount(p, "border_glow", "Brilho da borda", 0.0f, 0.0f, 10.0f, 0.0f, 32767.0f);
            add_amount(p, "glow_width", "Largura do brilho", 24.0f, 0.0f, 200.0f, 0.0f, 32767.0f);
            add_amount(p, "width_red", "Largura no vermelho", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
            add_amount(p, "width_green", "Largura no verde", 1.2f, 0.0f, 4.0f, 0.0f, 32767.0f);
            add_amount(p, "width_blue", "Largura no azul", 1.4f, 0.0f, 4.0f, 0.0f, 32767.0f);
            p.add_color("glow_color", "Cor do brilho", Vec4{1, 1, 1, 1});
            add_amount(p, "noise_amp", "Ruído do brilho", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
            add_amount(p, "noise_freq", "Frequência do ruído", 16.0f, 0.1f, 20.0f, 0.1f, 20.0f);
            add_amount(p, "noise_speed", "Velocidade do ruído", 2.0f, -20.0f, 20.0f);
            p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
        }
        p.add_layer_ref("background", "Camada de fundo");
    }
    i32 input_layer_param() const noexcept override { return static_cast<i32>(bg_); }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kPercent] = ParamValue::scalar(50);
        return true;
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        const f32 t = progress(e);
        if (s_.tail && (fin(e.f(tail_ + kGlow), 0.0f) > 0.0f || fin(e.f(tail_ + kBorderW), 0.0f) > 0.0f || e.e(tail_ + kOpacity) != 1))
            return false;
        return e.e(kDirT) == 0 ? t <= 0.0f : t >= 1.0f;
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 L = layer_size(e, in);
        const Vec2 C = has(sCenter) ? layer_point(e, in, static_cast<u32>(idx_[sCenter])) : Vec2{0.5f * L.x, 0.5f * L.y};
        const Vec2 S = has(sShift) ? layer_point(e, in, static_cast<u32>(idx_[sShift])) : Vec2{0.5f * L.x, 0.5f * L.y};
        const f32 relw = std::max(val(e, sRelW, 1.0f), 0.01f);
        const f32 rotA = val(e, sRotate, 0.0f) * kRad, ang = val(e, sAngle, 0.0f) * kRad;
        const u32 dirShape = has(sDir) ? e.e(static_cast<u32>(idx_[sDir])) : 0u;
        // Padrões ("Encolher/Crescer"): medido com Crescer; encolher inverte. Formas: "para fora" inverte.
        const bool pattern = s_.kind == Kind::Checker || s_.kind == Kind::Dots || s_.kind == Kind::Tiles;
        const bool invert = pattern ? dirShape == 0 : dirShape == 1;
        u.p[1] = Vec4{static_cast<f32>(s_.kind), progress(e), flag(e.e(kDirT) == 1), flag(invert && s_.kind != Kind::Clock)};
        u.p[2] = Vec4{C.x, C.y, rotA, relw};
        Vec4 shape{}, norm{}, extra{};
        switch (s_.kind) {
        case Kind::Circle:
            norm.z = corner_max(L, [&](Vec2 q) { return std::hypot((q.x - C.x) / relw, q.y - C.y); });
            break;
        case Kind::Rect:
            shape.x = ang;
            norm.z = corner_max(L, [&](Vec2 q) {
                const Vec2 r = rot(Vec2{q.x - C.x, q.y - C.y}, ang);
                return std::max(std::abs(r.x) / relw, std::abs(r.y));
            });
            break;
        case Kind::Clock:
            shape = Vec4{val(e, sOpen, 0.0f) * kRad, val(e, sClose, 0.0f) * kRad, flag(dirShape == 1), 0};
            break;
        case Kind::Line: {
            shape.x = ang;
            const Vec2 r = border_range(L, [&](Vec2 q) { return rot(q, ang).x; });
            norm.x = r.x, norm.y = r.y;
            break;
        }
        case Kind::Wedge:
        case Kind::DWedge: {
            const f32 pt = std::max(val(e, sPoint, 2.0f), 0.0f);
            const bool dbl = s_.kind == Kind::DWedge;
            shape = Vec4{ang, pt, flag(dbl), 0};
            const Vec2 r = border_range(L, [&](Vec2 q) {
                const Vec2 w = rot(q, ang);
                return (dbl ? -std::abs(w.x) : w.x) + pt * std::abs(w.y);
            });
            norm.x = r.x, norm.y = r.y;
            break;
        }
        case Kind::FWedge: {
            const f32 as = std::max(val(e, sAspect, 1.0f), 0.01f);
            shape = Vec4{ang, as, 0, 0};
            norm.y = std::max(border_range(L, [&](Vec2 q) {
                                  const Vec2 w = rot(q, ang);
                                  const f32 a = std::abs(w.x) / as, b = std::abs(w.y);
                                  return std::max(a, b) - std::min(a, b);
                              }).y, 1e-3f);
            break;
        }
        case Kind::Star: {
            const f32 n = std::clamp(val(e, sPoints, 5.0f), 3.0f, 64.0f);
            const f32 k = std::cos(3.14159265f / n) / (1.0f + std::max(val(e, sPoint, 1.1f), 0.0f));
            shape = Vec4{ang, n, k, 0};
            norm.z = corner_max(L, [&](Vec2 q) { return std::hypot((q.x - C.x) / relw, q.y - C.y); });
            break;
        }
        case Kind::Checker:
        case Kind::Dots:
        case Kind::Stripes:
        case Kind::Tiles: {
            const f32 period = L.x / std::max(val(e, sFreq, 4.0f), 0.01f);
            shape = Vec4{ang, period, std::max(val(e, sRelWPre, 1.0f), 0.01f), val(e, sShiftStripes, 0.0f)};
            const u32 shape_ = s_.kind == Kind::Tiles ? std::min(e.e(static_cast<u32>(idx_[sTileShape])), 3u) : 0u;
            extra = Vec4{S.x, S.y, static_cast<f32>(shape_), val(e, sMorph, 0.0f) * kRad};
            // Estrelas: o campo é normalizado pelo maior valor dentro de um ladrilho (amostrado aqui).
            u.c[2] = Vec4{shape_ == 3 ? star_norm(extra.w + 25.0f * kRad) : 1.0f, 0, 0, 0};
            break;
        }
        case Kind::Rings: {
            const f32 freq = std::max(val(e, sFreq, 4.0f), 0.01f);
            shape = Vec4{0.5f * L.x / freq, 0.5f * val(e, sShiftStripes, 0.0f), std::clamp(val(e, sBulge, 0.0f), -1.0f, 1.0f),
                         val(e, sRadial, 0.0f)};
            norm.z = corner_max(L, [&](Vec2 q) { return std::hypot(q.x - C.x, q.y - C.y); });
            break;
        }
        case Kind::Pixelate:
        case Kind::Diffuse: {
            const f32 freq = std::max(val(e, sFreq, 20.0f), 0.01f);
            // Medido: blocos de altura ÷ frequência (a largura relativa estica em X).
            shape = Vec4{ang, s_.kind == Kind::Pixelate ? L.y / freq : 0.0f, std::max(val(e, sEdgeW, 960.0f), 1.0f),
                         s_.kind == Kind::Diffuse ? std::max(val(e, sDiffuse, 0.0f), 0.0f) : val(e, sSeed, 0.23f)};
            const Vec2 r = border_range(L, [&](Vec2 q) { return rot(q, ang).x; });
            norm.x = r.x, norm.y = r.y;
            break;
        }
        case Kind::Blobs:
        case Kind::Clouds:
        case Kind::Cells:
        case Kind::Weave: {
            f32 cell = L.x / std::max(val(e, sFreq, 4.0f), 0.01f);
            if (s_.kind == Kind::Blobs) cell /= 1.6f;   // medido: manchas menores que a célula
            if (s_.kind == Kind::Weave) cell *= 0.5f;   // tramas finas
            const f32 relx = s_.kind == Kind::Clouds ? val(e, sFreqRelX, 0.4f) : val(e, sRelW, 1.0f);
            // Nuvens e tramas andam com o tempo (px por segundo).
            const f32 sec = static_cast<f32>(e.time_frames() / std::max(e.framesPerSecond, 1e-6));
            Vec2 sh = has(sShift) ? S : Vec2{0.0f, 0.0f};
            if (s_.kind == Kind::Clouds) sh = Vec2{-(val(e, sShiftStartX, 0.0f) + val(e, sShiftSpeedX, 1920.0f) * sec),
                                                   -(val(e, sShiftStartY, 0.0f) + val(e, sShiftSpeedY, 0.0f) * sec)};
            if (s_.kind == Kind::Weave) sh = Vec2{S.x - val(e, sHSpeed, 0.0f) * sec, S.y - val(e, sVSpeed, 0.0f) * sec};
            const f32 oct = s_.kind == Kind::Cells ? 1.0f : std::clamp(val(e, sOctaves, 1.0f), 1.0f, 8.0f);
            // Esticar X: largura relativa (manchas, células) ou 1 ÷ frequência X relativa (nuvens).
            shape = Vec4{cell, s_.kind == Kind::Clouds ? 1.0f / std::max(relx, 0.01f) : std::max(relx, 0.01f), oct, val(e, sSeed, 0.23f)};
            extra = Vec4{sh.x, sh.y, s_.kind == Kind::Weave ? std::max(val(e, sRelLen, 10.0f), 0.1f) : 1.0f, 0};
            break;
        }
        case Kind::Flux:
        case Kind::Plasma: { // Renderizar-cortinas 2: ruído torcido (fluxo) ou camadas do ruído (plasma), que andam com o tempo
            const f32 cell = L.x / std::max(val(e, sFreq, 4.0f), 0.01f);
            const f32 sec = static_cast<f32>(e.time_frames() / std::max(e.framesPerSecond, 1e-6));
            shape = Vec4{cell, std::max(val(e, sFreqRelX, 1.0f), 0.01f), std::clamp(val(e, sOctaves, 2.0f), 1.0f, 8.0f), val(e, sSeed, 0.23f)};
            if (s_.kind == Kind::Flux) {
                const f32 ms = val(e, sMorphSpeed, 0.3f) * sec;
                norm = Vec4{std::max(val(e, sBubbleAmt, 1.0f), 0.0f), std::max(val(e, sBubbleSmooth, 60.0f), 0.0f), val(e, sRotate, 0.0f) * kRad, 0};
                extra = Vec4{S.x, S.y, val(e, sMorphX, 0.0f) * ms, val(e, sMorphY, 1.0f) * ms};
            } else {
                norm = Vec4{std::max(val(e, sLayers, 8.0f), 0.0f), val(e, sPhaseStart, 0.0f) + val(e, sPhaseSpeed, 2.0f) * sec, val(e, sPlasmaGrad, 0.0f),
                            val(e, sPlasmaGradAngle, 0.0f) * kRad};
                extra = Vec4{S.x, S.y, 0, 0};
            }
            break;
        }
        case Kind::Pointalize:
        case Kind::Bubble: {
            const f32 freq = std::max(val(e, sFreq, 20.0f), 0.01f);
            const f32 edge = std::max(val(e, sEdgeW, 960.0f), 1.0f);   // px absolutos, como no AE
            shape = Vec4{ang, s_.kind == Kind::Pointalize ? 1.3f * L.x / freq : L.x / freq, edge,
                         s_.kind == Kind::Pointalize ? val(e, sSeed, 0.23f) : std::max(val(e, sBubbleAmt, 0.5f), 0.0f)};
            const Vec2 r = border_range(L, [&](Vec2 q) { return rot(q, ang).x; });
            norm.x = r.x, norm.y = r.y;
            break;
        }
        }
        u.p[3] = shape;
        u.c[0] = norm;
        u.c[1] = extra;
        if (s_.kind != Kind::Tiles) u.c[2] = Vec4{1, 0, 0, 0};
        // Gradiente de tempo: projeção na direção do ângulo, normalizada na borda do quadro.
        const f32 ga = val(e, sGradAdd, 0.0f), gAng = val(e, sGradAngle, 0.0f) * kRad;
        const Vec2 gr = border_range(L, [&](Vec2 q) { return rot(q, gAng).x; });
        u.p[9] = Vec4{std::cos(gAng), std::sin(gAng), gr.x, gr.y};
        const f32 seconds = static_cast<f32>(e.time_frames() / std::max(e.framesPerSecond, 1e-6));
        if (s_.tail) {
            const u32 t = tail_;
            u.p[4] = Vec4{val(e, sSoft, 0.0f), std::max(fin(e.f(t + kBorderW), 0.0f), 0.0f), std::max(fin(e.f(t + kBorderSoft), 0.0f), 0.0f),
                          fin(e.f(t + kBorderShift), 0.0f)};
            const Vec4 bc = encoded(e.color(t + kBorderColor));
            u.p[5] = Vec4{bc.x, bc.y, bc.z, std::clamp(fin(e.f(t + kBorderOpacity), 1.0f), 0.0f, 1.0f)};
            u.p[6] = Vec4{std::max(fin(e.f(t + kGlow), 0.0f), 0.0f), 0.34f * std::max(fin(e.f(t + kGlowW), 24.0f), 0.0f),
                          std::max(fin(e.f(t + kNoiseAmp), 1.0f), 0.0f), fin(e.f(t + kNoiseFreq), 16.0f)};
            const Vec4 gc = encoded(e.color(t + kGlowColor));
            u.p[7] = Vec4{gc.x, gc.y, gc.z, seconds * fin(e.f(t + kNoiseSpeed), 2.0f)};
            u.p[8] = Vec4{std::max(fin(e.f(t + kWidthR), 1.0f), 0.0f), std::max(fin(e.f(t + kWidthG), 1.2f), 0.0f),
                          std::max(fin(e.f(t + kWidthB), 1.4f), 0.0f), ga};
            u.p[0].w = static_cast<f32>(std::min(e.e(t + kOpacity), 2u));
        } else {
            u.p[4] = Vec4{0, 0, 0, 0};
            u.p[8] = Vec4{1, 1, 1, ga};
            u.p[0].w = 1.0f;
        }
        return composite(ctx, e, in, u, 10, out);
    }

private:
    static constexpr u32 kPercent = 0, kDirT = 1, kAuto = 2, kHead = 3;
    enum : u32 { kBorderW = 0, kBorderColor, kBorderOpacity, kBorderSoft, kBorderShift, kGlow, kGlowW, kWidthR, kWidthG, kWidthB,
                 kGlowColor, kNoiseAmp, kNoiseFreq, kNoiseSpeed, kOpacity, kTailCount };

    static void add_amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi,
                           f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
    static Vec4 screen_color(u32 r, u32 g, u32 b) noexcept {
        return Vec4{Color::srgb_to_linear(static_cast<f32>(r) / 255.0f), Color::srgb_to_linear(static_cast<f32>(g) / 255.0f),
                    Color::srgb_to_linear(static_cast<f32>(b) / 255.0f), 1.0f};
    }
    static Vec4 encoded(Vec4 c) noexcept {
        return Vec4{Color::linear_to_srgb(std::clamp(fin(c.x, 0.0f), 0.0f, 1.0f)), Color::linear_to_srgb(std::clamp(fin(c.y, 0.0f), 0.0f, 1.0f)),
                    Color::linear_to_srgb(std::clamp(fin(c.z, 0.0f), 0.0f, 1.0f)), 1.0f};
    }
    void declare_slot(ParameterRegistry& p, SlotDef d) const {
        switch (d.s) {
        case sDir:
            if (s_.kind == Kind::Clock) p.add_enum("direction", "Sentido", kClockDir, 2, 0);
            else if (s_.kind == Kind::Checker) p.add_enum("checkers", "Quadrados", kShrinkGrow, 2, 1);
            else if (s_.kind == Kind::Dots) p.add_enum("dots", "Pontos", kShrinkGrow, 2, 1);
            else if (s_.kind == Kind::Tiles) p.add_enum("shapes_dir", "Formas", kShrinkGrow, 2, 1);
            else p.add_enum("wipe_direction", "Sentido da cortina", kInOut, 2, 0);
            break;
        case sSoft: add_amount(p, "edge_softness", "Suavidade da borda", d.def, 0.0f, 100.0f, 0.0f, 32767.0f); break;
        case sRelW: add_amount(p, s_.kind == Kind::Pixelate ? "pixel_rel_width" : "rel_width", "Largura relativa", d.def, 0.1f, 4.0f, 0.01f, 32767.0f); break;
        case sRotate: p.add_angle("rotate", "Girar", d.def); break;
        case sAngle: p.add_angle("angle", "Ângulo", d.def); break;
        case sCenter:
            p.add_point2("center", "Centro", Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
            p.typed_range(-10.0f, 11.0f);
            break;
        case sOpen: p.add_angle("angle_open", "Ângulo de abertura", d.def); break;
        case sClose: p.add_angle("angle_close", "Ângulo de fechamento", d.def); break;
        case sPoint: add_amount(p, "pointiness", "Ponta", d.def, 0.0f, 8.0f, 0.0f, 32767.0f); break;
        case sPoints: add_amount(p, "points", "Pontas", d.def, 3.0f, 24.0f, 3.0f, 32767.0f); break;
        case sAspect: add_amount(p, "aspect_scale", "Proporção", d.def, 0.1f, 4.0f, 0.01f, 32767.0f); break;
        case sFreq:
            add_amount(p, s_.kind == Kind::Pixelate ? "pixel_frequency" : "frequency", s_.kind == Kind::Pixelate ? "Blocos na largura" : "Frequência",
                       d.def, 0.5f, s_.kind == Kind::Pixelate ? 200.0f : 40.0f, 0.1f, 32767.0f);
            break;
        case sRelWPre: add_amount(p, "rel_wid_pre_rot", "Largura relativa antes do giro", d.def, 0.1f, 4.0f, 0.1f, 32767.0f); break;
        case sShift:
            p.add_point2("shift", "Deslocar", Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
            p.typed_range(-10.0f, 11.0f);
            break;
        case sShiftStripes: add_amount(p, "shift_stripes", "Deslocar faixas", d.def, -2.0f, 2.0f); break;
        case sGradAdd: add_amount(p, "grad_add", "Gradiente de tempo", d.def, -2.0f, 2.0f, -10.0f, 10.0f); break;
        case sGradAngle: p.add_angle("grad_angle", "Ângulo do gradiente", d.def); break;
        case sBulge: add_amount(p, "bulge", "Bojo", d.def, -1.0f, 1.0f, -1.0f, 1.0f); break;
        case sRadial: add_amount(p, "radial_grad", "Gradiente radial", d.def, -2.0f, 2.0f); break;
        case sTileShape: p.add_enum("tile_shapes", "Forma dos ladrilhos", kTileShapes, 4, 0); break;
        case sMorph: p.add_angle("morph_shapes", "Girar os lados", d.def); break;
        case sEdgeW: add_amount(p, "edge_width", "Largura da frente", d.def, 26.5f, 3000.0f, 26.5f, 32767.0f); break;
        case sChunky: add_amount(p, "chunky", "Blocos maiores", d.def, 0.0f, 4.0f, 0.0f, 32767.0f); break;
        case sSeed: add_amount(p, "seed", "Semente", d.def, 0.0f, 1.0f, 0.0f, 32767.0f); break;
        case sDiffuse: add_amount(p, "diffuse_amount", "Difusão", d.def, 0.0f, 500.0f, 0.0f, 32767.0f); break;
        case sWrapX: p.add_enum("wrap_x", "Borda em X", kWrap, 3, static_cast<u32>(d.def)); break;
        case sWrapY: p.add_enum("wrap_y", "Borda em Y", kWrap, 3, static_cast<u32>(d.def)); break;
        case sOctaves: add_amount(p, "octaves", "Oitavas", d.def, 1.0f, 8.0f, 1.0f, 32767.0f); break;
        case sCells: add_amount(p, "cells", "Células", d.def, 1.0f, 3.0f, 1.0f, 32767.0f); break;
        case sStrands: add_amount(p, "strands", "Tramas", d.def, 1.0f, 4.0f, 1.0f, 32767.0f); break;
        case sRelLen: add_amount(p, "rel_length", "Comprimento relativo", d.def, 1.0f, 40.0f, 0.1f, 32767.0f); break;
        case sBubbleAmt: add_amount(p, "bubble_amount", "Bolhas", d.def, 0.0f, 2.0f, 0.0f, 32767.0f); break;
        case sFreqRelX: add_amount(p, "frequency_rel_x", "Frequência X relativa", d.def, 0.1f, 4.0f, 0.01f, 32767.0f); break;
        case sShiftStartX: add_amount(p, "shift_start_x", "Início do deslocamento X", d.def, -2000.0f, 2000.0f); break;
        case sShiftStartY: add_amount(p, "shift_start_y", "Início do deslocamento Y", d.def, -2000.0f, 2000.0f); break;
        case sShiftSpeedX: add_amount(p, "shift_speed_x", "Velocidade X", d.def, -4000.0f, 4000.0f); break;
        case sShiftSpeedY: add_amount(p, "shift_speed_y", "Velocidade Y", d.def, -4000.0f, 4000.0f); break;
        case sHSpeed: add_amount(p, "h_speed_x", "Velocidade das tramas H", d.def, -4000.0f, 4000.0f); break;
        case sVSpeed: add_amount(p, "v_speed_y", "Velocidade das tramas V", d.def, -4000.0f, 4000.0f); break;
        case sStrokeLen: add_amount(p, "stroke_length", "Comprimento do traço", d.def, -10.0f, 10.0f); break;
        case sStrokeAlign: add_amount(p, "stroke_align", "Alinhar o traço", d.def, 0.0f, 1.0f, 0.0f, 1.0f); break;
        case sBubbleSmooth: add_amount(p, "bubble_smooth", "Suavidade das bolhas", d.def, 0.0f, 200.0f, 0.0f, 32767.0f); break;
        case sMorphX: add_amount(p, "morph_x", "Mudança X", d.def, -4.0f, 4.0f); break;
        case sMorphY: add_amount(p, "morph_y", "Mudança Y", d.def, -4.0f, 4.0f); break;
        case sMorphSpeed: add_amount(p, "morph_speed", "Velocidade da mudança", d.def, -4.0f, 4.0f); break;
        case sPlasmaGrad: add_amount(p, "plasma_grad", "Degradê do plasma", d.def, -4.0f, 4.0f); break;
        case sPlasmaGradAngle: p.add_angle("plasma_grad_angle", "Ângulo do degradê do plasma", d.def); break;
        case sLayers: add_amount(p, "layers", "Camadas", d.def, 0.1f, 40.0f, 0.0f, 32767.0f); break;
        case sPhaseStart: add_amount(p, "phase_start", "Fase inicial", d.def, -4.0f, 4.0f); break;
        case sPhaseSpeed: add_amount(p, "phase_speed", "Velocidade da fase", d.def, -10.0f, 10.0f); break;
        case sCount: break;
        }
    }
    /// Maior valor do campo de lados girados (setores com fronteira em −μ/2) dentro de um hexágono de circunraio 1.
    static f32 star_norm(f32 mu) noexcept {
        f32 m = 1e-3f;
        for (int ri = 1; ri <= 24; ++ri)
            for (int ai = 0; ai < 360; ai += 2) {
                const f32 r = static_cast<f32>(ri) / 24.0f, th = static_cast<f32>(ai) * kRad;
                const Vec2 q{r * std::cos(th), r * std::sin(th)};
                if (std::max(std::abs(q.y), 0.8660254f * std::abs(q.x) + 0.5f * std::abs(q.y)) > 0.8660254f) continue;
                const f32 k = std::floor((std::atan2(q.y, q.x) - 0.5235988f + 0.5f * mu) / 1.0471976f + 0.5f);
                const f32 t = 0.5235988f + 1.0471976f * k + mu;
                m = std::max(m, (q.x * std::cos(t) + q.y * std::sin(t)) / (0.8660254f * std::cos(mu)));
            }
        return m;
    }
    bool has(Slot s) const noexcept { return idx_[s] >= 0; }
    f32 val(const EffectEval& e, Slot s, f32 fallback) const noexcept {
        return has(s) ? fin(e.f(static_cast<u32>(idx_[s])), fallback) : fallback;
    }
    static f32 progress(const EffectEval& e) noexcept {
        return std::clamp(e.b(kAuto) ? fin(e.clipProgress, 0.0f) : fin(e.f(kPercent), 0.0f) * 0.01f, 0.0f, 1.0f);
    }
    Status composite(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, AeUniforms& u, u32 mode, LayerImage& out) const {
        const u64 ref = e.value(bg_).ref;
        const LayerImage* bg = ref ? ctx.layer_input(ref) : nullptr;
        const Vec2 ls = layer_size(e, in);
        // p[10]: x = 1 há fundo, zw = tamanho dele (px), centralizado na camada.
        u.p[10] = Vec4{bg ? 1.0f : 0.0f, 0.0f, bg ? std::max(bg->region.w, 1.0f) : ls.x, bg ? std::max(bg->region.h, 1.0f) : ls.y};
        u.p[0].x = static_cast<f32>(mode);
        const PassTexture tex1{bg ? bg->texture : in.texture, {}, CommonSampler::LinearBorder};
        return ae_pass(ctx, in, u, kWipeShaders[static_cast<u32>(s_.kind)], "wipe", CommonSampler::LinearClamp, out, &tex1, 1);
    }

    const Spec& s_;
    EffectInfo info_;
    std::array<i32, sCount> idx_{};
    u32 tail_ = 0, bg_ = 0;
};

// --- Dissolve ---------------------------------------------------------------------
// Medido: mistura linear com velocidade em torno do meio e entrada/saída lentas
// (aceleração constante nas pontas).
class Dissolve final : public Effect {
public:
    enum : u32 { kPercent = 0, kDirT, kAuto, kSpeed, kSlowIn, kSlowOut, kBackground };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.transition.dissolve_ease", "Dissolve", "Transição", EffectClass::Neighborhood};
        return i;
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_stylize_dissolve_frag, work));
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("dissolve_percent", "Progresso", 0.0f, 0.0f, 100.0f, kParamAnimatable | kParamPercent, "%");
        p.add_enum("transition_dir", "Direção da transição", kTransitionDir, 2, 0);
        p.add_bool("auto_transition", "Transição automática", false);
        p.add_float("dissolve_speed", "Velocidade", 1.0f, 1.0f, 10.0f, kAnim);
        p.typed_range(1.0f, 32767.0f);
        p.add_float("slow_in", "Devagar no início", 0.2f, 0.0f, 1.0f, kAnim);
        p.add_float("slow_out", "Devagar no fim", 0.2f, 0.0f, 1.0f, kAnim);
        p.add_layer_ref("background", "Camada de fundo");
    }
    i32 input_layer_param() const noexcept override { return static_cast<i32>(kBackground); }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kPercent] = ParamValue::scalar(50);
        return true;
    }
    static f32 eased(const EffectEval& e) noexcept {
        f32 t = std::clamp(e.b(kAuto) ? fin(e.clipProgress, 0.0f) : fin(e.f(kPercent), 0.0f) * 0.01f, 0.0f, 1.0f);
        t = std::clamp(0.5f + (t - 0.5f) * std::max(fin(e.f(kSpeed), 1.0f), 1.0f), 0.0f, 1.0f);
        // Medido: aceleração constante até devagar-no-início ÷ 2, velocidade constante, desaceleração no fim.
        const f32 a = 0.5f * std::clamp(fin(e.f(kSlowIn), 0.2f), 0.0f, 1.0f), b = 0.5f * std::clamp(fin(e.f(kSlowOut), 0.2f), 0.0f, 1.0f);
        const f32 v = 1.0f / (1.0f - 0.5f * a - 0.5f * b);
        if (t < a) return v * t * t / (2.0f * a);
        if (t > 1.0f - b) return 1.0f - v * (1.0f - t) * (1.0f - t) / (2.0f * b);
        return v * (0.5f * a + t - a);
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        const f32 k = eased(e);
        return e.e(kDirT) == 0 ? k <= 0.0f : k >= 1.0f;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const f32 k = eased(e);
        u.p[1] = Vec4{e.e(kDirT) == 0 ? 1.0f - k : k, 0, 0, 0}; // quanto do primeiro plano fica
        const u64 ref = e.value(kBackground).ref;
        const LayerImage* bg = ref ? ctx.layer_input(ref) : nullptr;
        const Vec2 ls = layer_size(e, in);
        u.p[10] = Vec4{bg ? 1.0f : 0.0f, 0.0f, bg ? std::max(bg->region.w, 1.0f) : ls.x, bg ? std::max(bg->region.h, 1.0f) : ls.y};
        u.p[0].x = 11.0f;
        const PassTexture tex1{bg ? bg->texture : in.texture, {}, CommonSampler::LinearBorder};
        return ae_pass(ctx, in, u, ShaderId::effects_stylize_dissolve_frag, "dissolve", CommonSampler::LinearClamp, out, &tex1, 1);
    }
};

} // namespace

void register_fx_wipe_noise(EffectRegistry& registry) {
    for (const Spec& s : kNoiseSpecs) (void)registry.add(std::make_unique<Wipe>(s));
}

void register_fx_wipe_noise2(EffectRegistry& registry) {
    for (const Spec& s : kNoiseSpecs2) (void)registry.add(std::make_unique<Wipe>(s));
}

void register_fx_wipe(EffectRegistry& registry) {
    for (const Spec& s : kSpecs) (void)registry.add(std::make_unique<Wipe>(s));
    (void)registry.add(std::make_unique<Dissolve>());
}

} // namespace aurea::builtin
