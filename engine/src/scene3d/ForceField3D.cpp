// =============================================================================
//  Aurea / scene3d / ForceField3D.cpp — "Campo de força" (ver ForceField3D.hpp).
// =============================================================================
#include "aurea/scene3d/ForceField3D.hpp"

#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/Parameter.hpp"
#include "aurea/effects/ShakeMotion.hpp"
#include "aurea/platform/DevicePolicy.hpp"
#include "aurea/scene3d/Copies3D.hpp"
#include "aurea/scene3d/Physics3D.hpp"
#include "aurea/scene3d/RepeatLayout.hpp"
#include "aurea/scene3d/SceneAsset.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/timeline/Layer.hpp"
#include "aurea/timeline/LayerAnimator.hpp"
#include "aurea/timeline/LayerWorld.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>

namespace aurea::scene3d::force_field3d {
namespace {

constexpr u32 kMaxFields = 8;
constexpr u32 kDelayGroups = 4;
constexpr u32 kHistory = 128;
constexpr u32 kSolveSteps = 16;

std::atomic<u8> gTier{static_cast<u8>(DeviceTier::Ultra)};

const EffectInstance* find_key(const Layer& layer, const char* key) noexcept {
    const EffectTypeId type = effect_type_id(key);
    for (const auto& e : layer.effects) if (e.enabled && e.type == type) return &e;
    return nullptr;
}

/// Presente no instante fracionário: um subquadro do desfoque encostado na
/// borda da camada ainda é do quadro que existe.
bool in_time(const Layer& l, f64 time) noexcept {
    return l.contains_time(FrameIndex{static_cast<i64>(std::floor(time))})
        || l.contains_time(FrameIndex{static_cast<i64>(std::ceil(time))});
}
bool solid(const Layer& l) noexcept { return l.kind == LayerKind::Model3D && l.visible; }
bool finite(Vec3 v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
f32 smooth(f32 a, f32 b, f32 x) noexcept {
    const f32 t = saturate((x - a) / std::max(b - a, 1e-6f));
    return t * t * (3.0f - 2.0f * t);
}

// --- Forma do objeto ------------------------------------------------------------
struct RoundEntry { std::weak_ptr<const SceneAsset> owner; const SceneAsset* asset = nullptr; f32 value = 1.0f; };
std::mutex gRoundMutex;
std::vector<RoundEntry>& round_cache() { static auto* v = new std::vector<RoundEntry>(); return *v; }

/// O menor elipsoide da caixa que contém a malha (1 = esfera, √3 = bloco).
f32 roundness(const std::shared_ptr<const SceneAsset>& asset) {
    std::lock_guard<std::mutex> lock(gRoundMutex);
    auto& cache = round_cache();
    for (const RoundEntry& e : cache) if (e.asset == asset.get() && !e.owner.expired()) return e.value;
    std::erase_if(cache, [](const RoundEntry& e) { return e.owner.expired(); });
    constexpr f32 kBox = 1.7320508f;
    f32 value = kBox;
    if (asset->bounds.valid() && asset->skins.empty() && !asset->volumetricCloud) {
        const Vec3 c = asset->bounds.center(), h = asset->bounds.extent() * 0.5f;
        const Vec3 inv{h.x > 1e-6f ? 1.0f / h.x : 0.0f, h.y > 1e-6f ? 1.0f / h.y : 0.0f, h.z > 1e-6f ? 1.0f / h.z : 0.0f};
        const std::vector<Mat4> rest = asset->rest_world_matrices();
        usize total = 0;
        for (const Node& n : asset->nodes)
            if (n.inScene && n.mesh >= 0 && static_cast<usize>(n.mesh) < asset->meshes.size())
                for (const Primitive& p : asset->meshes[static_cast<usize>(n.mesh)].primitives) total += p.positions.size();
        const usize stride = std::max<usize>(1, total / 20000);
        f32 worst = 0.0f;
        for (usize i = 0; i < asset->nodes.size() && i < rest.size(); ++i) {
            const Node& n = asset->nodes[i];
            if (!n.inScene || n.mesh < 0 || static_cast<usize>(n.mesh) >= asset->meshes.size()) continue;
            for (const Primitive& p : asset->meshes[static_cast<usize>(n.mesh)].primitives)
                for (usize v = 0; v < p.positions.size(); v += stride) {
                    const Vec3 q = rest[i].transform_point(p.positions[v]) - c;
                    worst = std::max(worst, Vec3{q.x * inv.x, q.y * inv.y, q.z * inv.z}.length_sq());
                }
        }
        if (worst > 0.0f && std::isfinite(worst)) value = std::clamp(std::sqrt(worst), 1.0f, kBox);
    }
    if (cache.size() >= 256) cache.erase(cache.begin());
    cache.push_back(RoundEntry{asset, asset.get(), value});
    return value;
}

bool make_body(const Mat4& world, const Layer& l, const std::shared_ptr<const SceneAsset>& asset, Body& out) {
    if (!asset || !asset->bounds.valid()) return false;
    const Mat4 m = world * copies3d::layer_from_model(l.model);
    out.center = m.transform_point(asset->bounds.center());
    const Vec3 h = asset->bounds.extent() * 0.5f;
    const f32 half[3]{h.x, h.y, h.z};
    for (u32 i = 0; i < 3; ++i) {
        const Vec3 c{m.col[i].x, m.col[i].y, m.col[i].z};
        const f32 len = c.length();
        out.axis[i] = len > 1e-9f ? c / len : Vec3{i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f, i == 2 ? 1.0f : 0.0f};
        (i == 0 ? out.half.x : i == 1 ? out.half.y : out.half.z) = half[i] * len;
    }
    out.round = roundness(asset);
    return finite(out.center) && finite(out.half) && out.half.length() > 1e-4f;
}

// --- Um campo no instante ---------------------------------------------------------
struct Field {
    const Layer* owner = nullptr;
    Body body;                          ///< o dono agora: é nele que se encosta
    std::array<Vec3, kDelayGroups> center{};
    std::array<f32, kDelayGroups> strength{};   ///< com sinal: + puxa, − afasta
    f32 range = 1.0f, softness = 0.5f, gap = 0.0f;
    f32 turn = 0.0f;                    ///< radianos percorridos pela órbita
    Vec3 axis{0, 1, 0};
    f32 spin = 0.0f, variation = 0.0f, orbiting = 0.0f;
    u32 who = kEveryone, seed = 1;
    std::array<const Layer*, 4> chosen{};

    [[nodiscard]] bool reacts(const Layer& l) const noexcept {
        if (who == kEveryone) return true;
        const bool listed = std::find(chosen.begin(), chosen.end(), &l) != chosen.end();
        return (who == kOnlyChosen) == listed;
    }
};

struct Moving {
    Body body;                          ///< posição original; `center` é a do fim da conta em `at`
    Vec3 rest{}, at{}, from{};          ///< `from` = a original levada só pela órbita (desempate)
    Quat turn = Quat::identity();
    std::array<f32, kMaxFields> grip{};  ///< o quanto cada campo o leva na órbita
    std::array<f32, kMaxFields> own{};   ///< 1 = passo próprio; 0 = gira com o conjunto
    f32 mass = 0.0f;                    ///< 0 = ninguém move; 1 = livre
    f32 reach = 0.0f;                   ///< raio que o contém
    Vec3 bias{};                        ///< lado para onde escapa quando os centros coincidem
    u64 id = 0;
    const Layer* layer = nullptr;
    u32 copy = 0;                       ///< 0 = a camada; n = a cópia n − 1
    u32 mask = 0;                       ///< campos a que reage; 0 = obstáculo
};

struct Solution {
    const Composition* comp = nullptr;
    f64 time = 0.0;
    std::vector<Field> fields;
    std::vector<Moving> bodies;
    std::vector<std::pair<const Layer*, Mat4>> layers;       ///< em ordem de ponteiro
    struct Copies { const Layer* layer; std::vector<Mat4> delta; };
    std::vector<Copies> copies;
};
struct Known { const Composition* comp; bool present; };

struct State {
    Scope::Lookup fn = nullptr;
    void* ctx = nullptr;
    LayerId editing{};
    u32 raw = 0;                        ///< > 0: a própria conta pedindo mundos originais
    std::vector<Known> comps;
    std::vector<std::unique_ptr<Solution>> solutions;
    usize used = 0;
};
thread_local State* tState = nullptr;
thread_local State tStorage;

std::shared_ptr<const SceneAsset> asset_of(const State& s, const Layer& l) {
    return s.fn ? s.fn(s.ctx, l.model.scene) : nullptr;
}

const Layer* parent_of(const Composition& comp, const Layer& l) noexcept {
    return l.parent.valid() ? comp.layer(l.parent) : nullptr;
}

/// A cadeia de pais garante uma posição parada? (na dúvida, não)
bool still(const Composition& comp, const Layer& owner) noexcept {
    const u32 limit = comp.layers().count() + 1;
    const EffectTypeId own = effect_type_id(kKey);
    u32 n = 0;
    for (const Layer* l = &owner; l; l = parent_of(comp, *l)) {
        if (++n > limit) return false;
        if (l->animated() || layeranim::has_whole(*l) || l->pathFollow.mode != PathFollow::kNone || l->autoOrient != 0
            || l->parentBone >= 0) return false;
        for (const auto& e : l->effects) if (e.enabled && e.type != own) return false;
    }
    return true;
}

bool animated(const Layer& l, const EffectInstance& e, u32 param) noexcept {
    const Track* t = l.tracks.find(TrackProperty::EffectParam, e.id, param_track_key(param, 0));
    return t && t->animated();
}

/// Ângulo percorrido (rad) desde o começo da camada. Velocidade com keyframe:
/// trapézios na grade de quadros, que é a mesma tocando ou pulando.
f32 orbit_turn(const Layer& l, const EffectInstance& e, f64 time, f64 fps) noexcept {
    const ParameterRegistry& reg = parameters();
    const f64 origin = static_cast<f64>(l.offset.value), age = time - static_cast<f64>(l.start.value);
    const auto speed = [&](f64 a) {
        const f32 v = evaluate_param_f(l.tracks, e, kOrbit, reg.at(kOrbit), origin + a).as_float();
        return std::isfinite(v) ? static_cast<f64>(v) : 0.0;
    };
    f64 degrees = 0.0;
    if (!animated(l, e, kOrbit) || age <= 0.0) {
        degrees = speed(std::max(age, 0.0)) * age / fps;
    } else {
        const f64 step = std::max(1.0, std::exp2(std::ceil(std::log2(std::max(age / 4096.0, 1.0)))));
        f64 at = 0.0, before = speed(0.0);
        for (f64 next = step; next <= age; next += step) {
            const f64 v = speed(next);
            degrees += (before + v) * 0.5 * step;
            before = v;
            at = next;
        }
        degrees += (before + speed(age)) * 0.5 * (age - at);
        degrees /= fps;
    }
    return static_cast<f32>(std::remainder(degrees, 360.0 * 4096.0) * (3.14159265358979323846 / 180.0));
}

bool build_field(const State& s, const Composition& comp, const Layer& l, const EffectInstance& e, f64 time, Field& out) {
    const std::shared_ptr<const SceneAsset> asset = asset_of(s, l);
    if (!make_body(world::world_3d_frac(comp, l, time), l, asset, out.body)) return false;
    const ParameterRegistry& reg = parameters();
    const f64 fps = comp.fps() > 0.0 ? comp.fps() : 30.0;
    const f64 begin = static_cast<f64>(l.start.value), origin = static_cast<f64>(l.offset.value);
    const f64 local = time - begin + origin;
    const auto at = [&](u32 i, f64 t) { return evaluate_param_f(l.tracks, e, i, reg.at(i), t); };
    const auto f = [&](u32 i) { return at(i, local).as_float(); };
    out.owner = &l;
    out.range = std::max(1.0f, f(kRange));
    out.softness = saturate(f(kSoftness) * 0.01f);
    out.gap = std::max(0.0f, f(kGap));
    out.turn = orbit_turn(l, e, time, fps);
    const Quat lean = Quat::from_axis_angle(Vec3{0, 0, 1}, f(kTilt) * kDeg2Rad);
    const u32 axis = at(kOrbitAxis, local).as_enum();
    const Vec3 base = axis == 1 ? Vec3{1, 0, 0} : axis == 2 ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
    // No giro de frente, a inclinação tomba o eixo para o lado (em volta do Y).
    out.axis = Mat4::from_quat(axis == 2 ? Quat::from_axis_angle(Vec3{0, 1, 0}, f(kTilt) * kDeg2Rad) : lean)
        .transform_point(base).normalized();
    out.spin = f(kSpin) * 0.01f;
    // Um dono comprido com objetos em órbita abre espaço para a volta inteira.
    out.orbiting = std::max(smooth(0.0f, 10.0f, std::fabs(f(kOrbit))), smooth(0.0f, 0.35f, std::fabs(out.turn)));
    out.body.swept = out.orbiting;
    out.variation = saturate(f(kVariation) * 0.01f);
    out.who = at(kWho, local).as_enum();
    out.seed = static_cast<u32>(std::clamp(at(kSeed, local).as_int(), 0, 9999));
    for (u32 i = 0; i < 4; ++i) {
        const u32 p = kLayerA + i;
        out.chosen[i] = p < e.params.size() && e.params[p].constant.ref ? comp.layer(LayerId::unpack(e.params[p].constant.ref)) : nullptr;
    }

    // Força e centro do dono com atraso: média da história, pesada pelo que a
    // mola ainda não entregou. Antes do começo da camada vale o valor do começo.
    const f64 enter = std::max(0.0, static_cast<f64>(f(kEnter)));
    const auto strength_at = [&](f64 seconds) {
        const f64 t = std::max(seconds, 0.0), when = origin + t * fps;
        const f32 sign = at(kMode, when).as_enum() == kPush ? -1.0f : 1.0f;
        const f32 ramp = enter > 0.0 ? smooth(0.0f, 1.0f, static_cast<f32>(t / enter)) : 1.0f;
        return std::max(0.0f, at(kStrength, when).as_float()) * 0.01f * sign * ramp;
    };
    const Vec3 middle = asset->bounds.center();
    const Mat4 model = copies3d::layer_from_model(l.model);
    const auto center_at = [&](f64 seconds) {
        return (world::world_3d_frac(comp, l, begin + std::max(seconds, 0.0) * fps) * model).transform_point(middle);
    };
    const f64 delay = std::max(0.0, static_cast<f64>(f(kDelay))), bounce = saturate(f(kBounce) * 0.01f);
    const f64 age = (time - begin) / fps;
    const bool strengthMoves = enter > 0.0 || animated(l, e, kStrength) || animated(l, e, kMode);
    const bool centerMoves = !still(comp, l);
    out.center.fill(out.body.center);
    out.strength.fill(strength_at(age));
    if (delay <= 1e-4 || (!strengthMoves && !centerMoves)) return true;

    const f64 slowest = delay * (1.0 + 0.5 * out.variation);
    const f64 damping = 1.0 - 0.85 * bounce, omega = 4.74 / slowest;
    const f64 length = (damping > 0.99 ? 8.7 : 6.3 / damping) / omega;
    const f64 cell = std::exp2(std::ceil(std::log2(std::max(length / static_cast<f64>(kHistory - 2), 1.0 / 240.0))));
    std::array<f64, kDelayGroups> delays{}, previous{}, sum{};
    std::array<std::array<f64, 3>, kDelayGroups> place{};
    for (u32 g = 0; g < kDelayGroups; ++g)
        delays[g] = delay * (1.0 + out.variation * (static_cast<f64>(g) / (kDelayGroups - 1) - 0.5));
    // Da célula mais nova para a mais velha; a grade é contada do começo da camada.
    f64 edge = std::floor(age / cell) * cell;
    for (u32 k = 0; k < kHistory; ++k, edge -= cell) {
        const bool last = k + 1 == kHistory || edge <= 0.0;
        const f64 sample = last && edge <= 0.0 ? 0.0 : edge + cell * 0.5;
        const f32 strength = strengthMoves ? strength_at(sample) : out.strength[0];
        const Vec3 center = centerMoves ? center_at(sample) : out.body.center;
        for (u32 g = 0; g < kDelayGroups; ++g) {
            const f64 response = last ? 1.0 : step_response(age - edge, delays[g], bounce);
            const f64 w = response - previous[g];
            previous[g] = response;
            sum[g] += w * strength;
            place[g][0] += w * center.x; place[g][1] += w * center.y; place[g][2] += w * center.z;
        }
        if (last) break;
    }
    for (u32 g = 0; g < kDelayGroups; ++g) {
        out.strength[g] = static_cast<f32>(sum[g]);
        const Vec3 c{static_cast<f32>(place[g][0]), static_cast<f32>(place[g][1]), static_cast<f32>(place[g][2])};
        if (finite(c)) out.center[g] = c;
        if (!std::isfinite(out.strength[g])) out.strength[g] = 0.0f;
    }
    return true;
}

// --- Quem se mexe --------------------------------------------------------------------
u64 name_hash(const std::string& name) noexcept {
    u64 h = 1469598103934665603ull;
    for (const char c : name) h = (h ^ static_cast<u8>(c)) * 1099511628211ull;
    return h;
}
f32 pick(u32 seed, u64 id, u32 channel) noexcept { return shake::random(seed, static_cast<i64>(id & 0x7fffffffffffull), channel); }
Vec3 pick_direction(u32 seed, u64 id, u32 channel) noexcept {
    const f32 z = pick(seed, id, channel), a = pick(seed, id, channel + 1) * kPi, r = std::sqrt(std::max(0.0f, 1.0f - z * z));
    return Vec3{r * std::cos(a), r * std::sin(a), z};
}

/// Direção de `from` para `p`. Com os centros quase juntos ela tende a `bias`,
/// então o objeto desvia por um lado em vez de trocar de lado de repente.
Vec3 away(Vec3 v, f32 contact, Vec3 bias) noexcept {
    const f32 near = 1.0f - v.length() / std::max(contact, 1e-3f);
    if (near > 0.0f) v += bias * (0.35f * contact * near);
    const f32 len = v.length();
    return len > 1e-5f ? v / len : bias;
}

void gather(const State& s, const Composition& comp, f64 time, Solution& out) {
    const auto& order = comp.order();
    const u32 limit = comp.layers().count() + 1;
    const auto has_ancestor = [&](const Layer& l, const Layer* who) {
        u32 n = 0;
        for (const Layer* p = parent_of(comp, l); p && n <= limit; p = parent_of(comp, *p), ++n) if (p == who) return true;
        return false;
    };
    const auto is_owner = [&](const Layer* l) {
        for (const Field& f : out.fields) if (f.owner == l) return true;
        return false;
    };
    // 0 = não participa; senão os campos a que a camada reage, ou kObstacle.
    constexpr u32 kObstacle = 1u << 31;
    const auto role = [&](const Layer& l) -> u32 {
        if (!solid(l) || !in_time(l, time) || is_owner(&l)) return 0;
        // A queda com física e as cópias sobre uma superfície já têm quem as mova.
        if (physics3d::find(l) || find_key(l, copies3d::kSurfaceKey)) return 0;
        u32 mask = 0;
        for (usize i = 0; i < out.fields.size(); ++i) {
            const Layer* owner = out.fields[i].owner;
            // Preso ao dono, ou carregando um dono: mexer seria empurrar o próprio campo.
            if (has_ancestor(l, owner) || has_ancestor(*owner, &l)) return kObstacle;
            if (out.fields[i].reacts(l)) mask |= 1u << i;
        }
        return mask ? mask : kObstacle;
    };
    std::vector<std::pair<u64, u32>> names;
    for (u32 i = 0; i < order.size(); ++i) {
        const Layer* l = comp.layer(order.at(i));
        if (!l) continue;
        const u32 mine = role(*l);
        if (!mine) continue;
        // Filho de um objeto que o campo move vai junto com ele: uma vez só.
        bool carried = false;
        u32 n = 0;
        for (const Layer* p = parent_of(comp, *l); p && n <= limit && !carried; p = parent_of(comp, *p), ++n)
            carried = (role(*p) & ~kObstacle) != 0 && !repeat_layout::active(*p, repeat_layout::kModelKey);
        if (carried) continue;
        const std::shared_ptr<const SceneAsset> asset = asset_of(s, *l);
        if (!asset || !asset->bounds.valid()) continue;
        // O sorteio segue o nome da camada: salvar, abrir e reordenar não mudam nada.
        u64 id = name_hash(l->name);
        u32 twin = 0;
        for (auto& [hash, count] : names) if (hash == id) { twin = ++count; break; }
        if (!twin) names.emplace_back(id, 0);
        id = (id ^ twin) * 1099511628211ull;

        Moving m;
        m.layer = l;
        m.mask = mine & ~kObstacle;
        if (repeat_layout::active(*l, repeat_layout::kModelKey)) {
            std::vector<copies3d::Copy> copies;
            copies3d::evaluate(comp, *l, *asset, time, copies3d::Access{}, copies);
            for (u32 c = 0; c < copies.size(); ++c) {
                if (!(copies[c].opacity > 0.0f) || !make_body(copies[c].world, *l, asset, m.body)) continue;
                m.copy = c + 1;
                m.id = (id ^ (c + 1)) * 1099511628211ull;
                out.bodies.push_back(m);
            }
        } else if (make_body(world::world_3d_frac(comp, *l, time), *l, asset, m.body)) {
            m.id = id;
            out.bodies.push_back(m);
        }
    }
}

/// O quanto o objeto gira: girando, o encaixe não pode depender da pose, senão
/// uma pilha cheia se rearruma (e pula) a cada quadro.
f32 swept_by(const Solution& s, const Moving& m) noexcept {
    f32 swept = 0.0f;
    for (usize i = 0; i < s.fields.size(); ++i) {
        if (!(m.mask & (1u << i))) continue;
        const Field& f = s.fields[i];
        const f32 near = falloff(std::max((m.rest - f.body.center).length() - f.body.radius() - m.reach, 0.0f), f.range, f.softness);
        swept = std::max(swept, f.orbiting * smooth(0.0f, 0.25f, near));
        swept = std::max(swept, smooth(0.0f, 0.3f, f.spin) * smooth(0.0f, 0.25f, std::fabs(f.strength[0]) * near));
    }
    return swept;
}

/// Puxa e afasta. A órbita vem depois, com o conjunto já separado.
void displace(Solution& s) noexcept {
    for (Moving& m : s.bodies) {
        m.rest = m.at = m.from = m.body.center;
        m.reach = m.body.radius();
        m.bias = pick_direction(1, m.id, 11);
        if (!m.mask) continue;
        m.body.swept = swept_by(s, m);
        Vec3 pull{}, push{};
        f32 weight = 0.0f, active = 0.0f, roll = 0.0f;
        for (usize i = 0; i < s.fields.size(); ++i) {
            if (!(m.mask & (1u << i))) continue;
            const Field& f = s.fields[i];
            const u32 g = std::min(kDelayGroups - 1, static_cast<u32>((pick(f.seed, m.id, 3) * 0.5f + 0.5f) * kDelayGroups));
            const Vec3 v = m.rest - f.center[g];
            const f32 touch = f.body.radius() + m.reach;
            const Vec3 n = away(v, std::min(touch, contact_distance(f.body, m.body, v.length() > 1e-4f ? v.normalized() : m.bias)), m.bias);
            const f32 contact = contact_distance(f.body, m.body, n) + f.gap;
            const f32 gap = v.length() - contact;
            const f32 near = falloff(std::max(gap, 0.0f), f.range, f.softness);
            m.grip[i] = smooth(0.0f, 0.25f, near);
            const f32 a = f.strength[g] * near;
            // Quem está encostado gira junto: com passo próprio, um teria de atravessar o outro.
            m.own[i] = 1.0f - smooth(0.3f, 0.9f, a);
            if (a > 0.0f) {
                const f32 k = std::min(a, 1.0f);
                pull += (f.center[g] + n * contact - m.rest) * k;
                weight += k;
            } else if (a < 0.0f) {
                const f32 room = f.range * 0.75f, x = std::max(gap, 0.0f);
                push += n * (-a * (std::cbrt(x * x * x + room * room * room) - x + std::max(-gap, 0.0f)));
            }
            active = std::max(active, smooth(0.0f, 0.15f, std::fabs(a)));
            active = std::max(active, m.grip[i] * smooth(0.0f, 0.05f, std::fabs(f.turn)));
            roll = std::max(roll, f.spin);
        }
        const Vec3 straight = pull / std::max(1.0f, weight) + push;
        if (!finite(straight)) continue;
        m.at = m.rest + straight;
        // O giro rola com o caminho andado e, na órbita, com as voltas.
        m.turn = Quat::from_axis_angle(pick_direction(1, m.id, 21), roll * straight.length() / std::max(m.reach * 1.3f, 1.0f));
        m.mass = saturate(active);
        const Mat4 r = Mat4::from_quat(m.turn);
        for (Vec3& a : m.body.axis) a = r.transform_point(a);
    }
}

/// Gira em volta do dono. Devolve se alguém girou.
bool revolve(Solution& s) noexcept {
    bool any = false;
    for (Moving& m : s.bodies) {
        if (!(m.mass > 0.0f)) continue;
        Vec3 at = m.at;
        Quat turn = Quat::identity();
        for (usize i = 0; i < s.fields.size(); ++i) {
            if (!(m.mask & (1u << i)) || !(m.grip[i] > 0.0f) || s.fields[i].turn == 0.0f) continue;
            any = true;
            const Field& f = s.fields[i];
            const u32 g = std::min(kDelayGroups - 1, static_cast<u32>((pick(f.seed, m.id, 3) * 0.5f + 0.5f) * kDelayGroups));
            const f32 angle = f.turn * (1.0f + f.variation * 0.6f * m.own[i] * pick(f.seed, m.id, 5));
            const Vec3 arm = at - f.center[g];
            const Mat4 around = Mat4::from_quat(Quat::from_axis_angle(f.axis, angle));
            at += (around.transform_point(arm) - arm) * m.grip[i];
            const Vec3 side = m.from - f.center[g];
            m.from += (around.transform_point(side) - side) * m.grip[i];
            const Quat whole = Quat::from_axis_angle(pick_direction(f.seed, m.id, 31), angle * 1.5f * f.spin);
            const f32 k = m.grip[i];
            turn = Quat{whole.x * k, whole.y * k, whole.z * k, lerpf(1.0f, whole.w, k)}.normalized() * turn;
        }
        if (!finite(at)) continue;
        m.at = at;
        m.turn = turn * m.turn;
        const Mat4 r = Mat4::from_quat(turn);
        for (Vec3& a : m.body.axis) a = r.transform_point(a);
    }
    return any;
}

/// Ninguém atravessa ninguém: afasta os pares que se cruzaram até só encostar.
/// Objetos que o usuário já montou encostados guardam a distância que tinham.
void separate(Solution& s) noexcept {
    const usize cap = body_cap();
    struct Pair { u32 a, b; f32 need; };
    std::vector<Pair> pairs;
    const auto collect = [&] {
        pairs.clear();
        const usize n = std::min(s.bodies.size(), cap);
        for (u32 i = 0; i < n; ++i) for (u32 j = i + 1; j < n; ++j) {
            const Moving &a = s.bodies[i], &b = s.bodies[j];
            if (!(a.mass > 0.0f) && !(b.mass > 0.0f)) continue;
            const f32 far = (a.reach + b.reach) * 1.35f;
            if ((a.at - b.at).length_sq() > far * far) continue;
            pairs.push_back(Pair{i, j, (a.rest - b.rest).length()});
        }
    };
    for (u32 step = 0; step < kSolveSteps; ++step) {
        if (step % 6 == 0) collect();
        f32 worst = 0.0f;
        for (const Pair& p : pairs) {
            Moving &a = s.bodies[p.a], &b = s.bodies[p.b];
            const Vec3 v = a.at - b.at;
            const f32 d = v.length();
            if (d >= a.reach + b.reach) continue;
            // Quem caiu quase no mesmo ponto se separa para o lado de onde veio; já perto
            // de encostar vale só a direção dos centros.
            const f32 deep = 1.0f - smooth(0.0f, 0.5f, d / std::max(a.reach + b.reach, 1e-3f));
            Vec3 n = v;
            if (deep > 0.0f) {
                const Vec3 side = a.from - b.from;
                const f32 l = side.length();
                n += (l > 1e-4f ? side / l : a.bias) * (deep * 0.1f * (a.reach + b.reach));
            }
            n = n.length() > 1e-4f ? n.normalized() : a.bias;
            const f32 contact = contact_distance(a.body, b.body, n);
            const bool fixed = !a.mask || !b.mask;
            // Sala ou chão que já envolvia o objeto não o segura.
            const f32 need = fixed ? contact * smooth(0.85f, 1.0f, p.need / std::max(contact, 1e-3f)) : std::min(contact, p.need);
            const f32 over = need - v.dot(n);
            if (!(over > 0.0f)) continue;
            const f32 mass = a.mass + b.mass;
            const f32 free = std::max(a.mass, b.mass);
            a.at += n * (over * free * a.mass / mass);
            b.at = b.at - n * (over * free * b.mass / mass);
            worst = std::max(worst, over * free / std::max(contact, 1.0f));
        }
        for (Moving& m : s.bodies) {
            if (!(m.mass > 0.0f)) continue;
            for (usize i = 0; i < s.fields.size(); ++i) {
                const Field& f = s.fields[i];
                const Vec3 v = m.at - f.body.center;
                const f32 d = v.length(), touch = f.body.radius() + m.reach + f.gap;
                if (d >= touch) continue;
                const Vec3 n = away(v, touch - f.gap, m.bias);
                const f32 need = contact_distance(f.body, m.body, n) + ((m.mask & (1u << i)) ? f.gap : 0.0f);
                const f32 over = need - v.dot(n);
                if (!(over > 0.0f)) continue;
                m.at += n * (over * m.mass);
                worst = std::max(worst, over * m.mass / std::max(need, 1.0f));
            }
        }
        if (worst < 1e-3f) break;
    }
}

const Solution& solve(State& s, const Composition& comp, f64 time) {
    for (usize i = 0; i < s.used; ++i)
        if (s.solutions[i]->comp == &comp && s.solutions[i]->time == time) return *s.solutions[i];
    if (s.used == 48) s.used = 0;   // desfoque pesado: recomeça a fila
    if (s.used == s.solutions.size()) s.solutions.push_back(std::make_unique<Solution>());
    Solution& out = *s.solutions[s.used++];
    out.comp = &comp;
    out.time = time;
    out.fields.clear(); out.bodies.clear(); out.layers.clear(); out.copies.clear();
    ++s.raw;
    const auto& order = comp.order();
    for (u32 i = 0; i < order.size() && out.fields.size() < kMaxFields; ++i) {
        const Layer* l = comp.layer(order.at(i));
        if (!l || !solid(*l) || !in_time(*l, time)) continue;
        const EffectInstance* e = find(*l);
        if (!e) continue;
        Field f;
        if (build_field(s, comp, *l, *e, time, f)) out.fields.push_back(f);
    }
    if (!out.fields.empty()) gather(s, comp, time, out);
    --s.raw;
    if (out.bodies.empty()) return out;
    displace(out);
    separate(out);
    if (revolve(out)) separate(out);
    for (const Moving& m : out.bodies) {
        if (!(m.mass > 0.0f) || !finite(m.at)) continue;
        const Mat4 d = Mat4::translation(m.at) * Mat4::from_quat(m.turn) * Mat4::translation(-m.rest);
        if (!m.copy) { out.layers.emplace_back(m.layer, d); continue; }
        if (out.copies.empty() || out.copies.back().layer != m.layer) out.copies.push_back({m.layer, {}});
        auto& list = out.copies.back().delta;
        if (list.size() < m.copy) list.resize(m.copy, Mat4::identity());
        list[m.copy - 1] = d;
    }
    std::sort(out.layers.begin(), out.layers.end(), [](const auto& a, const auto& b) { return std::less<>{}(a.first, b.first); });
    return out;
}

} // namespace

// =============================================================================
// Peças da conta
// =============================================================================
f64 step_response(f64 age, f64 delay, f64 bounce) noexcept {
    if (!(age > 0.0)) return 0.0;
    if (!(delay > 1e-4)) return 1.0;
    const f64 w = 4.74 / delay, z = 1.0 - 0.85 * std::clamp(bounce, 0.0, 1.0), x = w * age;
    if (z * x > 30.0) return 1.0;
    if (z > 0.9999) return 1.0 - (1.0 + x) * std::exp(-x);
    const f64 r = std::sqrt(1.0 - z * z);
    return 1.0 - std::exp(-z * x) * (std::cos(r * x) + z / r * std::sin(r * x));
}

f32 falloff(f32 distance, f32 range, f32 softness) noexcept {
    const f32 x = distance / std::max(range, 1e-3f);
    return 1.0f - smooth((1.0f - saturate(softness)) * 0.96f, 1.0f, x);
}

f32 Body::support(Vec3 n) const noexcept {
    const f32 a = half.x * axis[0].dot(n), b = half.y * axis[1].dot(n), c = half.z * axis[2].dot(n);
    const f32 tight = std::min(std::fabs(a) + std::fabs(b) + std::fabs(c), round * std::sqrt(a * a + b * b + c * c));
    return swept > 0.0f ? lerpf(tight, radius(), swept) : tight;
}
f32 Body::radius() const noexcept { return std::min(half.length(), round * std::max({half.x, half.y, half.z})); }

f32 contact_distance(const Body& a, const Body& b, Vec3 n) noexcept {
    f32 best = a.support(n) + b.support(n);
    const auto slab = [&](const Body& owner) {
        if (owner.round < 1.05f) return;   // esfera: a direção dos centros já é exata
        for (const Vec3& axis : owner.axis) {
            const f32 c = std::fabs(axis.dot(n));
            if (c > 0.2f) best = std::min(best, (a.support(axis) + b.support(axis)) / c);
        }
    };
    slab(a);
    slab(b);
    return best;
}

// =============================================================================
// Acesso
// =============================================================================
const EffectInstance* find(const Layer& layer) noexcept { return find_key(layer, kKey); }

bool present(const Composition& comp) noexcept {
    const auto& order = comp.order();
    for (u32 i = 0; i < order.size(); ++i) {
        const Layer* l = comp.layer(order.at(i));
        if (l && solid(*l) && !l->effects.empty() && find(*l)) return true;
    }
    return false;
}

void set_device_tier(DeviceTier tier) noexcept { gTier.store(static_cast<u8>(tier), std::memory_order_relaxed); }
u32 body_cap_for(DeviceTier tier) noexcept {
    switch (tier) {
        case DeviceTier::Low: return 60;
        case DeviceTier::Mid: return 120;
        case DeviceTier::High: return 250;
        default: return 400;
    }
}
u32 body_cap() noexcept { return body_cap_for(static_cast<DeviceTier>(gTier.load(std::memory_order_relaxed))); }

Scope::Scope(Lookup fn, void* ctx, LayerId editing) noexcept {
    if (tState || !fn) return;
    tStorage.fn = fn;
    tStorage.ctx = ctx;
    tStorage.editing = editing;
    tState = &tStorage;
    owned_ = true;
}
Scope::~Scope() {
    if (!owned_) return;
    tState = nullptr;
    tStorage.comps.clear();
    tStorage.used = 0;
    tStorage.raw = 0;
}

u32 world_mode(const Composition& comp) noexcept {
    State* s = tState;
    if (!s) return 0;
    for (const Known& k : s->comps) if (k.comp == &comp) return !k.present ? 0u : s->raw ? 2u : 1u;
    s->comps.push_back(Known{&comp, present(comp)});
    return !s->comps.back().present ? 0u : s->raw ? 2u : 1u;
}

const Mat4* delta(const Composition& comp, const Layer& layer, f64 time, bool seen) noexcept {
    if (layer.kind != LayerKind::Model3D || world_mode(comp) != 1) return nullptr;
    if (!seen && tState->editing.valid() && comp.layer(tState->editing) == &layer) return nullptr;
    const auto& moved = solve(*tState, comp, time).layers;
    const auto it = std::lower_bound(moved.begin(), moved.end(), &layer, [](const auto& a, const Layer* b) { return std::less<>{}(a.first, b); });
    return it != moved.end() && it->first == &layer ? &it->second : nullptr;
}

void move_copies(const Composition& comp, const Layer& layer, f64 time, std::vector<copies3d::Copy>& copies) noexcept {
    if (world_mode(comp) != 1) return;
    for (const auto& c : solve(*tState, comp, time).copies)
        if (c.layer == &layer)
            for (usize i = 0; i < copies.size() && i < c.delta.size(); ++i) copies[i].world = c.delta[i] * copies[i].world;
}

Report report(const Composition& comp, f64 time) {
    Report r;
    if (world_mode(comp) != 1) return r;
    const Solution& s = solve(*tState, comp, time);
    r.fields = static_cast<u32>(s.fields.size());
    for (const Field& f : s.fields) r.owners.push_back(f.body);
    for (const Moving& m : s.bodies) {
        (m.mask ? r.bodies : r.obstacles) += 1;
        Body b = m.body;
        b.center = m.at;
        r.moved.push_back(b);
        r.rest.push_back(m.rest);
    }
    return r;
}

// =============================================================================
// Parâmetros do efeito
// =============================================================================
void declare_parameters(ParameterRegistry& p) {
    static const char* const modes[]{"Puxar", "Afastar"};
    static const char* const axes[]{"Na horizontal", "Na vertical", "De frente"};
    static const char* const who[]{"Todos", "Só os escolhidos", "Todos menos os escolhidos"};
    constexpr u16 kAnimPct = kParamAnimatable | kParamPercent, kAnimPx = kParamAnimatable | kParamPixels;
    p.add_enum("mode", "Modo", modes, 2, kPull);                                               // 0
    p.add_float("strength", "Força", 100.0f, 0.0f, 200.0f, kAnimPct, "%");                     // 1
    p.typed_range(0.0f, 1000.0f);
    p.add_float("range", "Alcance", 900.0f, 50.0f, 3000.0f, kAnimPx, "px");                    // 2
    p.typed_range(1.0f, 50000.0f);
    p.add_float("softness", "Suavidade", 50.0f, 0.0f, 100.0f, kAnimPct, "%");                  // 3
    p.add_float("gap", "Distância mínima", 12.0f, 0.0f, 500.0f, kAnimPx, "px");                // 4
    p.typed_range(0.0f, 10000.0f);
    p.add_float("orbit", "Girar em volta", 45.0f, -360.0f, 360.0f, kParamAnimatable, "°/s");   // 5
    p.typed_range(-3600.0f, 3600.0f);
    p.add_enum("orbit_axis", "Sentido da volta", axes, 3, 0);                                  // 6
    p.add_float("tilt", "Inclinação da volta", 12.0f, -90.0f, 90.0f, kParamAnimatable, "°");   // 7
    p.add_float("spin", "Giro dos objetos", 50.0f, 0.0f, 300.0f, kAnimPct, "%");               // 8
    p.typed_range(0.0f, 2000.0f);
    p.add_float("delay", "Atraso", 0.5f, 0.0f, 3.0f, kParamAnimatable, "s");                   // 9
    p.typed_range(0.0f, 10.0f);
    p.add_float("bounce", "Mola", 35.0f, 0.0f, 100.0f, kAnimPct, "%");                         // 10
    p.add_float("variation", "Variação", 25.0f, 0.0f, 100.0f, kAnimPct, "%");                  // 11
    p.add_float("enter", "Entrada suave", 0.0f, 0.0f, 5.0f, kParamAnimatable, "s");                  // 12
    p.typed_range(0.0f, 60.0f);
    p.set_tip(kEnter, "Tempo que a força leva para chegar ao valor cheio quando a camada começa.");
    p.add_enum("who", "Quem reage", who, 3, kEveryone);                                        // 13
    p.add_layer_ref("layer_a", "Objeto 1");                                                    // 14
    p.add_layer_ref("layer_b", "Objeto 2");                                                    // 15
    p.add_layer_ref("layer_c", "Objeto 3");                                                    // 16
    p.add_layer_ref("layer_d", "Objeto 4");                                                    // 17
    p.add_int("seed", "Semente", 1, 0, 9999, kParamNone);                                      // 18
    for (u32 i = kLayerA; i <= kLayerD; ++i) p.set_enabled_by(i, kWho, (1u << kOnlyChosen) | (1u << kAllButChosen));
    p.add_section("force_orbit", "Órbita", {kOrbit, kOrbitAxis, kTilt, kSpin});
    p.add_section("force_spring", "Movimento", {kDelay, kBounce, kVariation, kEnter, kSeed}, kInvalidIndex, false);
    p.add_section("force_who", "Quem reage", {kWho, kLayerA, kLayerB, kLayerC, kLayerD}, kInvalidIndex, false);
}

const ParameterRegistry& parameters() {
    static const ParameterRegistry* reg = [] {
        auto* r = new ParameterRegistry();
        declare_parameters(*r);
        return r;
    }();
    return *reg;
}

} // namespace aurea::scene3d::force_field3d
