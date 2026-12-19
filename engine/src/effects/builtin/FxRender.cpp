// =============================================================================
//  Lote "Renderizar 1": Gradient, GradientRadial, GradientMulti, Grid e Shape,
//  de um passe só nos shaders de effects/stylize (fx115_stylize.glsl, modo 14).
//
//  Especificação por COMPORTAMENTO medido no After Effects (LOTE_RENDER1.md).
//   - gradiente: mistura em cor codificada; "curva suave" = cosseno (0,5 − 0,5·cos πt);
//   - radial: elipse (altura relativa), entre o raio interno e o externo;
//   - vários pontos: média ponderada (tamanho·suavidade do ponto)²/(d² + (60·suavidade)²) (aproximado, ~10/255);
//   - grade: células = tamanho da grade × relativa ÷ caixas; linha = largura × tamanho ÷ largura da camada; principais contadas da borda;
//   - forma: raio = tamanho; 2n vértices com o interno em mix(1, cos(π/n), pontiagudo); arredondar mistura com a elipse.
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "Fx115Base.hpp"

#include <array>

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;

const char* const kCombineGrad[] = {"Só o gradiente", "Multiplicar", "Somar", "Tela", "Diferença", "Sobrepor"};
const char* const kCombineGrid[] = {"Por cima", "Exclusão", "Só a grade"};
const char* const kCombineShape[] = {"Só a forma", "Multiplicar", "Somar", "Tela", "Diferença", "Sobrepor", "Por cima"};
const char* const kInputOpacity[] = {"Tudo opaco", "Normal", "Como pré-multiplicado"};
const char* const kOutputOpacity[] = {"Tudo opaco", "Copiar da entrada"};

class FxRenderBase : public Fx115 {
public:
    FxRenderBase(EffectInfo i, ShaderId shader) noexcept : Fx115(i), shader_(shader) {}

protected:
    ShaderId main_shader() const noexcept override { return shader_; }
    static void amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi, f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
    static void point(ParameterRegistry& p, const char* id, const char* label, Vec2 def) {
        p.add_point2(id, label, def, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
    }
    static Vec4 enc(Vec4 c) noexcept { return encoded(c); }
    /// p[0]: x = modo 14, z = combinar, w = opacidade (entrada); p[11].x = opacidade da saída.
    Status pass(EffectBuildContext& ctx, const LayerImage& in, AeUniforms& u, u32 combine, u32 inOpacity, u32 outOpacity, LayerImage& out) const {
        u.p[0] = Vec4{14.0f, 0.0f, static_cast<f32>(combine), static_cast<f32>(inOpacity)};
        u.p[11].x = static_cast<f32>(outOpacity);
        return ae_pass(ctx, in, u, shader_, "render1", CommonSampler::LinearClamp, out);
    }

private:
    ShaderId shader_; ///< o shader só deste efeito (effects/stylize)
};

// --- Gradient --------------------------------------------------------------------
class Gradient final : public FxRenderBase {
public:
    enum : u32 { kStart = 0, kEnd, kStartColor, kEndColor, kSwap, kBright, kNoise, kSmooth, kBgBright, kCombine, kInOpacity, kOutOpacity };
    Gradient() : FxRenderBase({"aurea.generate.gradient_linear_two", "Gradient", "Gerar", EffectClass::Neighborhood}, ShaderId::effects_stylize_gradient_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        point(p, "start", "Início", Vec2{0.5f, 0.1029f});
        point(p, "end", "Fim", Vec2{0.5f, 0.8971f});
        p.add_color("start_color", "Cor do início", Vec4{1, 1, 1, 1});
        p.add_color("end_color", "Cor do fim", Vec4{0, 0, 0, 1});
        p.add_bool("swap_colors", "Trocar as cores", false);
        amount(p, "brightness", "Brilho", 1.0f, 0.0f, 4.0f);
        amount(p, "add_noise", "Ruído", 0.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount(p, "smooth_curve", "Curva suave", 0.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "bg_brightness", "Brilho do fundo", 1.0f, 0.0f, 4.0f);
        p.add_enum("combine", "Combinar", kCombineGrad, 6, 0);
        p.add_enum("input_opacity", "Opacidade da entrada", kInputOpacity, 3, 1);
        p.add_enum("output_opacity", "Opacidade da saída", kOutputOpacity, 2, 1);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 a = layer_point(e, in, kStart), b = layer_point(e, in, kEnd);
        Vec4 c0 = enc(e.color(kStartColor)), c1 = enc(e.color(kEndColor));
        if (e.b(kSwap)) std::swap(c0, c1);
        u.p[1] = Vec4{a.x, a.y, b.x, b.y};
        u.p[2] = c0;
        u.p[3] = c1;
        u.p[4] = Vec4{fin(e.f(kBright), 1.0f), fin(e.f(kNoise), 0.0f), std::clamp(fin(e.f(kSmooth), 0.0f), 0.0f, 1.0f), fin(e.f(kBgBright), 1.0f)};
        return pass(ctx, in, u, std::min(e.e(kCombine), 5u), std::min(e.e(kInOpacity), 2u), std::min(e.e(kOutOpacity), 1u), out);
    }
};

// --- GradientRadial --------------------------------------------------------------
class GradientRadial final : public FxRenderBase {
public:
    enum : u32 { kCenter = 0, kInner, kOuter, kRelH, kRelW, kRotate, kInnerColor, kOuterColor, kSwap, kBright, kNoise, kSmooth, kBgBright,
                 kCombine, kInOpacity, kOutOpacity };
    GradientRadial() : FxRenderBase({"aurea.generate.gradient_radial_ellipse", "GradientRadial", "Gerar", EffectClass::Neighborhood}, ShaderId::effects_stylize_gradient_radial_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        point(p, "center", "Centro", Vec2{0.5f, 0.5f});
        amount(p, "inner_radius", "Raio interno", 134.4f, 0.0f, 2000.0f, 0.0f, 32767.0f);
        amount(p, "outer_radius", "Raio externo", 960.0f, 0.0f, 4000.0f, 0.0f, 32767.0f);
        amount(p, "rel_height", "Altura relativa", 0.75f, 0.05f, 4.0f, 0.01f, 32767.0f);
        amount(p, "rel_width", "Largura relativa", 1.0f, 0.05f, 4.0f, 0.01f, 32767.0f);
        p.add_angle("rotate", "Girar", 0.0f);
        p.add_color("inner_color", "Cor interna", Vec4{1, 1, 1, 1});
        p.add_color("outer_color", "Cor externa", Vec4{0, 0, 0, 1});
        p.add_bool("swap_colors", "Trocar as cores", false);
        amount(p, "brightness", "Brilho", 1.0f, 0.0f, 4.0f);
        amount(p, "add_noise", "Ruído", 0.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        amount(p, "smooth_curve", "Curva suave", 0.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        amount(p, "bg_brightness", "Brilho do fundo", 1.0f, 0.0f, 4.0f);
        p.add_enum("combine", "Combinar", kCombineGrad, 6, 0);
        p.add_enum("input_opacity", "Opacidade da entrada", kInputOpacity, 3, 1);
        p.add_enum("output_opacity", "Opacidade da saída", kOutputOpacity, 2, 1);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 c = layer_point(e, in, kCenter);
        Vec4 c0 = enc(e.color(kInnerColor)), c1 = enc(e.color(kOuterColor));
        if (e.b(kSwap)) std::swap(c0, c1);
        u.p[1] = Vec4{c.x, c.y, std::max(fin(e.f(kInner), 0.0f), 0.0f), std::max(fin(e.f(kOuter), 960.0f), 0.0f)};
        u.p[2] = c0;
        u.p[3] = c1;
        u.p[4] = Vec4{fin(e.f(kBright), 1.0f), fin(e.f(kNoise), 0.0f), std::clamp(fin(e.f(kSmooth), 0.0f), 0.0f, 1.0f), fin(e.f(kBgBright), 1.0f)};
        u.p[5] = Vec4{std::max(fin(e.f(kRelW), 1.0f), 0.01f), std::max(fin(e.f(kRelH), 0.75f), 0.01f), fin(e.f(kRotate), 0.0f) * kRad, 0};
        return pass(ctx, in, u, std::min(e.e(kCombine), 5u), std::min(e.e(kInOpacity), 2u), std::min(e.e(kOutOpacity), 1u), out);
    }
};

// --- GradientMulti ---------------------------------------------------------------
class GradientMulti final : public FxRenderBase {
public:
    enum : u32 { kSoft = 0, kFalloff, kFirst = 2, kPerPoint = 5, kCombine = kFirst + 6 * kPerPoint, kBgBright, kInOpacity, kOutOpacity };
    GradientMulti() : FxRenderBase({"aurea.generate.gradient_multi_point", "GradientMulti", "Gerar", EffectClass::Neighborhood}, ShaderId::effects_stylize_gradient_multi_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "softness", "Suavidade", 1.0f, 0.05f, 4.0f, 0.0f, 32767.0f);
        amount(p, "softness_falloff", "Queda da suavidade", 0.0f, 0.0f, 1.0f, 0.0f, 32767.0f);
        static const Vec4 kColors[6] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 1, 1}, {1, 1, 0, 1}, {0, 1, 1, 1}};
        static const Vec2 kPoints[6] = {{0.0139f, 0.9794f}, {0.0139f, 0.0329f}, {0.9861f, 0.0329f}, {0.9861f, 0.9794f}, {0.4167f, 0.5f}, {0.5833f, 0.5f}};
        static const char* const kIds[6][5] = {
            {"point1_enable", "color1", "point1", "softness1", "size1"}, {"point2_enable", "color2", "point2", "softness2", "size2"},
            {"point3_enable", "color3", "point3", "softness3", "size3"}, {"point4_enable", "color4", "point4", "softness4", "size4"},
            {"point5_enable", "color5", "point5", "softness5", "size5"}, {"point6_enable", "color6", "point6", "softness6", "size6"}};
        static const char* const kLabels[6][5] = {
            {"Ponto 1", "Cor 1", "Posição 1", "Suavidade 1", "Tamanho 1"}, {"Ponto 2", "Cor 2", "Posição 2", "Suavidade 2", "Tamanho 2"},
            {"Ponto 3", "Cor 3", "Posição 3", "Suavidade 3", "Tamanho 3"}, {"Ponto 4", "Cor 4", "Posição 4", "Suavidade 4", "Tamanho 4"},
            {"Ponto 5", "Cor 5", "Posição 5", "Suavidade 5", "Tamanho 5"}, {"Ponto 6", "Cor 6", "Posição 6", "Suavidade 6", "Tamanho 6"}};
        for (int i = 0; i < 6; ++i) {
            p.add_bool(kIds[i][0], kLabels[i][0], i < 3);
            p.add_color(kIds[i][1], kLabels[i][1], kColors[i]);
            point(p, kIds[i][2], kLabels[i][2], kPoints[i]);
            amount(p, kIds[i][3], kLabels[i][3], 1.0f, 0.05f, 4.0f, 0.0f, 32767.0f);
            amount(p, kIds[i][4], kLabels[i][4], 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        }
        p.add_enum("combine", "Combinar", kCombineGrad, 6, 0);
        amount(p, "bg_brightness", "Brilho do fundo", 1.0f, 0.0f, 4.0f);
        p.add_enum("input_opacity", "Opacidade da entrada", kInputOpacity, 3, 1);
        p.add_enum("output_opacity", "Opacidade da saída", kOutputOpacity, 2, 1);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const f32 soft = std::max(fin(e.f(kSoft), 1.0f), 0.01f);
        // p[1..6] = (posição, raio de suavidade px, peso); c[0..2] e p[7..9] = cores (codificadas, alfa = ligado).
        for (u32 i = 0; i < 6; ++i) {
            const u32 b = kFirst + i * kPerPoint;
            const Vec2 q = layer_point(e, in, b + 2);
            u.p[1 + i] = Vec4{q.x, q.y, std::max(fin(e.f(b + 3), 1.0f), 0.01f), std::max(fin(e.f(b + 4), 1.0f), 0.0f)};
            Vec4 col = enc(e.color(b + 1));
            col.w = flag(e.b(b));
            if (i < 3) u.c[i] = col;
            else u.p[7 + (i - 3)] = col;
        }
        u.p[10] = Vec4{fin(e.f(kBgBright), 1.0f), 60.0f * soft, 0, 0};
        return pass(ctx, in, u, std::min(e.e(kCombine), 5u), std::min(e.e(kInOpacity), 2u), std::min(e.e(kOutOpacity), 1u), out);
    }
};

// --- Grid ------------------------------------------------------------------------
class Grid final : public FxRenderBase {
public:
    enum : u32 { kBoxesX = 0, kBoxesY, kSize, kSizeX, kSizeY, kShift, kLineW, kHRel, kVRel, kMajorSpacing, kMajorW, kBright, kColor, kGridOpacity,
                 kLatitude, kSwing, kRoll, kZ, kTele, kBgBright, kCombine, kOpacity };
    Grid() : FxRenderBase({"aurea.generate.grid_lines_plane", "Grid", "Gerar", EffectClass::Neighborhood}, ShaderId::effects_stylize_grid_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        amount(p, "boxes_x", "Caixas em X", 24.0f, 1.0f, 100.0f, 0.01f, 32767.0f);
        amount(p, "boxes_y", "Caixas em Y", 16.0f, 1.0f, 100.0f, 0.01f, 32767.0f);
        amount(p, "grid_size", "Tamanho da grade", 1920.0f, 10.0f, 8000.0f, 0.0f, 32767.0f);
        amount(p, "grid_size_x", "Tamanho relativo X", 1.0f, 0.05f, 4.0f, 0.0f, 32767.0f);
        amount(p, "grid_size_y", "Tamanho relativo Y", 0.75f, 0.05f, 4.0f, 0.0f, 32767.0f);
        point(p, "shift", "Deslocar", Vec2{0.5f, 0.5f});
        amount(p, "line_width", "Largura da linha", 2.688f, 0.0f, 20.0f, 0.0f, 32767.0f);
        amount(p, "h_line_rel_width", "Linhas horizontais", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "v_line_rel_width", "Linhas verticais", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        amount(p, "major_line_spacing", "Espaço das linhas principais", 4.0f, 1.0f, 20.0f, 0.0f, 32767.0f);
        amount(p, "major_line_width", "Largura das principais", 2.5f, 0.0f, 10.0f, 0.0f, 32767.0f);
        amount(p, "brightness", "Brilho", 1.0f, 0.0f, 4.0f);
        p.add_color("color", "Cor", Vec4{1, 1, 1, 1});
        amount(p, "grid_opacity", "Opacidade da grade", 1.0f, 0.0f, 1.0f, 0.0f, 1.0f);
        p.add_angle("latitude", "Latitude", 0.0f);
        p.add_angle("swing", "Balanço", 0.0f);
        p.add_angle("roll", "Rolagem", 0.0f);
        amount(p, "z_dist", "Distância", 1.0f, 0.05f, 10.0f, 0.001f, 32767.0f);
        amount(p, "tele_lens_width", "Lente tele", 1.0f, 0.1f, 10.0f, 0.001f, 32767.0f);
        amount(p, "bg_brightness", "Brilho do fundo", 1.0f, 0.0f, 4.0f);
        p.add_enum("combine", "Combinar", kCombineGrid, 3, 0);
        p.add_enum("opacity", "Opacidade", kInputOpacity, 3, 1);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 L = layer_size(e, in), s = layer_point(e, in, kShift);
        const f32 size = std::max(fin(e.f(kSize), 1920.0f), 1.0f);
        const f32 cx = size * std::max(fin(e.f(kSizeX), 1.0f), 1e-3f) / std::max(fin(e.f(kBoxesX), 24.0f), 0.01f);
        const f32 cy = size * std::max(fin(e.f(kSizeY), 0.75f), 1e-3f) / std::max(fin(e.f(kBoxesY), 16.0f), 0.01f);
        // Medido: largura da linha em px = valor × tamanho da grade ÷ largura da camada (256 e 320 conferidos).
        const f32 lw = std::max(fin(e.f(kLineW), 2.688f), 0.0f) * size / std::max(L.x, 1.0f);
        u.p[1] = Vec4{s.x, s.y, cx, cy};
        u.p[2] = Vec4{lw * std::max(fin(e.f(kVRel), 1.0f), 0.0f), lw * std::max(fin(e.f(kHRel), 1.0f), 0.0f),
                      std::max(fin(e.f(kMajorSpacing), 4.0f), 1.0f), std::max(fin(e.f(kMajorW), 2.5f), 0.0f)};
        const Vec4 c = enc(e.color(kColor));
        u.p[3] = Vec4{c.x, c.y, c.z, std::clamp(fin(e.f(kGridOpacity), 1.0f), 0.0f, 1.0f) * fin(e.f(kBright), 1.0f)};
        // Plano em perspectiva (as contas da WarpPerspective): olho a (L/2)·tele, distância (L/2)·z.
        const f32 lat = fin(e.f(kLatitude), 0.0f) * kRad, sw = fin(e.f(kSwing), 0.0f) * kRad, ro = fin(e.f(kRoll), 0.0f) * kRad;
        u.p[4] = Vec4{lat, sw, ro, 0.5f * L.x * std::max(fin(e.f(kTele), 1.0f), 1e-3f)};
        u.p[5] = Vec4{0.5f * L.x * std::max(fin(e.f(kZ), 1.0f), 1e-3f) / std::max(fin(e.f(kTele), 1.0f), 1e-3f), fin(e.f(kBgBright), 1.0f),
                      std::round(fin(e.f(kBoxesX), 24.0f)), std::round(fin(e.f(kBoxesY), 16.0f))};
        return pass(ctx, in, u, std::min(e.e(kCombine), 2u), std::min(e.e(kOpacity), 2u), 1, out);
    }
};

// --- Shape -----------------------------------------------------------------------
class Shape final : public FxRenderBase {
public:
    enum : u32 { kCenter = 0, kSize, kRelW, kRelH, kPoints, kPointiness, kRound, kSwirl, kRotate, kRotatePre, kBlur, kBright1, kColor1, kColor0,
                 kOffset0, kBgBright, kCombine, kOpacity };
    Shape() : FxRenderBase({"aurea.generate.shape_star_polygon", "Shape", "Gerar", EffectClass::Neighborhood}, ShaderId::effects_stylize_shape_frag) {}
    void declare_parameters(ParameterRegistry& p) const override {
        point(p, "center", "Centro", Vec2{0.5f, 0.5f});
        amount(p, "size", "Tamanho", 480.0f, 0.0f, 2000.0f, 0.0f, 32767.0f);
        amount(p, "rel_width", "Largura relativa", 1.4f, 0.05f, 4.0f, 0.0f, 32767.0f);
        amount(p, "rel_height", "Altura relativa", 1.0f, 0.05f, 4.0f, 0.0f, 32767.0f);
        amount(p, "points", "Pontas", 5.0f, 2.0f, 24.0f, 1.0f, 32767.0f);
        amount(p, "pointiness", "Pontiagudo", 0.0f, -1.0f, 4.0f);
        amount(p, "roundness", "Arredondar", 1.0f, 0.0f, 1.0f);
        amount(p, "swirl", "Redemoinho", 0.0f, -4.0f, 4.0f);
        p.add_angle("rotate", "Girar", 0.0f);
        p.add_angle("rotate_pre_scale", "Girar antes de esticar", 0.0f);
        amount(p, "blur", "Desfoque", 0.0f, 0.0f, 200.0f, 0.0f, 32767.0f);
        amount(p, "brightness1", "Brilho da forma", 1.0f, 0.0f, 4.0f);
        p.add_color("color1", "Cor da forma", Vec4{1, 1, 1, 1});
        p.add_color("color0", "Cor de fora", Vec4{0, 0, 0, 1});
        amount(p, "offset0", "Deslocar fora", 0.0f, -1.0f, 1.0f);
        amount(p, "bg_brightness", "Brilho do fundo", 1.0f, 0.0f, 4.0f);
        p.add_enum("combine", "Combinar", kCombineShape, 7, 6);
        p.add_enum("opacity", "Opacidade", kInputOpacity, 3, 1);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 c = layer_point(e, in, kCenter);
        const f32 n = std::clamp(fin(e.f(kPoints), 5.0f), 2.0f, 64.0f);
        // Medido: pontiagudo 0 = 2n lados (os vértices internos no mesmo raio), 1 = n lados (no meio das arestas).
        const f32 k = 1.0f + fin(e.f(kPointiness), 0.0f) * (std::cos(3.14159265f / n) - 1.0f);
        u.p[1] = Vec4{c.x, c.y, std::max(fin(e.f(kSize), 480.0f), 0.0f), n};
        u.p[2] = Vec4{std::max(fin(e.f(kRelW), 1.4f), 0.01f), std::max(fin(e.f(kRelH), 1.0f), 0.01f), std::max(k, 0.01f),
                      std::clamp(fin(e.f(kRound), 1.0f), 0.0f, 1.0f)};
        u.p[3] = Vec4{fin(e.f(kSwirl), 0.0f), fin(e.f(kRotate), 0.0f) * kRad, fin(e.f(kRotatePre), 0.0f) * kRad, std::max(fin(e.f(kBlur), 0.0f), 0.0f)};
        Vec4 c1 = enc(e.color(kColor1));
        c1.w = fin(e.f(kBright1), 1.0f);
        u.p[4] = c1;
        Vec4 c0 = enc(e.color(kColor0));
        c0.w = fin(e.f(kOffset0), 0.0f);
        u.p[5] = c0;
        u.p[6] = Vec4{fin(e.f(kBgBright), 1.0f), 0, 0, 0};
        return pass(ctx, in, u, std::min(e.e(kCombine), 6u), std::min(e.e(kOpacity), 2u), 1, out);
    }
};

} // namespace

void register_fx_render(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<Gradient>());
    (void)registry.add(std::make_unique<GradientRadial>());
    (void)registry.add(std::make_unique<GradientMulti>());
    (void)registry.add(std::make_unique<Grid>());
    (void)registry.add(std::make_unique<Shape>());
}

} // namespace aurea::builtin
