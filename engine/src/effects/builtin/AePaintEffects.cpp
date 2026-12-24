// =============================================================================
//  Aurea / effects / builtin / AePaintEffects.cpp
//
//  Lote "AE 2026", terceira leva, gerar e distorcer: Ondas de rádio
//  (ae_waves.frag), Contornos luminosos (ae_contour_*.frag), Rabisco
//  (ae_scribble.frag), Escrever com pincel e Traço no caminho (ae_dabs.frag) e
//  Fluxo em redemoinho (ae_curl_flow.frag).
//
//  Nada aqui guarda estado entre quadros: a posição do pincel e o nascimento
//  das ondas são reavaliados nas trilhas a cada quadro, então o mesmo instante
//  dá a mesma imagem para a frente, para trás e no export.
//
//  Contornos: a volta de cada contorno é medida NA GPU. Cada célula de uma
//  grade gera até dois segmentos ligados ao seguinte; saltos que dobram acham o
//  líder e a distância ao longo da volta (log4 do comprimento, em passes
//  pequenos), e uma inundação curta acha o segmento mais perto de cada célula.
//
//  Parâmetros: os do efeito equivalente do After Effects (documentação
//  pública); a ordem é contrato (só acrescentar no fim).
// =============================================================================
#include "AeEffects2026.hpp"

#include "aurea/render/MaskRaster.hpp"
#include "aurea/timeline/Layer.hpp"

#include <cstring>

namespace aurea::builtin::ae26 {
namespace {

constexpr u16 kAnimPct = kParamAnimatable | kParamPercent;
constexpr u16 kAnimPx = kParamAnimatable | kParamPixels;
constexpr u16 kAnimRel = kParamAnimatable | kParamRelative;
constexpr f32 kDeg = 0.01745329252f;

u64 hash_texels(u64 seed, const std::vector<Vec4>& texels) noexcept {
    u64 h = 1469598103934665603ull ^ seed;
    for (const Vec4& t : texels) {
        u32 bits[4];
        std::memcpy(bits, &t, sizeof bits);
        for (const u32 b : bits) h = (h ^ b) * 1099511628211ull;
    }
    return h;
}

template <class T>
const ParameterRegistry& specs_of() {
    static const ParameterRegistry specs = [] {
        ParameterRegistry p;
        T{}.declare_parameters(p);
        return p;
    }();
    return specs;
}

/// Os parâmetros do efeito em OUTROS instantes (só no planejamento).
class Past {
public:
    Past(const EffectEval& e, const ParameterRegistry& specs) noexcept : e_(e), specs_(specs) {}
    [[nodiscard]] bool live() const noexcept { return e_.layer && e_.instance; }
    [[nodiscard]] ParamValue at(u32 slot, f64 t) const noexcept {
        if (!live() || slot >= e_.instance->params.size()) return e_.value(slot);
        return evaluate_param_f(e_.layer->tracks, *e_.instance, slot, specs_.at(slot), t);
    }
    [[nodiscard]] f32 f(u32 slot, f64 t, f32 lo, f32 hi, f32 def) const noexcept { return clampf(at(slot, t).v[0], lo, hi, def); }
    /// O instante em que a camada começa a aparecer (quadros locais).
    [[nodiscard]] f64 start() const noexcept { return e_.layer ? static_cast<f64>(e_.layer->offset.value) : 0.0; }

private:
    const EffectEval& e_;
    const ParameterRegistry& specs_;
};

Vec2 plane_size(const EffectEval& e) noexcept {
    if (e.placement && e.placement->layerWidth && e.placement->layerHeight)
        return Vec2{static_cast<f32>(e.placement->layerWidth), static_cast<f32>(e.placement->layerHeight)};
    return Vec2{1.0f, 1.0f};
}

// =============================================================================
// Ondas de rádio
// =============================================================================
class RadioWaves final : public Effect {
public:
    enum : u32 { kProducer = 0, kSetAt, kSides, kCurve, kStar, kStarDepth, kFrequency, kExpansion, kOrientation,
                 kDirection, kVelocity, kSpin, kLifespan, kProfile, kColor, kOpacity, kFadeIn, kFadeOut,
                 kStartWidth, kEndWidth, kBackground };
    static constexpr u32 kMaxWaves = 64;

    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.generate.radio_waves", "Ondas de rádio", "Gerar", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_point2("producer", "Ponto de origem", Vec2{0.5f, 0.5f}, -1.0f, 2.0f, kAnimRel);
        p.typed_range(-10.0f, 10.0f);
        static const char* const kWhen[] = {"No nascimento", "A cada quadro"};
        p.add_enum("set_at", "Parâmetros valem", kWhen, 2, 0);
        p.add_int("sides", "Lados", 64, 3, 64);
        p.add_float("curve", "Curvatura", 0.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_bool("star", "Estrela", false);
        p.add_float("star_depth", "Profundidade da estrela", -50.0f, -90.0f, 100.0f, kAnimPct, "%");
        p.set_enabled_by(kStarDepth, kStar, 1);
        p.add_float("frequency", "Frequência", 1.0f, 0.05f, 10.0f, kParamAnimatable, "/s");
        p.typed_range(0.0f, 60.0f);
        p.add_float("expansion", "Expansão", 200.0f, 0.0f, 2000.0f, kAnimPx, "px/s");
        p.typed_range(0.0f, 20000.0f);
        p.add_angle("orientation", "Orientação", 0.0f);
        p.add_angle("direction", "Direção", 90.0f);
        p.add_float("velocity", "Velocidade", 0.0f, 0.0f, 1000.0f, kAnimPx, "px/s");
        p.typed_range(-20000.0f, 20000.0f);
        p.add_float("spin", "Giro", 0.0f, -360.0f, 360.0f, kParamAnimatable, "°/s");
        p.typed_range(-3600.0f, 3600.0f);
        p.add_float("lifespan", "Tempo de vida", 5.0f, 0.1f, 20.0f, kParamAnimatable, "s");
        p.typed_range(0.05f, 120.0f);
        static const char* const kProfiles[] = {"Reto", "Triangular", "Gaussiano", "Senoidal"};
        p.add_enum("profile", "Perfil", kProfiles, 4, 0);
        p.add_color("color", "Cor", Vec4{0.05f, 0.35f, 1.0f, 1.0f});
        p.add_float("opacity", "Opacidade", 100.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("fade_in", "Surgir", 0.0f, 0.0f, 10.0f, kParamAnimatable, "s");
        p.add_float("fade_out", "Sumir", 2.0f, 0.0f, 10.0f, kParamAnimatable, "s");
        p.typed_range(0.0f, 120.0f);
        p.add_float("start_width", "Espessura inicial", 5.0f, 0.0f, 200.0f, kAnimPx, "px");
        p.typed_range(0.0f, 4000.0f);
        p.add_float("end_width", "Espessura final", 20.0f, 0.0f, 200.0f, kAnimPx, "px");
        p.typed_range(0.0f, 4000.0f);
        static const char* const kBackgrounds[] = {"Sobre a camada", "Só as ondas"};
        p.add_enum("background", "Composição", kBackgrounds, 2, 0);
        p.add_section_range("shape", "Forma", kSides, kStarDepth);
        p.add_section_range("motion", "Movimento", kFrequency, kLifespan);
        p.add_section_range("stroke", "Traço", kProfile, kEndWidth);
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_ae_waves_frag, work));
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kFrequency] = ParamValue::scalar(2.5f);
        v[kExpansion] = ParamValue::scalar(70.0f);
        v[kEndWidth] = ParamValue::scalar(8.0f);
        v[kStartWidth] = ParamValue::scalar(3.0f);
        return true;
    }
    void resolve_resources(EffectEval& e) const noexcept override {
        const Past past(e, specs_of<RadioWaves>());
        const f64 fps = e.framesPerSecond > 0.0 ? e.framesPerSecond : 30.0;
        // Na prévia do catálogo as ondas já estão no ar.
        const f64 start = past.live() ? past.start() : -4.0 * fps;
        const f64 now = e.time_frames();
        const std::vector<Birth> born = births(past, start, now, fps);
        const bool atBirth = e.e(kSetAt) == 0;
        const Vec2 size = plane_size(e);
        std::vector<Vec4> texels;
        texels.reserve(born.size() * 3);
        f32 reach = 0.0f;
        for (const Birth& b : born) {
            const f64 t = atBirth ? b.frame : now;
            const f64 age = (now - b.frame) / fps;
            const f32 life = past.f(kLifespan, t, 0.05f, 120.0f, 5.0f);
            if (age < 0.0 || age > life) continue;
            const f32 a = static_cast<f32>(age), x = a / life;
            const Vec2 rel = past.at(kProducer, t).as_vec2();
            const f32 dir = past.f(kDirection, t, -36000.0f, 36000.0f, 90.0f) * kDeg;
            const f32 far = past.f(kVelocity, t, -20000.0f, 20000.0f, 0.0f) * a;
            const f32 w0 = past.f(kStartWidth, t, 0.0f, 4000.0f, 5.0f), w1 = past.f(kEndWidth, t, 0.0f, 4000.0f, 20.0f);
            const f32 in = past.f(kFadeIn, t, 0.0f, 120.0f, 0.0f), gone = past.f(kFadeOut, t, 0.0f, 120.0f, 0.0f);
            f32 alpha = past.f(kOpacity, t, 0.0f, 100.0f, 100.0f) * 0.01f;
            if (in > 0.0f) alpha *= std::min(a / in, 1.0f);
            if (gone > 0.0f) alpha *= std::min((life - a) / gone, 1.0f);
            const f32 width = w0 + (w1 - w0) * x;
            if (!(alpha > 0.0f) || !(width > 0.0f)) continue;
            const Vec4 color = past.at(kColor, t).as_color();
            const Vec2 c{fin(rel.x, 0.5f) * size.x + std::sin(dir) * far, fin(rel.y, 0.5f) * size.y - std::cos(dir) * far};
            const f32 radius = past.f(kExpansion, t, 0.0f, 20000.0f, 200.0f) * a;
            const f32 turn = (past.f(kOrientation, t, -36000.0f, 36000.0f, 0.0f)
                              + past.f(kSpin, t, -3600.0f, 3600.0f, 0.0f) * a - 90.0f) * kDeg;
            const f32 star = past.at(kStar, t).as_bool() ? past.f(kStarDepth, t, -90.0f, 100.0f, -50.0f) * 0.01f : 0.0f;
            texels.push_back(Vec4{c.x, c.y, radius, turn});
            texels.push_back(Vec4{color.x, color.y, color.z, alpha * std::clamp(color.w, 0.0f, 1.0f)});
            texels.push_back(Vec4{width, star == 0.0f ? past.f(kSides, t, 3.0f, 64.0f, 64.0f) : std::min(past.f(kSides, t, 3.0f, 64.0f, 5.0f), 63.0f),
                                  star, past.f(kCurve, t, 0.0f, 100.0f, 0.0f) * 0.01f});
            reach = std::max(reach, radius * (1.0f + std::max(star, 0.0f)) + width);
        }
        const u32 count = static_cast<u32>(texels.size() / 3);
        e.auxInfo = Vec4{static_cast<f32>(count), reach, 0, 0};
        e.aux = {};
        if (count && e.resources) e.aux = e.resources->data_texture(hash_texels(0x57415645ull, texels), texels.data(), 3, count);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        const bool alone = e.e(kBackground) == 1;
        if (!e.aux.valid() && !alone) { out = input; return OkStatus; }
        AeUniforms u = ae_uniforms(e, input);
        u.p[0] = Vec4{e.aux.valid() ? e.auxInfo.x : 0.0f, en(e, kProfile, 4), flag(alone), 0};
        const PassTexture extra[1] = {e.aux.valid() ? PassTexture{{}, e.aux, CommonSampler::NearestClamp}
                                                    : PassTexture{input.texture, {}, CommonSampler::NearestClamp}};
        return ae_pass(ctx, input, u, ShaderId::effects_ae_waves_frag, "ae-ondas", CommonSampler::LinearClamp, out, extra, 1);
    }

private:
    struct Birth { f64 frame; };
    /// Os instantes em que as ondas nascem: a fase é a INTEGRAL da frequência,
    /// então animar a frequência não faz as ondas pularem. Ficam as mais novas.
    static std::vector<Birth> births(const Past& past, f64 start, f64 now, f64 fps) {
        std::vector<Birth> out;
        if (!(now >= start)) return out;
        const f64 span = now - start;
        const f64 step = std::max(1.0, span / 4096.0);
        f64 phase = 0.0, t = start;
        out.push_back({start});   // a primeira nasce com a camada
        while (t < now) {
            const f64 to = std::min(t + step, now);
            const f64 rate = past.f(kFrequency, 0.5 * (t + to), 0.0f, 60.0f, 1.0f) / fps;
            const f64 next = phase + rate * (to - t);
            for (f64 k = std::floor(phase) + 1.0; k <= next && rate > 0.0; k += 1.0) out.push_back({t + (k - phase) / rate});
            phase = next;
            t = to;
        }
        if (out.size() > kMaxWaves) out.erase(out.begin(), out.end() - kMaxWaves);
        return out;
    }
};

// =============================================================================
// Pincel: escrever com pincel e traço no caminho
// =============================================================================
struct Dab {
    Vec2 at{};
    f32  radius = 1.0f, hard = 1.0f;
    Vec4 color{};          ///< reta; w = opacidade
    bool joined = true;    ///< liga ao anterior
};
constexpr u32 kDabsPerBlock = 16, kDabRow = 35, kMaxDabs = 1024;

void upload_dabs(EffectEval& e, const std::vector<Dab>& dabs, bool dots, u64 seed) {
    e.aux = {};
    e.auxInfo = Vec4{};
    if (dabs.empty() || !e.resources) return;
    const u32 count = static_cast<u32>(std::min<usize>(dabs.size(), kMaxDabs));
    const u32 blocks = (count + kDabsPerBlock - 1) / kDabsPerBlock;
    std::vector<Vec4> texels(static_cast<usize>(blocks) * kDabRow);
    f32 lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    for (u32 b = 0; b < blocks; ++b) {
        Vec4* row = texels.data() + static_cast<usize>(b) * kDabRow;
        const auto dab = [&](u32 i) -> const Dab& { return dabs[std::min(i, count - 1)]; };
        const u32 first = b * kDabsPerBlock;
        Vec4 box{1e9f, 1e9f, -1e9f, -1e9f};
        // O bloco começa no último do anterior: o traço não abre entre blocos.
        for (u32 i = 0; i <= kDabsPerBlock; ++i) {
            const Dab& d = dab(first + i > 0 ? first + i - 1 : 0);
            row[1 + i] = Vec4{d.at.x, d.at.y, d.radius, d.hard};
            box = Vec4{std::min(box.x, d.at.x - d.radius), std::min(box.y, d.at.y - d.radius),
                       std::max(box.z, d.at.x + d.radius), std::max(box.w, d.at.y + d.radius)};
            if (i == 0) continue;
            const f32 alpha = std::clamp(d.color.w, 0.0f, 1.0f);
            row[17 + i] = Vec4{d.color.x, d.color.y, d.color.z, d.joined ? alpha : -std::max(alpha, 1e-4f)};
        }
        row[0] = box;
        lo[0] = std::min(lo[0], box.x); lo[1] = std::min(lo[1], box.y);
        hi[0] = std::max(hi[0], box.z); hi[1] = std::max(hi[1], box.w);
    }
    e.aux = e.resources->data_texture(hash_texels(seed, texels), texels.data(), kDabRow, blocks);
    e.auxInfo = Vec4{static_cast<f32>(blocks), flag(dots), 0, 1};
    e.auxMapX = Vec4{lo[0], lo[1], hi[0] - lo[0], hi[1] - lo[1]};
}

class DabEffect : public Effect {
public:
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_ae_dabs_frag, work));
    }
protected:
    static Status paint(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, u32 style, LayerImage& out) {
        if (!e.aux.valid() && style == 0) { out = input; return OkStatus; }
        AeUniforms u = ae_uniforms(e, input);
        u.p[0] = Vec4{e.aux.valid() ? e.auxInfo.x : 0.0f, static_cast<f32>(style), e.auxInfo.y, 0};
        const PassTexture extra[1] = {e.aux.valid() ? PassTexture{{}, e.aux, CommonSampler::NearestClamp}
                                                    : PassTexture{input.texture, {}, CommonSampler::NearestClamp}};
        return ae_pass(ctx, input, u, ShaderId::effects_ae_dabs_frag, "ae-pincel", CommonSampler::LinearClamp, out, extra, 1);
    }
    static const char* const* styles() noexcept {
        static const char* const kStyles[] = {"Sobre a imagem", "Só o traço", "Revelar a imagem"};
        return kStyles;
    }
    /// A curva da prévia do catálogo (sem camada não há caminho nem trilha).
    static Vec2 sample_curve(const EffectEval& e, f32 t) noexcept {
        const Vec2 s = plane_size(e);
        return Vec2{(0.12f + 0.76f * t) * s.x, (0.5f - 0.26f * std::sin(6.2831853f * t)) * s.y};
    }
};

class WriteOn final : public DabEffect {
public:
    enum : u32 { kPosition = 0, kColor, kSize, kHardness, kOpacity, kLength, kSpacing, kPaintTime, kBrushTime, kStyle };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.generate.write_on", "Escrever com pincel", "Gerar", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_point2("brush_position", "Posição do pincel", Vec2{0.5f, 0.5f}, -1.0f, 2.0f, kAnimRel);
        p.typed_range(-10.0f, 10.0f);
        p.set_tip(kPosition, "Anime a posição do pincel: o rastro dela vira o traço.");
        p.add_color("color", "Cor", Vec4{1.0f, 1.0f, 1.0f, 1.0f});
        p.add_float("brush_size", "Tamanho do pincel", 12.0f, 0.5f, 200.0f, kAnimPx, "px");
        p.typed_range(0.1f, 4000.0f);
        p.add_float("brush_hardness", "Dureza do pincel", 80.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("brush_opacity", "Opacidade do pincel", 100.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("stroke_length", "Duração do traço", 0.0f, 0.0f, 10.0f, kParamAnimatable, "s");
        p.typed_range(0.0f, 3600.0f);
        p.set_tip(kLength, "Zero guarda o traço inteiro desde o começo da camada.");
        p.add_float("brush_spacing", "Espaço entre toques", 0.001f, 0.001f, 1.0f, kParamAnimatable, "s");
        p.set_step(kSpacing, 0.01f);
        static const char* const kPaint[] = {"Nenhuma", "Opacidade", "Cor"};
        p.add_enum("paint_time", "Tinta muda no tempo", kPaint, 3, 0);
        static const char* const kBrush[] = {"Nenhuma", "Tamanho", "Dureza", "Tamanho e dureza"};
        p.add_enum("brush_time", "Pincel muda no tempo", kBrush, 4, 0);
        p.add_enum("paint_style", "Estilo da pintura", styles(), 3, 0);
    }
    void resolve_resources(EffectEval& e) const noexcept override {
        const Past past(e, specs_of<WriteOn>());
        const f64 fps = e.framesPerSecond > 0.0 ? e.framesPerSecond : 30.0;
        // Na miniatura do catálogo não há camada nem trilha: o pincel percorre
        // uma curva pronta (inteira na imagem parada, se desenhando na animada).
        const bool demo = !past.live();
        const f64 clock = e.time_frames();
        const f64 now = demo ? 48.0 : clock;
        const f64 head = demo && clock >= 1.0 ? 0.15 + 0.85 * std::min(std::fmod(clock, 60.0) / 45.0, 1.0) : 1.0;
        f64 start = demo ? 0.0 : std::min(past.start(), now);
        const f64 length = clampf(e.f(kLength), 0.0f, 3600.0f, 0.0f) * fps;
        if (length > 0.0) start = std::max(start, now - length);
        const f64 gap = clampf(e.f(kSpacing), 0.001f, 1.0f, 0.001f) * fps;
        // Um toque por quarto de quadro já desenha a curva entre keyframes.
        const f64 step = std::max({gap, 0.25, (now - start) / static_cast<f64>(kMaxDabs - 2)});
        // O toque só fica solto quando o espaço pedido passa de um quadro.
        const bool dots = gap > 1.0;
        const Vec2 size = plane_size(e);
        const u32 paint = std::min<u32>(e.e(kPaintTime), 2u), brush = std::min<u32>(e.e(kBrushTime), 3u);
        std::vector<Dab> dabs;
        const auto touch = [&](f64 t) {
            Dab d;
            if (demo) d.at = sample_curve(e, static_cast<f32>(std::clamp(head * t / now, 0.0, 1.0)));
            else {
                const Vec2 r = past.at(kPosition, t).as_vec2();
                d.at = Vec2{fin(r.x, 0.5f) * size.x, fin(r.y, 0.5f) * size.y};
            }
            const f64 when = [&](bool own) { return own ? t : now; }(brush == 1 || brush == 3);
            d.radius = 0.5f * past.f(kSize, when, 0.1f, 4000.0f, 12.0f);
            d.hard = past.f(kHardness, brush >= 2 ? t : now, 0.0f, 100.0f, 80.0f) * 0.01f;
            d.color = past.at(kColor, paint == 2 ? t : now).as_color();
            d.color.w = std::clamp(d.color.w, 0.0f, 1.0f) * past.f(kOpacity, paint == 1 ? t : now, 0.0f, 100.0f, 100.0f) * 0.01f;
            // Pincel parado não gasta toque.
            if (!dabs.empty() && dabs.size() > 1) {
                const Dab& a = dabs.back();
                const f32 moved = std::fabs(a.at.x - d.at.x) + std::fabs(a.at.y - d.at.y);
                if (moved < 0.05f && std::fabs(a.radius - d.radius) < 0.05f && a.color == d.color && a.hard == d.hard) return;
            }
            dabs.push_back(d);
        };
        // Os toques têm lugar fixo no tempo: o traço já feito não treme.
        for (f64 t = start; t < now; t += step) touch(t);
        touch(now);
        upload_dabs(e, dabs, dots, 0x57524954ull);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        return paint(ctx, e, input, std::min<u32>(e.e(kStyle), 2u), out);
    }
};

class PathStroke final : public DabEffect {
public:
    enum : u32 { kPath = 0, kMask, kAllMasks, kColor, kSize, kHardness, kOpacity, kStart, kEnd, kSpacing, kStyle };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.generate.path_stroke", "Traço no caminho", "Gerar", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("path_layer", "Camada do caminho");
        p.set_tip(kPath, "Sem camada escolhida, valem as máscaras desta. A máscara pode ficar em Nenhum só para guiar o traço.");
        p.add_int("mask", "Máscara", 1, 1, 32, 0);
        p.add_bool("all_masks", "Todas as máscaras", false);
        p.set_enabled_by(kMask, kAllMasks, 2);
        p.add_color("color", "Cor", Vec4{1.0f, 1.0f, 1.0f, 1.0f});
        p.add_float("brush_size", "Tamanho do pincel", 8.0f, 0.5f, 200.0f, kAnimPx, "px");
        p.typed_range(0.1f, 4000.0f);
        p.add_float("brush_hardness", "Dureza do pincel", 80.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("opacity", "Opacidade", 100.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("start", "Início", 0.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("end", "Fim", 100.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("spacing", "Espaçamento", 15.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.typed_range(0.0f, 1000.0f);
        p.add_enum("paint_style", "Estilo da pintura", styles(), 3, 0);
    }
    void resolve_resources(EffectEval& e) const noexcept override {
        std::vector<std::vector<Vec2>> lines;
        collect(e, lines);
        f64 total = 0.0;
        for (const auto& l : lines) total += length(l);
        std::vector<Dab> dabs;
        const f32 size = clampf(e.f(kSize), 0.1f, 4000.0f, 8.0f);
        const f32 spacing = clampf(e.f(kSpacing), 0.0f, 1000.0f, 15.0f) * 0.01f;
        const bool dots = spacing > 0.5f;
        f64 from = pct(e, kStart), to = pct(e, kEnd);
        if (from > to) std::swap(from, to);
        if (total > 1e-3 && to > from) {
            from *= total; to *= total;
            const f64 step = std::max(dots ? static_cast<f64>(spacing * size) : 0.0, total / static_cast<f64>(kMaxDabs - 64));
            Dab d;
            d.radius = 0.5f * size;
            d.hard = pct(e, kHardness);
            d.color = e.color(kColor);
            d.color.w = std::clamp(d.color.w, 0.0f, 1.0f) * pct(e, kOpacity);
            f64 base = 0.0;
            for (const auto& l : lines) {
                const f64 len = length(l);
                trace(l, std::max(from - base, 0.0), std::min(to - base, len), step, dots, d, dabs);
                base += len;
                if (dabs.size() >= kMaxDabs) break;
            }
        }
        upload_dabs(e, dabs, dots, 0x5354524bull);
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        return paint(ctx, e, input, std::min<u32>(e.e(kStyle), 2u), out);
    }

private:
    static f64 length(const std::vector<Vec2>& l) noexcept {
        f64 s = 0.0;
        for (usize i = 1; i < l.size(); ++i) s += std::hypot(static_cast<f64>(l[i].x - l[i - 1].x), static_cast<f64>(l[i].y - l[i - 1].y));
        return s;
    }
    static void collect(const EffectEval& e, std::vector<std::vector<Vec2>>& lines) {
        if (!e.layer) {
            std::vector<Vec2> l;
            for (u32 i = 0; i <= 96; ++i) l.push_back(sample_curve(e, static_cast<f32>(i) / 96.0f));
            lines.push_back(std::move(l));
            return;
        }
        const u64 guide = e.value(kPath).ref;
        if (guide && e.resources) {
            const std::vector<Vec4> pts = e.resources->repeat_path(e.layer, 512, 0.0f, guide);
            std::vector<Vec2> l;
            for (const Vec4& p : pts) l.push_back(Vec2{p.x, p.y});
            // Caminho fechado chega sem o último ponto: a ponta volta ao começo
            // quando o vão é do tamanho de um passo.
            if (l.size() > 2) {
                const f32 gap = std::hypot(l.back().x - l.front().x, l.back().y - l.front().y);
                const f32 step = std::hypot(l[1].x - l[0].x, l[1].y - l[0].y);
                if (gap < 1.6f * step + 0.5f) l.push_back(l.front());
            }
            if (l.size() > 1) lines.push_back(std::move(l));
            return;
        }
        const auto& masks = e.layer->masks;
        const u32 wanted = static_cast<u32>(std::max(1, e.value(kMask).as_int())) - 1;
        for (u32 i = 0; i < masks.size(); ++i) {
            if (!e.b(kAllMasks) && i != wanted) continue;
            std::vector<MaskPoint> points;
            std::vector<Vec4> edges;
            mask::evaluate_path(masks[i], e.time_frames(), points);
            mask::flatten(points, masks[i].closed, 0.25f, {}, edges);
            std::vector<Vec2> l;
            for (const Vec4& s : edges) l.push_back(Vec2{s.x, s.y});
            if (!edges.empty()) l.push_back(Vec2{edges.back().z, edges.back().w});
            if (l.size() > 1) lines.push_back(std::move(l));
        }
    }
    /// Percorre [from, to] da linha: um toque a cada `step` e, no traço cheio,
    /// também em cada vértice dela (as quinas não arredondam).
    static void trace(const std::vector<Vec2>& l, f64 from, f64 to, f64 step, bool dots, Dab d, std::vector<Dab>& out) {
        if (!(to > from)) return;
        f64 at = 0.0, next = from;
        bool first = true;
        const auto put = [&](Vec2 p) {
            if (out.size() >= kMaxDabs) return;
            d.at = p;
            d.joined = !first;
            first = false;
            out.push_back(d);
        };
        for (usize i = 1; i < l.size(); ++i) {
            const Vec2 a = l[i - 1], b = l[i];
            const f64 len = std::hypot(static_cast<f64>(b.x - a.x), static_cast<f64>(b.y - a.y));
            const auto point = [&](f64 s) {
                const f32 t = len > 1e-9 ? static_cast<f32>((s - at) / len) : 0.0f;
                return Vec2{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
            };
            while (next <= std::min(at + len, to)) { put(point(next)); next += step; }
            at += len;
            if (at >= to) { if (!dots) put(point(to)); return; }
        }
        if (!dots) put(l.back());
    }
};

// =============================================================================
// Contornos luminosos
// =============================================================================
class ContourLights final : public Effect {
public:
    enum : u32 { kLayer = 0, kStretch, kInvert, kChannel, kThreshold, kPreBlur, kShortest, kSegments, kLength,
                 kDistribution, kShorter, kRotation, kSpeed, kRandom, kSeed, kBlend, kColor, kWidth, kHardness,
                 kStartOpacity, kMidOpacity, kMidPosition, kEndOpacity };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.light.contour_lights", "Contornos luminosos", "Luz", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_layer_ref("input_layer", "Camada do contorno");
        p.set_tip(kLayer, "Sem camada escolhida, o contorno sai desta mesma.");
        p.add_bool("stretch", "Esticar para caber", true);
        p.add_bool("invert", "Inverter entrada", false);
        static const char* const kChannels[] = {"Alfa", "Intensidade", "Vermelho", "Verde", "Azul"};
        p.add_enum("channel", "Canal", kChannels, 5, 1);   // vídeo e foto não têm alfa: pelo alfa não apareceria nada
        p.add_float("threshold", "Limiar", 50.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("pre_blur", "Desfoque prévio", 0.0f, 0.0f, 100.0f, kAnimPx, "px");
        p.typed_range(0.0f, 500.0f);
        p.add_float("shortest", "Menor contorno", 20.0f, 0.0f, 1000.0f, kAnimPx, "px");
        p.typed_range(0.0f, 20000.0f);
        p.add_int("segments", "Segmentos", 3, 1, 100);
        p.add_float("length", "Comprimento", 60.0f, 0.0f, 100.0f, kAnimPct, "%");
        static const char* const kSpread[] = {"Agrupados", "Por igual"};
        p.add_enum("distribution", "Distribuição", kSpread, 2, 1);
        static const char* const kLess[] = {"O mesmo número", "Menos segmentos"};
        p.add_enum("shorter", "Contornos menores têm", kLess, 2, 0);
        p.add_angle("rotation", "Rotação", 0.0f);
        p.add_float("speed", "Velocidade", 0.0f, -720.0f, 720.0f, kParamAnimatable, "°/s");
        p.typed_range(-36000.0f, 36000.0f);
        p.add_bool("random_phase", "Fase aleatória", false);
        p.add_int("seed", "Semente", 1, 0, 10000);
        p.set_enabled_by(kSeed, kRandom, 1);
        static const char* const kModes[] = {"Sobre a camada", "Só o traço", "Atrás da camada", "Máscara da camada"};
        p.add_enum("blend_mode", "Composição", kModes, 4, 0);
        p.add_color("color", "Cor", Vec4{1.0f, 0.85f, 0.05f, 1.0f});
        p.add_float("width", "Espessura", 6.0f, 0.5f, 100.0f, kAnimPx, "px");
        p.typed_range(0.1f, 400.0f);
        p.add_float("hardness", "Dureza", 50.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("start_opacity", "Opacidade no início", 0.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("mid_opacity", "Opacidade no meio", 60.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("mid_position", "Posição do meio", 50.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("end_opacity", "Opacidade no fim", 100.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_section_range("contours", "Contornos", kLayer, kShortest);
        p.add_section_range("segments_group", "Segmentos", kSegments, kSeed);
        p.add_section_range("rendering", "Traço", kBlend, kEndOpacity);
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        for (const ShaderId id : {ShaderId::effects_ae_contour_field_frag, ShaderId::effects_ae_contour_link_frag,
                                  ShaderId::effects_ae_contour_jump_frag, ShaderId::effects_ae_contour_draw_frag,
                                  ShaderId::effects_gaussian_blur_frag, ShaderId::effects_downsample_frag})
            out.push_back(PipelineKey::fullscreen(id, work));
    }
    i32 input_layer_param() const noexcept override { return static_cast<i32>(kLayer); }
    bool needs_full_input() const noexcept override { return true; }
    bool is_identity(const EffectEval& e) const noexcept override {
        const u32 mode = e.e(kBlend);
        return (mode == 0 || mode == 2) && (pct(e, kLength) < 1e-4f
            || std::max({pct(e, kStartOpacity), pct(e, kMidOpacity), pct(e, kEndOpacity)}) < 1e-4f);
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kChannel] = ParamValue::scalar(1.0f);
        v[kPreBlur] = ParamValue::scalar(5.0f);
        v[kWidth] = ParamValue::scalar(4.0f);
        v[kSpeed] = ParamValue::scalar(120.0f);
        v[kStartOpacity] = ParamValue::scalar(20.0f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32 margin, LayerImage& out) const override {
        const u64 ref = e.value(kLayer).ref;
        const LayerImage* other = ref ? ctx.layer_input(ref) : nullptr;
        if (ref && !other) { out = input; return OkStatus; }
        LayerImage source = other ? *other : input;
        // O contorno mora no plano desta camada: a outra é esticada (ou
        // centrada 1:1) sobre a caixa dela.
        Rect plane = input.region;
        if (other) {
            const Vec2 s = layer_size(e, input), o = plane_origin(input);
            if (e.b(kStretch)) plane = Rect{o.x, o.y, s.x, s.y};
            else plane = Rect{o.x + 0.5f * (s.x - source.region.w), o.y + 0.5f * (s.y - source.region.h), source.region.w, source.region.h};
        }
        const f32 pw = std::max(plane.w, 1.0f), ph = std::max(plane.h, 1.0f);
        const f32 quality = std::clamp(ctx.resources().effect_quality(), 0.25f, 1.0f);
        const f32 side = quality >= 0.75f ? 448.0f : quality >= 0.5f ? 352.0f : 256.0f;
        const f32 texels = std::max({static_cast<f32>(source.width), static_cast<f32>(source.height), 8.0f});
        const f32 cell = std::max(std::max(pw, ph) / std::min(side, texels), 1e-3f);
        const u32 gw = std::clamp<u32>(static_cast<u32>(std::ceil(pw / cell)) + 3u, 5u, 512u);
        const u32 gh = std::clamp<u32>(static_cast<u32>(std::ceil(ph / cell)) + 3u, 5u, 512u);
        const Vec2 cellPx{pw / static_cast<f32>(gw - 3), ph / static_cast<f32>(gh - 3)};

        // A grade é mais grossa que a imagem: sem o borrão de meia célula o
        // contorno serrilha.
        const f32 toSource = source.region.w / pw;
        const f32 sigma = std::max(0.5f * clampf(e.f(kPreBlur), 0.0f, 500.0f, 0.0f), 0.45f * cellPx.x) * toSource;
        if (sigma * source.texel_scale_x() > 0.3f) {
            BlurRequest r;
            r.sigmaX = r.sigmaY = sigma;
            r.repeatEdges = true;
            r.outRegion = source.region;
            r.label = "ae-contorno-borrao";
            r.maxSigmaTexels = 4.0f;
            LayerImage soft;
            if (const Status s = build_gaussian(ctx, source, r, soft); !s.ok()) return s;
            source = soft;
        }

        AeUniforms u = ae_uniforms(e, input);
        u.p[0] = Vec4{static_cast<f32>(gw), static_cast<f32>(gh), 0, 0};
        const auto pass = [&](const char* name, ShaderId id, f32 op, u32 w, u32 h, FGTexture a, FGTexture b, FGTexture& to,
                              CommonSampler sampler = CommonSampler::NearestClamp) -> bool {
            u.p[11].w = op;
            const FGTexture t = ctx.texture(name, w, h);
            const PassTexture tex[2] = {PassTexture{a, {}, sampler}, PassTexture{b, {}, CommonSampler::NearestClamp}};
            if (ctx.fullscreen_pass(name, PassStage::Effects, t, id, tex, b.valid() ? 2u : 1u, &u, sizeof(u)) == kInvalidIndex)
                return false;
            to = t;
            return true;
        };
        constexpr ShaderId kField = ShaderId::effects_ae_contour_field_frag, kLink = ShaderId::effects_ae_contour_link_frag,
                           kJump = ShaderId::effects_ae_contour_jump_frag;
        const Status failed = Errc::PipelineCompileFailed;
        FGTexture field, ends, link, lead, rank, arc, near, top;
        u.p[1] = Vec4{en(e, kChannel, 5), pct(e, kThreshold), flag(e.b(kInvert)), 0};
        if (!pass("ae-contorno-campo", kField, 0, gw, gh, source.texture, {}, field, CommonSampler::LinearClamp)) return failed;
        if (!pass("ae-contorno-pontas", kLink, 0, gw * 2, gh, field, {}, ends)) return failed;
        if (!pass("ae-contorno-ligacao", kLink, 1, gw * 2, gh, field, {}, link)) return failed;
        u.p[1] = Vec4{cellPx.x, cellPx.y, 0, 0};
        const u32 jumps = std::max(gw, gh) > 300 ? 7u : 6u;   // 4^7 = 16384 segmentos numa volta
        lead = link;
        for (u32 i = 0; i < jumps; ++i) if (!pass("ae-contorno-lider", kJump, 0, gw * 2, gh, lead, {}, lead)) return failed;
        if (!pass("ae-contorno-corte", kJump, 1, gw * 2, gh, link, lead, rank)) return failed;
        if (!pass("ae-contorno-medida", kJump, 2, gw * 2, gh, rank, ends, rank)) return failed;
        for (u32 i = 0; i < jumps; ++i) if (!pass("ae-contorno-soma", kJump, 3, gw * 2, gh, rank, {}, rank)) return failed;
        if (!pass("ae-contorno-arco", kJump, 4, gw * 2, gh, rank, lead, arc)) return failed;
        if (!pass("ae-contorno-semente", kJump, 5, gw, gh, ends, ends, near)) return failed;
        const f32 width = clampf(e.f(kWidth), 0.1f, 400.0f, 6.0f);
        const f32 reach = 0.5f * width / std::min(cellPx.x, cellPx.y) + 1.5f;
        u32 step = 1;
        while (static_cast<f32>(step) * 2.0f - 1.0f < reach && step < 256) step <<= 1;
        for (; step; step >>= 1) {
            u.p[1].z = static_cast<f32>(step);
            if (!pass("ae-contorno-inundacao", kJump, 6, gw, gh, near, ends, near)) return failed;
        }
        const bool fewer = e.e(kShorter) == 1;
        if (fewer) {
            if (!pass("ae-contorno-linhas", kJump, 7, 1, gh, arc, {}, top)) return failed;
            if (!pass("ae-contorno-maior", kJump, 8, 1, 1, top, {}, top)) return failed;
        }

        // Só a camada: o traço passa metade da espessura para fora da caixa.
        const u32 mode = std::min<u32>(e.e(kBlend), 3u);
        const Rect region = mode == 3 ? input.region : grown_region(e, input, 0.5f * width + 1.0f, margin);
        AeUniforms d = ae_uniforms(e, input, region);
        const Vec2 o = plane_origin(input);
        const Vec4 color = e.color(kColor);
        const f64 turn = (fin(e.f(kRotation), 0.0f) + fin(e.f(kSpeed), 0.0f) * seconds(e)) / 360.0;
        d.p[0] = Vec4{static_cast<f32>(gw), static_cast<f32>(gh), cellPx.x, cellPx.y};
        d.p[1] = Vec4{clampf(e.f(kSegments), 1.0f, 100.0f, 3.0f), pct(e, kLength), static_cast<f32>(turn - std::floor(turn)),
                      e.b(kRandom) ? clampf(e.f(kSeed), 0.0f, 10000.0f, 1.0f) : -1.0f};
        d.p[2] = Vec4{flag(e.e(kDistribution) == 0), flag(fewer), width, pct(e, kHardness)};
        d.p[3] = Vec4{pct(e, kStartOpacity), pct(e, kMidOpacity), pct(e, kEndOpacity), pct(e, kMidPosition)};
        // Sem alfa, a borda do quadro não é contorno da imagem.
        d.p[4] = Vec4{static_cast<f32>(mode), clampf(e.f(kShortest), 0.0f, 20000.0f, 20.0f), flag(e.e(kChannel) != 0), 0};
        d.p[5] = Vec4{plane.x - o.x, plane.y - o.y, 0, 0};
        d.c[0] = color;
        u32 w = input.width, h = input.height;
        const bool same = region.x == input.region.x && region.y == input.region.y && region.w == input.region.w && region.h == input.region.h;
        if (!same) ctx.region_size(region, input.texel_scale_x(), w, h);
        if (!w || !h) return Errc::InvalidArgument;
        out = same ? input : LayerImage{};
        out.region = region;
        out.width = w;
        out.height = h;
        out.texture = ctx.texture("ae-contorno", w, h);
        const PassTexture tex[5] = {PassTexture{input.texture, {}, CommonSampler::LinearBorder},
                                    PassTexture{near, {}, CommonSampler::NearestClamp}, PassTexture{ends, {}, CommonSampler::NearestClamp},
                                    PassTexture{arc, {}, CommonSampler::NearestClamp},
                                    PassTexture{fewer ? top : arc, {}, CommonSampler::NearestClamp}};
        return ctx.fullscreen_pass("ae-contorno", PassStage::Effects, out.texture, ShaderId::effects_ae_contour_draw_frag, tex, 5,
                                   &d, sizeof(d)) == kInvalidIndex ? failed : OkStatus;
    }
};

// =============================================================================
// Rabisco
// =============================================================================
class Scribble final : public Effect {
public:
    enum : u32 { kColor = 0, kOpacity, kAngle, kWidth, kCurviness, kCurveVariation, kSpacing, kSpacingVariation,
                 kOverlap, kOverlapVariation, kStart, kEnd, kWiggle, kWiggles, kSeed, kComposite };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.generate.scribble", "Rabisco", "Gerar", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_color("color", "Cor", Vec4{1.0f, 1.0f, 1.0f, 1.0f});
        p.add_float("opacity", "Opacidade", 100.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_angle("angle", "Ângulo", -30.0f);
        p.add_float("stroke_width", "Espessura do traço", 4.0f, 0.1f, 50.0f, kAnimPx, "px");
        p.typed_range(0.1f, 500.0f);
        p.add_float("curviness", "Curvas", 5.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("curviness_variation", "Variação das curvas", 15.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("spacing", "Espaçamento", 10.0f, 1.0f, 100.0f, kAnimPx, "px");
        p.typed_range(1.0f, 1000.0f);
        p.add_float("spacing_variation", "Variação do espaçamento", 15.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("path_overlap", "Avanço na borda", 0.0f, -50.0f, 50.0f, kAnimPx, "px");
        p.typed_range(-500.0f, 500.0f);
        p.add_float("path_overlap_variation", "Variação do avanço", 5.0f, 0.0f, 50.0f, kAnimPx, "px");
        p.typed_range(0.0f, 500.0f);
        p.add_float("start", "Início", 0.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_float("end", "Fim", 100.0f, 0.0f, 100.0f, kAnimPct, "%");
        static const char* const kWiggleTypes[] = {"Parado", "Em saltos", "Suave"};
        p.add_enum("wiggle_type", "Tremor", kWiggleTypes, 3, 1);
        p.add_float("wiggles_per_second", "Tremores por segundo", 5.0f, 0.0f, 30.0f, kParamAnimatable);
        p.set_enabled_by(kWiggles, kWiggle, 6);
        p.add_int("seed", "Semente", 1, 0, 10000);
        static const char* const kModes[] = {"Sobre a imagem", "Só o rabisco", "Revelar a imagem"};
        p.add_enum("composite", "Composição", kModes, 3, 0);
        p.add_section_range("stroke", "Opções do traço", kWidth, kOverlapVariation);
        p.add_section_range("wiggle", "Tremor", kWiggle, kSeed);
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_ae_scribble_frag, work));
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        return e.e(kComposite) == 0 && (pct(e, kOpacity) < 1e-4f || pct(e, kEnd) <= pct(e, kStart));
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kComposite] = ParamValue::scalar(2.0f);
        v[kSpacing] = ParamValue::scalar(8.0f);
        v[kWidth] = ParamValue::scalar(5.0f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, input);
        const f32 seed = clampf(e.f(kSeed), 0.0f, 10000.0f, 1.0f) * 131.0f;
        const u32 wiggle = std::min<u32>(e.e(kWiggle), 2u);
        const f64 beat = wiggle ? seconds(e) * clampf(e.f(kWiggles), 0.0f, 120.0f, 5.0f) : 0.0;
        const f64 whole = std::floor(beat);
        const f32 a = seed + static_cast<f32>(std::fmod(whole, 65536.0));
        const f32 t = wiggle == 2 ? static_cast<f32>(beat - whole) : 0.0f;
        u.p[0] = Vec4{fin(e.f(kAngle), -30.0f) * kDeg, clampf(e.f(kWidth), 0.1f, 500.0f, 4.0f), clampf(e.f(kSpacing), 1.0f, 1000.0f, 10.0f),
                      pct(e, kSpacingVariation)};
        u.p[1] = Vec4{pct(e, kCurviness), pct(e, kCurveVariation), clampf(e.f(kOverlap), -500.0f, 500.0f, 0.0f),
                      clampf(e.f(kOverlapVariation), 0.0f, 500.0f, 5.0f)};
        u.p[2] = Vec4{pct(e, kStart), pct(e, kEnd), a, a + 1.0f};
        u.p[3] = Vec4{t * t * (3.0f - 2.0f * t), pct(e, kOpacity), en(e, kComposite, 3), 0};
        u.c[0] = e.color(kColor);
        return ae_pass(ctx, input, u, ShaderId::effects_ae_scribble_frag, "ae-rabisco", CommonSampler::LinearBorder, out);
    }
};

// =============================================================================
// Fluxo em redemoinho
// =============================================================================
class CurlFlow final : public Effect {
public:
    enum : u32 { kAmount = 0, kScale, kSwirl, kEvolution, kSpeed, kDetail, kSmoothness, kOffset, kDirection, kDrift,
                 kStreak, kSource, kSamples, kMirror, kSeed, kView };
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{"aurea.distort.curl_flow", "Fluxo em redemoinho", "Distorcer", EffectClass::Neighborhood};
        return i;
    }
    void declare_parameters(ParameterRegistry& p) const override {
        p.add_float("amount", "Intensidade", 60.0f, 0.0f, 500.0f, kAnimPx, "px");
        p.typed_range(-5000.0f, 5000.0f);
        p.add_float("scale", "Escala", 200.0f, 10.0f, 1000.0f, kAnimPx, "px");
        p.typed_range(4.0f, 10000.0f);
        p.add_float("swirl", "Redemoinho", 100.0f, -100.0f, 100.0f, kAnimPct, "%");
        p.add_angle("evolution", "Evolução", 0.0f);
        p.add_float("turbulence_speed", "Velocidade da turbulência", 0.0f, -720.0f, 720.0f, kParamAnimatable, "°/s");
        p.typed_range(-36000.0f, 36000.0f);
        p.add_int("detail", "Detalhe", 2, 1, 4);
        p.add_float("roughness", "Aspereza", 45.0f, 0.0f, 100.0f, kAnimPct, "%");
        p.add_point2("offset", "Deslocamento do ruído", Vec2{0.0f, 0.0f}, -2.0f, 2.0f, kAnimRel);
        p.typed_range(-20.0f, 20.0f);
        p.add_angle("direction", "Direção", 0.0f);
        p.add_float("drift", "Deriva", 0.0f, 0.0f, 500.0f, kAnimPx, "px");
        p.typed_range(-5000.0f, 5000.0f);
        p.add_float("streak", "Rastro", 0.0f, 0.0f, 100.0f, kAnimPct, "%");
        static const char* const kSources[] = {"Ruído gerado", "Brilho da camada"};
        p.add_enum("source", "Origem do fluxo", kSources, 2, 0);
        p.add_int("samples", "Passos", 8, 2, 16);
        p.add_bool("mirror", "Espelhar nas bordas", true);
        p.add_int("seed", "Semente", 1, 0, 10000);
        static const char* const kViews[] = {"Imagem", "Fluxo"};
        p.add_enum("view", "Ver", kViews, 2, 0);
        p.add_section("flow", "Fluxo", {kSwirl, kEvolution, kSpeed, kDetail, kSmoothness, kOffset});
        p.add_section("options", "Opções do fluxo", {kDirection, kDrift, kStreak, kSource, kSamples, kMirror, kSeed, kView},
                      kInvalidIndex, false);
    }
    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const override {
        out.push_back(PipelineKey::fullscreen(ShaderId::effects_ae_curl_flow_frag, work));
    }
    bool needs_full_input() const noexcept override { return true; }
    f32 input_margin(const EffectEval& e) const noexcept override {
        return 2.0f * std::fabs(clampf(e.f(kAmount), -5000.0f, 5000.0f, 60.0f)) + std::fabs(clampf(e.f(kDrift), -5000.0f, 5000.0f, 0.0f));
    }
    bool is_identity(const EffectEval& e) const noexcept override {
        return e.e(kView) == 0 && std::fabs(clampf(e.f(kAmount), -5000.0f, 5000.0f, 60.0f)) < 0.01f
            && std::fabs(clampf(e.f(kDrift), -5000.0f, 5000.0f, 0.0f)) < 0.01f;
    }
    bool demo_values(EffectInstance&, std::vector<ParamValue>& v) const noexcept override {
        v[kAmount] = ParamValue::scalar(28.0f);
        v[kScale] = ParamValue::scalar(70.0f);
        v[kSpeed] = ParamValue::scalar(90.0f);
        return true;
    }
    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& input, f32, LayerImage& out) const override {
        AeUniforms u = ae_uniforms(e, input);
        const f32 quality = std::clamp(ctx.resources().effect_quality(), 0.25f, 1.0f);
        const f32 steps = std::max(2.0f, std::round(clampf(e.f(kSamples), 2.0f, 16.0f, 8.0f) * (quality < 0.5f ? 0.6f : 1.0f)));
        const f32 dir = fin(e.f(kDirection), 0.0f) * kDeg, drift = clampf(e.f(kDrift), -5000.0f, 5000.0f, 0.0f) / steps;
        const f64 turn = (fin(e.f(kEvolution), 0.0f) + fin(e.f(kSpeed), 0.0f) * seconds(e)) * 0.01745329252;
        const Vec2 size = layer_size(e, input), off = e.p2(kOffset);
        u.p[0] = Vec4{clampf(e.f(kAmount), -5000.0f, 5000.0f, 60.0f) / steps, steps, 1.0f / clampf(e.f(kScale), 4.0f, 10000.0f, 200.0f),
                      static_cast<f32>(std::fmod(turn, 1.0e5))};
        u.p[1] = Vec4{pct(e, kSwirl, -1.0f), clampf(e.f(kDetail), 1.0f, 4.0f, 2.0f), pct(e, kSmoothness), pct(e, kStreak)};
        u.p[2] = Vec4{en(e, kSource, 2), flag(e.b(kMirror)), en(e, kView, 2), clampf(e.f(kSeed), 0.0f, 10000.0f, 1.0f)};
        u.p[3] = Vec4{fin(off.x, 0.0f) * size.x, fin(off.y, 0.0f) * size.y, std::sin(dir) * drift, -std::cos(dir) * drift};
        return ae_pass(ctx, input, u, ShaderId::effects_ae_curl_flow_frag, "ae-fluxo", CommonSampler::LinearBorder, out);
    }
};

} // namespace

void register_paint(EffectRegistry& r) {
    (void)r.add(std::make_unique<RadioWaves>());
    (void)r.add(std::make_unique<ContourLights>());
    (void)r.add(std::make_unique<Scribble>());
    (void)r.add(std::make_unique<WriteOn>());
    (void)r.add(std::make_unique<PathStroke>());
    (void)r.add(std::make_unique<CurlFlow>());
}

} // namespace aurea::builtin::ae26
