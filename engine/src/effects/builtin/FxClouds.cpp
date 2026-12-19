// =============================================================================
//  Lote "Renderizar 3": Clouds, CloudsColorSmooth, CloudsMultColor, CloudsPsyko,
//  CloudsVortex e CloudsPerspective, no shader de estilizar (modo 30).
//
//  Ruído de gradiente próprio do Aurea, calibrado pelo que o After Effects mostra
//  nos padrões (LOTE_RENDER3.md): flocos com meia-correlação de ~0,4 célula, célula
//  = largura ÷ (1,9 × frequência), desvio 0,121·√(Σ 0,25^o) (oitavas somadas sem normalizar) em volta
//  de ~0,5; cores entre Cor 0 e Cor 1 como nas texturas do pacote.
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "FxBlurBase.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;
using namespace fxblur;

const char* const kCloudCombine[] = {"Só as nuvens", "Multiplicar", "Somar", "Tela", "Diferença", "Sobrepor"};
const char* const kCloudOut[] = {"Tudo opaco", "Copiar da entrada"};

// Um shader por efeito (effects/stylize), na ordem de Clouds::V.
constexpr ShaderId kCloudShaders[] = {ShaderId::effects_stylize_clouds_frag,
                                      ShaderId::effects_stylize_clouds_color_smooth_frag,
                                      ShaderId::effects_stylize_clouds_mult_color_frag,
                                      ShaderId::effects_stylize_clouds_psyko_frag,
                                      ShaderId::effects_stylize_clouds_vortex_frag,
                                      ShaderId::effects_stylize_clouds_perspective_frag};

class Clouds final : public FxBlur {
public:
    enum class V : u32 { Plain = 0, ColorSmooth, MultColor, Psyko, Vortex, Perspective };
    Clouds(V v, const char* key, const char* name) : FxBlur({key, name, "Gerar", EffectClass::Neighborhood}), v_(v) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(kCloudShaders[static_cast<u32>(v_)], work));
    }
    static void amount(ParameterRegistry& p, const char* id, const char* label, f32 def, f32 lo, f32 hi, f32 tlo = -32767.0f, f32 thi = 32767.0f) {
        p.add_float(id, label, def, lo, hi, kAnim);
        p.typed_range(tlo, thi);
    }
    void declare_parameters(ParameterRegistry& p) const override {
        const bool cs = v_ == V::ColorSmooth, vx = v_ == V::Vortex, pe = v_ == V::Perspective;
        amount(p, "frequency", "Frequência", cs ? 8.0f : 2.0f, 0.1f, 40.0f, 0.0f, 32767.0f);
        amount(p, "frequency_rel_x", "Frequência X relativa", cs ? 0.2f : vx ? 1.0f : 0.4f, 0.05f, 4.0f, 0.0f, 32767.0f);
        amount(p, "octaves", "Oitavas", cs ? 1.0f : (vx || pe) ? 6.0f : 8.0f, 1.0f, 10.0f, 1.0f, 32767.0f);
        amount(p, "seed", "Semente", cs ? 0.6f : 0.234f, 0.0f, 1.0f, 0.0f, 32767.0f);
        if (vx) {
            p.add_point2("center", "Centro", Vec2{0.5f, 0.5f}, 0.0f, 1.0f, kAnim | kParamRelative);
            amount(p, "z_dist", "Distância", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
            p.add_angle("latitude", "Latitude", 30.0f);
            amount(p, "vortex_start", "Giro inicial", 72.0f, -720.0f, 720.0f);
            amount(p, "vortex_speed", "Velocidade do giro", 30.0f, -360.0f, 360.0f);
            p.add_angle("angle_offset", "Deslocar o ângulo", 0.0f);
            amount(p, "inner_radius", "Raio interno", 0.04f, 0.0f, 1.0f, 0.0f, 32767.0f);
        }
        if (pe) {
            amount(p, "z_dist", "Distância", 1.0f, 0.1f, 4.0f, 0.001f, 32767.0f);
            p.add_angle("latitude", "Latitude", -35.0f);
        }
        if (v_ == V::MultColor) {
            amount(p, "color_amount", "Quantidade de cor", 0.5f, 0.0f, 1.0f, 0.0f, 32767.0f);
            amount(p, "color_freq", "Frequência da cor", 1.0f, 0.1f, 20.0f, 0.0f, 32767.0f);
            amount(p, "color_freq_relx", "Frequência X da cor", 0.4f, 0.05f, 4.0f, 0.0f, 32767.0f);
            amount(p, "color_seed", "Semente da cor", 0.345f, 0.0f, 1.0f, 0.0f, 32767.0f);
        }
        if (v_ == V::Psyko) {
            amount(p, "color_freq", "Frequência da cor", 4.0f, 0.1f, 20.0f, 0.0f, 32767.0f);
            amount(p, "freq_red", "Frequência do vermelho", 1.0f, 0.1f, 4.0f, 0.0f, 32767.0f);
            amount(p, "freq_green", "Frequência do verde", 1.1f, 0.1f, 4.0f, 0.0f, 32767.0f);
            amount(p, "freq_blue", "Frequência do azul", 1.2f, 0.1f, 4.0f, 0.0f, 32767.0f);
            amount(p, "phase_start", "Fase inicial", -0.5f, -2.0f, 2.0f);
            amount(p, "phase_speed", "Velocidade da fase", 0.3f, -4.0f, 4.0f);
        }
        amount(p, "shift_start_x", "Início do deslocamento X", 0.0f, -2000.0f, 2000.0f);
        amount(p, "shift_start_y", "Início do deslocamento Y", 0.0f, -2000.0f, 2000.0f);
        amount(p, "shift_speed_x", "Velocidade X", 0.5f, -10.0f, 10.0f);
        amount(p, "shift_speed_y", "Velocidade Y", 0.0f, -10.0f, 10.0f);
        if (cs || v_ == V::Psyko) {
            amount(p, "brightness", "Brilho", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
            p.add_color("scale_colors", "Escala das cores", Vec4{1, 1, 1, 1});
            amount(p, "saturation", "Saturação", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
            amount(p, "offset", "Deslocar", 0.0f, -1.0f, 1.0f);
        } else if (v_ == V::MultColor) {
            amount(p, "brightness", "Brilho", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
            p.add_color("color", "Cor", Vec4{1, 1, 1, 1});
            p.add_color("color_noise_color", "Cor do ruído de cor", Vec4{1, 1, 1, 1});
            amount(p, "offset", "Deslocar", 0.0f, -1.0f, 1.0f);
        } else {
            amount(p, "brightness1", "Brilho da cor 1", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
            p.add_color("color1", "Cor 1", Vec4{1, 1, 1, 1});
            p.add_color("color0", "Cor 0", Vec4{0, 0, 0, 1});
            amount(p, "offset0", "Deslocar a cor 0", 0.0f, -1.0f, 1.0f);
        }
        amount(p, "bg_brightness", "Brilho do fundo", 1.0f, 0.0f, 4.0f, 0.0f, 32767.0f);
        p.add_enum("combine", "Juntar", kCloudCombine, 6, 0);
        p.add_enum("input_opacity", "Opacidade da entrada", kOpacityItems, 3, 1);
        p.add_enum("output_opacity", "Opacidade da saída", kCloudOut, 2, 1);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        const Vec2 L = layer_size(e, in);
        const f64 t = seconds(e);
        u32 i = 4;
        const f32 freq = std::max(fin(e.f(0), 2.0f), 0.01f), oct = std::clamp(fin(e.f(2), 8.0f), 1.0f, 10.0f);
        Vec2 C{0.5f * L.x, 0.5f * L.y};
        Vec4 extra{};
        if (v_ == V::Vortex) {
            C = layer_point(e, in, i);
            extra = Vec4{(fin(e.f(i + 3), 72.0f) + static_cast<f32>(fin(e.f(i + 4), 30.0f) * t)) * kRad, fin(e.f(i + 2), 30.0f) * kRad,
                         std::max(fin(e.f(i + 6), 0.04f), 0.0f), fin(e.f(i + 5), 0.0f) * kRad};
            i += 7;
        } else if (v_ == V::Perspective) {
            extra = Vec4{std::max(fin(e.f(i), 1.0f), 0.01f), fin(e.f(i + 1), -35.0f) * kRad, 0, 0};
            i += 2;
        }
        Vec4 mc{}, psy{};
        if (v_ == V::MultColor) { mc = Vec4{L.x / (1.9f * std::max(fin(e.f(i + 1), 1.0f), 0.01f)), std::max(fin(e.f(i + 2), 0.4f), 0.01f), fin(e.f(i), 0.5f), fin(e.f(i + 3), 0.345f)}; i += 4; }
        if (v_ == V::Psyko) {
            psy = Vec4{fin(e.f(i + 1), 1.0f), fin(e.f(i + 2), 1.1f), fin(e.f(i + 3), 1.2f), fin(e.f(i), 4.0f)};
            extra.x = fin(e.f(i + 4), -0.5f) + static_cast<f32>(fin(e.f(i + 5), 0.3f) * t);
            i += 6;
        }
        // Deslocamento em células por segundo (o AE dá 0,5 por segundo por padrão).
        const f32 cell = L.x / (1.9f * freq);
        const Vec2 sh{(fin(e.f(i), 0.0f) + static_cast<f32>(fin(e.f(i + 2), 0.5f) * t)) * cell, (fin(e.f(i + 1), 0.0f) + static_cast<f32>(fin(e.f(i + 3), 0.0f) * t)) * cell};
        i += 4;
        Vec4 c1{1, 1, 1, 1}, c0{0, 0, 0, 0}, ncol{1, 1, 1, 1};
        f32 bright = 1.0f, sat = 1.0f, off = 0.0f;
        if (v_ == V::ColorSmooth || v_ == V::Psyko) {
            bright = fin(e.f(i), 1.0f); c1 = encoded(e.color(i + 1)); sat = fin(e.f(i + 2), 1.0f); off = fin(e.f(i + 3), 0.0f); i += 4;
        } else if (v_ == V::MultColor) {
            bright = fin(e.f(i), 1.0f); c1 = encoded(e.color(i + 1)); ncol = encoded(e.color(i + 2)); off = fin(e.f(i + 3), 0.0f); i += 4;
            c0 = Vec4{off, off, off, 0};
        } else {
            bright = fin(e.f(i), 1.0f); c1 = encoded(e.color(i + 1)); c0 = encoded(e.color(i + 2)); off = fin(e.f(i + 3), 0.0f); i += 4;
            c0 = Vec4{c0.x + off, c0.y + off, c0.z + off, 0};
        }
        const f32 bg = fin(e.f(i), 1.0f);
        const u32 combine = std::min(e.e(i + 1), 5u), inOp = std::min(e.e(i + 2), 2u);
        const bool copy = e.e(i + 3) == 1u;
        // Contraste medido: desvio 0,121 com uma oitava, 0,145 com oito.
        const f32 amp = 0.898f; // ganho do ruído: desvio 0,121 com uma oitava
        u.p[0] = Vec4{30.0f, static_cast<f32>(v_), 0.0f, static_cast<f32>(inOp)};
        u.p[1] = Vec4{cell, 1.0f / std::max(fin(e.f(1), 0.4f), 0.01f), oct, fin(e.f(3), 0.234f)};
        u.p[2] = Vec4{sh.x, sh.y, C.x, C.y};
        u.p[3] = Vec4{static_cast<f32>(combine), copy ? 1.0f : 0.0f, 0, amp};
        u.p[4] = Vec4{c1.x, c1.y, c1.z, bright};
        if (v_ == V::ColorSmooth) u.p[5] = Vec4{sat, 0, 0, off};
        else if (v_ == V::Psyko) u.p[5] = psy;
        else u.p[5] = Vec4{c0.x, c0.y, c0.z, 0};
        u.p[6] = extra;
        u.p[7] = v_ == V::Psyko ? Vec4{off, sat, 0, 0} : mc;
        u.p[8] = Vec4{ncol.x, ncol.y, ncol.z, bg};
        return ae_pass(ctx, in, u, kCloudShaders[static_cast<u32>(v_)], "clouds", CommonSampler::LinearClamp, out);
    }

private:
    V v_;
};

} // namespace

void register_fx_clouds(EffectRegistry& r) {
    (void)r.add(std::make_unique<Clouds>(Clouds::V::Plain, "aurea.generate.clouds_noise", "Clouds"));
    (void)r.add(std::make_unique<Clouds>(Clouds::V::ColorSmooth, "aurea.generate.clouds_color_smooth", "CloudsColorSmooth"));
    (void)r.add(std::make_unique<Clouds>(Clouds::V::MultColor, "aurea.generate.clouds_mult_color", "CloudsMultColor"));
    (void)r.add(std::make_unique<Clouds>(Clouds::V::Psyko, "aurea.generate.clouds_psyko", "CloudsPsyko"));
    (void)r.add(std::make_unique<Clouds>(Clouds::V::Vortex, "aurea.generate.clouds_vortex", "CloudsVortex"));
    (void)r.add(std::make_unique<Clouds>(Clouds::V::Perspective, "aurea.generate.clouds_perspective", "CloudsPerspective"));
}

} // namespace aurea::builtin
