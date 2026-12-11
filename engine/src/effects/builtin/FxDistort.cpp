// =============================================================================
//  Lote "Distorcer" (parte 1): WarpTransform, WarpCornerPin, WarpPolar,
//  WarpVortex, WarpWaves, WarpFishEye e WarpMagnify.
//
//  Especificação por COMPORTAMENTO: cada deformação foi medida no After Effects
//  numa imagem de coordenadas (vermelho = x, verde = y): a saída diz de onde cada
//  pixel amostra, e as regras abaixo reproduzem esse mapa (erro de ~0,4 px, a
//  quantização do PNG). Notas em build/reference/sapphire-2026.5/LOTE_DISTORT1.md.
//  As contas são do Aurea (shaders/effects/fx115_warp2.frag).
//
//   - transformar: fonte = centro + z·cisalhar·girar·(d/escala), d = ponto − desloc.;
//     inclinar/girar em Y projetam num plano com o olho a (L/2)/perspectiva;
//   - pino de cantos: a projetiva padrão dos quatro cantos;
//   - polar: y da fonte = A·(externo − r)/(externo − interno), x = rep·L·(θ + 90° − ângulo)/360;
//   - vórtice: giro = −início·(L/2)/maxsuave(r, interno) graus − deslocar ângulo;
//   - ondas: amplitude A·L/2, período L/(2·frequência), a partir do centro;
//   - olho de peixe: a > 0 → r(1 + a t²)/(1 + a), a < 0 → r(1 + a t²), t = r/(L/2);
//   - lupa: dentro 1/aumento, transição de R(1 − borda) a R em s^(1 + forma).
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "Fx115Base.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;

class FxDistort : public Fx115Warp {
public:
    using Fx115Warp::Fx115Warp;

protected:
    ShaderId main_shader() const noexcept override { return ShaderId::effects_fx115_warp2_frag; }
    Status run(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, u32 wrapX, u32 wrapY, bool filter, u32 mode,
               AeUniforms& u, const char* name, LayerImage& out) const {
        Levels lv;
        AeUniforms base;
        if (Status s = prepare_warp(ctx, e, in, wrapX, wrapY, filter, base, lv); !s.ok()) return s;
        for (u32 i = 1; i < 11; ++i) base.p[i] = u.p[i];
        base.p[0].x = static_cast<f32>(mode);
        return warp_pass(ctx, in, lv, base, ShaderId::effects_fx115_warp2_frag, name, out);
    }
    static void add_amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi,
                           f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
    static void add_px(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 hi) {
        p.add_float(id, label, def, 0.0f, hi, kPx, "px");
        p.typed_range(0.0f, 32767.0f);
    }
    static void add_center(ParameterRegistry& p, const char* id, const char* label) {
        p.add_point2(id, label, Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
    }
    static void add_wrap(ParameterRegistry& p, u32 defX, u32 defY) {
        p.add_enum("wrap_x", "Borda X", kBorder, 3, defX);
        p.add_enum("wrap_y", "Borda Y", kBorder, 3, defY);
    }
};

// --- WarpTransform ---------------------------------------------------------------
class WarpTransform final : public FxDistort {
public:
    enum : u32 { kScaleX = 0, kScaleY, kShift, kZ, kRotate, kSwivel, kTilt, kPersp, kShearX, kShearY, kWrapX, kWrapY, kFilter };
    WarpTransform() : FxDistort({"aurea.distort.warp_transform_plane", "WarpTransform", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_amount(p, "scale_x", "Escala X", 1.0f, 0.1f, 4.0f);
        add_amount(p, "scale_y", "Escala Y", 1.0f, 0.1f, 4.0f);
        add_center(p, "shift", "Posição");
        add_amount(p, "z_dist", "Distância", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
        p.add_angle("rotate", "Girar", 0.0f);
        p.add_angle("swivel", "Girar em Y", 0.0f);
        p.add_angle("tilt", "Inclinar", 0.0f);
        add_amount(p, "perspective_amount", "Perspectiva", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        add_amount(p, "shear_x", "Cisalhar X", 0.0f, -2.0f, 2.0f);
        add_amount(p, "shear_y", "Cisalhar Y", 0.0f, -2.0f, 2.0f);
        add_wrap(p, 0, 0);
        p.add_bool("filter", "Filtrar", true);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kTilt] = ParamValue::scalar(20.0f);
        v[kRotate] = ParamValue::scalar(10.0f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const Vec2 L = layer_size(e, in), c{0.5f * L.x, 0.5f * L.y}, s = layer_point(e, in, kShift);
        const f32 sx = fin(e.f(kScaleX), 1.0f), sy = fin(e.f(kScaleY), 1.0f), z = fin(e.f(kZ), 1.0f);
        const f32 r = fin(e.f(kRotate), 0.0f) * kRad, hx = fin(e.f(kShearX), 0.0f), hy = fin(e.f(kShearY), 0.0f);
        // A = z·cisalhar·diag(1/escala)·girar (medido: a escala vem depois do giro); girar = [[cos, sin], [−sin, cos]].
        const f32 ix = std::abs(sx) > 1e-4f ? 1.0f / sx : 1e4f, iy = std::abs(sy) > 1e-4f ? 1.0f / sy : 1e4f;
        const f32 cr = std::cos(r), sr = std::sin(r);
        const f32 r00 = cr * ix, r01 = sr * ix, r10 = -sr * iy, r11 = cr * iy;
        AeUniforms u;
        u.p[1] = Vec4{s.x, s.y, c.x, c.y};
        u.p[4] = Vec4{z * (r00 + hx * r10), z * (r01 + hx * r11), z * (hy * r00 + r10), z * (hy * r01 + r11)};
        const f32 t = fin(e.f(kTilt), 0.0f) * kRad, w = -fin(e.f(kSwivel), 0.0f) * kRad;
        const f32 persp = std::max(fin(e.f(kPersp), 1.0f), 1e-4f);
        if (t != 0.0f || w != 0.0f) {
            // Plano girado (inclinar em X, girar em Y); o olho fica a (L/2)/perspectiva do plano.
            const f32 ct = std::cos(t), st = std::sin(t), cw = std::cos(w), sw = std::sin(w);
            u.p[2] = Vec4{cw, -st * sw, ct * sw, 0.5f * L.x / persp};
            u.p[3] = Vec4{0.0f, ct, st, 1.0f};
        }
        return run(ctx, e, in, e.e(kWrapX), e.e(kWrapY), e.b(kFilter), 0, u, "warp-transform", out);
    }
};

// --- WarpCornerPin ---------------------------------------------------------------
/// Homografia de 4 pares (a → b), resolvida por eliminação (8 incógnitas, h22 = 1).
bool homography(const Vec2 a[4], const Vec2 b[4], f64 h[9]) noexcept {
    f64 m[8][9]{};
    for (u32 i = 0; i < 4; ++i) {
        const f64 x = a[i].x, y = a[i].y, X = b[i].x, Y = b[i].y;
        f64* r0 = m[2 * i];
        f64* r1 = m[2 * i + 1];
        r0[0] = x; r0[1] = y; r0[2] = 1; r0[6] = -X * x; r0[7] = -X * y; r0[8] = X;
        r1[3] = x; r1[4] = y; r1[5] = 1; r1[6] = -Y * x; r1[7] = -Y * y; r1[8] = Y;
    }
    for (u32 c = 0; c < 8; ++c) {
        u32 p = c;
        for (u32 r = c + 1; r < 8; ++r) if (std::abs(m[r][c]) > std::abs(m[p][c])) p = r;
        if (std::abs(m[p][c]) < 1e-12) return false;
        if (p != c) for (u32 k = 0; k < 9; ++k) std::swap(m[p][k], m[c][k]);
        for (u32 r = 0; r < 8; ++r) {
            if (r == c) continue;
            const f64 f = m[r][c] / m[c][c];
            for (u32 k = c; k < 9; ++k) m[r][k] -= f * m[c][k];
        }
    }
    for (u32 i = 0; i < 8; ++i) h[i] = m[i][8] / m[i][i];
    h[8] = 1.0;
    return true;
}

class WarpCornerPin final : public FxDistort {
public:
    enum : u32 { kC1 = 0, kC2, kC3, kC4, kFilter, kBulgeX, kBulgeY, kWrapX, kWrapY };
    WarpCornerPin() : FxDistort({"aurea.distort.warp_corner_pin", "WarpCornerPin", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        // Padrão medido numa camada 256×144, guardado relativo.
        p.add_point2("corner1", "Canto 1", Vec2{0.0972f, 0.4115f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        p.add_point2("corner2", "Canto 2", Vec2{0.6945f, 0.1152f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        p.add_point2("corner3", "Canto 3", Vec2{0.2222f, 0.7943f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        p.add_point2("corner4", "Canto 4", Vec2{0.8055f, 0.8231f}, 0.0f, 1.0f, kAnim | kParamRelative);
        p.typed_range(-10.0f, 11.0f);
        p.add_bool("filter", "Filtrar", true);
        add_amount(p, "bulge_x", "Inchar X", 0.0f, -1.0f, 1.0f);
        add_amount(p, "bulge_y", "Inchar Y", 0.0f, -1.0f, 1.0f);
        add_wrap(p, 0, 0);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const Vec2 L = layer_size(e, in);
        const Vec2 dst[4] = {layer_point(e, in, kC1), layer_point(e, in, kC2), layer_point(e, in, kC3), layer_point(e, in, kC4)};
        const Vec2 src[4] = {Vec2{0, 0}, Vec2{L.x, 0}, Vec2{0, L.y}, Vec2{L.x, L.y}};
        f64 h[9];
        AeUniforms u;
        if (!homography(dst, src, h)) { out = in; return OkStatus; }
        u.p[1] = Vec4{static_cast<f32>(h[0]), static_cast<f32>(h[1]), static_cast<f32>(h[2]), 0};
        u.p[2] = Vec4{static_cast<f32>(h[3]), static_cast<f32>(h[4]), static_cast<f32>(h[5]), 0};
        u.p[3] = Vec4{static_cast<f32>(h[6]), static_cast<f32>(h[7]), static_cast<f32>(h[8]), 0};
        return run(ctx, e, in, e.e(kWrapX), e.e(kWrapY), e.b(kFilter), 1, u, "warp-corner-pin", out);
    }
};

// --- WarpPolar -------------------------------------------------------------------
class WarpPolar final : public FxDistort {
public:
    enum : u32 { kAngle = 0, kRepeats, kCenter, kStretchX, kStretchY, kInner, kOuter, kWrapX, kWrapY, kFilter };
    WarpPolar() : FxDistort({"aurea.distort.warp_polar_disk", "WarpPolar", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_angle("angle", "Ângulo", 0.0f);
        add_amount(p, "angle_repeats", "Repetições", 1.0f, 1.0f, 8.0f);
        add_center(p, "center", "Centro");
        add_amount(p, "stretch_x", "Esticar X", 1.0f, 0.1f, 4.0f);
        add_amount(p, "stretch_y", "Esticar Y", 1.0f, 0.1f, 4.0f);
        add_px(p, "inner_radius", "Raio interno", 26.88f, 500.0f);
        add_px(p, "outer_radius", "Raio externo", 806.4f, 2000.0f);
        add_wrap(p, 1, 0);
        p.add_bool("filter", "Filtrar", true);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const Vec2 c = layer_point(e, in, kCenter);
        AeUniforms u;
        u.p[1] = Vec4{c.x, c.y, fin(e.f(kInner), 26.88f), fin(e.f(kOuter), 806.4f)};
        u.p[2] = Vec4{fin(e.f(kAngle), 0.0f) * kRad, fin(e.f(kRepeats), 1.0f), fin(e.f(kStretchX), 1.0f), fin(e.f(kStretchY), 1.0f)};
        return run(ctx, e, in, e.e(kWrapX), e.e(kWrapY), e.b(kFilter), 2, u, "warp-polar", out);
    }
};

// --- WarpVortex ------------------------------------------------------------------
class WarpVortex final : public FxDistort {
public:
    enum : u32 { kStart = 0, kSpeed, kOffset, kCenter, kZ, kInner, kWrapX, kWrapY, kFilter };
    WarpVortex() : FxDistort({"aurea.distort.warp_vortex_twist", "WarpVortex", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_amount(p, "vortex_start", "Vórtice", -36.0f, -360.0f, 360.0f);
        add_amount(p, "vortex_speed", "Vórtice por segundo", 0.0f, -360.0f, 360.0f);
        p.add_angle("angle_offset", "Deslocar ângulo", 0.0f);
        add_center(p, "center", "Centro");
        add_amount(p, "z_dist", "Distância", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
        add_px(p, "inner_radius", "Raio interno", 40.32f, 500.0f);
        add_wrap(p, 2, 2);
        p.add_bool("filter", "Filtrar", true);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const Vec2 c = layer_point(e, in, kCenter);
        const f32 start = fin(e.f(kStart), -36.0f) + fin(e.f(kSpeed), 0.0f) * static_cast<f32>(seconds(e));
        AeUniforms u;
        u.p[1] = Vec4{c.x, c.y, start, std::max(fin(e.f(kInner), 40.32f), 1e-3f)};
        u.p[2] = Vec4{fin(e.f(kOffset), 0.0f) * kRad, fin(e.f(kZ), 1.0f), 0, 0};
        return run(ctx, e, in, e.e(kWrapX), e.e(kWrapY), e.b(kFilter), 3, u, "warp-vortex", out);
    }
};

// --- WarpWaves -------------------------------------------------------------------
class WarpWaves final : public FxDistort {
public:
    enum : u32 { kAmp = 0, kFreq, kAngle, kDispAngle, kPhase, kPhaseSpeed, kZ, kWrapX, kWrapY, kFilter };
    WarpWaves() : FxDistort({"aurea.distort.warp_waves_sine", "WarpWaves", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_amount(p, "amplitude", "Amplitude", 0.1f, 0.0f, 1.0f);
        add_amount(p, "frequency", "Frequência", 8.0f, 0.0f, 50.0f);
        p.add_angle("angle", "Ângulo", -45.0f);
        p.add_angle("displace_angle", "Ângulo do desvio", -90.0f);
        add_amount(p, "phase_start", "Fase (ciclos)", 0.0f, -4.0f, 4.0f);
        add_amount(p, "phase_speed", "Ciclos por segundo", 0.0f, -10.0f, 10.0f);
        add_amount(p, "z_dist", "Distância", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
        add_wrap(p, 2, 2);
        p.add_bool("filter", "Filtrar", true);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const Vec2 L = layer_size(e, in);
        const f32 a = fin(e.f(kAngle), -45.0f) * kRad, d = a + fin(e.f(kDispAngle), -90.0f) * kRad;
        // Medido: a fase conta em ciclos (90 = 90 voltas = 0).
        const f32 ph = (fin(e.f(kPhase), 0.0f) + fin(e.f(kPhaseSpeed), 0.0f) * static_cast<f32>(seconds(e))) * 6.2831853f;
        AeUniforms u;
        u.p[1] = Vec4{std::cos(a), std::sin(a), 2.0f * fin(e.f(kFreq), 8.0f) / std::max(L.x, 1.0f), ph};
        u.p[2] = Vec4{std::cos(d), std::sin(d), fin(e.f(kAmp), 0.1f) * 0.5f * L.x, fin(e.f(kZ), 1.0f)};
        return run(ctx, e, in, e.e(kWrapX), e.e(kWrapY), e.b(kFilter), 4, u, "warp-waves", out);
    }
};

// --- WarpFishEye -----------------------------------------------------------------
class WarpFishEye final : public FxDistort {
public:
    enum : u32 { kAmount = 0, kCenter, kZ, kRotate, kShiftX, kShiftY, kWrapX, kWrapY, kFilter };
    WarpFishEye() : FxDistort({"aurea.distort.warp_fisheye_lens", "WarpFishEye", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_amount(p, "amount", "Intensidade", 1.0f, -1.0f, 4.0f);
        add_center(p, "center", "Centro");
        add_amount(p, "z_dist", "Distância", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
        p.add_angle("rotate", "Girar", 0.0f);
        add_amount(p, "shift_orig_x", "Deslocar origem X", 0.0f, -200.0f, 200.0f);
        add_amount(p, "shift_orig_y", "Deslocar origem Y", 0.0f, -200.0f, 200.0f);
        add_wrap(p, 2, 2);
        p.add_bool("filter", "Filtrar", true);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const Vec2 c = layer_point(e, in, kCenter);
        AeUniforms u;
        u.p[1] = Vec4{c.x, c.y, fin(e.f(kAmount), 1.0f), fin(e.f(kZ), 1.0f)};
        u.p[2] = Vec4{-fin(e.f(kRotate), 0.0f) * kRad, -fin(e.f(kShiftX), 0.0f), -fin(e.f(kShiftY), 0.0f), 0};
        return run(ctx, e, in, e.e(kWrapX), e.e(kWrapY), e.b(kFilter), 5, u, "warp-fisheye", out);
    }
};

// --- WarpMagnify -----------------------------------------------------------------
class WarpMagnify final : public FxDistort {
public:
    enum : u32 { kAmount = 0, kRelX, kRelY, kCenter, kRadius, kEdge, kRelH, kRelW, kRotate, kShape, kWrapX, kWrapY, kFilter };
    WarpMagnify() : FxDistort({"aurea.distort.warp_magnify_glass", "WarpMagnify", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_amount(p, "magnify_amount", "Aumento", 2.0f, 0.1f, 8.0f, 0.001f, 32767.0f);
        add_amount(p, "magnify_rel_x", "Aumento relativo X", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
        add_amount(p, "magnify_rel_y", "Aumento relativo Y", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
        add_center(p, "lens_center", "Centro da lente");
        add_px(p, "lens_radius", "Raio da lente", 384.0f, 1000.0f);
        add_amount(p, "lens_edge_width", "Largura da borda", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        add_amount(p, "lens_rel_height", "Altura relativa", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
        add_amount(p, "lens_rel_width", "Largura relativa", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
        p.add_angle("lens_rotate", "Girar lente", 0.0f);
        add_amount(p, "lens_edge_shape", "Forma da borda", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        add_wrap(p, 2, 2);
        p.add_bool("filter", "Filtrar", true);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const Vec2 c = layer_point(e, in, kCenter);
        const f32 a = fin(e.f(kAmount), 2.0f);
        AeUniforms u;
        u.p[1] = Vec4{c.x, c.y, fin(e.f(kRadius), 384.0f), fin(e.f(kEdge), 0.5f)};
        u.p[2] = Vec4{a * fin(e.f(kRelX), 1.0f), a * fin(e.f(kRelY), 1.0f), fin(e.f(kRotate), 0.0f) * kRad, fin(e.f(kShape), 1.0f)};
        u.p[3] = Vec4{fin(e.f(kRelW), 1.0f), fin(e.f(kRelH), 1.0f), 0, 0};
        return run(ctx, e, in, e.e(kWrapX), e.e(kWrapY), e.b(kFilter), 6, u, "warp-magnify", out);
    }
};

// --- WarpPerspective -------------------------------------------------------------
// Medido: câmera olhando um plano infinito com a imagem; foco = (L/2)·tele, distância =
// (L/2)·z, rotação giro(roll)·latitude(−)·girar(swing) (0,37 px nas três medições).
class WarpPerspective final : public FxDistort {
public:
    enum : u32 { kLatitude = 0, kSwing, kRoll, kZ, kTele, kShiftX, kShiftY, kWrapX, kWrapY, kAbove, kFilter };
    WarpPerspective() : FxDistort({"aurea.distort.warp_perspective_plane", "WarpPerspective", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_angle("latitude", "Latitude", 35.0f);
        p.add_angle("swing", "Girar", 0.0f);
        p.add_angle("roll", "Rolar", 0.0f);
        add_amount(p, "z_dist", "Distância", 3.0f, 0.1f, 10.0f, 0.001f, 32767.0f);
        add_amount(p, "tele_lens_width", "Teleobjetiva", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
        add_amount(p, "shift_orig_x", "Deslocar origem X", 0.0f, -500.0f, 500.0f);
        add_amount(p, "shift_orig_y", "Deslocar origem Y", 0.0f, -500.0f, 500.0f);
        add_wrap(p, 1, 1);
        p.add_bool("wrap_above_horizon", "Repetir acima do horizonte", false);
        p.add_bool("filter", "Filtrar", true);
    }
    static void mul(const f64 a[9], const f64 b[9], f64 o[9]) noexcept {
        for (u32 i = 0; i < 3; ++i)
            for (u32 j = 0; j < 3; ++j) o[3 * i + j] = a[3 * i] * b[j] + a[3 * i + 1] * b[3 + j] + a[3 * i + 2] * b[6 + j];
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const Vec2 L = layer_size(e, in);
        const f64 lat = -fin(e.f(kLatitude), 35.0f) * kRad, sw = fin(e.f(kSwing), 0.0f) * kRad, ro = fin(e.f(kRoll), 0.0f) * kRad;
        const f64 rz1[9] = {std::cos(ro), -std::sin(ro), 0, std::sin(ro), std::cos(ro), 0, 0, 0, 1};
        const f64 rx[9] = {1, 0, 0, 0, std::cos(lat), -std::sin(lat), 0, std::sin(lat), std::cos(lat)};
        const f64 rz2[9] = {std::cos(sw), -std::sin(sw), 0, std::sin(sw), std::cos(sw), 0, 0, 0, 1};
        f64 t[9], r[9];
        mul(rz1, rx, t);
        mul(t, rz2, r);
        // mundo = Rᵀ·d; C = Rᵀ·(0, 0, −dist).
        const f64 dist = 0.5 * L.x * std::max(fin(e.f(kZ), 3.0f), 0.001f), focal = 0.5 * L.x * std::max(fin(e.f(kTele), 1.0f), 0.001f);
        AeUniforms u;
        u.p[1] = Vec4{static_cast<f32>(r[0]), static_cast<f32>(r[3]), static_cast<f32>(r[6]), 0};
        u.p[2] = Vec4{static_cast<f32>(r[1]), static_cast<f32>(r[4]), static_cast<f32>(r[7]), 0};
        u.p[3] = Vec4{static_cast<f32>(r[2]), static_cast<f32>(r[5]), static_cast<f32>(r[8]), 0};
        u.p[4] = Vec4{static_cast<f32>(-dist * r[6]), static_cast<f32>(-dist * r[7]), static_cast<f32>(-dist * r[8]), static_cast<f32>(focal)};
        u.p[5] = Vec4{fin(e.f(kShiftX), 0.0f), fin(e.f(kShiftY), 0.0f), flag(e.b(kAbove)), 0};
        return run(ctx, e, in, e.e(kWrapX), e.e(kWrapY), e.b(kFilter), 7, u, "warp-perspective", out);
    }
};

// --- WarpRepeat ------------------------------------------------------------------
// Medido: média de cópias com z, giro e deslocamento interpolados (zoom médio exato);
// o giro do AE espalha um pouco mais que o linear (aberto).
class WarpRepeat final : public FxDistort {
public:
    enum : u32 { kSteps = 0, kCenter, kFromZ, kFromRotate, kFromX, kFromY, kToZ, kToRotate, kToX, kToY, kAmount, kBias, kWrapX, kWrapY, kFilter };
    WarpRepeat() : FxDistort({"aurea.distort.warp_repeat_average", "WarpRepeat", "Distorcer", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_amount(p, "steps", "Passos", 3.0f, 1.0f, 32.0f, 1.0f, 64.0f);
        add_center(p, "center", "Centro");
        add_amount(p, "from_z_dist", "Distância inicial", 1.5f, 0.1f, 4.0f, 0.001f, 32767.0f);
        p.add_angle("from_rotate", "Giro inicial", 0.0f);
        add_amount(p, "from_shift_x", "Deslocamento inicial X", 0.0f, -200.0f, 200.0f);
        add_amount(p, "from_shift_y", "Deslocamento inicial Y", 0.0f, -200.0f, 200.0f);
        add_amount(p, "to_z_dist", "Distância final", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
        p.add_angle("to_rotate", "Giro final", 0.0f);
        add_amount(p, "to_shift_x", "Deslocamento final X", 0.0f, -200.0f, 200.0f);
        add_amount(p, "to_shift_y", "Deslocamento final Y", 0.0f, -200.0f, 200.0f);
        add_amount(p, "warp_amount", "Quanto deformar", 1.0f, 0.0f, 2.0f);
        add_amount(p, "exposure_bias", "Viés da exposição", 0.5f, 0.0f, 1.0f, 0.0f, 1.0f);
        add_wrap(p, 0, 0);
        p.add_bool("filter", "Filtrar", false);
    }
    bool needs_full_input() const noexcept override { return true; }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const Vec2 c = layer_point(e, in, kCenter);
        AeUniforms u;
        u.p[1] = Vec4{c.x, c.y, fin(e.f(kFromZ), 1.5f), fin(e.f(kToZ), 1.0f)};
        u.p[2] = Vec4{fin(e.f(kFromRotate), 0.0f) * kRad, fin(e.f(kToRotate), 0.0f) * kRad, fin(e.f(kFromX), 0.0f), fin(e.f(kFromY), 0.0f)};
        u.p[3] = Vec4{fin(e.f(kToX), 0.0f), fin(e.f(kToY), 0.0f), std::clamp(fin(e.f(kBias), 0.5f), 0.0f, 1.0f),
                      std::clamp(std::floor(fin(e.f(kSteps), 3.0f) + 0.5f), 1.0f, 64.0f)};
        u.p[4] = Vec4{fin(e.f(kAmount), 1.0f), 0, 0, 0};
        return run(ctx, e, in, e.e(kWrapX), e.e(kWrapY), false, 8, u, "warp-repeat", out);
    }
};

// --- KaleidoPolar (Estilizar) ----------------------------------------------------
class KaleidoPolar final : public FxDistort {
public:
    enum : u32 { kCenter = 0, kZ, kRotate, kStretchX, kStretchY, kShiftY, kRepeats, kAmount, kFilter };
    KaleidoPolar() : FxDistort({"aurea.stylize.kaleido_polar_mirror", "KaleidoPolar", "Estilizar", EffectClass::Domain}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_center(p, "center", "Centro");
        add_amount(p, "z_dist", "Distância", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
        p.add_angle("rotate", "Girar", 0.0f);
        add_amount(p, "stretch_x", "Esticar X", 1.0f, 0.1f, 4.0f);
        add_amount(p, "stretch_y", "Esticar Y", 1.0f, 0.1f, 4.0f);
        add_amount(p, "inside_shift_y", "Deslocar Y dentro", 0.0f, -200.0f, 200.0f);
        add_amount(p, "angle_repeats", "Repetições", 6.0f, 1.0f, 24.0f);
        add_amount(p, "kaleido_amount", "Espelhar", 1.0f, 0.0f, 1.0f);
        p.add_bool("filter", "Filtrar", true);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const Vec2 c = layer_point(e, in, kCenter);
        AeUniforms u;
        u.p[1] = Vec4{c.x, c.y, fin(e.f(kZ), 1.0f), fin(e.f(kRotate), 0.0f) * kRad};
        u.p[2] = Vec4{fin(e.f(kStretchX), 1.0f), fin(e.f(kStretchY), 1.0f), fin(e.f(kShiftY), 0.0f), fin(e.f(kRepeats), 6.0f)};
        u.p[3] = Vec4{fin(e.f(kAmount), 1.0f), 0, 0, 0};
        return run(ctx, e, in, 2, 2, e.b(kFilter), 9, u, "kaleido-polar", out);
    }
};

} // namespace

void register_fx_distort(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<WarpTransform>());
    (void)registry.add(std::make_unique<WarpCornerPin>());
    (void)registry.add(std::make_unique<WarpPolar>());
    (void)registry.add(std::make_unique<WarpVortex>());
    (void)registry.add(std::make_unique<WarpWaves>());
    (void)registry.add(std::make_unique<WarpFishEye>());
    (void)registry.add(std::make_unique<WarpMagnify>());
    (void)registry.add(std::make_unique<WarpPerspective>());
    (void)registry.add(std::make_unique<WarpRepeat>());
    (void)registry.add(std::make_unique<KaleidoPolar>());
}

} // namespace aurea::builtin
