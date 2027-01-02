// =============================================================================
//  Aurea / scene3d / Copies3D.cpp — posição das cópias (ver Copies3D.hpp).
// =============================================================================
#include "aurea/scene3d/Copies3D.hpp"

#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/effects/Parameter.hpp"
#include "aurea/effects/ShakeMotion.hpp"
#include "aurea/platform/DevicePolicy.hpp"
#include "aurea/scene3d/Deform3D.hpp"
#include "aurea/scene3d/ForceField3D.hpp"
#include "aurea/scene3d/Physics3D.hpp"
#include "aurea/scene3d/RepeatLayout.hpp"
#include "aurea/scene3d/SceneAsset.hpp"
#include "aurea/timeline/Composition.hpp"
#include "aurea/timeline/Layer.hpp"
#include "aurea/timeline/LayerWorld.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace aurea::scene3d::copies3d {
namespace {

std::atomic<u8> gTier{static_cast<u8>(DeviceTier::Ultra)};

f32 finite_or(f32 v, f32 fallback) noexcept { return std::isfinite(v) ? v : fallback; }
/// Sorteio em [0, 1) do ponto `id`.
f32 random01(u32 seed, u32 id, u32 channel) noexcept {
    return std::clamp(shake::random(seed, static_cast<i64>(id), channel) * 0.5f + 0.5f, 0.0f, 0.999999f);
}

const EffectInstance* find(const Layer& layer, const char* key) noexcept {
    const EffectTypeId type = effect_type_id(key);
    for (const auto& e : layer.effects) if (e.enabled && e.type == type) return &e;
    return nullptr;
}

f64 local_time(const Layer& l, f64 time) noexcept {
    return time - static_cast<f64>(l.start.value) + static_cast<f64>(l.offset.value);
}

// --- Repetidor ---------------------------------------------------------------
void repeat_copies(const Composition& comp, const Layer& layer, const EffectInstance& effect, const SceneAsset& asset,
                   f64 time, std::vector<Copy>& out) {
    const auto values = repeat_layout::evaluate_model(layer, effect, local_time(layer, time));
    const u32 count = repeat_layout::model_count(values.data(), copy_cap(asset));
    const f64 fps = comp.fps() > 0.0 ? comp.fps() : 30.0;
    const f64 delay = static_cast<f64>(std::max(0.0f, finite_or(values[repeat_layout::Delay].as_float(), 0.0f))) * fps;
    const Mat4 layerWorld = world::world_3d_frac(comp, layer, time);
    out.reserve(out.size() + count);
    for (u32 i = 0; i < count; ++i) {
        const repeat_layout::Copy c = repeat_layout::sample_model(values.data(), &effect, i, count);
        const Vec3 radians = c.rotation * kDeg2Rad;
        // Atraso: a cópia repete o movimento da camada `rank` atrasos depois.
        const Mat4 world = delay > 0.0
            ? world::world_3d_frac(comp, layer, time - delay * static_cast<f64>(repeat_layout::rank(values.data(), i, count)))
            : layerWorld;
        Copy k;
        k.world = world * Mat4::translation(c.position)
            * (c.faceOut ? Mat4::from_quat(c.facing) * Mat4::from_quat(Quat::from_euler_zyx(radians.x, radians.y, radians.z))
                         : Mat4::from_quat(Quat::from_euler_zyx(radians.x, radians.y, radians.z)))
            * Mat4::scale(Vec3{c.scale});
        k.opacity = c.opacity;
        k.tint = c.tint;
        out.push_back(k);
    }
}

// --- Espalhar na superfície --------------------------------------------------
struct PointsEntry {
    std::weak_ptr<const SceneAsset> owner;
    const SceneAsset* asset = nullptr;
    u32 count = 0, seed = 0;
    f32 distance = 0.0f, slope = 180.0f;
    std::shared_ptr<const std::vector<SurfacePoint>> value;
    u64 used = 0;
};
std::mutex gMutex;
u64 gClock = 0;
std::vector<PointsEntry>& points_cache() { static auto* v = new std::vector<PointsEntry>(); return *v; }

const Primitive* primitive_of(const SceneAsset& asset, const SurfacePoint& p) noexcept {
    if (p.node >= asset.nodes.size()) return nullptr;
    const i32 m = asset.nodes[p.node].mesh;
    if (m < 0 || static_cast<usize>(m) >= asset.meshes.size()) return nullptr;
    const auto& prims = asset.meshes[static_cast<usize>(m)].primitives;
    return p.prim < prims.size() && static_cast<usize>(p.triangle) * 3 + 2 < prims[p.prim].indices.size() ? &prims[p.prim] : nullptr;
}

/// Ponto e normal geométrica (lado de fora, pelas normais do arquivo).
void surface_frame(const Primitive& p, const SurfacePoint& s, const Mat4& world, Vec3& position, Vec3& normal) noexcept {
    const u32 a = p.indices[static_cast<usize>(s.triangle) * 3], b = p.indices[static_cast<usize>(s.triangle) * 3 + 1],
              c = p.indices[static_cast<usize>(s.triangle) * 3 + 2];
    const f32 w = 1.0f - s.u - s.v;
    const Vec3 pa = world.transform_point(p.positions[a]), pb = world.transform_point(p.positions[b]), pc = world.transform_point(p.positions[c]);
    position = pa * w + pb * s.u + pc * s.v;
    normal = (pb - pa).cross(pc - pa).normalized();
    if (p.normals.size() == p.positions.size()) {
        const Vec3 n = p.normals[a] * w + p.normals[b] * s.u + p.normals[c] * s.v;
        const Vec3 smooth = (world.transform_point(n) - world.transform_point(Vec3{})).normalized();
        if (smooth.length_sq() > 0.5f) {
            if (smooth.dot(normal) < 0.0f) normal = -normal;
            // Curva: a normal suave; quina viva: a da face.
            if (smooth.dot(normal) > 0.5f) normal = smooth;
        }
    }
    if (normal.length_sq() < 0.5f) normal = Vec3{0, 1, 0};
}

std::shared_ptr<const std::vector<SurfacePoint>> build_points(const SceneAsset& asset, u32 count, u32 seed, f32 distance, f32 slope) {
    auto out = std::make_shared<std::vector<SurfacePoint>>();
    if (!asset.bounds.valid() || asset.volumetricCloud || !count) return out;
    struct Face { u32 node, prim, triangle; };
    std::vector<Face> faces;
    std::vector<f64> sum;
    f64 total = 0.0;
    const std::vector<Mat4> rest = asset.rest_world_matrices();
    const f32 upLimit = std::cos(std::clamp(slope, 0.0f, 180.0f) * kDeg2Rad) - 1e-4f;
    for (u32 n = 0; n < asset.nodes.size() && n < rest.size(); ++n) {
        const Node& node = asset.nodes[n];
        if (!node.inScene || node.mesh < 0 || static_cast<usize>(node.mesh) >= asset.meshes.size()) continue;
        const Mat4 world = node.skin >= 0 ? Mat4::identity() : rest[n];
        const auto& prims = asset.meshes[static_cast<usize>(node.mesh)].primitives;
        for (u32 k = 0; k < prims.size(); ++k) {
            const Primitive& p = prims[k];
            const i32 material = node.material_for(p);
            // O casco do contorno Cartoon não é superfície.
            if (material >= 0 && static_cast<usize>(material) < asset.materials.size()
                && asset.materials[static_cast<usize>(material)].toon == 2) continue;
            for (u32 t = 0; static_cast<usize>(t) * 3 + 2 < p.indices.size(); ++t) {
                const Vec3 a = world.transform_point(p.positions[p.indices[t * 3]]), b = world.transform_point(p.positions[p.indices[t * 3 + 1]]),
                           c = world.transform_point(p.positions[p.indices[t * 3 + 2]]);
                const f32 area = (b - a).cross(c - a).length() * 0.5f;
                if (!(area > 0.0f) || !std::isfinite(area)) continue;
                if (slope < 180.0f) {
                    Vec3 position, normal;
                    surface_frame(p, SurfacePoint{n, k, t, 0, 0.3333f, 0.3333f}, world, position, normal);
                    if (normal.y < upLimit) continue;
                }
                total += static_cast<f64>(area);
                faces.push_back(Face{n, k, t});
                sum.push_back(total);
            }
        }
    }
    if (faces.empty()) return out;
    const Vec3 ext = asset.bounds.extent();
    const f32 cell = std::max({ext.x, ext.y, ext.z}) * std::max(distance, 0.0f);
    std::unordered_map<u64, std::vector<Vec3>> grid;
    auto key = [](i64 x, i64 y, i64 z) {
        return (static_cast<u64>(x) & 0x1FFFFFu) | ((static_cast<u64>(y) & 0x1FFFFFu) << 21) | ((static_cast<u64>(z) & 0x1FFFFFu) << 42);
    };
    out->reserve(count);
    // O ponto depende só do próprio número: pedir mais cópias acrescenta, não
    // embaralha as que já estavam.
    const u32 tries = cell > 0.0f ? count * 12u : count;
    for (u32 id = 0; id < tries && out->size() < count; ++id) {
        const f64 pick = static_cast<f64>(random01(seed, id, 40)) * total
                       + static_cast<f64>(random01(seed, id, 41)) * total * 5.9e-8;
        const usize f = std::min<usize>(static_cast<usize>(std::upper_bound(sum.begin(), sum.end(), pick) - sum.begin()), faces.size() - 1);
        f32 u = random01(seed, id, 42), v = random01(seed, id, 43);
        if (u + v > 1.0f) { u = 1.0f - u; v = 1.0f - v; }
        const SurfacePoint s{faces[f].node, faces[f].prim, faces[f].triangle, id, u, v};
        if (cell > 0.0f) {
            const Node& node = asset.nodes[s.node];
            Vec3 p, n;
            surface_frame(*primitive_of(asset, s), s, node.skin >= 0 ? Mat4::identity() : rest[s.node], p, n);
            const i64 cx = static_cast<i64>(std::floor(p.x / cell)), cy = static_cast<i64>(std::floor(p.y / cell)), cz = static_cast<i64>(std::floor(p.z / cell));
            bool free = true;
            for (i64 dz = -1; dz <= 1 && free; ++dz) for (i64 dy = -1; dy <= 1 && free; ++dy) for (i64 dx = -1; dx <= 1 && free; ++dx)
                if (const auto it = grid.find(key(cx + dx, cy + dy, cz + dz)); it != grid.end())
                    for (const Vec3& o : it->second) if ((o - p).length_sq() < cell * cell) { free = false; break; }
            if (!free) continue;
            grid[key(cx, cy, cz)].push_back(p);
        }
        out->push_back(s);
    }
    return out;
}

/// Giro mais curto que leva `from` a `to` (unitários).
Quat arc(Vec3 from, Vec3 to) noexcept {
    const f32 d = from.dot(to);
    if (d < -0.99999f) {
        const Vec3 side = (std::fabs(from.x) < 0.8f ? Vec3{1, 0, 0} : Vec3{0, 0, 1}).cross(from).normalized();
        return Quat{side.x, side.y, side.z, 0.0f};
    }
    const Vec3 c = from.cross(to);
    return Quat{c.x, c.y, c.z, 1.0f + d}.normalized();
}

/// Camada que serve de superfície: outra camada 3D da composição.
const Layer* surface_layer(const Composition& comp, const Layer& layer, const EffectInstance& effect) noexcept {
    if (kSurface >= effect.params.size() || !effect.params[kSurface].constant.ref) return nullptr;
    const Layer* target = comp.layer(LayerId::unpack(effect.params[kSurface].constant.ref));
    return target && target != &layer && target->kind == LayerKind::Model3D ? target : nullptr;
}

bool surface_copies(const Composition& comp, const Layer& layer, const EffectInstance& effect, const SceneAsset& asset,
                    f64 time, const Access& access, std::vector<Copy>& out) {
    const Layer* target = surface_layer(comp, layer, effect);
    if (!target || !access.asset) return false;
    const std::shared_ptr<const SceneAsset> surface = access.asset(*target);
    if (!surface) return false;
    const ParameterRegistry& reg = surface_parameters();
    const f64 local = local_time(layer, time);
    auto at = [&](u32 i) { return evaluate_param_f(layer.tracks, effect, i, reg.at(i), local); };
    auto f = [&](u32 i, f32 fallback) { return finite_or(at(i).as_float(), fallback); };
    const u32 wanted = std::min(static_cast<u32>(std::max(1, at(kCount).as_int())), copy_cap(asset));
    const u32 seed = static_cast<u32>(std::clamp(at(kSeed).as_int(), 0, 9999));
    const auto points = surface_points(surface, wanted, seed, f(kDistance, 0.0f) * 0.01f, f(kSlope, 180.0f));
    if (points->empty()) return true;   // nada passa no filtro: nenhuma cópia

    std::vector<Mat4> nodeWorld;
    if (access.pose) access.pose(*target, *surface, time, nodeWorld);
    if (nodeWorld.size() != surface->nodes.size()) nodeWorld = surface->rest_world_matrices();

    // Posição e normal na cena da superfície, com os deformadores dela.
    Primitive spots;
    spots.positions.resize(points->size());
    spots.normals.resize(points->size());
    for (usize i = 0; i < points->size(); ++i) {
        const SurfacePoint& s = (*points)[i];
        const Primitive* p = primitive_of(*surface, s);
        if (!p) continue;
        surface_frame(*p, s, surface->nodes[s.node].skin >= 0 ? Mat4::identity() : nodeWorld[s.node], spots.positions[i], spots.normals[i]);
    }
    if (const auto stack = deform3d::evaluate(*target, local_time(*target, time), comp.fps())) {
        deform3d::Streams moved;
        if (deform3d::deform_primitive(spots, *stack, Mat4::identity(), surface->bounds, nullptr, nullptr, moved)) {
            spots.positions.swap(moved.positions);
            spots.normals.swap(moved.normals);
        }
    }

    const Mat4 worldFromSurface = world::world_3d_frac(comp, *target, time) * layer_from_model(target->model);
    // O objeto entra com o próprio giro e escala; a posição dele é o ponto.
    Mat4 own = world::world_3d_frac(comp, layer, time);
    own.col[3] = Vec4{0, 0, 0, 1};
    const f32 halfHeight = asset.bounds.valid() ? asset.bounds.extent().y * 0.5f * layer.model.unitScale : 0.0f;
    const Mat4 rest = at(kRest).as_bool() ? Mat4::translation(Vec3{0, -halfHeight, 0}) : Mat4::identity();
    const f32 align = std::clamp(f(kAlign, 100.0f) * 0.01f, 0.0f, 1.0f), offset = f(kOffset, 0.0f);
    const f32 scale = std::max(0.0f, f(kScale, 20.0f) * 0.01f), scaleRandom = std::clamp(f(kScaleRandom, 0.0f) * 0.01f, 0.0f, 1.0f);
    const f32 spin = f(kSpin, 0.0f) * kDeg2Rad, spinRandom = f(kSpinRandom, 0.0f) * kDeg2Rad, tilt = f(kTilt, 0.0f) * kDeg2Rad;
    const f32 progress = std::clamp(f(kProgress, 100.0f) * 0.01f, 0.0f, 1.0f), stagger = std::clamp(f(kStagger, 55.0f) * 0.01f, 0.0f, 0.95f);
    const f32 mix = std::clamp(f(kColorMix, 0.0f) * 0.01f, 0.0f, 1.0f);
    const Vec4 ca = at(kColorStart).as_color(), cb = at(kColorEnd).as_color();
    const f32 span = static_cast<f32>(std::max<usize>(1, points->size() - 1));
    out.reserve(out.size() + points->size());
    std::vector<std::pair<u32, Copy>> toned;
    toned.reserve(points->size());
    for (usize i = 0; i < points->size(); ++i) {
        const u32 id = (*points)[i].id;
        // 16 tons: cópias da mesma cor continuam num desenho só.
        const u32 tone = std::min(15u, static_cast<u32>(random01(seed, id, 48) * 16.0f));
        Copy k;
        const f32 a = std::clamp((progress - static_cast<f32>(i) / span * stagger) / (1.0f - stagger), 0.0f, 1.0f);
        const f32 grow = a * a * (3.0f - 2.0f * a);
        const f32 s = scale * (1.0f - scaleRandom * random01(seed, id, 44)) * grow;
        if (!(s > 1e-4f)) k.opacity = 0.0f;
        const Vec3 position = worldFromSurface.transform_point(spots.positions[i]);
        const Vec3 normal = (worldFromSurface.transform_point(spots.positions[i] + spots.normals[i]) - position).normalized();
        const Vec3 up{0, -1, 0};
        const Quat facing = Quat::slerp(Quat::identity(), arc(up, normal.length_sq() > 0.5f ? normal : up), align);
        const Quat turn = Quat::from_axis_angle(Vec3{0, 1, 0}, spin + spinRandom * shake::random(seed, id, 45));
        const Quat lean = tilt != 0.0f
            ? Quat::from_euler_zyx(tilt * shake::random(seed, id, 46), 0.0f, tilt * shake::random(seed, id, 47)) : Quat::identity();
        k.world = Mat4::translation(position + normal * offset) * Mat4::from_quat(facing * lean * turn)
                * Mat4::scale(Vec3{std::max(s, 1e-4f)}) * own * rest;
        if (mix > 0.0f) {
            const f32 t = static_cast<f32>(tone) / 15.0f;
            k.tint = Vec4{lerpf(Color::srgb_to_linear(ca.x), Color::srgb_to_linear(cb.x), t),
                          lerpf(Color::srgb_to_linear(ca.y), Color::srgb_to_linear(cb.y), t),
                          lerpf(Color::srgb_to_linear(ca.z), Color::srgb_to_linear(cb.z), t), mix};
        }
        toned.emplace_back(tone, k);
    }
    // Juntas por tom (a ordem não depende da intensidade da cor: o desfoque de
    // movimento casa as cópias pelo índice).
    std::stable_sort(toned.begin(), toned.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& [tone, copy] : toned) out.push_back(std::move(copy));
    return true;
}

void place(const Composition& comp, const Layer& layer, const SceneAsset& asset, f64 time, const Access& access,
           std::vector<Copy>& out) {
    out.clear();
    if (const EffectInstance* scatter = find(layer, kSurfaceKey))
        if (surface_copies(comp, layer, *scatter, asset, time, access, out)) return;
    if (const EffectInstance* repeat = repeat_layout::active(layer, repeat_layout::kModelKey)) {
        repeat_copies(comp, layer, *repeat, asset, time, out);
        return;
    }
    out.push_back(Copy{world::world_3d_frac(comp, layer, time), 1.0f, Vec4{}});
}

} // namespace

Mat4 layer_from_model(const Model3DData& m) noexcept {
    Mat4 flip;
    flip.col[1] = Vec4{0, -1, 0, 0};
    flip.col[2] = Vec4{0, 0, -1, 0};
    return flip * Mat4::scale(Vec3{m.unitScale, m.unitScale, m.unitScale}) * Mat4::translation(-m.pivot);
}

void set_device_tier(DeviceTier tier) noexcept { gTier.store(static_cast<u8>(tier), std::memory_order_relaxed); }

u32 copy_cap_for(DeviceTier tier, u64 triangles, u32 draws) noexcept {
    struct Limit { u32 copies; u64 triangles; u32 draws; };
    static constexpr Limit limits[]{{128, 1'500'000, 1200}, {300, 4'000'000, 2500}, {600, 8'000'000, 5000}, {1000, 16'000'000, 9000}};
    const Limit& l = limits[std::min<usize>(static_cast<usize>(tier), 3)];
    u64 cap = l.copies;
    if (triangles) cap = std::min<u64>(cap, l.triangles / triangles);
    if (draws) cap = std::min<u64>(cap, l.draws / draws);
    return static_cast<u32>(std::max<u64>(cap, repeat_layout::kMaxCopies));
}

u32 copy_cap(const SceneAsset& asset) noexcept {
    u64 triangles = 0;
    u32 draws = 0;
    for (const Node& n : asset.nodes) {
        if (!n.inScene || n.mesh < 0 || static_cast<usize>(n.mesh) >= asset.meshes.size()) continue;
        for (const Primitive& p : asset.meshes[static_cast<usize>(n.mesh)].primitives) { triangles += p.triangle_count(); ++draws; }
    }
    return copy_cap_for(static_cast<DeviceTier>(gTier.load(std::memory_order_relaxed)), triangles, draws);
}

bool active(const Layer& layer, const SceneAsset& asset) {
    if (repeat_layout::active(layer, repeat_layout::kModelKey) || find(layer, kSurfaceKey)) return true;
    if (!physics3d::find(layer)) return false;
    std::vector<u32> parts;   // com partes, a física move os nós (Physics3D)
    physics3d::part_bodies(asset, parts);
    return parts.empty();
}

bool moves(const Composition& comp, const Layer& layer) noexcept {
    if (physics3d::find(layer) || force_field3d::present(comp)) return true;
    if (const EffectInstance* scatter = find(layer, kSurfaceKey))
        if (const Layer* target = surface_layer(comp, layer, *scatter))
            return target->animated() || !target->effects.empty() || target->parent.valid();
    return false;
}

void evaluate(const Composition& comp, const Layer& layer, const SceneAsset& asset, f64 time, const Access& access,
              std::vector<Copy>& out) {
    const EffectInstance* physics = physics3d::find(layer);
    if (physics) {
        const f64 local = local_time(layer, time);
        const auto clock = physics3d::clock(layer, *physics, local, comp.fps());
        if (clock.running) {
            // A queda parte da pose do começo: o que a camada faria depois não vale.
            place(comp, layer, asset, time - local + clock.startFrame, access, out);
            if (!asset.bounds.valid()) return;
            const bool sphere = physics3d::use_sphere(layer, *physics, asset);
            const Mat4 model = layer_from_model(layer.model);
            const Vec3 center = asset.bounds.center(), half = asset.bounds.extent() * 0.5f;
            std::vector<physics3d::BodyDesc> bodies;
            std::vector<usize> which;
            const u32 cap = physics3d::body_cap();
            for (usize i = 0; i < out.size() && bodies.size() < cap; ++i) {
                if (!(out[i].opacity > 0.0f)) continue;
                const auto d = physics3d::describe(out[i].world * model, center, half, sphere);
                if (!std::isfinite(d.center.length_sq()) || !(d.half.length() > 0.0f)) continue;
                bodies.push_back(d);
                which.push_back(i);
            }
            std::vector<physics3d::Pose> poses;
            physics3d::sample_cached(bodies, physics3d::settings(comp, layer, *physics), clock.seconds, poses);
            for (usize i = 0; i < which.size(); ++i)
                out[which[i]].world = physics3d::delta(bodies[i], poses[i]) * out[which[i]].world;
            return;
        }
    }
    place(comp, layer, asset, time, access, out);
    force_field3d::move_copies(comp, layer, time, out);   // cada cópia é um objeto do Campo de força
}

std::shared_ptr<const std::vector<SurfacePoint>> surface_points(const std::shared_ptr<const SceneAsset>& surface, u32 count,
                                                                u32 seed, f32 distance, f32 slope) {
    static const auto none = std::make_shared<const std::vector<SurfacePoint>>();
    if (!surface) return none;
    std::lock_guard<std::mutex> lock(gMutex);
    auto& cache = points_cache();
    std::erase_if(cache, [](const PointsEntry& e) { return e.owner.expired(); });
    for (PointsEntry& e : cache)
        if (e.asset == surface.get() && e.count == count && e.seed == seed && e.distance == distance && e.slope == slope) {
            e.used = ++gClock;
            return e.value;
        }
    if (cache.size() >= 8)
        cache.erase(std::min_element(cache.begin(), cache.end(), [](const auto& a, const auto& b) { return a.used < b.used; }));
    auto value = build_points(*surface, count, seed, distance, slope);
    cache.push_back(PointsEntry{surface, surface.get(), count, seed, distance, slope, value, ++gClock});
    return value;
}

void clear_cache() noexcept {
    std::lock_guard<std::mutex> lock(gMutex);
    points_cache().clear();
}

// =============================================================================
// Parâmetros do "Espalhar na superfície"
// =============================================================================
void declare_surface_parameters(ParameterRegistry& p) {
    constexpr u16 kAnimPct = kParamAnimatable | kParamPercent;
    p.add_layer_ref("surface", "Superfície");                                                   // 0
    p.set_tip(kSurface, "Escolha o objeto 3D que recebe as cópias desta camada.");
    p.add_int("count", "Quantidade", 60, 1, 1000, kParamNone);                                  // 1
    p.add_int("seed", "Semente", 1, 0, 9999, kParamNone);                                       // 2
    p.add_float("distance", "Distância mínima", 0.0f, 0.0f, 50.0f, kParamPercent, "%");         // 3
    p.add_float("slope", "Inclinação máxima", 180.0f, 0.0f, 180.0f, kParamNone, "°");           // 4
    p.add_float("align", "Seguir a superfície", 100.0f, 0.0f, 100.0f, kAnimPct, "%");           // 5
    p.add_float("offset", "Distância da superfície", 0.0f, -500.0f, 500.0f, kParamAnimatable | kParamPixels, "px");   // 6
    p.typed_range(-10000.0f, 10000.0f);
    p.add_float("scale", "Escala", 20.0f, 0.0f, 200.0f, kAnimPct, "%");                         // 7
    p.typed_range(0.0f, 2000.0f);
    p.add_float("scale_random", "Variação de escala", 30.0f, 0.0f, 100.0f, kAnimPct, "%");      // 8
    p.add_angle("spin", "Girar", 0.0f);                                                         // 9
    p.add_float("spin_random", "Variação de rotação", 180.0f, 0.0f, 180.0f, kParamAnimatable, "°");   // 10
    p.add_float("tilt", "Inclinar ao acaso", 0.0f, 0.0f, 90.0f, kParamAnimatable, "°");         // 11
    p.add_bool("rest", "Apoiar na superfície", true, kParamNone);                               // 12
    p.add_float("progress", "Revelação", 100.0f, 0.0f, 100.0f, kAnimPct, "%");                  // 13
    p.add_float("stagger", "Intervalo entre cópias", 55.0f, 0.0f, 95.0f, kAnimPct, "%");        // 14
    p.add_color("color_start", "Cor inicial", Vec4{0.18f, 0.63f, 1.0f, 1.0f});                  // 15
    p.add_color("color_end", "Cor final", Vec4{1.0f, 0.28f, 0.55f, 1.0f});                      // 16
    p.add_float("color_mix", "Intensidade da cor", 0.0f, 0.0f, 100.0f, kAnimPct, "%");          // 17
    p.add_section("surface_points", "Cópias na superfície", {kCount, kSeed, kDistance, kSlope});
    p.add_section("surface_pose", "Posição e escala", {kAlign, kOffset, kScale, kScaleRandom, kSpin, kSpinRandom, kTilt, kRest});
    p.add_section("surface_reveal", "Escalonar", {kProgress, kStagger}, kInvalidIndex, false);
    p.add_section("surface_colors", "Cores das cópias", {kColorStart, kColorEnd, kColorMix}, kInvalidIndex, false);
}

const ParameterRegistry& surface_parameters() {
    static const ParameterRegistry* reg = [] {
        auto* r = new ParameterRegistry();
        declare_surface_parameters(*r);
        return r;
    }();
    return *reg;
}

} // namespace aurea::scene3d::copies3d
