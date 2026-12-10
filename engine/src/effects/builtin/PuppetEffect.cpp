// =============================================================================
//  Aurea / effects / builtin / PuppetEffect.cpp
//
//  Fantoche (`aurea.distort.puppet`, Puppet Pin do AE). Os pinos são
//  parâmetros ocultos (effects/Puppet.hpp) em FRAÇÃO do tamanho da camada —
//  a mesma deformação em qualquer resolução de trabalho. No planejamento a
//  malha é resolvida (ARAP) e vai para a GPU como textura de dado: um texel
//  RGBA32F por vértice de triângulo, (x, y) deformado e (x, y) de repouso em
//  px da camada; o vértice lê com texelFetch e o fragmento amostra a camada.
// =============================================================================
#include "BuiltinEffects.hpp"
#include "aurea/effects/Puppet.hpp"
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace aurea {
namespace builtin {
namespace {

struct PuppetUniforms {
    Vec4 region;        ///< saída (px da camada)
    Vec4 inputRegion;   ///< entrada (px da camada)
    Vec4 info;          ///< x = largura da textura de dado
};

/// Pinos ligados (px da camada) a partir dos valores avaliados (sem a camada
/// dona: prévia do catálogo). Com a camada, `rig_pins` (Puppet.hpp).
std::vector<puppet::Pin> pins_of(const EffectEval& e, f32 w, f32 h) {
    std::vector<puppet::Pin> pins;
    if (e.count < puppet::kLegacyParamCount) return pins;
    for (u32 i = 0; i < puppet::kMaxPins; ++i) {
        if (puppet::pin_pos(i) >= e.count || !e.b(puppet::pin_on(i))) continue;
        const Vec2 r = e.p2(puppet::pin_rest(i)), p = e.p2(puppet::pin_pos(i));
        puppet::Pin pin;
        pin.rest = Vec2{r.x * w, r.y * h};
        pin.pos = Vec2{p.x * w, p.y * h};
        pins.push_back(pin);
    }
    return pins;
}

/// Mundo 2D da camada para o balanço (EffectResources::host_world_2d).
struct WorldHook {
    EffectResources* resources = nullptr;
    const Layer* layer = nullptr;
};
bool world_of(void* user, f64 compTime, f32 m[6]) {
    const WorldHook& w = *static_cast<const WorldHook*>(user);
    Mat4 mat;
    if (!w.resources || !w.layer || !w.resources->host_world_2d(w.layer, compTime, mat)) return false;
    m[0] = mat.col[0].x; m[1] = mat.col[0].y; m[2] = mat.col[1].x; m[3] = mat.col[1].y; m[4] = mat.col[3].x; m[5] = mat.col[3].y;
    return true;
}

/// Ids estáveis dos parâmetros (o registro guarda o ponteiro).
struct PuppetIds {
    char pin[puppet::kMaxPins][3][16];
    char extra[puppet::kMaxPins][3][20];
    char outline[puppet::kOutline][16];
    char chain[puppet::kMaxChains][puppet::kChainFields][24];
    char rig[puppet::kMaxRigParams][2][16];
};
PuppetIds& puppet_ids() {
    static PuppetIds ids = [] {
        PuppetIds d{};
        for (u32 i = 0; i < puppet::kMaxPins; ++i) {
            std::snprintf(d.pin[i][0], 16, "pin%u_on", i);
            std::snprintf(d.pin[i][1], 16, "pin%u_rest", i);
            std::snprintf(d.pin[i][2], 16, "pin%u", i);
            std::snprintf(d.extra[i][0], 20, "pin%u_type", i);
            std::snprintf(d.extra[i][1], 20, "pin%u_angle", i);
            std::snprintf(d.extra[i][2], 20, "pin%u_shape", i);
        }
        for (u32 r = 0; r < puppet::kOutline; ++r) std::snprintf(d.outline[r], 16, "outline%u", r);
        static const char* const fields[puppet::kChainFields] = {
            "on", "count", "pins_a", "pins_b", "stiffness", "damping", "gravity", "wind", "speed", "strength",
            "wave", "tip_weight", "randomness", "seed", "auto", "lock_root", "preset"};
        for (u32 c = 0; c < puppet::kMaxChains; ++c)
            for (u32 f = 0; f < puppet::kChainFields; ++f) std::snprintf(d.chain[c][f], 24, "sway%u_%s", c, fields[f]);
        for (u32 p = 0; p < puppet::kMaxRigParams; ++p) {
            std::snprintf(d.rig[p][0], 16, "param%u", p);
            std::snprintf(d.rig[p][1], 16, "param%u_range", p);
        }
        return d;
    }();
    return ids;
}

class PuppetEffect final : public Effect {
public:
    const EffectInfo& info() const noexcept override {
        static const EffectInfo i{puppet::kPuppetKey, "Puppet", "Distort", EffectClass::Domain};
        return i;
    }

    void declare_parameters(ParameterRegistry& p) const override {
        PuppetIds& ids = puppet_ids();
        p.add_int("triangles", "Triângulos", 300, 20, 1500, kParamNone);
        p.add_float("expansion", "Expansão", 3.0f, 0.0f, 100.0f, kParamNone, "px");
        p.add_float("rigidity", "Rigidez", 0.0f, 0.0f, 100.0f, kParamAnimatable, "%");
        auto pin = [&](u32 i) {
            p.add_bool(ids.pin[i][0], "Pino", false, kParamHidden);
            p.add_point2(ids.pin[i][1], "Pino (repouso)", Vec2{0.5f, 0.5f}, -50.0f, 50.0f, kParamHidden);
            p.add_point2(ids.pin[i][2], "Pino (posição)", Vec2{0.5f, 0.5f}, -50.0f, 50.0f, kParamAnimatable | kParamHidden);
        };
        for (u32 i = 0; i < puppet::kBasePins; ++i) pin(i);
        // Contorno (Puppet.hpp): uma linha da grade por parâmetro, 24 bits.
        for (u32 r = 0; r < puppet::kOutline; ++r)
            p.add_float(ids.outline[r], "Contorno", 0.0f, 0.0f, 16777215.0f, kParamHidden);
        // 1.1.6 — tudo daqui para baixo é novo e fica NO FIM (projeto antigo
        // abre com os padrões): pinos 16..31, tipo de cada pino, balanço e
        // parâmetros do rig.
        for (u32 i = puppet::kBasePins; i < puppet::kMaxPins; ++i) pin(i);
        for (u32 i = 0; i < puppet::kMaxPins; ++i) {
            p.add_int(ids.extra[i][0], "Tipo do pino", 0, 0, static_cast<i32>(puppet::kPinTypeCount - 1), kParamHidden);
            p.add_float(ids.extra[i][1], "Ângulo do pino", 0.0f, -720.0f, 720.0f, kParamAnimatable | kParamHidden, "°");
            p.add_point2(ids.extra[i][2], "Região do pino", Vec2{50.0f, puppet::kDefaultPinRadius}, -100.0f, 100.0f, kParamHidden);
        }
        const puppet::SwayParams d = puppet::sway_preset(puppet::kPresetMedium);
        for (u32 c = 0; c < puppet::kMaxChains; ++c) {
            const auto* f = ids.chain[c];
            p.add_bool(f[puppet::kChainOn], "Balanço", false, kParamHidden);
            p.add_int(f[puppet::kChainCount], "Pinos do balanço", 0, 0, static_cast<i32>(puppet::kMaxChainPins), kParamHidden);
            p.add_float(f[puppet::kChainPinsA], "Pinos do balanço (1-4)", 0.0f, 0.0f, 1048575.0f, kParamHidden);
            p.add_float(f[puppet::kChainPinsB], "Pinos do balanço (5-8)", 0.0f, 0.0f, 1048575.0f, kParamHidden);
            p.add_float(f[puppet::kChainStiffness], "Rigidez", d.stiffness, 0.0f, 100.0f, kParamHidden);
            p.add_float(f[puppet::kChainDamping], "Amortecimento", d.damping, 0.0f, 100.0f, kParamHidden);
            p.add_float(f[puppet::kChainGravity], "Gravidade", d.gravity, -100.0f, 100.0f, kParamHidden);
            p.add_float(f[puppet::kChainWind], "Vento", d.wind, -100.0f, 100.0f, kParamHidden);
            p.add_float(f[puppet::kChainSpeed], "Velocidade", d.speed, 10.0f, 400.0f, kParamHidden, "%");
            p.add_float(f[puppet::kChainStrength], "Força", d.strength, 0.0f, 200.0f, kParamHidden, "%");
            p.add_float(f[puppet::kChainWave], "Onda", d.wave, 0.0f, 100.0f, kParamHidden);
            p.add_float(f[puppet::kChainTipWeight], "Peso da ponta", d.tipWeight, 0.0f, 100.0f, kParamHidden);
            p.add_float(f[puppet::kChainRandomness], "Aleatoriedade", d.randomness, 0.0f, 100.0f, kParamHidden);
            p.add_int(f[puppet::kChainSeed], "Semente", static_cast<i32>(d.seed), 0, 9999, kParamHidden);
            p.add_bool(f[puppet::kChainAuto], "Balanço automático", d.autoSway, kParamHidden);
            p.add_bool(f[puppet::kChainLockRoot], "Travar raiz", d.lockRoot, kParamHidden);
            p.add_int(f[puppet::kChainPreset], "Predefinição", static_cast<i32>(puppet::kPresetMedium), 0,
                      static_cast<i32>(puppet::kPresetCount - 1), kParamHidden);
        }
        for (u32 r = 0; r < puppet::kMaxRigParams; ++r) {
            p.add_float(ids.rig[r][0], "Parâmetro", 0.0f, -1.0f, 1.0f, kParamAnimatable | kParamHidden);
            p.add_int(ids.rig[r][1], "Faixa do parâmetro", 0, 0, 1, kParamHidden);
        }
    }

    void pipelines(std::vector<PipelineKey>& out, SurfaceFormat f) const override {
        out.push_back(PipelineKey::graphics(ShaderId::effects_puppet_vert, ShaderId::effects_puppet_frag, f));
        // Pinos de sobreposição: os triângulos da frente por cima (mistura normal).
        out.push_back(PipelineKey::graphics(ShaderId::effects_puppet_vert, ShaderId::effects_puppet_frag, f, true,
                                            BlendMode::Normal));
    }

    bool needs_full_input() const noexcept override { return true; }

    bool demo_values(EffectInstance& instance, std::vector<ParamValue>& values) const noexcept override {
        (void)instance;
        if (values.size() < puppet::kLegacyParamCount) return false;
        // Prévia do catálogo: dois pinos parados embaixo e um no alto puxado.
        const Vec2 rest[3] = {{0.25f, 0.85f}, {0.75f, 0.85f}, {0.5f, 0.2f}};
        const Vec2 pos[3] = {{0.25f, 0.85f}, {0.75f, 0.85f}, {0.78f, 0.12f}};
        for (u32 i = 0; i < 3; ++i) {
            values[puppet::pin_on(i)].v[0] = 1.0f;
            values[puppet::pin_rest(i)].v[0] = rest[i].x; values[puppet::pin_rest(i)].v[1] = rest[i].y;
            values[puppet::pin_pos(i)].v[0] = pos[i].x; values[puppet::pin_pos(i)].v[1] = pos[i].y;
        }
        return true;
    }

    bool is_identity(const EffectEval& e) const noexcept override {
        if (e.count < puppet::kLegacyParamCount) return true;
        for (u32 i = 0; i < puppet::kMaxPins; ++i) {
            if (puppet::pin_pos(i) >= e.count || !e.b(puppet::pin_on(i))) continue;
            const Vec2 r = e.p2(puppet::pin_rest(i)), p = e.p2(puppet::pin_pos(i));
            if (std::fabs(r.x - p.x) > 1e-6f || std::fabs(r.y - p.y) > 1e-6f) return false;
            if (puppet::pin_angle(i) < e.count && e.f(puppet::pin_angle(i)) != 0.0f) return false;
        }
        if (e.count >= puppet::kParamCount) {
            // Balanço ligado (mexe sozinho) ou parâmetro do rig fora do zero.
            for (u32 c = 0; c < puppet::kMaxChains; ++c)
                if (e.b(puppet::chain_param(c, puppet::kChainOn)) && e.f(puppet::chain_param(c, puppet::kChainCount)) >= 2.0f) return false;
            for (u32 r = 0; r < puppet::kMaxRigParams; ++r)
                if (e.f(puppet::rig_value(r)) != 0.0f) return false;
        }
        return true;   // nenhum pino saiu do lugar: a camada fica como está
    }

    void resolve_resources(EffectEval& e) const noexcept override {
        e.pathSamples.reset();
        e.aux = TextureHandle{};
        if (!e.placement || !e.resources) return;
        const f32 w = std::max(1.0f, static_cast<f32>(e.placement->layerWidth));
        const f32 h = std::max(1.0f, static_cast<f32>(e.placement->layerHeight));
        std::vector<puppet::Pin> pins;
        if (e.layer && e.instance && e.instance->params.size() >= puppet::kLegacyParamCount) {
            // O rig inteiro (keys, parâmetros, balanço) pela mesma conta do palco.
            const Layer* owner = e.parameterLayer ? e.parameterLayer : e.layer;
            WorldHook hook{e.resources, e.layer};
            puppet::RigInput in;
            in.layer = owner;
            in.effect = e.instance;
            in.width = w;
            in.height = h;
            in.fps = e.framesPerSecond;
            in.compOffset = std::isfinite(e.compositionTime) ? e.compositionTime - e.time_frames()
                                                             : static_cast<f64>(owner->start.value - owner->offset.value);
            in.world = &world_of;
            in.user = &hook;
            puppet::rig_pins(in, e.time_frames(), true, pins);
        } else {
            pins = pins_of(e, w, h);
        }
        if (pins.empty()) return;
        // A malha segue o contorno gravado (alfa/Rotobrush no primeiro pino).
        f32 rows[puppet::kOutline];
        for (u32 r = 0; r < puppet::kOutline; ++r) rows[r] = e.f(puppet::kOutlineFirst + r);
        std::vector<u8> cells;
        const bool outlined = puppet::outline_cells(rows, cells);
        puppet::Mesh mesh;
        puppet::build_mesh(w, h, static_cast<u32>(std::max(0, e.value(puppet::kTriangles).as_int())),
                           e.f(puppet::kExpansion), mesh, outlined ? cells.data() : nullptr,
                           outlined ? puppet::kOutline : 0u, outlined ? puppet::kOutline : 0u);
        std::vector<Vec2> def;
        puppet::deform(mesh, pins, e.f(puppet::kRigidity) / 100.0f, def);
        const u32 count = static_cast<u32>(mesh.tris.size());
        if (!count) return;
        // Sobreposição: os triângulos vão de trás para a frente.
        std::vector<u32> order;
        puppet::draw_order(mesh, pins, order);
        auto vertex_of = [&](u32 k) {
            return order.empty() ? mesh.tris[k] : mesh.tris[order[k / 3] * 3 + k % 3];
        };
        const u32 tw = std::min<u32>(1024u, count), th = (count + tw - 1) / tw;
        // [0] = cabeçalho (nº de vértices, largura, região de saída depois).
        auto samples = std::make_shared<std::vector<Vec4>>();
        samples->reserve(static_cast<usize>(tw) * th + 2);
        f32 minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
        for (const Vec2& v : def) {
            minX = std::min(minX, v.x); maxX = std::max(maxX, v.x);
            minY = std::min(minY, v.y); maxY = std::max(maxY, v.y);
        }
        samples->push_back(Vec4{static_cast<f32>(count), static_cast<f32>(tw), order.empty() ? 0.0f : 1.0f, 0.0f});
        samples->push_back(Vec4{minX, minY, maxX - minX, maxY - minY});
        u64 key = 1469598103934665603ull ^ 0x505550504554ull;
        for (u32 k = 0; k < static_cast<u32>(tw) * th; ++k) {
            Vec4 t{0, 0, 0, 0};
            if (k < count) {
                const u32 vi = vertex_of(k);
                t = Vec4{def[vi].x, def[vi].y, mesh.rest[vi].x, mesh.rest[vi].y};
            }
            samples->push_back(t);
            u32 bits[4];
            std::memcpy(bits, &t, sizeof bits);
            for (u32 b : bits) key = (key ^ b) * 1099511628211ull;
        }
        key = (key ^ tw ^ (order.empty() ? 0ull : 0x4F56ull << 32)) * 1099511628211ull;
        e.aux = e.resources->data_texture(key, samples->data() + 2, tw, th);
        e.pathSamples = std::move(samples);
    }

    Status build(EffectBuildContext& ctx, const EffectEval& e, const LayerImage& in, f32 margin,
                 LayerImage& out) const override {
        if (!e.pathSamples || e.pathSamples->size() < 3 || !e.aux.valid()) {
            out = in;
            return OkStatus;
        }
        const auto& s = *e.pathSamples;
        const u32 count = static_cast<u32>(s[0].x);
        if (!count || !(s[1].z > 0.0f) || !(s[1].w > 0.0f)) {
            out = in;
            return OkStatus;
        }
        const Rect region = spread_region({s[1].x, s[1].y, s[1].z, s[1].w}, 0.0f, 0.0f, e.placement, margin);
        if (region.w <= 0.0f || region.h <= 0.0f) {
            out = in;
            return OkStatus;
        }
        PuppetUniforms u;
        u.region = {region.x, region.y, region.w, region.h};
        u.inputRegion = {in.region.x, in.region.y, in.region.w, in.region.h};
        u.info = {s[0].y, 0.0f, 0.0f, 0.0f};
        u32 w = 0, h = 0;
        ctx.region_size(region, in.texel_scale_x(), w, h);
        if (!w || !h) {
            out = in;
            return OkStatus;
        }
        out = {ctx.texture(info().key, w, h), region, w, h};
        if (ctx.geometry_pass(info().key, PassStage::Effects, out.texture, ShaderId::effects_puppet_vert,
                              ShaderId::effects_puppet_frag,
                              {PassTexture{in.texture, {}, CommonSampler::LinearBorder},
                               PassTexture{{}, e.aux, CommonSampler::NearestClamp}},
                              &u, sizeof(u), count, false, s[0].z > 0.5f, BlendMode::Normal) == kInvalidIndex)
            return Errc::PipelineCompileFailed;
        return OkStatus;
    }
};

} // namespace

void register_puppet_effect(EffectRegistry& r) { (void)r.add(std::make_unique<PuppetEffect>()); }

} // namespace builtin
} // namespace aurea
