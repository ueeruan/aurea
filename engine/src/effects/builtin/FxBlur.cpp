// =============================================================================
//  Lote "Desfoque" (parte 1): seis desfoques medidos (FilterBlur, ChannelBlur,
//  ChromaBlur, LineBlur, SoftFocus, MedianChannels).
//
//  Especificação por COMPORTAMENTO: os parâmetros públicos e a saída medida em
//  imagens de teste no After Effects, um parâmetro por vez (57 casos, com e sem
//  alfa; modelos em build/reference/sapphire-2026.5/models_blur.py e
//  effects_blur.py). Nenhum código, shader, tabela ou predefinição de terceiros
//  faz parte do produto: as contas são do Aurea (shaders/effects/fx115_blur.frag).
//
//  Convenções medidas:
//   - cor CODIFICADA (sRGB); luma 0,3125/0,5/0,1875 (Fx115Base.hpp);
//   - filtro Caixa/Triângulo/Gauss = 1, 2 ou 3 médias em caixa ímpares cujas
//     meias-larguras somam o raio (o resto vai para as últimas); raio
//     fracionário = mistura dos dois inteiros vizinhos; sem subpixel o raio em
//     px é arredondado; borda refletida no meio do texel;
//   - opacidade: "tudo opaco" desfoca a cor reta e o alfa vira 1; "normal"
//     desfoca a cor pré-multiplicada; "como pré-multiplicado" desfoca a cor reta
//     e multiplica pelo alfa no fim;
//   - "Clarear escuros" soma o valor na proporção 1 − v.
//  Raios em px absolutos, exceto ChannelBlur (8·quantidade²/largura) e
//  MedianChannels (tamanho·largura/720), que crescem com a largura da camada.
//  A ordem dos parâmetros de cada efeito é um contrato (projetos e importação).
// =============================================================================
#include "Fx115Base.hpp"

namespace aurea::builtin {
namespace {
using namespace ae26;
using namespace fx115;

enum BlurMode : u32 { kPrepare = 1, kFinish, kLine, kMedian };
enum BlurKind : u32 { kKindTone = 0, kKindChroma, kKindSoft };
enum Form : u32 { kPremult = 0, kStraight, kOpaque };

const char* const kOpacityItems[] = {"Tudo opaco", "Normal", "Como pré-multiplicado"};
const char* const kFilterItems[] = {"Caixa", "Triângulo", "Gauss"};
const char* const kEdgeItems[] = {"Transparente", "Repetir", "Refletir"};

/// Menu de opacidade → forma da cor no shader.
u32 form_of(u32 opacity) noexcept { return opacity == 0 ? kOpaque : (opacity == 1 ? kPremult : kStraight); }
void set_channel(Vec4& v, u32 c, f32 x) noexcept { (c == 0 ? v.x : c == 1 ? v.y : c == 2 ? v.z : v.w) = x; }
f32 sgn(f64 v) noexcept { return v > 0.0 ? 1.0f : (v < 0.0 ? -1.0f : 0.0f); }

// --- Núcleo de p caixas --------------------------------------------------------
/// Meias-larguras das `p` caixas para o raio inteiro `n` (o resto vai para as últimas).
std::array<u32, 3> box_halves(u32 n, u32 p) noexcept {
    std::array<u32, 3> h{};
    for (u32 i = 0; i < p; ++i) h[i] = n / p + (i >= p - n % p ? 1u : 0u);
    return h;
}
/// Núcleo inteiro (inteiro, centro em 0) de caixas ímpares seguidas.
std::vector<f64> boxes_full(const std::array<u32, 3>& h, u32 p) {
    std::vector<f64> k{1.0};
    for (u32 i = 0; i < p; ++i) {
        if (!h[i]) continue;
        const u32 len = 2 * h[i] + 1;
        std::vector<f64> next(k.size() + len - 1, 0.0);
        for (usize a = 0; a < k.size(); ++a)
            for (u32 b = 0; b < len; ++b) next[a + b] += k[a] / len;
        k.swap(next);
    }
    return k;
}
/// Metade direita do núcleo de raio fracionário `r` (mistura dos dois inteiros).
std::vector<f64> filter_kernel(f64 r, u32 p) {
    const u32 n = static_cast<u32>(r);
    const f64 f = r - n;
    std::vector<f64> a = boxes_full(box_halves(n, p), p);
    if (f >= 1e-3) {
        const std::vector<f64> b = boxes_full(box_halves(n + 1, p), p);
        const usize pad = (b.size() - a.size()) / 2;
        std::vector<f64> m(b.size(), 0.0);
        for (usize i = 0; i < b.size(); ++i)
            m[i] = b[i] * f + (i >= pad && i - pad < a.size() ? a[i - pad] * (1.0 - f) : 0.0);
        a.swap(m);
    }
    return std::vector<f64>(a.begin() + static_cast<std::ptrdiff_t>(a.size() / 2), a.end());
}

/// Os passes de um eixo. Um núcleo só quando cabe num passe; senão uma caixa por
/// passe (a caixa que cresce com a fração vira uma caixa fracionária, o mesmo
/// núcleo). Falso = precisa reduzir a imagem antes.
constexpr u32 kOnePass = 250;  // meia-largura máxima de um passe (kTaps pares)
constexpr f32 kBoxPass = 199;  // meia-largura máxima de uma caixa fracionária (half_box)
bool axis_passes(f64 r, u32 p, std::vector<std::vector<f64>>& out) {
    out.clear();
    if (!(r > 1e-4)) return true;
    const u32 n = static_cast<u32>(r);
    if (n + 1 <= kOnePass) { out.push_back(filter_kernel(r, p)); return true; }
    const f64 f = r - n;
    const std::array<u32, 3> a = box_halves(n, p), b = box_halves(n + 1, p);
    for (u32 i = 0; i < p; ++i) {
        const f32 w = static_cast<f32>(a[i]) + (b[i] != a[i] && f >= 1e-3 ? static_cast<f32>(f) : 0.0f);
        if (w + 1.0f > kBoxPass) return false;
        if (w > 0.0f) out.push_back(half_box(w));
    }
    return true;
}

class FxBlur : public Fx115 {
public:
    using Fx115::Fx115;

protected:
    ShaderId main_shader() const noexcept override { return ShaderId::effects_fx115_blur_frag; }

    /// Entrada → cor codificada na forma pedida (1 luma nos três canais, 2 croma + luma).
    static Status prepare(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, u32 form, u32 shape,
                          LayerImage& out) {
        AeUniforms u = ae_uniforms(e, in);
        u.p[0].x = static_cast<f32>(kPrepare);
        u.p[1] = Vec4{static_cast<f32>(form), static_cast<f32>(shape), 0, 0};
        return ae_pass(ctx, in, u, ShaderId::effects_fx115_blur_frag, "blur-prepare", CommonSampler::LinearClamp, out);
    }
    /// Desfoque de `p` caixas, raios em texels. Reduz a imagem quando o núcleo
    /// não cabe (ou passa do teto da prévia); o acabamento lê com interpolação.
    static Status box_blur(EffectBuildContext& ctx, const LayerImage& in, f64 rx, f64 ry, u32 p, LayerImage& out) {
        out = in;
        if (!(rx > 1e-4) && !(ry > 1e-4)) return OkStatus;
        const f64 cap = quality(ctx) < 0.99f ? 48.0 : 1e9;
        std::vector<std::vector<f64>> px, py;
        LayerImage src = in;
        for (u32 i = 0; i < 8; ++i) {
            const bool fits = axis_passes(rx, p, px) && axis_passes(ry, p, py) && std::max(rx, ry) <= cap;
            if (fits || src.width <= 8 || src.height <= 8) break;
            LayerImage half;
            if (Status s = half_size(ctx, src, "blur-half", half); !s.ok()) return s;
            src = half;
            rx *= 0.5;
            ry *= 0.5;
        }
        if (!axis_passes(rx, p, px)) axis_passes(std::min<f64>(rx, kOnePass - 1), p, px);
        if (!axis_passes(ry, p, py)) axis_passes(std::min<f64>(ry, kOnePass - 1), p, py);
        LayerImage cur = src;
        for (const auto& k : px) {
            LayerImage next;
            if (Status s = kernel(ctx, cur, false, k, k, kBlur, 0, "blur-x", next); !s.ok()) return s;
            cur = next;
        }
        for (const auto& k : py) {
            LayerImage next;
            if (Status s = kernel(ctx, cur, true, k, k, kBlur, 0, "blur-y", next); !s.ok()) return s;
            cur = next;
        }
        out = cur;
        return OkStatus;
    }
    /// Fonte (decodificada de novo) + até 4 imagens; `u` já traz o resto.
    static Status finish(EffectBuildContext& ctx, const LayerImage& in, AeUniforms u, std::initializer_list<const LayerImage*> t,
                         const char* name, LayerImage& out) {
        u.p[0].x = static_cast<f32>(kFinish);
        PassTexture tex[5];
        tex[0] = PassTexture{in.texture, {}, CommonSampler::LinearClamp};
        u32 i = 1;
        for (const LayerImage* img : t) if (i < 5) tex[i++] = PassTexture{img->texture, {}, CommonSampler::LinearClamp};
        for (; i < 5; ++i) tex[i] = tex[i - 1];
        out = in;
        out.texture = ctx.texture(name, in.width, in.height);
        return ctx.fullscreen_pass(name, PassStage::Effects, out.texture, ShaderId::effects_fx115_blur_frag, tex, 5, &u,
                                   sizeof(u)) == kInvalidIndex ? Status{Errc::PipelineCompileFailed} : OkStatus;
    }
    /// Tom comum: ganho e clarear por canal, mistura com o original; alfa em p[3].
    static void tone(AeUniforms& u, u32 form, Vec4 gain, Vec4 offset, f32 mix, Vec4 alpha) noexcept {
        u.p[1] = Vec4{static_cast<f32>(kKindTone), static_cast<f32>(form), mix, 1.0f};
        u.c[0] = gain;
        u.c[1] = offset;
        u.p[3] = alpha;
    }
    static f32 rel(const EffectEval& e, u32 i) noexcept { return std::max(fin(e.f(i), 1.0f), 0.0f); }
    static void add_rel(ParameterRegistry& p, const char* id, const char* label, f32 def = 1.0f) {
        p.add_float(id, label, def, 0.0f, 4.0f, kAnim);
        p.typed_range(0.0f, 32767.0f);
    }
    static void add_scale(ParameterRegistry& p, const char* id, const char* label) {
        p.add_float(id, label, 1.0f, 0.0f, 3.0f, kAnim);
        p.typed_range(0.0f, 32767.0f);
    }
    static void add_offset(ParameterRegistry& p, const char* id, const char* label, f32 lo = -8.0f, f32 hi = 2.0f) {
        p.add_float(id, label, 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(lo, hi);
    }
    static void add_mix(ParameterRegistry& p) { p.add_float("mix_with_source", "Misturar com o original", 0.0f, 0.0f, 1.0f, kAnim); }
    static void add_radius(ParameterRegistry& p, const char* id, const char* label, f32 def) {
        p.add_float(id, label, def, 0.0f, 300.0f, kPx, "px");
        p.typed_range(0.0f, 32767.0f);
    }
    static f32 margin(f32 px) noexcept { return std::clamp(fin(px, 0.0f) + 2.0f, 0.0f, 2002.0f); }
    /// Largura da camada (px) para os raios que crescem com ela.
    static f32 layer_width(const EffectEval& e) noexcept {
        return e.placement && e.placement->layerWidth ? static_cast<f32>(e.placement->layerWidth) : 1920.0f;
    }
};

// --- FilterBlur ----------------------------------------------------------------
const char* const kColorItems[] = {"Cor", "Monocromático"};

class FilterBlur final : public FxBlur {
public:
    enum : u32 { kEffect = 0, kAmount, kRelX, kRelY, kBright, kScaleOpacity, kOffset, kMix, kFilter, kSubpixel, kOpacity };
    FilterBlur() : FxBlur({"aurea.blur.filter_box_gauss", "FilterBlur", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_enum("effect", "Efeito", kColorItems, 2, 0);
        add_radius(p, "blur_amount", "Quantidade", 96.0f);
        add_rel(p, "blur_rel_x", "Relativo em X");
        add_rel(p, "blur_rel_y", "Relativo em Y");
        add_scale(p, "brightness", "Brilho");
        add_scale(p, "scale_opacity", "Escala da opacidade");
        add_offset(p, "offset_darks", "Clarear escuros", -32767.0f, 32767.0f);
        add_mix(p);
        p.add_enum("filter", "Filtro", kFilterItems, 3, 2);
        p.add_bool("subpixel", "Subpixel", true);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        return margin(fin(e.f(kAmount), 0.0f) * std::max(rel(e, kRelX), rel(e, kRelY)));
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 form = form_of(e.e(kOpacity));
        const f32 amt = std::max(fin(e.f(kAmount), 0.0f), 0.0f);
        const bool sub = e.b(kSubpixel);
        LayerImage prep, soft;
        if (Status s = prepare(ctx, e, in, form, e.e(kEffect) == 1 ? 1u : 0u, prep); !s.ok()) return s;
        if (Status s = box_blur(ctx, prep, texels(amt * rel(e, kRelX), in, sub), texels(amt * rel(e, kRelY), in, sub),
                                std::min(e.e(kFilter), 2u) + 1, soft); !s.ok()) return s;
        AeUniforms u = ae_uniforms(e, in);
        const f32 b = fin(e.f(kBright), 1.0f), off = fin(e.f(kOffset), 0.0f), m = fin(e.f(kMix), 0.0f);
        // Medido com alfa: o alfa só desfoca e mistura com o original; brilho e clarear não tocam nele.
        tone(u, form, Vec4{b, b, b, 1}, Vec4{off, off, off, 0}, m, Vec4{1.0f, 0.0f, m, std::max(fin(e.f(kScaleOpacity), 1.0f), 0.0f)});
        return finish(ctx, in, u, {&soft}, "blur-filter", out);
    }
};

// --- ChannelBlur ---------------------------------------------------------------
class ChannelBlur final : public FxBlur {
public:
    enum : u32 { kAmount = 0, kRed, kGreen, kBlue, kAlpha, kRelX, kRelY, kBright, kScaleR, kScaleG, kScaleB, kScaleA,
                 kOffset, kOffR, kOffG, kOffB, kOffA, kMix, kFilter, kSubpixel, kOpacity };
    ChannelBlur() : FxBlur({"aurea.blur.channel_amounts", "ChannelBlur", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("blur_amount", "Quantidade", 96.0f, 0.0f, 300.0f, kAnim);
        p.typed_range(0.0f, 32767.0f);
        add_rel(p, "blur_red", "Desfoque do vermelho", 0.0f);
        add_rel(p, "blur_green", "Desfoque do verde", 0.5f);
        add_rel(p, "blur_blue", "Desfoque do azul", 1.0f);
        add_rel(p, "blur_alpha", "Desfoque do alfa", 0.0f);
        add_rel(p, "blur_rel_x", "Relativo em X");
        add_rel(p, "blur_rel_y", "Relativo em Y");
        add_scale(p, "brightness", "Brilho");
        add_scale(p, "scale_red", "Escala do vermelho");
        add_scale(p, "scale_green", "Escala do verde");
        add_scale(p, "scale_blue", "Escala do azul");
        add_scale(p, "scale_alpha", "Escala do alfa");
        add_offset(p, "offset_darks", "Clarear escuros");
        add_offset(p, "offset_red", "Clarear vermelho");
        add_offset(p, "offset_green", "Clarear verde");
        add_offset(p, "offset_blue", "Clarear azul");
        add_offset(p, "offset_alpha", "Clarear alfa");
        add_mix(p);
        p.add_enum("filter", "Filtro", kFilterItems, 3, 2);
        p.add_bool("subpixel", "Subpixel", true);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    /// Raio (px) por unidade de "relativo": medido 8·quantidade²/largura (256 e 512 px).
    static f32 unit(const EffectEval& e, f32 width) noexcept {
        const f32 a = std::max(fin(e.f(kAmount), 0.0f), 0.0f);
        return 8.0f * a * a / std::max(width, 1.0f);
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        const f32 r = std::max({rel(e, kRed), rel(e, kGreen), rel(e, kBlue), rel(e, kAlpha)});
        return margin(unit(e, layer_width(e)) * r * std::max(rel(e, kRelX), rel(e, kRelY)));
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 form = form_of(e.e(kOpacity));
        const bool sub = e.b(kSubpixel);
        const f32 k = unit(e, layer_size(e, in).x);
        LayerImage prep;
        if (Status s = prepare(ctx, e, in, form, 0, prep); !s.ok()) return s;
        // Um desfoque por raio diferente; cada canal lê o seu.
        LayerImage blurred[4];
        f64 radius[4][2]{};
        u32 count = 0;
        Vec4 pick{};
        for (u32 c = 0; c < 4; ++c) {
            const f32 r = k * rel(e, kRed + c);
            const f64 rx = texels(r * rel(e, kRelX), in, sub), ry = texels(r * rel(e, kRelY), in, sub);
            u32 j = 0;
            while (j < count && !(radius[j][0] == rx && radius[j][1] == ry)) ++j;
            if (j == count) {
                if (Status s = box_blur(ctx, prep, rx, ry, std::min(e.e(kFilter), 2u) + 1, blurred[count]); !s.ok()) return s;
                radius[count][0] = rx;
                radius[count][1] = ry;
                ++count;
            }
            set_channel(pick, c, static_cast<f32>(j));
        }
        AeUniforms u = ae_uniforms(e, in);
        const f32 b = fin(e.f(kBright), 1.0f), off = fin(e.f(kOffset), 0.0f);
        tone(u, form, Vec4{b * fin(e.f(kScaleR), 1.0f), b * fin(e.f(kScaleG), 1.0f), b * fin(e.f(kScaleB), 1.0f), 1},
             Vec4{off + fin(e.f(kOffR), 0.0f), off + fin(e.f(kOffG), 0.0f), off + fin(e.f(kOffB), 0.0f), 0},
             fin(e.f(kMix), 0.0f), Vec4{fin(e.f(kScaleA), 1.0f), off + fin(e.f(kOffA), 0.0f), 0.0f, 1.0f});
        u.p[2] = u.p[4] = pick;
        return finish(ctx, in, u, {&blurred[0], &blurred[std::min(1u, count - 1)], &blurred[std::min(2u, count - 1)],
                                   &blurred[std::min(3u, count - 1)]}, "blur-channels", out);
    }
};

// --- ChromaBlur ----------------------------------------------------------------
class ChromaBlur final : public FxBlur {
public:
    enum : u32 { kChroma = 0, kLuma, kRelX, kRelY, kScaleChroma, kScaleLuma, kOffset, kMix, kFilter, kSubpixel, kOpacity };
    ChromaBlur() : FxBlur({"aurea.blur.chroma_split", "ChromaBlur", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_radius(p, "blur_chroma", "Desfoque do croma", 96.0f);
        add_radius(p, "blur_luminance", "Desfoque do luma", 0.0f);
        add_rel(p, "blur_rel_x", "Relativo em X");
        add_rel(p, "blur_rel_y", "Relativo em Y");
        add_scale(p, "scale_chroma", "Escala do croma");
        add_scale(p, "scale_luminance", "Escala do luma");
        add_offset(p, "offset_result", "Somar ao resultado", -32767.0f, 32767.0f);
        add_mix(p);
        p.add_enum("filter", "Filtro", kFilterItems, 3, 2);
        p.add_bool("subpixel", "Subpixel", true);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        return margin(std::max(fin(e.f(kChroma), 0.0f), fin(e.f(kLuma), 0.0f)) * std::max(rel(e, kRelX), rel(e, kRelY)));
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 form = form_of(e.e(kOpacity)), p = std::min(e.e(kFilter), 2u) + 1;
        const bool sub = e.b(kSubpixel);
        const f32 c = std::max(fin(e.f(kChroma), 0.0f), 0.0f), l = std::max(fin(e.f(kLuma), 0.0f), 0.0f);
        const f32 rx = rel(e, kRelX), ry = rel(e, kRelY);
        LayerImage prep, chroma, luma;
        if (Status s = prepare(ctx, e, in, form, 2, prep); !s.ok()) return s;
        if (Status s = box_blur(ctx, prep, texels(c * rx, in, sub), texels(c * ry, in, sub), p, chroma); !s.ok()) return s;
        const LayerImage* lumaImage = &chroma;
        if (l != c) {
            if (Status s = box_blur(ctx, prep, texels(l * rx, in, sub), texels(l * ry, in, sub), p, luma); !s.ok()) return s;
            lumaImage = &luma;
        }
        AeUniforms u = ae_uniforms(e, in);
        u.p[1] = Vec4{static_cast<f32>(kKindChroma), static_cast<f32>(form), fin(e.f(kMix), 0.0f), 1.0f};
        u.p[2] = u.p[4] = Vec4{0, 0, 0, 1};
        u.p[6] = Vec4{fin(e.f(kScaleChroma), 1.0f), fin(e.f(kScaleLuma), 1.0f), fin(e.f(kOffset), 0.0f), 0};
        // Medido com alfa: o alfa fica como está.
        return finish(ctx, in, u, {&chroma, lumaImage}, "blur-chroma", out);
    }
};

// --- LineBlur ------------------------------------------------------------------
class LineBlur final : public FxBlur {
public:
    enum : u32 { kAmount = 0, kAngle, kShift, kBias, kRelR, kRelG, kRelB, kShiftR, kShiftG, kShiftB, kBright, kOffset,
                 kMix, kEdge, kFilter, kOpacity };
    LineBlur() : FxBlur({"aurea.blur.line_direction", "LineBlur", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_radius(p, "blur_amount", "Comprimento", 96.0f);
        p.add_angle("angle", "Ângulo", -45.0f);
        p.add_float("shift", "Deslocar", 0.0f, -1.0f, 1.0f, kAnim);
        p.typed_range(-32767.0f, 32767.0f);
        p.add_float("bias", "Peso para a frente", 0.5f, 0.0f, 1.0f, kAnim);
        add_rel(p, "blur_red", "Comprimento do vermelho");
        add_rel(p, "blur_green", "Comprimento do verde");
        add_rel(p, "blur_blue", "Comprimento do azul");
        for (const char* id : {"shift_red", "shift_green", "shift_blue"}) {
            p.add_float(id, id[6] == 'r' ? "Deslocar vermelho" : (id[6] == 'g' ? "Deslocar verde" : "Deslocar azul"), 0.0f, -1.0f, 1.0f, kAnim);
            p.typed_range(-32767.0f, 32767.0f);
        }
        add_scale(p, "brightness", "Brilho");
        add_offset(p, "offset_darks", "Clarear escuros");
        add_mix(p);
        p.add_enum("edge_mode", "Borda", kEdgeItems, 3, 2);
        p.add_enum("filter", "Filtro", kFilterItems, 3, 0);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        const f32 shift = std::max({std::abs(fin(e.f(kShift), 0.0f) + fin(e.f(kShiftR), 0.0f)),
                                    std::abs(fin(e.f(kShift), 0.0f) + fin(e.f(kShiftG), 0.0f)),
                                    std::abs(fin(e.f(kShift), 0.0f) + fin(e.f(kShiftB), 0.0f))});
        return margin(0.5f * fin(e.f(kAmount), 0.0f) * std::max({rel(e, kRelR), rel(e, kRelG), rel(e, kRelB)}) * (1.0f + shift));
    }
    /// Medido: meia-largura com fração abaixo de 0,5 cai para o inteiro de baixo.
    static f64 q_half(f64 h) noexcept { return h - std::floor(h) < 0.5 ? std::floor(h) : h; }
    /// Uma linha em texels: passo, meia-largura, amostras de cada lado; e o centro dos pesos.
    /// Medido: as amostras ficam em passos inteiros do eixo dominante e deslocar move o centro
    /// dos pesos (deslocamento × meia-largura, em amostras). Com um canal só, a meia-largura
    /// arredonda (q_half) e a inclinação sai dela; com canais diferentes nada arredonda.
    static void line(f64 length, f64 deg, f64 shift, bool exact, Vec4& taps, Vec4& center) noexcept {
        const f64 t = deg * 0.017453292519943295, c = std::cos(t), s = std::sin(t);
        const f64 rx = std::max(length, 0.0) * 0.5 * std::abs(c), ry = std::max(length, 0.0) * 0.5 * std::abs(s);
        const f64 hx = exact ? rx : q_half(rx), hy = exact ? ry : q_half(ry);
        const bool xdom = std::abs(c) >= std::abs(s);
        const f64 h = xdom ? hx : hy, cen = shift * (xdom ? rx : ry);
        center = Vec4{static_cast<f32>(cen), 0, 0, 0};
        if (h <= 1e-6) { taps = Vec4{}; return; }
        const f64 slope = exact ? (xdom ? s / c : c / s) : (xdom ? hy / hx * sgn(s) * sgn(c) : hx / hy * sgn(c) * sgn(s));
        const f64 sd = xdom ? sgn(c) : sgn(s);
        taps = Vec4{static_cast<f32>(xdom ? sd : sd * slope), static_cast<f32>(xdom ? sd * slope : sd), static_cast<f32>(h),
                    static_cast<f32>(std::ceil(h + 1.5))};
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 form = form_of(e.e(kOpacity));
        const f32 amt = std::max(fin(e.f(kAmount), 0.0f), 0.0f), deg = fin(e.f(kAngle), -45.0f), shift = fin(e.f(kShift), 0.0f);
        LayerImage prep;
        if (Status s = prepare(ctx, e, in, form, 0, prep); !s.ok()) return s;
        // Teto de amostras por lado: a prévia reduz antes (o núcleo cai junto).
        const f32 cap = quality(ctx) < 0.99f ? 48.0f : 1024.0f;
        f64 scale = in.texel_scale_x();
        const f32 longest = amt * std::max({rel(e, kRelR), rel(e, kRelG), rel(e, kRelB)});
        for (u32 i = 0; i < 6 && 0.5 * longest * scale > cap && prep.width > 8 && prep.height > 8; ++i) {
            LayerImage half;
            if (Status s = half_size(ctx, prep, "blur-line-half", half); !s.ok()) return s;
            prep = half;
            scale *= 0.5;
        }
        AeUniforms u = ae_uniforms(e, prep);
        u.p[0].x = static_cast<f32>(kLine);
        bool differ = false;
        for (u32 c = 0; c < 3; ++c)
            differ = differ || rel(e, kRelR + c) != 1.0f || fin(e.f(kShiftR + c), 0.0f) != 0.0f;
        for (u32 c = 0; c < 3; ++c)
            line(static_cast<f64>(amt) * rel(e, kRelR + c) * scale, deg, shift + fin(e.f(kShiftR + c), 0.0f), differ, u.p[1 + c], u.p[4 + c]);
        u.p[7] = Vec4{static_cast<f32>(std::min(e.e(kFilter), 2u) + 1), std::clamp(fin(e.f(kBias), 0.5f), 0.0f, 1.0f),
                      static_cast<f32>(std::min(e.e(kEdge), 2u) + 1), flag(differ)};
        LayerImage soft;
        if (Status s = ae_pass(ctx, prep, u, ShaderId::effects_fx115_blur_frag, "blur-line", CommonSampler::LinearClamp, soft); !s.ok())
            return s;
        AeUniforms f = ae_uniforms(e, in);
        const f32 b = fin(e.f(kBright), 1.0f), off = fin(e.f(kOffset), 0.0f), m = fin(e.f(kMix), 0.0f);
        // Medido com alfa: o alfa passa pelo mesmo tom (o do vermelho).
        tone(f, form, Vec4{b, b, b, 1}, Vec4{off, off, off, 0}, m, Vec4{b, off, m, 1.0f});
        return finish(ctx, in, f, {&soft}, "blur-line-finish", out);
    }
};

// --- SoftFocus -----------------------------------------------------------------
class SoftFocus final : public FxBlur {
public:
    enum : u32 { kWidth = 0, kRelX, kRelY, kMixBlurred, kMix, kBright, kOffset, kSubpixel, kOpacity };
    SoftFocus() : FxBlur({"aurea.blur.soft_focus_glow", "SoftFocus", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        add_radius(p, "soft_width", "Largura", 53.76f);
        add_rel(p, "width_rel_x", "Relativo em X");
        add_rel(p, "width_rel_y", "Relativo em Y");
        p.add_float("mix_with_blurred", "Misturar com o desfocado", 0.0f, 0.0f, 1.0f, kAnim);
        add_mix(p);
        add_scale(p, "brightness", "Brilho");
        add_offset(p, "offset_darks", "Clarear escuros");
        p.add_bool("subpixel", "Subpixel", true);
        p.add_enum("opacity", "Opacidade", kOpacityItems, 3, 1);
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        return margin(fin(e.f(kWidth), 0.0f) * std::max(rel(e, kRelX), rel(e, kRelY)));
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const u32 form = form_of(e.e(kOpacity));
        const f32 w = std::max(fin(e.f(kWidth), 0.0f), 0.0f);
        const bool sub = e.b(kSubpixel);
        LayerImage prep, soft;
        if (Status s = prepare(ctx, e, in, form, 0, prep); !s.ok()) return s;
        if (Status s = box_blur(ctx, prep, texels(w * rel(e, kRelX), in, sub), texels(w * rel(e, kRelY), in, sub), 3, soft); !s.ok())
            return s;
        AeUniforms u = ae_uniforms(e, in);
        const f32 off = fin(e.f(kOffset), 0.0f);
        u.p[1] = Vec4{static_cast<f32>(kKindSoft), static_cast<f32>(form), fin(e.f(kMix), 0.0f), fin(e.f(kBright), 1.0f)};
        u.c[1] = Vec4{off, off, off, 0};
        u.p[6].w = fin(e.f(kMixBlurred), 0.0f);
        // Medido com alfa: o alfa fica como está.
        return finish(ctx, in, u, {&soft}, "blur-soft-focus", out);
    }
};

// --- MedianChannels ------------------------------------------------------------
const char* const kMedianItems[] = {"Todos os canais", "Por canal"};

class MedianChannels final : public FxBlur {
public:
    enum : u32 { kEffect = 0, kSize, kSubpixel, kRelX, kRelY, kRedX, kRedY, kGreenX, kGreenY, kBlueX, kBlueY, kAlphaX, kAlphaY };
    MedianChannels() : FxBlur({"aurea.blur.median_window", "MedianChannels", "Desfoque", EffectClass::Neighborhood}) {}
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_enum("effect", "Efeito", kMedianItems, 2, 0);
        p.add_float("size", "Tamanho", 1.0f, 0.1f, 40.0f, kAnim);
        p.add_bool("subpixel", "Subpixel", false);
        p.add_float("size_rel_x", "Relativo em X", 1.0f, 0.1f, 5.0f, kAnim);
        p.add_float("size_rel_y", "Relativo em Y", 1.0f, 0.1f, 5.0f, kAnim);
        const char* ids[] = {"red_rel_size_x", "red_rel_size_y", "green_rel_size_x", "green_rel_size_y",
                             "blue_rel_size_x", "blue_rel_size_y", "alpha_rel_size_x", "alpha_rel_size_y"};
        const char* labels[] = {"Vermelho em X", "Vermelho em Y", "Verde em X", "Verde em Y",
                                "Azul em X", "Azul em Y", "Alfa em X", "Alfa em Y"};
        for (u32 i = 0; i < 8; ++i) p.add_float(ids[i], labels[i], 1.0f, 0.0f, 2.0f, kAnim);
    }
    /// Meia-janela (px) de um canal num eixo: medido tamanho·largura/720.
    static f32 half(const EffectEval& e, f32 width, u32 channel, bool y) noexcept {
        const f32 base = std::clamp(fin(e.f(kSize), 1.0f), 0.1f, 40.0f) * width / 720.0f;
        const f32 axis = std::max(fin(e.f(y ? kRelY : kRelX), 1.0f), 0.0f);
        const f32 own = e.e(kEffect) == 1 ? std::max(fin(e.f(kRedX + 2 * channel + (y ? 1 : 0)), 1.0f), 0.0f) : 1.0f;
        return base * axis * own;
    }
    f32 input_margin(const EffectEval& e) const noexcept override {
        f32 m = 0.0f;
        for (u32 c = 0; c < 4; ++c) m = std::max({m, half(e, layer_width(e), c, false), half(e, layer_width(e), c, true)});
        return margin(m + 1.0f);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32, LayerImage& out) const override {
        const f32 width = layer_size(e, in).x, scale = in.texel_scale_x();
        const bool sub = e.b(kSubpixel);
        // Janela inteira (px, no mínimo 1) e a fração para a seguinte com subpixel.
        f32 lo[2][4], frac[4];
        f32 most = 1.0f;
        for (u32 c = 0; c < 4; ++c) {
            f32 fr = 0.0f;
            for (u32 axis = 0; axis < 2; ++axis) {
                const f32 h = half(e, width, c, axis == 1);
                lo[axis][c] = std::max(1.0f, std::floor(h));
                if (axis == 0) fr = sub && h >= 1.0f ? h - std::floor(h) : 0.0f;
                most = std::max(most, (lo[axis][c] + (sub ? 1.0f : 0.0f)) * scale);
            }
            frac[c] = fr;
        }
        LayerImage prep;
        if (Status s = prepare(ctx, e, in, kStraight, 0, prep); !s.ok()) return s;
        // Janelas acima de 9 x 9 texels: a mediana é feita numa redução 2x2 (aproximada).
        f32 level = 1.0f;
        const f32 cap = quality(ctx) < 0.99f ? 2.0f : 4.0f;
        for (u32 i = 0; i < 7 && most * level > cap + 0.5f && prep.width > 8 && prep.height > 8; ++i) {
            LayerImage halfImage;
            if (Status s = half_size(ctx, prep, "median-half", halfImage); !s.ok()) return s;
            prep = halfImage;
            level *= 0.5f;
        }
        const auto window = [&](f32 px) { return std::floor(px * scale * level + 0.5f); };
        LayerImage med[2];
        for (u32 pass = 0; pass < (sub ? 2u : 1u); ++pass) {
            AeUniforms u = ae_uniforms(e, prep);
            u.p[0].x = static_cast<f32>(kMedian);
            for (u32 c = 0; c < 4; ++c) {
                set_channel(u.p[1], c, window(lo[0][c] + static_cast<f32>(pass)));
                set_channel(u.p[2], c, window(lo[1][c] + static_cast<f32>(pass)));
            }
            if (Status s = ae_pass(ctx, prep, u, ShaderId::effects_fx115_blur_frag, pass ? "median-next" : "median", CommonSampler::NearestClamp,
                                   med[pass]); !s.ok()) return s;
        }
        AeUniforms u = ae_uniforms(e, in);
        // Medido: mediana da cor RETA e do alfa, cada canal por si; depois multiplica.
        tone(u, kStraight, Vec4{1, 1, 1, 1}, Vec4{}, 0.0f, Vec4{1, 0, 0, 1});
        u.p[2] = Vec4{0, 0, 0, 0};
        u.p[4] = Vec4{1, 1, 1, 1};
        u.p[5] = sub ? Vec4{frac[0], frac[1], frac[2], frac[3]} : Vec4{};
        return finish(ctx, in, u, {&med[0], sub ? &med[1] : &med[0]}, "median-finish", out);
    }
};

} // namespace

void register_fx_blur(EffectRegistry& registry) {
    (void)registry.add(std::make_unique<FilterBlur>());
    (void)registry.add(std::make_unique<ChannelBlur>());
    (void)registry.add(std::make_unique<ChromaBlur>());
    (void)registry.add(std::make_unique<LineBlur>());
    (void)registry.add(std::make_unique<SoftFocus>());
    (void)registry.add(std::make_unique<MedianChannels>());
}

} // namespace aurea::builtin
