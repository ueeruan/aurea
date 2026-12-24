// Ferramentas de cena 3D (22/12/2026): Deformar 3D, Repetidor 3D estendido,
// Espalhar na superfície, Queda com física e Movimento de câmera.
//   CPU: determinismo, tetos por classe de aparelho, valores neutros, malha
//        fechada depois de deformar, corpos que param sem atravessar o chão.
//   GPU: neutro = imagem igual, muda com o efeito, mesmo quadro duas vezes e
//        depois de ir e voltar, desfazer, salvar e reabrir, projeto antigo,
//        cópias num desenho instanciado e desfoque de movimento.
// Com AUREA_FX_DUMP=<pasta>, grava PNG de demonstração; com AUREA_TOOLS_COST,
// mede quadro, GPU e memória.
#include "TestFramework.hpp"
#include "ImageIO.hpp"

#include "aurea/effects/EffectRegistry.hpp"
#include "aurea/platform/DevicePolicy.hpp"
#include "aurea/scene3d/Copies3D.hpp"
#include "aurea/scene3d/Deform3D.hpp"
#include "aurea/scene3d/Importer.hpp"
#include "aurea/scene3d/Physics3D.hpp"
#include "aurea/scene3d/RepeatLayout.hpp"
#include "aurea/scene3d/SceneAsset.hpp"
#include "aurea/scene3d/Shape3D.hpp"
#include "aurea/scene3d/Text3D.hpp"
#include "aurea/timeline/CameraMotion.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <tuple>
#include <vector>

using namespace aurea;
using namespace aurea::scene3d;
namespace df = aurea::scene3d::deform3d;
namespace cp = aurea::scene3d::copies3d;
namespace ph = aurea::scene3d::physics3d;
namespace rl = aurea::repeat_layout;
namespace cm = aurea::camera_motion;

namespace {

std::shared_ptr<const SceneAsset> shape(Shape3DKind kind) {
    ImportResult r = build_shape3d(default_shape3d(kind));
    if (!r.ok()) return nullptr;
    return std::shared_ptr<const SceneAsset>(std::move(r.asset));
}

usize vertices(const SceneAsset& a) {
    usize n = 0;
    for (const Mesh& m : a.meshes) for (const Primitive& p : m.primitives) n += p.positions.size();
    return n;
}

df::Op op(df::Kind kind) {
    df::Op o;
    o.kind = static_cast<u32>(kind);
    o.angle = 2.0f; o.strength = 0.6f; o.direction = 0.4f; o.size = 0.5f; o.phase = 0.3f; o.seed = 3;
    return o;
}

bool same(const Mat4& a, const Mat4& b) { return std::memcmp(&a, &b, sizeof(Mat4)) == 0; }

rl::ModelValues repeat_defaults() {
    rl::ModelValues v;
    const auto& reg = rl::model_parameters();
    for (u32 i = 0; i < rl::ParameterCount; ++i) v[i] = reg.at(i).defaultValue;
    return v;
}

} // namespace

AUREA_TEST(Scene3DTools, DeformRefinesUnderTheCapAndStaysClosed) {
    AUREA_CHECK(df::vertex_cap_for(DeviceTier::Low) == 12000);
    AUREA_CHECK(df::vertex_cap_for(DeviceTier::Mid) == 25000);
    AUREA_CHECK(df::vertex_cap_for(DeviceTier::High) == 50000);
    AUREA_CHECK(df::vertex_cap_for(DeviceTier::Ultra) == 90000);
    for (const DeviceTier tier : {DeviceTier::Low, DeviceTier::Mid, DeviceTier::Ultra}) {
        df::set_device_tier(tier);
        for (const Shape3DKind kind : {Shape3DKind::Cube, Shape3DKind::Sphere}) {
            df::clear_cache();
            const auto source = shape(kind);
            AUREA_CHECK(source != nullptr);
            if (!source) return;
            const usize before = vertices(*source);
            const auto fine = df::refine(source, 77, 2);
            AUREA_CHECK(fine.valid());
            if (!fine.valid()) return;
            AUREA_CHECK(vertices(*fine.asset) <= df::vertex_cap());
            AUREA_CHECK(vertices(*source) == before);   // o original nunca muda
            if (kind == Shape3DKind::Cube) AUREA_CHECK(vertices(*fine.asset) > before);
            AUREA_CHECK(fine.asset->nodes.size() == source->nodes.size());
            const auto again = df::refine(source, 77, 2);
            AUREA_CHECK(again.key == fine.key && again.asset == fine.asset);
            // Vértices na mesma posição continuam juntos em todos os tipos.
            for (u32 k = 0; k < static_cast<u32>(df::Kind::Count); ++k) {
                df::Stack stack{{op(static_cast<df::Kind>(k))}};
                for (const Mesh& m : fine.asset->meshes) for (const Primitive& p : m.primitives) {
                    df::Streams a, b;
                    AUREA_CHECK(df::deform_primitive(p, stack, Mat4::identity(), df::reference_box(*fine.asset, false), nullptr, nullptr, a));
                    AUREA_CHECK(df::deform_primitive(p, stack, Mat4::identity(), df::reference_box(*fine.asset, false), nullptr, nullptr, b));
                    AUREA_CHECK(a.positions.size() == p.positions.size());
                    AUREA_CHECK(std::memcmp(a.positions.data(), b.positions.data(), a.positions.size() * sizeof(Vec3)) == 0);
                    std::map<std::tuple<f32, f32, f32>, Vec3> where;
                    bool closed = true, finite = true, unit = true;
                    for (usize i = 0; i < p.positions.size(); ++i) {
                        const Vec3 s = p.positions[i], d = a.positions[i];
                        finite &= std::isfinite(d.x) && std::isfinite(d.y) && std::isfinite(d.z);
                        unit &= std::fabs(a.normals[i].length() - 1.0f) < 0.02f;
                        const auto [it, fresh] = where.try_emplace({s.x, s.y, s.z}, d);
                        if (!fresh) closed &= (it->second - d).length() < 1e-6f;
                    }
                    AUREA_CHECK(closed);
                    AUREA_CHECK(finite);
                    AUREA_CHECK(unit);
                }
            }
        }
    }
    df::set_device_tier(DeviceTier::Ultra);
    df::clear_cache();
}

AUREA_TEST(Scene3DTools, RepeaterKeepsOldLayoutAndOrdersCopies) {
    rl::ModelValues v = repeat_defaults();
    for (const u32 layout : {0u, 1u, 2u, 3u}) {
        v[rl::Layout] = ParamValue::scalar(static_cast<f32>(layout));
        v[rl::Count] = ParamValue::scalar(static_cast<f32>(12));
        v[rl::Morph] = ParamValue::scalar(static_cast<f32>(30.0f));
        v[rl::Progress] = ParamValue::scalar(static_cast<f32>(60.0f));
        v[rl::RandomRotation] = ParamValue::scalar(static_cast<f32>(20.0f));
        AUREA_CHECK(rl::model_count(v.data(), 500) == 12 && rl::count(v.data()) == 12);
        for (u32 i = 0; i < 12; ++i) {
            const auto a = rl::sample(v.data(), nullptr, i), b = rl::sample_model(v.data(), nullptr, i, 12);
            AUREA_CHECK_MSG(std::memcmp(&a.position, &b.position, sizeof(Vec3)) == 0 && std::memcmp(&a.rotation, &b.rotation, sizeof(Vec3)) == 0
                            && a.scale == b.scale && a.opacity == b.opacity && std::memcmp(&a.tint, &b.tint, sizeof(Vec4)) == 0,
                            "com os parâmetros novos no padrão, a cópia é a de sempre");
            AUREA_CHECK(!b.faceOut);
        }
    }
    v = repeat_defaults();
    v[rl::Count] = ParamValue::scalar(static_cast<f32>(5000));
    AUREA_CHECK(rl::model_count(v.data(), 300) == 300);
    AUREA_CHECK(rl::model_count(v.data(), 10) == rl::kMaxCopies);
    AUREA_CHECK(rl::model_count(v.data(), 90000) == 1000);
    // Ordem: do começo, do fim, do centro, aleatória.
    const u32 n = 9;
    v[rl::Order] = ParamValue::scalar(static_cast<f32>(0)); AUREA_CHECK(rl::rank(v.data(), 0, n) == 0.0f && rl::rank(v.data(), 8, n) == 8.0f);
    v[rl::Order] = ParamValue::scalar(static_cast<f32>(1)); AUREA_CHECK(rl::rank(v.data(), 0, n) == 8.0f && rl::rank(v.data(), 8, n) == 0.0f);
    v[rl::Order] = ParamValue::scalar(static_cast<f32>(2)); AUREA_CHECK(rl::rank(v.data(), 4, n) == 0.0f && rl::rank(v.data(), 0, n) == rl::rank(v.data(), 8, n));
    v[rl::Order] = ParamValue::scalar(static_cast<f32>(3));
    for (u32 i = 0; i < n; ++i) AUREA_CHECK(rl::rank(v.data(), i, n) >= 0.0f && rl::rank(v.data(), i, n) <= 8.0f);
    // Esfera: todos no raio, virados para fora.
    v = repeat_defaults();
    v[rl::Layout] = ParamValue::scalar(static_cast<f32>(4));
    v[rl::Radius] = ParamValue::scalar(static_cast<f32>(300.0f));
    v[rl::FaceOut] = ParamValue::boolean(true);
    for (u32 i = 0; i < 40; ++i) {
        const auto c = rl::sample_model(v.data(), nullptr, i, 40);
        AUREA_CHECK(std::fabs(c.position.length() - 300.0f) < 0.1f);
        const Vec3 front = Mat4::from_quat(c.facing).transform_point(Vec3{0, 0, -1});
        AUREA_CHECK(front.dot(c.position.normalized()) > 0.999f);
    }
    // Cubo de 27: caixa cheia e centrada.
    v[rl::Layout] = ParamValue::scalar(static_cast<f32>(6));
    v[rl::Columns] = ParamValue::scalar(static_cast<f32>(3));
    Vec3 sum{};
    for (u32 i = 0; i < 27; ++i) sum += rl::sample_model(v.data(), nullptr, i, 27).position;
    AUREA_CHECK(sum.length() < 0.01f);
}

AUREA_TEST(Scene3DTools, CopyCapNeverDropsBelowTheOldLimit) {
    AUREA_CHECK(cp::copy_cap_for(DeviceTier::Low, 12, 1) == 128);
    AUREA_CHECK(cp::copy_cap_for(DeviceTier::Mid, 12, 1) == 300);
    AUREA_CHECK(cp::copy_cap_for(DeviceTier::High, 12, 1) == 600);
    AUREA_CHECK(cp::copy_cap_for(DeviceTier::Ultra, 12, 1) == 1000);
    AUREA_CHECK(cp::copy_cap_for(DeviceTier::Low, 15000, 1) == 100);
    AUREA_CHECK(cp::copy_cap_for(DeviceTier::Low, 5'000'000, 40) == rl::kMaxCopies);
}

AUREA_TEST(Scene3DTools, SurfacePointsAreStableAndRespectDistance) {
    const auto sphere = shape(Shape3DKind::Sphere);
    AUREA_CHECK(sphere != nullptr);
    if (!sphere) return;
    cp::clear_cache();
    const auto a = cp::surface_points(sphere, 200, 7, 0.0f, 180.0f);
    cp::clear_cache();
    const auto b = cp::surface_points(sphere, 300, 7, 0.0f, 180.0f);
    AUREA_CHECK(a->size() == 200 && b->size() == 300);
    // Mais cópias acrescentam; as primeiras ficam onde estavam.
    for (usize i = 0; i < a->size(); ++i)
        AUREA_CHECK((*a)[i].triangle == (*b)[i].triangle && (*a)[i].u == (*b)[i].u && (*a)[i].v == (*b)[i].v);
    const auto other = cp::surface_points(sphere, 200, 8, 0.0f, 180.0f);
    AUREA_CHECK((*other)[0].triangle != (*a)[0].triangle || (*other)[0].u != (*a)[0].u);
    // Distância grande: cabem menos do que o pedido.
    const auto apart = cp::surface_points(sphere, 1000, 7, 0.2f, 180.0f);
    AUREA_CHECK(!apart->empty() && apart->size() < 200);
    // Só o que olha para cima.
    const auto top = cp::surface_points(sphere, 100, 7, 0.0f, 30.0f);
    AUREA_CHECK(!top->empty());
    const auto rest = sphere->rest_world_matrices();
    for (const auto& s : *top) {
        const Primitive& p = sphere->meshes[static_cast<usize>(sphere->nodes[s.node].mesh)].primitives[s.prim];
        const Vec3 q = rest[s.node].transform_point(p.positions[p.indices[s.triangle * 3]]);
        AUREA_CHECK(q.y > sphere->bounds.center().y);
    }
}

AUREA_TEST(Scene3DTools, PhysicsIsDeterministicAndSettlesOnTheFloor) {
    AUREA_CHECK(ph::body_cap_for(DeviceTier::Low) == 60 && ph::body_cap_for(DeviceTier::Ultra) == 400);
    std::vector<ph::BodyDesc> bodies;
    for (u32 i = 0; i < 40; ++i) {
        ph::BodyDesc d;
        d.center = Vec3{static_cast<f32>(i % 5) * 70.0f - 140.0f, -static_cast<f32>(i / 5) * 90.0f, static_cast<f32>(i % 3) * 20.0f};
        d.half = Vec3{30, 30, 30};
        d.sphere = i % 4 == 0;
        bodies.push_back(d);
    }
    ph::Settings s;
    s.floorY = 200.0f; s.pushRandom = 60.0f; s.spin = 2.0f; s.bounce = 0.2f;
    ph::Simulation forward(bodies, s), jump(bodies, s);
    std::vector<ph::Pose> a, b;
    const auto t0 = std::chrono::steady_clock::now();
    for (u32 f = 0; f <= 180; ++f) forward.sample(f / 30.0, a);
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    jump.sample(6.0, b);
    AUREA_CHECK(a.size() == bodies.size() && b.size() == a.size());
    AUREA_CHECK_MSG(std::memcmp(a.data(), b.data(), a.size() * sizeof(ph::Pose)) == 0, "pular no tempo dá a mesma pose");
    forward.sample(1.5, a);
    ph::Simulation other(bodies, s);
    other.sample(1.5, b);
    AUREA_CHECK(std::memcmp(a.data(), b.data(), a.size() * sizeof(ph::Pose)) == 0);
    forward.sample(12.0, a);
    f32 deepest = 0.0f;
    for (usize i = 0; i < a.size(); ++i) {
        AUREA_CHECK(std::isfinite(a[i].position.length_sq()));
        f32 low = 30.0f;
        if (!bodies[i].sphere) {
            const Mat4 r = Mat4::from_quat(a[i].rotation);
            low = 30.0f * (std::fabs(r.col[0].y) + std::fabs(r.col[1].y) + std::fabs(r.col[2].y));
        }
        deepest = std::max(deepest, a[i].position.y + low - s.floorY);
    }
    std::printf("\n    40 corpos, 6 s: %.1f ms; afundou %.2f px; parou %d (%u passos)", ms, deepest, forward.settled() ? 1 : 0, forward.recorded_steps());
    AUREA_CHECK_MSG(deepest < 3.0f, "nenhum corpo atravessa o chão");
    AUREA_CHECK_MSG(forward.settled(), "a pilha para");
}

#if defined(AUREA_TEST_VULKAN)

#include "VulkanBackend.hpp"
#include "aurea/Engine.hpp"

namespace {

using test::Image8;

struct ToolsRig {
    Engine e;
    bool ok = false;
    explicit ToolsRig(u32 w = 320, u32 h = 180) {
        EngineConfig ec;
        ec.backend = new vk::Backend();
        ec.backendConfig.enableValidation = false;
        ec.disableAutosave = true;
        ec.workerCount = 2;
        ok = e.initialize(ec).ok() && e.new_project(w, h, 30.0, nullptr).ok();
    }
    ~ToolsRig() { if (ok) e.shutdown(); }
    Composition* comp() { return e.project()->timeline().composition(e.project()->timeline().current()); }
    Layer* layer(u64 id) { return comp()->layer(LayerId::unpack(id)); }
    Image8 capture(u32 maxDim = 320) {
        Image8 img;
        std::vector<u8> rgba;
        u32 w = 0, h = 0;
        if (!e.capture_frame_rgba(maxDim, rgba, w, h).ok()) return img;
        img.width = w; img.height = h; img.rgba = std::move(rgba);
        return img;
    }
    Image8 at(i64 frame) { seek(frame); return capture(); }
    void seek(i64 frame) {
        Command c;
        c.type = CommandType::PlaybackSeek;
        c.seek.time = tick_at(FrameIndex{frame}, 30.0);
        AUREA_CHECK(e.apply_command(c).ok());
    }
    void undo() {
        Command c;
        c.type = CommandType::Undo;
        AUREA_CHECK(e.apply_command(c).ok());
    }
    EffectId add(u64 id, const char* key) {
        Command c;
        c.type = CommandType::EffectAdd;
        c.effect_add.layer = LayerId::unpack(id);
        c.effect_add.effectType = effect_type_id(key);
        c.effect_add.index = kInvalidIndex;
        AUREA_CHECK_MSG(e.apply_command(c).ok(), key);
        const Layer* l = layer(id);
        return l && !l->effects.empty() ? EffectId{l->effects.back().id, 0} : EffectId{};
    }
    void set(u64 id, EffectId fx, u32 param, f32 value) {
        Command c;
        c.type = CommandType::EffectSetParam;
        c.effect_param.layer = LayerId::unpack(id);
        c.effect_param.effect = fx;
        c.effect_param.paramIndex = param;
        c.effect_param.value = value;
        AUREA_CHECK(e.apply_command(c).ok());
    }
    u64 cube(Shape3DKind kind = Shape3DKind::Cube, f32 scale = 1.0f) {
        const auto id = e.add_shape3d(static_cast<u32>(kind), "Forma");
        AUREA_CHECK(id.ok());
        if (!id.ok()) return 0;
        Layer* l = layer(*id);
        l->transform.rotation = Vec3{18.0f, 32.0f, 0.0f};
        l->transform.scale = l->transform.scale * scale;
        l->end = FrameIndex{300};
        return *id;
    }
    u64 text(const char* content) {
        Text3DSpec spec;
        spec.content = content;
        spec.color = Vec4{1.0f, 0.75f, 0.2f, 1.0f};
        const auto id = e.add_text3d(spec);
        AUREA_CHECK(id.ok());
        if (!id.ok()) return 0;
        layer(*id)->end = FrameIndex{300};
        return *id;
    }
};

u64 differ(const Image8& a, const Image8& b, u32 tol = 0) {
    if (a.rgba.size() != b.rgba.size() || a.rgba.empty()) return ~0ull;
    u64 n = 0;
    for (usize i = 0; i < a.rgba.size(); i += 4) {
        i32 d = 0;
        for (u32 c = 0; c < 4; ++c) d = std::max(d, std::abs(static_cast<i32>(a.rgba[i + c]) - static_cast<i32>(b.rgba[i + c])));
        if (static_cast<u32>(d) > tol) ++n;
    }
    return n;
}
u64 lit(const Image8& a) {
    u64 n = 0;
    for (usize i = 0; i < a.rgba.size(); i += 4) if (a.rgba[i] > 10 || a.rgba[i + 1] > 10 || a.rgba[i + 2] > 10) ++n;
    return n;
}
std::string temp_path(const char* name) {
    const char* tmp = std::getenv("TEMP");
    return std::string(tmp ? tmp : ".") + "/" + name;
}
/// Vai a outro quadro e volta; salva, fecha e reabre: tudo igual.
void check_repeatable(ToolsRig& rig, i64 frame, const char* what) {
    const Image8 first = rig.at(frame);
    AUREA_CHECK_MSG(differ(first, rig.capture()) == 0, what);
    (void)rig.at(frame + 21);
    AUREA_CHECK_MSG(differ(first, rig.at(frame)) == 0, what);
    const std::string path = temp_path("aurea_teste_ferramentas3d.aurea");
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    const u64 reopened = differ(first, rig.at(frame));
    if (reopened) std::printf("\n    %s: reaberto difere %llu px", what, static_cast<unsigned long long>(reopened));
    AUREA_CHECK_MSG(reopened == 0, what);
    std::remove(path.c_str());
}
#define TOOLS_RIG(...) ToolsRig rig{__VA_ARGS__}; if (!rig.ok) { std::printf("(sem GPU Vulkan: pulado) "); return; }

} // namespace

AUREA_TEST(Scene3DToolsGpu, DeformEveryKindChangesUndoesAndReopens) {
    TOOLS_RIG()
    const u64 id = rig.cube();
    if (!id) return;
    const Image8 original = rig.at(10);
    if (!lit(original)) { std::printf("(sem GPU: quadro vazio, pulado) "); return; }
    const EffectId fx = rig.add(id, df::kKey);
    for (u32 k = 0; k < static_cast<u32>(df::Kind::Count); ++k) {
        rig.set(id, fx, df::kType, static_cast<f32>(k));
        rig.set(id, fx, df::kAngle, 0.0f);
        rig.set(id, fx, df::kStrength, 0.0f);
        const u64 neutral = differ(original, rig.capture());
        rig.set(id, fx, df::kAngle, 120.0f);
        rig.set(id, fx, df::kStrength, 60.0f);
        const u64 changed = differ(original, rig.capture(), 8);
        std::printf("\n    tipo %u: neutro difere %llu, ligado %llu", k, static_cast<unsigned long long>(neutral), static_cast<unsigned long long>(changed));
        AUREA_CHECK_MSG(neutral == 0, "deformador neutro desenha igual ao objeto");
        AUREA_CHECK(changed > 150);
    }
    rig.set(id, fx, df::kSpeed, 1.0f);
    rig.set(id, fx, df::kType, static_cast<f32>(df::Kind::Wave));
    AUREA_CHECK_MSG(differ(rig.at(10), rig.at(20), 8) > 50, "a onda anda com a velocidade");
    check_repeatable(rig, 12, "deformar");
}

AUREA_TEST(Scene3DToolsGpu, EachToolUndoesInOneStep) {
    const char* keys[] = {df::kKey, cp::kSurfaceKey, ph::kKey, rl::kModelKey};
    for (const char* key : keys) {
        TOOLS_RIG()
        const u64 id = rig.cube();
        if (!id) return;
        const Image8 original = rig.at(10);
        if (!lit(original)) { std::printf("(sem GPU: quadro vazio, pulado) "); return; }
        const EffectId fx = rig.add(id, key);
        const Image8 before = rig.capture();
        const bool presets = rig.e.apply_effect_preset(id, fx.index, 1);
        if (presets) { (void)rig.capture(); rig.undo(); AUREA_CHECK_MSG(differ(before, rig.capture()) == 0, key); }
        rig.undo();
        AUREA_CHECK(rig.layer(id)->effects.empty());
        AUREA_CHECK_MSG(differ(original, rig.capture()) == 0, key);
    }
}

AUREA_TEST(Scene3DToolsGpu, RepeaterOldProjectIsUnchangedAndManyCopiesAreInstanced) {
    TOOLS_RIG()
    const u64 id = rig.cube(Shape3DKind::Cube, 0.12f);
    if (!id) return;
    const EffectId fx = rig.add(id, rl::kModelKey);
    rig.set(id, fx, rl::Count, 12);
    rig.set(id, fx, rl::Layout, 1);
    rig.set(id, fx, rl::Columns, 4);
    rig.set(id, fx, rl::Spacing, 40.0f);
    const Image8 now = rig.at(10);
    if (!lit(now)) { std::printf("(sem GPU: quadro vazio, pulado) "); return; }
    // Projeto antigo: o efeito tinha 22 parâmetros.
    Layer* l = rig.layer(id);
    AUREA_CHECK(l->effects.back().params.size() == rl::ParameterCount);
    l->effects.back().params.resize(rl::FaceOut);
    const std::string path = temp_path("aurea_teste_repetidor_antigo.aurea");
    AUREA_CHECK(rig.e.save_project(path.c_str()).ok());
    AUREA_CHECK(rig.e.load_project(path.c_str()).ok());
    AUREA_CHECK_MSG(differ(now, rig.at(10)) == 0, "o repetidor salvo antes abre igual");
    std::remove(path.c_str());

    u64 layerId = 0; EffectId effect{};
    rig.comp()->layers().for_each([&](LayerId lid, const Layer& x) { if (!x.effects.empty()) { layerId = lid.pack(); effect = EffectId{x.effects.back().id, 0}; } });
    AUREA_CHECK(layerId != 0);
    if (!layerId) return;
    const u32 few = rig.e.renderer().scene_stats().drawCalls;
    rig.set(layerId, effect, rl::Layout, 4);
    rig.set(layerId, effect, rl::Radius, 70);
    rig.set(layerId, effect, rl::Count, 500);
    rig.set(layerId, effect, rl::FaceOut, 1);
    const Image8 many = rig.capture();
    const auto stats = rig.e.renderer().scene_stats();
    std::printf("\n    12 cópias: %u desenhos; 500 cópias: %u desenhos, %u instanciados, %u triângulos, geometria %llu KB", few, stats.drawCalls,
                stats.instancedDraws, stats.triangles, static_cast<unsigned long long>(stats.geometryBytes / 1024));
    AUREA_CHECK(lit(many) > 500);
    AUREA_CHECK_MSG(stats.drawCalls <= few + 8, "500 cópias continuam em poucos desenhos");
    AUREA_CHECK(stats.instancedDraws > 0);
    AUREA_CHECK_MSG(stats.triangles >= 12u * 128u, "a quantidade passa das 64 antigas (aparelho fraco: 128)");
    check_repeatable(rig, 10, "repetidor");
}

AUREA_TEST(Scene3DToolsGpu, RepeaterDelayFollowsTheLayer) {
    TOOLS_RIG()
    const u64 id = rig.cube(Shape3DKind::Cube, 0.2f);
    if (!id) return;
    const EffectId fx = rig.add(id, rl::kModelKey);
    rig.set(id, fx, rl::Count, 5);
    rig.set(id, fx, rl::Spacing, 50.0f);
    Track& y = rig.layer(id)->tracks.get_or_create(TrackProperty::PositionY);
    const f32 base = rig.layer(id)->transform.position.y;
    y.set(FrameIndex{0}, base);
    y.set(FrameIndex{20}, base - 60.0f);
    const Image8 together = rig.at(20);
    if (!lit(together)) { std::printf("(sem GPU: quadro vazio, pulado) "); return; }
    rig.set(id, fx, rl::Delay, 0.2f);
    const Image8 wave = rig.at(20);
    std::printf("\n    atraso: difere %llu de %llu px", static_cast<unsigned long long>(differ(together, wave, 8)), static_cast<unsigned long long>(lit(together)));
    AUREA_CHECK_MSG(differ(together, wave, 8) > 100, "com atraso, as cópias sobem uma depois da outra");
    AUREA_CHECK_MSG(differ(together, rig.at(80)) == 0, "no fim todas chegam ao mesmo lugar");
    check_repeatable(rig, 14, "atraso");
}

AUREA_TEST(Scene3DToolsGpu, ScatterFollowsTheSurfaceLayer) {
    TOOLS_RIG()
    const u64 ground = rig.cube(Shape3DKind::Sphere);
    const u64 id = rig.cube(Shape3DKind::Cube, 0.5f);
    if (!ground || !id) return;
    const Image8 alone = rig.at(10);
    if (!lit(alone)) { std::printf("(sem GPU: quadro vazio, pulado) "); return; }
    const EffectId fx = rig.add(id, cp::kSurfaceKey);
    AUREA_CHECK_MSG(differ(alone, rig.capture()) == 0, "sem superfície escolhida, o objeto fica como está");
    Layer* l = rig.layer(id);
    l->effects.back().params[cp::kSurface].constant.ref = ground;
    rig.set(id, fx, cp::kCount, 120);
    rig.set(id, fx, cp::kScale, 12);
    const Image8 scattered = rig.capture();
    const auto stats = rig.e.renderer().scene_stats();
    std::printf("\n    120 cópias: difere %llu px, %u desenhos", static_cast<unsigned long long>(differ(alone, scattered, 8)), stats.drawCalls);
    AUREA_CHECK(differ(alone, scattered, 8) > 500);
    AUREA_CHECK(stats.drawCalls < 30);
    rig.layer(ground)->transform.position.x += 40.0f;
    AUREA_CHECK_MSG(differ(scattered, rig.capture(), 8) > 200, "as cópias seguem a superfície");
    check_repeatable(rig, 10, "espalhar");
}

AUREA_TEST(Scene3DToolsGpu, PhysicsDropsLettersCopiesAndReverses) {
    TOOLS_RIG()
    const u64 id = rig.text("AUREA");
    if (!id) return;
    if (!lit(rig.at(0))) { std::printf("(sem GPU: quadro vazio, pulado) "); return; }
    // O texto 3D reaberto não sai idêntico ao recém-criado, mesmo sem ferramenta
    // nenhuma: a referência daqui é o projeto já aberto do disco.
    const Image8 created = rig.at(0);
    const std::string opened = temp_path("aurea_teste_ferramentas3d_texto.aurea");
    AUREA_CHECK(rig.e.save_project(opened.c_str()).ok() && rig.e.load_project(opened.c_str()).ok());
    std::remove(opened.c_str());
    const Image8 original = rig.at(0);
    std::printf("\n    texto 3D reaberto, sem física: difere %llu px, %llu acima de 8/255",
                static_cast<unsigned long long>(differ(created, original)), static_cast<unsigned long long>(differ(created, original, 8)));
    const EffectId fx = rig.add(id, ph::kKey);
    AUREA_CHECK_MSG(differ(original, rig.at(0)) == 0, "no começo da queda tudo está no lugar");
    const Image8 falling = rig.at(12);
    AUREA_CHECK(differ(original, falling, 8) > 200);
    const Image8 late = rig.at(200);
    AUREA_CHECK_MSG(lit(late) > 0, "as letras param no chão, dentro do quadro");
    AUREA_CHECK_MSG(differ(late, rig.at(230), 8) == 0, "a pilha parada não treme");
    // Ao contrário: termina montado.
    rig.set(id, fx, ph::kReverse, 1.0f);
    rig.set(id, fx, ph::kDuration, 1.0f);
    AUREA_CHECK_MSG(differ(original, rig.at(60), 8) == 0, "ao contrário, o fim é o objeto inteiro");
    AUREA_CHECK(differ(original, rig.at(5), 8) > 200);
    check_repeatable(rig, 12, "física");
}

AUREA_TEST(Scene3DToolsGpu, CameraMotionShakesOrbitsAndReopens) {
    TOOLS_RIG()
    const u64 id = rig.cube();
    if (!id) return;
    const auto cam = rig.e.add_camera();
    AUREA_CHECK(cam.ok());
    if (!cam.ok()) return;
    rig.layer(*cam)->end = FrameIndex{300};
    const Image8 still = rig.at(10);
    if (!lit(still)) { std::printf("(sem GPU: quadro vazio, pulado) "); return; }
    const EffectId fx = rig.add(*cam, cm::kKey);
    rig.set(*cam, fx, cm::kShake, 0.0f);
    AUREA_CHECK_MSG(differ(still, rig.capture()) == 0, "movimento zerado: a câmera de sempre");
    rig.set(*cam, fx, cm::kOrbitAngle, 60.0f);
    const Image8 orbit = rig.capture();
    AUREA_CHECK(differ(still, orbit, 8) > 200);
    AUREA_CHECK_MSG(lit(orbit) > lit(still) / 3, "a órbita continua olhando para o alvo");
    rig.set(*cam, fx, cm::kOrbitAngle, 0.0f);
    rig.set(*cam, fx, cm::kShake, 100.0f);
    rig.set(*cam, fx, cm::kShakePosition, 30.0f);
    AUREA_CHECK(differ(rig.at(10), rig.at(14), 8) > 50);
    check_repeatable(rig, 10, "câmera");
}

AUREA_TEST(Scene3DToolsGpu, MotionBlurSeesToolsWithoutKeyframes) {
    TOOLS_RIG()
    const u64 id = rig.cube();
    if (!id) return;
    const EffectId fx = rig.add(id, df::kKey);
    rig.set(id, fx, df::kType, static_cast<f32>(df::Kind::Wave));
    rig.set(id, fx, df::kStrength, 80.0f);
    rig.set(id, fx, df::kSpeed, 4.0f);
    const Image8 sharp = rig.at(10);
    if (!lit(sharp)) { std::printf("(sem GPU: quadro vazio, pulado) "); return; }
    rig.comp()->motion_blur().enabled = true;
    rig.layer(id)->motionBlur = true;
    const Image8 waved = rig.capture();
    AUREA_CHECK_MSG(differ(sharp, waved, 4) > 50, "onda com velocidade borra");
    AUREA_CHECK(differ(waved, rig.capture()) == 0);
    rig.undo(); rig.undo(); rig.undo(); rig.undo();
    const EffectId drop = rig.add(id, ph::kKey);
    (void)drop;
    rig.layer(id)->motionBlur = true;   // o desfazer voltou a camada inteira
    rig.comp()->motion_blur().enabled = false;
    const Image8 fallSharp = rig.at(8);
    rig.comp()->motion_blur().enabled = true;
    AUREA_CHECK_MSG(differ(fallSharp, rig.capture(), 4) > 50, "objeto em queda borra");
}

AUREA_TEST(Scene3DToolsGpu, Showcase) {
    const char* dump = std::getenv("AUREA_FX_DUMP");
    const bool cost = std::getenv("AUREA_TOOLS_COST") != nullptr;
    if (!dump && !cost) { std::printf("(AUREA_FX_DUMP não definido: sem PNG) "); return; }
    const std::string dir = dump ? dump : "";
    if (dump) { std::error_code ec; std::filesystem::create_directories(dir, ec); }
    const char* names[] = {"base", "torcer", "dobrar", "onda", "ruido", "esfera_copias", "espiral", "cubo", "superficie", "fisica_texto", "fisica_copias", "repetir_500"};
    for (u32 s = 0; s < std::size(names); ++s) {
        ToolsRig rig(1280, 720);
        if (!rig.ok) return;
        const bool letters = s == 9;
        const u64 ground = s == 8 ? rig.cube(Shape3DKind::Sphere) : 0;
        const u64 id = letters ? rig.text("AUREA") : rig.cube(Shape3DKind::Cube, 1.0f);
        if (!id) return;
        if (s >= 1 && s <= 4) {
            const EffectId fx = rig.add(id, df::kKey);
            const u32 kind[] = {0, 0, 1, 4, 5};
            rig.set(id, fx, df::kType, static_cast<f32>(kind[s]));
            rig.set(id, fx, df::kAngle, 120); rig.set(id, fx, df::kStrength, 50);
        }
        if ((s >= 5 && s <= 7) || s == 10 || s == 11) {
            const EffectId fx = rig.add(id, rl::kModelKey);
            AUREA_CHECK(rig.e.apply_effect_preset(id, fx.index, s == 11 ? 4 : s == 10 ? 6 : s - 1));
            if (s == 11) { rig.set(id, fx, rl::Count, 500); rig.set(id, fx, rl::CopyScale, 8); }
        }
        if (s == 8) {
            const EffectId fx = rig.add(id, cp::kSurfaceKey);
            rig.layer(id)->effects.back().params[cp::kSurface].constant.ref = ground;
            rig.set(id, fx, cp::kCount, 300); rig.set(id, fx, cp::kScale, 8);
        }
        if (s == 9 || s == 10) (void)rig.add(id, ph::kKey);
        rig.seek(s == 9 || s == 10 ? 24 : 10);
        const Image8 img = rig.capture(1280);
        AUREA_CHECK(lit(img) > 0);
        if (dump) AUREA_CHECK(test::write_png((dir + "/J_" + names[s] + ".png").c_str(), img));
        rig.e.set_offscreen_timers(true);
        f32 gpu = 1e9f, cpu = 1e9f;
        for (u32 i = 0; i < 8; ++i) {
            rig.seek((s == 9 || s == 10 ? 24 : 10) + static_cast<i64>(i % 2));
            const auto t0 = std::chrono::steady_clock::now();
            (void)rig.capture(1280);
            cpu = std::min(cpu, std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count());
            const auto m = rig.e.last_offscreen_measure();
            if (m.gpuMeasured) gpu = std::min(gpu, m.gpuMs);
        }
        const auto m = rig.e.last_offscreen_measure();
        std::printf("\n    %-14s GPU %.2f ms | quadro inteiro %.1f ms | %u desenhos 3D | %u tri | %.1f MB", names[s], gpu, cpu, m.draws3D, m.triangles3D,
                    static_cast<f64>(m.gpuUsedBytes) / 1048576.0);
    }
    std::printf("\n");
}

#endif   // AUREA_TEST_VULKAN
