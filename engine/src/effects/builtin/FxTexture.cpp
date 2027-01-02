// =============================================================================
//  Lotes "Renderizar 4–6": texturas procedurais (Cells, Spots, Ridges, Folded, Flux,
//  Loops, Plasma, Micro, NoiseEmboss, Weave, Tiles, ChromaSpiral, NoisePaint, Neurons)
//  geradores (Caustics, LaserBeam), filtros de Estilizar 5 e Distorcer 2 nos shaders de
//  effects/stylize (fx115_stylize.glsl, modo 31).
//
//  A tabela de parâmetros vem de build/agents/tex_spec.py (FxTextureSpec.inl): os
//  valores vão em ordem para p[1..11] e c[0..1] (cor = 3 números, ponto = 2 em px, ângulo em
//  radianos) e o shader lê pelo índice; c[2] leva o jeito de juntar com a entrada.
//  Ruído e formas são próprios do Aurea, calibrados pelo que o After Effects mostra
//  (LOTE_RENDER4.md). A ordem dos parâmetros é um contrato (projetos e importação).
// =============================================================================
#include "FxBlurBase.hpp"

#include <cstring>

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;
using namespace fxblur;

struct TexPar { const char* id; const char* label; char type; const char* en; f32 def[3]; f32 lo, hi; };
// packed = quantas linhas vão para o shader (as dissoluções acrescentam controles só do C++); scale = parâmetro que a
// dissolução multiplica pelo envelope (0 vezes, 1 mistura = 1 − envelope, 2 modo manual com a quantidade = envelope).
struct TexSpec { const char* key; const char* name; const char* category; u32 kind; const TexPar* pars; u32 count; u32 packed; const char* scale; u32 scaleMode; };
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
const char* const kTexTransDir[] = {"Sair para o fundo", "Entrar do fundo"};
const char* const kTexIris[] = {"Círculo", "3 lados", "4 lados", "5 lados", "6 lados", "7 lados"};
const char* const kTexCity[] = {"Anchorage", "Astana", "Pequim", "Boston", "Cairo", "Caracas", "Chicago", "Hong Kong", "Istambul", "Joanesburgo", "Lagos", "Lima", "Londres", "Los Angeles", "Madri", "Cidade do México", "Moscou", "Mumbai", "Nairóbi", "Nova York", "Nuuk", "Perth", "Punta Arenas", "Rio de Janeiro", "Sibéria Central", "Estocolmo", "Sydney", "Tóquio", "Vancouver", "Yellowknife", "Varsóvia"};
const char* const kTexLeak[] = {"Tela", "Somar", "Só a luz"};
const char* const kTexAurora[] = {"Tela", "Somar", "Só a aurora"};
const char* const kTexAuroraMode[] = {"Aurora", "Seguir o caminho"};
const char* const kTexBokehShape[] = {"Círculo", "3 lados", "4 lados", "5 lados", "6 lados", "7 lados"};
const char* const kTexOcio[] = {"sRGB", "sRGB linear", "Rec.709", "Rec.2020 linear", "Display P3", "ACEScg", "ACES2065-1", "ACEScct", "Cineon"};

// Um shader por tipo (effects/stylize/*.frag com STY_MODE 31 e STY_KIND = kind). Tipo novo na tabela de
// parâmetros: criar o .frag e acrescentar a linha aqui.
struct TexShader { u32 kind; ShaderId shader; };
constexpr TexShader kTexShaders[] = {
    {0, ShaderId::effects_stylize_texture_cells_frag},
    {1, ShaderId::effects_stylize_texture_spots_frag},
    {2, ShaderId::effects_stylize_texture_ridges_frag},
    {3, ShaderId::effects_stylize_texture_folded_frag},
    {4, ShaderId::effects_stylize_texture_flux_frag},
    {5, ShaderId::effects_stylize_texture_loops_frag},
    {6, ShaderId::effects_stylize_texture_plasma_frag},
    {7, ShaderId::effects_stylize_texture_micro_frag},
    {8, ShaderId::effects_stylize_texture_noise_emboss_frag},
    {9, ShaderId::effects_stylize_texture_weave_frag},
    {10, ShaderId::effects_stylize_texture_tiles_frag},
    {11, ShaderId::effects_stylize_texture_chroma_spiral_frag},
    {12, ShaderId::effects_stylize_texture_noise_paint_frag},
    {13, ShaderId::effects_stylize_texture_neurons_frag},
    {14, ShaderId::effects_stylize_caustics_frag},
    {15, ShaderId::effects_stylize_laser_beam_frag},
    {19, ShaderId::effects_stylize_tile_scramble_frag},
    {20, ShaderId::effects_stylize_ultra_grain_frag},
    {21, ShaderId::effects_stylize_etching_frag},
    {22, ShaderId::effects_stylize_sketch_frag},
    {23, ShaderId::effects_stylize_distort_lens_frag},
    {24, ShaderId::effects_stylize_distort_chroma_frag},
    {25, ShaderId::effects_stylize_distort_rgb_frag},
    {26, ShaderId::effects_stylize_warp_bubble_frag},
    {27, ShaderId::effects_stylize_warp_bubble2_frag},
    {28, ShaderId::effects_stylize_spot_light_frag},
    {29, ShaderId::effects_stylize_drop_shadow_frag},
    {33, ShaderId::effects_stylize_cartoon_frag},
    {34, ShaderId::effects_stylize_roman_tile_frag},
    {35, ShaderId::effects_stylize_crosshatch_frag},
    {36, ShaderId::effects_stylize_auto_paint_frag},
    {37, ShaderId::effects_stylize_cartoon_paint_frag},
    {38, ShaderId::effects_stylize_flashbulbs_frag},
    {39, ShaderId::effects_stylize_parallax_strips_frag},
    {40, ShaderId::effects_stylize_edge_rays_frag},
    {41, ShaderId::effects_stylize_streaks_frag},
    {42, ShaderId::effects_stylize_dissolve_shake_frag},
    {43, ShaderId::effects_stylize_dissolve_defocus_frag},
    {44, ShaderId::effects_stylize_ocio_transform_frag},
    {45, ShaderId::effects_stylize_night_sky_frag},
    {46, ShaderId::effects_stylize_dust_particles_frag},
    {47, ShaderId::effects_stylize_light_leak_elements_frag},
    {48, ShaderId::effects_stylize_aurora_curtain_frag},
    {49, ShaderId::effects_stylize_zap_bolts_frag},
    {50, ShaderId::effects_stylize_dissolve_zap_frag},
    {51, ShaderId::effects_stylize_bokeh_lights_frag},
    {52, ShaderId::effects_stylize_sparkles_frag},
    {53, ShaderId::effects_stylize_sparkles_color_frag},
};
constexpr ShaderId tex_shader(u32 kind) noexcept {
    for (const TexShader& s : kTexShaders) if (s.kind == kind) return s.shader;
    return ShaderId::Count;
}

class Texture final : public FxBlur {
public:
    explicit Texture(const TexSpec& s) : FxBlur({s.key, s.name, s.category, EffectClass::Neighborhood}), s_(s), shader_(tex_shader(s.kind)) {}
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        FxBlur::pipelines(out, work);
        out.push_back(PipelineKey::fullscreen(shader_, work));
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
            case 'l': p.add_layer_ref(t.id, t.label); break;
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
                else if (en == "transdir") p.add_enum(t.id, t.label, kTexTransDir, 2, d);
                else if (en == "iris") p.add_enum(t.id, t.label, kTexIris, 6, d);
                else if (en == "ocio") p.add_enum(t.id, t.label, kTexOcio, 9, d);
                else if (en == "city") p.add_enum(t.id, t.label, kTexCity, 31, d);
                else if (en == "leak") p.add_enum(t.id, t.label, kTexLeak, 3, d);
                else if (en == "aurora") p.add_enum(t.id, t.label, kTexAurora, 3, d);
                else if (en == "auroramode") p.add_enum(t.id, t.label, kTexAuroraMode, 2, d);
                else if (en == "bokehshape") p.add_enum(t.id, t.label, kTexBokehShape, 6, d);
                else p.add_enum(t.id, t.label, kTexLoops, 4, d);
            }
            }
        }
    }
    i32 find(std::string_view id) const noexcept {
        for (u32 i = 0; i < s_.count; ++i) if (id == s_.pars[i].id) return static_cast<i32>(i);
        return -1;
    }
    i32 input_layer_param() const noexcept override {
        for (u32 i = 0; i < s_.count; ++i) if (s_.pars[i].type == 'l') return static_cast<i32>(i);
        return -1;
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        if (s_.kind == 44) { const i32 to = find("to_space"); if (to >= 0) v[static_cast<u32>(to)] = ParamValue::scalar(5.0f); return to >= 0; }
        const i32 p = find("dissolve_percent");
        if (p < 0) return false;
        // Flashes saturam o quadro pequeno da prévia logo no começo (como no AE no meio): demonstração em 8 %.
        v[static_cast<u32>(p)] = ParamValue::scalar(s_.kind == 38 ? 8.0f : 30.0f);
        return true;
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
    /// Números além do 52º (efeitos grandes) vão numa textura de dados (u_tex3), crus: pontos relativos (0–1, o shader
    /// multiplica pelo tamanho da camada), cores codificadas, ângulos em radianos.
    void resolve_resources(EffectEval& e) const noexcept override {
        if (!e.resources) return;
        f32 v[192]{};
        u32 k = 0;
        for (u32 i = 0; i < s_.count && i < s_.packed && k < 188; ++i) {
            const TexPar& t = s_.pars[i];
            switch (t.type) {
            case 'f': v[k++] = fin(e.f(i), t.def[0]); break;
            case 'a': v[k++] = fin(e.f(i), t.def[0]) * kRad; break;
            case 'b': v[k++] = e.b(i) ? 1.0f : 0.0f; break;
            case 'p': v[k++] = e.value(i).v[0]; v[k++] = e.value(i).v[1]; break;
            case 'c': { const Vec4 c = encoded(e.color(i)); v[k++] = c.x; v[k++] = c.y; v[k++] = c.z; break; }
            case 'l': break;
            default: v[k++] = static_cast<f32>(e.e(i));
            }
        }
        if (k <= 52) return;
        Vec4 texels[36]{};
        const u32 n = (k - 48 + 3) / 4; // a partir do 48º: c[1] fica livre para o mapa da entrada desfocada
        u64 h = 0xcbf29ce484222325ull ^ (static_cast<u64>(s_.kind) << 32);
        for (u32 j = 0; j < n * 4; ++j) {
            const f32 x = v[48 + j];
            u32 bits; std::memcpy(&bits, &x, 4);
            h = (h ^ bits) * 0x100000001b3ull;
            (&texels[j / 4].x)[j % 4] = x;
        }
        e.aux = e.resources->data_texture(h, texels, n, 1);
    }
    /// Passe de preparo (p[0].y = −1, tx_prepare no shader): o que não muda de pixel para pixel sai uma vez só e o passe
    /// final apenas lê. Bordas (40) e mistura decodificada (43) têm o tamanho da imagem; partículas (46) e raios (49, 50) são tabelas.
    Status prepare_map(EffectBuildContext& ctx, const LayerImage& in, AeUniforms u, const PassTexture* tex, u32 count, FGTexture& map) const {
        map = {};
        u32 w = in.width, h = in.height;
        f32 step = 1.0f;
        switch (s_.kind) {
            case 40: break;
            case 43: { // disco de 96 amostras: longe uma da outra, o mapa reduzido tem a mesma luz com bem menos memória lida
                const f32 env = std::max(u.c[2].w, 0.0f);
                const f32 r = u.p[1].x * env * env * env * env * (u.p[1].y + (u.p[1].z - u.p[1].y) * u.c[0].y) * in.texel_scale_x();
                const f32 gap = 0.18f * std::abs(r);
                const u32 d = gap >= 6.0f ? 4u : gap >= 3.0f ? 2u : 1u;
                step = static_cast<f32>(d);
                w = std::max(1u, (w + d - 1u) / d); h = std::max(1u, (h + d - 1u) / d);
                break;
            }
            case 46: w = 256; h = 2; break;
            case 49: w = 254; h = 8; break;
            case 50: w = 748; h = 64; break;
            case 51: w = 200; h = 2; break;
            default: return OkStatus;
        }
        u.p[0].y = -step;
        map = ctx.texture("texture-preparo", w, h);
        PassTexture all[4] = {PassTexture{in.texture, {}, CommonSampler::LinearClamp}};
        for (u32 i = 0; i < count; ++i) all[1 + i] = tex[i];
        return ctx.fullscreen_pass("texture-preparo", PassStage::Effects, map, shader_, all, 1 + count, &u, sizeof(u)) == kInvalidIndex
                   ? Status{Errc::PipelineCompileFailed} : OkStatus;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32 margin, LayerImage& out) const override {
        // DropShadow com "Expandir as bordas": a sombra cai FORA da caixa da camada. Presa na caixa, numa
        // foto (opaca de ponta a ponta) ela nunca aparecia.
        Rect region = in.region;
        if (s_.kind == 29) {
            const auto px = [&](const char* id) { const i32 i = find(id); return i < 0 ? 0.0f : std::clamp(std::fabs(fin(e.f(static_cast<u32>(i)), 0.0f)), 0.0f, 4000.0f); };
            const i32 grow = find("expand_borders");
            if (grow >= 0 && e.b(static_cast<u32>(grow)))
                region = spread_region(in.region, std::ceil(px("shadow_blur") + px("shift_x")), std::ceil(px("shadow_blur") + px("shift_y")), e.placement, margin);
        }
        AeUniforms u = ae_uniforms(e, in, region);
        f32 v[192]{};
        u32 k = 0, inOp = 1, combine = 0;
        f32 bg = 1.0f;
        bool copy = true;
        i32 blurLens = -1;
        // Dissolução: progresso (manual ou automático, direção), mistura frente → fundo (velocidade) e envelope sin(π t).
        const i32 dPct = find("dissolve_percent");
        f32 mixW = 0.0f, env = -1.0f;
        if (dPct >= 0) {
            const i32 dAuto = find("auto_transition"), dDir = find("transition_dir"), dSpd = find("dissolve_speed");
            const i32 dAmt = find("trans_amount"); // ParallaxStripsTransition: o progresso é "Trans Amount" (0–1)
            const f32 manual = dAmt >= 0 ? fin(e.f(static_cast<u32>(dAmt)), 0.5f) : fin(e.f(static_cast<u32>(dPct)), 0.0f) * 0.01f;
            f32 tt = std::clamp(dAuto >= 0 && e.b(static_cast<u32>(dAuto)) ? fin(e.clipProgress, 0.0f) : manual, 0.0f, 1.0f);
            if (dDir >= 0 && e.e(static_cast<u32>(dDir)) == 1u) tt = 1.0f - tt;
            const f32 spd = dSpd >= 0 ? std::max(fin(e.f(static_cast<u32>(dSpd)), 3.0f), 0.1f) : 3.0f;
            mixW = std::clamp(0.5f + (tt - 0.5f) * spd, 0.0f, 1.0f);
            env = std::sin(3.14159265f * tt);
        }
        const std::string_view scaleId = s_.scale;
        for (u32 i = 0; i < s_.count && k < 188; ++i) {
            if (i >= s_.packed) break;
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
            if (env >= 0.0f && !scaleId.empty()) {
                if (id == scaleId) {
                    if (s_.scaleMode == 3) { // pintura: o pincel cresce do mínimo ao máximo no meio da transição
                        const i32 mn = find("min_brush_size"), mx = find("max_brush_size");
                        const f32 b0 = mn >= 0 ? fin(e.f(static_cast<u32>(mn)), 0.04f) : 0.04f, b1 = mx >= 0 ? fin(e.f(static_cast<u32>(mx)), 0.4f) : 0.4f;
                        v[k - 1] = 1.6f / std::max(b0 + (b1 - b0) * env * env * env * env, 0.005f);
                    } else {
                        v[k - 1] = s_.scaleMode == 0 ? v[k - 1] * env : s_.scaleMode == 1 ? 1.0f - env * (1.0f - v[k - 1]) : s_.scaleMode == 4 ? v[k - 1] * env * 6.0f : env;
                    }
                }
                else if (s_.scaleMode == 2 && id == "mode") v[k - 1] = 1.0f; // faixas: modo manual, quantidade = envelope
                else if (s_.scaleMode == 3 && id == "mix_with_source") v[k - 1] = 1.0f - env * env * env * env * (1.0f - v[k - 1]); // a pintura entra e sai perto do meio
            }
            if (id == "combine") {
                // Listas próprias do AE: laser (Tela, Somar, Só o raio) e refletor (… Sobrepor no 4º) → a lista comum do shader.
                const std::string_view en = t.en;
                const u32 v = e.e(i);
                combine = (en == "laser" || en == "flash" || en == "leak" || en == "aurora") ? (v == 0 ? 3u : v == 1 ? 2u : 0u) : en == "spot" ? (v >= 4 ? 5u : v) : std::min(v, 5u);
            }
            else if (id == "input_opacity") inOp = std::min(e.e(i), 2u);
            else if (id == "output_opacity") copy = e.e(i) == 1u;
            else if (id == "bg_brightness") bg = fin(e.f(i), 1.0f);
            else if (id == "blur_lens" || id == "shadow_blur" || id == "cartoon_smooth" || (id == "glow_width" && s_.kind == 47) || id == "bg_glow_width" || id == "smooth_source_color") blurLens = static_cast<i32>(i);
        }
        u.p[0] = Vec4{31.0f, static_cast<f32>(s_.kind), static_cast<f32>(seconds(e)), static_cast<f32>(inOp)};
        for (u32 j = 0; j < 11; ++j) u.p[1 + j] = Vec4{v[4 * j], v[4 * j + 1], v[4 * j + 2], v[4 * j + 3]};
        u.c[0] = Vec4{v[44], v[45], v[46], v[47]};
        u.c[1] = Vec4{v[48], v[49], v[50], v[51]};
        u.c[2] = Vec4{static_cast<f32>(combine), copy ? 1.0f : 0.0f, bg, env};
        if (dPct >= 0) { // u_tex1 = entrada (ou desfocada), u_tex2 = fundo centrado sobre a camada; c[0] = (tem fundo, mistura, tamanho do fundo)
            const i32 li = input_layer_param();
            const u64 ref = li >= 0 ? e.value(static_cast<u32>(li)).ref : 0;
            const LayerImage* bgImage = ref ? ctx.layer_input(ref) : nullptr;
            const Vec2 ls = layer_size(e, in);
            u.c[0] = Vec4{bgImage ? 1.0f : 0.0f, mixW, bgImage ? std::max(bgImage->region.w, 1.0f) : ls.x, bgImage ? std::max(bgImage->region.h, 1.0f) : ls.y};
            LayerImage bl = in; // DissolveZap: a entrada desfocada (Bg Glow Width) em u_tex1, uv em c[1]
            u.c[1] = Vec4{1, 1, 0, 0};
            if (blurLens >= 0) {
                const f32 r = std::max(fin(e.f(static_cast<u32>(blurLens)), 96.0f), 0.0f);
                if (r > 0.01f) { if (Status s = box_blur(ctx, in, r * in.texel_scale_x(), r * in.texel_scale_y(), 3, bl); !s.ok()) return s; }
                u.c[1] = EffectBuildContext::uv_map(in.region, bl.region);
            }
            PassTexture tex[3] = {PassTexture{bl.texture, {}, CommonSampler::LinearClamp},
                                  PassTexture{bgImage ? bgImage->texture : in.texture, {}, CommonSampler::LinearBorder}};
            FGTexture map;
            if (Status s = prepare_map(ctx, in, u, tex, 2, map); !s.ok()) return s;
            const u32 count = map.valid() ? 3u : 2u;
            if (count == 3u) tex[2] = PassTexture{map, {}, CommonSampler::LinearClamp};
            return ae_pass(ctx, in, u, shader_, "texture-dissolve", CommonSampler::LinearClamp, out, tex, count);
        }
        if (e.aux.valid() && dPct < 0) { // efeito grande: u_tex1 = entrada (ou desfocada), u_tex2 = entrada, u_tex3 = números do 48º em diante
            u.p[0].x = 31.25f;
            u.c[1] = Vec4{1, 1, 0, 0};
            LayerImage bl = in;
            if (blurLens >= 0) {
                const f32 r = std::max(fin(e.f(static_cast<u32>(blurLens)), 96.0f), 0.0f);
                if (r > 0.01f) { if (Status s = box_blur(ctx, in, r * in.texel_scale_x(), r * in.texel_scale_y(), 3, bl); !s.ok()) return s; }
                u.c[1] = EffectBuildContext::uv_map(in.region, bl.region);
            }
            PassTexture tex[3] = {PassTexture{bl.texture, {}, CommonSampler::LinearClamp}, PassTexture{in.texture, {}, CommonSampler::LinearClamp},
                                  PassTexture{{}, e.aux, CommonSampler::NearestClamp}};
            FGTexture map;
            if (Status s = prepare_map(ctx, in, u, tex, 3, map); !s.ok()) return s;
            if (map.valid()) tex[0] = PassTexture{map, {}, CommonSampler::NearestClamp}; // Zap: u_tex3 já é dos números
            return ae_pass(ctx, in, u, shader_, "texture-grande", CommonSampler::LinearClamp, out, tex, 3);
        }
        if (blurLens >= 0) { // Distorcer 2 / DropShadow: a entrada desfocada (3 caixas), lida em u_tex1
            const f32 r = std::max(fin(e.f(static_cast<u32>(blurLens)), 96.0f), 0.0f);
            LayerImage bl = in;
            if (r > 0.01f) {
                if (Status s = box_blur(ctx, in, r * in.texel_scale_x(), r * in.texel_scale_y(), 3, bl); !s.ok()) return s;
            }
            u.c[1] = EffectBuildContext::uv_map(in.region, bl.region);
            PassTexture tex[3] = {PassTexture{bl.texture, {}, CommonSampler::LinearClamp}, PassTexture{in.texture, {}, CommonSampler::LinearClamp}};
            FGTexture map;
            if (Status s = prepare_map(ctx, in, u, tex, 1, map); !s.ok()) return s;
            if (map.valid()) tex[2] = PassTexture{map, {}, CommonSampler::LinearClamp};
            return ae_pass(ctx, in, region, u, shader_, "texture-lente",
                           s_.kind == 29 ? CommonSampler::LinearBorder : CommonSampler::LinearClamp, out, tex, map.valid() ? 3u : 1u);
        }
        FGTexture map;
        if (Status s = prepare_map(ctx, in, u, nullptr, 0, map); !s.ok()) return s;
        if (map.valid()) {
            const PassTexture tex[3] = {PassTexture{in.texture, {}, CommonSampler::LinearClamp}, PassTexture{in.texture, {}, CommonSampler::LinearClamp},
                                        PassTexture{map, {}, CommonSampler::LinearClamp}};
            return ae_pass(ctx, in, u, shader_, "texture", CommonSampler::LinearClamp, out, tex, 3);
        }
        return ae_pass(ctx, in, u, shader_, "texture", CommonSampler::LinearClamp, out);
    }

private:
    const TexSpec& s_;
    ShaderId shader_;
};

} // namespace

void register_fx_texture(EffectRegistry& r) {
    for (const TexSpec& s : tex_spec::kSpecs) (void)r.add(std::make_unique<Texture>(s));
}

} // namespace aurea::builtin
