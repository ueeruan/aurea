// =============================================================================
//  Lotes "Renderizar 4–6": texturas procedurais (Cells, Spots, Ridges, Folded, Flux,
//  Loops, Plasma, Micro, NoiseEmboss, Weave, Tiles, ChromaSpiral, NoisePaint, Neurons)
//  geradores (Caustics, LaserBeam), filtros de Estilizar 5 e Distorcer 2 no shader de
//  estilizar (modo 31).
//
//  A tabela de parâmetros vem de build/agents/tex_spec.py (FxTextureSpec.inl): os
//  valores vão em ordem para p[1..11] e c[0..1] (cor = 3 números, ponto = 2 em px, ângulo em
//  radianos) e o shader lê pelo índice; c[2] leva o jeito de juntar com a entrada.
//  Ruído e formas são próprios do Aurea, calibrados pelo que o After Effects mostra
//  (LOTE_RENDER4.md). A ordem dos parâmetros é um contrato (projetos e importação).
// =============================================================================
#include "FxBlurBase.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;
using namespace fxblur;

struct TexPar { const char* id; const char* label; char type; const char* en; f32 def[3]; f32 lo, hi; };
struct TexSpec { const char* key; const char* name; const char* category; u32 kind; const TexPar* pars; u32 count; };
#include "FxTextureSpec.inl"

const char* const kTexCombine[] = {"Só a textura", "Multiplicar", "Somar", "Tela", "Diferença", "Sobrepor"};
const char* const kTexOut[] = {"Tudo opaco", "Copiar da entrada"};
const char* const kTexLoops[] = {"Somar", "Tela", "Diferença", "Compor"};
const char* const kTexLaser[] = {"Tela", "Somar", "Só o raio"};
const char* const kTexSpot[] = {"Só as luzes", "Multiplicar", "Somar", "Tela", "Sobrepor"};
const char* const kTexTileShape[] = {"Quadrado", "Hexágono"};
const char* const kTexBackStyle[] = {"Origem", "Cor sólida"};
const char* const kTexPaintStyle[] = {"Van Gogh", "Pelos", "Pontilhar"};
const char* const kTexFlash[] = {"Tela", "Somar", "Só os flashes"};
const char* const kTexPMode[] = {"Automático", "Manual"};
const char* const kTexPFade[] = {"No início", "No fim"};
const char* const kTexRaysShow[] = {"Resultado", "Bordas", "Raios"};
const char* const kTexStreaks[] = {"Somar", "Tela"};

class Texture final : public FxBlur {
public:
    explicit Texture(const TexSpec& s) : FxBlur({s.key, s.name, s.category, EffectClass::Neighborhood}), s_(s) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_fx115_stylize_frag, work));
    }
    void declare_parameters(ParameterRegistry& p) const override {
        for (u32 i = 0; i < s_.count; ++i) {
            const TexPar& t = s_.pars[i];
            switch (t.type) {
            case 'f': p.add_float(t.id, t.label, t.def[0], t.lo, t.hi, kAnim); p.typed_range(-32767.0f, 32767.0f); break;
            case 'a': p.add_angle(t.id, t.label, t.def[0]); break;
            case 'b': p.add_bool(t.id, t.label, t.def[0] > 0.5f); break;
            case 'p': p.add_point2(t.id, t.label, Vec2{t.def[0], t.def[1]}, 0.0f, 1.0f, kAnim | kParamRelative); break;
            case 'c': p.add_color(t.id, t.label, Vec4{t.def[0], t.def[1], t.def[2], 1}); break;
            default: {
                const std::string_view en = t.en;
                const u32 d = static_cast<u32>(t.def[0]);
                if (en == "combine") p.add_enum(t.id, t.label, kTexCombine, 6, d);
                else if (en == "opacity") p.add_enum(t.id, t.label, kOpacityItems, 3, d);
                else if (en == "out") p.add_enum(t.id, t.label, kTexOut, 2, d);
                else if (en == "laser") p.add_enum(t.id, t.label, kTexLaser, 3, d);
                else if (en == "spot") p.add_enum(t.id, t.label, kTexSpot, 5, d);
                else if (en == "tileshape") p.add_enum(t.id, t.label, kTexTileShape, 2, d);
                else if (en == "backstyle") p.add_enum(t.id, t.label, kTexBackStyle, 2, d);
                else if (en == "paintstyle") p.add_enum(t.id, t.label, kTexPaintStyle, 3, d);
                else if (en == "flash") p.add_enum(t.id, t.label, kTexFlash, 3, d);
                else if (en == "pmode") p.add_enum(t.id, t.label, kTexPMode, 2, d);
                else if (en == "pfade") p.add_enum(t.id, t.label, kTexPFade, 2, d);
                else if (en == "raysshow") p.add_enum(t.id, t.label, kTexRaysShow, 3, d);
                else if (en == "streaks") p.add_enum(t.id, t.label, kTexStreaks, 2, d);
                else p.add_enum(t.id, t.label, kTexLoops, 4, d);
            }
            }
        }
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        f32 blur = 0.0f, sx = 0.0f, sy = 0.0f;
        for (u32 i = 0; i < s_.count; ++i) {
            const std::string_view id = s_.pars[i].id;
            if (id == "shadow_blur") blur = std::max(fin(e.f(i), 0.0f), 0.0f);
            else if (id == "shift_x" && blur >= 0.0f) sx = std::fabs(fin(e.f(i), 0.0f));
            else if (id == "shift_y") sy = std::fabs(fin(e.f(i), 0.0f));
        }
        return s_.kind == 29 ? std::clamp(blur + std::max(sx, sy) + 2.0f, 0.0f, 2000.0f) : 0.0f;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, in);
        f32 v[60]{};
        u32 k = 0, inOp = 1, combine = 0;
        f32 bg = 1.0f;
        bool copy = true;
        i32 blurLens = -1;
        for (u32 i = 0; i < s_.count && k < 52; ++i) {
            const TexPar& t = s_.pars[i];
            const std::string_view id = t.id;
            switch (t.type) {
            case 'f': v[k++] = fin(e.f(i), t.def[0]); break;
            case 'a': v[k++] = fin(e.f(i), t.def[0]) * kRad; break;
            case 'b': v[k++] = e.b(i) ? 1.0f : 0.0f; break;
            case 'p': { const Vec2 q = layer_point(e, in, i); v[k++] = q.x; v[k++] = q.y; break; }
            case 'c': { const Vec4 c = encoded(e.color(i)); v[k++] = c.x; v[k++] = c.y; v[k++] = c.z; break; }
            default: v[k++] = static_cast<f32>(e.e(i));
            }
            if (id == "combine") {
                // Listas próprias do AE: laser (Tela, Somar, Só o raio) e refletor (… Sobrepor no 4º) → a lista comum do shader.
                const std::string_view en = t.en;
                const u32 v = e.e(i);
                combine = (en == "laser" || en == "flash") ? (v == 0 ? 3u : v == 1 ? 2u : 0u) : en == "spot" ? (v >= 4 ? 5u : v) : std::min(v, 5u);
            }
            else if (id == "input_opacity") inOp = std::min(e.e(i), 2u);
            else if (id == "output_opacity") copy = e.e(i) == 1u;
            else if (id == "bg_brightness") bg = fin(e.f(i), 1.0f);
            else if (id == "blur_lens" || id == "shadow_blur" || id == "cartoon_smooth") blurLens = static_cast<i32>(i);
        }
        u.p[0] = Vec4{31.0f, static_cast<f32>(s_.kind), static_cast<f32>(seconds(e)), static_cast<f32>(inOp)};
        for (u32 j = 0; j < 11; ++j) u.p[1 + j] = Vec4{v[4 * j], v[4 * j + 1], v[4 * j + 2], v[4 * j + 3]};
        u.c[0] = Vec4{v[44], v[45], v[46], v[47]};
        u.c[1] = Vec4{v[48], v[49], v[50], v[51]};
        u.c[2] = Vec4{static_cast<f32>(combine), copy ? 1.0f : 0.0f, bg, 0.0f};
        if (blurLens >= 0) { // Distorcer 2 / DropShadow: a entrada desfocada (3 caixas), lida em u_tex1
            const f32 r = std::max(fin(e.f(static_cast<u32>(blurLens)), 96.0f), 0.0f);
            LayerImage bl = in;
            if (r > 0.01f) {
                if (Status s = box_blur(ctx, in, r * in.texel_scale_x(), r * in.texel_scale_y(), 3, bl); !s.ok()) return s;
            }
            u.c[1] = EffectBuildContext::uv_map(in.region, bl.region);
            const PassTexture tex[1] = {PassTexture{bl.texture, {}, CommonSampler::LinearClamp}};
            return ae_pass(ctx, in, u, ShaderId::effects_fx115_stylize_frag, "texture-lente", CommonSampler::LinearClamp, out, tex, 1);
        }
        return ae_pass(ctx, in, u, ShaderId::effects_fx115_stylize_frag, "texture", CommonSampler::LinearClamp, out);
    }

private:
    const TexSpec& s_;
};

} // namespace

void register_fx_texture(EffectRegistry& r) {
    for (const TexSpec& s : tex_spec::kSpecs) (void)r.add(std::make_unique<Texture>(s));
}

} // namespace aurea::builtin
